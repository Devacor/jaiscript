// The aggregate lowering (detail/aggregate_lowering.hpp).
//
// Per function or lambda body: an analysis walk finds the typed math locals and by-value math parameters, resolves every
// identifier to them by scope (and the parser's slot), and lets a local escape wherever its storage could be named
// (a call or constructor argument the callee may write, a reference cast, a range-for container, an increment, a store in expression
// position, any use inside a nested function or lambda or parallel body). A rewrite walk then copies the body along
// every path that changes (untouched subtrees stay shared) and replaces the lowered locals:
//   - a declaration becomes one declaration per component (or keeps its source slot and unpacks, when some store of
//     the local needs the typed slot's conversion);
//   - `v.x` reads a component slot; `v.x = e`, `v.x op= e` store one narrowed through the store's kernel;
//   - `v = e`, `v op= e` store every component (through temporaries when the value reads v or may raise midway);
//   - a vector expression over lowered locals, constructors, the operators, the component-wise family and the geometry
//     rows becomes component expressions: binary32 rows compute in binary64 and land through f32$ (innocuous double
//     rounding: + - * / of two binary32 values rounded once to binary32 are the binary32 operations), the family runs
//     the scalar function, whose step is the boxed kernel's, so the bits agree; ivec rows run the int64 operation, ahead of the expression, and
//     where a component does not fit int32 or a divisor is 0 the expression runs as written, which raises in its own order;
//   - a vector the program needs as a value is rebuilt with the constructor from its components.
// Component expressions evaluate component by component, where the boxed kernel evaluates operation by operation, so
// an inline form admits at most one node that may raise or run an effect (the orders then raise and act alike). Shared
// subexpressions (a length, a normalize's divisor) hoist into temporaries ahead of the statement only when the
// statement is pure.
//
// A vector anywhere else (a field, an element, what a reference names, a global: a place the checker noted, ast_node::noted) is
// read at the expression that names it, once: `words$(place, kind, slot)` lands its components in slots and answers false where another
// type stands there. The expression is then `every read ahead in the order written ? the components' work : the expression as
// written`, so only expressions that run no other code are read ahead for, and nothing that may raise stands before a read.

#include <jaiscript/detail/aggregate_lowering.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/operand_place.hpp>
#include <jaiscript/detail/expr_children.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace jai::detail {

// named, not anonymous: jaiscript.cpp compiles every implementation file as one unit
namespace aggregate_lowering_impl {

using vk = script_value_type;

constexpr uint8_t c_unknown = 0, c_int = 1, c_float = 2, c_bool = 3;   // not an enum: a conditional mixing one with a uint8_t warns under g++ -Wextra

uint8_t class_of_kind(vk k) { return k == vk::jai_int_type ? c_int : k == vk::jai_float_type ? c_float : k == vk::jai_bool_type ? c_bool : c_unknown; }
uint8_t class_of_type(const type_info* t) { return t ? class_of_kind(t->base_type) : c_unknown; }
vk noted_kind(const ast_node* n) { return static_cast<vk>(n->noted & ast_node::noted_mixed); }
bool noted_vector(const ast_node* n) { return math::is_vec_type(noted_kind(n)); }

bool math_kind_type(const type_info* t) { return t && math::is_vec_type(t->base_type); }
// array<int> / array<float> / array<bool>: the class of every element (the buffer follows its declared type)
uint8_t element_class_of_type(const type_info* t) {
	return t && t->base_type == vk::jai_array_type ? class_of_type(t->element_type()) : c_unknown;
}

struct candidate {
	uint64_t symbol = UINT64_MAX;
	size_t slot = SIZE_MAX;
	vk kind = vk::jai_invalid_type;
	bool is_param = false;
	bool escaped = false;
	bool stored = false;       // a store of the whole value or a component
	size_t refs = 0;
	size_t loop_refs = 0;
	bool asked = false;        // a call takes it, or a component
	int64_t made = 0;          // what the vectors made of it for calls cost, less what its own slot would: the vectors stored there, the components read
	bool needs_box = false;    // a store falls back to the source slot's typed conversion: the declaration keeps the slot
	size_t comp_slot[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
	uint64_t comp_symbol[4] = {0, 0, 0, 0};
	std::string_view comp_name[4];
	std::string_view name;
	const variable_decl* decl = nullptr;
	const range_for_stmt* range = nullptr;   // a by-value range-for variable, bound from its element each iteration
	type_info_ptr range_type;                // its type, for the declaration a store that needs the box keeps
};

// ---- analysis -------------------------------------------------------------------------------------------------------

enum class pos : uint8_t { value, call_arg, intrinsic_arg, member_base, target_stmt, target_expr, incdec, range_container, ref_cast };

struct analysis {
	engine& eng;
	std::vector<candidate>& cands;
	std::unordered_map<const identifier_expr*, int> resolved;
	std::unordered_map<const identifier_expr*, uint8_t> local_class;
	std::unordered_map<const identifier_expr*, uint8_t> element_class;   // an identifier naming a local array of scalars: their class
	struct entry { uint64_t symbol; int cand; size_t slot; uint8_t cls; uint8_t element; };
	bool vectors = false;   // an expression of a vector's type anywhere
	std::vector<std::vector<entry>> scopes;
	int nested = 0;       // inside a nested function, lambda or parallel body
	int loop_depth = 0;
	const compile_answers* answers;   // null: a call's callee is not known yet
	native_stack_mark stack;

	analysis(engine& a_eng, std::vector<candidate>& c, const compile_answers* a_answers) : eng(a_eng), cands(c), answers(a_answers) {}
	// a right operand a class's operator may write through its T& keeps its slot
	void operand(const expression& operation, const expression* right) { expr(right, binds_operand(eng, operation) ? pos::ref_cast : pos::value); }

	void declare(uint64_t symbol, int cand, size_t slot, uint8_t cls, uint8_t element = c_unknown) {
		if (scopes.empty()) scopes.emplace_back();
		scopes.back().push_back({symbol, cand, slot, cls, element});
	}
	void escape(int cand) { if (cand >= 0) cands[static_cast<size_t>(cand)].escaped = true; }

	int resolve(const identifier_expr* id) {
		if (id->binding.global_qualified) return -1;
		for (auto s = scopes.rbegin(); s != scopes.rend(); ++s) {
			for (auto e = s->rbegin(); e != s->rend(); ++e) {
				if (e->symbol != id->symbol_id) continue;
				if (e->cand >= 0) {
					if (nested > 0 || id->binding.slot_index != e->slot) { escape(e->cand); return -1; }
					return e->cand;
				}
				if (nested == 0 && id->binding.slot_index == e->slot) {
					local_class[id] = e->cls;
					if (e->element != c_unknown) element_class[id] = e->element;
				}
				for (size_t c = 0; c < cands.size(); ++c) {   // the parser named a candidate this scope walk does not see
					if (cands[c].symbol == id->symbol_id && cands[c].slot == id->binding.slot_index && id->binding.slot_index != SIZE_MAX) { cands[c].escaped = true; }
				}
				return -1;
			}
		}
		for (size_t c = 0; c < cands.size(); ++c) {
			if (cands[c].symbol == id->symbol_id && cands[c].slot == id->binding.slot_index && id->binding.slot_index != SIZE_MAX) { cands[c].escaped = true; }
		}
		return -1;
	}

	void use(int cand, bool store) {
		if (cand < 0) return;
		candidate& c = cands[static_cast<size_t>(cand)];
		++c.refs;
		if (loop_depth > 0) ++c.loop_refs;
		if (store) c.stored = true;
		c.made -= read();
	}

	void identifier(const identifier_expr* id, pos p) {
		const int cand = resolve(id);
		if (cand < 0) return;
		resolved[id] = cand;
		switch (p) {
			case pos::value: case pos::intrinsic_arg: use(cand, false); break;
			case pos::target_stmt: use(cand, true); cands[static_cast<size_t>(cand)].made -= vector(); break;
			default: escape(cand); break;
		}
	}

	// what a component's read and a vector made cost, eight times that a loop further in
	int64_t read() const { return int64_t{1} << 3 * std::min(loop_depth, 10); }
	int64_t vector() const { return 5 * read(); }

	JAI_NOINLINE void argument(const expression& call, size_t k, const expression* a) {
		const auto* part = a && a->get_type() == node_type::member_expr && !static_cast<const member_expr*>(a)->is_static && !static_cast<const member_expr*>(a)->null_safe ? static_cast<const member_expr*>(a) : nullptr;
		const expression* named = part ? part->object.get() : a;
		const auto* id = named && named->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(named) : nullptr;
		const int cand = id ? resolve(id) : -1;
		if (cand < 0 || (answers && !answers->takes_value(call, k))) { expr(a, pos::call_arg); return; }
		resolved[id] = cand;
		candidate& c = cands[static_cast<size_t>(cand)];
		c.asked = true;
		if (part) { use(cand, false); } else { c.made += vector(); }
	}

	static bool math_static_call(const call_expr* c) {
		return c->callee && c->callee->get_type() == node_type::member_expr &&
		       math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) != math_fn::none;
	}

	void expr(const expression* e, pos p = pos::value) {
		if (!e) return;
		stack.guard(e->location);
		vectors = vectors || (nested == 0 && noted_vector(e));
		switch (e->get_type()) {
			case node_type::identifier_expr: identifier(static_cast<const identifier_expr*>(e), p); break;
			case node_type::member_expr: {
				auto* m = static_cast<const member_expr*>(e);
				if (m->is_static) { if (m->object && m->object->get_type() != node_type::identifier_expr) expr(m->object.get()); break; }
				if (m->object && m->object->get_type() == node_type::identifier_expr) {
					const int cand = resolve(static_cast<const identifier_expr*>(m->object.get()));
					if (cand >= 0) {
						resolved[static_cast<const identifier_expr*>(m->object.get())] = cand;
						if (m->null_safe) { escape(cand); break; }
						switch (p) {
							case pos::value: case pos::intrinsic_arg: case pos::member_base: use(cand, false); break;
							case pos::target_stmt: use(cand, true); break;
							default: escape(cand); break;
						}
						break;
					}
				}
				expr(m->object.get(), pos::member_base);
				break;
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				expr(b->left.get()); operand(*b, b->right.get());
				break;
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				const bool incdec = u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus;
				expr(u->operand.get(), incdec ? pos::incdec : pos::value);
				break;
			}
			case node_type::assignment_expr: {
				auto* a = static_cast<const assignment_expr*>(e);
				operand(*a, a->value.get());
				expr(a->target.get(), p == pos::target_stmt ? pos::target_stmt : pos::target_expr);
				break;
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				const bool intrinsic = math_static_call(c);
				if (c->callee && c->callee->get_type() == node_type::member_expr) {
					auto* m = static_cast<const member_expr*>(c->callee.get());
					if (!m->is_static) {
						// a method on a lowered local reads it (the vector methods take no reference to their receiver)
						bool vector_receiver = false;
						if (m->object && m->object->get_type() == node_type::identifier_expr) {
							const int cand = resolve(static_cast<const identifier_expr*>(m->object.get()));
							if (cand >= 0) { resolved[static_cast<const identifier_expr*>(m->object.get())] = cand; use(cand, false); vector_receiver = true; }
							else expr(m->object.get(), pos::member_base);
						} else {
							expr(m->object.get(), pos::member_base);
							vector_receiver = vector_valued(m->object.get());
						}
						// the vector library's by-value arguments only when the receiver is a vector: any other receiver's method
						// may take a reference, whatever its name
						const bool vec_method = vector_receiver && vec_method_name(m->member);
						arguments(*c, c->arguments, vec_method);
						break;
					}
				} else if (c->callee) {
					// a call names its callee: a local called by name keeps its slot, so the error the call raises names it
					expr(c->callee.get(), c->callee->get_type() == node_type::identifier_expr ? pos::call_arg : pos::value);
				}
				arguments(*c, c->arguments, intrinsic);
				break;
			}
			case node_type::lambda_expr: {
				auto* l = static_cast<const lambda_expr*>(e);
				++nested;
				scopes.emplace_back();
				for (const auto& p2 : l->parameters) declare(symbol_of(p2), -1, p2.slot_index, class_of_type(p2.type.get()));
				for (const auto& cap : l->captures) {
					if (cap.initializer) { expr(cap.initializer.get()); continue; }
					for (auto& c : cands) { if (c.name == cap.name) c.escaped = true; }
				}
				for (const auto& taken : l->outer_slots) { for (auto& c : cands) { if (c.symbol == taken.first && c.slot == taken.second) c.escaped = true; } }
				stmt(l->body.get());
				scopes.pop_back();
				--nested;
				break;
			}
			case node_type::new_expr: arguments(*e, static_cast<const new_expr*>(e)->arguments, false); break;
			case node_type::ternary_expr: {
				auto* t = static_cast<const ternary_expr*>(e);
				expr(t->condition.get()); expr(t->then_expression.get()); expr(t->else_expression.get());
				break;
			}
			case node_type::array_literal_expr: for (const auto& a : static_cast<const array_literal_expr*>(e)->elements) expr(a.get()); break;
			case node_type::map_literal_expr: for (const auto& [k, v] : static_cast<const map_literal_expr*>(e)->entries) { expr(k.get()); expr(v.get()); } break;
			case node_type::throw_expr: expr(static_cast<const throw_expr*>(e)->value.get()); break;
			case node_type::yield_expr: expr(static_cast<const yield_expr*>(e)->value.get()); break;
			case node_type::include_expr: expr(static_cast<const include_expr*>(e)->path_expr.get(), pos::call_arg); break;
			case node_type::cast_expr: {
				auto* c = static_cast<const cast_expr*>(e);
				expr(c->operand.get(), c->by_reference ? pos::ref_cast : pos::value);
				break;
			}
			default: for_each_child_expression(e, [&](const expression* child) { expr(child, pos::call_arg); }); break;   // import(...) and any other kind: its arguments run as a call's
		}
	}

	JAI_NOINLINE void arguments(const expression& call, const std::vector<expression_ptr>& args, bool library) {
		for (size_t k = 0; k < args.size(); ++k) { if (library) { expr(args[k].get(), pos::intrinsic_arg); } else { argument(call, k, args[k].get()); } }
	}

	// a receiver whose methods are the vector library's
	static bool vector_valued(const expression* e) {
		return e && (noted_vector(e) || (e->get_type() == node_type::call_expr && math_static_call(static_cast<const call_expr*>(e))));
	}

	static bool vec_method_name(std::string_view n) {
		return vec_method_fn(vk::jai_vec3_type, n) != math_fn::none || vec_method_fn(vk::jai_vec2_type, n) != math_fn::none;
	}
	static uint64_t symbol_of(const parameter& p) { return p.symbol_id; }

	// a statement-position expression: a top-level assignment's target is a whole store
	void stmt_expr(const expression* e) {
		if (e && e->get_type() == node_type::assignment_expr) { expr(e, pos::target_stmt); return; }
		expr(e);
	}

	void block_body(const std::vector<declaration_ptr>& decls) {
		scopes.emplace_back();
		for (const auto& d : decls) decl(d.get());
		scopes.pop_back();
	}

	void decl(const declaration* d) {
		if (!d) return;
		switch (d->get_type()) {
			case node_type::variable_decl: {
				auto* v = static_cast<const variable_decl*>(d);
				// a reference declaration binds its initializer (`auto& r = v.x` names v's storage)
				const bool binds = v->type && v->type->base_type == script_value_type::jai_reference_type;
				expr(v->initializer.get(), binds ? pos::ref_cast : pos::value);
				if (answers && nested == 0) { answers->declared(*v); }
				int cand = -1;
				if (nested == 0 && math_kind_type(v->type.get()) && !v->ref_escaping && !v->is_static && v->slot_index != SIZE_MAX && v->name_id != UINT64_MAX) {
					candidate c;
					c.symbol = v->name_id; c.slot = v->slot_index; c.kind = v->type->base_type; c.name = v->name; c.decl = v; c.made = -vector();
					cands.push_back(c);
					cand = static_cast<int>(cands.size() - 1);
				}
				declare(v->name_id, cand, v->slot_index, class_of_type(v->type.get()), element_class_of_type(v->type.get()));
				break;
			}
			case node_type::expression_decl: stmt_expr(static_cast<const expression_decl*>(d)->expression.get()); break;
			case node_type::statement_decl: stmt(static_cast<const statement_decl*>(d)->statement.get()); break;
			case node_type::function_decl: {
				auto* f = static_cast<const function_decl*>(d);
				++nested;
				scopes.emplace_back();
				for (const auto& p : f->parameters) declare(p.symbol_id, -1, p.slot_index, class_of_type(p.type.get()));
				if (f->body) stmt(f->body.get());
				scopes.pop_back();
				--nested;
				declare(f->name_id, -1, SIZE_MAX, c_unknown);
				break;
			}
			case node_type::destructuring_decl: {
				auto* dd = static_cast<const destructuring_decl*>(d);
				expr(dd->initializer.get());
				for (size_t i = 0; i < dd->names.size(); ++i) declare(dd->names[i].second, -1, i < dd->slot_indices.size() ? dd->slot_indices[i] : SIZE_MAX, c_unknown);
				break;
			}
			case node_type::class_decl: case node_type::namespace_decl: {
				++nested;
				if (d->get_type() == node_type::class_decl) { for (const auto& m : static_cast<const class_decl*>(d)->members) decl(m.declaration.get()); }
				else { for (const auto& m : static_cast<const namespace_decl*>(d)->declarations) decl(m.get()); }
				--nested;
				break;
			}
			case node_type::include_decl: expr(static_cast<const include_decl*>(d)->path_expr.get(), pos::call_arg); break;
			case node_type::import_decl: expr(static_cast<const import_decl*>(d)->path_expr.get(), pos::call_arg); break;
			default: break;
		}
	}

	void stmt(const statement* s) {
		if (!s) return;
		stack.guard(s->location);
		switch (s->get_type()) {
			case node_type::expression_stmt: stmt_expr(static_cast<const expression_stmt*>(s)->expression.get()); break;
			case node_type::block_stmt: block_body(static_cast<const block_stmt*>(s)->declarations); break;
			case node_type::if_stmt: {
				auto* i = static_cast<const if_stmt*>(s);
				expr(i->condition.get());
				scopes.emplace_back(); stmt(i->then_statement.get()); scopes.pop_back();
				scopes.emplace_back(); stmt(i->else_statement.get()); scopes.pop_back();
				break;
			}
			case node_type::while_stmt: {
				auto* w = static_cast<const while_stmt*>(s);
				++loop_depth;
				expr(w->condition.get());
				scopes.emplace_back(); stmt(w->body.get()); scopes.pop_back();
				--loop_depth;
				break;
			}
			case node_type::for_stmt: {
				auto* f = static_cast<const for_stmt*>(s);
				scopes.emplace_back();
				if (f->initializer) {
					// a vector declared in the loop head stays boxed (the head holds one declaration)
					if (f->initializer->get_type() == node_type::variable_decl) {
						auto* v = static_cast<const variable_decl*>(f->initializer.get());
						expr(v->initializer.get());
						declare(v->name_id, -1, v->slot_index, class_of_type(v->type.get()));
					} else {
						decl(f->initializer.get());
					}
				}
				++loop_depth;
				expr(f->condition.get());
				expr(f->update.get());
				scopes.emplace_back(); stmt(f->body.get()); scopes.pop_back();
				--loop_depth;
				scopes.pop_back();
				break;
			}
			case node_type::range_for_stmt: {
				auto* r = static_cast<const range_for_stmt*>(s);
				expr(r->container.get(), pos::range_container);
				scopes.emplace_back();
				// a vector declared by value, over an array the checker knows to hold its kind
				const vk walked = noted_kind(r);
				int cand = -1;
				if (!r->is_reference && !r->binds_map_entry && !r->var_ref_escaping && math::is_vec_type(walked) && (!r->element_type || r->element_type->base_type == walked) &&
				    nested == 0 && r->variable_slot_index != SIZE_MAX && r->variable_name_id != UINT64_MAX) {
					candidate c;
					c.symbol = r->variable_name_id; c.slot = r->variable_slot_index; c.kind = walked; c.name = r->variable_name; c.range = r;
					c.range_type = r->element_type ? r->element_type : type_info_ptr{engine_access::get_type_info_math(eng, walked)};
					cands.push_back(c);
					cand = static_cast<int>(cands.size() - 1);
				}
				declare(r->variable_name_id, cand, r->variable_slot_index, class_of_type(r->element_type.get()));
				++loop_depth;
				stmt(r->body.get());
				--loop_depth;
				scopes.pop_back();
				break;
			}
			case node_type::parallel_for_stmt: {
				auto* p = static_cast<const parallel_for_stmt*>(s);
				expr(p->container.get(), pos::range_container);
				for (const auto& c : p->extra_containers) expr(c.get(), pos::range_container);
				++nested;
				scopes.emplace_back();
				declare(p->loop_param.symbol_id, -1, p->loop_param.slot_index, c_unknown);
				for (const auto& ep : p->extra_params) declare(ep.symbol_id, -1, ep.slot_index, c_unknown);
				stmt(p->body.get());
				scopes.pop_back();
				--nested;
				break;
			}
			case node_type::return_stmt: {
				auto* r = static_cast<const return_stmt*>(s);
				expr(r->value.get(), r->binds_reference ? pos::ref_cast : pos::value);   // a reference return names the storage
				break;
			}
			case node_type::try_stmt: {
				auto* t = static_cast<const try_stmt*>(s);
				scopes.emplace_back(); stmt(t->try_block.get()); scopes.pop_back();
				scopes.emplace_back();
				if (t->catch_var_id != UINT64_MAX) declare(t->catch_var_id, -1, t->catch_slot_index, c_unknown);
				stmt(t->catch_block.get());
				scopes.pop_back();
				break;
			}
			case node_type::switch_stmt: {
				auto* sw = static_cast<const switch_stmt*>(s);
				expr(sw->condition.get());
				scopes.emplace_back();
				for (const auto& c : sw->cases) { expr(c->value.get()); for (const auto& b : c->body) stmt(b.get()); }
				if (sw->default_case) { for (const auto& b : sw->default_case->body) stmt(b.get()); }
				scopes.pop_back();
				break;
			}
			default:
				if (s->get_type() >= node_type::variable_decl) decl(static_cast<const declaration*>(s));
				break;
		}
	}
};

// Does the body name a coroutine yield (its locals then live across suspensions)? The compiler and the normal form ask
bool contains_yield(const statement* s);
bool contains_yield_expr(const expression* e) {
	if (!e) return false;
	if (e->get_type() == node_type::yield_expr) return true;
	bool found = false;
	for_each_child_expression(e, [&](const expression* child) { found = found || contains_yield_expr(child); });
	return found;
}
bool contains_yield(const statement* s) {
	if (!s) return false;
	switch (s->get_type()) {
		case node_type::expression_stmt: return contains_yield_expr(static_cast<const expression_stmt*>(s)->expression.get());
		case node_type::expression_decl: return contains_yield_expr(static_cast<const expression_decl*>(s)->expression.get());
		case node_type::variable_decl: return contains_yield_expr(static_cast<const variable_decl*>(s)->initializer.get());
		case node_type::statement_decl: return contains_yield(static_cast<const statement_decl*>(s)->statement.get());
		case node_type::block_stmt: for (const auto& d : static_cast<const block_stmt*>(s)->declarations) if (contains_yield(d.get())) return true; return false;
		case node_type::if_stmt: { auto* i = static_cast<const if_stmt*>(s); return contains_yield_expr(i->condition.get()) || contains_yield(i->then_statement.get()) || contains_yield(i->else_statement.get()); }
		case node_type::while_stmt: { auto* w = static_cast<const while_stmt*>(s); return contains_yield_expr(w->condition.get()) || contains_yield(w->body.get()); }
		case node_type::for_stmt: { auto* f = static_cast<const for_stmt*>(s); return contains_yield(f->initializer.get()) || contains_yield_expr(f->condition.get()) || contains_yield_expr(f->update.get()) || contains_yield(f->body.get()); }
		case node_type::range_for_stmt: { auto* r = static_cast<const range_for_stmt*>(s); return contains_yield_expr(r->container.get()) || contains_yield(r->body.get()); }
		case node_type::return_stmt: return contains_yield_expr(static_cast<const return_stmt*>(s)->value.get());
		case node_type::try_stmt: { auto* t = static_cast<const try_stmt*>(s); return contains_yield(t->try_block.get()) || contains_yield(t->catch_block.get()); }
		case node_type::switch_stmt: {
			auto* sw = static_cast<const switch_stmt*>(s);
			if (contains_yield_expr(sw->condition.get())) return true;
			for (const auto& c : sw->cases) for (const auto& b : c->body) if (contains_yield(b.get())) return true;
			if (sw->default_case) for (const auto& b : sw->default_case->body) if (contains_yield(b.get())) return true;
			return false;
		}
		default: return false;
	}
}

// ---- rewrite --------------------------------------------------------------------------------------------------------

// A vector expression as component expressions
struct vform {
	vk kind = vk::jai_invalid_type;
	size_t n = 0;
	expression_ptr c[4];
	int sensitive = 0;           // constructors whose arguments may raise or run an effect
	std::vector<int> reads;      // the lowered locals whose components it reads
	void read(int cand) { if (std::find(reads.begin(), reads.end(), cand) == reads.end()) reads.push_back(cand); }
	void merge(const vform& o) { sensitive += o.sensitive; for (int r : o.reads) read(r); }
};

struct stmt_ctx {
	std::vector<declaration_ptr>* prelude = nullptr;   // hoisted temporaries run here, ahead of the statement (pure statements only)
};

// What an expression has done ahead of its own work, in the order written: a math::words$ for each place it reads and for what it needs computed once
struct guard {
	struct read { const expression* place; size_t slot; size_t step; unsigned comps; };
	std::vector<expression_ptr> steps;
	std::vector<read> reads;
	int rows = 0;          // the operations on vectors it does in components, one of the library counting two
	bool failed = false;   // a vector it needs whole, or a read behind what may raise: the expression stays as written
	size_t words[2] = {0, 0};   // the slots taken ahead of it
};

// A large function few expressions take stays out of the frames every level of nesting repeats (JAI_NOINLINE)
class rewriter {
public:
	rewriter(engine& eng, std::vector<candidate>& cands, const analysis& an, size_t first_temp)
		: eng_(eng), sym_(*engine_access::get_symbolizer(eng)), cands_(cands), an_(an), next_slot_(first_temp) {
		t_float_ = engine_access::get_type_info_float(eng_);
		t_int_ = engine_access::get_type_info_int(eng_);
		auto [mid, mview] = sym_.intern_anywhere("math");
		t_var_ = engine_access::get_type_info_any(eng_);
		math_id_ = mid; math_view_ = mview;
	}

	size_t slots_used() const { return next_slot_; }
	// How many slots what is read ahead takes is known behind the body: they come last, and every node that names one learns its number
	void declare_words(std::vector<declaration_ptr>& out, const source_location& loc) {
		const size_t at[2] = {next_slot_, next_slot_ + words_used_[0]};
		for (const auto& name : words_made_) {
			size_t& slot = name->binding.slot_index;
			const bool integral = slot >= k_words_at[1];
			slot = slot - k_words_at[integral] + at[integral];
		}
		for (const bool integral : {false, true}) {
			for (size_t i = 0; i < words_used_[integral]; ++i) out.push_back(landed(integral, word_named(k_words_at[integral] + i, at[integral] + i, loc), loc));
		}
		next_slot_ += words_used_[0] + words_used_[1];
	}

	std::vector<declaration_ptr> block_list(const std::vector<declaration_ptr>& in, bool* changed) {
		std::vector<declaration_ptr> out;
		out.reserve(in.size());
		for (const auto& d : in) {
			const size_t before = out.size();
			words_next_[0] = words_next_[1] = 0;
			decl_into(d, out);
			if (out.size() != before + 1 || out.back() != d) *changed = true;
		}
		return out;
	}

	// the parameters' components unpack from their slots at the body's entry
	void param_prologue(std::vector<declaration_ptr>& out, const source_location& loc) {
		for (size_t i = 0; i < cands_.size(); ++i) {
			const candidate& c = cands_[i];
			if (!c.is_param || c.escaped) continue;
			unpack(c, true, out, loc);
		}
	}

	statement_ptr stmt(const statement_ptr& s) {
		if (!s) return s;
		std::vector<declaration_ptr> list;
		words_next_[0] = words_next_[1] = 0;
		stmt_into(s, list);
		if (list.size() == 1) {
			if (list[0]->get_type() == node_type::statement_decl) return static_cast<statement_decl*>(list[0].get())->statement;
			if (list[0].get() == s.get()) return s;
		}
		if (list.size() == 1 && list[0]->get_type() == node_type::expression_decl && s->get_type() == node_type::expression_stmt) {
			auto e = std::make_shared<expression_stmt>(s->location, static_cast<expression_decl*>(list[0].get())->expression);
			return e;
		}
		return std::make_shared<block_stmt>(s->location, std::move(list));
	}

private:
	native_stack_mark stack_;
	engine& eng_;
	string_symbolizer& sym_;
	std::vector<candidate>& cands_;
	const analysis& an_;
	size_t next_slot_;
	static constexpr size_t k_words_at[2] = {0x40000000, 0x60000000};   // the slots what is read ahead lands in, floats and ints, until declare_words numbers them
	size_t words_next_[2] = {0, 0}, words_used_[2] = {0, 0};             // the next statement's are the same
	std::vector<std::shared_ptr<identifier_expr>> words_made_;
	guard* guard_ = nullptr;
	bool settled_ = false;   // inside an expression of numbers and lowered locals: nothing of it reads ahead
	bool plain_ = false;     // an expression as written: its lowered locals rebuilt, nothing read ahead
	bool raises_ = false;    // what may raise stands in the guard's expression: no read goes ahead of it
	type_info_ptr t_float_, t_int_, t_var_;
	std::vector<size_t> values_;   // the variables what runs other code lands in: each statement's from the first on
	uint64_t math_id_ = 0;
	std::string_view math_view_;
	size_t temp_serial_ = 0;

	// ---- node builders ----
	int cand_of(const expression* e) const {
		if (!e || e->get_type() != node_type::identifier_expr) return -1;
		auto it = an_.resolved.find(static_cast<const identifier_expr*>(e));
		if (it == an_.resolved.end()) return -1;
		return cands_[static_cast<size_t>(it->second)].escaped ? -1 : it->second;
	}
	expression_ptr ident(size_t slot, uint64_t symbol, std::string_view name, const source_location& loc) {
		auto id = std::make_shared<identifier_expr>(loc, name, symbol);
		id->binding.slot_index = slot;
		id->binding.known_value = true;
		return id;
	}
	expression_ptr comp_ident(const candidate& c, size_t k, const source_location& loc) {
		return ident(c.comp_slot[k], c.comp_symbol[k], c.comp_name[k], loc);
	}
	expression_ptr source_ident(const candidate& c, const source_location& loc) { return ident(c.slot, c.symbol, c.name, loc); }
	static expression_ptr lit_float(double d, const source_location& loc) { return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_float(d))); }
	static expression_ptr lit_int(int64_t i, const source_location& loc) { return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_int(i))); }
	expression_ptr math_callee(std::string_view name, const source_location& loc) {
		auto [id, view] = sym_.intern_anywhere(name);
		auto m = std::make_shared<identifier_expr>(loc, math_view_, math_id_);
		return std::make_shared<member_expr>(loc, m, view, id, false, true);
	}
	expression_ptr math_call(std::string_view name, std::vector<expression_ptr> args, const source_location& loc) {
		return std::make_shared<call_expr>(loc, math_callee(name, loc), std::move(args));
	}
	static token op_token(token_type t, const source_location& loc) {
		switch (t) {
			case token_type::plus: return token(t, "+", loc);
			case token_type::minus: return token(t, "-", loc);
			case token_type::star: return token(t, "*", loc);
			case token_type::slash: return token(t, "/", loc);
			case token_type::percent: return token(t, "%", loc);
			case token_type::equal_equal: return token(t, "==", loc);
			case token_type::bang_equal: return token(t, "!=", loc);
			case token_type::less_equal: return token(t, "<=", loc);
			case token_type::greater_equal: return token(t, ">=", loc);
			case token_type::ampersand_ampersand: return token(t, "&&", loc);
			case token_type::pipe_pipe: return token(t, "||", loc);
			case token_type::bang: return token(t, "!", loc);
			case token_type::equal: return token(t, "=", loc);
			default: return token(t, "", loc);
		}
	}
	static expression_ptr bin(expression_ptr l, token_type t, expression_ptr r, const source_location& loc) {
		return std::make_shared<binary_expr>(loc, std::move(l), op_token(t, loc), std::move(r));
	}
	static expression_ptr neg(expression_ptr e, const source_location& loc) {
		return std::make_shared<unary_expr>(loc, op_token(token_type::minus, loc), std::move(e), false);
	}
	expression_ptr f32(expression_ptr e, const source_location& loc) {
		if (e->get_type() == node_type::literal_expr) {   // a literal rounds here, once
			const script_value& v = static_cast<const literal_expr*>(e.get())->value;
			if (v.raw_storage_index() == script_value::TYPEID_FLOAT) return lit_float(static_cast<double>(math::to_f32(v.unchecked_as_float())), loc);
			if (v.raw_storage_index() == script_value::TYPEID_INT) return lit_float(static_cast<double>(math::to_f32(v.unchecked_as_int())), loc);
			if (v.raw_storage_index() == script_value::TYPEID_BOOL) return lit_float(v.unchecked_as_bool() ? 1.0 : 0.0, loc);
		}
		return math_call("f32$", {std::move(e)}, loc);
	}
	// An int or a float as the component of an ivec, computed ahead: where it does not fit, the expression runs as written and raises there. null: no
	// guard is open for it
	expression_ptr i32(expression_ptr e, bool whole, const source_location& loc) {
		if (e->get_type() == node_type::literal_expr) {
			const script_value& v = static_cast<const literal_expr*>(e.get())->value;
			if (v.raw_storage_index() == script_value::TYPEID_INT && v.unchecked_as_int() >= INT32_MIN && v.unchecked_as_int() <= INT32_MAX) return e;
		}
		if (!guard_) return nullptr;
		stmt_ctx none;
		if (!simple(e)) e = temp(whole, std::move(e), none, loc);
		guard_->steps.push_back(bin(e, token_type::greater_equal, whole ? lit_int(INT32_MIN, loc) : lit_float(INT32_MIN, loc), loc));
		guard_->steps.push_back(bin(e, token_type::less_equal, whole ? lit_int(INT32_MAX, loc) : lit_float(INT32_MAX, loc), loc));
		return whole ? e : temp(true, math_call("itrunc", {e}, loc), none, loc);
	}
	expression_ptr rebox(vk kind, const expression_ptr* comps, const source_location& loc) {
		std::vector<expression_ptr> args(comps, comps + math::dims(kind));
		if (!math::integral(kind)) {
			for (auto& a : args) a = unnarrowed(a);   // the constructor rounds each argument to binary32 itself, as f32$ does
		}
		return math_call(std::string_view(math_type_name(kind)).substr(6), std::move(args), loc);
	}
	static bool whole_mix_rgb(const expression* e) {
		if (e->get_type() != node_type::call_expr) return false;
		auto* c = static_cast<const call_expr*>(e);
		return c->callee && c->callee->get_type() == node_type::member_expr && static_cast<const member_expr*>(c->callee.get())->is_static &&
		       math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) == math_fn::mix_rgb_;
	}
	static bool makes_vector(math_fn fn) { return fn == math_fn::vec2_ || fn == math_fn::vec3_ || fn == math_fn::vec4_ || fn == math_fn::ivec2_ || fn == math_fn::ivec3_ || fn == math_fn::color_; }
	// a constructor over what is no vector: its own call
	bool made_of_numbers(const expression* e) const {
		if (e->get_type() != node_type::call_expr) return false;
		auto* c = static_cast<const call_expr*>(e);
		if (!c->callee || c->callee->get_type() != node_type::member_expr || !static_cast<const member_expr*>(c->callee.get())->is_static) return false;
		return makes_vector(math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get()))) && std::none_of(c->arguments.begin(), c->arguments.end(), [&](const expression_ptr& a) { return math::is_vec_type(kind_of(a.get(), true)); });
	}
	static expression_ptr unnarrowed(const expression_ptr& e) {
		if (!e || e->get_type() != node_type::call_expr) return e;
		auto* c = static_cast<const call_expr*>(e.get());
		if (c->arguments.size() != 1 || !c->callee || c->callee->get_type() != node_type::member_expr) return e;
		return math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) == math_fn::f32_ ? c->arguments[0] : e;
	}
	expression_ptr rebox_cand(const candidate& c, const source_location& loc) {
		expression_ptr comps[4];
		for (size_t k = 0; k < math::dims(c.kind); ++k) comps[k] = comp_ident(c, k, loc);
		return rebox(c.kind, comps, loc);
	}
	// the components of the vector in c's own slot, which its type holds to the kind
	void unpack(const candidate& c, bool declares, std::vector<declaration_ptr>& out, const source_location& loc) {
		for (size_t k = 0; declares && k < math::dims(c.kind); ++k) out.push_back(landed(math::integral(c.kind), comp_ident(c, k, loc), loc));
		out.push_back(std::make_shared<expression_decl>(loc, words(source_ident(c, loc), c.kind, comp_ident(c, 0, loc), loc)));
	}
	declaration_ptr comp_decl(const candidate& c, size_t k, expression_ptr init, const source_location& loc) {
		auto d = std::make_shared<variable_decl>(loc, math::integral(c.kind) ? t_int_ : t_float_, c.comp_name[k], c.comp_symbol[k], std::move(init));
		d->slot_index = c.comp_slot[k];
		return d;
	}
	// a slot words$ writes: it declares the name's type and runs nothing
	declaration_ptr landed(bool integral, const expression_ptr& slot, const source_location& loc) {
		auto* id = static_cast<const identifier_expr*>(slot.get());
		auto d = std::make_shared<variable_decl>(loc, integral ? t_int_ : t_float_, id->name, id->symbol_id, nullptr);
		d->slot_index = id->binding.slot_index;
		return d;
	}
	// words$(value, kind | (component + 1) << 8, first slot): the value's components (or the one) land in the slots from it on; false, and none does, where it is of another kind
	expression_ptr words(expression_ptr value, vk kind, expression_ptr first, const source_location& loc, size_t component = SIZE_MAX) {
		return math_call("words$", {std::move(value), lit_int(static_cast<int64_t>(kind) | static_cast<int64_t>(component + 1) << 8, loc), std::move(first)}, loc);
	}
	std::shared_ptr<identifier_expr> word_named(size_t word, size_t slot, const source_location& loc) {
		const bool integral = word >= k_words_at[1];
		auto [id, view] = sym_.intern_anywhere((integral ? "$n" : "$v") + std::to_string(word - k_words_at[integral]));
		return std::static_pointer_cast<identifier_expr>(ident(slot, id, view, loc));
	}
	expression_ptr word(size_t slot, const source_location& loc) {
		words_made_.push_back(word_named(slot, slot, loc));
		return words_made_.back();
	}
	size_t take_words(size_t n, bool integral) {
		const size_t at = words_next_[integral];
		words_next_[integral] += n;
		return k_words_at[integral] + at;
	}
	declaration_ptr store(expression_ptr target, expression_ptr value, const source_location& loc) {
		return std::make_shared<expression_decl>(loc, std::make_shared<assignment_expr>(loc, std::move(target), op_token(token_type::equal, loc), std::move(value)));
	}
	// a fresh temporary slot declared with `init` into `out`; the identifier reading it
	expression_ptr temp(bool integral, expression_ptr init, std::vector<declaration_ptr>& out, const source_location& loc) {
		const std::string name = "$t" + std::to_string(temp_serial_++);
		auto [id, view] = sym_.intern_anywhere(name);
		auto d = std::make_shared<variable_decl>(loc, integral ? t_int_ : t_float_, view, id, std::move(init));
		d->slot_index = next_slot_++;
		out.push_back(d);
		return ident(d->slot_index, id, view, loc);
	}
	bool hoists(const stmt_ctx& ctx) const { return guard_ || ctx.prelude; }
	// computed once: ahead of the guard's expression, or of the statement
	expression_ptr temp(bool integral, expression_ptr init, stmt_ctx& ctx, const source_location& loc) {
		if (!guard_) return temp(integral, std::move(init), *ctx.prelude, loc);
		const size_t at = take_words(1, integral);
		guard_->steps.push_back(words(std::move(init), integral ? vk::jai_int_type : vk::jai_float_type, word(at, loc), loc));
		return word(at, loc);
	}
	static bool simple(const expression_ptr& e) { return e && (e->get_type() == node_type::identifier_expr || e->get_type() == node_type::literal_expr); }

	// ---- scalar classes ----
	uint8_t scalar_class(const expression* e) const { return class_of_kind(kind_of(e, guard_ != nullptr)); }
	static bool number(vk k) { return k == vk::jai_int_type || k == vk::jai_float_type; }
	static bool bitwise(token_type t) {
		return t == token_type::ampersand || t == token_type::pipe || t == token_type::caret || t == token_type::left_shift || t == token_type::right_shift;
	}
	// The type of an expression of numbers and vectors, null where it is not known. noted: the checker's word counts too, for the guard tests what it reads
	vk kind_of(const expression* e, bool noted) const {
		if (!e) return vk::jai_null_type;
		const auto of = [&](const expression_ptr& part) { return kind_of(part.get(), noted); };
		const auto kind_of_class = [](uint8_t c) { return c == c_int ? vk::jai_int_type : c == c_float ? vk::jai_float_type : c == c_bool ? vk::jai_bool_type : vk::jai_null_type; };
		vk known = vk::jai_null_type;
		switch (e->get_type()) {
			case node_type::literal_expr: {
				const size_t r = static_cast<const literal_expr*>(e)->value.raw_storage_index();
				known = r == script_value::TYPEID_INT ? vk::jai_int_type : r == script_value::TYPEID_FLOAT ? vk::jai_float_type : r == script_value::TYPEID_BOOL ? vk::jai_bool_type : known;
				break;
			}
			case node_type::identifier_expr: {
				if (const int cand = cand_of(e); cand >= 0) return cands_[static_cast<size_t>(cand)].kind;
				if (auto it = an_.local_class.find(static_cast<const identifier_expr*>(e)); it != an_.local_class.end()) known = kind_of_class(it->second);
				break;
			}
			case node_type::member_expr: {
				auto* m = static_cast<const member_expr*>(e);
				const vk vector = m->is_static || m->null_safe ? known : of(m->object);
				if (math::is_vec_type(vector) && math::component_of(vector, m->member) >= 0) known = math::integral(vector) ? vk::jai_int_type : vk::jai_float_type;
				break;
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				if (u->op.type == token_type::bang) known = vk::jai_bool_type;
				else if (u->op.type == token_type::minus && !u->is_postfix) known = of(u->operand);
				if (known == vk::jai_bool_type && u->op.type == token_type::minus) return vk::jai_null_type;
				break;
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				if (b->op.type == token_type::left_bracket) {
					auto it = b->left && b->left->get_type() == node_type::identifier_expr ? an_.element_class.find(static_cast<const identifier_expr*>(b->left.get())) : an_.element_class.end();
					if (it != an_.element_class.end()) known = kind_of_class(it->second);
				} else if (b->returns_bool()) {
					known = vk::jai_bool_type;
				} else if (bitwise(b->op.type)) {
					if (of(b->left) == vk::jai_int_type && of(b->right) == vk::jai_int_type) known = vk::jai_int_type;
				} else if (b->op.type == token_type::plus || b->op.type == token_type::minus || b->op.type == token_type::star || b->op.type == token_type::slash || b->op.type == token_type::percent) {
					const vk l = of(b->left), r = of(b->right);
					if (number(l) && number(r)) known = l == r ? l : vk::jai_float_type;
					else if (math::is_vec_type(l) ? number(r) || r == l : math::is_vec_type(r) && number(l)) known = math::is_vec_type(l) ? l : r;
				}
				break;
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				if (!c->callee || c->callee->get_type() != node_type::member_expr) break;
				auto* m = static_cast<const member_expr*>(c->callee.get());
				const vk first = m->is_static ? (c->arguments.empty() ? vk::jai_null_type : of(c->arguments[0])) : m->null_safe ? vk::jai_null_type : of(m->object);
				const math_fn fn = m->is_static ? math_intrinsic_for_call(m) : math::is_vec_type(first) ? vec_method_fn(first, m->member) : math_fn::none;
				switch (fn) {
					case math_fn::length_: case math_fn::distance: case math_fn::angle_: if (math::is_vec_type(first)) known = vk::jai_float_type; break;
					case math_fn::length_squared_: case math_fn::distance_squared: case math_fn::dot_: if (math::is_vec_type(first) && !math::integral(first)) known = vk::jai_float_type; break;
					case math_fn::sqrt_: case math_fn::sin_: case math_fn::cos_: case math_fn::tan_: case math_fn::pow_: case math_fn::atan2_:
					case math_fn::radians_to_degrees: case math_fn::degrees_to_radians: case math_fn::f32_: known = vk::jai_float_type; break;
					case math_fn::itrunc: case math_fn::ifloor: known = vk::jai_int_type; break;
					case math_fn::min_: case math_fn::max_: case math_fn::clamp_: case math_fn::lerp_: case math_fn::mix_:
						if (first == vk::jai_float_type && std::all_of(c->arguments.begin() + 1, c->arguments.end(), [&](const expression_ptr& a) { return of(a) == vk::jai_float_type; })) known = vk::jai_float_type;
						break;
					default: if (number(first) && float_unary_row(fn) && fn != math_fn::abs_) known = vk::jai_float_type; break;
				}
				break;
			}
			default: break;
		}
		return known == vk::jai_null_type && noted ? noted_kind(e) : known;
	}
	// a scalar a vector row may read once per component: no effect, no raise
	bool pure_scalar(const expression* e) {
		if (!e) return false;
		if (guard_ && is_place(e)) return true;
		switch (e->get_type()) {
			case node_type::literal_expr: return true;
			case node_type::identifier_expr: return an_.local_class.count(static_cast<const identifier_expr*>(e)) != 0;
			case node_type::member_expr: {
				const expression* const object = static_cast<const member_expr*>(e)->object.get();
				return scalar_class(e) != c_unknown && (cand_of(object) >= 0 || (guard_ && is_place(object)));
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				return u->op.type == token_type::minus && !u->is_postfix && scalar_class(u->operand.get()) == c_float && pure_scalar(u->operand.get());
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				return quiet(b) && pure_scalar(b->left.get()) && pure_scalar(b->right.get());
			}
			default: return false;
		}
	}
	// no statement part stores, calls anything but the math kernel or a vector's method, or reads an object member
	bool pure_statement(const expression* e) {
		if (!e) return true;
		switch (e->get_type()) {
			case node_type::literal_expr: case node_type::identifier_expr: case node_type::this_expr: case node_type::lambda_expr: return true;
			case node_type::member_expr: {
				auto* m = static_cast<const member_expr*>(e);
				if (m->is_static) return true;
				return cand_of(m->object.get()) >= 0;
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				if (b->op.type == token_type::left_bracket) return false;
				return pure_statement(b->left.get()) && pure_statement(b->right.get());
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				if (u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus) return false;
				return pure_statement(u->operand.get());
			}
			case node_type::ternary_expr: {
				auto* t = static_cast<const ternary_expr*>(e);
				return pure_statement(t->condition.get()) && pure_statement(t->then_expression.get()) && pure_statement(t->else_expression.get());
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
				auto* m = static_cast<const member_expr*>(c->callee.get());
				if (m->is_static) {
					const math_fn fn = math_intrinsic_for_call(m);
					if (fn == math_fn::none) return false;
				} else if (const int cand = cand_of(m->object.get()); cand < 0 || vec_method_fn(cands_[static_cast<size_t>(cand)].kind, m->member) == math_fn::none) {
					return false;
				}
				for (const auto& a : c->arguments) if (!pure_statement(a.get())) return false;
				return true;
			}
			default: return false;
		}
	}

	// ---- vector forms ----
	static vk family(vk kind) { return math::family_kind(false, math::dims(kind)); }

	bool vec_of(const expression_ptr& e, vform& f, stmt_ctx& ctx) {
		if (!e) return false;
		const source_location& loc = e->location;
		stack_.guard(loc);
		if (guard_ && is_place(e.get())) return vec_place(e, f);
		if (class_of_kind(noted_kind(e.get())) != c_unknown) return false;   // a number: nothing of it is computed twice
		switch (e->get_type()) {
			case node_type::identifier_expr: {
				const int cand = cand_of(e.get());
				if (cand < 0) return false;
				const candidate& c = cands_[static_cast<size_t>(cand)];
				f.kind = c.kind; f.n = math::dims(c.kind);
				for (size_t k = 0; k < f.n; ++k) f.c[k] = comp_ident(c, k, loc);
				f.read(cand);
				return true;
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e.get());
				if (u->op.type != token_type::minus || u->is_postfix) return false;
				vform o;
				if (!vec_of(u->operand, o, ctx)) return false;
				f = o;
				if (guard_) ++guard_->rows;
				for (size_t k = 0; k < f.n; ++k) f.c[k] = neg(o.c[k], loc);
				return fits(f, loc);
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e.get());
				return vec_binary(b, f, ctx);
			}
			case node_type::call_expr: return vec_call(static_cast<const call_expr*>(e.get()), f, ctx);
			default: return false;
		}
	}

	// the scalar side of a vector row: a number of a known class, rewritten: a pure one, or under a guard one it computes once
	bool row_scalar(const expression_ptr& e, uint8_t& cls, expression_ptr& out) {
		cls = scalar_class(e.get());
		if (cls == c_unknown) return false;
		if (pure_scalar(e.get())) { out = scalar_expr(e); return true; }
		if (!guard_ || raises_ || cls == c_bool) return false;
		stmt_ctx none;
		out = temp(cls == c_int, scalar_expr(e), none, e->location);
		raises_ = false;   // it raises at its step
		return true;
	}

	// ---- places ----
	// A variable, a field or an element of a type the checker noted, reached through others: reading it runs no code. A lowered local, and a scalar one, has its slot
	bool is_place(const expression* e) const {
		if (!e) return false;
		if (e->get_type() == node_type::this_expr) return true;
		if (!(e->noted & ast_node::noted_place)) return false;
		switch (e->get_type()) {
			case node_type::identifier_expr: {
				auto it = an_.local_class.find(static_cast<const identifier_expr*>(e));
				return cand_of(e) < 0 && (it == an_.local_class.end() || it->second == c_unknown);
			}
			case node_type::member_expr: return is_place(static_cast<const member_expr*>(e)->object.get());
			case node_type::binary_expr: { makeup m; return is_place(static_cast<const binary_expr*>(e)->left.get()) && flat(static_cast<const binary_expr*>(e)->right.get(), m); }
			default: return false;
		}
	}
	struct makeup {   // what a flat expression reads; ivecs, works: an ivec among it, and an operation
		bool vectors = false, places = false, ivecs = false, works = false;
		bool ahead() const { return places || (ivecs && works); }
	};
	// Numbers and vectors, their arithmetic and the math library's functions, over literals, locals and places: it runs no other code and reads the same
	// twice
	bool flat(const expression* e, makeup& m) const {
		if (!e) return false;
		m.vectors = m.vectors || noted_vector(e);
		m.ivecs = m.ivecs || math::integral(noted_kind(e)) || (cand_of(e) >= 0 && math::integral(cands_[static_cast<size_t>(cand_of(e))].kind));
		if (is_place(e)) {
			m.places = true;
			return noted_vector(e) || number(noted_kind(e));
		}
		switch (e->get_type()) {
			case node_type::literal_expr: { const size_t r = static_cast<const literal_expr*>(e)->value.raw_storage_index(); return r == script_value::TYPEID_INT || r == script_value::TYPEID_FLOAT; }
			case node_type::identifier_expr: {
				if (cand_of(e) >= 0) return m.vectors = true;
				auto it = an_.local_class.find(static_cast<const identifier_expr*>(e));
				return it != an_.local_class.end() && (it->second == c_int || it->second == c_float);
			}
			case node_type::member_expr: {
				auto* member = static_cast<const member_expr*>(e);
				return !member->is_static && !member->null_safe && number(kind_of(e, true)) && flat(member->object.get(), m);
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				m.works = true;
				return u->op.type == token_type::minus && !u->is_postfix && flat(u->operand.get(), m);
			}
			case node_type::cast_expr: {
				auto* c = transient_read_marker::number_cast(e);
				m.works = true;
				return c && number(noted_kind(c->operand.get())) && flat(c->operand.get(), m);
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				switch (b->op.type) {
					case token_type::equal_equal: case token_type::bang_equal: if (!math::is_vec_type(kind_of(b->left.get(), true)) && !math::is_vec_type(kind_of(b->right.get(), true))) return false; [[fallthrough]];
					case token_type::plus: case token_type::minus: case token_type::star: case token_type::slash: case token_type::percent:
						m.works = m.works || (b->op.type != token_type::equal_equal && b->op.type != token_type::bang_equal);
						return flat(b->right.get(), m) && flat(b->left.get(), m);
					default: return bitwise(b->op.type) && flat(b->right.get(), m) && flat(b->left.get(), m);
				}
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
				auto* callee = static_cast<const member_expr*>(c->callee.get());
				if (callee->is_static ? math_intrinsic_for_call(callee) == math_fn::none : callee->null_safe || !analysis::vec_method_name(callee->member) || !flat(callee->object.get(), m)) return false;
				m.works = true;
				return std::all_of(c->arguments.begin(), c->arguments.end(), [&](const expression_ptr& a) { return flat(a.get(), m); });
			}
			default: return false;
		}
	}
	static bool same_place(const expression* a, const expression* b) {
		if (a->get_type() != b->get_type()) return false;
		switch (a->get_type()) {
			case node_type::this_expr: return true;
			case node_type::identifier_expr: {
				const auto *x = static_cast<const identifier_expr*>(a), *y = static_cast<const identifier_expr*>(b);
				return x->symbol_id == y->symbol_id && x->binding.slot_index == y->binding.slot_index && x->binding.global_qualified == y->binding.global_qualified;
			}
			case node_type::literal_expr: {
				const script_value &x = static_cast<const literal_expr*>(a)->value, &y = static_cast<const literal_expr*>(b)->value;
				return x.raw_storage_index() == script_value::TYPEID_INT && y.raw_storage_index() == script_value::TYPEID_INT && x.unchecked_as_int() == y.unchecked_as_int();
			}
			case node_type::member_expr: return static_cast<const member_expr*>(a)->member_id == static_cast<const member_expr*>(b)->member_id && same_place(static_cast<const member_expr*>(a)->object.get(), static_cast<const member_expr*>(b)->object.get());
			case node_type::binary_expr: {
				const auto *x = static_cast<const binary_expr*>(a), *y = static_cast<const binary_expr*>(b);
				return x->op.type == y->op.type && same_place(x->left.get(), y->left.get()) && same_place(x->right.get(), y->right.get());
			}
			default: return false;
		}
	}
	// the slot of the first component of what stands at a place (of a number: it), read ahead once for all that names it. SIZE_MAX: it cannot be
	size_t read_place(const expression_ptr& e, unsigned comps) {
		for (guard::read& r : guard_->reads) { if (same_place(r.place, e.get())) { r.comps |= comps; return r.slot; } }
		if (raises_) { guard_->failed = true; return SIZE_MAX; }
		const vk kind = noted_kind(e.get());
		const bool vector = math::is_vec_type(kind);
		const size_t at = take_words(vector ? math::dims(kind) : 1, vector ? math::integral(kind) : kind == vk::jai_int_type);
		guard_->reads.push_back({e.get(), at, guard_->steps.size(), comps});
		guard_->steps.push_back(words(as_written(e, true), kind, word(at, e->location), e->location));
		return at;
	}
	bool vec_place(const expression_ptr& e, vform& f) {
		if (!noted_vector(e.get())) return false;
		const size_t at = read_place(e, ~0u);
		if (at == SIZE_MAX) return false;
		f = vform{};
		f.kind = noted_kind(e.get());
		f.n = math::dims(f.kind);
		for (size_t k = 0; k < f.n; ++k) f.c[k] = word(at + k, e->location);
		return true;
	}
	// e with its lowered locals rebuilt and nothing else changed; own: a node of its own, since the checker and the compiler write on a node what its place in the program asks
	expression_ptr as_written(const expression_ptr& e, bool own = false) {
		guard* const within = std::exchange(guard_, nullptr);
		const bool before = std::exchange(plain_, true);
		stmt_ctx none;
		expression_ptr result = expr(e, none);
		plain_ = before;
		guard_ = within;
		if (!own || result != e) return result;
		switch (e->get_type()) {
			case node_type::identifier_expr: {
				auto* name = static_cast<const identifier_expr*>(e.get());
				const size_t slot = name->binding.slot_index;
				return slot - k_words_at[0] < k_words_at[0] ? word(slot, name->location) : std::make_shared<identifier_expr>(*name);   // declare_words numbers the copy too
			}
			case node_type::binary_expr: return std::make_shared<binary_expr>(*static_cast<const binary_expr*>(e.get()));
			case node_type::member_expr: {
				auto copy = std::make_shared<member_expr>(*static_cast<const member_expr*>(e.get()));
				copy->place_read = 0;
				return copy;
			}
			default: return result;
		}
	}
	// whether e computes on vectors with places among what it reads, or on ivecs; into: it is a part of what computes one
	bool opens(const expression* e, bool into = false) const {
		makeup m;
		return an_.vectors && !guard_ && !plain_ && flat(e, m) && (into || (m.vectors && m.ahead()));
	}

	// ---- what runs other code ----
	// A call, or anything else the components do not compute, among a vector expression's operands: its value lands in a variable of its own ahead of the
	// statement, in the order written, and so does what stands to its left, but for a literal and a lowered local. What is left reads places and locals alone
	struct behind { size_t values = 0, rows = 0; bool failed = false; };
	template <typename F> static void operands(const expression* e, F&& f) {
		if (e->get_type() != node_type::call_expr) { for_each_child_expression(e, f); return; }
		auto* c = static_cast<const call_expr*>(e);
		auto* m = static_cast<const member_expr*>(c->callee.get());
		if (!m->is_static) f(m->object.get());
		for (const expression_ptr& a : c->arguments) f(a.get());
	}
	// A value nobody else holds, where a T& handed back, a field or an element behind a call is what a later write leaves there
	static bool own_value(const expression* e) {
		const node_type t = e->get_type();
		return t == node_type::unary_expr || (t == node_type::call_expr && !(e->noted & ast_node::noted_place)) ||
			(t == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type != token_type::left_bracket);
	}
	// An operation on vectors the components do, or a vector's constructor. Another's place keeps its method's call whole: it is read behind the arguments
	bool row_over(const expression* e) const {
		const auto vector = [this](const expression* x) { return math::is_vec_type(kind_of(x, true)); };
		switch (is_place(e) ? node_type::literal_expr : e->get_type()) {
			case node_type::unary_expr: return static_cast<const unary_expr*>(e)->op.type == token_type::minus && vector(e);
			case node_type::binary_expr: {
				const token_type t = static_cast<const binary_expr*>(e)->op.type;
				return (t == token_type::plus || t == token_type::minus || t == token_type::star || t == token_type::slash) && vector(e);
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				if (!c->callee || c->callee->get_type() != node_type::member_expr || !(noted_vector(e) || number(kind_of(e, true)))) return false;
				auto* m = static_cast<const member_expr*>(c->callee.get());
				if (m->is_static) return math_intrinsic_for_call(m) != math_fn::none && (noted_vector(e) || over_vectors(e));
				if (m->null_safe || is_place(m->object.get()) || !analysis::vec_method_name(m->member) || !vector(m->object.get())) return false;
				return own_value(m->object.get()) || std::all_of(c->arguments.begin(), c->arguments.end(), [this](const expression_ptr& a) { makeup made; return flat(a.get(), made); });
			}
			default: return false;
		}
	}
	bool over_vectors(const expression* e) const {
		bool found = false;
		operands(e, [&](const expression* x) { found = found || math::is_vec_type(kind_of(x, true)); });
		return found;
	}
	void survey(const expression* e, behind& b) const {
		stack_.guard(e->location);
		makeup m;
		if (row_over(e)) {
			b.rows += over_vectors(e);
			operands(e, [&](const expression* x) { survey(x, b); });
		} else if (cand_of(e) < 0 && !flat(e, m)) {
			++b.values;
			const vk kind = kind_of(e, true);
			b.failed = b.failed || !(math::is_vec_type(kind) || number(kind)) || has_store(e, true);
		}
	}
	expression_ptr apart(const expression_ptr& e, behind& b, std::vector<declaration_ptr>& out) {
		stack_.guard(e->location);
		if (b.values == 0 || b.failed || cand_of(e.get()) >= 0) return e;
		const auto part = [&](const expression_ptr& x) { return apart(x, b, out); };
		if (row_over(e.get())) {
			expression_ptr result;
			bool quiet_row = !math::integral(kind_of(e.get(), true));   // a float division raises nothing
			if (e->get_type() == node_type::binary_expr) {
				auto copy = std::make_shared<binary_expr>(*static_cast<const binary_expr*>(e.get()));
				copy->left = part(copy->left);
				copy->right = part(copy->right);
				result = copy;
			} else if (e->get_type() == node_type::unary_expr) {
				auto copy = std::make_shared<unary_expr>(*static_cast<const unary_expr*>(e.get()));
				copy->operand = part(copy->operand);
				result = copy;
			} else {
				auto copy = std::make_shared<call_expr>(*static_cast<const call_expr*>(e.get()));
				auto callee = std::make_shared<member_expr>(*static_cast<const member_expr*>(copy->callee.get()));
				const math_fn fn = callee->is_static ? math_intrinsic_for_call(callee.get()) : math_fn::none;
				if (!callee->is_static) callee->object = part(callee->object);
				for (expression_ptr& a : copy->arguments) a = part(a);
				quiet_row = quiet_row && (makes_vector(fn) || quiet(fn));
				copy->callee = callee;
				result = copy;
			}
			b.failed = b.failed || (b.values != 0 && !quiet_row);   // it may raise ahead of what is still to run
			return result;
		}
		makeup m;
		const bool runs = !flat(e.get(), m);
		if (e->get_type() == node_type::literal_expr) return e;
		b.values -= runs;
		const source_location& loc = e->location;
		const size_t at = out.size();
		if (values_.size() == at) values_.push_back(next_slot_++);
		auto [id, view] = sym_.intern_anywhere("$q" + std::to_string(at));
		stmt_ctx none;
		auto d = std::make_shared<variable_decl>(loc, t_var_, view, id, is_place(e.get()) ? as_written(e, true) : expr(e, none));
		d->slot_index = values_[at];
		out.push_back(d);
		auto name = ident(d->slot_index, id, view, loc);
		name->noted = static_cast<uint8_t>(static_cast<uint8_t>(kind_of(e.get(), true)) | ast_node::noted_place);
		return name;
	}
	// rows: how many operations on whole vectors make it worth that
	expression_ptr apart(const expression_ptr& e, size_t rows, std::vector<declaration_ptr>& out) {
		behind b;
		if (!e || plain_ || guard_ || !an_.vectors) return e;
		survey(e.get(), b);
		if (b.values == 0 || b.failed || b.rows < (math::is_vec_type(kind_of(e.get(), true)) ? rows : std::min<size_t>(rows, 1))) return e;
		std::vector<declaration_ptr> ahead;
		expression_ptr result = apart(e, b, ahead);
		if (b.failed) return e;
		for (declaration_ptr& d : ahead) out.push_back(std::move(d));
		return result;
	}

	void open(guard& g) {
		guard_ = &g;
		raises_ = false;
		for (const bool integral : {false, true}) g.words[integral] = words_next_[integral];
	}
	// a guard that lowers nothing gives its slots back
	bool close(guard& g, bool lowers) {
		if (!std::exchange(guard_, nullptr)) return lowers;
		lowers = lowers && !g.failed;
		for (const bool integral : {false, true}) {
			if (lowers) words_used_[integral] = std::max(words_used_[integral], words_next_[integral]);
			else words_next_[integral] = g.words[integral];
		}
		return lowers;
	}
	// every step ahead held: the guard's condition. A vector read for one component loads that one
	expression_ptr held(guard& g, const source_location& loc) {
		for (const guard::read& r : g.reads) {
			if (!noted_vector(r.place) || (r.comps & (r.comps - 1)) != 0) continue;
			size_t k = 0;
			while (!(r.comps >> k & 1)) ++k;
			auto* step = static_cast<call_expr*>(g.steps[r.step].get());
			step->arguments[1] = lit_int(static_cast<int64_t>(noted_kind(r.place)) | static_cast<int64_t>(k + 1) << 8, loc);
			step->arguments[2] = word(r.slot + k, loc);
		}
		expression_ptr all;
		for (const expression_ptr& step : g.steps) all = all ? bin(all, token_type::ampersand_ampersand, step, loc) : step;
		return all;
	}
	void under(guard& g, std::vector<declaration_ptr> then, std::vector<declaration_ptr> written, std::vector<declaration_ptr>& out, const source_location& loc) {
		out.push_back(std::make_shared<statement_decl>(loc, std::make_shared<if_stmt>(loc, held(g, loc), std::make_shared<block_stmt>(loc, std::move(then)), std::make_shared<block_stmt>(loc, std::move(written)))));
	}
	// Under a guard: a place's own slot; else e whole under one of its own. null: neither
	JAI_NOINLINE expression_ptr read_ahead(const expression_ptr& e, stmt_ctx& ctx, bool place) {
		if (guard_) {
			if (!is_place(e.get())) return nullptr;
			if (class_of_kind(noted_kind(e.get())) == c_unknown) { guard_->failed = true; return e; }
			const size_t at = read_place(e, 1);
			return at == SIZE_MAX ? e : word(at, e->location);
		}
		makeup m;
		if (settled_ || !an_.vectors || is_place(e.get()) || !flat(e.get(), m)) return nullptr;
		if (!m.vectors) return e;
		if (!m.ahead()) {   // nor has a part of it anything to read ahead: none is asked
			settled_ = true;
			expression_ptr result = expr(e, ctx, place);
			settled_ = false;
			return result;
		}
		guard g;
		open(g);
		stmt_ctx none;
		expression_ptr value = expr(e, none);
		// the constructor that makes one vector of its components costs more than one operation on whole ones
		if (!close(g, g.rows > 1 || !math::is_vec_type(kind_of(e.get(), true)))) return nullptr;
		return g.steps.empty() ? value : std::make_shared<ternary_expr>(e->location, held(g, e->location), value, as_written(e));
	}

	// a by-value range variable over vectors the body keeps lowered: the loop binds the element by const reference and the body opens with
	// the variable's components read through it (or, when a store needs the box, the variable declared from them as well)
	statement_ptr lowered_range(const range_for_stmt& r, const candidate& c, expression_ptr container, statement_ptr body) {
		const source_location& loc = r.location;
		auto [id, view] = sym_.intern_anywhere("$r" + std::to_string(temp_serial_++));
		const size_t slot = next_slot_++;
		const expression_ptr ref = ident(slot, id, view, loc);
		std::vector<declaration_ptr> list;
		for (size_t k = 0; k < math::dims(c.kind); ++k) list.push_back(landed(math::integral(c.kind), comp_ident(c, k, loc), loc));
		guard g;
		g.steps.push_back(words(ref, c.kind, comp_ident(c, 0, loc), loc));
		std::vector<declaration_ptr> written;
		auto as_declared = std::make_shared<variable_decl>(loc, c.range_type, r.variable_name, r.variable_name_id, std::make_shared<identifier_expr>(*static_cast<const identifier_expr*>(ref.get())));
		as_declared->slot_index = r.variable_slot_index;
		written.push_back(as_declared);
		unpack(c, false, written, loc);
		under(g, {}, std::move(written), list, loc);
		if (c.needs_box) {
			auto d = std::make_shared<variable_decl>(loc, c.range_type, r.variable_name, r.variable_name_id, rebox_cand(c, loc));
			d->slot_index = r.variable_slot_index;
			list.push_back(d);
		}
		statement_ptr opened;
		if (body && body->get_type() == node_type::block_stmt) {
			auto nb = std::make_shared<block_stmt>(*static_cast<const block_stmt*>(body.get()));
			for (auto& d : nb->declarations) list.push_back(std::move(d));
			nb->declarations = std::move(list);
			opened = nb;
		} else {
			if (body) list.push_back(std::make_shared<statement_decl>(loc, body));
			opened = std::make_shared<block_stmt>(loc, std::move(list));
		}
		auto copy = std::make_shared<range_for_stmt>(r);
		copy->container = std::move(container);
		copy->body = std::move(opened);
		copy->is_reference = true;
		copy->is_const = true;
		copy->variable_name = view;
		copy->variable_name_id = id;
		copy->variable_slot_index = slot;
		return copy;
	}

	bool vec_binary(const binary_expr* b, vform& f, stmt_ctx& ctx) {
		const token_type t = b->op.type;
		if (t != token_type::plus && t != token_type::minus && t != token_type::star && t != token_type::slash && t != token_type::percent) return false;
		vform l, r;
		uint8_t cls = c_unknown;
		expression_ptr s;
		const bool lv = vec_of(b->left, l, ctx);
		if (!lv && !row_scalar(b->left, cls, s)) return false;
		const bool rv = vec_of(b->right, r, ctx);
		if (!rv && (!lv || !row_scalar(b->right, cls, s))) return false;
		return vec_row(t, lv ? &l : nullptr, rv ? &r : nullptr, cls, s, b->location, f, ctx);
	}

	// `l op r` over forms (a null form: that side is the scalar s, of class scls)
	bool vec_row(token_type t, vform* l, vform* r, uint8_t scls, const expression_ptr& s, const source_location& loc, vform& f, stmt_ctx& ctx) {
		if (guard_) ++guard_->rows;
		const vform& v = l ? *l : *r;
		const vk kind = v.kind;
		if (l && r && l->kind != r->kind) return false;
		const bool integral = math::integral(kind);
		if (t == token_type::percent && !integral) return false;
		if (!(l && r) && integral && scls != c_int) return false;   // the row's invalid operands: keep the boxed text
		f = vform{};
		f.kind = kind; f.n = v.n;
		if (l) f.merge(*l);
		if (r) f.merge(*r);
		if (integral) {
			// the int64 operation over int32 components; a scalar side narrows to int32 first, as the kernel's row does
			expression_ptr s32 = (l && r) ? nullptr : i32(s, true, loc);
			if (!guard_ || (!(l && r) && !s32)) return false;
			const bool divides = t == token_type::slash || t == token_type::percent;
			for (size_t k = 0; divides && k < (r ? f.n : 1); ++k) guard_->steps.push_back(bin(r ? r->c[k] : s32, token_type::bang_equal, lit_int(0, loc), loc));
			for (size_t k = 0; k < f.n; ++k) f.c[k] = bin(l ? l->c[k] : s32, t, r ? r->c[k] : s32, loc);
			return t == token_type::percent || fits(f, loc);
		}
		expression_ptr s32 = (l && r) ? nullptr : f32(s, loc);
		if (s32 && !simple(s32) && hoists(ctx)) s32 = temp(false, s32, ctx, loc);   // a pure scalar narrows once per statement
		for (size_t k = 0; k < f.n; ++k) f.c[k] = f32(bin(l ? l->c[k] : s32, t, r ? r->c[k] : s32, loc), loc);
		return true;
	}
	// an ivec's components computed in int64, each held to int32
	bool fits(vform& f, const source_location& loc) {
		for (size_t k = 0; math::integral(f.kind) && k < f.n; ++k) if (!(f.c[k] = i32(f.c[k], true, loc))) return false;
		return true;
	}

	JAI_NOINLINE bool vec_call(const call_expr* c, vform& f, stmt_ctx& ctx) {
		if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
		auto* m = static_cast<const member_expr*>(c->callee.get());
		const source_location& loc = c->location;
		if (guard_) guard_->rows += 2;
		if (!m->is_static) {
			// a vector method: the free function with the receiver first
			vform recv;
			if (!vec_of(m->object, recv, ctx)) return false;
			const math_fn fn = vec_method_fn(recv.kind, m->member);
			if (fn == math_fn::none || c->arguments.size() != vec_method_arity(fn, recv.kind)) return false;
			return geometry_vector(fn, recv, c->arguments, 0, loc, f, ctx);
		}
		const math_fn fn = math_intrinsic_for_call(m);
		if (!math_arity_accepts(fn, c->arguments.size())) return false;   // the boxed call raises the table's text
		switch (fn) {
			case math_fn::vec2_: case math_fn::vec3_: case math_fn::vec4_: case math_fn::ivec2_: case math_fn::ivec3_: case math_fn::color_:
				return vec_ctor(fn, c, f, ctx);
			case math_fn::floor_: case math_fn::ceil_: case math_fn::round_: case math_fn::abs_: case math_fn::min_: case math_fn::max_:
			case math_fn::clamp_: case math_fn::lerp_: case math_fn::mix_: case math_fn::unmix_: case math_fn::remap_: case math_fn::mix_in_:
			case math_fn::mix_out_: case math_fn::mix_in_out_: case math_fn::mix_out_in_: case math_fn::unmix_in_: case math_fn::unmix_out_:
			case math_fn::unmix_in_out_: case math_fn::unmix_out_in_:
				return vec_family(fn, c, f, ctx);
			case math_fn::mix_rgb_: return vec_mix_rgb(c, f, ctx);
			case math_fn::from_angle_: {
				// (cos, sin), each times the length when one is given: the angle and the length are pure, read once per component
				uint8_t cls = c_unknown;
				expression_ptr angle, length;
				if (!row_scalar(c->arguments[0], cls, angle) || (cls != c_int && cls != c_float)) return false;
				if (c->arguments.size() == 2 && (!row_scalar(c->arguments[1], cls, length) || (cls != c_int && cls != c_float))) return false;
				f = vform{}; f.kind = vk::jai_vec2_type; f.n = 2;
				expression_ptr cs = math_call("cos", {angle}, loc), sn = math_call("sin", {angle}, loc);
				f.c[0] = f32(length ? bin(cs, token_type::star, length, loc) : cs, loc);
				f.c[1] = f32(length ? bin(sn, token_type::star, length, loc) : sn, loc);
				return true;
			}
			case math_fn::normalize_: case math_fn::cross_: case math_fn::perpendicular_: case math_fn::reflect_: case math_fn::project_: case math_fn::rotate_:
			case math_fn::rotate_around_: {
				if (c->arguments.empty()) return false;
				vform first;
				if (!vec_of(c->arguments[0], first, ctx)) return false;
				return geometry_vector(fn, first, c->arguments, 1, loc, f, ctx);
			}
			default: return false;
		}
	}

	JAI_NOINLINE bool vec_ctor(math_fn fn, const call_expr* c, vform& f, stmt_ctx& ctx) {
		const vk kind = fn == math_fn::vec2_ ? vk::jai_vec2_type : fn == math_fn::vec3_ ? vk::jai_vec3_type : fn == math_fn::vec4_ ? vk::jai_vec4_type
		              : fn == math_fn::color_ ? vk::jai_color_type : fn == math_fn::ivec2_ ? vk::jai_ivec2_type : vk::jai_ivec3_type;
		const size_t n = math::dims(kind), argc = c->arguments.size();
		const bool integral = math::integral(kind), color = math::is_color(kind);
		const source_location& loc = c->location;
		f = vform{}; f.kind = kind; f.n = n;
		if (argc == 0) {
			for (size_t k = 0; k < n; ++k) f.c[k] = integral ? lit_int(0, loc) : lit_float(color ? 1.0 : 0.0, loc);
			return true;
		}
		if (argc == 1) {   // a vector of the same dimensions (color only from a color), converted
			vform v;
			if (!vec_of(c->arguments[0], v, ctx) || v.n != n || math::is_color(v.kind) != color) return false;
			f.merge(v);
			return convert_into(v, kind, loc, f);
		}
		if (argc > n || (color && argc != 3 && argc != 4)) return false;
		size_t at = 0;
		bool effects = false;
		vform head;
		if (!color && vec_of(c->arguments[0], head, ctx)) {   // (v, scalars...): a narrower vector of the family completed by scalars
			const vk narrow = math::family_kind(integral, head.n);
			if (head.n >= n || head.n + (argc - 1) != n || narrow == vk::jai_invalid_type || math::is_color(head.kind)) return false;
			vform conv; conv.kind = narrow; conv.n = head.n;
			if (!convert_into(head, narrow, loc, conv)) return false;
			f.merge(head);
			f.sensitive += conv.sensitive;
			for (size_t k = 0; k < head.n; ++k) f.c[k] = conv.c[k];
			at = head.n;
		} else if (!color && argc < 2) {
			return false;
		}
		for (size_t a = at == 0 ? 0 : 1; a < argc; ++a, ++at) {
			const expression_ptr& arg = c->arguments[a];
			uint8_t cls = scalar_class(arg.get());
			if (cls == c_unknown) return false;   // a non-number is the constructor's text: keep the boxed call
			if (integral) {
				expression_ptr v;
				if (cls == c_bool || !row_scalar(arg, cls, v) || !(f.c[at] = i32(v, cls == c_int, loc))) return false;
				continue;
			}
			if (!pure_scalar(arg.get())) effects = true;
			f.c[at] = f32(scalar_expr(arg), loc);
		}
		for (; at < n; ++at) f.c[at] = integral ? lit_int(0, loc) : lit_float(color ? 1.0 : 0.0, loc);
		if (effects) { ++f.sensitive; raises_ = true; }
		return true;
	}

	// v's components as kind `to`: the same kind passes, an ivec widens through f32$, and the constructor's vector argument
	// narrows; a slot takes no narrowing, so its store stays boxed and raises the slot's text
	bool slot_convert_into(const vform& v, vk to, const source_location& loc, vform& f) {
		return !math::narrows(v.kind, to) && convert_into(v, to, loc, f);
	}
	bool convert_into(const vform& v, vk to, const source_location& loc, vform& f) {
		if (!math::converts(v.kind, to)) return false;
		f.kind = to; f.n = v.n;
		for (size_t k = 0; k < v.n; ++k) {
			f.c[k] = v.kind == to ? v.c[k] : math::integral(to) ? i32(v.c[k], false, loc) : f32(v.c[k], loc);
			if (!f.c[k]) return false;
		}
		return true;
	}

	JAI_NOINLINE bool vec_family(math_fn fn, const call_expr* c, vform& f, stmt_ctx& ctx) {
		const size_t argc = c->arguments.size();
		if (argc == 0 || argc > 5 || !math_arity_accepts(fn, argc)) return false;
		const source_location& loc = c->location;
		vform vs[5];
		bool is_vec[5] = {false, false, false, false, false};
		bool whole[5] = {false, false, false, false, false};
		expression_ptr sc[5];
		size_t dims = 0;
		bool any_color = false, all_color = true, all_integral = true;
		f = vform{};
		for (size_t a = 0; a < argc; ++a) {
			if (vec_of(c->arguments[a], vs[a], ctx)) {
				is_vec[a] = true;
				if (dims != 0 && vs[a].n != dims) return false;
				dims = vs[a].n;
				any_color = any_color || math::is_color(vs[a].kind);
				all_color = all_color && math::is_color(vs[a].kind);
				whole[a] = math::integral(vs[a].kind);
				f.merge(vs[a]);
			} else {
				uint8_t cls = c_unknown;
				if (!row_scalar(c->arguments[a], cls, sc[a]) || (cls != c_int && cls != c_float)) return false;
				whole[a] = cls == c_int;
			}
			all_integral = all_integral && whole[a];
		}
		if (dims == 0) return false;
		if (any_color) {
			switch (fn) {
				case math_fn::lerp_: case math_fn::mix_: case math_fn::mix_in_: case math_fn::mix_out_: case math_fn::mix_in_out_: case math_fn::mix_out_in_: return false;   // OKLab
				default: break;
			}
			if (!all_color) return false;
		}
		const bool exact = all_integral && (fn == math_fn::abs_ || fn == math_fn::min_ || fn == math_fn::max_ || fn == math_fn::clamp_);
		f.kind = any_color ? vk::jai_color_type : math::family_kind(exact, dims);
		f.n = dims;
		// a float row computes in binary64, an int among its operands too: a pick (min, max, clamp) would keep it an int
		const auto widened = [&](const expression_ptr& x) {
			return x->get_type() == node_type::literal_expr ? lit_float(static_cast<double>(static_cast<const literal_expr*>(x.get())->value.unchecked_as_int()), loc) : bin(x, token_type::star, lit_float(1.0, loc), loc);
		};
		for (size_t a = 0; a < argc; ++a) {
			if (is_vec[a]) continue;
			if (!exact && whole[a]) sc[a] = widened(sc[a]);
			if (!simple(sc[a]) && hoists(ctx)) sc[a] = temp(exact, sc[a], ctx, loc);
		}
		for (size_t k = 0; k < dims; ++k) {
			std::vector<expression_ptr> args;
			for (size_t a = 0; a < argc; ++a) args.push_back(!is_vec[a] ? sc[a] : !exact && whole[a] ? widened(vs[a].c[k]) : vs[a].c[k]);
			f.c[k] = math_call(static_cast<const member_expr*>(c->callee.get())->member, std::move(args), loc);
			if (!exact) f.c[k] = f32(f.c[k], loc);
		}
		return fits(f, loc);
	}

	// math::mix_rgb(a, b, t): each channel a + (b - a) * t in binary64 and one rounding to binary32, alpha alike (color_math::blend's rgb row)
	JAI_NOINLINE bool vec_mix_rgb(const call_expr* c, vform& f, stmt_ctx& ctx) {
		const source_location& loc = c->location;
		vform a, b;
		if (!vec_of(c->arguments[0], a, ctx) || !vec_of(c->arguments[1], b, ctx) || !math::is_color(a.kind) || !math::is_color(b.kind)) return false;
		uint8_t cls = c_unknown;
		expression_ptr w;
		if (!row_scalar(c->arguments[2], cls, w) || (cls != c_int && cls != c_float)) return false;
		if (!simple_form(a) || !simple_form(b)) {
			if (!hoists(ctx) || a.sensitive + b.sensitive != 0) return false;
			if (!materialize(a, ctx, loc) || !materialize(b, ctx, loc)) return false;
		}
		if (!simple(w) && hoists(ctx)) w = temp(false, w, ctx, loc);
		f = vform{};
		f.merge(a); f.merge(b);
		f.kind = vk::jai_color_type; f.n = 4;
		for (size_t k = 0; k < 4; ++k) f.c[k] = f32(bin(a.c[k], token_type::plus, bin(bin(b.c[k], token_type::minus, a.c[k], loc), token_type::star, w, loc), loc), loc);
		return true;
	}

	// normalize, cross (3D) and perpendicular; `first` is the receiver or the first argument, the rest from `args` at `from`
	JAI_NOINLINE bool geometry_vector(math_fn fn, vform first, const std::vector<expression_ptr>& args, size_t from, const source_location& loc, vform& f, stmt_ctx& ctx) {
		if (math::is_color(first.kind)) return false;
		f = vform{};
		switch (fn) {
			case math_fn::perpendicular_: {
				if (first.n != 2 || args.size() != from) return false;
				f.merge(first);
				f.kind = first.kind; f.n = 2;
				f.c[0] = neg(first.c[1], loc);
				f.c[1] = first.c[0];
				return fits(f, loc);
			}
			case math_fn::normalize_: {
				if (args.size() != from || !hoists(ctx) || first.sensitive != 0) return false;
				widen(first);
				if (!materialize(first, ctx, loc)) return false;
				f.merge(first);
				f.kind = family(first.kind); f.n = first.n;
				expression_ptr len = temp(false, math_call("sqrt", {dot_expr(first, first, loc)}, loc), ctx, loc);
				for (size_t k = 0; k < f.n; ++k) {
					auto nonzero = bin(len, token_type::bang_equal, lit_float(0.0, loc), loc);
					f.c[k] = std::make_shared<ternary_expr>(loc, nonzero, f32(bin(first.c[k], token_type::slash, len, loc), loc), lit_float(0.0, loc));
				}
				return true;
			}
			case math_fn::reflect_: case math_fn::project_: {
				// d = dot(v, n); v - 2 d n (reflect) | d = dot(b, b); b * (dot(a, b) / d), zero when d is (project)
				if (args.size() != from + 1 || !hoists(ctx) || first.sensitive != 0) return false;
				vform second;
				if (!vec_of(args[from], second, ctx) || second.n != first.n || math::is_color(second.kind) || second.sensitive != 0) return false;
				widen(first); widen(second);
				if (!materialize(first, ctx, loc) || !materialize(second, ctx, loc)) return false;
				f.merge(first); f.merge(second);
				f.kind = family(first.kind); f.n = first.n;
				if (fn == math_fn::reflect_) {
					expression_ptr d = temp(false, dot_expr(first, second, loc), ctx, loc);
					for (size_t k = 0; k < f.n; ++k) f.c[k] = f32(bin(first.c[k], token_type::minus, bin(bin(lit_float(2.0, loc), token_type::star, d, loc), token_type::star, second.c[k], loc), loc), loc);
					return true;
				}
				expression_ptr d = temp(false, dot_expr(second, second, loc), ctx, loc);
				auto nonzero = [&] { return bin(d, token_type::bang_equal, lit_float(0.0, loc), loc); };
				expression_ptr s = temp(false, std::make_shared<ternary_expr>(loc, nonzero(), bin(dot_expr(first, second, loc), token_type::slash, d, loc), lit_float(0.0, loc)), ctx, loc);
				for (size_t k = 0; k < f.n; ++k) f.c[k] = std::make_shared<ternary_expr>(loc, nonzero(), f32(bin(second.c[k], token_type::star, s, loc), loc), lit_float(0.0, loc));
				return true;
			}
			case math_fn::rotate_: {
				// vec2: (x cos - y sin, x sin + y cos); vec3: Rodrigues about the normalized axis, the vector itself about a zero axis
				const bool three = first.n == 3;
				if (!hoists(ctx) || first.sensitive != 0 || args.size() != from + (three ? 2 : 1) || (first.n != 2 && !three)) return false;
				vform axis;
				if (three && (!vec_of(args[from], axis, ctx) || axis.n != 3 || math::is_color(axis.kind) || axis.sensitive != 0)) return false;
				uint8_t cls = c_unknown;
				expression_ptr angle;
				if (!row_scalar(args[args.size() - 1], cls, angle) || (cls != c_int && cls != c_float)) return false;
				widen(first);
				if (!materialize(first, ctx, loc)) return false;
				if (three) { widen(axis); if (!materialize(axis, ctx, loc)) return false; f.merge(axis); }
				f.merge(first);
				f.kind = family(first.kind); f.n = first.n;
				expression_ptr cs = temp(false, math_call("cos", {angle}, loc), ctx, loc);
				expression_ptr sn = temp(false, math_call("sin", {angle}, loc), ctx, loc);
				if (!three) {
					f.c[0] = f32(bin(bin(first.c[0], token_type::star, cs, loc), token_type::minus, bin(first.c[1], token_type::star, sn, loc), loc), loc);
					f.c[1] = f32(bin(bin(first.c[0], token_type::star, sn, loc), token_type::plus, bin(first.c[1], token_type::star, cs, loc), loc), loc);
					return true;
				}
				expression_ptr len = temp(false, math_call("sqrt", {dot_expr(axis, axis, loc)}, loc), ctx, loc);
				auto nonzero = [&] { return bin(len, token_type::bang_equal, lit_float(0.0, loc), loc); };
				expression_ptr k[3];
				for (size_t c = 0; c < 3; ++c) k[c] = temp(false, std::make_shared<ternary_expr>(loc, nonzero(), bin(axis.c[c], token_type::slash, len, loc), lit_float(0.0, loc)), ctx, loc);
				expression_ptr kv = temp(false, bin(bin(bin(k[0], token_type::star, first.c[0], loc), token_type::plus, bin(k[1], token_type::star, first.c[1], loc), loc), token_type::plus, bin(k[2], token_type::star, first.c[2], loc), loc), ctx, loc);
				static constexpr size_t p[3] = {1, 2, 0}, q[3] = {2, 0, 1};
				for (size_t c = 0; c < 3; ++c) {
					auto kx = bin(bin(k[p[c]], token_type::star, first.c[q[c]], loc), token_type::minus, bin(k[q[c]], token_type::star, first.c[p[c]], loc), loc);
					auto turned = bin(bin(bin(first.c[c], token_type::star, cs, loc), token_type::plus, bin(kx, token_type::star, sn, loc), loc), token_type::plus,
					                  bin(bin(k[c], token_type::star, kv, loc), token_type::star, bin(lit_float(1.0, loc), token_type::minus, cs, loc), loc), loc);
					f.c[c] = std::make_shared<ternary_expr>(loc, nonzero(), f32(turned, loc), f32(first.c[c], loc));
				}
				return true;
			}
			case math_fn::rotate_around_: {
				// d = v - pivot; pivot + (d.x cos - d.y sin, d.x sin + d.y cos)
				if (!hoists(ctx) || first.sensitive != 0 || first.n != 2 || args.size() != from + 2) return false;
				vform pivot;
				if (!vec_of(args[from], pivot, ctx) || pivot.n != 2 || math::is_color(pivot.kind) || pivot.sensitive != 0) return false;
				uint8_t cls = c_unknown;
				expression_ptr angle;
				if (!row_scalar(args[from + 1], cls, angle) || (cls != c_int && cls != c_float)) return false;
				widen(first); widen(pivot);
				if (!materialize(first, ctx, loc) || !materialize(pivot, ctx, loc)) return false;
				f.merge(first); f.merge(pivot);
				f.kind = family(first.kind); f.n = 2;
				expression_ptr cs = temp(false, math_call("cos", {angle}, loc), ctx, loc);
				expression_ptr sn = temp(false, math_call("sin", {angle}, loc), ctx, loc);
				expression_ptr dx = temp(false, bin(first.c[0], token_type::minus, pivot.c[0], loc), ctx, loc);
				expression_ptr dy = temp(false, bin(first.c[1], token_type::minus, pivot.c[1], loc), ctx, loc);
				f.c[0] = f32(bin(pivot.c[0], token_type::plus, bin(bin(dx, token_type::star, cs, loc), token_type::minus, bin(dy, token_type::star, sn, loc), loc), loc), loc);
				f.c[1] = f32(bin(pivot.c[1], token_type::plus, bin(bin(dx, token_type::star, sn, loc), token_type::plus, bin(dy, token_type::star, cs, loc), loc), loc), loc);
				return true;
			}
			case math_fn::cross_: {
				if (args.size() != from + 1) return false;
				vform second;
				if (!vec_of(args[from], second, ctx) || second.n != first.n || first.n != 3 || math::is_color(second.kind)) return false;
				if (!simple_form(first) || !simple_form(second)) {
					if (!hoists(ctx) || first.sensitive + second.sensitive != 0) return false;
					if (!materialize(first, ctx, loc) || !materialize(second, ctx, loc)) return false;
				}
				f.merge(first); f.merge(second);
				const bool exact = math::integral(first.kind) && math::integral(second.kind);
				f.kind = exact ? vk::jai_ivec3_type : vk::jai_vec3_type; f.n = 3;
				static constexpr size_t p[3] = {1, 2, 0}, q[3] = {2, 0, 1};
				for (size_t k = 0; k < 3; ++k) {
					auto d = bin(bin(first.c[p[k]], token_type::star, second.c[q[k]], loc), token_type::minus, bin(first.c[q[k]], token_type::star, second.c[p[k]], loc), loc);
					f.c[k] = exact ? d : f32(d, loc);
				}
				return fits(f, loc);
			}
			default: return false;
		}
	}

	// a component read twice: a slot, a literal, or a widened one of those (evaluating it twice is exact and has no effect)
	static bool dupable(const expression_ptr& e) {
		if (simple(e)) return true;
		if (!e || e->get_type() != node_type::binary_expr) return false;
		auto* b = static_cast<const binary_expr*>(e.get());
		return b->op.type == token_type::star && simple(b->left) && b->right && b->right->get_type() == node_type::literal_expr;
	}
	static bool simple_form(const vform& v) {
		for (size_t k = 0; k < v.n; ++k) if (!dupable(v.c[k])) return false;
		return true;
	}
	// an ivec form read by a binary64 row: each component widened exactly (the kernel reads int32 components as doubles)
	static void widen(vform& v) {
		if (!math::integral(v.kind)) return;
		for (size_t k = 0; k < v.n; ++k) v.c[k] = bin(v.c[k], token_type::star, lit_float(1.0, v.c[k]->location), v.c[k]->location);
		v.kind = family(v.kind);
	}
	// every component that is not a slot or a literal lands in a temporary ahead of the statement (a pure form only)
	bool materialize(vform& v, stmt_ctx& ctx, const source_location& loc) {
		if (v.sensitive != 0) return false;
		for (size_t k = 0; k < v.n; ++k) {
			if (!simple(v.c[k])) v.c[k] = temp(math::integral(v.kind), v.c[k], ctx, loc);
		}
		return true;
	}
	// sum of the products in the kernel's order: ((a0 b0 + a1 b1) + a2 b2) ...
	expression_ptr dot_expr(const vform& a, const vform& b, const source_location& loc) {
		expression_ptr s = bin(a.c[0], token_type::star, b.c[0], loc);
		for (size_t k = 1; k < a.n; ++k) s = bin(s, token_type::plus, bin(a.c[k], token_type::star, b.c[k], loc), loc);
		return s;
	}

	// ---- scalar geometry: dot, length, length_squared, distance, distance_squared, the 2D cross, angle_between, angle ----
	JAI_NOINLINE expression_ptr geometry_scalar(const call_expr* c, stmt_ctx& ctx) {
		if (!c->callee || c->callee->get_type() != node_type::member_expr || noted_vector(c)) return nullptr;
		auto* m = static_cast<const member_expr*>(c->callee.get());
		const source_location& loc = c->location;
		math_fn fn;
		vform a, b;
		bool have_b = false;
		if (m->is_static) {
			fn = math_intrinsic_for_call(m);
			const size_t argc = c->arguments.size();
			const bool two = fn == math_fn::dot_ || fn == math_fn::distance || fn == math_fn::distance_squared || fn == math_fn::cross_ || fn == math_fn::angle_between_;
			const bool one = fn == math_fn::length_ || fn == math_fn::length_squared_ || fn == math_fn::angle_;
			if (!(two && argc == 2) && !(one && argc == 1)) return nullptr;
			if (!vec_of(c->arguments[0], a, ctx)) return nullptr;
			if (two) { if (!vec_of(c->arguments[1], b, ctx)) return nullptr; have_b = true; }
		} else {
			if (!vec_of(m->object, a, ctx)) return nullptr;
			fn = vec_method_fn(a.kind, m->member);
			if (fn == math_fn::none || c->arguments.size() != vec_method_arity(fn, a.kind)) return nullptr;
			if (fn == math_fn::dot_ || fn == math_fn::distance || fn == math_fn::cross_) {
				if (!vec_of(c->arguments[0], b, ctx)) return nullptr;
				have_b = true;
			} else if (fn != math_fn::length_ && fn != math_fn::length_squared_ && fn != math_fn::angle_) {
				return nullptr;
			}
		}
		if (math::is_color(a.kind) || (have_b && (math::is_color(b.kind) || b.n != a.n))) return nullptr;
		if ((fn == math_fn::cross_ || fn == math_fn::angle_) && a.n != 2) return nullptr;
		const bool exact = math::integral(a.kind) && (!have_b || math::integral(b.kind)) && fn != math_fn::length_ && fn != math_fn::distance && fn != math_fn::angle_between_ && fn != math_fn::angle_;
		if (!exact) { widen(a); if (have_b) widen(b); }
		const int operand_sensitive = a.sensitive + (have_b ? b.sensitive : 0);
		if (operand_sensitive > (exact ? 0 : 1)) return nullptr;
		// a component read twice must be a slot or a literal, or land in a temporary first
		const bool twice = fn == math_fn::length_ || fn == math_fn::length_squared_ || fn == math_fn::distance || fn == math_fn::distance_squared || fn == math_fn::cross_ || fn == math_fn::angle_;
		if (twice && (!simple_form(a) || (have_b && !simple_form(b)))) {
			if (!hoists(ctx) || operand_sensitive != 0) return nullptr;
			if (!materialize(a, ctx, loc) || (have_b && !materialize(b, ctx, loc))) return nullptr;
		}
		if (fn == math_fn::angle_between_) {
			// the lengths once, a zero one gives 0, else the clamped acos of the cosine (the kernel's order)
			if (!hoists(ctx) || operand_sensitive != 0) return nullptr;
			if (!materialize(a, ctx, loc) || !materialize(b, ctx, loc)) return nullptr;
			expression_ptr la = temp(false, math_call("sqrt", {dot_expr(a, a, loc)}, loc), ctx, loc);
			expression_ptr lb = temp(false, math_call("sqrt", {dot_expr(b, b, loc)}, loc), ctx, loc);
			auto zero = bin(bin(la, token_type::equal_equal, lit_float(0.0, loc), loc), token_type::pipe_pipe, bin(lb, token_type::equal_equal, lit_float(0.0, loc), loc), loc);
			auto cosine = bin(dot_expr(a, b, loc), token_type::slash, bin(la, token_type::star, lb, loc), loc);
			return std::make_shared<ternary_expr>(loc, zero, lit_float(0.0, loc), math_call("acos$", {cosine}, loc));
		}
		if (fn == math_fn::angle_) {
			// atan2(y, x) with a zero y read as +0, and 0 for the zero vector (the kernel's geometry::direction)
			auto is_zero = [&](const expression_ptr& comp) { return bin(comp, token_type::equal_equal, lit_float(0.0, loc), loc); };
			expression_ptr y = std::make_shared<ternary_expr>(loc, is_zero(a.c[1]), lit_float(0.0, loc), a.c[1]);
			return std::make_shared<ternary_expr>(loc, bin(is_zero(a.c[0]), token_type::ampersand_ampersand, is_zero(a.c[1]), loc), lit_float(0.0, loc), math_call("atan2", {y, a.c[0]}, loc));
		}
		switch (fn) {
			case math_fn::dot_: return dot_expr(a, b, loc);
			case math_fn::length_squared_: return dot_expr(a, a, loc);
			case math_fn::length_: return math_call("sqrt", {dot_expr(a, a, loc)}, loc);
			case math_fn::cross_: return bin(bin(a.c[0], token_type::star, b.c[1], loc), token_type::minus, bin(a.c[1], token_type::star, b.c[0], loc), loc);
			default: {   // distance, distance_squared: d = b - a, summed in the kernel's order
				vform d; d.n = a.n;
				for (size_t k = 0; k < a.n; ++k) d.c[k] = bin(b.c[k], token_type::minus, a.c[k], loc);
				expression_ptr s = bin(d.c[0], token_type::star, d.c[0], loc);
				for (size_t k = 1; k < a.n; ++k) s = bin(s, token_type::plus, bin(d.c[k], token_type::star, d.c[k], loc), loc);
				if (fn == math_fn::distance_squared) return s;
				return math_call("sqrt", {s}, loc);
			}
		}
	}

	// ---- expressions ----
	expression_ptr scalar_expr(const expression_ptr& e) {
		stmt_ctx none;
		return expr(e, none);
	}

	// A vector-looking expression: a lowered local, a math constructor, library or geometry call, a vector method, or an
	// operator over one of those
	bool vectorish(const expression* e) const {
		if (!e || plain_) return false;
		if (guard_ && is_place(e)) return noted_vector(e);
		switch (e->get_type()) {
			case node_type::identifier_expr: return cand_of(e) >= 0;
			case node_type::unary_expr: return static_cast<const unary_expr*>(e)->op.type == token_type::minus && vectorish(static_cast<const unary_expr*>(e)->operand.get());
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e);
				return vectorish(b->left.get()) || vectorish(b->right.get());
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e);
				if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
				auto* m = static_cast<const member_expr*>(c->callee.get());
				if (!m->is_static) return vectorish(m->object.get());
				return math_intrinsic_for_call(m) != math_fn::none;
			}
			default: return false;
		}
	}

	// A local in components, or one of them, as a call takes it: a value, which a T& does not bind but where the callee changed under a frame that runs
	JAI_NOINLINE expression_ptr argument(const expression_ptr& a, stmt_ctx& ctx) {
		const auto* part = a->get_type() == node_type::member_expr && !static_cast<const member_expr*>(a.get())->is_static ? static_cast<const member_expr*>(a.get()) : nullptr;
		const int cand = cand_of(part ? part->object.get() : a.get());
		if (cand < 0) return expr(a, ctx, true);
		const candidate& c = cands_[static_cast<size_t>(cand)];
		expression_ptr result = rebox_cand(c, a->location);
		static_cast<call_expr&>(*result).split_local = static_cast<uint8_t>(part ? 2 + math::component_of(c.kind, part->member) : 1);
		result->const_argument = a->const_argument;
		return result;
	}

	// place: who takes it may bind a reference to it, so a component of a place stays one
	expression_ptr expr(const expression_ptr& e, stmt_ctx& ctx, bool place = false) {
		if (!e) return e;
		const source_location& loc = e->location;
		stack_.guard(loc);
		const bool names = e->get_type() == node_type::member_expr || (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e.get())->op.type == token_type::left_bracket);
		if (!plain_ && !(place && names)) {
			if (auto ahead = read_ahead(e, ctx, place)) return ahead;
		}
		switch (e->get_type()) {
			case node_type::identifier_expr: {
				const int cand = cand_of(e.get());
				if (cand < 0) return e;
				return rebox_cand(cands_[static_cast<size_t>(cand)], loc);
			}
			case node_type::member_expr: {
				auto* m = static_cast<const member_expr*>(e.get());
				if (m->is_static) return e;
				const int cand = cand_of(m->object.get());
				if (cand >= 0) {
					const candidate& c = cands_[static_cast<size_t>(cand)];
					const int comp = math::component_of(c.kind, m->member);
					if (comp >= 0) return comp_ident(c, static_cast<size_t>(comp), loc);
				} else if (guard_ && is_place(m->object.get()) && noted_vector(m->object.get())) {
					const int comp = math::component_of(noted_kind(m->object.get()), m->member);
					const size_t at = comp < 0 ? SIZE_MAX : read_place(m->object, 1u << comp);
					if (at != SIZE_MAX) return word(at + static_cast<size_t>(comp), loc);
				} else if (vectorish(m->object.get())) {
					vform f;
					if (vec_of(m->object, f, ctx) && f.sensitive <= 1) {
						const int comp = math::component_of(f.kind, m->member);
						if (comp >= 0 && f.sensitive == 0) return f.c[comp];   // the other components are not evaluated: nothing they do may be lost
					}
				}
				auto obj = expr(m->object, ctx);
				if (obj == m->object) return e;
				auto copy = std::make_shared<member_expr>(*m);
				copy->object = obj;
				return copy;
			}
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e.get());
				if ((b->op.type == token_type::equal_equal || b->op.type == token_type::bang_equal) && (vectorish(b->left.get()) || vectorish(b->right.get()))) {
					vform l, r;
					stmt_ctx no_prelude;
					if (vec_of(b->left, l, no_prelude) && vec_of(b->right, r, no_prelude) && l.n == r.n && math::is_color(l.kind) == math::is_color(r.kind) &&
					    l.sensitive + r.sensitive == 0) {
						expression_ptr all = bin(l.c[0], token_type::equal_equal, r.c[0], loc);
						for (size_t k = 1; k < l.n; ++k) all = bin(all, token_type::ampersand_ampersand, bin(l.c[k], token_type::equal_equal, r.c[k], loc), loc);
						if (b->op.type == token_type::bang_equal) all = std::make_shared<unary_expr>(loc, op_token(token_type::bang, loc), all, false);
						return all;
					}
				}
				if (vectorish(e.get())) {
					if (auto whole = vector_value(e, ctx)) return whole;
				}
				auto l = expr(b->left, ctx);
				auto r = expr(b->right, ctx);
				raises_ = raises_ || (guard_ && !quiet(b));
				if (l == b->left && r == b->right) return e;
				auto copy = std::make_shared<binary_expr>(*b);
				copy->left = l; copy->right = r;
				return copy;
			}
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e.get());
				if (vectorish(e.get())) {
					if (auto whole = vector_value(e, ctx)) return whole;
				}
				auto o = expr(u->operand, ctx, u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus);
				raises_ = raises_ || (guard_ && scalar_class(e.get()) != c_float);
				if (o == u->operand) return e;
				auto copy = std::make_shared<unary_expr>(*u);
				copy->operand = o;
				return copy;
			}
			case node_type::call_expr: {
				auto* c = static_cast<const call_expr*>(e.get());
				if (vectorish(e.get())) {
					if (auto s = geometry_scalar(c, ctx)) return s;
					if (auto whole = vector_value(e, ctx)) return whole;
				}
				bool changed = false;
				expression_ptr callee = c->callee;
				if (c->callee && c->callee->get_type() == node_type::member_expr) {
					auto* m = static_cast<const member_expr*>(c->callee.get());
					if (!m->is_static) {
						auto obj = expr(m->object, ctx);
						if (obj != m->object) {
							auto mc = std::make_shared<member_expr>(*m);
							mc->object = obj;
							callee = mc;
							changed = true;
						}
					}
				} else if (c->callee) {
					callee = expr(c->callee, ctx);
					changed = callee != c->callee;
				}
				const math_fn library = c->callee && c->callee->get_type() == node_type::member_expr ? math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) : math_fn::none;
				std::vector<expression_ptr> args;
				args.reserve(c->arguments.size());
				for (const auto& a : c->arguments) {
					args.push_back(library == math_fn::none ? argument(a, ctx) : expr(a, ctx));
					if (args.back() != a) changed = true;
				}
				raises_ = raises_ || !quiet(library);
				if (!changed) return e;
				auto copy = std::make_shared<call_expr>(*c);
				copy->callee = callee;
				copy->arguments = std::move(args);
				return copy;
			}
			case node_type::assignment_expr: {
				auto* a = static_cast<const assignment_expr*>(e.get());
				auto t = expr(a->target, ctx, true), v = expr(a->value, ctx);
				if (t == a->target && v == a->value) return e;
				auto copy = std::make_shared<assignment_expr>(*a);
				copy->target = t; copy->value = v;
				return copy;
			}
			case node_type::ternary_expr: {
				auto* t = static_cast<const ternary_expr*>(e.get());
				stmt_ctx branch;   // a branch runs conditionally: nothing of it hoists
				auto c = expr(t->condition, ctx), th = expr(t->then_expression, branch, place), el = expr(t->else_expression, branch, place);
				if (c == t->condition && th == t->then_expression && el == t->else_expression) return e;
				auto copy = std::make_shared<ternary_expr>(*t);
				copy->condition = c; copy->then_expression = th; copy->else_expression = el;
				return copy;
			}
			case node_type::array_literal_expr: {
				auto* a = static_cast<const array_literal_expr*>(e.get());
				bool changed = false;
				std::vector<expression_ptr> el;
				for (const auto& x : a->elements) { el.push_back(expr(x, ctx)); if (el.back() != x) changed = true; }
				if (!changed) return e;
				auto copy = std::make_shared<array_literal_expr>(*a);
				copy->elements = std::move(el);
				return copy;
			}
			case node_type::map_literal_expr: {
				auto* mp = static_cast<const map_literal_expr*>(e.get());
				bool changed = false;
				std::vector<std::pair<expression_ptr, expression_ptr>> en;
				for (const auto& [k, v] : mp->entries) {
					auto nk = expr(k, ctx), nv = expr(v, ctx);
					if (nk != k || nv != v) changed = true;
					en.emplace_back(nk, nv);
				}
				if (!changed) return e;
				auto copy = std::make_shared<map_literal_expr>(*mp);
				copy->entries = std::move(en);
				return copy;
			}
			case node_type::new_expr: {
				auto* n = static_cast<const new_expr*>(e.get());
				bool changed = false;
				std::vector<expression_ptr> args;
				for (const auto& a : n->arguments) { args.push_back(argument(a, ctx)); if (args.back() != a) changed = true; }
				if (!changed) return e;
				auto copy = std::make_shared<new_expr>(*n);
				copy->arguments = std::move(args);
				return copy;
			}
			case node_type::cast_expr: {
				auto* c = static_cast<const cast_expr*>(e.get());
				auto o = expr(c->operand, ctx, c->by_reference);
				raises_ = raises_ || guard_;
				if (o == c->operand) return e;
				auto copy = std::make_shared<cast_expr>(*c);
				copy->operand = o;
				return copy;
			}
			case node_type::throw_expr: {
				auto* t = static_cast<const throw_expr*>(e.get());
				auto v = expr(t->value, ctx);
				if (v == t->value) return e;
				return std::make_shared<throw_expr>(t->location, v);
			}
			case node_type::yield_expr: {
				auto* y = static_cast<const yield_expr*>(e.get());
				auto v = expr(y->value, ctx);
				if (v == y->value) return e;
				return std::make_shared<yield_expr>(y->location, v);
			}
			case node_type::include_expr: {
				auto* in = static_cast<const include_expr*>(e.get());
				auto p = expr(in->path_expr, ctx);
				if (p == in->path_expr) return e;
				auto copy = std::make_shared<include_expr>(*in);
				copy->path_expr = p;
				return copy;
			}
			case node_type::import_expr: {
				auto* im = static_cast<const import_expr*>(e.get());
				bool changed = false;
				std::vector<expression_ptr> paths;
				for (const auto& a : im->path_exprs) { paths.push_back(expr(a, ctx)); if (paths.back() != a) changed = true; }
				if (!changed) return e;
				auto copy = std::make_shared<import_expr>(*im);
				copy->path_exprs = std::move(paths);
				return copy;
			}
			default: return e;   // no children (a lambda's init-captures read no lowered local: the analysis lets them escape)
		}
	}

	// What cannot raise: arithmetic over two known numbers, of which one is a float, but a division by what may be zero; the math library over numbers, but the
	// rows that hold their operands to ints
	static bool quiet(math_fn fn) {
		switch (fn) {
			case math_fn::min_: case math_fn::max_: case math_fn::pow_: case math_fn::atan2_: case math_fn::fmod_: case math_fn::hypot_: case math_fn::lerp_: case math_fn::mix_: return true;
			default: return fn != math_fn::abs_ && float_unary_row(fn);
		}
	}
	bool quiet(const binary_expr* b) {
		return scalar_class(b) == c_float && (b->op.type == token_type::plus || b->op.type == token_type::minus || b->op.type == token_type::star || b->op.type == token_type::slash);
	}

	// a whole vector the program needs as a value: its components rebuilt by the constructor; a mix_rgb needed whole stays the kernel's
	// call, since four channels rebuilt cost more than one blend
	expression_ptr vector_value(const expression_ptr& e, stmt_ctx& ctx) {
		if (whole_mix_rgb(e.get()) || made_of_numbers(e.get())) return nullptr;
		vform f;
		if (!vec_of(e, f, ctx) || f.sensitive > 1) return nullptr;
		return rebox(f.kind, f.c, e->location);
	}

	// ---- statements ----
	void stmt_into(const statement_ptr& s, std::vector<declaration_ptr>& out) {
		if (!s) { out.push_back(nullptr); return; }
		if (s->get_type() >= node_type::variable_decl) { decl_into(std::static_pointer_cast<declaration>(s), out); return; }
		switch (s->get_type()) {
			case node_type::expression_stmt: {
				auto* es = static_cast<const expression_stmt*>(s.get());
				std::vector<declaration_ptr> list;
				statement_expression(es->expression, list, s->location);
				if (list.size() == 1 && list[0]->get_type() == node_type::expression_decl &&
				    static_cast<expression_decl*>(list[0].get())->expression == es->expression) {
					out.push_back(std::make_shared<statement_decl>(s->location, s));
					return;
				}
				for (auto& d : list) out.push_back(std::move(d));
				return;
			}
			default: {
				std::vector<declaration_ptr> prelude;
				statement_ptr ns = statement_node(s, prelude);
				for (auto& d : prelude) out.push_back(std::move(d));
				out.push_back(std::make_shared<statement_decl>(s->location, ns));
				return;
			}
		}
	}

	statement_ptr statement_node(const statement_ptr& s, std::vector<declaration_ptr>& prelude) {
		stack_.guard(s->location);
		switch (s->get_type()) {
			case node_type::block_stmt: {
				auto* b = static_cast<const block_stmt*>(s.get());
				bool changed = false;
				auto list = block_list(b->declarations, &changed);
				if (!changed) return s;
				auto copy = std::make_shared<block_stmt>(*b);
				copy->declarations = std::move(list);
				return copy;
			}
			case node_type::if_stmt: {
				auto* i = static_cast<const if_stmt*>(s.get());
				stmt_ctx ctx; if (pure_statement(i->condition.get())) ctx.prelude = &prelude;
				auto c = expr(i->condition, ctx);
				auto th = stmt(i->then_statement), el = stmt(i->else_statement);
				if (c == i->condition && th == i->then_statement && el == i->else_statement) return s;
				auto copy = std::make_shared<if_stmt>(*i);
				copy->condition = c; copy->then_statement = th; copy->else_statement = el;
				return copy;
			}
			case node_type::while_stmt: {
				auto* w = static_cast<const while_stmt*>(s.get());
				stmt_ctx ctx;
				auto c = expr(w->condition, ctx);
				auto b = stmt(w->body);
				if (c == w->condition && b == w->body) return s;
				auto copy = std::make_shared<while_stmt>(*w);
				copy->condition = c; copy->body = b;
				return copy;
			}
			case node_type::for_stmt: {
				auto* f = static_cast<const for_stmt*>(s.get());
				declaration_ptr init = f->initializer;
				if (init) {
					std::vector<declaration_ptr> list;
					decl_into(init, list);
					if (list.size() == 1) init = list[0];
					else { for (size_t k = 0; k + 1 < list.size(); ++k) prelude.push_back(list[k]); init = list.back(); }
				}
				stmt_ctx ctx;
				auto c = expr(f->condition, ctx);
				stmt_ctx uctx;
				expression_ptr u = expr(f->update, uctx);
				auto b = stmt(f->body);
				if (init == f->initializer && c == f->condition && u == f->update && b == f->body) return s;
				auto copy = std::make_shared<for_stmt>(*f);
				copy->initializer = init; copy->condition = c; copy->update = u; copy->body = b;
				return copy;
			}
			case node_type::range_for_stmt: {
				auto* r = static_cast<const range_for_stmt*>(s.get());
				stmt_ctx ctx; if (pure_statement(r->container.get())) ctx.prelude = &prelude;
				auto c = expr(r->container, ctx);
				auto b = stmt(r->body);
				for (const candidate& lc : cands_) {
					if (lc.range == r && !lc.escaped) return lowered_range(*r, lc, std::move(c), std::move(b));
				}
				if (c == r->container && b == r->body) return s;
				auto copy = std::make_shared<range_for_stmt>(*r);
				copy->container = c; copy->body = b;
				return copy;
			}
			case node_type::return_stmt: {
				auto* r = static_cast<const return_stmt*>(s.get());
				const expression_ptr value = r->binds_reference ? r->value : apart(r->value, 2, prelude);
				stmt_ctx ctx; if (pure_statement(value.get())) ctx.prelude = &prelude;
				auto v = expr(value, ctx, r->binds_reference);
				if (v == r->value) return s;
				auto copy = std::make_shared<return_stmt>(*r);
				copy->value = v;
				return copy;
			}
			case node_type::try_stmt: {
				auto* t = static_cast<const try_stmt*>(s.get());
				auto tb = stmt(t->try_block), cb = stmt(t->catch_block);
				if (tb == t->try_block && cb == t->catch_block) return s;
				auto copy = std::make_shared<try_stmt>(*t);
				copy->try_block = tb; copy->catch_block = cb;
				return copy;
			}
			case node_type::switch_stmt: {
				auto* sw = static_cast<const switch_stmt*>(s.get());
				stmt_ctx ctx; if (pure_statement(sw->condition.get())) ctx.prelude = &prelude;
				auto cond = expr(sw->condition, ctx);
				bool changed = cond != sw->condition;
				std::vector<case_stmt_ptr> cases;
				for (const auto& c : sw->cases) {
					stmt_ctx none;
					auto v = expr(c->value, none);
					bool case_changed = v != c->value;
					std::vector<statement_ptr> body = case_body(c->body, &case_changed);
					if (case_changed) {
						auto cc = std::make_shared<case_stmt>(*c);
						cc->value = v; cc->body = std::move(body);
						cases.push_back(cc);
						changed = true;
					} else {
						cases.push_back(c);
					}
				}
				default_stmt_ptr def = sw->default_case;
				if (def) {
					bool dc = false;
					auto body = case_body(def->body, &dc);
					if (dc) { auto d = std::make_shared<default_stmt>(*def); d->body = std::move(body); def = d; changed = true; }
				}
				if (!changed) return s;
				auto copy = std::make_shared<switch_stmt>(*sw);
				copy->condition = cond; copy->cases = std::move(cases); copy->default_case = def;
				return copy;
			}
			case node_type::parallel_for_stmt: {   // the containers run here; the body is the worker's function and keeps its node
				auto* p = static_cast<const parallel_for_stmt*>(s.get());
				stmt_ctx none;
				auto c = expr(p->container, none);
				bool changed = c != p->container;
				std::vector<expression_ptr> extra;
				for (const auto& x : p->extra_containers) { extra.push_back(expr(x, none)); if (extra.back() != x) changed = true; }
				if (!changed) return s;
				auto copy = std::make_shared<parallel_for_stmt>(*p);
				copy->container = c; copy->extra_containers = std::move(extra);
				for (size_t j = 0; j < copy->const_loops.size(); ++j) {
					if (!p->const_loops[j]) { continue; }
					copy->const_loops[j] = copy->const_loop_over(j);
					copy->const_loops[j]->const_check = p->const_loops[j]->const_check;
				}
				return copy;
			}
			default: return s;   // no expression of its own (break, continue, fallthrough)
		}
	}

	// a case body holds statements only (no declarations): a rewrite into several becomes a block (its temporaries are its own)
	std::vector<statement_ptr> case_body(const std::vector<statement_ptr>& in, bool* changed) {
		std::vector<statement_ptr> out;
		for (const auto& st : in) {
			statement_ptr ns = stmt(st);
			if (ns != st) *changed = true;
			out.push_back(std::move(ns));
		}
		return out;
	}

	void decl_into(const declaration_ptr& d, std::vector<declaration_ptr>& out) {
		if (!d) { out.push_back(d); return; }
		switch (d->get_type()) {
			case node_type::variable_decl: {
				auto* v = static_cast<const variable_decl*>(d.get());
				for (size_t i = 0; i < cands_.size(); ++i) {
					const candidate& c = cands_[i];
					if (c.decl == v && !c.escaped) { lower_declaration(c, *v, out); return; }
				}
				stmt_ctx ctx;
				std::vector<declaration_ptr> prelude;
				const bool binds = v->type && v->type->base_type == vk::jai_reference_type;
				const expression_ptr value = binds ? v->initializer : apart(v->initializer, 2, out);
				if (pure_statement(value.get())) ctx.prelude = &prelude;
				auto init = expr(value, ctx, binds);
				for (auto& p : prelude) out.push_back(std::move(p));
				if (init == v->initializer) { out.push_back(d); return; }
				auto copy = std::make_shared<variable_decl>(*v);
				copy->initializer = init;
				out.push_back(copy);
				return;
			}
			case node_type::expression_decl: {
				auto* ed = static_cast<const expression_decl*>(d.get());
				std::vector<declaration_ptr> list;
				statement_expression(ed->expression, list, d->location);
				if (list.size() == 1 && list[0]->get_type() == node_type::expression_decl &&
				    static_cast<expression_decl*>(list[0].get())->expression == ed->expression) { out.push_back(d); return; }
				if (list.size() == 1 && list[0]->get_type() == node_type::expression_decl && ed->implicit_return) {
					auto copy = std::make_shared<expression_decl>(*ed);
					copy->expression = static_cast<expression_decl*>(list[0].get())->expression;
					out.push_back(copy);
					return;
				}
				for (auto& x : list) out.push_back(std::move(x));
				return;
			}
			case node_type::statement_decl: {
				auto* sd = static_cast<const statement_decl*>(d.get());
				const size_t before = out.size();
				stmt_into(sd->statement, out);
				if (out.size() == before + 1 && out.back()->get_type() == node_type::statement_decl &&
				    static_cast<statement_decl*>(out.back().get())->statement == sd->statement) {
					out.back() = d;   // unchanged: keep the node (and its check-mode attribute)
				} else if (sd->check_mode_attr != check_mode_attr_none && out.size() > before) {
					out[before]->check_mode_attr = sd->check_mode_attr;
				}
				return;
			}
			case node_type::destructuring_decl: {
				auto* dd = static_cast<const destructuring_decl*>(d.get());
				stmt_ctx ctx;
				auto init = expr(dd->initializer, ctx);
				if (init == dd->initializer) { out.push_back(d); return; }
				auto copy = std::make_shared<destructuring_decl>(*dd);
				copy->initializer = init;
				out.push_back(copy);
				return;
			}
			case node_type::include_decl: case node_type::import_decl: {
				const expression_ptr& path = d->get_type() == node_type::include_decl ? static_cast<const include_decl*>(d.get())->path_expr
				                                                                       : static_cast<const import_decl*>(d.get())->path_expr;
				stmt_ctx ctx;
				auto np = expr(path, ctx);
				if (np == path) { out.push_back(d); return; }
				if (d->get_type() == node_type::include_decl) {
					auto copy = std::make_shared<include_decl>(*static_cast<const include_decl*>(d.get()));
					copy->path_expr = np;
					out.push_back(copy);
				} else {
					auto copy = std::make_shared<import_decl>(*static_cast<const import_decl*>(d.get()));
					copy->path_expr = np;
					out.push_back(copy);
				}
				return;
			}
			default: out.push_back(d); return;   // nested functions, classes, namespaces: their own sites
		}
	}

	// `math::K v = e;`
	JAI_NOINLINE void lower_declaration(const candidate& c, const variable_decl& d, std::vector<declaration_ptr>& out) {
		const auto v = std::make_shared<variable_decl>(d);
		v->initializer = apart(d.initializer, 1, out);
		const source_location& loc = v->location;
		std::vector<declaration_ptr> prelude;
		stmt_ctx ctx;
		if (pure_statement(v->initializer.get())) ctx.prelude = &prelude;
		const auto declared = [&](expression_ptr init) {
			auto copy = std::make_shared<variable_decl>(*v);
			copy->initializer = std::move(init);
			return copy;
		};
		vform f, conv;
		guard g;
		if (opens(v->initializer.get())) open(g);
		if (close(g, vec_of(v->initializer, f, ctx) && slot_convert_into(f, c.kind, loc, conv) && conv.sensitive + f.sensitive <= 1)) {
			for (auto& p : prelude) out.push_back(std::move(p));
			if (g.steps.empty()) {
				for (size_t k = 0; k < math::dims(c.kind); ++k) out.push_back(comp_decl(c, k, conv.c[k], loc));
			} else {
				for (size_t k = 0; k < math::dims(c.kind); ++k) out.push_back(landed(math::integral(c.kind), comp_ident(c, k, loc), loc));
				std::vector<declaration_ptr> then, written{declared(as_written(v->initializer))};
				unpack(c, false, written, loc);
				if (is_place(v->initializer.get()) && f.kind == c.kind) static_cast<call_expr*>(g.steps[0].get())->arguments[2] = comp_ident(c, 0, loc);   // `K v = place;`: v's own slots
				else for (size_t k = 0; k < math::dims(c.kind); ++k) then.push_back(store(comp_ident(c, k, loc), conv.c[k], loc));
				under(g, std::move(then), std::move(written), out, loc);
			}
			if (c.needs_box) out.push_back(declared(rebox_cand(c, loc)));
			return;
		}
		// the declaration keeps its slot (the typed conversion and its texts), and the components unpack from it
		std::vector<declaration_ptr> prelude2;
		stmt_ctx ctx2;
		if (pure_statement(v->initializer.get())) ctx2.prelude = &prelude2;
		auto init = expr(v->initializer, ctx2);
		for (auto& p : prelude2) out.push_back(std::move(p));
		out.push_back(declared(init));
		unpack(c, true, out, loc);
	}

	// An expression in statement position: a store of a lowered local lowers here, anything else rewrites
	void statement_expression(const expression_ptr& e, std::vector<declaration_ptr>& out, const source_location& loc) {
		if (e && e->get_type() == node_type::assignment_expr) {
			auto* a = static_cast<const assignment_expr*>(e.get());
			const size_t rows = cand_of(a->target.get()) < 0 ? (is_place(a->target.get()) && noted_vector(a->target.get()) ? 1 : 2) : a->op.type == token_type::equal ? 1 : 0;
			if (const expression_ptr value = apart(a->value, rows, out); value != a->value) {
				auto copy = std::make_shared<assignment_expr>(*a);
				copy->value = value;
				statement_expression(copy, out, loc);
				return;
			}
			if (lower_store(a, out)) return;
		}
		std::vector<declaration_ptr> prelude;
		stmt_ctx ctx;
		if (pure_statement(e.get())) ctx.prelude = &prelude;
		auto ne = expr(e, ctx);
		for (auto& p : prelude) out.push_back(std::move(p));
		out.push_back(std::make_shared<expression_decl>(loc, ne));
	}

	// a store component by component is safe unless a later component reads a component stored before it
	// a component slot is the lowered function's own: only its identifiers read it (a callee cannot name it)
	static bool reads_slot(const expression* e, size_t slot) {
		if (!e) return false;
		switch (e->get_type()) {
			case node_type::identifier_expr: return static_cast<const identifier_expr*>(e)->binding.slot_index == slot;
			case node_type::lambda_expr: return true;
			default: {
				bool found = false;
				for_each_child_expression(e, [&](const expression* child) { found = found || reads_slot(child, slot); });
				return found;
			}
		}
	}
	static bool cross_reads(const vform& f, const candidate& c) {
		for (size_t j = 1; j < f.n; ++j) {
			for (size_t k = 0; k < j; ++k) if (reads_slot(f.c[j].get(), c.comp_slot[k])) return true;
		}
		return false;
	}

	static token_type base_op(token_type t) {
		switch (t) {
			case token_type::plus_equal: return token_type::plus;
			case token_type::minus_equal: return token_type::minus;
			case token_type::star_equal: return token_type::star;
			case token_type::slash_equal: return token_type::slash;
			case token_type::percent_equal: return token_type::percent;
			default: return token_type::eof;
		}
	}
	// kept: an object no name holds that a part is read from counts too, for it lives to the end of its statement (ast_node::result_kept)
	bool has_store(const expression* e, bool kept = false) const {
		if (!e) return false;
		stack_.guard(e->location);
		if (kept && e->result_kept && !noted_vector(e) && !number(noted_kind(e))) return true;
		switch (e->get_type()) {
			case node_type::assignment_expr: case node_type::import_expr: case node_type::include_expr: case node_type::yield_expr: return true;
			case node_type::unary_expr: {
				auto* u = static_cast<const unary_expr*>(e);
				if (u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus) return true;
				return has_store(u->operand.get(), kept);
			}
			default: {
				bool found = false;
				for_each_child_expression(e, [&](const expression* child) { found = found || has_store(child, kept); });
				return found;
			}
		}
	}

	// A store's target in nodes of its own, a computed index in a slot ahead of it; again: a second reading of such a one. null: an index that would run
	// ahead of what may raise
	expression_ptr reached(const expression_ptr& e, bool again = false) {
		stack_.guard(e->location);
		switch (e->get_type()) {
			case node_type::this_expr: return e;
			case node_type::identifier_expr: return as_written(e, true);
			case node_type::member_expr: {
				auto copy = std::make_shared<member_expr>(*static_cast<const member_expr*>(e.get()));
				copy->place_read = 0;
				copy->object = reached(copy->object, again);
				return copy->object ? copy : nullptr;
			}
			case node_type::binary_expr: {
				auto copy = std::make_shared<binary_expr>(*static_cast<const binary_expr*>(e.get()));
				copy->left = reached(copy->left, again);
				if (!copy->left || (!again && scalar_class(copy->right.get()) != c_int)) return nullptr;
				if (!again && !simple(copy->right)) {
					if (!guard_ || raises_) return nullptr;
					stmt_ctx none;
					copy->right = temp(true, scalar_expr(copy->right), none, e->location);
					raises_ = false;   // it raises at its step
				} else {
					copy->right = as_written(copy->right, true);
				}
				return copy;
			}
			default: return nullptr;
		}
	}
	static bool computes_index(const expression* e) {
		if (e->get_type() == node_type::member_expr) return computes_index(static_cast<const member_expr*>(e)->object.get());
		if (e->get_type() != node_type::binary_expr) return false;
		auto* b = static_cast<const binary_expr*>(e);
		return !simple(b->right) || computes_index(b->left.get());
	}
	// `place = e;` / `place op= e;` over a vector that lives in a field, an element or where a reference names it: its components, which the store takes from
	// the constructor's arguments (VEC_PUT). The places e reads, and the one a compound changes, land in slots first
	bool lower_place_store(const assignment_expr* a, bool compound, token_type op, std::vector<declaration_ptr>& out) {
		makeup m;
		if (plain_ || guard_ || !an_.vectors || !flat(a->value.get(), m) || (!compound && made_of_numbers(a->value.get()))) return false;
		const source_location& loc = a->location;
		const vk kind = noted_kind(a->target.get());
		if (compound && op == token_type::percent && !math::integral(kind)) return false;
		std::vector<declaration_ptr> prelude;
		stmt_ctx ctx;
		guard g;
		if (compound || m.ahead() || computes_index(a->target.get())) open(g);
		else ctx.prelude = &prelude;
		vform rhs, self, f;
		uint8_t cls = c_unknown;
		expression_ptr s, target;
		const bool vector = vec_of(a->value, rhs, ctx);
		if (vector || (compound && row_scalar(a->value, cls, s))) target = reached(a->target);
		bool lowers = target != nullptr;
		if (lowers && compound) {
			lowers = !raises_;   // what the value raises comes before the read of the place
			self.kind = kind;
			self.n = math::dims(kind);
			const size_t at = take_words(self.n, math::integral(kind));
			for (size_t k = 0; k < self.n; ++k) self.c[k] = word(at + k, loc);
			g.steps.push_back(words(reached(target, true), kind, word(at, loc), loc));
			lowers = lowers && vec_row(op, &self, vector ? &rhs : nullptr, cls, s, loc, f, ctx);
		}
		const vform& value = compound ? f : rhs;
		if (!close(g, lowers && value.kind == kind && value.sensitive <= 1 && (g.steps.empty() || g.rows > 0))) return false;
		for (auto& p : prelude) out.push_back(std::move(p));
		const declaration_ptr stored = store(target, rebox(kind, value.c, loc), loc);
		if (g.steps.empty()) out.push_back(stored);
		else under(g, {stored}, {assigned(a, as_written(a->target), as_written(a->value))}, out, loc);
		return true;
	}
	static declaration_ptr assigned(const assignment_expr* a, expression_ptr target, expression_ptr value) {
		auto copy = std::make_shared<assignment_expr>(*a);
		copy->target = std::move(target);
		copy->value = std::move(value);
		return std::make_shared<expression_decl>(a->location, copy);
	}

	bool lower_store(const assignment_expr* a, std::vector<declaration_ptr>& out) {
		const source_location& loc = a->location;
		const token_type op = a->op.type;
		const bool compound = op != token_type::equal;
		if (compound && base_op(op) == token_type::eof) return false;
		if (noted_vector(a->target.get()) && is_place(a->target.get())) return lower_place_store(a, compound, base_op(op), out);
		if (a->target->get_type() == node_type::identifier_expr) {
			const int cand = cand_of(a->target.get());
			if (cand < 0) return false;
			candidate& c = cands_[static_cast<size_t>(cand)];
			std::vector<declaration_ptr> prelude;
			stmt_ctx ctx;
			if (pure_statement(a->value.get())) ctx.prelude = &prelude;
			vform f, conv;
			guard g;
			if (opens(a->value.get(), compound && math::integral(c.kind))) open(g);
			bool ok = false;
			if (!compound) {
				ok = vec_of(a->value, f, ctx);
			} else if (!has_store(a->value.get())) {
				vform self, rhs;
				uint8_t cls = c_unknown;
				expression_ptr s;
				vec_of(a->target, self, ctx);
				const bool rv = vec_of(a->value, rhs, ctx);
				ok = (rv || row_scalar(a->value, cls, s)) && vec_row(base_op(op), &self, rv ? &rhs : nullptr, cls, s, loc, f, ctx);
			}
			if (close(g, ok && slot_convert_into(f, c.kind, loc, conv) && conv.sensitive + f.sensitive <= 1)) {
				for (auto& p : prelude) out.push_back(std::move(p));
				std::vector<declaration_ptr> then;
				auto& to = g.steps.empty() ? out : then;
				const size_t n = math::dims(c.kind);
				if (conv.sensitive + f.sensitive != 0 || cross_reads(f, c)) {   // by slot: math::vec2(p.y, p.x) and p *= p.x read what is stored
					for (size_t k = 0; k < n; ++k) conv.c[k] = temp(math::integral(c.kind), conv.c[k], to, loc);
				}
				for (size_t k = 0; k < n; ++k) to.push_back(store(comp_ident(c, k, loc), conv.c[k], loc));
				if (!g.steps.empty()) {
					auto held_as = std::make_shared<variable_decl>(loc, type_info_ptr{engine_access::get_type_info_math(eng_, c.kind)}, c.name, c.symbol, rebox_cand(c, loc));
					held_as->slot_index = c.slot;
					std::vector<declaration_ptr> written{held_as, assigned(a, source_ident(c, loc), as_written(a->value))};
					unpack(c, false, written, loc);
					under(g, std::move(then), std::move(written), out, loc);
				}
				return true;
			}
			// the source slot's typed store carries the conversion and its texts; the components unpack after it
			c.needs_box = true;
			if (compound) out.push_back(store(source_ident(c, loc), rebox_cand(c, loc), loc));
			std::vector<declaration_ptr> prelude2;
			stmt_ctx ctx2;
			if (pure_statement(a->value.get())) ctx2.prelude = &prelude2;
			auto v = expr(a->value, ctx2);
			for (auto& p : prelude2) out.push_back(std::move(p));
			out.push_back(assigned(a, source_ident(c, loc), v));
			unpack(c, false, out, loc);
			return true;
		}
		if (a->target->get_type() == node_type::member_expr) {
			auto* m = static_cast<const member_expr*>(a->target.get());
			if (m->is_static) return false;
			const int cand = cand_of(m->object.get());
			if (cand < 0) return false;
			candidate& c = cands_[static_cast<size_t>(cand)];
			const int comp = math::component_of(c.kind, m->member);
			if (comp < 0) {   // no such component: the boxed store's text, on a rebuilt value
				stmt_ctx ctx;
				auto copy = std::make_shared<assignment_expr>(*a);
				auto mc = std::make_shared<member_expr>(*m);
				mc->object = rebox_cand(c, loc);
				copy->target = mc;
				copy->value = expr(a->value, ctx);
				out.push_back(std::make_shared<expression_decl>(loc, copy));
				return true;
			}
			if (compound && has_store(a->value.get())) {
				// the right side stores first (C++17): run the source slot's compound store on a rebuilt value
				c.needs_box = true;
				stmt_ctx ctx;
				out.push_back(store(source_ident(c, loc), rebox_cand(c, loc), loc));
				auto copy = std::make_shared<assignment_expr>(*a);
				auto mc = std::make_shared<member_expr>(*m);
				mc->object = source_ident(c, loc);
				copy->target = mc;
				copy->value = expr(a->value, ctx);
				out.push_back(std::make_shared<expression_decl>(loc, copy));
				unpack(c, false, out, loc);
				return true;
			}
			std::vector<declaration_ptr> prelude;
			stmt_ctx ctx;
			if (pure_statement(a->value.get())) ctx.prelude = &prelude;
			const expression_ptr target = comp_ident(c, static_cast<size_t>(comp), loc);
			const auto stored = [&](expression_ptr value, uint8_t cls) {
				if (compound) {
					const uint8_t self = math::integral(c.kind) ? c_int : c_float;
					value = bin(target, base_op(op), value, loc);
					cls = (cls == c_int && self == c_int && base_op(op) != token_type::slash) ? c_int
					    : (cls == c_int || cls == c_float) ? (self == c_float || cls == c_float || base_op(op) == token_type::slash ? (self == c_int && cls == c_int ? c_int : c_float) : c_int)
					    : c_unknown;
				}
				expression_ptr narrowed = cls == c_unknown || (cls != c_int && math::integral(c.kind)) ? nullptr : math::integral(c.kind) ? i32(value, true, loc) : f32(value, loc);
				return store(target, narrowed ? narrowed : math_call("cstore$", {value, lit_int(static_cast<int64_t>(c.kind), loc)}, loc), loc);
			};
			guard g;
			if (opens(a->value.get(), math::integral(c.kind))) open(g);
			const expression_ptr value = expr(a->value, ctx);
			const declaration_ptr held_as = stored(value, scalar_class(a->value.get()));
			const bool lowers = close(g, true);
			for (auto& p : prelude) out.push_back(std::move(p));
			if (!lowers) out.push_back(stored(as_written(a->value), c_unknown));
			else if (g.steps.empty()) out.push_back(held_as);
			else under(g, {held_as}, {stored(as_written(a->value), c_unknown)}, out, loc);
			return true;
		}
		return false;
	}
};

// ---- sites ----------------------------------------------------------------------------------------------------------

struct site_input {
	function_decl* decl = nullptr;
	lambda_expr* lambda = nullptr;
};

void collect_sites_expr(const expression* e, std::vector<site_input>& out);
void collect_sites_stmt(const statement* s, std::vector<site_input>& out) {
	if (!s) return;
	switch (s->get_type()) {
		case node_type::function_decl: {
			auto* f = const_cast<function_decl*>(static_cast<const function_decl*>(s));
			out.push_back({f, nullptr});
			for (const auto& p : f->parameters) collect_sites_expr(p.default_value.get(), out);
			if (f->body) collect_sites_stmt(f->body.get(), out);
			return;
		}
		case node_type::class_decl: for (const auto& m : static_cast<const class_decl*>(s)->members) collect_sites_stmt(m.declaration.get(), out); return;
		case node_type::namespace_decl: for (const auto& d : static_cast<const namespace_decl*>(s)->declarations) collect_sites_stmt(d.get(), out); return;
		case node_type::variable_decl: collect_sites_expr(static_cast<const variable_decl*>(s)->initializer.get(), out); return;
		case node_type::expression_decl: collect_sites_expr(static_cast<const expression_decl*>(s)->expression.get(), out); return;
		case node_type::statement_decl: collect_sites_stmt(static_cast<const statement_decl*>(s)->statement.get(), out); return;
		case node_type::destructuring_decl: collect_sites_expr(static_cast<const destructuring_decl*>(s)->initializer.get(), out); return;
		case node_type::expression_stmt: collect_sites_expr(static_cast<const expression_stmt*>(s)->expression.get(), out); return;
		case node_type::block_stmt: for (const auto& d : static_cast<const block_stmt*>(s)->declarations) collect_sites_stmt(d.get(), out); return;
		case node_type::if_stmt: { auto* i = static_cast<const if_stmt*>(s); collect_sites_expr(i->condition.get(), out); collect_sites_stmt(i->then_statement.get(), out); collect_sites_stmt(i->else_statement.get(), out); return; }
		case node_type::while_stmt: { auto* w = static_cast<const while_stmt*>(s); collect_sites_expr(w->condition.get(), out); collect_sites_stmt(w->body.get(), out); return; }
		case node_type::for_stmt: { auto* f = static_cast<const for_stmt*>(s); collect_sites_stmt(f->initializer.get(), out); collect_sites_expr(f->condition.get(), out); collect_sites_expr(f->update.get(), out); collect_sites_stmt(f->body.get(), out); return; }
		case node_type::range_for_stmt: { auto* r = static_cast<const range_for_stmt*>(s); collect_sites_expr(r->container.get(), out); collect_sites_stmt(r->body.get(), out); return; }
		case node_type::parallel_for_stmt: { auto* p = static_cast<const parallel_for_stmt*>(s); collect_sites_expr(p->container.get(), out); return; }   // the body is the worker's function: not lowered
		case node_type::return_stmt: collect_sites_expr(static_cast<const return_stmt*>(s)->value.get(), out); return;
		case node_type::try_stmt: { auto* t = static_cast<const try_stmt*>(s); collect_sites_stmt(t->try_block.get(), out); collect_sites_stmt(t->catch_block.get(), out); return; }
		case node_type::switch_stmt: {
			auto* sw = static_cast<const switch_stmt*>(s);
			collect_sites_expr(sw->condition.get(), out);
			for (const auto& c : sw->cases) { collect_sites_expr(c->value.get(), out); for (const auto& b : c->body) collect_sites_stmt(b.get(), out); }
			if (sw->default_case) for (const auto& b : sw->default_case->body) collect_sites_stmt(b.get(), out);
			return;
		}
		default: return;
	}
}
void collect_sites_expr(const expression* e, std::vector<site_input>& out) {
	if (!e) return;
	switch (e->get_type()) {
		case node_type::lambda_expr: {
			auto* l = const_cast<lambda_expr*>(static_cast<const lambda_expr*>(e));
			out.push_back({nullptr, l});
			for (const auto& c : l->captures) collect_sites_expr(c.initializer.get(), out);
			collect_sites_stmt(l->body.get(), out);
			return;
		}
		default: for_each_child_expression(e, [&](const expression* child) { collect_sites_expr(child, out); }); return;
	}
}

// The body with its vectors in components, null where it stays as written: nothing lowers, its compile lowers it (lowers_late), or it nests past the stack
std::shared_ptr<block_stmt> lower_body(engine& eng, const std::vector<parameter>& params, block_stmt& body, const compile_answers* answers, size_t& locals, size_t& lowered) try {
	std::vector<candidate> cands;
	analysis an(eng, cands, answers);
	an.scopes.emplace_back();
	for (const auto& p : params) {
		int cand = -1;
		if (math_kind_type(p.type.get()) && !p.is_reference && !p.ref_escaping && !p.binds_capture && p.slot_index != SIZE_MAX && p.symbol_id != UINT64_MAX) {
			candidate c;
			c.symbol = p.symbol_id; c.slot = p.slot_index; c.kind = p.type->base_type; c.is_param = true; c.name = p.name;
			cands.push_back(c);
			cand = static_cast<int>(cands.size() - 1);
		}
		an.declare(p.symbol_id, cand, p.slot_index, class_of_type(p.type.get()), element_class_of_type(p.type.get()));
	}
	an.block_body(body.declarations);
	// a parameter unpacks at every call: worth it when the body stores it or reads it in a loop or often
	for (auto& c : cands) {
		if (c.is_param && !c.escaped && !c.stored && c.loop_refs == 0 && c.refs <= math::dims(c.kind)) c.escaped = true;
		if (c.asked && c.made >= 0) c.escaped = true;
	}
	lowered = 0;
	for (const auto& c : cands) if (!c.escaped) ++lowered;
	if (!answers) { body.lowers_late = std::any_of(cands.begin(), cands.end(), [](const candidate& c) { return c.asked && !c.escaped; }); }
	if (body.lowers_late && !answers) return nullptr;
	if (lowered == 0 && !an.vectors) return nullptr;

	string_symbolizer& sym = *engine_access::get_symbolizer(eng);
	size_t next = locals;
	for (auto& c : cands) {
		if (c.escaped) continue;
		for (size_t k = 0; k < math::dims(c.kind); ++k) {
			const std::string name = std::string(c.name) + "$" + math::component_name(c.kind, k);
			auto [id, view] = sym.intern_anywhere(name);
			c.comp_slot[k] = next++;
			c.comp_symbol[k] = id;
			c.comp_name[k] = view;
		}
	}
	bool changed = false;
	size_t used = 0;
	auto run = [&]() -> std::shared_ptr<block_stmt> {
		rewriter rw(eng, cands, an, next);
		changed = false;
		auto rest = rw.block_list(body.declarations, &changed);
		std::vector<declaration_ptr> list;
		rw.declare_words(list, body.location);
		rw.param_prologue(list, body.location);
		for (auto& d : rest) list.push_back(std::move(d));
		used = rw.slots_used();
		auto nb = std::make_shared<block_stmt>(body);
		nb->declarations = std::move(list);
		nb->lowers_late = false;
		return nb;
	};
	auto result = run();
	if (std::any_of(cands.begin(), cands.end(), [](const candidate& c) { return c.needs_box; })) { result = run(); }   // a declaration ahead of the store that asked keeps its slot
	if (lowered == 0 && !changed) return nullptr;   // no expression lowered: the parsed body runs
	locals = used;
	return result;
} catch (const nesting_exhausted&) {
	return nullptr;
}

bool lower_site(engine& eng, const site_input& in, lowered_site& out, aggregate_lowering_state& state) {
	const statement_ptr body = in.decl ? std::static_pointer_cast<statement>(in.decl->body) : in.lambda->body;
	if (!body || body->get_type() != node_type::block_stmt) return false;
	if (in.decl && in.decl->is_coroutine) return false;   // its locals live across suspensions
	size_t lowered = 0;
	out.source_locals = out.lowered_locals = in.decl ? in.decl->local_count : in.lambda->local_count;
	out.lowered_body = lower_body(eng, in.decl ? in.decl->parameters : in.lambda->parameters, static_cast<block_stmt&>(*body), nullptr, out.lowered_locals, lowered);
	const bool late = static_cast<const block_stmt&>(*body).lowers_late;
	if (late) ++state.late_sites;
	if (late || out.lowered_body) state.lowered_locals += lowered;
	out.decl = in.decl;
	out.lambda = in.lambda;
	out.source_body = body;
	return out.lowered_body != nullptr;
}

} // namespace aggregate_lowering_impl

using namespace aggregate_lowering_impl;

void build_aggregate_lowering(engine& eng, const std::vector<declaration_ptr>& declarations, aggregate_lowering_state& state) {
	if (state.built) return;
	state.built = true;
	std::vector<site_input> inputs;
	for (const auto& d : declarations) collect_sites_stmt(d.get(), inputs);
	for (const auto& in : inputs) {
		lowered_site site;
		if (lower_site(eng, in, site, state)) { state.sites.push_back(std::move(site)); }
	}
}

std::shared_ptr<block_stmt> lower_at_compile(engine& eng, const std::vector<parameter>& params, const std::shared_ptr<block_stmt>& body, size_t& locals, const compile_answers& answers) {
	size_t lowered = 0;
	auto result = lower_body(eng, params, *body, &answers, locals, lowered);
	return result ? result : body;
}

void set_aggregate_view(aggregate_lowering_state& state, bool lowered) {
	if (state.lowered_view == lowered) return;
	state.lowered_view = lowered;
	for (auto& s : state.sites) {
		const statement_ptr& body = lowered ? s.lowered_body : s.source_body;
		const size_t locals = lowered ? s.lowered_locals : s.source_locals;
		if (s.decl) { s.decl->body = std::static_pointer_cast<block_stmt>(body); s.decl->local_count = locals; }
		else { s.lambda->body = body; s.lambda->local_count = locals; }
	}
}

void fold_lowered_locals(std::vector<std::pair<std::string, script_value>>& locals, engine* eng) {
	// `name$c` is a component slot of `name` (c one of x y z w, or r g b a for a color); `$...` a temporary
	auto component_of_name = [](const std::string& n, std::string& base) -> char {
		const size_t d = n.rfind('$');
		if (d == std::string::npos || d == 0 || d + 2 != n.size()) return 0;
		const char c = n.back();
		if (std::string_view("xyzwrgba").find(c) == std::string_view::npos) return 0;
		base = n.substr(0, d);
		return c;
	};
	struct group { std::string name; bool color; size_t count; std::array<const script_value*, 4> comps; };   // by component: the locals come in no order
	std::vector<group> groups;
	for (const auto& [name, value] : locals) {
		std::string base;
		const char c = component_of_name(name, base);
		if (!c) continue;
		auto g = std::find_if(groups.begin(), groups.end(), [&](const group& x) { return x.name == base; });
		const size_t in_color = std::string_view("rgba").find(c);
		if (g == groups.end()) { groups.push_back({base, in_color != std::string_view::npos, 0, {}}); g = groups.end() - 1; }
		g->comps[g->color ? in_color : std::string_view("xyzw").find(c)] = &value;
		++g->count;
	}
	std::vector<std::pair<std::string, script_value>> out;
	for (const auto& [name, value] : locals) {
		if (!name.empty() && name[0] == '$') continue;
		std::string base;
		const char c = component_of_name(name, base);
		const std::string& key = c ? base : name;
		auto g = std::find_if(groups.begin(), groups.end(), [&](const group& x) { return x.name == key; });
		if (g == groups.end()) { out.emplace_back(name, value); continue; }
		if (std::find_if(out.begin(), out.end(), [&](const auto& x) { return x.first == key; }) != out.end()) continue;
		const size_t n = g->count;
		const bool integral = g->comps[0] && g->comps[0]->raw_storage_index() == script_value::TYPEID_INT;
		const vk kind = g->color ? vk::jai_color_type : math::family_kind(integral, n);
		float f[4] = {0, 0, 0, 0};
		int32_t i[4] = {0, 0, 0, 0};
		bool ok = kind != vk::jai_invalid_type && n <= 4;
		for (size_t k = 0; ok && k < n; ++k) {
			if (!g->comps[k]) { ok = false; break; }
			const script_value& v = *g->comps[k];
			if (integral && v.raw_storage_index() == script_value::TYPEID_INT) i[k] = static_cast<int32_t>(v.unchecked_as_int());
			else if (!integral && v.raw_storage_index() == script_value::TYPEID_FLOAT) f[k] = static_cast<float>(v.unchecked_as_float());
			else ok = false;
		}
		out.emplace_back(key, ok ? math::make(kind, f, i, eng) : value);
	}
	locals = std::move(out);
}
} // namespace jai::detail
