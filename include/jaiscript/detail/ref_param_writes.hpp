#pragma once

#ifndef __JAISCRIPT_DETAIL_REF_PARAM_WRITES_HPP__
#define __JAISCRIPT_DETAIL_REF_PARAM_WRITES_HPP__

// Inferred-const reference parameters: whether a function can write through its `T&`
// parameter. string& separately accepts writable string temporaries (ref_lvalue.hpp).
// For other types, a parameter the body never writes through takes a literal or a temporary
// (the caller binds a temporary cell, C++ `const T&` without the keyword); one it writes
// through keeps needing a variable. ONE kernel for the checker (the load diagnostic) and
// both backends (the bind): each supplies how a callee name resolves to script functions.
//
// A write through parameter p (or a reference alias of it: `auto& r = p.items;`,
// `for (auto& x : p)`): an assignment, compound assignment or ++/-- whose target is rooted
// at p; a method call on a p-rooted receiver unless p is an array, map or string and the
// method is a reading builtin (size, keys, ...) or hands the elements to a callback that writes
// none (for_each, find, reduce, ...); passing a p-rooted lvalue to a script
// function's reference parameter that writes (transitively) or as such an operator's right operand, to a handle parameter, to a
// constructor, or to a callee the kernel cannot see (a function value, a host function, a
// user method) - the printing and conversion builtins, the math:: and string:: functions
// and the container builtins take copies; returning it by reference; the same inside the
// lambdas the body creates. Recursion assumes read-only until a write is found. A bare callee
// is the function a call of it reaches: the namespace the body is written in first.

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace jai { class engine; }

namespace jai::detail {

	struct ref_write_callee {
		const std::vector<parameter>* params = nullptr;
		const statement* body = nullptr;
		std::string_view name;
		const type_info* returns = nullptr;   // the declared return type
		bool coroutine = false;
		std::string space;   // the namespace its bare names resolve in first (C++ [basic.lookup.unqual]); empty: the program scope
		const std::vector<constructor_initializer>* initializers = nullptr;   // a constructor's list
		bool is_static = false;   // a static method: its body names no receiver
	};

	// Where the last :: of a qualified name stands, npos with none: one in a type argument (put<math::vec2>) qualifies the argument
	inline size_t qualifier_end(std::string_view name) {
		int depth = 0;
		for (size_t i = name.size(); i-- > 1;) {
			if (name[i] == '>') { ++depth; }
			else if (name[i] == '<') { --depth; }
			else if (depth == 0 && name[i] == ':' && name[i - 1] == ':') { return i - 1; }
		}
		return std::string_view::npos;
	}

	inline ref_write_callee callee_of(const function_decl& f, std::string_view space = {}) {
		return { &f.parameters, f.body.get(), f.name, f.return_type.get(), f.is_coroutine, std::string(space), &f.initializers, f.is_static };
	}

	inline ref_write_callee callee_of(const lambda_expr& l, std::string_view space = {}) {
		return { &l.parameters, l.body.get(), "<lambda>", l.return_type.get(), false, std::string(space) };
	}

	struct ref_param_write {
		bool writes = false;
		size_t line = 0;
		size_t column = 0;
	};

	// true = the name is a script function the kernel can read (out holds its overloads);
	// false = not visible (the callee-unknown rule applies)
	struct ref_write_resolver : std::function<bool(const identifier_expr&, std::string_view space, std::vector<ref_write_callee>&)> {
		using function::function;
		std::function<bool(const expression&)> operand;   // true = the operation hands its right operand to an operator that writes through its T& (operand_place.hpp)
	};

	// A callee name that is a declared script function of the nearest enclosing namespace that declares it, else of the global
	// environment (the backends' resolution for the kernel; the checker falls back to it). Of an overload set: false, with its members
	// read: takes a lambda a variable of the program's or a namespace's holds too, and notes each such variable it asked
	bool resolve_global_ref_write_callee(engine& eng, const identifier_expr& id, std::string_view space, std::vector<ref_write_callee>& out, function_reads* read = nullptr);
	// The script code a function value runs, null for one that runs none
	std::shared_ptr<const void> function_code(const script_value& v);

	// The namespace a function's body is written in (block_stmt::space): where its bare callees resolve first
	inline std::string_view body_space(const statement* body) {
		return body && body->get_type() == node_type::block_stmt ? static_cast<const block_stmt*>(body)->space : std::string_view();
	}

	// A builtin method that reads its receiver whatever its arguments (size, find on a string, keys, ...): the catalog's effect
	inline bool ref_write_reading_method(std::string_view name) {
		const BuiltinEffect* effect = findBuiltinEffect(name);
		return effect && effect->effect == BuiltinReceiverEffect::reads;
	}

	inline bool ref_write_writing_builtin(std::string_view name) {
		const BuiltinEffect* effect = findBuiltinEffect(name);
		return effect && effect->effect == BuiltinReceiverEffect::writes;
	}

	// A builtin that hands the receiver's elements to its callback (for_each, find, reduce, ...): it writes them exactly when the
	// callback writes through the reference parameter an element binds (element_callback_writes)
	inline bool ref_write_element_callback(std::string_view name) {
		const BuiltinEffect* effect = findBuiltinEffect(name);
		return effect && effect->effect == BuiltinReceiverEffect::element_callback;
	}

	// The namespace's forms of that, which take the container before the callback: the name where a call names one, else empty
	inline std::string_view namespace_element_callback(const call_expr* c) {
		const auto* m = c->callee && c->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(c->callee.get()) : nullptr;
		if (!m || !m->is_static || c->arguments.empty() || m->object->get_type() != node_type::identifier_expr) { return {}; }
		const std::string_view space = static_cast<const identifier_expr*>(m->object.get())->name;
		if (space == "array") { return m->member == "map" ? "array::map" : m->member == "filter" ? "array::filter" : std::string_view(); }
		return space == "map" && m->member == "filter" ? "map::filter" : std::string_view();
	}
	inline const expression* element_callback_of(const call_expr* c, std::string_view name) {
		const size_t position = name.find("::") == std::string_view::npos ? 0 : 1;
		return c && position < c->arguments.size() ? c->arguments[position].get() : nullptr;
	}

	inline bool ref_write_builtin_method(std::string_view name) { return findBuiltinEffect(name) != nullptr; }

	// A math value's method that writes neither it nor an argument, which it takes by value: the catalog's effect
	inline bool ref_write_math_reads(const type_info* receiver, std::string_view name) { return receiver && is_math_type(receiver->base_type) && mathMethodReads(name); }

	// The core builtins that take their arguments as copies (printing, conversion, identity)
	inline bool ref_write_copying_builtin(std::string_view name) {
		return name == "print" || name == "println" || name == "to_string" || name == "to_json" ||
		       name == "same_object" || name == "format" || name == "vformat" || name == "to_char" || name == "int" || name == "float" ||
		       name == "string" || name == "bool" || name == "char" || name == "double" || name == "int64";
	}

	inline bool ref_write_copying_entry(std::string_view space, std::string_view member) { return space == "reflect" && member == "type_of"; }

	enum class callback_write : uint8_t { reads, may, writes, unseen };
	inline callback_write element_callback_writes(const call_expr* c, std::string_view name, const ref_write_resolver& resolver);
	inline bool builtin_call_reads(const call_expr* c, std::string_view name, const ref_write_resolver& resolver);

	class ref_write_analysis {
	public:
		explicit ref_write_analysis(ref_write_resolver resolver) : resolver_(std::move(resolver)) {}

		ref_param_write analyze(const ref_write_callee& fn, size_t index) {
			ref_param_write none;
			if (!fn.params || index >= fn.params->size() || !(*fn.params)[index].is_reference || fn.coroutine || !fn.body) { return none; }
			for (const auto& [body, i] : in_progress_) {
				if (body == fn.body && i == index) { return none; }   // recursion: read-only until a write is found
			}
			in_progress_.emplace_back(fn.body, index);
			walk w(*this, fn, (*fn.params)[index]);
			w.stmt(fn.body);
			in_progress_.pop_back();
			return w.found;
		}

	private:
		ref_write_resolver resolver_;
		native_stack_mark stack_;
		std::vector<std::pair<const statement*, size_t>> in_progress_;

		struct walk {
			ref_write_analysis& owner;
			const ref_write_callee& fn;
			std::string_view space;   // where its bare callees resolve first: the resolver's answer, else the namespace its body is written in
			const type_info* param_type;
			std::vector<std::string_view> roots;
			std::vector<std::string_view> locals;
			ref_param_write found;

			walk(ref_write_analysis& o, const ref_write_callee& f, const parameter& p)
				: owner(o), fn(f), space(!f.space.empty() ? std::string_view(f.space) : body_space(f.body)),
				  param_type(p.type.get()) {
				roots.push_back(p.name);
				for (const auto& q : *f.params) { locals.push_back(q.name); }
			}

			bool is_root(std::string_view name) const {
				for (auto r : roots) { if (r == name) { return true; } }
				return false;
			}
			bool is_local(std::string_view name) const {
				for (auto l : locals) { if (l == name) { return true; } }
				return false;
			}
			void write_at(const ast_node* n) {
				if (found.writes || !n) { return; }
				found.writes = true;
				found.line = n->location.line;
				found.column = n->location.column;
			}

			// The root identifier of an lvalue chain (p, p.f, p[i], p.f[i].g, cast<T&>(p)), else null
			static const identifier_expr* chain_root(const expression* e) {
				while (e) {
					switch (e->get_type()) {
						case node_type::identifier_expr: return static_cast<const identifier_expr*>(e);
						case node_type::member_expr: {
							auto* m = static_cast<const member_expr*>(e);
							if (m->is_static) { return nullptr; }
							e = m->object.get();
							break;
						}
						case node_type::binary_expr: {
							auto* b = static_cast<const binary_expr*>(e);
							if (b->op.type != token_type::left_bracket) { return nullptr; }
							e = b->left.get();
							break;
						}
						case node_type::cast_expr: e = static_cast<const cast_expr*>(e)->operand.get(); break;
						default: return nullptr;
					}
				}
				return nullptr;
			}
			bool rooted(const expression* e) const {
				while (e && e->get_type() == node_type::cast_expr) { e = static_cast<const cast_expr*>(e)->operand.get(); }
				if (const expression_arms arms = arms_of(e)) { return rooted(arms.first) || rooted(arms.second); }   // writes whichever arm it picks
				if (e && e->get_type() == node_type::assignment_expr && static_cast<const assignment_expr*>(e)->yields_reference) {
					return rooted(static_cast<const assignment_expr*>(e)->target.get());
				}
				const identifier_expr* r = chain_root(e);
				return r && !r->binding.global_qualified && is_root(r->name);
			}

			// the root's declared type is one whose methods are the builtin library's (a reading name reads)
			bool library_receiver() const {
				if (!param_type) { return false; }
				switch (param_type->base_type) {
					case script_value_type::jai_array_type:
					case script_value_type::jai_map_type:
					case script_value_type::jai_string_type:
					case script_value_type::jai_utf8_string_type:
						return true;
					default:
						return false;
				}
			}

			bool builtin_reads_receiver(const call_expr* c, std::string_view name) const {
				if (ref_write_element_callback(name) && param_type && param_type->base_type != script_value_type::jai_array_type) { return true; }   // a string's find takes no callback
				return builtin_call_reads(c, name, owner.resolver_);
			}

			void argument_passed(const call_expr* c, size_t i, const expression* arg) {
				if (found.writes || !rooted(arg)) { return; }
				const expression* callee = c->callee.get();
				if (callee->get_type() == node_type::identifier_expr) {
					auto* id = static_cast<const identifier_expr*>(callee);
					std::vector<ref_write_callee> overloads;
					if (!id->binding.global_qualified && is_local(id->name)) { write_at(arg); return; }
					if (owner.resolver_ && owner.resolver_(*id, space, overloads)) {
						for (const auto& o : overloads) {
							if (!o.params || i >= o.params->size()) { continue; }
							const parameter& p = (*o.params)[i];
							const type_info* t = p.type.get();
							if (t && (t->base_type == script_value_type::jai_shared_ptr_type || t->base_type == script_value_type::jai_weak_ptr_type)) {
								write_at(arg);
								return;
							}
							if (p.is_reference && owner.analyze(o, i).writes) {
								write_at(arg);
								return;
							}
						}
						return;
					}
					if (!ref_write_copying_builtin(id->name)) { write_at(arg); }
					return;
				}
				if (callee->get_type() == node_type::member_expr) {
					auto* m = static_cast<const member_expr*>(callee);
					if (m->is_static && m->object && m->object->get_type() == node_type::identifier_expr) {
						const std::string_view ns = static_cast<const identifier_expr*>(m->object.get())->name;
						if (ns == "math" || ns == "string" || ref_write_copying_entry(ns, m->member)) { return; }   // the pure namespaces take copies
						if (ns == "array" || ns == "map") {   // and these make one, of what a callback may write first
							const std::string_view handing = i == 0 ? namespace_element_callback(c) : std::string_view();
							if (!handing.empty() && element_callback_writes(c, handing, owner.resolver_) != callback_write::reads) { write_at(arg); }
							return;
						}
					}
					// a container builtin stores a copy of its argument (a user method of the same name on a class receiver is
					// the one shape this cannot tell apart)
					if (!m->is_static && (ref_write_builtin_method(m->member) || (ref_write_math_reads(param_type, m->member) && rooted(m->object.get())))) { return; }
				}
				write_at(arg);
			}

			void operand_passed(const expression* operation, const expression* operand) {
				if (owner.resolver_.operand && rooted(operand) && owner.resolver_.operand(*operation)) { write_at(operand); }
			}

			void expr(const expression* e) {
				if (!e || found.writes) { return; }
				owner.stack_.guard(e->location);
				switch (e->get_type()) {
					case node_type::assignment_expr: {
						auto* a = static_cast<const assignment_expr*>(e);
						if (rooted(a->target.get())) { write_at(a); return; }
						operand_passed(a, a->value.get());
						expr(a->target.get());
						expr(a->value.get());
						return;
					}
					case node_type::unary_expr: {
						auto* u = static_cast<const unary_expr*>(e);
						if ((u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus) && rooted(u->operand.get())) {
							write_at(u);
							return;
						}
						expr(u->operand.get());
						return;
					}
					case node_type::call_expr: {
						auto* c = static_cast<const call_expr*>(e);
						if (c->callee && c->callee->get_type() == node_type::member_expr) {
							auto* m = static_cast<const member_expr*>(c->callee.get());
							if (!m->is_static && rooted(m->object.get()) && !ref_write_math_reads(param_type, m->member) && !(library_receiver() && builtin_reads_receiver(c, m->member))) {
								write_at(c);
								return;
							}
						}
						expr(c->callee.get());
						for (size_t i = 0; i < c->arguments.size() && !found.writes; ++i) {
							argument_passed(c, i, c->arguments[i].get());
							expr(c->arguments[i].get());
						}
						return;
					}
					case node_type::binary_expr: {
						auto* b = static_cast<const binary_expr*>(e);
						operand_passed(b, b->right.get());
						expr(b->left.get());
						expr(b->right.get());
						return;
					}
					case node_type::member_expr: expr(static_cast<const member_expr*>(e)->object.get()); return;
					case node_type::ternary_expr: {
						auto* t = static_cast<const ternary_expr*>(e);
						expr(t->condition.get());
						expr(t->then_expression.get());
						expr(t->else_expression.get());
						return;
					}
					case node_type::array_literal_expr:
						for (const auto& el : static_cast<const array_literal_expr*>(e)->elements) { expr(el.get()); }
						return;
					case node_type::map_literal_expr:
						for (const auto& kv : static_cast<const map_literal_expr*>(e)->entries) { expr(kv.first.get()); expr(kv.second.get()); }
						return;
					case node_type::new_expr:
						for (const auto& a : static_cast<const new_expr*>(e)->arguments) {
							if (rooted(a.get())) { write_at(a.get()); return; }
							expr(a.get());
						}
						return;
					case node_type::lambda_expr: {
						auto* l = static_cast<const lambda_expr*>(e);
						for (const auto& cap : l->captures) { expr(cap.initializer.get()); }
						const std::vector<std::string_view> around = roots;
						std::erase_if(roots, [l](std::string_view root) {
							return l->copies(root) || std::any_of(l->parameters.begin(), l->parameters.end(), [root](const parameter& p) { return p.name == root; });
						});
						for (const auto& p : l->parameters) { locals.push_back(p.name); }
						stmt(l->body.get());
						roots = around;
						return;
					}
					case node_type::cast_expr: expr(static_cast<const cast_expr*>(e)->operand.get()); return;
					case node_type::throw_expr: expr(static_cast<const throw_expr*>(e)->value.get()); return;
					case node_type::yield_expr: expr(static_cast<const yield_expr*>(e)->value.get()); return;
					case node_type::include_expr: expr(static_cast<const include_expr*>(e)->path_expr.get()); return;
					case node_type::import_expr:
						for (const auto& a : static_cast<const import_expr*>(e)->path_exprs) { expr(a.get()); }
						return;
					default: return;
				}
			}

			void alias(std::string_view name, const expression* source) {
				if (rooted(source)) { roots.push_back(name); }
			}

			void stmt(const statement* s) {
				if (!s || found.writes) { return; }
				owner.stack_.guard(s->location);
				switch (s->get_type()) {
					case node_type::expression_stmt: expr(static_cast<const expression_stmt*>(s)->expression.get()); return;
					case node_type::expression_decl: expr(static_cast<const expression_decl*>(s)->expression.get()); return;
					case node_type::statement_decl: stmt(static_cast<const statement_decl*>(s)->statement.get()); return;
					case node_type::block_stmt:
						for (const auto& d : static_cast<const block_stmt*>(s)->declarations) { stmt(d.get()); }
						return;
					case node_type::if_stmt: {
						auto* is = static_cast<const if_stmt*>(s);
						expr(is->condition.get());
						stmt(is->then_statement.get());
						stmt(is->else_statement.get());
						return;
					}
					case node_type::while_stmt: {
						auto* ws = static_cast<const while_stmt*>(s);
						expr(ws->condition.get());
						stmt(ws->body.get());
						return;
					}
					case node_type::for_stmt: {
						auto* fs = static_cast<const for_stmt*>(s);
						stmt(fs->initializer.get());
						expr(fs->condition.get());
						expr(fs->update.get());
						stmt(fs->body.get());
						return;
					}
					case node_type::range_for_stmt: {
						auto* rf = static_cast<const range_for_stmt*>(s);
						locals.push_back(rf->variable_name);
						if (rf->is_reference) { alias(rf->variable_name, rf->container.get()); }
						expr(rf->container.get());
						stmt(rf->body.get());
						return;
					}
					case node_type::parallel_for_stmt: {
						auto* pf = static_cast<const parallel_for_stmt*>(s);
						locals.push_back(pf->loop_param.name);
						if (pf->loop_param.is_reference) { alias(pf->loop_param.name, pf->container.get()); }
						for (size_t k = 0; k < pf->extra_params.size() && k < pf->extra_containers.size(); ++k) {
							locals.push_back(pf->extra_params[k].name);
							if (pf->extra_params[k].is_reference) { alias(pf->extra_params[k].name, pf->extra_containers[k].get()); }
							expr(pf->extra_containers[k].get());
						}
						expr(pf->container.get());
						stmt(pf->body.get());
						return;
					}
					case node_type::return_stmt: {
						auto* r = static_cast<const return_stmt*>(s);
						if (r->binds_reference && rooted(r->value.get())) { write_at(r); return; }
						expr(r->value.get());
						return;
					}
					case node_type::switch_stmt: {
						auto* sw = static_cast<const switch_stmt*>(s);
						expr(sw->condition.get());
						for (const auto& c : sw->cases) {
							expr(c->value.get());
							for (const auto& st : c->body) { stmt(st.get()); }
						}
						if (sw->default_case) {
							for (const auto& st : sw->default_case->body) { stmt(st.get()); }
						}
						return;
					}
					case node_type::try_stmt: {
						auto* tr = static_cast<const try_stmt*>(s);
						stmt(tr->try_block.get());
						stmt(tr->catch_block.get());
						return;
					}
					case node_type::variable_decl: {
						auto* vd = static_cast<const variable_decl*>(s);
						locals.push_back(vd->name);
						if (vd->type && vd->type->is_reference()) { alias(vd->name, vd->initializer.get()); }
						expr(vd->initializer.get());
						return;
					}
					case node_type::destructuring_decl: {
						auto* dd = static_cast<const destructuring_decl*>(s);
						for (const auto& [name, id] : dd->names) { locals.push_back(name); }
						expr(dd->initializer.get());
						return;
					}
					default: return;
				}
			}
		};
	};

	// reduce binds the element as its callback's second parameter (the accumulator is the first), and so does map::filter (the key is), every
	// other one as the first. A lambda or a named script function is read; any other callable is unseen. A literal argument is no callable
	// (a string's find).
	inline size_t element_position(std::string_view name) { return name == "reduce" || name == "map::filter" ? 1 : 0; }
	inline bool callback_writes_element(const ref_write_callee& callee, std::string_view name, const ref_write_resolver& resolver) {
		const size_t position = element_position(name);
		if (!callee.params || position >= callee.params->size()) { return false; }
		const parameter& element = (*callee.params)[position];
		return element.is_reference && !element.is_const && ref_write_analysis(resolver).analyze(callee, position).writes;
	}
	inline callback_write element_callback_writes(const call_expr* c, std::string_view name, const ref_write_resolver& resolver) {
		const expression* callback = element_callback_of(c, name);
		if (!callback || callback->get_type() == node_type::literal_expr) { return callback_write::reads; }
		if (callback->get_type() == node_type::lambda_expr) {
			const auto* l = static_cast<const lambda_expr*>(callback);
			return callback_writes_element(ref_write_callee{&l->parameters, l->body.get(), {}}, name, resolver) ? callback_write::writes : callback_write::reads;
		}
		if (callback->get_type() != node_type::identifier_expr) { return callback_write::unseen; }
		std::vector<ref_write_callee> overloads;
		if (!resolver || !resolver(*static_cast<const identifier_expr*>(callback), {}, overloads)) { return callback_write::unseen; }
		for (const auto& o : overloads) {
			if (callback_writes_element(o, name, resolver)) { return callback_write::writes; }
		}
		return callback_write::reads;
	}

	// A builtin call that leaves its receiver as it was: a reading method, or an element callback that writes no element
	inline bool builtin_call_reads(const call_expr* c, std::string_view name, const ref_write_resolver& resolver) {
		return ref_write_reading_method(name) || (ref_write_element_callback(name) && element_callback_writes(c, name, resolver) == callback_write::reads);
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_REF_PARAM_WRITES_HPP__
