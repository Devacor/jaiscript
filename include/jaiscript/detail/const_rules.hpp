#pragma once

#ifndef __JAISCRIPT_DETAIL_CONST_RULES_HPP__
#define __JAISCRIPT_DETAIL_CONST_RULES_HPP__

// const: the texts, the receiver-writes verdict of a method, and the run time's half of a const_runtime
// verdict. ONE kernel for the checker (load diagnostics and the stamps) and both backends (the guard at a stamped node).
//
// A write through a const is a write whose path from the const name crosses no handle (a shared_ptr or weak_ptr: past it the
// pointee, which the const does not own). The checker decides every path whose steps it can type; a path through a var is
// decided here, when the node runs, by walking the path's values without running code.

#include <jaiscript/core/overload_resolution.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/operand_place.hpp>
#include <jaiscript/detail/structural_equality.hpp>
#include <jaiscript/detail/ref_param_writes.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/string_mutator_receiver.hpp>
#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/member_display_name.hpp>
#include <jaiscript/detail/format_spec.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <jaiscript/detail/body_walker.hpp>
#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace jai::detail {

	// ---------------------------------------------------------------- texts

	inline std::string const_spelled(const expression* e) {
		std::string s = target_spelling(e);
		if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') { s = s.substr(1, s.size() - 2); }
		return s;
	}

	inline bool const_names_root(const expression* e) {
		return e && (e->get_type() == node_type::identifier_expr ||
		             (e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static));
	}

	inline std::string const_store_text(const expression* target, std::string_view root) {
		const std::string spelled = const_spelled(target);
		if (const_names_root(target)) { return "Cannot assign to '" + spelled + "': it is read-only"; }
		return "Cannot assign to '" + spelled + "': it is read-only ('" + std::string(root) + "' is const)";
	}
	inline std::string const_store_diagnostic(const expression* target, std::string_view root) {
		const std::string spelled = const_spelled(target);
		if (const_names_root(target)) { return "cannot assign to const '" + spelled + "'"; }
		return "cannot assign to '" + spelled + "': '" + std::string(root) + "' is const";
	}
	inline std::string const_call_start(const expression* receiver, std::string_view root, std::string_view method) {
		const std::string shown = const_method_display(method);
		return "Cannot call '" + shown + "' on '" + const_spelled(receiver) + "': '" + std::string(root) + "' is const and '" + shown + "'";
	}
	inline std::string const_call_end(bool builtin, size_t line) {
		std::string out = builtin ? " changes it" : " writes its receiver";
		if (line != 0) { out += " (line " + std::to_string(line) + ")"; }
		return out;
	}
	inline std::string const_call_text(const expression* receiver, std::string_view root, std::string_view method, bool builtin, size_t line) {
		return const_call_start(receiver, root, method) + const_call_end(builtin, line);
	}
	// a C++ method the binding marks non-const (a method, an operator, a conversion) called on a const value
	inline std::string const_host_call_text(const expression* receiver, std::string_view root, std::string_view method) {
		return "Cannot call '" + std::string(method) + "' on '" + const_spelled(receiver) + "': '" + std::string(root) + "' is const and '" +
		       std::string(method) + "' is a non-const C++ method";
	}
	inline std::string const_bind_text(std::string_view name, std::string_view declared, const expression* source, std::string_view root, bool element) {
		std::string what = element ? "an element of const '" + std::string(root) + "'"
		                 : const_names_root(source) ? "const '" + std::string(root) + "'"
		                 : "'" + const_spelled(source) + "' of const '" + std::string(root) + "'";
		return "Cannot bind '" + std::string(name) + "' (declared " + std::string(declared) + ") to " + what + "; declare it const " +
		       std::string(declared) + " or auto&";
	}
	inline std::string const_argument_text(const expression* argument, std::string_view root, std::string_view parameter, std::string_view callee, size_t line) {
		std::string what = const_names_root(argument) ? "const '" + std::string(root) + "'" : "'" + const_spelled(argument) + "' of const '" + std::string(root) + "'";
		const bool lambda = callee == "<lambda>";
		const std::string named = "'" + std::string(callee) + "'";
		const std::string taker = parameter.empty() ? std::string("a T& parameter") : "parameter '" + std::string(parameter) + "'";   // C++ keeps no name
		std::string out = "Cannot pass " + what + " to " + taker + " of " + (lambda ? "lambda" : named) + ": " + (lambda ? "the lambda" : named) + " writes through it";
		if (line != 0) { out += " (line " + std::to_string(line) + ")"; }
		return out;
	}
	// what a call runs, as a refusal of its argument names it: a method, a function with its namespace or class, a class
	inline std::string const_callee_name(const expression* call) {
		if (call->get_type() == node_type::new_expr) {
			const type_info* const made = static_cast<const new_expr*>(call)->type.get();
			return made->base_type == script_value_type::jai_shared_ptr_type ? made->element_type()->type_name : made->type_name;
		}
		const expression* const callee = static_cast<const call_expr*>(call)->callee.get();
		const auto* const method = callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(callee) : nullptr;
		return method && !method->is_static ? std::string(method->member) : const_spelled(callee);
	}
	inline std::string const_cast_text(const expression* operand, std::string_view root, std::string_view target) {
		std::string what = const_names_root(operand) ? "const '" + std::string(root) + "'" : "'" + const_spelled(operand) + "' of const '" + std::string(root) + "'";
		return "Cannot cast " + what + " to " + std::string(target) + ": cast<" + std::string(target.substr(0, target.size() && target.back() == '&' ? target.size() - 1 : target.size())) +
		       ">(" + const_spelled(operand) + ") copies it";
	}
	inline std::string const_return_text(const expression* value, std::string_view root, std::string_view fn, std::string_view declared) {
		std::string what = const_names_root(value) ? "const '" + std::string(root) + "'" : "'" + const_spelled(value) + "' of const '" + std::string(root) + "'";
		return "Cannot return " + what + " from '" + std::string(fn) + "' by reference (declared -> " + std::string(declared) + "); return it by value";
	}
	// A map's key, which a range-for names const (C++'s pair<const K, V>): the run time's texts, lowercase at load
	inline std::string key_store_text(const expression* target) {
		return "Cannot mutate '" + const_spelled(target) + "': map keys are read-only";
	}
	inline std::string key_call_text(const expression* receiver, std::string_view method, bool builtin, size_t line) {
		std::string out = "Cannot mutate '" + const_spelled(receiver) + "': map keys are read-only";
		if (builtin) { return out; }
		out += " and '" + std::string(member_display_name(method)) + "' writes its receiver";
		if (line != 0) { out += " (line " + std::to_string(line) + ")"; }
		return out;
	}
	// the copy's name in the remedy: k, or key when the path's root is named k
	inline std::string key_alias_text(const expression* e) {
		const std::string spelled = const_spelled(e);
		const size_t root_end = spelled.find_first_of(".[");
		const std::string copy = spelled.substr(0, root_end) == "k" ? "key" : "k";
		return "Cannot alias '" + spelled + "': map keys are read-only (copy it instead: var " + copy + " = " + spelled + ", or take it as const T&)";
	}

	// a checker message: the run time's text with a lowercase first letter
	inline std::string const_lowercase(std::string text) {
		if (!text.empty() && text[0] >= 'A' && text[0] <= 'Z') { text[0] = static_cast<char>(text[0] - 'A' + 'a'); }
		return text;
	}

	// the type a declaration's T& refers to (null for auto&), or the declared type
	inline const type_info* const_referent(const type_info* t) {
		if (t && t->base_type == script_value_type::jai_reference_type) { return t->type_params.empty() ? nullptr : t->type_params[0].get(); }
		return t;
	}
	inline bool const_handle_type(const type_info* t) {
		return t && (t->base_type == script_value_type::jai_shared_ptr_type || t->base_type == script_value_type::jai_weak_ptr_type);
	}

	// ---------------------------------------------------------------- the methods a use of an instance runs

	// The operator and conversion methods a use of a value may run on the instance it is, by the names its class declares them
	// under (operator int is to_int); bit i of tree: names[i] may run on every instance the value holds too (its text, a memberwise
	// comparison, a key's ordering); bit i of gated: names[i] runs only on a class that declares names[0] (the right operand of ==
	// answers through its <=>). The parallel barrier judges them against a captured object as it judges the methods called on one
	struct operand_dispatch {
		std::array<std::string_view, 4> names{};
		uint8_t count = 0;
		uint8_t tree = 0;
		uint8_t gated = 0;
	};
	// An operand of a binary operator (left or right of op): its class's operator, the <=> a comparison falls back to, the equality
	// either side answers, its text when the other operand may be a string; a subscript's container takes operator[], its index
	// orders as a key
	inline operand_dispatch binary_operand_dispatch(token_type op, bool left, bool other_may_be_text) {
		switch (op) {
			case token_type::plus:
				if (left) { return other_may_be_text ? operand_dispatch{ { "+", "to_string" }, 2, 2 } : operand_dispatch{ { "+" }, 1, 0 }; }
				return other_may_be_text ? operand_dispatch{ { "to_string" }, 1, 1 } : operand_dispatch{};
			case token_type::minus: return left ? operand_dispatch{ { "-" }, 1, 0 } : operand_dispatch{};
			case token_type::star: return left ? operand_dispatch{ { "*" }, 1, 0 } : operand_dispatch{};
			case token_type::slash: return left ? operand_dispatch{ { "/" }, 1, 0 } : operand_dispatch{};
			case token_type::percent: return left ? operand_dispatch{ { "%" }, 1, 0 } : operand_dispatch{};
			case token_type::ampersand: return left ? operand_dispatch{ { "&" }, 1, 0 } : operand_dispatch{};
			case token_type::pipe: return left ? operand_dispatch{ { "|" }, 1, 0 } : operand_dispatch{};
			case token_type::caret: return left ? operand_dispatch{ { "^" }, 1, 0 } : operand_dispatch{};
			case token_type::left_shift: return left ? operand_dispatch{ { "<<" }, 1, 0 } : operand_dispatch{};
			case token_type::right_shift: return left ? operand_dispatch{ { ">>" }, 1, 0 } : operand_dispatch{};
			case token_type::equal_equal: return left ? operand_dispatch{ { "==", "<=>" }, 2, 3 } : operand_dispatch{ { "<=>", "==" }, 2, 3, 2 };
			case token_type::bang_equal: return left ? operand_dispatch{ { "!=", "==", "<=>" }, 3, 6 } : operand_dispatch{ { "<=>", "==" }, 2, 3, 2 };
			case token_type::less: return left ? operand_dispatch{ { "<", "<=>" }, 2, 0 } : operand_dispatch{ { "<=>" }, 1, 0 };
			case token_type::less_equal: return left ? operand_dispatch{ { "<=", "<=>" }, 2, 0 } : operand_dispatch{ { "<=>" }, 1, 0 };
			case token_type::greater: return left ? operand_dispatch{ { ">", "<=>" }, 2, 0 } : operand_dispatch{ { "<=>" }, 1, 0 };
			case token_type::greater_equal: return left ? operand_dispatch{ { ">=", "<=>" }, 2, 0 } : operand_dispatch{ { "<=>" }, 1, 0 };
			case token_type::spaceship: return operand_dispatch{ { "<=>" }, 1, 1 };
			case token_type::ampersand_ampersand: case token_type::pipe_pipe: return operand_dispatch{ { "to_bool" }, 1, 0 };
			case token_type::left_bracket: return left ? operand_dispatch{ { "[]" }, 1, 0 } : operand_dispatch{ { "<", "<=>", "==", "hash" }, 4, 15 };
			default: return {};
		}
	}
	inline operand_dispatch unary_operand_dispatch(token_type op) {
		switch (op) {
			case token_type::minus: return operand_dispatch{ { "-" }, 1, 0 };
			case token_type::plus: return operand_dispatch{ { "+" }, 1, 0 };
			case token_type::tilde: return operand_dispatch{ { "~" }, 1, 0 };
			case token_type::bang: return operand_dispatch{ { "to_bool" }, 1, 0 };
			default: return {};
		}
	}
	// The method whose result an expression is, by the name its class declares it under, and what it runs on: x.f(a), x + a, -x, x[a], x(a)
	// (which may be a call of a function x). What it hands back by T& is followed by one rule, however it is written
	struct result_method {
		const expression* receiver = nullptr;
		std::string_view name;
		std::span<const expression_ptr> arguments;
	};
	inline result_method method_of_result(const expression* e) {
		result_method result;
		if (e->get_type() == node_type::call_expr) {
			auto* call = static_cast<const call_expr*>(e);
			auto* m = call->callee && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
			if (!m || !m->is_static) { result = { m ? m->object.get() : call->callee.get(), m ? m->member : std::string_view("()"), call->arguments }; }
		} else if (e->get_type() == node_type::binary_expr) {
			auto* b = static_cast<const binary_expr*>(e);
			result = { b->left.get(), binary_operand_dispatch(b->op.type, true, false).names[0], { &b->right, 1 } };
		} else if (e->get_type() == node_type::unary_expr) {
			auto* u = static_cast<const unary_expr*>(e);
			result = { u->operand.get(), unary_operand_dispatch(u->op.type).names[0], {} };
		}
		const bool operates = e->get_type() == node_type::call_expr || (!result.name.empty() && const_symbol_name(result.name));   // no && and no !
		return operates ? result : result_method{};
	}
	// What a path's steps start from; through_calls: the methods and operators run on the way are steps too
	inline const expression* const_path_base(const expression* path, bool through_calls) {
		while (path) {
			if (const expression* receiver = through_calls ? method_of_result(path).receiver : nullptr) { path = receiver; }
			else if (path->get_type() == node_type::member_expr && !static_cast<const member_expr*>(path)->is_static) { path = static_cast<const member_expr*>(path)->object.get(); }
			else if (path->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(path)->op.type == token_type::left_bracket) { path = static_cast<const binary_expr*>(path)->left.get(); }
			else if (path->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(path)->implicit_ref) { path = static_cast<const cast_expr*>(path)->operand.get(); }
			else { break; }
		}
		return path;
	}
	inline operand_dispatch condition_dispatch() { return operand_dispatch{ { "to_bool" }, 1, 0 }; }
	inline operand_dispatch text_dispatch() { return operand_dispatch{ { "to_string" }, 1, 1 }; }
	// A key a map orders, and its probe (a subscript, has, contains, get)
	inline operand_dispatch key_dispatch() { return operand_dispatch{ { "<", "<=>", "==", "hash" }, 4, 15 }; }
	// An array's search (contains, has, index_of) asks element == probe
	inline operand_dispatch search_dispatch(bool element) {
		return element ? binary_operand_dispatch(token_type::equal_equal, true, false) : binary_operand_dispatch(token_type::equal_equal, false, false);
	}
	// Whether that asks element == probe, on a receiver of this type (null: no declaration tells, so a map's key order counts; index_of is an array's alone)
	inline bool searches_elements(std::string_view name, const type_info* receiver) {
		return name == "index_of" || (receiver && receiver->base_type == script_value_type::jai_array_type);
	}
	// What a container's builtin runs on each element of an array, or on the keys of a map (its [] is a get): join their text, a search the
	// comparison with the value asked for, a lookup the keys' order
	inline operand_dispatch element_dispatch(std::string_view builtin, bool array) {
		if (builtin == "join") { return text_dispatch(); }
		if (builtin == "contains" || builtin == "has" || builtin == "index_of") { return array ? search_dispatch(true) : key_dispatch(); }
		return !array && (builtin == "get" || builtin == "erase" || builtin == "remove") ? key_dispatch() : operand_dispatch{};
	}
	// What of a use on a value runs on the values it holds
	inline operand_dispatch held_dispatch(const operand_dispatch& d) {
		operand_dispatch result;
		result.gated = d.gated;
		for (uint8_t i = 0; i < d.count; ++i) {
			if ((d.tree >> i) & 1u) { result.names[result.count] = d.names[i]; result.tree |= static_cast<uint8_t>(1u << result.count++); }
		}
		return result;
	}
	// A conversion into a slot declared t (int k = x, a by-value int parameter, a return, cast<int>(x), int(x))
	inline operand_dispatch conversion_dispatch(const type_info* t) {
		if (!t) { return {}; }
		switch (t->base_type) {
			case script_value_type::jai_int_type: return operand_dispatch{ { "to_int" }, 1, 0 };
			case script_value_type::jai_float_type: return operand_dispatch{ { "to_float" }, 1, 0 };
			case script_value_type::jai_bool_type: return operand_dispatch{ { "to_bool" }, 1, 0 };
			case script_value_type::jai_char_type: return operand_dispatch{ { "to_char" }, 1, 0 };
			case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type: return text_dispatch();
			default: return {};
		}
	}
	inline operand_dispatch conversion_dispatch_by_name(std::string_view primitive) {
		if (primitive == "int") { return operand_dispatch{ { "to_int" }, 1, 0 }; }
		if (primitive == "float") { return operand_dispatch{ { "to_float" }, 1, 0 }; }
		if (primitive == "bool") { return operand_dispatch{ { "to_bool" }, 1, 0 }; }
		if (primitive == "char") { return operand_dispatch{ { "to_char" }, 1, 0 }; }
		if (primitive == "string" || primitive == "utf8_string") { return text_dispatch(); }
		return {};
	}
	// The builtins that take a value's text (print, format, to_string and their kind, a template splice's formatter)
	inline bool text_taking_builtin(std::string_view name) {
		return name == "print" || name == "println" || name == "format" || name == "to_string" || name == "printf" || name == "vformat" || name == "format_value" ||
		       name == k_splice_formatter;
	}
	// The other operand of a +: a literal number, bool or char is never text
	inline bool operand_may_be_text(const expression* e) {
		if (!e || e->get_type() != node_type::literal_expr) { return true; }
		const script_value& v = static_cast<const literal_expr*>(e)->value;
		return !(v.is_int() || v.is_float() || v.is_bool() || v.is_char() || v.is_null());
	}
	inline bool type_may_hold_text(const type_info* t) {
		return !t || t->base_type == script_value_type::jai_any_type || t->base_type == script_value_type::jai_string_type || t->base_type == script_value_type::jai_utf8_string_type;
	}

	// One step of a binary's dispatch, in the run time's order: the operand whose class runs `name` (right: the right operand's), when
	// its class declares it with an overload taking the other operand; beside_text: when the other operand is text, which the builtin +
	// joins with this one's to_string; other_class: only when the operands' classes differ (C++20's reversed ==)
	struct const_step {
		bool right = false;
		std::string_view name;
		bool beside_text = false;
		bool other_class = false;
	};
	inline std::string_view const_comparison_name(token_type op) {
		switch (op) {
			case token_type::less: return "<";
			case token_type::less_equal: return "<=";
			case token_type::greater: return ">";
			default: return ">=";
		}
	}
	inline size_t const_binary_steps(token_type op, std::array<const_step, 6>& out) {
		size_t n = 0;
		auto add = [&](bool right, std::string_view name, bool text = false, bool other_class = false) { out[n++] = const_step{ right, name, text, other_class }; };
		switch (op) {
			case token_type::plus: add(false, "+"); add(false, "to_string", true); add(true, "to_string", true); break;
			case token_type::less: case token_type::less_equal: case token_type::greater: case token_type::greater_equal:
				add(false, const_comparison_name(op)); add(false, "<=>"); add(true, "<=>"); break;
			case token_type::bang_equal: add(false, "!="); [[fallthrough]];
			case token_type::equal_equal: add(false, "=="); add(true, "==", false, true); add(false, "<=>"); add(true, "<=>"); break;
			case token_type::spaceship: add(false, "<=>"); add(true, "<=>"); break;
			default: if (compound_index(op) != 0) { add(false, binary_op_name(op)); } break;   // - * / % & | ^ << >>
		}
		return n;
	}

	// ---------------------------------------------------------------- the receiver-writes verdict

	struct receiver_write {
		bool writes = false;
		bool certain = false;   // false: a write the analysis could not type (a path through a var); the run time lets it run
		size_t line = 0, column = 0;
		bool handed_back = false;   // analyze_argument: the call returns the argument or a part of it by reference
	};

	inline bool const_handle_value(const script_value& v);
	inline const class_definition* const_value_class(const script_value& v_in, engine* eng);

	inline value_kind const_value_kind(const script_value& held, engine* eng) {
		static const type_info handle(script_value_type::jai_shared_ptr_type), array(script_value_type::jai_array_type), map(script_value_type::jai_map_type),
		                       text(script_value_type::jai_string_type);
		if (held.is_null()) { return {}; }
		const type_info* const type = held.type_info_raw();
		if (const_handle_value(held)) { return { nullptr, const_handle_type(type) ? type : &handle }; }
		if (const class_definition* cls = const_value_class(held, eng)) { return { cls, nullptr }; }
		if (type && type->base_type == held.current_type()) { return { nullptr, type }; }
		return { nullptr, held.is_array() ? &array : held.is_map() ? &map : held.is_string() ? &text : nullptr };
	}

	inline std::optional<script_value> const_element_at(const script_value& of, const script_value& key, engine* eng) {
		if (of.is_array()) {
			if (!key.is_int()) { return std::nullopt; }
			const auto& elements = *of.unchecked_get_array_storage();
			const script_int ix = key.unchecked_as_int();
			if (ix < 0 || static_cast<size_t>(ix) >= elements.size()) { return std::nullopt; }
			return elements.get(static_cast<size_t>(ix), eng).deref();
		}
		if (!of.is_map()) { return std::nullopt; }
		const auto& entries = of.as_map();
		const auto it = entries.find(key);
		return it == entries.end() ? std::nullopt : std::optional<script_value>(it->second.deref());
	}

	// Where a storage stands as a call is judged: the steps to it (null: a loop's element) from the object the call is about; null: no judgment has one
	struct value_standing {
		const script_value* of = nullptr;
		std::vector<const expression*> steps;
	};

	// Whether a step names one part whatever runs: a field, an element by a literal key, first(), front(), last() or back()
	inline bool const_step_settled(const expression* step) {
		if (!step) { return false; }
		const node_type t = step->get_type();
		if (t == node_type::member_expr || t == node_type::identifier_expr) { return true; }
		const auto* const call = t == node_type::call_expr ? static_cast<const call_expr*>(step) : nullptr;
		const expression* const key = !call ? static_cast<const binary_expr*>(step)->right.get() : call->arguments.empty() ? nullptr : call->arguments[0].get();
		return !key || key->get_type() == node_type::literal_expr;
	}
	// The part of `of` such a step names, none past a handle, which leaves the object
	inline std::optional<script_value> const_step_value(const script_value& of, const expression* step, engine* eng, string_symbolizer* symbolizer) {
		if (const_handle_value(of)) { return std::nullopt; }
		const node_type t = step->get_type();
		if (t == node_type::binary_expr) { return const_element_at(of, static_cast<const literal_expr*>(static_cast<const binary_expr*>(step)->right.get())->value, eng); }
		if (t == node_type::call_expr) {
			const auto* const call = static_cast<const call_expr*>(step);
			if (!call->arguments.empty()) { return const_element_at(of, static_cast<const literal_expr*>(call->arguments[0].get())->value, eng); }
			const bool first = static_cast<const member_expr*>(call->callee.get())->member.front() == 'f';
			return of.is_array() ? const_element_at(of, script_value(first ? script_int(0) : static_cast<script_int>(of.unchecked_get_array_storage()->size()) - 1, eng), eng) : std::nullopt;
		}
		const auto* const m = t == node_type::member_expr ? static_cast<const member_expr*>(step) : nullptr;
		const std::string_view name = m ? std::string_view(m->member) : std::string_view(static_cast<const identifier_expr*>(step)->name);
		if (of.is_map()) { return const_element_at(of, script_value(script_string(name), eng), eng); }
		const auto instance = const_cast<script_value&>(of).get_class_instance();
		const uint64_t spelled = m ? m->member_id : static_cast<const identifier_expr*>(step)->symbol_id;
		const uint64_t id = spelled != UINT64_MAX ? spelled : symbolizer->find(name).value_or(UINT64_MAX);
		const script_value* const field = instance && id != UINT64_MAX ? instance->find_script_field_value(id) : nullptr;
		return field ? std::optional<script_value>(field->deref()) : std::nullopt;
	}
	inline std::optional<script_value> const_standing_value(const value_standing& at, engine* eng, string_symbolizer* symbolizer) {
		std::optional<script_value> result = at.of ? std::optional<script_value>(*at.of) : std::nullopt;
		for (const expression* step : at.steps) { result = result && const_step_settled(step) ? const_step_value(*result, step, eng, symbolizer) : std::nullopt; }
		return result;
	}

	// What stands where `steps` lead from `of`: over an element any key may pick, what stands there from every one; nothing told where two differ, where a
	// handle is among those a key picks, and where only code tells
	inline value_kind const_kind_at(const script_value& of, std::span<const expression* const> steps, engine* eng, string_symbolizer* symbolizer) {
		if (steps.empty()) { return const_value_kind(of, eng); }
		const expression* const step = steps.front();
		steps = steps.subspan(1);
		if (const_step_settled(step)) {
			const std::optional<script_value> named = const_step_value(of, step, eng, symbolizer);
			return named ? const_kind_at(*named, steps, eng, symbolizer) : value_kind{};
		}
		value_kind result;
		bool first = true;
		const auto told = [&](const script_value& element) {
			const value_kind kind = const_kind_at(element.deref(), steps, eng, symbolizer);
			result = (std::exchange(first, false) || kind == result) && !(step && const_handle_type(kind.type)) ? kind : value_kind{};
			return static_cast<bool>(result);
		};
		if (of.is_array()) {
			const auto& elements = *of.unchecked_get_array_storage();
			const size_t asked = elements.is_typed() && elements.kind() != script_array::kind_t::obj ? std::min<size_t>(elements.size(), 1) : elements.size();
			for (size_t i = 0; i < asked && told(elements.get(i, eng)); ++i) {}
		} else if (of.is_map()) {
			for (const auto& entry : of.as_map()) { if (!told(entry.second)) { break; } }
		}
		return result;
	}

	// Whether the slots a verdict read (value_reads) hold in `on` what they held
	inline bool const_held_stands(const value_reads& held, const script_value& on, engine* eng, string_symbolizer* symbolizer) {
		return std::all_of(held.begin(), held.end(), [&](const auto& read) { return const_kind_at(on, read.first, eng, symbolizer) == read.second; });
	}

	// What the analysis may ask: a field's declared type in a class (is_field false: no such field), a class's methods of a name
	// (false: the class is out of reach, or a C++ class declares it), those the classes derived from it declare (null: a C++ class's),
	// and the free functions (ref_param_writes' resolver)
	struct receiver_view {
		std::function<const type_info*(std::string_view cls, std::string_view field, bool& is_field)> field_type;
		std::function<bool(std::string_view cls, std::string_view name, std::vector<const function_decl*>& out)> methods;
		std::function<void(std::string_view cls, std::string_view name, std::vector<const function_decl*>& out)> overrides;
		// The class super:: names in the code of method `name` with this body: the base of the class that declares it, cls or one it
		// derives from (an override's own, to a view that knows the program); without a body, the one super(...) runs in cls's constructors.
		// Empty: none is known
		std::function<std::string(std::string_view cls, std::string_view name, const statement* body)> super_class;
		ref_write_resolver functions;
		// The classes deriving from cls (empty: every class) that a field declared cls may hold here. Set by the parallel barrier, which
		// knows the values: a call on a part of the receiver is then judged for each, an element of a field's container included
		std::function<void(std::string_view cls, std::vector<std::string>& out)> derived;
		// Whether an object that slots declared cls hold here may be one of `other`; unset: any may. Set by the parallel barrier
		std::function<bool(std::string_view cls, std::string_view other)> may_be;
		// The constructors a script class declares (false: no script class of the name)
		std::function<bool(std::string_view cls, std::vector<ref_write_callee>& out)> constructors;
		// The declared type of the static field or the program's variable a bare name in the code of cls stands for, where the load knows it
		std::function<const type_info*(std::string_view cls, std::string_view name)> variable;
		// Whether a callee none of these tells (a C++ one by its name or path, a method on a receiver of no known class) may write its
		// argument i of argc through a reference; unset: it may. Set by the parallel barrier, as the next is
		std::function<bool(std::string_view callee, bool method, std::string_view space, size_t i, size_t argc)> unseen_writes;
		// Whether copying an instance of cls (empty: any the receiver holds) may write it: its class, or one it holds, declares T(T& from)
		std::function<bool(std::string_view cls)> copy_writes;
		// The declared types of a script class's fields. Set by the parallel barrier: a use (a text, a comparison, a lookup) is then judged by
		// the classes of what an object without an answer of its own, or a container, holds
		std::function<void(std::string_view cls, std::vector<const type_info*>& out)> field_types;
		// const_kind_at, and what notes the slots it was asked for. Set by the run time's judgment of a call, which has the object: a slot no
		// declaration types is then what it holds
		std::function<value_kind(const value_standing& at)> kind_at;
		value_reads* held = nullptr;
	};

	// Whether a method writes the instance it is called on: a store to a part of it or a handle's reset() there, a call on a part
	// that writes it, a mutating builtin on one, a part passed to a writing reference parameter or an unseen callee, a mutable alias
	// of a part written through, the same inside the lambdas the body creates. A part is what `path` follows from the receiver:
	// fields, elements, a conditional's arms, the results of the methods that hand one back. Writing statics or globals is not a
	// receiver write, nor is returning a field by reference (the caller's path takes the step). Recursion is read-only until a write
	// is found. With dispatch, an operator, a conversion or a property's getter the method's own uses run on the receiver or on a field
	// (operand_dispatch) writes it when that method does: the parallel barrier's judgment of a captured object; the const rules leave
	// operators to the run time
	class receiver_write_analysis {
		struct walk;
		// the names a lambda's body stands among: the first `names` of the walk that calls it
		struct surroundings { const walk* of; size_t names; const lambda_expr* code; };
	public:
		explicit receiver_write_analysis(receiver_view v, bool dispatch = false) : view_(std::move(v)), dispatch_(dispatch) {}

		// given: the arguments the call passes; past them it takes the parameters' defaults (SIZE_MAX: no call is judged, so none). self: the
		// object it runs on, where the judgment has it
		receiver_write analyze(const function_decl* method, std::string_view cls, size_t given = SIZE_MAX, const value_standing& self = {}) {
			receiver_write none;
			if (!method || !method->body || method->is_static) { return none; }
			for (const auto& [f, of, with] : in_progress_) { if (f == method && of == cls && with == given) { return none; } }
			in_progress_.emplace_back(method, cls, given);   // a call that gives fewer arguments runs defaults of its own
			walk w(*this, method->name, method->parameters, method->body.get(), cls, method->return_type.get());
			w.self = self;
			w.defaulted(method->parameters, given);
			w.stmt(method->body.get());
			in_progress_.pop_back();
			return w.found;
		}

		// the overloads of `name` in `cls` a call may run (analyze_each). Where the class declares none, the operator() of what its field of the
		// name holds: a function writes nothing of the object. call, by: the call judged, and the walk of the body it stands in
		receiver_write analyze_methods(std::string_view cls, std::string_view name, size_t given = SIZE_MAX, const value_standing& self = {}, const call_expr* call = nullptr, const walk* by = nullptr) {
			std::vector<const function_decl*> out;
			const expression* const callee = call ? call->callee.get() : nullptr;
			const bool told = view_.methods && view_.methods(cls, name, out);
			if (told && !out.empty()) { return analyze_each(out, cls, given, self, call, by); }
			storage field;
			if (view_.field_types || !called_field(cls, name, self, callee, field) || !field.known) { return receiver_write{true, false}; }
			const std::string of = field.class_name();
			if (of.empty()) { return {}; }
			const receiver_write own = analyze_methods(of, "()", given, field.stands);
			if (own.writes || !view_.overrides) { return own; }
			view_.overrides(of, "()", out);
			const bool below = std::any_of(out.begin(), out.end(), [&](const function_decl* f) { return !f || analyze(f, of, given, field.stands).writes; });
			return receiver_write{below, false};
		}
		// Whether any overload writes, whatever count of arguments it takes: asked where no one call tells it (the parallel barrier, of an operator)
		bool any_overload_writes(std::string_view cls, std::string_view name, size_t given) {
			std::vector<const function_decl*> out;
			if (view_.methods) { (void)view_.methods(cls, name, out); }
			return std::any_of(out.begin(), out.end(), [&](const function_decl* f) { return !f || analyze(f, cls, given).writes; }) || analyze_methods(cls, name, given).writes;
		}

		// certain when each overload the call may run certainly writes, a write when any does: the one its arguments settle, else each that takes
		// their count
		receiver_write analyze_each(const std::vector<const function_decl*>& overloads, std::string_view cls, size_t given = SIZE_MAX, const value_standing& self = {}, const call_expr* call = nullptr, const walk* by = nullptr) {
			receiver_write r;
			bool all_certain = true;
			const function_decl* const settled = by && overloads.size() > 1 ? by->settled_by_arguments(overloads, *call) : nullptr;
			const auto runs = [&](const function_decl* f) { return settled ? f == settled : given == SIZE_MAX || !f || arity_accepts(f->parameters, given); };
			const bool any = std::any_of(overloads.begin(), overloads.end(), runs);
			for (const auto* f : overloads) {
				if (any && !runs(f)) { continue; }
				receiver_write w = analyze(f, cls, given, self);
				if (w.writes) {
					if (!r.writes) { r.line = w.line; r.column = w.column; }
					r.writes = true;
					all_certain = all_certain && w.certain;
				} else {
					all_certain = false;
				}
			}
			r.certain = r.writes && all_certain;
			return r;
		}

		// the storage a path ends on: its declared type, or the receiver's class for `this`; known when every step typed it. entry: a map's
		// entry as a range-for names it, over the map's type
		struct storage {
			const type_info* type = nullptr;
			std::string cls;
			bool known = false;
			bool entry = false;
			bool any = false;   // no declaration types it (var, auto): an object of any class may stand there
			value_standing stands{};

			static storage of(const type_info* t) {
				const bool typed = t && t->base_type != script_value_type::jai_any_type;
				return storage{t, {}, typed, false, !typed};
			}
			bool handle() const { return known && const_handle_type(type); }
			std::string class_name() const {
				if (!cls.empty()) { return cls; }
				return known && !entry && type && type->base_type == script_value_type::jai_object_type ? type->type_name : std::string();
			}
			// the element a subscript of it names, or first(), last() and get(key) hand back
			storage element() const {
				if (any) { return storage{nullptr, {}, false, false, true}; }
				if (entry || !type) { return {}; }
				if (type->base_type == script_value_type::jai_array_type) { return of(type->element_type().get()); }
				return type->base_type == script_value_type::jai_map_type ? of(type->value_type().get()) : storage{};
			}
			// a builtin hands back a string or a number by value, anything else as the element itself
			bool handed_as_element() const {
				return known && (!cls.empty() || (type && (const_handle_type(type) || type->base_type == script_value_type::jai_object_type ||
				                                           type->base_type == script_value_type::jai_array_type || type->base_type == script_value_type::jai_map_type)));
			}
			// what either of two results is: of no known type when theirs differ, an object of any class where each may be one
			storage common(const storage& other) const {
				const std::string of = class_name();
				const bool same = !of.empty() ? of == other.class_name() : entry == other.entry && type && other.type && type->canonical_name() == other.type->canonical_name();
				if (!same) { return storage{nullptr, {}, false, false, (known || any) && (other.known || other.any)}; }
				storage result = *this;
				if (stands.of != other.stands.of || stands.steps != other.stands.steps) { result.stands = {}; }
				return result;
			}
		};

		// What a step from `from` names (null: a loop's element), by its declaration; where none types it, by what the object judged holds there
		storage stepped(const storage& from, const expression* step, storage named) const {
			if (!view_.held || !from.stands.of) { return named; }
			named.stands = from.stands;
			named.stands.steps.push_back(step);
			if (named.known) { return named; }
			const value_kind kind = view_.kind_at(named.stands);
			if (std::pair read{ named.stands.steps, kind }; std::find(view_.held->begin(), view_.held->end(), read) == view_.held->end()) { view_.held->push_back(std::move(read)); }
			if (kind) {
				named.known = true;
				named.any = false;
				named.type = kind.type;
				if (kind.cls) { named.cls = kind.cls->get_name(); }
			}
			return named;
		}

		// Whether a call of `name` on an object of `cls`, which declares no method of the name, calls what a field of it holds
		bool called_field(std::string_view cls, std::string_view name, const value_standing& self, const expression* callee, storage& field) const {
			std::vector<const function_decl*> own;
			if (view_.methods) { (void)view_.methods(cls, name, own); }
			if (!view_.methods || !own.empty() || !field_named(cls, name, field)) { return false; }
			storage object{nullptr, std::string(cls), true, false};
			object.stands = self;
			if (callee) { field = stepped(object, callee, std::move(field)); }
			return true;
		}

		// What a call gives as an argument that is a part of the receiver: the verdict of its path (walk::path), 0 where it is none
		struct given_part {
			uint8_t verdict = 0;
			storage held;
		};

		// What a call of `name` on a cls hands back by reference, whichever method runs: 1 the object or a part of it whatever it is called
		// with (M& self() { return this; }), `part`; 2 perhaps one; 0 none. super: the base whose method a super:: call runs, and no other.
		// args: the parts the call gives, one of which it may hand back; on_part: the cls is the receiver or a part of it; self: as analyze takes it;
		// callee: as analyze_methods takes it, for a field's operator()
		uint8_t hands_back_part(std::string_view cls, std::string_view name, storage& part, const std::string* super = nullptr,
		                        const std::vector<given_part>* args = nullptr, bool on_part = true, const value_standing& self = {}, const expression* callee = nullptr) {
			std::vector<const function_decl*> out;
			const std::string_view declared = super ? std::string_view(*super) : cls;
			if (storage field; !super && called_field(cls, name, self, callee, field)) { return hands_back_part(field.class_name(), "()", part, nullptr, args, on_part, field.stands); }
			if (declared.empty() || !view_.methods || !view_.methods(declared, name, out) || out.empty()) { return 0; }
			if (!super && view_.overrides) { view_.overrides(cls, name, out); }
			std::vector<ref_write_callee> callees;
			for (const auto* f : out) { callees.push_back(f ? callee_of(*f) : ref_write_callee{}); }
			return handed_back(callees, cls, part, args, on_part, self);
		}
		uint8_t handed_back(const std::vector<ref_write_callee>& callees, std::string_view cls, storage& part, const std::vector<given_part>* args, bool on_part, const value_standing& self,
		                    const surroundings& around = {}) {
			uint8_t result = 0;
			bool every = true;
			for (const auto& f : callees) {
				if (args && f.params && !arity_accepts(*f.params, args->size())) { continue; }
				storage named;
				const uint8_t handed = handed_back_by(f, cls, named, args, on_part, self, around);
				every = every && handed == 1;
				if (handed == 0) { continue; }
				part = result == 0 ? std::move(named) : part.common(named);
				result = 2;
			}
			return result != 0 && every ? 1 : result;
		}

		// ... whichever of these classes the call may find
		uint8_t hands_back_part(const std::vector<std::string>& classes, std::string_view name, storage& part, const std::vector<given_part>* args, const value_standing& self,
		                        const expression* callee = nullptr) {
			uint8_t handed = 0;
			for (const std::string& cls : classes) {
				storage named;
				const uint8_t by = hands_back_part(cls, name, named, nullptr, args, /*on_part=*/true, self, callee);
				if (by == 0) { continue; }
				part = handed == 0 ? std::move(named) : part.common(named);
				handed = std::max(handed, by);
			}
			return handed;
		}
		// Whether a script class answers a subscript: its operator[], not an element
		bool subscripts(std::string_view cls) const {
			std::vector<const function_decl*> own;
			return !cls.empty() && view_.methods && view_.methods(cls, "[]", own) && !own.empty();
		}

		// What the steps from `cur` name, the last first: 0 past a handle, 1 every step typed, 2 through an untyped one. `value_too` as
		// `walk::path` takes it; typed_end: `cur` takes the storage the last one names
		uint8_t follow(storage& cur, const std::vector<const expression*>& steps, bool value_too, bool typed_end) {
			uint8_t verdict = 1;
			for (size_t i = steps.size(); i-- > 0;) {
				const bool last = i == 0 && !value_too;
				// the value this step reads from is intermediate storage: a handle there leaves the receiver
				if (cur.handle()) { return 0; }
				if (!cur.known) { verdict = 2; }
				if (steps[i]->get_type() != node_type::member_expr && subscripts(cur.class_name())) {
					std::vector<std::string> classes{ cur.class_name() };
					if (view_.derived) { view_.derived(cur.class_name(), classes); }
					storage part;
					const uint8_t handed = hands_back_part(classes, "[]", part, nullptr, cur.stands);
					if (handed == 0) { return 0; }
					verdict = std::max(verdict, handed);
					cur = std::move(part);
					if (last && !typed_end) { return verdict; }
					continue;
				}
				if (last && !typed_end) { return verdict; }
				if (steps[i]->get_type() != node_type::member_expr) {
					cur = stepped(cur, steps[i], cur.element());
					continue;
				}
				auto* m = static_cast<const member_expr*>(steps[i]);
				if (cur.entry) {
					const bool key = m->member != "second";
					if (key && !view_.field_types) { return 0; }   // a map's key, which nothing writes but its own text or conversion
					cur = key ? storage::of(cur.type->key_type().get()) : stepped(cur, nullptr, storage::of(cur.type->value_type().get()));
					continue;
				}
				storage named;
				(void)field_named(cur.class_name(), m->member, named);
				cur = stepped(cur, m, std::move(named));
			}
			if (value_too) {   // the expression's own value
				if (cur.handle()) { return 0; }
				if (!cur.known) { verdict = 2; }
			}
			return verdict;
		}

		bool field_named(std::string_view of, std::string_view name, storage& held) const {
			bool is_field = false;
			const type_info* t = !of.empty() && view_.field_type ? view_.field_type(of, name, is_field) : nullptr;
			held = is_field ? storage::of(t) : storage{};
			return is_field;
		}

		// Whether reset() on a handle declared t is the handle's own: 1 certainly, 0 its class declares one, 2 the object it holds decides
		uint8_t handle_resets(const type_info* t) const {
			if (!t) { return 2; }
			if (t->base_type == script_value_type::jai_weak_ptr_type) { return 1; }
			const type_info* held = t->element_type().get();
			return held && held->base_type == script_value_type::jai_object_type ? shared_handle_resets(held->type_name) : 2;
		}
		uint8_t shared_handle_resets(std::string_view cls) const {
			std::vector<const function_decl*> own;
			if (cls.empty() || !view_.methods || !view_.methods(cls, k_handle_reset_name, own)) { return 2; }
			if (!own.empty()) { return 0; }
			if (view_.overrides) { view_.overrides(cls, k_handle_reset_name, own); }
			return own.empty() ? 1 : 2;
		}

		// A part passed as argument i of a function, a method or a constructor of cls: what the body writes through the reference
		// parameter that names it. One the call hands back by reference may be written there, unless its use is followed (path_of_result).
		// on_part: the method runs on the receiver or a part of it, so what it writes of its own object counts too
		receiver_write analyze_argument(const ref_write_callee& f, std::string_view cls, size_t i, const storage& held, bool on_part = true, bool result_followed = false, const surroundings& around = {}) {
			receiver_write none;
			if (!f.params || !f.body || f.coroutine || i >= f.params->size()) { return none; }
			const parameter& p = (*f.params)[i];
			if (!p.is_reference) { return receiver_write{copies_write(held), false}; }
			if (!names_argument(p, held)) { return none; }
			const std::tuple<const statement*, size_t, bool, std::string> key{f.body, i, on_part, std::string(cls)};
			if (std::find(bound_.begin(), bound_.end(), key) != bound_.end()) { return none; }
			bound_.push_back(key);
			walk w(*this, f.name, *f.params, f.body, cls, nullptr, f.space);
			w.within(around, /*aliases=*/false);   // what they name is judged where the lambda is made
			w.on_part = on_part && !f.is_static;
			w.give(i, p, held, /*certain=*/true);
			if (f.initializers) { w.initialized(*f.initializers); }
			w.stmt(f.body);
			bound_.pop_back();
			if (!result_followed) { w.note(w.handed_back, false); }
			w.found.handed_back = w.handed_back != nullptr;
			return w.found;
		}

		// What an element builtin's callback, which runs one of these, does to the elements of `container`: past the reference parameter that binds
		// one, what stands behind a handle is no part. may: only what the element is would tell
		callback_write callback_writes(const std::vector<ref_write_callee>& runs, std::string_view of, std::string_view builtin, const storage& container, const surroundings& around = {}) {
			const storage declared = container.element();
			const storage element = stepped(container, nullptr, declared);
			callback_write result = callback_write::reads;
			for (const auto& f : runs) {
				const size_t position = element_position(builtin);
				if (!f.params || position >= f.params->size() || !(*f.params)[position].is_reference || (*f.params)[position].is_const) { continue; }
				const receiver_write w = analyze_argument(f, of, position, element, /*on_part=*/false, /*result_followed=*/false, around);
				if (!w.certain && !callback_writes_element(f, builtin, view_.functions)) { continue; }
				if (w.writes && (w.certain || declared.known)) { return callback_write::writes; }
				if (w.writes) { result = callback_write::may; }
			}
			return result;
		}
		// ... of the callback a call names: a lambda, or a function the view tells
		callback_write element_callback(const call_expr* c, std::string_view builtin, const storage& container) {
			const callback_write seen = element_callback_writes(c, builtin, view_.functions);
			const expression* callback = seen == callback_write::unseen ? nullptr : element_callback_of(c, builtin);
			if (!callback || callback->get_type() == node_type::literal_expr) { return seen; }
			std::vector<ref_write_callee> runs;
			if (callback->get_type() == node_type::lambda_expr) { runs.push_back(callee_of(*static_cast<const lambda_expr*>(callback))); }
			else { (void)view_.functions(*static_cast<const identifier_expr*>(callback), {}, runs); }
			return callback_writes(runs, {}, builtin, container);
		}

		// Whether copying what a slot of this type holds may write it: a number, a string or a handle has no class's constructor to run
		bool copies_write(const type_info* t) const {
			if (!t || t->base_type == script_value_type::jai_any_type) { return view_.copy_writes({}); }
			if (t->base_type == script_value_type::jai_array_type) { return copies_write(t->element_type().get()); }
			if (t->base_type == script_value_type::jai_map_type) { return copies_write(t->key_type().get()) || copies_write(t->value_type().get()); }
			return t->base_type == script_value_type::jai_object_type && view_.copy_writes(t->type_name);
		}

	private:
		receiver_view view_;
		bool dispatch_ = false;
		native_stack_mark stack_;   // a body's calls lead on into the bodies they run
		std::vector<std::tuple<const function_decl*, std::string, size_t>> in_progress_;
		std::vector<std::pair<const statement*, std::string>> returning_;
		std::vector<std::tuple<const statement*, size_t, bool, std::string>> bound_;

		// a class reference over a handle names the handle's object (guide 03), no part of the receiver
		static bool names_object_of(const storage& held, const type_info* declared) {
			return held.handle() && declared && declared->base_type == script_value_type::jai_object_type;
		}

		bool copies_write(const storage& held) const {
			if (!view_.copy_writes) { return false; }
			return held.cls.empty() ? copies_write(held.known ? held.type : nullptr) : view_.copy_writes(held.cls);
		}

		// a T& takes a T: storage of another kind never binds one, nor an object that is none
		bool binds(const storage& held, const type_info* declared) const {
			if (!held.known || held.entry || !declared || declared->base_type == script_value_type::jai_any_type) { return true; }
			if (const std::string of = held.class_name(); view_.may_be && !of.empty() && declared->base_type == script_value_type::jai_object_type) {
				return view_.may_be(of, declared->type_name);
			}
			return !held.type || held.type->base_type == declared->base_type;
		}

		// Whether a parameter names the storage of the part it is given: no copy, no handle's object, no temporary of another type
		bool names_argument(const parameter& p, const storage& held) const {
			const type_info* const declared = const_referent(p.type.get());
			return p.is_reference && (!p.is_const || view_.field_types) && !names_object_of(held, declared) && binds(held, declared);
		}

		uint8_t handed_back_by(const ref_write_callee& f, std::string_view cls, storage& part, const std::vector<given_part>* args, bool on_part, const value_standing& self, const surroundings& around) {
			if (!f.params || !f.body || f.coroutine || !f.returns || !f.returns->is_reference()) { return 0; }
			part = storage::of(const_referent(f.returns));
			const std::pair<const statement*, std::string> key{f.body, std::string(cls)};
			if (std::find(returning_.begin(), returning_.end(), key) != returning_.end()) { return 2; }
			returning_.push_back(key);
			walk w(*this, f.name, *f.params, f.body, cls, f.returns, f.space);
			w.within(around, /*aliases=*/true);
			w.returning = true;
			w.on_part = on_part && !f.is_static;
			w.self = self;
			for (size_t i = 0; args && i < args->size() && i < f.params->size(); ++i) {
				if (const given_part& arg = (*args)[i]; arg.verdict != 0 && names_argument((*f.params)[i], arg.held)) { w.give(i, (*f.params)[i], arg.held, arg.verdict == 1); }
			}
			w.defaulted(*f.params, args ? args->size() : SIZE_MAX);
			w.stmt(f.body);
			returning_.pop_back();
			if (w.returned == 1 && (w.part.known || !part.known)) { part = w.part; }   // parts of two classes are what the method declares
			return w.returned == 1 ? 1 : w.names_part ? 2 : 0;
		}

		struct walk {
			receiver_write_analysis& owner;
			std::string_view cls;       // the receiver's class, empty in a free function
			std::string_view name;      // the function's, with its body
			const statement* body;
			const type_info* returns;   // a method's return type
			std::string_view space;     // where its bare callees resolve first
			// a parameter, a local or an alias (a reference to the receiver or into it), latest last; a block's leave at its end. held: the
			// storage an alias names, any other's declared type. A const alias is followed for the barrier alone, whose lanes lose what a text, a
			// search or a conversion of the part writes; the const rules keep every other write from it. runs: what a call of the name runs, a
			// function's own declaration or what a variable nothing rebinds was declared with, code of class `of` among the first `around` names;
			// written_here: code of the object itself
			struct named {
				std::string_view name; bool alias = false; bool certain = false; storage held; bool is_const = false;
				std::vector<ref_write_callee> runs; std::string of; size_t around = 0; const lambda_expr* code = nullptr; bool written_here = false;
			};
			std::vector<named> locals;
			size_t own = 0;        // where its own parameters start among them
			bool on_part = true;   // its object is the receiver or a part of it; false: a method a part is only an argument of
			value_standing self;   // that object, where the judgment has it
			receiver_write found;
			bool returning = false;   // hands_back_part's walk: what the returns name, no writes
			uint8_t returned = 0;     // 1: every return so far a part of the receiver; 2: one may name something else
			bool names_part = false;  // one may name a part
			storage part;
			const ast_node* handed_back = nullptr;   // a return of a part by reference
			bool converting = false;

			walk(receiver_write_analysis& o, std::string_view n, const std::vector<parameter>& params, const statement* b, std::string_view c, const type_info* r, std::string_view s = {})
				: owner(o), cls(c), name(n), body(b), returns(r), space(s.empty() ? body_space(b) : s) {
				for (const auto& p : params) { local(p.name, p.type.get()); }
			}

			// a name that is no part of the receiver, typed by its declaration, an auto's by what it stands for (over the elements of `from`
			// for a range-for variable)
			void local(std::string_view name, const type_info* declared, const expression* from = nullptr, bool element = false) {
				storage held = storage::of(const_referent(declared));
				if (!held.known && from) { held = element ? declared_storage(from).element() : declared_storage(from); }
				locals.push_back(named{name, false, false, std::move(held)});
			}

			void within(const surroundings& s, bool aliases) {
				if (!s.of) { return; }
				std::vector<named> outer(s.of->locals.begin(), s.of->locals.begin() + static_cast<std::ptrdiff_t>(s.names));
				for (named& n : outer) { n.alias = n.alias && aliases && !(s.code && s.code->copies(n.name)); }
				locals.insert(locals.begin(), outer.begin(), outer.end());
				own = outer.size();
			}

			// parameter i names a part. A class reference over storage of no known type may name a handle's object
			void give(size_t i, const parameter& p, const storage& held, bool certain) {
				const type_info* const declared = const_referent(p.type.get());
				const bool may_be_handles_object = !held.known && declared && declared->base_type == script_value_type::jai_object_type;
				const bool as_declared = !held.known && (p.is_const || (owner.view_.field_types && !const_handle_type(declared)));
				storage part = as_declared ? storage::of(declared) : held;
				part.any = part.any && held.any;   // a step no walk types (a text's character) is no var
				locals[own + i] = named{p.name, true, certain && !may_be_handles_object, std::move(part), p.is_const};
			}

			void note(const ast_node* n, bool certain) {
				if (!n) { return; }
				if (found.writes && (found.certain || !certain)) { return; }
				found.writes = true;
				found.certain = certain;
				found.line = n->location.line;
				found.column = n->location.column;
			}
			const named* named_of(std::string_view name) const {
				for (auto it = locals.rbegin(); it != locals.rend(); ++it) { if (it->name == name) { return &*it; } }
				return nullptr;
			}
			bool is_local(std::string_view name) const { return named_of(name) != nullptr; }
			std::string super_class() const { return owner.view_.super_class ? owner.view_.super_class(cls, name, body) : std::string(); }
			const named* alias_of(std::string_view name) const {
				const named* n = named_of(name);
				return n && n->alias ? n : nullptr;
			}

			bool through_const(const expression* e) const {
				while (e) {
					if (const expression* container = element_handing_receiver(e)) {
						e = container;
					} else if (e->get_type() == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) {
						e = static_cast<const member_expr*>(e)->object.get();
					} else if (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket) {
						e = static_cast<const binary_expr*>(e)->left.get();
					} else if (e->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(e)->implicit_ref) {
						e = static_cast<const cast_expr*>(e)->operand.get();
					} else {
						break;
					}
				}
				const named* a = e && e->get_type() == node_type::identifier_expr ? alias_of(static_cast<const identifier_expr*>(e)->name) : nullptr;
				return a && a->is_const;
			}
			// a write no declaration rules out: none through a const T&
			void note_possible(const ast_node* n, const expression* part, bool certain = false) {
				if (!through_const(part)) { note(n, certain); }
			}

			// 0: not into the receiver; 1: into it, every step typed; 2: into it through an untyped step. A step through a handle
			// leaves the receiver (0). `value_too`: the expression's own value is the receiver's storage too (a call's receiver),
			// so its type counts as an intermediate step. `end` takes the storage the expression itself names. `steps`: those a
			// conditional's arm is followed by, the last first
			uint8_t path(const expression* e, bool value_too = false, storage* end = nullptr, std::vector<const expression*> steps = {}) const {
				if (e) { owner.stack_.guard(e->location); }
				const expression* base = e;
				while (base) {
					const node_type t = base->get_type();
					if (t == node_type::member_expr && !static_cast<const member_expr*>(base)->is_static) {
						steps.push_back(base);
						base = static_cast<const member_expr*>(base)->object.get();
					} else if (t == node_type::binary_expr && static_cast<const binary_expr*>(base)->op.type == token_type::left_bracket) {
						steps.push_back(base);
						base = static_cast<const binary_expr*>(base)->left.get();
					} else if (t == node_type::cast_expr && (static_cast<const cast_expr*>(base)->by_reference || static_cast<const cast_expr*>(base)->implicit_ref)) {
						base = static_cast<const cast_expr*>(base)->operand.get();
					} else {
						break;
					}
				}
				if (!base) { return 0; }
				if (const expression_arms arms = arms_of(base)) { return path_of_arms(arms, value_too, end, steps); }
				storage cur;   // the receiver's own, then each step's
				uint8_t verdict = 1;
				if (base->get_type() == node_type::this_expr) {
					if (!on_part) { return 0; }
					cur = object();
				} else if (base->get_type() == node_type::identifier_expr) {
					auto* id = static_cast<const identifier_expr*>(base);
					if (id->binding.global_qualified) { return 0; }
					if (const named* a = alias_of(id->name)) {
						verdict = a->certain ? 1 : 2;
						cur = a->held;
					} else if (is_local(id->name)) {
						return 0;
					} else {
						storage field;
						if (!on_part || !field_named(cls, id->name, field)) { return 0; }
						cur = owner.stepped(object(), id, std::move(field));
					}
				} else {
					verdict = path_of_result(base, cur);
					if (verdict == 0) { return 0; }
				}
				const uint8_t followed = owner.follow(cur, steps, value_too, end != nullptr);
				if (followed == 0) { return 0; }
				if (end) { *end = std::move(cur); }
				return std::max(verdict, followed);
			}

			storage object() const {
				storage result{nullptr, std::string(cls), true, false};
				result.stands = self;
				return result;
			}

			// a conditional or a ?? names the arm it picks: a write through it may be a write of either
			uint8_t path_of_arms(const expression_arms& pick, bool value_too, storage* end, const std::vector<const expression*>& steps) const {
				uint8_t result = 0;
				bool every = true;
				for (const expression* arm : { pick.first, pick.second }) {
					storage held;
					const uint8_t p = path(arm, value_too, &held, steps);
					every = every && p == 1;
					if (p == 0) { continue; }
					if (end) { *end = result == 0 ? std::move(held) : end->common(held); }
					result = result == 1 || p == 1 ? 1 : 2;
				}
				return returning && result != 0 && !every ? 2 : result;
			}

			// a call's or an operator's result: an element a builtin hands back, or the part of its receiver or of what it is given that the code it may run hands back
			uint8_t path_of_result(const expression* e, storage& result) const {
				const auto* c = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
				const result_method run = method_of_result(e);
				if (!run.receiver && !(c && c->callee)) { return 0; }
				const std::span<const expression_ptr> given = c ? std::span<const expression_ptr>(c->arguments) : run.arguments;
				std::vector<given_part> args(given.size());
				bool gives = false;
				for (size_t i = 0; i < args.size(); ++i) {
					args[i].verdict = path(given[i].get(), false, &args[i].held);
					gives = gives || args[i].verdict != 0;
				}
				if (const named by = c && c->callee ? known(c->callee.get()) : named{}; !by.runs.empty()) {
					return owner.handed_back(by.runs, by.of, result, &args, on_part && by.written_here, self, surroundings{ this, by.around, by.code });
				}
				const auto by_function = [&]() -> uint8_t {
					std::vector<ref_write_callee> callees;
					std::string of;
					return gives && function_callees(c->callee.get(), callees, of) ? owner.handed_back(callees, of, result, &args, /*on_part=*/false, {}) : 0;
				};
				if (!run.receiver) { return by_function(); }
				storage held;
				if (run.receiver->get_type() == node_type::identifier_expr && run.name == "()") {
					auto* id = static_cast<const identifier_expr*>(run.receiver);
					const bool global = id->binding.global_qualified;
					if (global || !(is_local(id->name) || field_named(cls, id->name, held))) {
						if (std::vector<ref_write_callee> own; !global && class_callees(cls, id->name, own)) {
							return on_part || gives ? owner.hands_back_part(cls, id->name, result, nullptr, &args, on_part, self) : 0;
						}
						if (const uint8_t handed = by_function(); handed != 0 || global) { return handed; }
					}
				}
				if (run.receiver->get_type() == node_type::super_expr) {
					const std::string base = super_class();
					return on_part || gives ? owner.hands_back_part(cls, run.name, result, &base, &args, on_part, self) : 0;
				}
				const uint8_t p = path(run.receiver, /*value_too=*/true, &held);
				if (c && owner.view_.field_types && hands_element_or_fallback(c) && (p != 0 ? held : declared_storage(run.receiver)).class_name().empty()) {
					const uint8_t handed = p != 0 ? p : path(c->arguments[1].get(), /*value_too=*/true, &result);   // the element, or the fallback itself
					if (p != 0) { result = held.element(); }
					return handed == 0 || (result.known && !result.handed_as_element()) ? 0 : 2;
				}
				if (p == 0) { return gives ? owner.hands_back_part(declared_class(run.receiver), run.name, result, nullptr, &args, /*on_part=*/false) : 0; }
				if (element_handing_receiver(e)) {
					result = owner.stepped(held, e, held.element());
					if (result.handed_as_element()) { return p; }
					if (result.any) { return 2; }
				}
				const uint8_t handed = owner.hands_back_part(answering_classes(run.receiver, held), run.name, result, &args, held.stands, c ? c->callee.get() : nullptr);
				return handed == 0 ? 0 : std::max(p, handed);
			}

			bool field_named(std::string_view of, std::string_view name, storage& held) const { return owner.field_named(of, name, held); }

			// What an expression that names no part of the receiver is declared to hold: a local, a parameter or a step from one, or what a
			// construction makes
			storage declared_storage(const expression* e) const {
				storage held;
				if (!e) { return held; }
				owner.stack_.guard(e->location);
				switch (e->get_type()) {
					case node_type::this_expr: return storage{nullptr, std::string(cls), !cls.empty(), false};
					case node_type::identifier_expr: {
						auto* id = static_cast<const identifier_expr*>(e);
						if (id->binding.global_qualified) { return held; }
						if (const named* n = named_of(id->name)) { return n->held; }
						if (!field_named(cls, id->name, held) && owner.view_.variable && space.empty()) { held = storage::of(const_referent(owner.view_.variable(cls, id->name))); }
						return held;
					}
					case node_type::member_expr: {
						auto* m = static_cast<const member_expr*>(e);
						if (!m->is_static) { (void)field_named(declared_class(m->object.get()), m->member, held); }
						return held;
					}
					case node_type::binary_expr: {
						auto* b = static_cast<const binary_expr*>(e);
						return b->op.type == token_type::left_bracket ? declared_storage(b->left.get()).element() : held;
					}
					case node_type::new_expr: return storage::of(static_cast<const new_expr*>(e)->type.get());
					case node_type::call_expr: {
						auto* c = static_cast<const call_expr*>(e);
						if (const expression* container = element_handing_receiver(c)) { return declared_storage(container).element(); }
						std::vector<ref_write_callee> makers;
						if (!c->callee || c->callee->get_type() != node_type::identifier_expr) { return declared_result(c); }
						auto* id = static_cast<const identifier_expr*>(c->callee.get());
						if (is_local(id->name)) { return held; }
						if (owner.view_.constructors && owner.view_.constructors(id->name, makers)) { return storage{nullptr, std::string(id->name), true, false}; }
						return declared_result(c);
					}
					default: return held;
				}
			}
			// The number, bool, char or text a value certainly is: a literal, or what a slot declared one holds. The null type: not told
			script_value_type plain_type(const expression* e) const {
				const storage held = declared_storage(e);
				const bool declared = held.known && !held.entry && held.type && !held.type->is_enum;
				const script_value_type t = e->get_type() == node_type::literal_expr ? static_cast<const literal_expr*>(e)->value.current_type() : declared ? held.type->base_type : script_value_type::jai_null_type;
				switch (t) {
					case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
					case script_value_type::jai_char_type: case script_value_type::jai_string_type: return t;
					default: return script_value_type::jai_null_type;
				}
			}
			// The overload whose parameters are each declared as the number, bool, char or text the call gives, which runs; null: none is, or an argument is not told
			const function_decl* settled_by_arguments(const std::vector<const function_decl*>& overloads, const call_expr& call) const {
				const function_decl* result = nullptr;
				for (const function_decl* f : overloads) {
					if (!f || !arity_accepts(f->parameters, call.arguments.size()) || (result && result->parameters.size() <= f->parameters.size())) { continue; }
					bool exact = true;
					for (size_t i = 0; exact && i < call.arguments.size(); ++i) {
						const type_info* const slot = const_referent(f->parameters[i].type.get());
						const script_value_type given = plain_type(call.arguments[i].get());
						exact = slot && !slot->is_enum && given != script_value_type::jai_null_type && slot->base_type == given;
					}
					if (exact) { result = f; }
				}
				return result;
			}
			// ... or what the functions a call may run are declared to return
			storage declared_result(const call_expr* c) const {
				std::vector<ref_write_callee> run;
				std::string of;
				const bool named = c->callee && (c->callee->get_type() == node_type::identifier_expr || c->callee->get_type() == node_type::member_expr);
				const auto* m = named && c->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(c->callee.get()) : nullptr;
				if (!named || !(m && !m->is_static ? any_callees(declared_class(m->object.get()), m->member, run) : function_callees(c->callee.get(), run, of))) { return {}; }
				storage result = storage::of(const_referent(run.front().returns));
				for (const auto& f : run) { result = result.common(storage::of(const_referent(f.returns))); }
				return result;
			}
			// The class of that value, or of the object it holds a handle to
			std::string declared_class(const expression* e) const {
				const storage held = declared_storage(e);
				return held.handle() ? storage::of(held.type->element_type().get()).class_name() : held.class_name();
			}

			// The classes whose methods may answer on recv, which names `held`: its declared class, and those that may stand there for it; a
			// lane's every class where none is declared (field_types), whether or not it has the method
			std::vector<std::string> answering_classes(const expression* recv, const storage& held) const {
				const std::string declared = held.class_name();
				std::vector<std::string> result;
				if (declared.empty() && !(held.any && owner.view_.field_types)) { return result; }
				if (!declared.empty()) { result.push_back(declared); }
				if (owner.view_.derived && recv->get_type() != node_type::this_expr) { owner.view_.derived(declared, result); }
				return result;
			}

			// what an element callback does to the elements of a part. A local is known by what it runs, any other variable by its signature
			callback_write callback_writes(const call_expr* c, std::string_view name, const storage& container) const {
				const expression* callback = element_callback_of(c, name);
				if (callback && copies_into(declared_storage(callback).type, element_position(name))) { return callback_write::reads; }
				if (const named by = callback ? known(callback) : named{}; !by.runs.empty()) {
					return owner.callback_writes(by.runs, by.of, name, container, surroundings{ this, by.around, by.code });
				}
				const auto* id = callback && callback->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(callback) : nullptr;
				if (storage field; id && (is_local(id->name) || field_named(cls, id->name, field))) { return callback_write::unseen; }
				return owner.element_callback(c, name, container);
			}
			callback_write receiver_writes(const call_expr* c, std::string_view name, const storage& container) const {
				if (ref_write_reading_method(name)) { return callback_write::reads; }
				return ref_write_element_callback(name) ? callback_writes(c, name, container) : callback_write::writes;
			}

			void method_call(const call_expr* c, const expression* recv, std::string_view name) {
				storage held;
				if (const expression_arms arms = arms_of(recv)) {   // either arm's class may answer
					method_call(c, arms.first, name);
					method_call(c, arms.second, name);
					return;
				}
				if (name == k_handle_reset_name) {   // a handle's own writes the place that holds it
					const uint8_t p = path(recv, false, &held);
					if (p != 0 && held.handle()) {
						if (const uint8_t own = owner.handle_resets(held.type)) { note(c, p == 1 && own == 1); }
						return;
					}
				}
				const uint8_t p = path(recv, /*value_too=*/true, &held);
				if (p == 0 || (name == "()" && held.class_name().empty() && (held.known || owner.view_.field_types))) { return; }   // a function writes nothing of what holds it
				const std::vector<std::string> answering = answering_classes(recv, held);
				for (const std::string& rc : answering) {
					if (std::vector<ref_write_callee> own; held.any && !class_callees(rc, name, own)) { continue; }
					receiver_write w = owner.analyze_methods(rc, name, c->arguments.size(), held.stands, c, this);
					if (w.writes && held.any) { note_possible(c, recv); }
					else if (w.writes) { note(c, p == 1 && w.certain); }
				}
				if ((!answering.empty() && !held.any) || (held.known && ref_write_math_reads(held.type, name))) { return; }
				elements_dispatched(c, held, name);
				if (held.known && held.type) {
					switch (held.type->base_type) {
						case script_value_type::jai_array_type:
							if (const callback_write w = receiver_writes(c, name, held); w != callback_write::reads) { note_possible(c, recv, p == 1 && w != callback_write::may); }
							return;
						case script_value_type::jai_map_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
							if (!ref_write_reading_method(name) && !ref_write_element_callback(name)) { note_possible(c, recv, p == 1); }   // a string's find takes no callback
							return;
						default: break;
					}
				}
				if (receiver_writes(c, name, held) != callback_write::reads) { note_possible(c, recv); }
			}

			// super::name(...) runs the base's method on this object, whose class answers that method's own calls. A C++ one is no more told
			// by the run time than here
			void super_call(const call_expr* c, std::string_view called) {
				std::vector<const function_decl*> declared;
				const std::string base = on_part ? super_class() : std::string();
				if (!base.empty() && owner.view_.methods && owner.view_.methods(base, called, declared) && !declared.empty()) {
					if (const receiver_write w = owner.analyze_each(declared, cls, c->arguments.size(), self, c, this); w.writes) { note(c, w.certain); }
				} else if (on_part && owner.dispatch_) {
					note(c, false);
				}
			}

			// dispatch: the methods a use runs on the receiver or a field, judged by the field's declared class, then by what it holds
			void dispatched(const ast_node* site, const expression* operand, const operand_dispatch& d) {
				if (!owner.dispatch_ || returning || d.count == 0 || !operand) { return; }
				if (const expression_arms arms = arms_of(operand)) {
					dispatched(site, arms.first, d);
					dispatched(site, arms.second, d);
					return;
				}
				storage held;
				const uint8_t p = path(operand, /*value_too=*/true, &held);
				if (p == 0) { return; }
				judged_uses judged;
				for (const std::string& rc : answering_classes(operand, held)) {
					if (dispatched_on(site, rc, d, p == 1, judged)) { return; }
				}
				if ((held.known || held.any) && held.class_name().empty()) { (void)dispatched_in(site, held.type, held.any ? d : held_dispatch(d), judged); }
			}
			using judged_uses = std::vector<std::pair<std::string, std::string_view>>;   // a class and the first of the names: a class may hold its own kind
			// on an instance of rc: the names it declares, else what it holds. Whether one writes
			bool dispatched_on(const ast_node* site, const std::string& rc, const operand_dispatch& d, bool certain, judged_uses& judged) {
				if (std::any_of(judged.begin(), judged.end(), [&](const auto& j) { return j.first == rc && j.second == d.names[0]; })) { return false; }
				judged.emplace_back(rc, d.names[0]);
				std::vector<const function_decl*> declared;
				const auto declares = [&](std::string_view name) {
					declared.clear();
					return owner.view_.methods && owner.view_.methods(rc, name, declared) && !declared.empty();
				};
				bool earlier = false, answers = false;
				for (uint8_t i = 0; i < d.count; ++i) {
					if ((((d.gated >> i) & 1u) && !declares(d.names[0])) || !declares(d.names[i])) { continue; }
					const receiver_write w = owner.analyze_methods(rc, d.names[i]);
					if (w.writes) {
						note(site, certain && w.certain && !earlier);
						return true;
					}
					earlier = true;
					answers = answers || ((d.tree >> i) & 1u);
				}
				if (answers || d.tree == 0 || !owner.view_.field_types) { return false; }
				std::vector<const type_info*> fields;
				owner.view_.field_types(rc, fields);
				return std::any_of(fields.begin(), fields.end(), [&](const type_info* t) { return t && dispatched_in(site, t, held_dispatch(d), judged); });
			}
			// on whatever a slot declared t holds, any class's object where none declares it; two maps compare by their keys' order
			bool dispatched_in(const ast_node* site, const type_info* t, const operand_dispatch& d, judged_uses& judged) {
				if (d.count == 0 || !owner.view_.field_types) { return false; }
				const bool any = !t || t->base_type == script_value_type::jai_any_type;
				if (!any && t->base_type == script_value_type::jai_array_type) { return dispatched_in(site, t->element_type().get(), d, judged); }
				if (!any && t->base_type == script_value_type::jai_map_type) {
					return dispatched_in(site, t->key_type().get(), d.names[0] == "to_string" ? d : key_dispatch(), judged) || dispatched_in(site, t->value_type().get(), d, judged);
				}
				if (!any && t->base_type != script_value_type::jai_object_type) { return false; }
				std::vector<std::string> classes;
				if (!any) { classes.emplace_back(t->type_name); }
				if (owner.view_.derived) { owner.view_.derived(any ? std::string_view() : std::string_view(t->type_name), classes); }
				return std::any_of(classes.begin(), classes.end(), [&](const std::string& rc) { return dispatched_on(site, rc, d, /*certain=*/false, judged); });
			}
			// what a container's builtin runs on the elements or the keys of a part
			void elements_dispatched(const ast_node* site, const storage& held, std::string_view builtin) {
				if (!owner.dispatch_ || returning || held.entry) { return; }
				judged_uses judged;
				if (held.any || (held.type && held.type->base_type == script_value_type::jai_array_type)) {
					(void)dispatched_in(site, held.any ? nullptr : held.type->element_type().get(), element_dispatch(builtin, true), judged);
				}
				if (held.any || (held.type && held.type->base_type == script_value_type::jai_map_type)) {
					(void)dispatched_in(site, held.any ? nullptr : held.type->key_type().get(), element_dispatch(builtin, false), judged);
				}
			}

			// a part passed as argument i of argc to a call that runs one of these. of_part: they are functions, or methods run on the
			// receiver or a part of it, not on another object. result_followed: as analyze_argument takes it
			void passed(const expression* arg, uint8_t p, const std::vector<ref_write_callee>& overloads, std::string_view of, size_t i, size_t argc, const storage& held,
			            bool of_part, bool result_followed = true, const surroundings& around = {}) {
				bool writes = false, certain = p == 1;
				const auto takes = [&](const ref_write_callee& f) { return f.params && arity_accepts(*f.params, argc); };
				const bool own_type = argc == 1 && std::any_of(overloads.begin(), overloads.end(), [&](const ref_write_callee& f) { return takes(f) && of_plain_type(held, f); });
				for (const auto& f : overloads) {
					if (!takes(f) || (own_type && !of_plain_type(held, f)) || (i < f.params->size() && never_takes(const_referent((*f.params)[i].type.get()), held))) { continue; }
					if (std::any_of(overloads.begin(), overloads.end(), [&](const ref_write_callee& by) { return takes(by) && outranked(f, by, held, i, argc); })) { continue; }
					if (i < f.params->size()) {
						const parameter& to = (*f.params)[i];
						const type_info* const slot = const_referent(to.type.get());
						dispatched(arg, arg, conversion_dispatch(slot));
						if ((!to.is_reference || to.is_const) && converts(held, slot)) { taken(arg, slot); certain = false; continue; }
					}
					const receiver_write w = owner.analyze_argument(f, of, i, held, of_part, result_followed, around);
					writes = writes || w.writes;
					certain = certain && w.writes && w.certain;
				}
				if (writes) { note(arg, certain); }
			}
			// Whether f's one argument is declared as the number, bool, char or text it is given: of an overload set, that one runs
			static bool of_plain_type(const storage& held, const ref_write_callee& f) {
				const type_info* const slot = f.params->empty() ? nullptr : const_referent(f.params->front().type.get());
				if (!held.known || held.entry || !held.type || !slot || slot->base_type != held.type->base_type) { return false; }
				switch (slot->base_type) {
					case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
					case script_value_type::jai_char_type: case script_value_type::jai_string_type: return true;
					default: return false;
				}
			}
			// The steps from the class of the object a call reads up to the one its slot i names; SIZE_MAX: none, or no object is there to read
			size_t steps_to_slot(const storage& held, const ref_write_callee& f, size_t i) const {
				const type_info* const slot = held.stands.of && !held.cls.empty() && i < f.params->size() ? const_referent((*f.params)[i].type.get()) : nullptr;
				if (!slot || slot->base_type != script_value_type::jai_object_type || !owner.view_.super_class) { return SIZE_MAX; }
				size_t steps = 0;
				for (std::string of = held.cls; !of.empty(); of = owner.view_.super_class(of, {}, nullptr), ++steps) {
					if (of == slot->type_name) { return steps; }
				}
				return SIZE_MAX;
			}
			// Whether a call that gives this object as argument i runs `by` before f whatever its other arguments hold: score_overloads' order
			bool outranked(const ref_write_callee& f, const ref_write_callee& by, const storage& held, size_t i, size_t argc) const {
				const size_t steps = steps_to_slot(held, by, i);
				if (steps == SIZE_MAX) { return false; }
				const size_t others = steps_to_slot(held, f, i);
				if (steps >= others) { return false; }
				if (argc == 1 && (steps == 0 || others == SIZE_MAX)) { return true; }
				if ((argc != 1 && steps != 0) || by.params->size() > f.params->size()) { return false; }
				const auto same = [](const parameter& a, const parameter& b) {
					const type_info* const x = const_referent(a.type.get());
					const type_info* const y = const_referent(b.type.get());
					return a.is_reference == b.is_reference && a.is_const == b.is_const && (x == y || (x && y && x->canonical_name() == y->canonical_name()));
				};
				for (size_t j = 0; j < argc; ++j) {
					if (j != i && !same((*f.params)[j], (*by.params)[j])) { return false; }
				}
				return true;
			}
			// Whether a slot takes no such object: a container's, or a number's or a text's where its class declares no conversion. An overload with one does not run
			bool never_takes(const type_info* slot, const storage& held) const {
				const std::string from = held.class_name();
				if (!slot || from.empty() || !owner.view_.methods) { return false; }
				if (slot->base_type == script_value_type::jai_array_type || slot->base_type == script_value_type::jai_map_type) { return true; }
				constexpr std::string_view conversions[]{ "to_int", "to_float", "to_bool", "to_char", "to_string" };
				return conversion_dispatch(slot).count != 0 && std::none_of(std::begin(conversions), std::end(conversions), [&](std::string_view name) {
					std::vector<const function_decl*> declared;
					return !owner.view_.methods(from, name, declared) || !declared.empty();
				});
			}
			// the slot a signature takes argument i into by value (function<void(int)>), null for any other
			static const type_info* copies_into(const type_info* t, size_t i) {
				const type_info* const slot = t && t->is_signature() && i + 1 < t->type_params.size() ? t->type_params[i + 1].get() : nullptr;
				return slot && !slot->is_reference() ? slot : nullptr;
			}
			// What a callee runs that is a lambda written there or a local's (named::runs), empty for any other
			named known(const expression* callee) const {
				named result;
				if (callee->get_type() == node_type::identifier_expr) {
					auto* id = static_cast<const identifier_expr*>(callee);
					if (const named* n = id->binding.global_qualified ? nullptr : named_of(id->name); n && !n->runs.empty()) { result = *n; }
				} else if (callee->get_type() == node_type::lambda_expr) {
					result.code = static_cast<const lambda_expr*>(callee);
					result.runs.push_back(callee_of(*result.code, space));
					result.of = cls;
					result.written_here = true;
					result.around = locals.size();
				}
				return result;
			}
			// a variable of the lambda or the function it is declared with
			JAI_NOINLINE bool holds(const variable_decl* vd) {
				const expression* const made = vd->initializer.get();
				const storage slot = storage::of(vd->type.get());
				if (!made || (slot.known && !slot.type->is_function())) { return false; }
				named result = known(made);
				if (result.runs.empty()) {
					storage field;
					auto* id = made->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(made) : nullptr;
					auto* m = made->get_type() == node_type::member_expr ? static_cast<const member_expr*>(made) : nullptr;
					if (id ? !id->binding.global_qualified && (is_local(id->name) || field_named(cls, id->name, field) || class_callees(cls, id->name, result.runs)) : !(m && m->is_static)) { return false; }
					if (!function_callees(made, result.runs, result.of)) { return false; }
				}
				if (!settled(vd->name)) { return false; }
				result.name = vd->name;
				result.held = slot;
				locals.push_back(std::move(result));
				return true;
			}
			// Whether the body only calls and copies what `variable` holds: nothing assigns it or takes it by reference
			JAI_NOINLINE bool settled(std::string_view variable) const {
				size_t uses = 0, reads = 0;
				const auto names = [&](const expression* e) { return e && e->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(e)->name == variable; };
				const auto copies = [&](const call_expr* c, size_t i) {
					const auto* m = c->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(c->callee.get()) : nullptr;
					const auto* id = c->callee->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(c->callee.get()) : nullptr;
					if (m && !m->is_static) { return ref_write_builtin_method(m->member); }
					if (id && ref_write_copying_builtin(id->name)) { return true; }
					std::vector<ref_write_callee> run;
					std::string of;
					if (!(id && class_callees(cls, id->name, run)) && !((id || m) && function_callees(c->callee.get(), run, of))) { return false; }
					return std::all_of(run.begin(), run.end(), [i](const ref_write_callee& f) { return f.params && (i >= f.params->size() || !(*f.params)[i].is_reference); });
				};
				body_walker walker;
				walker.on_expression = [&](expression* e) {
					uses += names(e);
					const auto* c = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
					if (!c || !c->callee) { return; }
					reads += names(c->callee.get());
					for (size_t i = 0; i < c->arguments.size(); ++i) { reads += names(c->arguments[i].get()) && copies(c, i); }
				};
				walker.on_variable = [&](const variable_decl& d) { reads += names(d.initializer.get()) && !(d.type && d.type->is_reference()); };
				walker.on_lambda = [&](const lambda_expr& l) {
					for (const auto& p : l.parameters) { walker.expr(p.default_value); }
					walker.stmt(l.body);
				};
				walker.on_statement = [&](statement* s) { if (s->get_type() == node_type::function_decl) { walker.stmt(static_cast<function_decl*>(s)->body); } };
				walker.stmt(statement_ptr(statement_ptr(), const_cast<statement*>(body)));
				return uses == reads;
			}
			// the functions a bare or a qualified name calls, or the static methods with their class: false when no declaration tells
			bool function_callees(const expression* callee, std::vector<ref_write_callee>& out, std::string& of) const {
				if (!owner.view_.functions) { return false; }
				if (callee->get_type() == node_type::identifier_expr) {
					(void)owner.view_.functions(*static_cast<const identifier_expr*>(callee), space, out);
					return !out.empty();
				}
				auto* m = static_cast<const member_expr*>(callee);
				const std::string ns = static_path_of(m->object.get());
				if (ns.empty()) { return false; }
				(void)owner.view_.functions(identifier_expr(m->location, ns + "::" + std::string(m->member), UINT64_MAX), space, out);   // the barrier's view takes a path
				if (!out.empty()) { return true; }
				of = ns;
				return class_callees(ns, m->member, out);
			}
			// the methods `name` of a class: false when they are out of reach
			bool class_callees(std::string_view of, std::string_view name, std::vector<ref_write_callee>& out) const {
				std::vector<const function_decl*> own;
				if (of.empty() || !owner.view_.methods || !owner.view_.methods(of, name, own) || own.empty()) { return false; }
				for (const auto* f : own) { out.push_back(callee_of(*f)); }
				return true;
			}
			// The class whose operator() a call of `name` on a value declared `of` runs, a field's; empty where that declares a method of the name or no such field
			std::string functor_class(std::string_view of, std::string_view name) const {
				storage field;
				if (!owner.called_field(of, name, {}, nullptr, field)) { return {}; }
				return field.handle() ? storage::of(field.type->element_type().get()).class_name() : field.class_name();
			}
			// those a call on another object declared `of` may run, a class deriving from it answering too
			bool any_callees(std::string_view of, std::string_view name, std::vector<ref_write_callee>& out) const {
				if (!class_callees(of, name, out)) { return false; }
				std::vector<const function_decl*> derived;
				if (owner.view_.overrides) { owner.view_.overrides(of, name, derived); }
				for (const auto* f : derived) {
					if (!f) { out.clear(); return false; }
					out.push_back(callee_of(*f));
				}
				return true;
			}
			// a part as the other operand of an operator: its argument, on whichever class declares the operator for the operand it runs on. One
			// candidate of several, or none
			void operand_passed(const expression* on, std::string_view name, const expression* arg, bool result_followed = false) {
				storage held, receiver;
				if (!owner.dispatch_ || returning || path(arg, false, &held) == 0) { return; }
				if (path(on, /*value_too=*/true, &receiver) == 0) { receiver = declared_storage(on); }
				if (receiver.handle()) { receiver = storage::of(receiver.type->element_type().get()); }
				const std::string of = receiver.class_name();
				std::vector<ref_write_callee> overloads;
				if (any_callees(of, name, overloads)) { passed(arg, /*p=*/2, overloads, of, 0, 1, held, /*of_part=*/false, result_followed); }
				else if (!receiver.known && owner.view_.unseen_writes && owner.view_.unseen_writes(name, /*method=*/true, space, 0, 1)) { note_possible(arg, arg); }
			}
			bool may_be_text(const expression* e) const {
				const storage held = declared_storage(e);
				return operand_may_be_text(e) && held.class_name().empty() && type_may_hold_text(held.known ? held.type : nullptr);
			}
			void operands_passed(const binary_expr* b) {
				std::array<const_step, 6> steps{};
				for (size_t i = 0, count = const_binary_steps(b->op.type, steps); i < count; ++i) {
					if (steps[i].beside_text) { continue; }
					operand_passed((steps[i].right ? b->right : b->left).get(), steps[i].name, (steps[i].right ? b->left : b->right).get(), /*result_followed=*/true);
				}
			}
			// an array's search compares its elements with the value, a map orders its keys and the key asked for: each of one class
			void compared(const expression* with, bool searched) {
				for (const char* name : { "==", "<=>" }) { operand_passed(with, name, with); }
				if (!searched) { operand_passed(with, "<", with); }
			}

			// a part passed to a callee no declaration tells
			void unseen(const expression* arg, std::string_view callee, bool method, size_t i, size_t argc) {
				for (const char* to : { "int", "float", "bool", "char", "string" }) { dispatched(arg, arg, conversion_dispatch_by_name(to)); }
				if (!owner.view_.unseen_writes || owner.view_.unseen_writes(callee, method, space, i, argc)) { note_possible(arg, arg); }
				copied(arg);
			}
			// a part passed as argument i of a construction of the class the code spells `made`: the nearest enclosing namespace's
			void constructed(const expression* arg, uint8_t p, std::string_view made, size_t i, size_t argc, const storage& held) {
				for (std::string level(owner.view_.constructors ? space : std::string_view()); !level.empty(); level.resize(level.rfind("::") == std::string::npos ? 0 : level.rfind("::"))) {
					const std::string of = level + "::" + std::string(made);
					if (std::vector<ref_write_callee> makers; owner.view_.constructors(of, makers)) { built(arg, p, of, i, argc, held); return; }
				}
				built(arg, p, made, i, argc, held);
			}
			// the same, of the class a type names
			void built(const expression* arg, uint8_t p, std::string_view of, size_t i, size_t argc, const storage& held) {
				std::vector<ref_write_callee> makers;
				if (!owner.view_.constructors || !owner.view_.constructors(of, makers)) { unseen(arg, of, /*method=*/false, i, argc); return; }
				if (held.class_name().empty() || held.class_name() == of) { copied(arg); }
				passed(arg, p, makers, of, i, argc, held, /*of_part=*/false);
			}
			// Whether a slot declared t takes what is held through a constructor of its class: neither that class nor one deriving from it
			bool converts(const storage& held, const type_info* t) const {
				const std::string from = held.class_name();
				if (!t || t->base_type != script_value_type::jai_object_type || t->type_name.empty() || t->type_name == from) { return false; }
				if (from.empty()) { return held.known && !held.entry; }   // a value of no class
				std::vector<std::string> below;
				if (owner.view_.derived) { owner.view_.derived(t->type_name, below); }
				return std::find(below.begin(), below.end(), from) == below.end();
			}
			// a part a slot takes with no copy ahead of its conversion (an argument, a store, a cast, a constructor's list): the
			// converting constructor is handed the part itself. A declaration and a return convert a copy
			void taken(const expression* e, const type_info* slot) {
				storage held;
				const uint8_t p = e && !converting ? path(e, false, &held) : 0;
				if (p == 0) { return; }
				if (!converts(held, slot)) { copied(e); return; }
				converting = true;   // one conversion, never a chain of them
				built(e, p, slot->type_name, 0, 1, held);
				converting = false;
			}
			// a part copied into a new object
			void copied(const expression* e) {
				storage held;
				if (owner.view_.copy_writes && path(e, false, &held) && owner.copies_write(held)) { note(e, false); }
			}
			// a store copies into a var, a container or a map's entry; an instance takes another of its class field by field
			void stored(const expression* target, const expression* value) {
				const storage slot = declared_storage(target);
				if (storage held; slot.known && path(value, false, &held) && converts(held, slot.type)) { taken(value, slot.type); return; }
				const auto* entry = target->get_type() == node_type::binary_expr ? static_cast<const binary_expr*>(target) : nullptr;
				const type_info* container = entry ? declared_storage(entry->left.get()).type : nullptr;
				if (slot.class_name().empty() || (container && container->base_type == script_value_type::jai_map_type)) { copied(value); }
			}
			// a constructor's list: a field takes what its declaration would, a base or a delegation runs that class's constructors
			void initialized(const std::vector<constructor_initializer>& list) {
				for (const auto& init : list) {
					storage field;
					if (field_named(cls, init.target, field)) { dispatched(init.value.get(), init.value.get(), conversion_dispatch(field.type)); }
					taken(init.value.get(), field.type);
					expr(init.value.get());
					for (size_t i = 0; i < init.arguments.size(); ++i) {
						const expression* arg = init.arguments[i].get();
						storage held;
						if (const uint8_t p = path(arg, false, &held)) {
							const bool super = init.target == "super" && owner.view_.super_class;
							constructed(arg, p, init.kind == constructor_initializer::kind_t::delegation ? cls : super ? owner.view_.super_class(cls, {}, nullptr) : init.target, i, init.arguments.size(), held);
						}
						expr(arg);
					}
				}
			}

			JAI_NOINLINE void argument_passed(const call_expr* c, size_t i, const expression* arg) {
				storage held;
				const uint8_t p = path(arg, false, &held);
				if (p == 0) { return; }
				const expression* callee = c->callee.get();
				const size_t argc = c->arguments.size();
				std::vector<ref_write_callee> overloads;
				std::string of;
				if (const named by = known(callee); !by.runs.empty()) { passed(arg, p, by.runs, by.of, i, argc, held, /*of_part=*/false, /*result_followed=*/true, surroundings{ this, by.around, by.code }); return; }
				if (const type_info* slot = copies_into(declared_storage(callee).type, i)) { dispatched(arg, arg, conversion_dispatch(slot)); taken(arg, slot); return; }
				if (callee->get_type() == node_type::identifier_expr) {
					auto* id = static_cast<const identifier_expr*>(callee);
					if (storage field; !id->binding.global_qualified && (is_local(id->name) || (on_part && owner.called_field(cls, id->name, {}, nullptr, field)))) {   // an object with a call operator, or a function no declaration tells
						of = declared_class(id);
						if (any_callees(of, "()", overloads)) { passed(arg, p, overloads, of, i, argc, held, /*of_part=*/false); } else { note_possible(arg, arg); }
						return;
					}
					if (!id->binding.global_qualified && (on_part ? class_callees(cls, id->name, overloads) : any_callees(cls, id->name, overloads))) { passed(arg, p, overloads, cls, i, argc, held, on_part); return; }
					if (function_callees(callee, overloads, of)) { passed(arg, p, overloads, of, i, argc, held, /*of_part=*/true); return; }
					if (!ref_write_copying_builtin(id->name)) { constructed(arg, p, id->name, i, argc, held); }
					return;
				}
				if (callee->get_type() != node_type::member_expr) { note_possible(arg, arg); return; }
				auto* m = static_cast<const member_expr*>(callee);
				if (m->is_static) {
					const std::string ns = static_path_of(m->object.get());
					if (ns == "math" || ns == "string" || ref_write_copying_entry(ns, m->member)) { return; }
					if (ns == "array" || ns == "map") {
						if (m->member == "merge") { elements_dispatched(arg, held, "get"); }
						const std::string_view handing = i == 0 ? namespace_element_callback(c) : std::string_view();
						if (const uint8_t on = handing.empty() ? uint8_t(0) : path(arg, /*value_too=*/true, &held); on != 0) {
							if (const callback_write w = callback_writes(c, handing, held); w != callback_write::reads) {
								note_possible(c, arg, on == 1 && held.known && w != callback_write::may);
							}
						}
						copied(arg);
						return;
					}
					if (ns.empty() || !owner.view_.functions || !owner.view_.constructors) { note_possible(arg, arg); return; }
					if (function_callees(callee, overloads, of)) { passed(arg, p, overloads, of, i, argc, held, /*of_part=*/true); }
					else { constructed(arg, p, ns + "::" + std::string(m->member), i, argc, held); }
					return;
				}
				if (m->object->get_type() == node_type::super_expr && class_callees(super_class(), m->member, overloads)) {
					passed(arg, p, overloads, cls, i, argc, held, on_part);
					return;
				}
				storage receiver;
				bool seen = false;
				const auto by_functor = [&](std::string_view on) {
					const std::string functor = functor_class(on, m->member);
					overloads.clear();
					if (!any_callees(functor, "()", overloads)) { return; }
					seen = !receiver.any;
					passed(arg, p, overloads, functor, i, argc, held, /*of_part=*/false);
				};
				if (path(m->object.get(), /*value_too=*/true, &receiver) != 0) {
					for (const std::string& rc : answering_classes(m->object.get(), receiver)) {
						overloads.clear();
						if (class_callees(rc, m->member, overloads)) { seen = !receiver.any; passed(arg, p, overloads, rc, i, argc, held, /*of_part=*/true); }
						else { by_functor(rc); }
					}
				} else {
					receiver = declared_storage(m->object.get());
					of = declared_class(m->object.get());
					if (any_callees(of, m->member, overloads)) { seen = true; passed(arg, p, overloads, of, i, argc, held, /*of_part=*/false); }
					else { by_functor(of); }
				}
				if (seen || (receiver.known && ref_write_math_reads(receiver.type, m->member))) { return; }
				const bool library = !owner.view_.unseen_writes || (receiver.known && receiver.class_name().empty() && !receiver.handle());
				const bool array = receiver.type && receiver.type->base_type == script_value_type::jai_array_type;
				const bool asked = i == 0 && m->member != "join" && element_dispatch(m->member, array).count != 0;
				if (asked && owner.view_.field_types) {   // the value a search or a lookup asks for: the right operand of each comparison, or a key
					operand_dispatch use = array ? search_dispatch(false) : key_dispatch();
					if (array && !receiver.element().common(held).known) { use.gated = 0; }
					dispatched(arg, arg, use);
				}
				if (!(library && ref_write_builtin_method(m->member))) { unseen(arg, m->member, /*method=*/true, i, argc); }
				else if (asked) { compared(arg, searches_elements(m->member, receiver.type)); }
				else { copied(arg); }
			}

			void expr(const expression* e) {
				if (!e || returning || (found.writes && found.certain)) { return; }
				owner.stack_.guard(e->location);
				switch (e->get_type()) {
					case node_type::assignment_expr: {
						auto* a = static_cast<const assignment_expr*>(e);
						if (const uint8_t p = path(a->target.get())) { note(a, p == 1); }
						else if (compound_base(a->op.type) == token_type::equal) {
							dispatched(a, a->value.get(), conversion_dispatch(declared_storage(a->target.get()).type));
							operand_passed(a->target.get(), "=", a->value.get());
							stored(a->target.get(), a->value.get());
						} else {
							const token_type op = compound_base(a->op.type);
							dispatched(a, a->value.get(), binary_operand_dispatch(op, false, may_be_text(a->target.get())));
							operand_passed(a->target.get(), binary_op_name(op), a->value.get());
							operand_passed(a->target.get(), std::string(binary_op_name(op)) + "=", a->value.get());
						}
						expr(a->value.get());
						if (a->target->get_type() != node_type::identifier_expr) { expr(a->target.get()); }
						return;
					}
					case node_type::unary_expr: {
						auto* u = static_cast<const unary_expr*>(e);
						if (u->op.type == token_type::plus_plus || u->op.type == token_type::minus_minus) {
							if (const uint8_t p = path(u->operand.get())) { note(u, p == 1); }
						} else {
							dispatched(u, u->operand.get(), unary_operand_dispatch(u->op.type));
						}
						expr(u->operand.get());
						return;
					}
					case node_type::call_expr: {
						auto* c = static_cast<const call_expr*>(e);
						if (c->callee && c->callee->get_type() == node_type::member_expr) {
							auto* m = static_cast<const member_expr*>(c->callee.get());
							if (m->object->get_type() == node_type::super_expr) { super_call(c, m->member); }
							else if (!m->is_static) {
								method_call(c, m->object.get(), m->member);
								expr(m->object.get());
							}
						} else if (c->callee && c->callee->get_type() == node_type::identifier_expr) {
							auto* id = static_cast<const identifier_expr*>(c->callee.get());
							const operand_dispatch converts = (id->binding.global_qualified || !is_local(id->name)) && text_taking_builtin(id->name) ? text_dispatch()
							                                  : conversion_dispatch_by_name(id->name);
							for (const auto& a : c->arguments) { dispatched(c, a.get(), converts); }
							std::vector<const function_decl*> own;
							if (on_part && !cls.empty() && !id->binding.global_qualified && !is_local(id->name) && owner.view_.methods && owner.view_.methods(cls, id->name, own) && !own.empty()) {
								bool instance = false;
								for (const auto* f : own) { if (!f->is_static) { instance = true; } }
								if (instance) {
									receiver_write w = owner.analyze_methods(cls, id->name, c->arguments.size(), self, c, this);
									if (w.writes) { note(c, w.certain); }
								}
							} else if (!id->binding.global_qualified) {
								method_call(c, id, "()");
							}
						} else {
							if (c->callee) { method_call(c, c->callee.get(), "()"); }
							expr(c->callee.get());
						}
						for (size_t i = 0; i < c->arguments.size(); ++i) {
							argument_passed(c, i, c->arguments[i].get());
							expr(c->arguments[i].get());
						}
						return;
					}
					case node_type::binary_expr: {
						auto* b = static_cast<const binary_expr*>(e);
						dispatched(b, b->left.get(), binary_operand_dispatch(b->op.type, true, may_be_text(b->right.get())));
						operand_dispatch right = binary_operand_dispatch(b->op.type, false, may_be_text(b->left.get()));
						if (right.gated && !declared_storage(b->left.get()).common(declared_storage(b->right.get())).known) { right.gated = 0; }   // beside another type its own == answers
						dispatched(b, b->right.get(), right);
						operands_passed(b);
						if (b->op.type == token_type::left_bracket) {
							const storage asked = declared_storage(b->right.get());   // a number or a text is compared with no object
							const bool plain = b->right->get_type() == node_type::literal_expr || (asked.known && asked.type && asked.type->base_type != script_value_type::jai_object_type);
							if (storage held; owner.view_.field_types && !plain && path(b->left.get(), /*value_too=*/true, &held) != 0) { elements_dispatched(b, held, "get"); }
							operand_passed(b->left.get(), "[]", b->right.get());
							if (declared_storage(b->left.get()).class_name().empty()) { compared(b->right.get(), false); }
						}
						expr(b->left.get());
						expr(b->right.get());
						return;
					}
					case node_type::member_expr: {
						auto* m = static_cast<const member_expr*>(e);
						if (owner.dispatch_ && !m->is_static) {
							const std::string getter = "_get_" + std::string(m->member);
							dispatched(m, m->object.get(), operand_dispatch{ { getter }, 1, 0 });
						}
						expr(m->object.get());
						return;
					}
					case node_type::ternary_expr: {
						auto* t = static_cast<const ternary_expr*>(e);
						dispatched(t, t->condition.get(), condition_dispatch());
						expr(t->condition.get());
						expr(t->then_expression.get());
						expr(t->else_expression.get());
						return;
					}
					case node_type::array_literal_expr:
						for (const auto& el : static_cast<const array_literal_expr*>(e)->elements) { copied(el.get()); expr(el.get()); }
						return;
					case node_type::map_literal_expr:
						for (const auto& kv : static_cast<const map_literal_expr*>(e)->entries) {
							for (const expression* held : { kv.first.get(), kv.second.get() }) { copied(held); expr(held); }
						}
						return;
					case node_type::new_expr:
						construction(static_cast<const new_expr*>(e));
						return;
					case node_type::lambda_expr: {
						auto* l = static_cast<const lambda_expr*>(e);
						const size_t mark = locals.size();
						for (const auto& cap : l->captures) { expr(cap.initializer.get()); }
						for (const auto& p : l->parameters) { expr(p.default_value.get()); }
						for (size_t i = 0; i < mark; ++i) {
							if (locals[i].alias && l->copies(locals[i].name)) { locals.push_back(named{locals[i].name}); }
						}
						for (const auto& cap : l->captures) { if (cap.initializer) { locals.push_back(named{cap.name}); } }
						for (const auto& p : l->parameters) { local(p.name, p.type.get()); }
						stmt(l->body.get());
						locals.resize(mark);
						return;
					}
					case node_type::cast_expr: {
						auto* c = static_cast<const cast_expr*>(e);
						if (c->by_reference && !c->implicit_ref && !c->binding_ref) {
							if (const uint8_t p = path(c->operand.get())) { note(c, false); (void)p; }
						} else if (!c->by_reference && !c->type_value) {
							dispatched(c, c->operand.get(), conversion_dispatch(c->target.get()));
							taken(c->operand.get(), c->target.get());
						}
						expr(c->operand.get());
						return;
					}
					case node_type::throw_expr: expr(static_cast<const throw_expr*>(e)->value.get()); return;
					case node_type::yield_expr: expr(static_cast<const yield_expr*>(e)->value.get()); return;
					default: return;
				}
			}

			// T(args), Name n(args) and make_shared<T>(args): a container takes copies
			void construction(const new_expr* n) {
				const type_info* type = n->type.get();
				if (type && type->base_type == script_value_type::jai_shared_ptr_type) { type = type->element_type().get(); }
				const bool of_class = type && type->base_type == script_value_type::jai_object_type && !type->type_name.empty();
				for (size_t i = 0; i < n->arguments.size(); ++i) {
					const expression* arg = n->arguments[i].get();
					storage held;
					if (const uint8_t p = path(arg, false, &held); p != 0 && of_class) { built(arg, p, type->type_name, i, n->arguments.size(), held); }
					else if (p != 0) { copied(arg); }
					expr(arg);
				}
			}

			// What a reference binds behind a cast<T&>, which `return this` and `T& c = this` are: the cast writes nothing, a write through
			// the reference is judged where it stands (handed_back, alias)
			static const expression* bound(const expression* e) {
				while (e && e->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(e)->by_reference) { e = static_cast<const cast_expr*>(e)->operand.get(); }
				return e;
			}

			// a reference declared over `source` (over its elements for a range-for variable) names the storage the source's path ends on,
			// with that storage's type; one of another type (a const T&'s) names a temporary
			void alias(std::string_view name, const expression* source, const type_info* declared, bool element, bool is_const) {
				storage held;
				uint8_t p = path(source, /*value_too=*/element, &held);
				if (element) {
					const bool container = held.known && held.type && held.type->base_type != script_value_type::jai_object_type;
					if (held.known && held.type && held.type->base_type == script_value_type::jai_map_type) { held.entry = true; }
					else { held = owner.stepped(held, nullptr, held.element()); }
					if (p && !held.type && !container) { p = 2; }   // what a class's own loop hands out
				}
				if (!p || names_object_of(held, declared) || !owner.binds(held, declared)) { local(name, declared, source, element); return; }
				locals.push_back(named{name, true, p == 1, std::move(held), is_const || through_const(source)});
			}
			// a const T& and a loop's typed variable take a part that is no T through a temporary, which a conversion makes of the part itself
			void lent(const expression* e, const type_info* slot, bool element) {
				storage held;
				const uint8_t p = e && slot && !returning ? path(e, element, &held) : 0;
				if (p == 0) { return; }
				if (element) {
					held = held.element();
					judged_uses judged;
					if (held.known || held.any) { (void)dispatched_in(e, held.type, conversion_dispatch(slot), judged); }
				} else {
					dispatched(e, e, conversion_dispatch(slot));
				}
				if (converts(held, slot)) { built(e, p, slot->type_name, 0, 1, held); }
			}
			// a call that leaves arguments out binds the parameters past them to their defaults, which may name parts of the receiver
			void defaulted(const std::vector<parameter>& params, size_t given) {
				for (size_t i = given; i < params.size(); ++i) {
					const parameter& p = params[i];
					const expression* value = p.default_value.get();
					if (!value) { continue; }
					const type_info* slot = const_referent(p.type.get());
					if (!p.is_reference) {
						dispatched(value, value, conversion_dispatch(slot));
						taken(value, slot);
					} else if (p.is_const) {
						lent(value, slot, /*element=*/false);
					}
					expr(value);
					if (p.is_reference && (!p.is_const || owner.view_.field_types)) { alias(p.name, value, slot, /*element=*/false, p.is_const); }
				}
			}
			// a loop's by-reference variable, over the elements of a container
			void element_alias(std::string_view name, const expression* container, const type_info* declared, bool reference, bool is_const) {
				if (owner.view_.field_types && (!reference || is_const)) { lent(container, const_referent(declared), /*element=*/true); }
				if (reference && (!is_const || owner.view_.field_types)) { alias(name, container, const_referent(declared), /*element=*/true, is_const); }
				else {
					if (!reference) { copied(container); }
					local(name, declared, container, /*element=*/true);
				}
			}

			void stmt(const statement* s) {
				if (!s || (found.writes && found.certain)) { return; }
				owner.stack_.guard(s->location);
				switch (s->get_type()) {
					case node_type::expression_stmt: expr(static_cast<const expression_stmt*>(s)->expression.get()); return;
					case node_type::expression_decl: expr(static_cast<const expression_decl*>(s)->expression.get()); return;
					case node_type::statement_decl: stmt(static_cast<const statement_decl*>(s)->statement.get()); return;
					case node_type::block_stmt: {
						const size_t mark = locals.size();
						for (const auto& d : static_cast<const block_stmt*>(s)->declarations) { stmt(d.get()); }
						locals.resize(mark);
						return;
					}
					case node_type::if_stmt: {
						auto* is = static_cast<const if_stmt*>(s);
						dispatched(is, is->condition.get(), condition_dispatch());
						expr(is->condition.get());
						stmt(is->then_statement.get());
						stmt(is->else_statement.get());
						return;
					}
					case node_type::while_stmt: {
						auto* ws = static_cast<const while_stmt*>(s);
						dispatched(ws, ws->condition.get(), condition_dispatch());
						expr(ws->condition.get());
						stmt(ws->body.get());
						return;
					}
					case node_type::for_stmt: {
						auto* fs = static_cast<const for_stmt*>(s);
						const size_t mark = locals.size();
						stmt(fs->initializer.get());
						dispatched(fs, fs->condition.get(), condition_dispatch());
						expr(fs->condition.get());
						expr(fs->update.get());
						stmt(fs->body.get());
						locals.resize(mark);
						return;
					}
					case node_type::range_for_stmt: {
						auto* rf = static_cast<const range_for_stmt*>(s);
						expr(rf->container.get());
						const size_t mark = locals.size();
						element_alias(rf->variable_name, rf->container.get(), rf->element_type.get(), rf->is_reference, rf->is_const);
						stmt(rf->body.get());
						locals.resize(mark);
						return;
					}
					case node_type::parallel_for_stmt: {
						auto* pf = static_cast<const parallel_for_stmt*>(s);
						const size_t mark = locals.size();
						for (size_t i = 0; i < pf->arity(); ++i) {
							const parameter& p = i == 0 ? pf->loop_param : pf->extra_params[i - 1];
							const expression* over = i == 0 ? pf->container.get() : pf->extra_containers[i - 1].get();
							expr(over);
							element_alias(p.name, over, p.type.get(), p.is_reference, p.is_const);
						}
						stmt(pf->body.get());
						locals.resize(mark);
						return;
					}
					case node_type::return_stmt: {
						auto* rs = static_cast<const return_stmt*>(s);
						if (returning) {
							storage held;
							uint8_t p = path(rs->value.get(), false, &held);
							if (names_object_of(held, const_referent(returns))) { p = 0; }
							names_part = names_part || p != 0;
							part = returned == 0 ? held : part.common(held);
							returned = p == 1 && !held.entry && returned != 2 ? 1 : 2;
							return;
						}
						if (!rs->binds_reference) { copied(rs->value.get()); }
						else if (path(rs->value.get())) { handed_back = rs; }
						dispatched(rs, rs->value.get(), conversion_dispatch(returns));
						expr(rs->binds_reference ? bound(rs->value.get()) : rs->value.get());
						return;
					}
					case node_type::switch_stmt: {
						auto* sw = static_cast<const switch_stmt*>(s);
						expr(sw->condition.get());
						const size_t mark = locals.size();
						for (const auto& c : sw->cases) {
							expr(c->value.get());
							for (const auto& st : c->body) { stmt(st.get()); }
						}
						if (sw->default_case) {
							for (const auto& st : sw->default_case->body) { stmt(st.get()); }
						}
						locals.resize(mark);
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
						const bool reference = vd->type && vd->type->is_reference();
						if (!reference) {
							copied(vd->initializer.get());
							dispatched(vd, vd->initializer.get(), conversion_dispatch(vd->type.get()));
						} else if (vd->is_const) {
							lent(vd->initializer.get(), const_referent(vd->type.get()), /*element=*/false);
						}
						expr(reference ? bound(vd->initializer.get()) : vd->initializer.get());
						if (reference && (!vd->is_const || owner.view_.field_types)) { alias(vd->name, vd->initializer.get(), const_referent(vd->type.get()), /*element=*/false, vd->is_const); }
						else if (reference || !holds(vd)) { local(vd->name, vd->type.get(), vd->auto_spelled || reference ? vd->initializer.get() : nullptr); }
						return;
					}
					case node_type::function_decl: {   // one the body declares: code of the object, which names no local
						auto* f = static_cast<const function_decl*>(s);
						named made{ f->name };
						if (const named* overloads = named_of(f->name)) { made.runs = overloads->runs; }
						made.runs.push_back(callee_of(*f, space));
						made.of = cls;
						made.around = locals.size() + 1;
						made.written_here = true;
						locals.push_back(std::move(made));
						if (returning) { return; }
						const size_t mark = locals.size();
						for (size_t i = 0; i < mark; ++i) { if (locals[i].alias) { locals.push_back(named{ locals[i].name }); } }
						for (const auto& p : f->parameters) { local(p.name, p.type.get()); }
						stmt(f->body.get());
						locals.resize(mark);
						return;
					}
					case node_type::destructuring_decl: {
						auto* dd = static_cast<const destructuring_decl*>(s);
						copied(dd->initializer.get());
						expr(dd->initializer.get());
						for (const auto& [name, id] : dd->names) { locals.push_back(named{name}); }
						return;
					}
					default: return;
				}
			}
		};
	};

	// ---------------------------------------------------------------- the run time

	// the verdict a node carries, null when none (the nodes the checker stamps)
	inline const const_site* const_site_of(const ast_node* node) {
		const const_site* site = const_site_at(node);
		return site && site->verdict != const_none ? site : nullptr;
	}

	// a node the run time guards: a const verdict, or a use of a const operand through a var (ast_node::const_use); the backends' shortcuts
	// step aside for it, so the guard runs where the node is reached
	inline bool const_guarded(const ast_node* node) { return node && (node->const_use != 0 || const_site_of(node)); }
	// a const use stamp the backends honor: only once some class can run a writing operator or conversion (engine::const_writers_possible_)
	JAI_FORCEINLINE uint8_t const_use_honored(const engine* eng, const ast_node* node) {
		return eng && engine_access::const_writers_possible(*eng) ? node->const_use : uint8_t(0);
	}

	// a handle (a shared_ptr or weak_ptr, a host object held by pointer): past it the pointee, which no const owns
	inline bool const_handle_value(const script_value& v) {
		const size_t idx = v.raw_storage_index();
		if (idx == script_value::TYPEID_WEAK_PTR) { return true; }
		if (v.is_shared_ptr_type() || v.is_weak_ptr_type()) { return true; }
		if (idx == script_value::TYPEID_OBJECT && !v.is_null()) {
			if (!const_cast<script_value&>(v).get_class_instance()) { return true; }
		}
		return false;
	}

	// The library pair's first or second as it holds it (containers.cpp), null for anything else
	const script_value* library_pair_half(const script_value& object, std::string_view member);
	// The library pair is a map's entry, so its first is the key (a range-for's, or a copy of one)
	bool library_pair_holds_key(const script_value& object);
	// A reference to such a pair's first (auto& f = kv.first)
	bool library_pair_key_alias(const script_value& reference);

	// A map's key as a range-for names it (detail::make_key_view), held directly or through the cells of references to it
	inline bool const_key_view(const script_value& v) {
		const script_value* cur = &v;
		for (int depth = 0; depth < 8 && cur->raw_storage_index() == script_value::TYPEID_REFERENCE; ++depth) {
			const auto* holder = cur->get_reference_holder();
			if (!holder) { return false; }
			if (holder->key_view || (holder->property && library_pair_key_alias(*cur))) { return true; }
			if (!holder->plain_cell()) { return false; }
			cur = holder->cell();
		}
		return false;
	}

	// Whether what a site names as its root's origin holds a map's key: a structured binding's loop variable holding a map cursor (its
	// names are the entry's halves), or a map's entry pair's first
	inline bool const_origin_names_key(const ast_node* origin, const caller_frame_view& caller, environment* env,
	                                   engine* eng, string_symbolizer* symbolizer) {
		const expression* base = static_cast<const expression*>(origin);
		const member_expr* half = nullptr;
		if (base && base->get_type() == node_type::member_expr) {
			half = static_cast<const member_expr*>(base);
			base = half->object.get();
		}
		if (!base || base->get_type() != node_type::identifier_expr) { return false; }
		std::optional<checked_result<void>> err;
		const script_value* held = ref_identifier_storage(static_cast<const identifier_expr*>(base), caller, env, eng, symbolizer, err);
		if (!held || err) { return false; }
		if (half) {
			const script_value& pair = held->deref();
			return half->member == "first" && pair.is_object() && !pair.is_null() && library_pair_holds_key(pair);
		}
		if (held->raw_storage_index() != script_value::TYPEID_REFERENCE) { return false; }
		const auto* holder = held->get_reference_holder();
		return holder && (holder->has_map_key || holder->key_view);
	}

	// The storage a const path starts from: an identifier's, `ns::x`'s or `C::s`'s cell; null when it names none, or none in reach
	inline const script_value* const_root_storage(const expression* base, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		if (!base) { return nullptr; }
		std::optional<checked_result<void>> err;
		if (base->get_type() == node_type::identifier_expr) {
			const script_value* storage = ref_identifier_storage(static_cast<const identifier_expr*>(base), caller, env, eng, symbolizer, err);
			return err ? nullptr : storage;
		}
		if (base->get_type() != node_type::member_expr || !eng || !env) { return nullptr; }
		auto named = static_member_lvalue(*eng, static_cast<const member_expr*>(base), *env, *symbolizer, caller.access_context(env));
		return named && *named ? named->value() : nullptr;
	}

	// The checker's stamp on an arm of a conditional or a ?? the run time judges
	inline bool starts_from_const(const expression* arm) { return arm->const_argument != const_none && arm->const_argument != const_unresolved; }

	// Two values a method call finds the same method on: of one builtin kind, or instances of one class
	inline bool const_same_class(const script_value& a, const script_value& b) {
		if (a.raw_storage_index() != b.raw_storage_index()) { return false; }
		const auto left = const_cast<script_value&>(a).get_class_instance(), right = const_cast<script_value&>(b).get_class_instance();
		return left && right ? left->get_class_definition() == right->get_class_definition() : !left && !right;
	}

	inline receiver_view runtime_call_view(engine* eng, string_symbolizer* symbolizer, function_reads* read = nullptr, value_reads* held = nullptr);

	// The frame a guard runs in: its depth, and its run's notes, those of the deepest frame last. A note lets nothing live on: an object is
	// noted as null
	struct const_frame {
		std::vector<const_note>& notes;
		size_t depth;
		const_call_memo* calls = nullptr;

		static script_value nothing() { return script_value(std::monostate{}, static_cast<engine*>(nullptr)); }
		script_value* find(const ast_node* of) const {
			while (!notes.empty() && notes.back().depth > depth) { notes.pop_back(); }   // frames that are gone
			for (size_t i = notes.size(); i-- > 0 && notes[i].depth == depth;) { if (notes[i].of == of) { return &notes[i].value; } }
			return nullptr;
		}
		void note(const ast_node* of, const script_value& value) const {
			script_value kept = value.is_object() || value.is_array() || value.is_map() ? nothing() : value;
			if (script_value* held = find(of)) { *held = std::move(kept); } else { notes.push_back({ depth, of, std::move(kept) }); }
		}
	};
	// The values the computed keys of a path gave
	using const_given_keys = std::span<const const_note>;

	// The keys of a path's subscripts and get(key)s that run code, in the order they run, but the last subscript's unless value_too. A conditional
	// or a ?? is a key too, behind its arms' own: what it gave says which arm ran (const_picked_arm)
	inline std::vector<const expression*> const_computed_keys(const expression* e, bool value_too) {
		std::vector<const expression*> result;
		const auto take = [&](const expression* key) {
			if (key->get_type() != node_type::literal_expr && key->get_type() != node_type::identifier_expr) { result.insert(result.begin(), key); }
		};
		while (e) {
			const node_type t = e->get_type();
			if (t == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) {
				e = static_cast<const member_expr*>(e)->object.get();
			} else if (t == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket) {
				if (value_too) { take(static_cast<const binary_expr*>(e)->right.get()); }
				e = static_cast<const binary_expr*>(e)->left.get();
			} else if (t == node_type::cast_expr && static_cast<const cast_expr*>(e)->implicit_ref) {
				e = static_cast<const cast_expr*>(e)->operand.get();
				continue;
			} else if (const result_method run = method_of_result(e); run.receiver) {
				if (!run.arguments.empty() && (element_handing_receiver(e) || (t == node_type::call_expr && hands_element_or_fallback(static_cast<const call_expr*>(e))))) {
					take(run.arguments[0].get());
				}
				e = run.receiver;
			} else {
				break;
			}
			value_too = true;
		}
		if (const expression_arms pick = arms_of(e)) {
			std::vector<const expression*> inside = const_computed_keys(pick.first, true);
			for (const expression* key : const_computed_keys(pick.second, true)) { inside.push_back(key); }
			inside.push_back(e);
			result.insert(result.begin(), inside.begin(), inside.end());
		}
		return result;
	}

	// Walks a const-rooted path's values without running code: true when a value on the way (the root or a step before the
	// last) is a handle, false when none is; nullopt when a step needs code (a property, a computed index not among `given`, a call). With
	// reaches_key, also notes a map key's view met on the way (the root or a step's value as its owner holds it). final_value: with
	// value_too, the value at the path's end, set when no value before it is a handle. steps: those a conditional's arm is followed by.
	// The element a builtin hands back is a step like any other (no key: get()'s fallback, not the const's). The result of a method that
	// hands back a part of its receiver whichever body runs is walked by its declared types, and final_type takes the end's
	inline std::optional<bool> const_path_crosses_handle(const expression* e, const caller_frame_view& caller, environment* env,
	                                                     engine* eng, string_symbolizer* symbolizer, bool value_too = false,
	                                                     bool* reaches_key = nullptr, script_value* final_value = nullptr,
	                                                     std::vector<const expression*> steps = {}, const type_info** final_type = nullptr,
	                                                     const_given_keys given = {}) {
		if (e && native_stack_nesting_low()) { throw_nesting_exhausted(e->location); }
		const expression* base = e;
		while (base) {
			const node_type t = base->get_type();
			if (t == node_type::member_expr && !static_cast<const member_expr*>(base)->is_static) {
				steps.push_back(base);
				base = static_cast<const member_expr*>(base)->object.get();
			} else if (t == node_type::binary_expr && static_cast<const binary_expr*>(base)->op.type == token_type::left_bracket) {
				steps.push_back(base);
				base = static_cast<const binary_expr*>(base)->left.get();
			} else if (t == node_type::cast_expr && static_cast<const cast_expr*>(base)->implicit_ref) {
				base = static_cast<const cast_expr*>(base)->operand.get();
			} else {
				break;
			}
		}
		// Of two arms that start from a const the one that ran, else what holds of both. One of them alone: whichever ran beside a place no handle
		// leads to (C++), where it ran beside a call's result or what a handle names
		if (const expression_arms pick = arms_of(base)) {
			const auto ran = std::find_if(given.begin(), given.end(), [&](const const_note& key) { return key.of == base; });
			const int64_t arm = ran == given.end() ? 0 : ran->value.as_int();
			const bool both = starts_from_const(pick.first) && starts_from_const(pick.second);
			const bool first = starts_from_const(pick.first) && !(both && arm == 2), second = starts_from_const(pick.second) && !(both && arm == 1);
			if (!both && first != second && arm != (first ? 1 : 2) &&
			    const_path_crosses_handle(first ? pick.second : pick.first, caller, env, eng, symbolizer, true, nullptr, nullptr, {}, nullptr, given).value_or(true)) { return std::nullopt; }
			if (first != second) { return const_path_crosses_handle(first ? pick.first : pick.second, caller, env, eng, symbolizer, value_too, reaches_key, final_value, std::move(steps), nullptr, given); }
			script_value other(std::monostate{}, eng);
			const std::optional<bool> left = const_path_crosses_handle(pick.first, caller, env, eng, symbolizer, value_too, reaches_key, &other, steps, nullptr, given);
			const std::optional<bool> right = const_path_crosses_handle(pick.second, caller, env, eng, symbolizer, value_too, reaches_key, final_value, std::move(steps), nullptr, given);
			return left && right && *left == *right && (!final_value || const_same_class(other, *final_value)) ? left : std::nullopt;
		}
		auto index_value = [&](const expression* ix) -> std::optional<script_value> {
			if (ix->get_type() == node_type::literal_expr) { return static_cast<const literal_expr*>(ix)->value; }
			if (ix->get_type() == node_type::identifier_expr) {
				std::optional<checked_result<void>> err;
				const script_value* p = ref_identifier_storage(static_cast<const identifier_expr*>(ix), caller, env, eng, symbolizer, err);
				if (!p || err) { return std::nullopt; }
				return p->deref();
			}
			const auto ran = std::find_if(given.begin(), given.end(), [&](const const_note& key) { return key.of == ix; });
			return ran == given.end() ? std::nullopt : std::optional<script_value>(ran->value);
		};
		using storage = receiver_write_analysis::storage;
		// the steps left, from what `name` of `on`, an instance of cls, hands back (end: an element of that type)
		const auto past_result = [&](const std::string& cls, std::string_view name, size_t argc, storage end, const script_value& on, const expression* callee = nullptr) -> std::optional<bool> {
			value_reads held;
			receiver_write_analysis analysis(runtime_call_view(eng, symbolizer, nullptr, &held));
			const std::vector<receiver_write_analysis::given_part> args(argc);
			if (!cls.empty() && analysis.hands_back_part(cls, name, end, nullptr, &args, /*on_part=*/true, value_standing{ &on, {} }, callee) != 1) { return std::nullopt; }
			const uint8_t followed = analysis.follow(end, steps, value_too, value_too);
			if (std::optional<script_value> standing = final_value ? const_standing_value(end.stands, eng, symbolizer) : std::nullopt) { *final_value = std::move(*standing); }
			else if (final_value && !final_type) { return std::nullopt; }
			else if (final_type) { *final_type = end.type || end.cls.empty() ? end.type : engine_access::get_type_info_object(*eng, end.cls); }   // an object handed back whole
			return followed == 2 ? std::nullopt : std::optional<bool>(followed == 0);
		};
		script_value cur(std::monostate{}, eng);
		if (const result_method run = base ? method_of_result(base) : result_method{}; run.receiver) {
			auto* call = base->get_type() == node_type::call_expr ? static_cast<const call_expr*>(base) : nullptr;
			script_value receiver(std::monostate{}, eng);
			const type_info* handed = nullptr;   // the receiver's declared type, where another method hands it back
			const std::optional<bool> crosses = const_path_crosses_handle(run.receiver, caller, env, eng, symbolizer, true, reaches_key, &receiver, {}, &handed, given);
			if (!crosses || *crosses) { return crosses; }
			const auto instance = receiver.get_class_instance();
			const auto* found = instance ? instance->get_class_definition() : nullptr;
			const std::string cls = found ? found->get_name() : storage::of(handed).class_name();
			const storage end = element_handing_receiver(base) ? storage::of(handed).element() : storage{};
			if (!cls.empty() || end.handed_as_element()) { return past_result(cls, run.name, run.arguments.size(), end, receiver, call ? call->callee.get() : nullptr); }
			if (!call || (!element_handing_receiver(call) && !hands_element_or_fallback(call))) { return std::nullopt; }
			const auto key = !call->arguments.empty() ? index_value(call->arguments[0].get()) : !receiver.is_array() ? std::nullopt :
				std::optional<script_value>(script_value(run.name.front() == 'f' ? script_int(0) : static_cast<script_int>(receiver.get_array_storage()->size()) - 1, eng));
			const auto element = key ? const_element_at(receiver, key->deref(), eng) : std::nullopt;
			if (!element || !(element->is_object() || element->is_array() || element->is_map())) { return std::nullopt; }   // a string or a number comes by value
			cur = *element;
		} else {
			const script_value* root = const_root_storage(base, caller, env, eng, symbolizer);
			if (!root) { return std::nullopt; }
			if (reaches_key && const_key_view(*root)) { *reaches_key = true; }
			cur = root->deref();
		}
		if (steps.empty() && !value_too) { return false; }   // the name itself, whatever it holds
		for (size_t i = steps.size(); i-- > 0;) {
			const bool last = i == 0 && !value_too;
			if (const_handle_value(cur)) { return true; }
			const expression* step = steps[i];
			if (const auto instance = step->get_type() == node_type::member_expr ? nullptr : cur.get_class_instance()) {
				const std::string cls = instance->get_class_definition()->get_name();
				if (receiver_write_analysis(runtime_call_view(eng, symbolizer)).subscripts(cls)) {
					steps.resize(i);
					return past_result(cls, "[]", 1, {}, cur);
				}
			}
			if (last) {
				const auto* named = reaches_key && step->get_type() == node_type::member_expr ? static_cast<const member_expr*>(step) : nullptr;
				if (named && named->member == "first" && library_pair_half(cur, "first") && library_pair_holds_key(cur)) { *reaches_key = true; }
				return false;
			}
			if (step->get_type() == node_type::member_expr) {
				auto* m = static_cast<const member_expr*>(step);
				if (!cur.is_object() || cur.is_null()) { return std::nullopt; }
				if (const script_value* half = library_pair_half(cur, m->member)) {
					if (reaches_key && m->member == "first" && library_pair_holds_key(cur)) { *reaches_key = true; }
					cur = half->deref();
					continue;
				}
				auto instance = cur.get_class_instance();
				if (!instance) { return std::nullopt; }
				const uint64_t id = m->member_id != UINT64_MAX ? m->member_id : symbolizer->find(m->member).value_or(UINT64_MAX);
				if (id == UINT64_MAX) { return std::nullopt; }
				const script_value* field = instance->find_field_value(id);
				if (!field) { return std::nullopt; }
				if (reaches_key && const_key_view(*field)) { *reaches_key = true; }
				cur = field->deref();
			} else {
				auto* b = static_cast<const binary_expr*>(step);
				auto key = index_value(b->right.get());
				auto element = key ? const_element_at(cur, key->deref(), eng) : std::nullopt;
				if (!element) { return std::nullopt; }
				cur = std::move(*element);
			}
		}
		if (final_value) { *final_value = cur; }
		return const_handle_value(cur);
	}

	// Whether no handle stands on the path an auto&'s declaration or range-for binds; nullopt: the walk needs code
	inline std::optional<bool> const_binding_owned(const ast_node* binds, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer,
	                                               const_given_keys given = {}) {
		bool value_too = binds->get_type() == node_type::range_for_stmt;   // the elements of the path's value
		const expression* path = value_too ? static_cast<const range_for_stmt*>(binds)->container.get() : static_cast<const variable_decl*>(binds)->initializer.get();
		if (path->get_type() == node_type::member_expr && static_cast<const member_expr*>(path)->entry_half != 0) {   // a structured binding's name
			path = static_cast<const member_expr*>(path)->object.get();
			value_too = true;
			if (const_origin_names_key(path, caller, env, eng, symbolizer)) { return true; }   // a map entry's halves are the map's own
		}
		const std::optional<bool> crosses = const_path_crosses_handle(path, caller, env, eng, symbolizer, value_too, nullptr, nullptr, {}, nullptr, given);
		return crosses ? std::optional<bool>(!*crosses) : std::nullopt;
	}

	// Whether an auto& another frame bound names a const: the program's or a namespace's by its cell's mark (declared_const), one a lambda took by
	// its reference's (const_carry)
	inline bool const_name_marked(const expression* name, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		const script_value* const held = const_root_storage(name, caller, env, eng, symbolizer);
		if (!held || engine_access::const_cell(*eng, held)) { return held != nullptr; }
		size_t index = 0;
		if (const script_array* const walked = held->is_reference() ? held->named_element(index) : nullptr; walked && walked->const_walk) { return true; }
		const auto* const holder = held->get_reference_holder();
		return holder && holder->const_view;
	}

	// Whether an auto& names a const's own storage: neither the path its declaration or range-for bound it to nor that of the auto& this path
	// starts from crosses a handle. const_bound's was judged where it bound; without the note the path is walked, and one that needs code raises
	inline bool const_alias_const(const ast_node* origin, const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		for (; origin; origin = const_site_at(origin)->origin) {
			if (!const_site_at(origin)) { return const_name_marked(static_cast<const expression*>(origin), caller, env, eng, symbolizer); }
			const bool bound = const_site_at(origin)->verdict == const_bound;
			if (const script_value* noted = bound ? frame.find(origin) : nullptr) { return noted->as_bool(); }
			if (!const_binding_owned(origin, caller, env, eng, symbolizer).value_or(bound)) { return false; }
		}
		return true;
	}

	// Which of a parallel_for's auto& variables walk a const's own elements, as the guards ahead of its containers noted it: a worker's frame
	// reaches no path of this one, so the reference each variable holds says it there (const_name_marked)
	inline std::vector<bool> const_loops_walked(const parallel_for_stmt& loop, const const_frame& frame) {
		std::vector<bool> result;
		for (const auto& walk : loop.const_loops) {
			const script_value* const noted = walk && walk->const_check.verdict == const_bound ? frame.find(walk.get()) : nullptr;
			result.push_back(noted && noted->as_bool());
		}
		return result;
	}

	// A lambda's creation: the reference each auto& it takes holds, which it is about to share, says whether it names a const
	inline void const_carry(const lambda_expr& taker, const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		for (const ast_node* binds : taker.const_aliases) {
			const auto* const loop = binds->get_type() == node_type::range_for_stmt ? static_cast<const range_for_stmt*>(binds) : nullptr;
			const auto* const decl = loop ? nullptr : static_cast<const variable_decl*>(binds);
			identifier_expr name(binds->location, loop ? loop->variable_name : std::string_view(decl->name), loop ? loop->variable_name_id : decl->name_id);
			name.binding.slot_index = loop ? loop->variable_slot_index : decl->slot_index;
			const script_value* const held = const_root_storage(&name, caller, env, eng, symbolizer);
			auto* const holder = held ? const_cast<script_value*>(held)->get_reference_holder() : nullptr;
			if (holder) { holder->const_view = const_alias_const(binds, frame, caller, env, eng, symbolizer); }
		}
	}

	// Whether a declaration's name is const: spelled so, or the program's or a namespace's auto& that its guard found on a const, which carries the mark
	inline bool declared_const(const variable_decl& decl, const const_frame& frame) {
		const script_value* const noted = !decl.is_const && decl.const_check.verdict == const_bound ? frame.find(&decl) : nullptr;
		return decl.is_const || (noted && noted->as_bool());
	}

	// The base of the class of def's chain that declares method `id` with this body: the class super:: names there
	inline std::string super_class_of(const class_definition& def, uint64_t id, const statement* body) {
		std::vector<const class_definition*> stack{ &def };
		while (!stack.empty()) {
			const class_definition* c = stack.back();
			stack.pop_back();
			const auto it = c->script_method_overloads().find(id);
			if (it != c->script_method_overloads().end() && std::any_of(it->second.begin(), it->second.end(), [body](const auto& f) { return f->body.get() == body; })) {
				const class_definition* base = c->parent_ptr();
				return base ? std::string(base->get_name()) : std::string();
			}
			for (const auto& parent : c->get_parent_classes()) { if (parent) { stack.push_back(parent.get()); } }
		}
		return {};
	}

	// The run time's receiver-writes view: field types and methods from the engine's class definitions
	inline receiver_view runtime_receiver_view(engine* eng, string_symbolizer* symbolizer) {
		receiver_view v;
		v.field_type = [eng, symbolizer](std::string_view cls, std::string_view field, bool& is_field) -> const type_info* {
			is_field = false;
			auto def = engine_access::get_class_definition(eng, std::string(cls));
			// a lookup, never an intern: a parallel worker runs this with the interner frozen, and a name no program interned is no field
			const std::optional<uint64_t> id = def ? symbolizer->find(field) : std::nullopt;
			if (!id || !def->find_field_declaring_class(*id)) { return nullptr; }
			is_field = true;
			return def->get_field_declared_type(*id).get();
		};
		v.methods = [eng, symbolizer](std::string_view cls, std::string_view name, std::vector<const function_decl*>& out) -> bool {
			auto def = engine_access::get_class_definition(eng, std::string(cls));
			const std::optional<uint64_t> found = def ? symbolizer->find(name) : std::nullopt;
			if (!def) { return false; }
			if (!found) { return true; }   // no class declares a name no program interned
			const uint64_t id = *found;
			// the nearest class of the chain that declares the name (an override hides its base's overloads)
			std::vector<const class_definition*> stack{def.get()};
			while (!stack.empty()) {
				const class_definition* c = stack.back();
				stack.pop_back();
				auto it = c->script_method_overloads().find(id);
				if (it != c->script_method_overloads().end() && !it->second.empty()) {
					for (const auto& f : it->second) { out.push_back(f.get()); }
					return true;
				}
				if (auto own = c->script_static_method_overloads().find(id); own != c->script_static_method_overloads().end() && !own->second.empty()) {
					for (const auto& f : own->second) { out.push_back(f.get()); }
					return true;
				}
				for (const auto& parent : c->get_parent_classes()) { if (parent) { stack.push_back(parent.get()); } }
			}
			return !def->defines_method(id);
		};
		v.overrides = [eng, symbolizer](std::string_view cls, std::string_view name, std::vector<const function_decl*>& out) {
			auto def = engine_access::get_class_definition(eng, std::string(cls));
			const std::optional<uint64_t> id = def ? symbolizer->find(name) : std::nullopt;
			if (!id) { return; }
			for (const class_definition* held : def->class_family()) {
				if (held == def.get()) { continue; }
				const auto it = held->script_method_overloads().find(*id);
				if (it != held->script_method_overloads().end()) {
					for (const auto& f : it->second) { out.push_back(f.get()); }
				} else if (!held->is_script_class() && held->defines_method(*id)) {
					out.push_back(nullptr);
				}
			}
		};
		v.super_class = [eng, symbolizer](std::string_view cls, std::string_view name, const statement* body) {
			auto def = engine_access::get_class_definition(eng, std::string(cls));
			if (!body) { return def && def->parent_ptr() ? std::string(def->parent_ptr()->get_name()) : std::string(); }
			const std::optional<uint64_t> id = def ? symbolizer->find(name) : std::nullopt;
			return id ? super_class_of(*def, *id, body) : std::string();
		};
		v.constructors = [eng](std::string_view cls, std::vector<ref_write_callee>& out) {
			const auto found = engine_access::get_class_definition(eng, std::string(cls));
			if (!found || !found->is_script_class()) { return false; }
			for (const auto& f : static_cast<const script_class_definition&>(*found).get_constructor_asts()) {
				if (f) { out.push_back(callee_of(*f)); }
			}
			return true;
		};
		return v;
	}

	// A call judged as it runs also reads the program's script functions as the engine holds them then: a method that hands `this` or
	// a field to one writing through its reference parameter certainly writes its receiver (a worker resolves only interned names). read: takes
	// what a variable of the program's holds then too, noted there: the verdict stands while it holds that
	inline ref_write_resolver runtime_functions(engine* eng, string_symbolizer* symbolizer, function_reads* read) {
		return operand_writes(*eng, [eng, symbolizer, read](const identifier_expr& id, std::string_view space, std::vector<ref_write_callee>& out) {
			return (id.symbol_id != UINT64_MAX || !symbolizer->frozen() || id.name.find("::") != std::string_view::npos) && resolve_global_ref_write_callee(*eng, id, space, out, read);
		});
	}
	inline receiver_view runtime_call_view(engine* eng, string_symbolizer* symbolizer, function_reads* read, value_reads* held) {
		receiver_view v = runtime_receiver_view(eng, symbolizer);
		v.functions = runtime_functions(eng, symbolizer, read);
		v.kind_at = [eng, symbolizer](const value_standing& at) { return const_kind_at(*at.of, at.steps, eng, symbolizer); };
		v.held = held;
		return v;
	}

	// What a call's const site is about, and the name it is called by: a method's receiver, or the container array::map and its like take
	inline const expression* const_call_receiver(const call_expr* call) {
		if (!namespace_element_callback(call).empty()) { return call->arguments[0].get(); }
		return call->callee && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get())->object.get() : nullptr;
	}
	inline std::string_view const_called_name(const call_expr* call) {
		const std::string_view handing = namespace_element_callback(call);
		return handing.empty() ? std::string_view(static_cast<const member_expr*>(call->callee.get())->member) : handing;
	}

	// The callback of an element method that takes code to read (c.for_each(make()), c.for_each(h.f)): its guard waits for the value
	inline const expression* const_computed_callback(const call_expr* call) {
		if (!call->callee || call->callee->get_type() != node_type::member_expr) { return nullptr; }
		const std::string_view name = const_called_name(call);
		const expression* callback = ref_write_element_callback(name) || !namespace_element_callback(call).empty() ? element_callback_of(call, name) : nullptr;
		const node_type t = callback ? callback->get_type() : node_type::literal_expr;
		return t == node_type::identifier_expr || t == node_type::lambda_expr || t == node_type::literal_expr ? nullptr : callback;
	}

	// The callback a builtin call names, as the run time holds it (no code runs): a script function writes an element of `container` when it
	// writes through the reference parameter the element binds, any other callable when it binds the element by reference
	inline bool named_callback_writes_element(const call_expr* call, std::string_view name, const receiver_write_analysis::storage& container, const caller_frame_view& caller,
	                                          environment* env, engine* eng, string_symbolizer* symbolizer, const_given_keys given = {}) {
		const expression* callback = element_callback_of(call, name);
		if (!callback) { return false; }
		const auto writes_element = [&](const ref_write_callee& f) {
			function_reads read;
			value_reads held;
			return receiver_write_analysis(runtime_call_view(eng, symbolizer, &read, &held)).callback_writes({ f }, {}, name, container) != callback_write::reads;
		};
		if (callback->get_type() == node_type::lambda_expr) { return writes_element(callee_of(*static_cast<const lambda_expr*>(callback))); }
		std::optional<checked_result<void>> err;
		const auto ran = std::find_if(given.begin(), given.end(), [&](const const_note& key) { return key.of == callback; });
		const script_value* held = ran != given.end() ? &ran->value : callback->get_type() != node_type::identifier_expr ? nullptr
		                         : ref_identifier_storage(static_cast<const identifier_expr*>(callback), caller, env, eng, symbolizer, err);
		if (!held || err) { return false; }
		const script_value& fn = held->deref();
		if (fn.raw_storage_index() != script_value::TYPEID_FUNCTION) { return false; }
		if (const auto* thunk = fn.unchecked_as_function().target<script_callable_thunk>();
		    thunk && thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn && thunk->payload.fn->shared_parameters) {
			return writes_element(ref_write_callee{ thunk->payload.fn->shared_parameters.get(), thunk->payload.fn->body.get(), {} });
		}
		return (static_cast<uint8_t>(callee_binding(fn, element_position(name))) & static_cast<uint8_t>(arg_binding::reference)) != 0;
	}

	// The C++ method a class resolves `id` to at `arity` when no script level of its chain declares the name: true when the binding
	// marks every overload of that arity non-const (class_definition::host_overloads)
	inline bool host_method_non_const(const class_definition& cls, uint64_t id, size_t arity) {
		for (const class_definition* c = &cls; c; c = c->parent_ptr()) {
			if (c->script_method_overloads().count(id)) { return false; }
		}
		for (const class_definition* c = &cls; c; c = c->parent_ptr()) {
			const auto* host = c->host_overloads(id);
			if (!host) { continue; }
			bool any = false, every_non_const = true;
			for (const auto& o : *host) {
				if (!o.takes(arity)) { continue; }
				any = true;
				every_non_const = every_non_const && !o.is_const;
			}
			return any && every_non_const;
		}
		return false;
	}

	// The field of an object a call of a name its class declares no method of calls: null for any other call
	inline const script_value* const_called_field(const script_value& on, uint64_t name) {
		const auto instance = const_cast<script_value&>(on.deref()).get_class_instance();
		const class_definition* const cls = instance ? instance->get_class_definition() : nullptr;
		return cls && name != UINT64_MAX && !cls->defines_method(name) ? instance->find_script_field_value(name) : nullptr;
	}

	// The script overload of `id` a call on an object of cls runs with these arguments; null: none, or a class of no such script method
	inline const function_decl* const_picked_method(const class_definition& cls, uint64_t id, const script_value* arguments, size_t argc) {
		for (const class_definition* c = &cls; c; c = c->parent_ptr()) {
			if (!c->script_method_overloads().count(id)) { continue; }
			const auto picked = c->resolve_method_overload_shared(id, arguments, argc);
			return picked && picked.value() ? picked.value()->get() : nullptr;
		}
		return nullptr;
	}

	// Whether calling `name` on the receiver value writes it: a builtin's mutators on a string, array or map and an array's element
	// callback that writes an element, a script method whose body certainly writes its receiver (receiver_write_analysis), a C++
	// method its binding marks non-const (host); anything else runs. typed: the receiver's type where its value takes code to read.
	// arguments: the call's, where its guard stands behind them; they pick the overload judged
	inline std::optional<size_t> const_call_writes(const script_value& receiver_in, const call_expr* call, std::string_view name, const caller_frame_view& caller,
	                                               environment* env, engine* eng, string_symbolizer* symbolizer, bool& builtin, bool& host,
	                                               const type_info* typed = nullptr, const_call_memo* memo = nullptr, const_given_keys given = {},
	                                               const script_value* arguments = nullptr) {
		const script_value& receiver = receiver_in.deref();
		const size_t argc = call ? call->arguments.size() : 0;
		builtin = false;
		host = false;
		const auto holds = [typed](script_value_type t, bool value) { return typed ? typed->base_type == t : value; };
		const bool array = holds(script_value_type::jai_array_type, receiver.is_array()), map = holds(script_value_type::jai_map_type, receiver.is_map()),
		           text = holds(script_value_type::jai_string_type, receiver.is_string());
		const auto elements_written = [&]() -> std::optional<size_t> {
			receiver_write_analysis::storage container = receiver_write_analysis::storage::of(typed ? typed : const_value_kind(receiver, eng).type);
			if (!typed) { container.stands.of = &receiver; }
			return named_callback_writes_element(call, name, container, caller, env, eng, symbolizer, given) ? std::optional<size_t>(0) : std::nullopt;
		};
		if (call && !namespace_element_callback(call).empty()) {
			builtin = true;
			return array || map ? elements_written() : std::nullopt;
		}
		if (array || map || text || holds(script_value_type::jai_utf8_string_type, receiver.current_type() == script_value_type::jai_utf8_string_type)) {
			builtin = true;
			if (ref_write_reading_method(name)) { return std::nullopt; }
			if (eng && call && call->callee && call->callee->get_type() == node_type::member_expr) {   // a key read with a dot and called: no method runs
				const uint64_t id = static_cast<const member_expr*>(call->callee.get())->member_id;
				const int kind = array ? 0 : map ? 1 : text ? 2 : 3;
				if (id != UINT64_MAX && !engine_access::builtin_method_ids(*eng, kind).count(id)) { return std::nullopt; }
			}
			if (!ref_write_element_callback(name)) { return size_t(0); }
			return array ? elements_written() : std::nullopt;
		}
		if (typed && typed->base_type == script_value_type::jai_object_type) {   // its class or one derived from it: a write when each one's method is
			function_reads read;
			const receiver_view view = runtime_call_view(eng, symbolizer, &read);
			receiver_write_analysis analysis(view);
			const auto declared = arguments ? engine_access::get_class_definition(eng, typed->type_name) : nullptr;
			if (const std::optional<uint64_t> method = declared ? symbolizer->find(name) : std::nullopt) {
				std::optional<size_t> line;
				for (const class_definition* held : declared->class_family()) {
					const function_decl* const picked = const_picked_method(*held, *method, arguments, argc);
					const receiver_write w = picked ? analysis.analyze(picked, held->get_name(), argc) : receiver_write{};
					if (!w.certain) { return std::nullopt; }
					line = line ? line : w.line;
				}
				return line;
			}
			const receiver_write w = analysis.analyze_methods(typed->type_name, name, argc);
			std::vector<const function_decl*> below;
			view.overrides(typed->type_name, name, below);
			const bool every = std::all_of(below.begin(), below.end(), [&](const function_decl* f) { return f && analysis.analyze(f, typed->type_name, argc).certain; });
			return w.certain && every ? std::optional<size_t>(w.line) : std::nullopt;
		}
		if (!receiver.is_object() || receiver.is_null()) { return std::nullopt; }
		auto instance = const_cast<script_value&>(receiver).get_class_instance();
		if (!instance || !instance->get_class_definition()) { return std::nullopt; }
		uint64_t id = call && call->callee && call->callee->get_type() == node_type::member_expr && static_cast<const member_expr*>(call->callee.get())->member_id != UINT64_MAX
		                  ? static_cast<const member_expr*>(call->callee.get())->member_id : symbolizer->find(name).value_or(UINT64_MAX);
		const script_value* on = &receiver;
		if (const script_value* field = const_called_field(receiver, id)) {   // the object it holds runs its operator(); a function, or what stands behind a handle, is no part
			on = &field->deref();
			instance = const_handle_value(*on) ? nullptr : const_cast<script_value*>(on)->get_class_instance();
			if (!instance || !instance->get_class_definition()) { return std::nullopt; }
			name = "()";
			id = symbolizer->find(name).value_or(UINT64_MAX);
		}
		if (id != UINT64_MAX && host_method_non_const(*instance->get_class_definition(), id, argc)) {
			host = true;
			return size_t(0);
		}
		const function_decl* const picked = id != UINT64_MAX && (arguments || argc == 0) ? const_picked_method(*instance->get_class_definition(), id, arguments, argc) : nullptr;
		const auto asked = [&] {
			const_call_memo::verdict result;
			const std::string cls = instance->get_class_definition()->get_name();
			const auto judged = [&](value_reads* held, const value_standing& self) {
				receiver_write_analysis analysis(runtime_call_view(eng, symbolizer, &result.read, held));
				return picked ? analysis.analyze(picked, cls, argc, self) : analysis.analyze_methods(cls, name, argc, self);
			};
			receiver_write w = judged(nullptr, {});
			if (w.writes && !w.certain) { w = judged(&result.held, value_standing{ on, {} }); }   // through a var, perhaps: what this receiver holds tells
			if (w.writes && w.certain) { result.line = w.line; }
			return result;
		};
		const auto stands = [&](const const_call_memo::verdict& v) {
			return std::all_of(v.read.begin(), v.read.end(), [](const auto& held) { return function_code(held.first->deref()) == held.second; }) &&
			       const_held_stands(v.held, *on, eng, symbolizer);
		};
		size_t line = std::string::npos;
		if (memo && id != UINT64_MAX) {
			const uint64_t epoch = engine_access::definition_epoch(*eng) + engine_access::class_definition_epoch(*eng) + symbolizer->program_epoch();   // the last: a variable's cell stands
			if (memo->epoch != epoch) { memo->lines.clear(); memo->epoch = epoch; }
			auto& of_class = memo->lines[instance->get_class_definition()];
			const std::pair key{ picked ? static_cast<uint64_t>(reinterpret_cast<uintptr_t>(picked)) : id, argc };
			auto it = of_class.find(key);
			if (it == of_class.end()) { it = of_class.emplace(key, asked()).first; }
			else if (!stands(it->second)) { it->second = asked(); }
			line = it->second.line;
		} else { line = asked().line; }
		return line == std::string::npos ? std::nullopt : std::optional<size_t>(line);
	}

	// const_unresolved's question: the cell the path's root names now is one its declaration marked const (engine::mark_const_cell)
	inline bool const_root_marked(const expression* path, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		const expression* const base = const_path_base(path, /*through_calls=*/false);
		if (!eng || !base || base->get_type() != node_type::identifier_expr) { return false; }
		std::optional<checked_result<void>> err;
		const script_value* cell = ref_identifier_storage(static_cast<const identifier_expr*>(base), caller, env, eng, symbolizer, err);
		return cell && !err && engine_access::const_cell(*eng, cell);
	}

	// What a stamped node writes, binds or calls through. value_too: the value at the path's end, as an argument a non-const reference parameter
	// binds, a method's receiver and what a range-for runs over
	inline const expression* const_site_path(const ast_node* node, const const_site& site, bool& value_too) {
		value_too = node->get_type() == node_type::call_expr || node->get_type() == node_type::range_for_stmt;
		switch (node->get_type()) {
			case node_type::assignment_expr: return static_cast<const assignment_expr*>(node)->target.get();
			case node_type::unary_expr: return static_cast<const unary_expr*>(node)->operand.get();
			case node_type::call_expr: {
				auto* call = static_cast<const call_expr*>(node);
				if (site.argument != UINT16_MAX) { return site.argument < call->arguments.size() ? call->arguments[site.argument].get() : nullptr; }
				return const_call_receiver(call);
			}
			case node_type::cast_expr: return static_cast<const cast_expr*>(node)->operand.get();
			case node_type::variable_decl: return static_cast<const variable_decl*>(node)->initializer.get();
			case node_type::return_stmt: return static_cast<const return_stmt*>(node)->value.get();
			case node_type::range_for_stmt: return static_cast<const range_for_stmt*>(node)->container.get();
			default: return nullptr;
		}
	}

	inline std::string const_operand_root(const expression* e);

	// The keys whose values the run time's walk of a stamped node's path takes: its guard stands behind the last of them (const_key_guard)
	inline std::vector<const expression*> const_site_keys(const ast_node* node, const const_site& site) {
		bool value_too = false;
		const expression* path = site.verdict == const_raises ? nullptr : const_site_path(node, site, value_too);
		std::vector<const expression*> result = const_computed_keys(path, value_too);
		const bool called = path && node->get_type() == node_type::call_expr && site.argument == UINT16_MAX;
		if (const expression* callback = called ? const_computed_callback(static_cast<const call_expr*>(node)) : nullptr) { result.push_back(callback); }
		return result;
	}

	// The guard a stamped node runs when it is reached (both backends): const_raises raises its text; const_runtime walks the
	// path and raises when it crosses no handle (a call: when the method also writes its receiver); const_unresolved walks it only
	// when the root's cell is const now; const_bound notes what it finds. arguments: those of a call judged behind them
	inline checked_result<void> const_guard(const ast_node* node, const const_site& site, const const_frame& frame, const caller_frame_view& caller, environment* env,
	                                        engine* eng, string_symbolizer* symbolizer, const_given_keys given = {}, const script_value* arguments = nullptr) {
		auto raise = [&](const std::string& text) {
			if (site.text_id != 0) { return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", site.text_id); }
			return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), std::string_view(text));
		};
		if (site.verdict == const_raises) { return raise(site.text ? *site.text : std::string("Cannot assign to a const: it is read-only")); }
		if (site.verdict == const_bound) {
			if (node->get_type() == node_type::lambda_expr) {
				const_carry(*static_cast<const lambda_expr*>(node), frame, caller, env, eng, symbolizer);
				return {};
			}
			const bool picks = node->get_type() == node_type::variable_decl && arms_of(static_cast<const variable_decl*>(node)->initializer.get());
			frame.note(node, script_value(const_binding_owned(node, caller, env, eng, symbolizer, given).value_or(picks) &&
			                              const_alias_const(site.origin, frame, caller, env, eng, symbolizer), eng));
			return {};
		}
		if (site.verdict != const_runtime && site.verdict != const_key_runtime && site.verdict != const_unresolved) { return {}; }
		const bool key_site = site.verdict == const_key_runtime;
		bool value_too = false;
		const expression* path = const_site_path(node, site, value_too);
		if (!path) { return {}; }
		const call_expr* call = node->get_type() == node_type::call_expr && site.argument == UINT16_MAX ? static_cast<const call_expr*>(node) : nullptr;
		if (site.verdict == const_unresolved && !const_root_marked(path, caller, env, eng, symbolizer)) { return {}; }
		bool reaches_key = key_site && const_origin_names_key(site.origin, caller, env, eng, symbolizer);
		script_value value(std::monostate{}, eng);
		const type_info* typed = nullptr;
		const std::optional<bool> crosses = const_path_crosses_handle(path, caller, env, eng, symbolizer, value_too, &reaches_key, value_too ? &value : nullptr, {}, &typed, given);
		// the handle at the path's end is the const's own, and its reset() writes it
		const bool resets = call && static_cast<const member_expr*>(call->callee.get())->member == k_handle_reset_name &&
		                    handle_reset_applies(value, static_cast<const member_expr*>(call->callee.get())->member_id);
		if (!crosses || (*crosses && !resets)) { return {}; }
		if (key_site ? !reaches_key : !const_alias_const(site.origin, frame, caller, env, eng, symbolizer)) { return {}; }
		const bool key = site.key || (site.origin && reaches_key);   // a const's elements or a map's entries, whichever the auto& walks
		if (call) {
			auto* m = static_cast<const member_expr*>(call->callee.get());
			const std::string_view called = const_called_name(call);
			bool builtin = resets, host = false;
			const std::optional<size_t> line = resets ? std::optional<size_t>(0) : const_call_writes(value, call, called, caller, env, eng, symbolizer, builtin, host, typed, frame.calls, given, arguments);
			if (!line) { return {}; }
			if (host && !key && site.host_text_id != 0) { return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", site.host_text_id); }
			if (key && !engine_access::parallel_region_active(*eng)) {   // the method the receiver dispatched names how it writes the key
				return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbolizer->intern(key_call_text(path, called, builtin, *line)));
			}
			if (!site.text || site.key) { return raise(site.text ? *site.text : const_call_text(path, "", called, builtin, *line)); }
			const bool of_field = !builtin && const_called_field(value, m->member_id != UINT64_MAX ? m->member_id : symbolizer->find(m->member).value_or(UINT64_MAX));
			return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}",
			                            symbolizer->park((of_field ? const_call_start(m, const_operand_root(m), "()") : *site.text) + const_call_end(builtin, *line)));
		}
		if (key && !site.key) {
			const bool stores = node->get_type() == node_type::assignment_expr || node->get_type() == node_type::unary_expr;
			return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbolizer->park(stores ? key_store_text(path) : key_alias_text(path)));
		}
		return raise(site.text ? *site.text : std::string("Cannot assign to a const: it is read-only"));
	}

	inline bool const_owns(const expression* path, const script_value& value, const caller_frame_view& caller, environment* env, engine* eng,
	                       string_symbolizer* symbolizer, std::vector<const expression*> steps = {}, bool* by_call = nullptr);

	// Which arm of a conditional or a ?? gave its value, 1 or 2: the one whose path ends at it. 0: neither, as the walk finds them. A vector or a
	// text may be the content of both, so what holds it is asked
	inline int64_t const_picked_arm(const expression_arms& pick, const script_value& value, const caller_frame_view& caller, environment* env, engine* eng,
	                                string_symbolizer* symbolizer, const_given_keys given) {
		const script_value& gave = value.deref();
		const bool unique = gave.is_object() || gave.is_array() || gave.is_map();
		for (const int64_t arm : { 1, 2 }) {
			const expression* const path = arm == 1 ? pick.first : pick.second;
			script_value held(std::monostate{}, eng);
			(void)const_path_crosses_handle(path, caller, env, eng, symbolizer, true, nullptr, &held, {}, nullptr, given);
			if (held.raw_storage_index() == gave.raw_storage_index() && held.unchecked_payload_bits() == gave.unchecked_payload_bits() &&
			    (unique || const_owns(path, value, caller, env, eng, symbolizer))) { return arm; }
		}
		return 0;
	}

	// Whether key is a conditional or a ?? the path goes through, no index of a step
	inline bool const_path_picks(const expression* path, const expression* key) {
		const expression* const base = const_path_base(path, /*through_calls=*/true);
		const expression_arms pick = arms_of(base);
		return pick && (base == key || const_path_picks(pick.first, key) || const_path_picks(pick.second, key));
	}

	// What the computed keys of a stamped node's path gave, all but `ahead`
	inline std::vector<const_note> const_noted_keys(const ast_node* node, const const_site& site, const const_frame& frame, const expression* ahead = nullptr) {
		std::vector<const_note> result;
		for (const expression* key : const_site_keys(node, site)) {
			const script_value* noted = key == ahead ? nullptr : frame.find(key);
			if (noted && !noted->is_null()) { result.push_back({ frame.depth, key, *noted }); }   // a copy: another call of the path may wait for it too
		}
		return result;
	}

	// The guard of a call its arguments decide (const_site::by_arguments; both backends): behind the last of them, ahead of the call. callee:
	// what a call on an element evaluated ahead of them, null where a name or a path tells it
	inline checked_result<void> const_use_guard(const expression* operand, const script_value* evaluated, const const_frame& frame, const caller_frame_view& caller,
	                                            environment* env, engine* eng, string_symbolizer* symbolizer, const script_value* arguments = nullptr);
	inline checked_result<void> const_arguments_guard(const call_expr* call, const script_value* callee, const script_value* arguments, const const_frame& frame, const caller_frame_view& caller,
	                                                  environment* env, engine* eng, string_symbolizer* symbolizer) {
		if (call->const_check.verdict == const_none) { return const_use_guard(call->callee.get(), callee, frame, caller, env, eng, symbolizer, arguments); }   // a const's operator()
		return const_guard(call, call->const_check, frame, caller, env, eng, symbolizer, const_noted_keys(call, call->const_check, frame), arguments);
	}

	// A computed key of a stamped node's path, once it ran (both backends): the last one's guard judges the node, each element read where the
	// key found it, as a literal key's is
	inline checked_result<void> const_key_guard(const ast_node* node, const expression* key, const script_value& value, bool last, const const_frame& frame,
	                                            const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		const const_site* site = const_site_of(node);
		if (!site) { return {}; }
		std::vector<const_note> given = const_noted_keys(node, *site, frame, key);
		bool value_too = false;
		const expression_arms pick = arms_of(key);
		const bool picks = pick && const_path_picks(const_site_path(node, *site, value_too), key);
		const script_value held = picks ? script_value(const_picked_arm(pick, value, caller, env, eng, symbolizer, given), eng) : value.deref();
		if (!last) {
			frame.note(key, held);
			return {};
		}
		given.push_back({ frame.depth, key, held });
		return const_guard(node, *site, frame, caller, env, eng, symbolizer, given);
	}

	// ---------------------------------------------------------------- operators and conversions through a var

	// A method a const use runs as an operator, a conversion or a key's hash: not an assignment, a compound one or ++/--, which only a store runs
	inline bool const_operator_method_name(std::string_view name) {
		if (const_symbol_name(name)) {
			const bool assigns = name.ends_with('=') && name != "==" && name != "!=" && name != "<=" && name != ">=";
			return name != "++" && name != "--" && !assigns;
		}
		return operator_method_name(name);
	}

	// The use a const operand's parent makes of it when a var on the operand's path leaves its class to the run time (ast_node::const_use):
	// a conversion, a unary operator, a subscript's operator[], a call operator (const_use_arg: its arity), a map key's ordering.
	// const_use_binary marks a binary operator's node instead, whose const_use_arg names its const-rooted operands (1 left, 2 right)
	enum const_use_kind : uint8_t {
		const_use_none, const_use_binary, const_use_to_bool, const_use_to_int, const_use_to_float, const_use_to_char, const_use_to_string,
		const_use_negate, const_use_plus, const_use_complement, const_use_index, const_use_call, const_use_key
	};
	// A callee judged by its path ahead of the call, which need not evaluate it; a subscript's is an operand like any other, judged on its value
	inline bool const_use_ahead(const ast_node* node) { return node->const_use == const_use_call && node->get_type() != node_type::binary_expr; }
	inline uint8_t const_use_of(std::string_view method) {
		if (method == "to_bool") { return const_use_to_bool; }
		if (method == "to_int") { return const_use_to_int; }
		if (method == "to_float") { return const_use_to_float; }
		if (method == "to_char") { return const_use_to_char; }
		if (method == "to_string") { return const_use_to_string; }
		if (method == "-") { return const_use_negate; }
		if (method == "+") { return const_use_plus; }
		if (method == "~") { return const_use_complement; }
		if (method == "[]") { return const_use_index; }
		if (method == "()") { return const_use_call; }
		if (method == "key") { return const_use_key; }
		return const_use_none;
	}
	inline std::string_view const_use_method(uint8_t use) {
		switch (use) {
			case const_use_to_bool: return "to_bool";
			case const_use_to_int: return "to_int";
			case const_use_to_float: return "to_float";
			case const_use_to_char: return "to_char";
			case const_use_to_string: return "to_string";
			case const_use_negate: return "-";
			case const_use_plus: return "+";
			case const_use_complement: return "~";
			case const_use_index: return "[]";
			case const_use_call: return "()";
			default: return {};
		}
	}

	// What a use runs on `on`, an object of `cls`: the script overload the arguments select (with none to read, every overload of the arity),
	// else the C++ binding's overloads of the arity. Refused when the script method certainly writes its receiver, or the binding marks
	// every overload non-const (its one subscript accessor, which serves reads too, aside)
	struct const_use_pick {
		bool runs = false;
		bool refused = false;
		bool host = false;
		size_t line = 0;
		std::string display;
		const function_decl* script = nullptr;
	};
	inline const_use_pick const_use_method_pick(const class_definition& cls, const script_value& on, std::string_view name, const script_value* args, size_t argc,
	                                            engine* eng, string_symbolizer* symbolizer) {
		const_use_pick result;
		const std::optional<uint64_t> found = symbolizer->find(name);
		if (!found) { return result; }
		const uint64_t id = *found;
		result.display = const_method_display(name);
		const class_definition* scripted = nullptr;
		for (const class_definition* c = &cls; c && !scripted; c = c->parent_ptr()) {
			if (c->script_method_overloads().count(id)) { scripted = c; }
		}
		if (scripted) {
			std::vector<const function_decl*> fns;
			if (args || argc == 0) {
				const function_decl* const picked = const_picked_method(cls, id, args, argc);
				if (!picked) { return result; }
				fns.push_back(picked);
			} else {
				for (const auto& f : scripted->script_method_overloads().find(id)->second) {
					if (f && !f->is_static && f->parameters.size() == argc) { fns.push_back(f.get()); }
				}
			}
			if (fns.empty()) { return result; }
			result.runs = true;
			result.script = fns.front();
			function_reads read;
			value_reads held;
			receiver_write_analysis analysis(runtime_call_view(eng, symbolizer, &read, &held), /*dispatch=*/true);
			for (const function_decl* fn : fns) {
				const receiver_write w = analysis.analyze(fn, cls.get_name(), argc, value_standing{ &on, {} });
				if (!w.writes || !w.certain) { return result; }
				if (result.line == 0) {
					result.line = w.line;
					if (fn->conversion_spelling != conversion_none) { result.display = std::string(fn->shown_name()); }
				}
			}
			result.refused = true;
			return result;
		}
		for (const class_definition* c = &cls; c; c = c->parent_ptr()) {
			const auto* host = c->host_overloads(id);
			if (!host) { continue; }
			bool every_non_const = true;
			for (const auto& o : *host) {
				if (!o.takes(argc)) { continue; }
				result.runs = true;
				every_non_const = every_non_const && !o.is_const;
			}
			result.host = true;
			result.refused = result.runs && every_non_const && name != "[]";
			return result;
		}
		return result;
	}

	// A const-rooted operand's root as it is written: its path's name (N::V whole), of an argument's conditional the const arm's, else the
	// conditional that picks one
	inline std::string const_operand_root(const expression* e) {
		while (e) {
			const node_type t = e->get_type();
			if (t == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) { e = static_cast<const member_expr*>(e)->object.get(); }
			else if (const expression_arms pick = arms_of(e)) {
				if (!starts_from_const(pick.first) && !starts_from_const(pick.second)) { return const_spelled(e); }
				e = starts_from_const(pick.first) ? pick.first : pick.second;
			}
			else if (t == node_type::binary_expr) { e = static_cast<const binary_expr*>(e)->left.get(); }
			else if (t == node_type::unary_expr) { e = static_cast<const unary_expr*>(e)->operand.get(); }
			else if (t == node_type::cast_expr) { e = static_cast<const cast_expr*>(e)->operand.get(); }
			else if (t == node_type::call_expr) { e = static_cast<const call_expr*>(e)->callee.get(); }
			else { return const_spelled(e); }
		}
		return {};
	}

	// The refusal a pick names, parked where it is raised (a parallel worker parks in its region's store)
	inline checked_result<void> const_use_refusal(const const_use_pick& pick, const expression* operand, string_symbolizer* symbolizer) {
		const std::string root = const_operand_root(operand);
		const std::string text = pick.host ? const_host_call_text(operand, root, pick.display) : const_call_text(operand, root, pick.display, false, pick.line);
		return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbolizer->park(text));
	}

	// a shared_ptr or weak_ptr: past it the pointee, which no const owns (a borrowed C++ object is judged by what it is anchored to)
	inline bool const_pointer_value(const script_value& v) {
		return v.raw_storage_index() == script_value::TYPEID_WEAK_PTR || v.is_shared_ptr_type() || v.is_weak_ptr_type();
	}

	// The class of the object a value is: an instance's, or a C++ object's (held or borrowed) by its bound name; null for anything else
	inline const class_definition* const_value_class(const script_value& v_in, engine* eng) {
		const script_value& v = v_in.deref();
		const auto* holder = v.raw_storage_index() == script_value::TYPEID_OBJECT && !v.is_null() ? v.peek_object_holder() : nullptr;
		if (!holder) { return nullptr; }
		if (holder->is_instance()) { return holder->unchecked_instance()->get_class_definition(); }
		return engine_access::get_class_definition(eng, std::string(holder->type_name())).get();
	}

	// The bytes of the C++ object a value holds or names (an instance's native object, a held or borrowed one): where its by-value
	// members lie; {null, 0} for anything else
	inline std::pair<const char*, size_t> const_cpp_extent(const script_value& v_in, engine* eng) {
		const script_value& v = v_in.deref();
		const auto* holder = v.raw_storage_index() == script_value::TYPEID_OBJECT && !v.is_null() ? v.peek_object_holder() : nullptr;
		if (!holder) { return { nullptr, 0 }; }
		const class_definition* cls = const_value_class(v, eng);
		const void* object = holder->is_instance() ? holder->unchecked_instance()->cpp_object_pointer()
		                                           : (holder->holds_object() ? holder->object() : holder->bound_object());
		for (const class_definition* c = cls; c && object; c = c->parent_ptr()) {
			if (c->cpp_size() != 0) { return { static_cast<const char*>(object), c->cpp_size() }; }
		}
		return { nullptr, 0 };
	}

	// The object a value is: an instance, a held C++ object or the C++ object a borrowed one names (null: no object)
	inline const void* const_object_identity(const script_value& v_in) {
		const script_value& v = v_in.deref();
		const auto* holder = v.raw_storage_index() == script_value::TYPEID_OBJECT ? v.peek_object_holder() : nullptr;
		if (!holder) { return nullptr; }
		return holder->holds_object() ? holder->object() : holder->bound_object();
	}

	// Every value v's value tree holds (v itself, fields, elements, map values, at any depth), past no handle: the objects an
	// operator[] of a class may hand out of v
	inline void const_value_tree(const script_value& v, engine* eng, std::vector<script_value>& out) {
		std::vector<script_value> work{ v.deref() };
		while (!work.empty()) {
			script_value cur = std::move(work.back());
			work.pop_back();
			if (const_handle_value(cur)) { continue; }
			if (cur.is_array()) {
				auto storage = cur.get_array_storage();
				for (size_t i = 0; storage && i < storage->size(); ++i) { work.push_back(storage->get(i, eng).deref()); }
			} else if (cur.is_map()) {
				for (const auto& entry : cur.as_map()) { work.push_back(entry.second.deref()); }
			} else if (cur.is_object() && !cur.is_null()) {
				if (auto instance = cur.get_class_instance()) { instance->for_each_field([&](uint64_t, script_value& field) { work.push_back(field.deref()); }); }
			}
			out.push_back(std::move(cur));
		}
	}

	// What holds the value a reference names: its array, its map or its object (null: a variable, or none is known)
	inline const void* const_value_owner(const script_value& reference) {
		if (!reference.is_reference()) { return nullptr; }
		const auto* const place = reference.holds_place() ? reference.place_record() : nullptr;
		if (place && place->elem_array) { return place->elem_array; }
		if (place && place->entry_map) { return place->entry_map; }
		if (place && place->instance) { return place->instance; }
		const auto* const holder = place ? place->elem_minted.get() : reference.get_reference_holder();
		if (!holder) { return nullptr; }
		return holder->container ? static_cast<const void*>(holder->container.get()) : holder->container_map ? static_cast<const void*>(holder->container_map.get()) : holder->owner_instance;
	}
	inline const void* const_owner_identity(const script_value& held) {
		if (held.is_array()) { return const_cast<script_value&>(held).get_array_storage().get(); }
		if (held.is_map()) { return &held.as_map(); }
		return held.is_object() && !held.is_null() ? const_cast<script_value&>(held).get_class_instance().get() : nullptr;
	}

	// Whether the value a const-rooted path evaluated to is the const's own: each step the run time can read without running code is
	// read; a computed index takes every element of its container, a class's operator[] every value of its receiver's tree, and a C++
	// property the bytes of its object, a method's or an operator's result every value of its receiver's tree; a handle on the way ends the const. A value
	// that is no object is the const's when what holds it is; nothing is known to hold it: only at the end of fields and subscripts, a method or an
	// operator may hand back a variable of the program's. Asked only on a refusing path. steps: those a conditional's arm is followed by;
	// by_call: takes whether a method or an operator is among them
	inline bool const_owns(const expression* path, const script_value& value, const caller_frame_view& caller, environment* env, engine* eng,
	                       string_symbolizer* symbolizer, std::vector<const expression*> steps, bool* by_call) {
		const void* target = const_object_identity(value);
		const void* owner = target ? nullptr : const_value_owner(value);
		const expression* base = path;
		while (base) {
			const node_type t = base->get_type();
			if (t == node_type::member_expr && !static_cast<const member_expr*>(base)->is_static) {
				steps.push_back(base);
				base = static_cast<const member_expr*>(base)->object.get();
			} else if (t == node_type::binary_expr && static_cast<const binary_expr*>(base)->op.type == token_type::left_bracket) {
				steps.push_back(base);
				base = static_cast<const binary_expr*>(base)->left.get();
			} else if (t == node_type::cast_expr && static_cast<const cast_expr*>(base)->implicit_ref) {
				base = static_cast<const cast_expr*>(base)->operand.get();
			} else if (const expression_arms pick = arms_of(base)) {
				bool handed = false, owned = false;   // beside what a call hands back the other arm is no const; of two names it is one when either is (C++)
				for (const bool of_const : { true, false }) {
					for (const expression* arm : { pick.first, pick.second }) {
						if (owned || (handed && !of_const) || (arm->const_argument != const_none) != of_const) { continue; }
						owned = const_owns(arm, value, caller, env, eng, symbolizer, steps, of_const ? &handed : nullptr);
					}
				}
				if (by_call && handed) { *by_call = true; }
				return owned;
			} else if (const result_method run = method_of_result(base); run.receiver) {
				steps.push_back(base);
				base = run.receiver;
			} else {
				break;
			}
		}
		const script_value* root = const_root_storage(base, caller, env, eng, symbolizer);
		if (!root) { return false; }
		std::vector<script_value> candidates{ root->deref() };
		const auto names_part = [](const expression* step) {
			return step->get_type() == node_type::member_expr || (step->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(step)->op.type == token_type::left_bracket);
		};
		auto index_value = [&](const expression* ix) -> std::optional<script_value> {
			if (ix->get_type() == node_type::literal_expr) { return static_cast<const literal_expr*>(ix)->value; }
			if (ix->get_type() == node_type::identifier_expr) {
				std::optional<checked_result<void>> err;
				const script_value* p = ref_identifier_storage(static_cast<const identifier_expr*>(ix), caller, env, eng, symbolizer, err);
				if (!p || err) { return std::nullopt; }
				return p->deref();
			}
			return std::nullopt;
		};
		bool handed = false;   // by a method or an operator
		for (size_t i = steps.size(); i > 0 && !candidates.empty();) {
			const expression* step = steps[--i];
			std::vector<script_value> next;
			for (const script_value& cur : candidates) {
				if (const_handle_value(cur)) { continue; }
				if (!names_part(step) || (step->get_type() != node_type::member_expr && cur.is_object() && !cur.is_null())) {
					handed = true;
					const_value_tree(cur, eng, next);
				} else if (i == 0 && !target) {
					next.push_back(cur);   // what holds the value
				} else if (step->get_type() == node_type::member_expr) {
					auto* m = static_cast<const member_expr*>(step);
					if (!cur.is_object() || cur.is_null()) { continue; }
					if (const script_value* half = library_pair_half(cur, m->member)) { next.push_back(half->deref()); continue; }
					// a C++ property: a by-value member, at any depth, lies in its object's bytes (a pointer member names memory elsewhere)
					const auto [bytes, size] = const_cpp_extent(cur, eng);
					const char* at = static_cast<const char*>(target);
					if (bytes && at >= bytes && at < bytes + size) { return true; }
					auto instance = const_cast<script_value&>(cur).get_class_instance();
					const uint64_t id = m->member_id != UINT64_MAX ? m->member_id : symbolizer->find(m->member).value_or(UINT64_MAX);
					const script_value* field = instance && id != UINT64_MAX ? instance->find_field_value(id) : nullptr;
					if (field) { next.push_back(field->deref()); }
				} else {
					auto* sub = static_cast<const binary_expr*>(step);
					const std::optional<script_value> key = index_value(sub->right.get());
					if (cur.is_array()) {
						auto storage = const_cast<script_value&>(cur).get_array_storage();
						if (key && key->deref().is_int()) {
							const script_int ix = key->deref().unchecked_as_int();
							if (storage && ix >= 0 && static_cast<size_t>(ix) < storage->size()) { next.push_back(storage->get(static_cast<size_t>(ix), eng).deref()); }
						} else {
							for (size_t k = 0; storage && k < storage->size(); ++k) { next.push_back(storage->get(k, eng).deref()); }
						}
					} else if (cur.is_map()) {
						const auto& map = cur.as_map();
						if (key) {
							if (auto it = map.find(key->deref()); it != map.end()) { next.push_back(it->second.deref()); }
						} else {
							for (const auto& entry : map) { next.push_back(entry.second.deref()); }
						}
					}
				}
			}
			candidates = std::move(next);
		}
		if (by_call && handed) { *by_call = true; }
		for (const script_value& c : candidates) {
			if (!const_handle_value(c) && (target ? const_object_identity(c) == target : owner ? const_owner_identity(c) == owner : !handed)) { return true; }
		}
		return false;
	}

	// The value at the end of a const-rooted path read without running code (a call operator's callee, judged before it is probed)
	inline bool const_operand_value(const expression* operand, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer,
	                                script_value& out) {
		const std::optional<bool> crosses = const_path_crosses_handle(operand, caller, env, eng, symbolizer, /*value_too=*/true, nullptr, &out);
		return crosses && !*crosses;
	}

	// Whether the auto& a used operand's path starts from names a const's own storage; true where it starts from none
	inline bool const_start_owned(const expression* path, const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		const expression* const base = const_path_base(path, /*through_calls=*/true);
		const ast_node* const alias = base && base->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(base)->const_alias : nullptr;
		return !alias || const_alias_const(alias, frame, caller, env, eng, symbolizer);
	}

	// A conversion, a unary operator, a subscript's operator[], a call operator or a key's ordering on an operand ast_node::const_use marks,
	// judged on the operand's value once it is evaluated (a callee const_use_ahead judges, read by its path): the method the use runs on the
	// value's class, then, only when it writes, whether the value is the const's own (KEEP BYTE-PARALLEL: both backends call it)
	// The object a callee names: its own, where its call operator was taken ahead of the arguments
	inline const script_value& const_called_object(const script_value& callee) {
		const script_value& held = callee.deref();
		if (held.raw_storage_index() != script_value::TYPEID_FUNCTION) { return held; }
		const script_function& function = held.unchecked_as_function();
		if (const auto* bound = function.target<bound_method_fn>()) { return bound->this_obj.deref(); }
		const auto* thunk = function.target<script_callable_thunk>();
		return thunk && thunk->payload.kind == script_callable::kind_type::bound_method ? thunk->payload.this_obj()->deref() : held;
	}

	inline checked_result<void> const_use_guard(const expression* operand, const script_value* evaluated, const const_frame& frame, const caller_frame_view& caller,
	                                            environment* env, engine* eng, string_symbolizer* symbolizer, const script_value* arguments) {
		script_value read(std::monostate{}, eng);
		if (!evaluated) {
			if (!const_operand_value(operand, caller, env, eng, symbolizer, read)) { return {}; }
			evaluated = &read;
		}
		const script_value& held = arguments ? const_called_object(*evaluated) : evaluated->deref();
		if (held.raw_storage_index() != script_value::TYPEID_OBJECT || held.is_null() || const_pointer_value(held)) { return {}; }
		const class_definition* found = const_value_class(held, eng);
		if (!found) { return {}; }
		const class_definition& cls = *found;
		const_use_pick pick;
		if (operand->const_use == const_use_key) {
			for (std::string_view name : { std::string_view("<"), std::string_view("<=>"), std::string_view("hash") }) {
				pick = const_use_method_pick(cls, held, name, name == "hash" ? nullptr : &held, name == "hash" ? 0 : 1, eng, symbolizer);
				if (pick.runs) { break; }
			}
		} else {
			const size_t argc = operand->const_use == const_use_call ? operand->const_use_arg : operand->const_use == const_use_index ? 1 : 0;
			pick = const_use_method_pick(cls, held, const_use_method(operand->const_use), arguments, argc, eng, symbolizer);
		}
		if (!pick.runs || !pick.refused) { return {}; }
		if (!const_owns(operand, held, caller, env, eng, symbolizer) || !const_start_owned(operand, frame, caller, env, eng, symbolizer)) { return {}; }
		return const_use_refusal(pick, operand, symbolizer);
	}

	// A script class some operator, conversion or hash() of which writes its receiver or an argument it binds by reference: from then
	// on the backends honor the const use stamps (engine::const_writers_possible_), a class that only reads leaves them asleep
	// (its bases' operators count too: an override it declares may be what makes one write)
	inline void note_class_writers(engine& eng, const class_definition& cls, string_symbolizer* symbolizer) {
		std::vector<const function_decl*> operators;
		for (const auto& [id, overloads] : cls.script_method_overloads()) {
			for (const auto& fn : overloads) { if (fn) { operators.push_back(fn.get()); } }
		}
		note_operand_writers(eng, operators);
		if (engine_access::const_writers_possible(eng)) { return; }
		receiver_write_analysis analysis(runtime_receiver_view(&eng, symbolizer), /*dispatch=*/true);
		std::vector<const class_definition*> levels{ &cls };
		for (size_t at = 0; at < levels.size(); ++at) {
			for (const auto& parent : levels[at]->get_parent_classes()) {
				if (parent && std::find(levels.begin(), levels.end(), parent.get()) == levels.end()) { levels.push_back(parent.get()); }
			}
			for (const auto& [id, overloads] : levels[at]->script_method_overloads()) {
				if (!const_operator_method_name(symbolizer->get_string(id))) { continue; }
				for (const auto& fn : overloads) {
					if (!fn || fn->is_static) { continue; }
					bool writes = analysis.analyze(fn.get(), cls.get_name(), 0).writes;
					for (size_t p = 0; !writes && p < fn->parameters.size(); ++p) {
						const parameter& param = fn->parameters[p];
						if (param.is_reference && !param.is_const && !fn->is_coroutine) {
							writes = ref_write_analysis(operand_writes(eng)).analyze(ref_write_callee{ &fn->parameters, fn->body.get(), {} }, p).writes;
						}
					}
					if (writes) {
						engine_access::note_const_writer(eng);
						return;
					}
				}
			}
		}
	}

	// A binary operator ast_node::const_use marks, once both operands are values: the first step of its dispatch whose operand's class
	// takes it runs, judged on that operand when it is the const's own, and on the other one when a non-const reference parameter binds
	// it and the method writes through it (KEEP BYTE-PARALLEL: both backends call it)
	inline checked_result<void> const_binary_guard(const binary_expr* b, const script_value& left_in, const script_value& right_in, const const_frame& frame,
	                                             const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		const script_value& left = left_in.deref();
		const script_value& right = right_in.deref();
		auto class_of = [eng](const script_value& v) { return const_value_class(v, eng); };
		if (!class_of(left) && !class_of(right)) { return {}; }
		std::array<const_step, 6> steps{};
		const size_t count = const_binary_steps(b->op.type, steps);
		for (size_t i = 0; i < count; ++i) {
			const const_step& step = steps[i];
			const script_value& on = step.right ? right : left;
			const script_value& with = step.right ? left : right;
			const class_definition* cls = class_of(on);
			if (!cls) { continue; }
			if (step.beside_text && !with.is_string() && with.current_type() != script_value_type::jai_utf8_string_type) { continue; }
			if (step.other_class && class_of(with) == cls) { continue; }
			const size_t argc = step.beside_text ? 0 : 1;
			const const_use_pick pick = const_use_method_pick(*cls, on, step.name, argc ? &with : nullptr, argc, eng, symbolizer);
			if (!pick.runs) { continue; }
			const int on_side = step.right ? 1 : 0;
			const expression* on_expr = on_side ? b->right.get() : b->left.get();
			const expression* with_expr = on_side ? b->left.get() : b->right.get();
			const auto owned = [&](const expression* operand, const script_value& held) {
				return !const_pointer_value(held) && const_owns(operand, held, caller, env, eng, symbolizer) && const_start_owned(operand, frame, caller, env, eng, symbolizer);
			};
			if (pick.refused && (b->const_use_arg & (1 << on_side)) && owned(on_expr, on)) {
				return const_use_refusal(pick, on_expr, symbolizer);
			}
			if ((b->const_use_arg & (1 << (1 - on_side))) && argc == 1 && pick.script && !pick.script->parameters.empty()) {
				const parameter& p = pick.script->parameters[0];
				if (p.is_reference && !p.is_const && !pick.script->is_coroutine) {
					const ref_param_write w = ref_write_analysis(operand_writes(*eng)).analyze(ref_write_callee{ &pick.script->parameters, pick.script->body.get(), {} }, 0);
					if (w.writes && owned(with_expr, with)) {
						const std::string text = "'" + pick.display + "' writes through parameter '" + p.name + "' (line " + std::to_string(w.line) + "); '" +
						                         const_operand_root(with_expr) + "' is const";
						return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbolizer->park(text));
					}
				}
			}
			return {};
		}
		return {};
	}

	// ---------------------------------------------------------------- a const given to a T&

	inline checked_result<void> const_conversion_guard(const expression* argument, const script_value& value, const type_info* slot, const const_frame& frame,
	                                                   const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer, bool main_thread);

	// Whether the auto& a const_bound argument starts from names a const's own storage; of a conditional, whether one of its stamped arms starts from a const
	inline bool const_argument_owned(const expression* argument, const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer) {
		if (argument->const_argument != const_bound) { return argument->const_argument != const_none; }
		const expression* const base = const_path_base(argument, /*through_calls=*/true);
		if (const expression_arms pick = arms_of(base)) {
			return const_argument_owned(pick.first, frame, caller, env, eng, symbolizer) || const_argument_owned(pick.second, frame, caller, env, eng, symbolizer);
		}
		const ast_node* const alias = base && base->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(base)->const_alias : base;   // null in a copy that left the auto& out; ns::p: itself
		return alias && const_alias_const(alias, frame, caller, env, eng, symbolizer);
	}

	// A T& parameter over an argument that starts from a const (ast_node::const_argument), asked where it is bound, by the callee the call
	// runs (cls_name: the class whose code it is): one that only reads takes the const. Through a var only a certain write, or the
	// reference handed back, is refused, and only of the const's own storage: a P& over a handle names the handle's object (KEEP
	// BYTE-PARALLEL: both backends call it). frame, caller, env: the caller's. main_thread: a worker keeps no verdict
	inline checked_result<void> const_argument_guard(const expression* argument, const script_value& value, const ref_write_callee& callee, std::string_view cls_name, size_t i,
	                                                 const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer, bool main_thread) {
		using storage = receiver_write_analysis::storage;
		if (argument->const_argument == const_none || i >= callee.params->size()) { return {}; }
		const parameter& p = (*callee.params)[i];
		if (!p.is_reference || p.is_const) { return const_conversion_guard(argument, value, p.type.get(), frame, caller, env, eng, symbolizer, main_thread); }
		const bool lists = callee.initializers && !callee.initializers->empty();   // that proof does not look at a constructor's list
		const script_value& held = value.deref();
		const bool handle = const_pointer_value(held);
		if (handle ? !const_handle_type(held.type_info_raw()) : const_handle_value(held)) { return {}; }   // a C++ object held by pointer
		const class_definition* cls = handle ? nullptr : const_value_class(held, eng);
		const type_info untyped(held.is_map() ? script_value_type::jai_map_type : held.is_array() ? script_value_type::jai_array_type : script_value_type::jai_any_type);   // a var's container
		storage part = cls ? storage{ nullptr, cls->get_name(), true, false } : storage::of(held.type_info_raw());
		const void* const type = cls ? static_cast<const void*>(cls) : part.known ? static_cast<const void*>(part.type) : reinterpret_cast<const void*>(static_cast<uintptr_t>(held.raw_storage_index()) + 1);
		if (!part.known) { part = storage::of(const_referent(p.type.get())); }
		if (!part.known) { part = storage::of(&untyped); }
		part.stands.of = &held;
		const uint64_t epoch = engine_access::definition_epoch(*eng) + engine_access::class_definition_epoch(*eng) + symbolizer->program_epoch();
		function_reads read;   // what a variable holds may change: a verdict that read one is not kept
		value_reads slots;
		const auto asked = [&] {
			slots.clear();
			const receiver_view view = runtime_call_view(eng, symbolizer, &read, &slots);
			const receiver_write w = receiver_write_analysis(view).analyze_argument(callee, cls_name, i, part, /*on_part=*/false);
			return w.certain || lists || ref_write_analysis(view.functions).analyze(ref_write_callee{ callee.params, callee.body, {} }, i).writes ? w : receiver_write{};
		};
		receiver_write w;
		uint8_t writes = p.const_writes;
		if (p.const_epoch != epoch || p.const_type != type || !const_held_stands(p.const_held, held, eng, symbolizer)) {
			w = asked();
			writes = !w.writes ? 0 : w.certain || w.handed_back ? 2 : 1;
			if (main_thread && read.empty()) { p.const_writes = writes; p.const_epoch = epoch; p.const_type = type; p.const_held = slots; }
		}
		const bool through_var = argument->const_argument != const_raises;
		if (writes == 0 || (through_var && writes == 1)) { return {}; }
		if (argument->const_argument == const_unresolved && !const_root_marked(argument, caller, env, eng, symbolizer)) { return {}; }
		if (!const_argument_owned(argument, frame, caller, env, eng, symbolizer)) { return {}; }
		if (through_var || cls) {
			const std::optional<bool> crosses = const_path_crosses_handle(argument, caller, env, eng, symbolizer, /*value_too=*/cls != nullptr);
			if (crosses ? *crosses : !const_owns(argument, value, caller, env, eng, symbolizer)) { return {}; }
		}
		if (!w.writes) { w = asked(); }
		return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}",
		                            symbolizer->park(const_argument_text(argument, const_operand_root(argument), p.name, callee.name, w.line)));
	}

	// A reflected call's const arguments, judged by the function it picked: its parameters are arguments first.. of the call that was written
	JAI_NOINLINE inline checked_result<void> const_reflected_arguments(const std::vector<expression_ptr>* written, size_t first, const std::vector<script_value>& args,
		const script_defined_function& fn, const class_definition* cls, const function_decl* ctor, const const_frame& frame, const caller_frame_view& caller,
		environment* env, engine* eng, string_symbolizer* symbols, bool main_thread) {
		if (!written || written->size() != first + args.size() || !arity_accepts(fn.parameters(), args.size())) { return {}; }   // a wrong count is the call's own error
		const ref_write_callee callee{ &fn.parameters(), fn.body.get(), fn.name, nullptr, false, {}, ctor ? &ctor->initializers : nullptr };
		for (size_t i = 0; i < args.size() && i < fn.parameters().size(); ++i) {
			const expression* arg = (*written)[first + i].get();
			if (arg && arg->const_argument != const_none) {
				JAISCRIPT_TRY(const_argument_guard(arg, args[i], callee, cls ? std::string_view(cls->get_name()) : std::string_view(), i,
				                                  frame, caller, env, eng, symbols, main_thread));
			}
		}
		return {};
	}

	// Whether the place a C++ T& stores back through is a const's own; its body does what it does, so no walk is asked (KEEP BYTE-PARALLEL: both
	// backends call it)
	JAI_NOINLINE inline bool const_place(const expression* written, const script_value& place, const const_frame& frame, const caller_frame_view& caller, environment* env, engine* eng,
	                                     string_symbolizer* symbolizer) {
		if (written->const_argument == const_none || (written->const_argument == const_unresolved && !const_root_marked(written, caller, env, eng, symbolizer)) ||
		    !const_argument_owned(written, frame, caller, env, eng, symbolizer)) { return false; }
		if (written->const_argument == const_raises) { return true; }
		const std::optional<bool> crosses = const_path_crosses_handle(written, caller, env, eng, symbolizer);
		return crosses ? !*crosses : const_owns(written, place, caller, env, eng, symbolizer);
	}
	inline checked_result<void> const_place_refusal(const expression* written, std::string_view callee, string_symbolizer* symbolizer) {
		return checked_result<void>(make_error_code(runtime_error_code::type_mismatch), "{0}", symbolizer->park(const_argument_text(written, const_operand_root(written), {}, callee, 0)));
	}

	// The operand's place at a T& a C++ operator stores back through. What names none is stored nowhere, as a host call's temporary is
	inline checked_result<void> bind_host_operand(script_value& operand, const argument_capture_storage& held, std::string_view name, const const_frame& frame, const caller_frame_view& caller,
	                                              environment* env, engine* eng, string_symbolizer* symbolizer) {
		if (!held.lvalue.is_reference()) { return {}; }
		operand = held.lvalue;
		return const_place(held.operand, operand, frame, caller, env, eng, symbolizer) ? const_place_refusal(held.operand, name, symbolizer) : checked_result<void>{};
	}

	// The right operand of a registered operator, held with its place, for the function the table picked
	JAI_NOINLINE inline checked_result<void> bind_table_operand(script_value& operand, const script_value& taker, std::string_view name, const const_frame& frame, const caller_frame_view& caller,
	                                                           environment* env, engine* eng, string_symbolizer* symbolizer) {
		const script_value source = std::move(operand);
		operand = source.deref();
		const auto* const writes = taker.as_function().target<host_writeback_function>();
		return writes && (writes->mask & 2) ? bind_host_operand(operand, *deferred_argument(source)->argument_source, name, frame, caller, env, eng, symbolizer) : checked_result<void>{};
	}

	// An operand held with its place (hold_operand) as the call of self's operator that takes it binds an argument: the place for a T&, after the call's
	// refusals of a temporary and a const, else its value. main_thread: a worker keeps no verdict
	JAI_NOINLINE inline checked_result<void> bind_operand(script_value& operand, const script_value& self, uint64_t name_id, const const_frame& frame, const caller_frame_view& caller,
	                                                     environment* env, engine* eng, string_symbolizer* symbolizer, bool main_thread) {
		const class_definition* const def = worker_operand_class(self);
		const script_value* const method = def ? def->method_ptr(name_id) : nullptr;
		if (def && !method) { return {}; }   // a registered operator's, which binds it on its own
		script_value source = std::move(operand);
		const argument_capture_storage& held = *deferred_argument(source)->argument_source;
		operand = held.lent ? std::move(source.deref()) : script_value(source.deref());
		if (!def) { return {}; }
		const auto picked = def->resolve_method_overload_shared(name_id, &operand, 1);
		const function_decl* const fn = picked && picked.value() ? picked.value()->get() : nullptr;
		if (!fn) {
			const auto* const host = method->is_function() ? method->as_function().target<class_definition::cpp_method_dispatch>() : nullptr;
			return host && host->writes_operand(operand) ? bind_host_operand(operand, held, symbolizer->get_string(name_id), frame, caller, env, eng, symbolizer) : checked_result<void>{};
		}
		if (fn->parameters.empty() || !fn->parameters[0].is_reference) { return {}; }
		const bool place = held.lvalue.is_reference();
		if (place) { operand = held.lvalue; }
		if (fn->parameters[0].is_const) { return {}; }
		if (place) {
			return const_argument_guard(held.operand, operand, callee_of(*fn), def->get_name(), 0, frame, caller, env, eng, symbolizer, main_thread);
		}
		if (operand.is_shared_ptr_type() && referenced_class(fn->parameters[0].type.get())) { return {}; }   // its object is a place, as *make_shared<T>() is
		if (!ref_parameter_takes_temporary(*eng, fn->parameters, fn->body.get(), 0, main_thread)) { return non_lvalue_argument_error(fn->parameters[0], fn->name, symbolizer); }
		return {};
	}

	// The same argument at a parameter by value or const T& of a class it converts into: the constructor the conversion picks takes the const itself by its T&
	inline checked_result<void> const_conversion_guard(const expression* argument, const script_value& value, const type_info* slot, const const_frame& frame,
	                                                   const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbolizer, bool main_thread) {
		slot = const_referent(slot);
		const script_value& held = value.deref();
		if (!slot || !slot->converts_places || held.is_null()) { return {}; }
		const class_definition* const from = const_value_class(held, eng);
		const auto to = !from || !from->is_subtype_of(slot->type_name) ? engine_access::get_class_definition(eng, slot->type_name) : nullptr;
		if (!to || !to->is_script_class()) { return {}; }
		const auto picked = score_declarations(static_cast<const script_class_definition&>(*to).get_constructor_asts(), &held, 1, eng);
		const function_decl* const maker = picked.best ? picked.best->get() : nullptr;
		if (!maker || maker->is_explicit || maker->parameters.size() != 1 || !maker->parameters[0].is_reference || maker->parameters[0].is_const) { return {}; }
		return const_argument_guard(argument, value, callee_of(*maker), slot->type_name, 0, frame, caller, env, eng, symbolizer, main_thread);
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_CONST_RULES_HPP__
