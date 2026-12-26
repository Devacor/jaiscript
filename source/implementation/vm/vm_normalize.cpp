#include <jaiscript/vm/normal_form.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <jaiscript/detail/const_rules.hpp>
#include <jaiscript/detail/expr_children.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/scalar_ops.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/operand_place.hpp>
#include <jaiscript/core/engine.hpp>
#include <algorithm>
#include <array>
#include <optional>
#include <tuple>
#include <utility>

namespace jai::detail::aggregate_lowering_impl { bool contains_yield(const statement* s); bool contains_yield_expr(const expression* e); }

namespace jai::vm::normal_form {

namespace {

constexpr size_t k_int = script_value::TYPEID_INT, k_float = script_value::TYPEID_FLOAT, k_bool = script_value::TYPEID_BOOL;

const script_value* literal_of(const expression* e) {
	return e && e->get_type() == node_type::literal_expr ? &static_cast<const literal_expr*>(e)->value : nullptr;
}

// a scalar literal's template, as the parser writes one
std::optional<script_value> scalar_template(const script_value* v) {
	if (!v) return std::nullopt;
	switch (v->raw_storage_index()) {
	case k_int: return script_value(script_value::ast_literal_tag{}, v->unchecked_as_int());
	case k_float: return script_value(script_value::ast_literal_tag{}, v->unchecked_as_float());
	case k_bool: return script_value(script_value::ast_literal_tag{}, v->unchecked_as_bool());
	default: return std::nullopt;
	}
}

// -, +, ! and ~ over a literal scalar, decided by the run's rules; nothing where the run raises (the most negative int's negation)
std::optional<script_value> folded_unary(const unary_expr* u) {
	const token_type op = u->op.type;
	if (op != token_type::minus && op != token_type::plus && op != token_type::bang && op != token_type::tilde) return std::nullopt;
	const std::optional<script_value> v = scalar_template(literal_of(u->operand.get()));
	if (!v) return std::nullopt;
	const size_t k = v->raw_storage_index();
	if (op == token_type::bang) { return k == k_bool ? std::optional<script_value>(script_value(script_value::ast_literal_tag{}, !v->unchecked_as_bool())) : std::nullopt; }
	if (op == token_type::tilde) { return k == k_int ? std::optional<script_value>(script_value(script_value::ast_literal_tag{}, ~v->unchecked_as_int())) : std::nullopt; }
	if (op == token_type::plus) { return k == k_int || k == k_float ? v : std::nullopt; }
	if (k == k_float) return script_value(script_value::ast_literal_tag{}, -v->unchecked_as_float());
	script_int neg;
	if (k != k_int || !ints::try_neg(v->unchecked_as_int(), neg)) return std::nullopt;
	return script_value(script_value::ast_literal_tag{}, neg);
}

// an operator over literal ints, floats and bools, decided by the kernels the run calls (detail/scalar_ops.hpp, the general equality's and
// ordering's numeric rules); nothing where the run decides (an overflow, a zero divisor and a shift out of range raise there; any other
// operand kind keeps its own rules)
std::optional<script_value> folded_binary(const binary_expr* b) {
	if (!literal_of(b->left.get()) || !literal_of(b->right.get())) return std::nullopt;
	const token_type op = b->op.type;
	const bool arith = detail::scalar_arith_op(op), compare = detail::scalar_compare_op(op), logic = op == token_type::ampersand_ampersand || op == token_type::pipe_pipe;
	const bool bits = op == token_type::ampersand || op == token_type::pipe || op == token_type::caret || op == token_type::left_shift || op == token_type::right_shift;
	if (!arith && !compare && !logic && !bits) return std::nullopt;
	const std::optional<script_value> l = scalar_template(literal_of(b->left.get()));
	if (!l) return std::nullopt;
	const std::optional<script_value> r = scalar_template(literal_of(b->right.get()));
	if (!r) return std::nullopt;
	const size_t li = l->raw_storage_index(), ri = r->raw_storage_index();
	const bool numeric = (li == k_int || li == k_float) && (ri == k_int || ri == k_float);
	auto as_float = [](const script_value& v) { return v.raw_storage_index() == k_int ? script_float(v.unchecked_as_int()) : v.unchecked_as_float(); };
	if (logic) {
		if (li != k_bool || ri != k_bool) return std::nullopt;
		return script_value(script_value::ast_literal_tag{}, op == token_type::ampersand_ampersand ? (l->unchecked_as_bool() && r->unchecked_as_bool()) : (l->unchecked_as_bool() || r->unchecked_as_bool()));
	}
	if (bits) {
		if (li != k_int || ri != k_int) return std::nullopt;
		const script_int x = l->unchecked_as_int(), y = r->unchecked_as_int();
		if ((op == token_type::left_shift || op == token_type::right_shift) && (y < 0 || y > 63)) return std::nullopt;
		const script_int result = op == token_type::ampersand ? (x & y) : op == token_type::pipe ? (x | y) : op == token_type::caret ? (x ^ y) : op == token_type::left_shift ? (x << y) : (x >> y);
		return script_value(script_value::ast_literal_tag{}, result);
	}
	if (arith) {
		if (li == k_int && ri == k_int) {
			script_int out;
			if (detail::int_arith(op, l->unchecked_as_int(), r->unchecked_as_int(), out) != detail::scalar_fault::none) return std::nullopt;
			return script_value(script_value::ast_literal_tag{}, out);
		}
		if (!numeric) return std::nullopt;
		script_float out;
		if (detail::float_arith(op, as_float(*l), as_float(*r), out) != detail::scalar_fault::none) return std::nullopt;
		return script_value(script_value::ast_literal_tag{}, out);
	}
	if (li == k_int && ri == k_int) return script_value(script_value::ast_literal_tag{}, detail::scalar_compare(op, l->unchecked_as_int(), r->unchecked_as_int()));
	if (numeric) return script_value(script_value::ast_literal_tag{}, detail::scalar_compare(op, as_float(*l), as_float(*r)));
	if (li == k_bool && ri == k_bool) return script_value(script_value::ast_literal_tag{}, detail::scalar_compare(op, l->unchecked_as_bool(), r->unchecked_as_bool()));
	return std::nullopt;
}

// a literal's parse-time template as the value a run pushes for it (vm_backend::push_constant)
script_value literal_with_engine(const script_value& tmpl, engine* eng) {
	const auto& storage = tmpl.get_storage();
	switch (storage.index()) {
	case script_value::TYPEID_INT: return script_value(storage.get<script_int>(), eng);
	case script_value::TYPEID_FLOAT: return script_value(storage.get<script_float>(), eng);
	case script_value::TYPEID_BOOL: return script_value(storage.get<script_bool>(), eng);
	case script_value::TYPEID_CHAR: return script_value(storage.get<script_char>(), eng);
	case script_value::TYPEID_STRING: return script_value(*storage.get<strong_ptr<script_string>>(), eng);
	case script_value::TYPEID_NULL: return script_value(std::monostate{}, eng);
	default: return tmpl;
	}
}

// A call the run would answer with the same value every time: a math:: intrinsic (the namespace is reserved, so no binding changes what
// it names) or a result-only string method on a string literal (an engine's builtin, which no script rebinds), each argument a literal.
// The value comes from the kernel the run calls, so it is the run's bits; an error or a value other than an int, a float, a bool, a char
// or a string keeps the call, which raises at its place
std::optional<script_value> folded_builtin_call(const call_expr* call, const rules& r) {
	if (!r.eng || !call->callee || call->callee->get_type() != node_type::member_expr || call->arguments.size() > 8) return std::nullopt;
	for (const auto& a : call->arguments) { if (!literal_of(a.get())) return std::nullopt; }
	const auto* m = static_cast<const member_expr*>(call->callee.get());
	engine* eng = r.eng;
	const detail::math_fn fn = m->is_static ? detail::math_intrinsic_for_call(m) : detail::math_fn::none;
	const builtin_method* method = nullptr;
	if (fn == detail::math_fn::none) {
		const script_value* receiver = literal_of(m->object.get());
		if (m->is_static || m->null_safe || !r.builtins || !receiver || receiver->raw_storage_index() != script_value::TYPEID_STRING ||
		    !detail::findResultOnlyBuiltin("string", m->member, call->arguments.size())) return std::nullopt;
		const auto found = r.builtins->string_methods.find(m->member_id);
		if (found == r.builtins->string_methods.end()) return std::nullopt;
		method = &found->second;
	}
	std::vector<script_value> args;
	args.reserve(call->arguments.size());
	for (const auto& a : call->arguments) {
		const script_value* v = literal_of(a.get());
		if (!v) return std::nullopt;
		args.push_back(literal_with_engine(*v, eng));
	}
	const checked_result<script_value> result = [&]() -> checked_result<script_value> {
		if (method) {
			builtin_method_context ctx;
			ctx.engine_ref = eng;
			ctx.symbolizer = r.symbolizer;
			script_value receiver = literal_with_engine(*literal_of(m->object.get()), eng);
			return (*method)(ctx, receiver, args);
		}
		const script_value* argp[8];
		for (size_t k = 0; k < args.size(); ++k) { argp[k] = &args[k]; }
		return detail::eval_math_intrinsic(fn, argp, args.size(), eng);
	}();
	if (!result) return std::nullopt;
	const script_value& v = result.value();
	const type_info* stamp = v.type_info_raw();
	switch (v.raw_storage_index()) {
	case script_value::TYPEID_INT: if (stamp == detail::engine_access::get_type_info_int(*eng)) { return script_value(script_value::ast_literal_tag{}, v.unchecked_as_int()); } break;
	case script_value::TYPEID_FLOAT: if (stamp == detail::engine_access::get_type_info_float(*eng)) { return script_value(script_value::ast_literal_tag{}, v.unchecked_as_float()); } break;
	case script_value::TYPEID_BOOL: if (stamp == detail::engine_access::get_type_info_bool(*eng)) { return script_value(script_value::ast_literal_tag{}, v.unchecked_as_bool()); } break;
	case script_value::TYPEID_CHAR: if (stamp == detail::engine_access::get_type_info_char(*eng)) { return script_value(script_value::ast_literal_tag{}, v.unchecked_as_char()); } break;
	case script_value::TYPEID_STRING: if (stamp == detail::engine_access::get_type_info_string(*eng)) { return script_value(script_value::ast_literal_tag{}, v.unchecked_as_string()); } break;
	default: break;
	}
	return std::nullopt;
}

// a literal bool condition's truth: 1 or 0; -1 for anything else (an int's truthiness stays the run's)
int literal_truth(const expression* condition) {
	const script_value* v = literal_of(condition);
	return v && v->raw_storage_index() == k_bool ? (v->unchecked_as_bool() ? 1 : 0) : -1;
}

// Each walk returns a node's normal form when it differs from the node, else null: a node no rule touches, nor any of its parts, costs
// its visit and no count or allocation
expression_ptr walk_expression(const expression_ptr& e, const rules& r);
statement_ptr walk_statement(const statement_ptr& s, const rules& r);
template <class P> declaration_ptr walk_declaration(const P& d, const rules& r);

// a part's normal form into `out` when it differs, and whether it does
bool walk_part(const expression_ptr& p, expression_ptr& out, const rules& r) { out = walk_expression(p, r); return out != nullptr; }
bool walk_part(const statement_ptr& p, statement_ptr& out, const rules& r) { out = walk_statement(p, r); return out != nullptr; }
bool walk_part(const declaration_ptr& p, declaration_ptr& out, const rules& r) { out = walk_declaration(p, r); return out != nullptr; }
bool walk_part(const case_stmt_ptr& p, case_stmt_ptr& out, const rules& r);
bool walk_part(const default_stmt_ptr& p, default_stmt_ptr& out, const rules& r);
bool walk_part(const std::pair<expression_ptr, expression_ptr>& p, std::pair<expression_ptr, expression_ptr>& out, const rules& r) {
	const bool first = walk_part(p.first, out.first, r);
	const bool second = walk_part(p.second, out.second, r);
	if (first != second) { (first ? out.second : out.first) = first ? p.second : p.first; }
	return first || second;
}
// a list's: built only once an element changed
template <class E>
bool walk_part(const std::vector<E>& p, std::vector<E>& out, const rules& r) {
	bool changed = false;
	for (size_t i = 0; i < p.size(); ++i) {
		E n;
		if (walk_part(p[i], n, r)) {
			if (!changed) { changed = true; out.assign(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(i)); }
			out.push_back(std::move(n));
		} else if (changed) {
			out.push_back(p[i]);
		}
	}
	return changed;
}

// the node over its parts in normal form: null while no part changed, else a copy (every stamp kept) with the new parts
template <class T, class S, class... M>
std::shared_ptr<T> rebuilt(const S& self, const rules& r, M T::*... parts) {
	const T& n = static_cast<const T&>(self);
	if (const const_site* const site = detail::const_site_of(&self)) [[unlikely]] {
		for (const expression* key : detail::const_site_keys(&self, *site)) { r.awaited.push_back(key); }
	}
	std::tuple<M...> walked;
	std::array<bool, sizeof...(M)> changed{};
	[&]<size_t... I>(std::index_sequence<I...>) { ((changed[I] = walk_part(n.*parts, std::get<I>(walked), r)), ...); }(std::index_sequence_for<M...>{});
	if (std::none_of(changed.begin(), changed.end(), [](bool c) { return c; })) return nullptr;
	auto copy = std::make_shared<T>(n);
	[&]<size_t... I>(std::index_sequence<I...>) { ((changed[I] ? void(copy.get()->*parts = std::move(std::get<I>(walked))) : void()), ...); }(std::index_sequence_for<M...>{});
	return copy;
}

// the node over its rebuilt parts (made; null while none changed) after its own rule: null while it is the node as it stands
template <class P, class N>
P normal_of(const P& self, std::shared_ptr<N> made, const rules& r) {
	if (!made) return rewritten(self, r);
	P node = std::move(made);
	if (P result = rewritten(node, r)) return result;
	return node;
}

bool walk_part(const case_stmt_ptr& p, case_stmt_ptr& out, const rules& r) { if (p && r.seen) { r.seen->push_back(p); } out = p ? rebuilt<case_stmt>(*p, r, &case_stmt::value, &case_stmt::body) : nullptr; return out != nullptr; }
bool walk_part(const default_stmt_ptr& p, default_stmt_ptr& out, const rules& r) { if (p && r.seen) { r.seen->push_back(p); } out = p ? rebuilt<default_stmt>(*p, r, &default_stmt::body) : nullptr; return out != nullptr; }

// a nest past the stack keeps its spelling: the compilers walk it as written
bool past_stack(const rules& r) {
	if (!r.stack || !r.stack->low()) return false;
	r.cut_short = true;
	return true;
}

expression_ptr walk_expression(const expression_ptr& e, const rules& r) {
	if (!e || past_stack(r)) return nullptr;
	if (r.seen) { r.seen->push_back(e); }
	if (!r.awaited.empty() && !r.seen && std::find(r.awaited.begin(), r.awaited.end(), e.get()) != r.awaited.end()) return nullptr;
	static_assert(static_cast<int>(node_type::import_expr) == 18 && static_cast<int>(node_type::expression_stmt) == 20, "a new expression kind lists its parts here");
	switch (e->get_type()) {
	case node_type::binary_expr: return normal_of(e, rebuilt<binary_expr>(*e, r, &binary_expr::left, &binary_expr::right), r);
	case node_type::unary_expr: return normal_of(e, rebuilt<unary_expr>(*e, r, &unary_expr::operand), r);
	case node_type::assignment_expr: return normal_of(e, rebuilt<assignment_expr>(*e, r, &assignment_expr::target, &assignment_expr::value), r);
	case node_type::call_expr: return normal_of(e, rebuilt<call_expr>(*e, r, &call_expr::callee, &call_expr::arguments), r);
	case node_type::member_expr: return rebuilt<member_expr>(*e, r, &member_expr::object);
	case node_type::new_expr: return rebuilt<new_expr>(*e, r, &new_expr::arguments);
	case node_type::ternary_expr: return normal_of(e, rebuilt<ternary_expr>(*e, r, &ternary_expr::condition, &ternary_expr::then_expression, &ternary_expr::else_expression), r);
	case node_type::array_literal_expr: return rebuilt<array_literal_expr>(*e, r, &array_literal_expr::elements);
	case node_type::map_literal_expr: return rebuilt<map_literal_expr>(*e, r, &map_literal_expr::entries);
	case node_type::throw_expr: return rebuilt<throw_expr>(*e, r, &throw_expr::value);
	case node_type::yield_expr: return rebuilt<yield_expr>(*e, r, &yield_expr::value);
	case node_type::cast_expr: return rebuilt<cast_expr>(*e, r, &cast_expr::operand);
	default: return nullptr;   // a leaf; a lambda (its body is its own chunk, its node the mint's identity); an include or an import (its node keys its site)
	}
}

// a declaration, held as one or as the statement it also is
template <class P>
declaration_ptr walk_declaration(const P& d, const rules& r) {
	if (!d || past_stack(r)) return nullptr;
	if (r.seen) { r.seen->push_back(d); }
	switch (d->get_type()) {
	case node_type::variable_decl: return rebuilt<variable_decl>(*d, r, &variable_decl::initializer);
	case node_type::destructuring_decl: return rebuilt<destructuring_decl>(*d, r, &destructuring_decl::initializer);
	case node_type::statement_decl: return rebuilt<statement_decl>(*d, r, &statement_decl::statement);
	case node_type::expression_decl: return rebuilt<expression_decl>(*d, r, &expression_decl::expression);
	default: return nullptr;   // a function, a class, a namespace: each compiles on its own
	}
}

statement_ptr walk_statement(const statement_ptr& s, const rules& r) {
	if (!s || past_stack(r)) return nullptr;
	if (r.seen) { r.seen->push_back(s); }
	switch (s->get_type()) {
	case node_type::expression_stmt: return rebuilt<expression_stmt>(*s, r, &expression_stmt::expression);
	case node_type::block_stmt: return normal_of(s, rebuilt<block_stmt>(*s, r, &block_stmt::declarations), r);
	case node_type::if_stmt: return normal_of(s, rebuilt<if_stmt>(*s, r, &if_stmt::condition, &if_stmt::then_statement, &if_stmt::else_statement), r);
	case node_type::while_stmt: return normal_of(s, rebuilt<while_stmt>(*s, r, &while_stmt::condition, &while_stmt::body), r);
	case node_type::for_stmt: return rebuilt<for_stmt>(*s, r, &for_stmt::initializer, &for_stmt::condition, &for_stmt::update, &for_stmt::body);
	case node_type::range_for_stmt: return rebuilt<range_for_stmt>(*s, r, &range_for_stmt::container, &range_for_stmt::body);
	case node_type::return_stmt: return rebuilt<return_stmt>(*s, r, &return_stmt::value);
	case node_type::try_stmt: return rebuilt<try_stmt>(*s, r, &try_stmt::try_block, &try_stmt::catch_block);
	case node_type::switch_stmt: return rebuilt<switch_stmt>(*s, r, &switch_stmt::condition, &switch_stmt::cases, &switch_stmt::default_case);
	case node_type::variable_decl: case node_type::destructuring_decl: case node_type::statement_decl: case node_type::expression_decl:
		return walk_declaration(s, r);
	default: return nullptr;   // break, continue, fallthrough; a parallel_for (its body compiles in the workers, its node the body's key)
	}
}

// a block in a block that declares nothing of its own is its statements, in its place; a stop the block carried spans them (an empty
// block that carries one stays, the stop's code)
std::shared_ptr<block_stmt> flattened(const block_stmt& b, const rules& r) {
	if (r.seen || !r.folds) return nullptr;
	const auto spliced = [&](const declaration_ptr& d) -> const block_stmt* {
		if (!d || d->get_type() != node_type::statement_decl) return nullptr;
		const statement* st = static_cast<const statement_decl*>(d.get())->statement.get();
		if (!st || st->get_type() != node_type::block_stmt) return nullptr;
		auto* inner = static_cast<const block_stmt*>(st);
		for (const auto& x : inner->declarations) { if (declares_in_current_scope(x.get(), false)) return nullptr; }
		if (inner->declarations.empty() && r.stops && std::any_of(r.stops->begin(), r.stops->end(), [&](const dropped_stop& s) { return s.first == inner; })) return nullptr;
		return inner;
	};
	if (std::none_of(b.declarations.begin(), b.declarations.end(), [&](const declaration_ptr& d) { return spliced(d) != nullptr; })) return nullptr;
	std::vector<dropped_stop> no_stops;
	auto result = std::make_shared<block_stmt>(b);
	result->declarations.clear();
	for (const auto& d : b.declarations) {
		const block_stmt* inner = spliced(d);
		if (!inner) {
			result->declarations.push_back(d);
			continue;
		}
		for (dropped_stop& s : r.stops ? *r.stops : no_stops) {
			if (s.first == inner) { s.first = inner->declarations.front().get(); }
			if (s.last == inner) { s.last = inner->declarations.back().get(); }
		}
		result->declarations.insert(result->declarations.end(), inner->declarations.begin(), inner->declarations.end());
	}
	return result;
}

} // namespace

// An include in expression position declares its file's names in the scope it runs in
static bool runs_include(const expression* e) {
	std::vector<const expression*> work{e};
	while (!work.empty()) {
		e = work.back();
		work.pop_back();
		if (e && e->get_type() == node_type::include_expr) return true;
		detail::for_each_child_expression(e, [&](const expression* child) { work.push_back(child); });
	}
	return false;
}

// True when executing the node can define a name directly into the CURRENT scope's
// ENVIRONMENT, so an enclosing block must own a real one. Blocks whose statements
// all report false compile without op_scope_push/pop (hot for loop bodies).
// slot_decls_env_free: inside a callable body, slot-resident variable decls write
// the frame slot and never touch the environment (define_decl_value), so they
// don't need the scope either; a scope is not free, since every env push/reset
// bumps the global env epoch and so invalidates every vm lookup cache. Top-level
// decls define into the environment even when slotted, so top-level blocks keep
// their scopes.
bool declares_in_current_scope(const ast_node* node, bool slot_decls_env_free) {
	if (!node) return false;
	switch (node->get_type()) {
	case node_type::expression_stmt:
		return runs_include(static_cast<const expression_stmt*>(node)->expression.get());
	case node_type::expression_decl:
		return runs_include(static_cast<const expression_decl*>(node)->expression.get());
	case node_type::return_stmt:
		return runs_include(static_cast<const return_stmt*>(node)->value.get());
	case node_type::break_stmt:
	case node_type::continue_stmt:
	case node_type::fallthrough_stmt:
	case node_type::block_stmt:       // owns its own scope
	case node_type::for_stmt:         // compile_for pushes its own scope
	case node_type::parallel_for_stmt: // body is a separate worker function
	case node_type::try_stmt:         // two blocks; a catch variable with no slot binds in the scope its handler pushes
		return false;
	case node_type::range_for_stmt:   // loop variable lives in the iteration scope
		return runs_include(static_cast<const range_for_stmt*>(node)->container.get());
	case node_type::statement_decl:
		return declares_in_current_scope(static_cast<const statement_decl*>(node)->statement.get(), slot_decls_env_free);
	case node_type::if_stmt:          // a branch or a body that includes a file is a block (parser::substatement)
		return runs_include(static_cast<const if_stmt*>(node)->condition.get());
	case node_type::while_stmt:
		return runs_include(static_cast<const while_stmt*>(node)->condition.get());
	case node_type::variable_decl:
		return !slot_decls_env_free ||
		       static_cast<const variable_decl*>(node)->slot_index == SIZE_MAX ||
		       runs_include(static_cast<const variable_decl*>(node)->initializer.get());
	case node_type::switch_stmt: {
		auto* sw = static_cast<const switch_stmt*>(node);
		if (runs_include(sw->condition.get())) { return true; }
		for (const auto& c : sw->cases) {
			for (const auto& st : c->body) {
				if (declares_in_current_scope(st.get(), slot_decls_env_free)) { return true; }
			}
		}
		if (sw->default_case) {
			for (const auto& st : sw->default_case->body) {
				if (declares_in_current_scope(st.get(), slot_decls_env_free)) { return true; }
			}
		}
		return false;
	}
	default:
		return true;   // function decls, include/import: keep the scope
	}
}

bool loop_declares(const for_stmt& s, bool slot_decls_env_free) {
	return declares_in_current_scope(s.initializer.get(), slot_decls_env_free) || runs_include(s.condition.get()) || runs_include(s.update.get());
}

// the operation over its right operand's place, where a class's operator of the name writes through its T&
template <class T>
static expression_ptr over_operand_place(const expression_ptr& e, expression_ptr T::* operand, const rules& r) {
	expression_ptr place = r.operators && detail::binds_operand(*r.operators, *e) ? detail::operand_place(*r.operators, static_cast<const T&>(*e).*operand) : nullptr;
	if (!place) return nullptr;
	auto result = std::make_shared<T>(static_cast<const T&>(*e));
	(*result).*operand = std::move(place);
	return result;
}

expression_ptr rewritten(const expression_ptr& e, const rules& r) {
	if (!e || r.seen || !may_rewrite(e->get_type())) return nullptr;
	if (e->get_type() == node_type::assignment_expr) return over_operand_place(e, &assignment_expr::value, r);
	if (e->get_type() == node_type::binary_expr) { if (expression_ptr placed = over_operand_place(e, &binary_expr::right, r)) return placed; }
	if (!r.folds) return nullptr;
	std::optional<script_value> folded;
	switch (e->get_type()) {
	case node_type::unary_expr: folded = folded_unary(static_cast<const unary_expr*>(e.get())); break;
	case node_type::binary_expr: folded = folded_binary(static_cast<const binary_expr*>(e.get())); break;
	case node_type::call_expr: folded = folded_builtin_call(static_cast<const call_expr*>(e.get()), r); break;
	case node_type::ternary_expr: {
		auto* t = static_cast<const ternary_expr*>(e.get());
		const int truth = literal_truth(t->condition.get());
		if (truth < 0 || detail::aggregate_lowering_impl::contains_yield_expr((truth ? t->else_expression : t->then_expression).get())) return nullptr;
		const expression_ptr& chosen = truth ? t->then_expression : t->else_expression;
		if (t->static_unknown != chosen->static_unknown || t->const_argument != const_none) return nullptr;   // arms of two types: an auto parameter given it is a var; a const's refusal spells it whole
		// the conditional is the lvalue it picks only when both arms name storage (C++); else it is a value, as its arm must be
		if (detail::names_storage(t) || !detail::names_storage(chosen.get())) return chosen;
		return nullptr;
	}
	default: break;
	}
	if (folded) return std::make_shared<literal_expr>(e->location, *folded);
	return nullptr;
}

statement_ptr rewritten(const statement_ptr& s, const rules& r) {
	if (!s || r.seen || !r.folds || !may_rewrite(s->get_type())) return nullptr;
	const auto live = [&](const statement_ptr& arm) -> statement_ptr {
		if (!arm) return std::make_shared<if_stmt>(s->location, nullptr, nullptr, nullptr);   // the stop alone
		if (r.stops) { r.stops->push_back({arm.get(), arm.get(), s}); }
		return arm;
	};
	switch (s->get_type()) {
	case node_type::if_stmt: {
		auto* i = static_cast<const if_stmt*>(s.get());
		const int truth = literal_truth(i->condition.get());
		if (truth < 0 || detail::aggregate_lowering_impl::contains_yield((truth ? i->else_statement : i->then_statement).get())) return nullptr;
		return live(truth ? i->then_statement : i->else_statement);
	}
	case node_type::while_stmt: {
		auto* w = static_cast<const while_stmt*>(s.get());
		const int truth = literal_truth(w->condition.get());
		if (truth < 0 || (!truth && detail::aggregate_lowering_impl::contains_yield(w->body.get()))) return nullptr;
		return truth ? std::make_shared<for_stmt>(w->location, nullptr, nullptr, nullptr, w->body) : live(nullptr);
	}
	case node_type::block_stmt: {
		std::shared_ptr<block_stmt> flat = flattened(static_cast<const block_stmt&>(*s), r);
		const block_stmt& b = flat ? *flat : static_cast<const block_stmt&>(*s);
		if (b.declarations.size() != 1 || b.declarations[0]->get_type() != node_type::statement_decl) return flat;
		const statement_ptr& only = static_cast<const statement_decl*>(b.declarations[0].get())->statement;
		if (only && only->get_type() == node_type::block_stmt) return only;
		return flat;
	}
	default: return nullptr;
	}
}

std::shared_ptr<block_stmt> walk(const std::shared_ptr<block_stmt>& body, const rules& r) {
	if (!body) return body;
	std::shared_ptr<block_stmt> result = rebuilt<block_stmt>(*body, r, &block_stmt::declarations);
	if (auto flat = flattened(result ? *result : *body, r)) return flat;
	return result ? result : body;
}

declaration_ptr walk(const declaration_ptr& d, const rules& r) {
	declaration_ptr result = walk_declaration(d, r);
	return result ? result : d;
}

expression_ptr walk(const expression_ptr& e, const rules& r) {
	expression_ptr result = walk_expression(e, r);
	return result ? result : e;
}

std::vector<std::shared_ptr<ast_node>> nodes_of(const expression_ptr& e) {
	std::vector<std::shared_ptr<ast_node>> result;
	rules r;
	r.seen = &result;
	walk_expression(e, r);
	return result;
}

std::vector<std::shared_ptr<ast_node>> nodes_of(const statement_ptr& s) {
	std::vector<std::shared_ptr<ast_node>> result;
	rules r;
	r.seen = &result;
	walk_statement(s, r);
	return result;
}

} // namespace jai::vm::normal_form
