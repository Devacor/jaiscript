#pragma once

#ifndef __JAISCRIPT_DETAIL_REDECLARATION_HPP__
#define __JAISCRIPT_DETAIL_REDECLARATION_HPP__

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/body_walker.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <jaiscript/core/checked_result.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/value.hpp>
#include <algorithm>
#include <string>

namespace jai::detail {

// The same unit running a program-scope declaration again (a module an import re-runs after a touch, the host's execute_file of
// the same file, a re-run string, a top-level include run again): a declaration written without an
// initializer keeps the value its variable holds (only a declaration that assigns resets it), unless its declared type changed,
// which resets it to the new type's default, as a class field whose declared type changes on hot reload does. Both backends ask
// here, before the declaration's default is evaluated.
inline bool redeclaration_keeps_value(const variable_decl& decl, const script_value& existing) {
	if (!decl.default_initialized) { return false; }
	if (!decl.type) { return true; }
	const script_value& held = existing.is_reference() ? existing.deref() : existing;
	const type_info* tag = held.get_type_info().get();
	return tag && tag->id == decl.type->id;
}

// A retype (call arguments): a program variable or a field declared again with a type that answers
// transient_read_marker's questions otherwise (a number that becomes a class with an operator[], a typed value that becomes a var).
// A running frame whose own code took an ordering decision on the old answers (body_relies), on any run or in a suspended coroutine,
// refuses the declaration (retype_refusal); otherwise it applies and the vm compiles what trusted the old type again. The old declared
// type a declaration retypes (null: none, a var's, a reference's, which carry no fact), from the cell it writes in place
// The value a program variable's cell holds under its declaration: the cell, or what its cell box holds (an escape-marked declaration
// boxes from the start, a reference bound to the variable boxes it then); null for any other reference
inline const script_value* declared_cell_value(const script_value* cell) {
	if (!cell || !cell->is_reference()) { return cell; }
	const auto* holder = cell->get_reference_holder();
	return holder && holder->plain_cell() ? holder->cell() : nullptr;
}

// Code reads a method call's receiver through a class value or a handle by its declared type (vm_compiler::receiver_route_of): declared
// again, the name leads elsewhere unless its type is the same
inline bool leads_to_fields(const type_info* t) { return t && (t->base_type == script_value_type::jai_object_type || t->base_type == script_value_type::jai_shared_ptr_type); }
inline bool answers_alike(const type_info* before, const type_info* after) {
	return transient_read_marker::answers_alike(before, after) && (!leads_to_fields(before) || (after && after->equals(*before)));
}

inline const type_info* retyped_from(const script_value* cell, const type_info* after) {
	cell = declared_cell_value(cell);
	if (!cell) { return nullptr; }
	const type_info* before = cell->type_info_raw();
	if (!before || before->base_type == script_value_type::jai_any_type || before->dynamic_slot) { return nullptr; }
	if (after && after->base_type == script_value_type::jai_any_type) { after = nullptr; }
	return answers_alike(before, after) ? nullptr : before;
}

// A field's: its declared type before and in the new declaration (null: a var or a removed field), and whether the new class gives it a
// user accessor (a bare read then runs it)
inline bool field_retyped(const type_info* before, const type_info* after, bool accessor_added) {
	if (!before || before->base_type == script_value_type::jai_any_type) { return false; }
	if (after && after->base_type == script_value_type::jai_any_type) { after = nullptr; }
	return accessor_added || !answers_alike(before, after);
}

// The type a field's declaration gives it (null: var, auto)
inline const type_info* field_after(const variable_decl& decl) { return decl.auto_spelled ? nullptr : decl.type.get(); }

// The type a program-scope declaration gives its variable (null: var): an auto one's is its value's
inline const type_info* declared_after(const variable_decl& decl, const script_value& value) {
	if (decl.auto_spelled) { return value.is_reference() ? nullptr : value.type_info_raw(); }
	const type_info* t = decl.type.get();
	return t && t->is_reference() ? t->element_type().get() : t;
}

// Every ordering decision transient_read_marker takes over a root's own code, in order: a call's or a new's capture stamps, whether a
// call takes its receiver, whether an operator's right operand, a literal's later element or an assignment's target runs user code
inline void decision_signature(const statement_ptr& root, std::vector<uint8_t>& out) {
	using marker = transient_read_marker;
	std::vector<uint8_t> captures;
	body_walker walker;
	walker.symbolizer = nullptr;
	walker.on_expression = [&](expression* e) {
		switch (e->get_type()) {
		case node_type::call_expr:
		case node_type::new_expr: {
			const auto& args = e->get_type() == node_type::call_expr ? static_cast<call_expr*>(e)->arguments : static_cast<new_expr*>(e)->arguments;
			marker::stamp_arg_captures(args, captures);
			out.insert(out.end(), captures.begin(), captures.end());
			out.push_back(e->get_type() == node_type::call_expr && marker::takes_receiver(static_cast<call_expr*>(e)) ? 0xFE : 0xFF);
			break;
		}
		case node_type::binary_expr: out.push_back(marker::callout_free<true>(static_cast<binary_expr*>(e)->right.get())); break;
		case node_type::assignment_expr: out.push_back(marker::callout_free<true>(static_cast<assignment_expr*>(e)->target.get())); break;
		case node_type::array_literal_expr: {
			const auto& elements = static_cast<array_literal_expr*>(e)->elements;
			for (size_t k = 1; k < elements.size(); ++k) { out.push_back(marker::callout_free<true>(elements[k].get())); }
			break;
		}
		case node_type::map_literal_expr: {
			const auto& entries = static_cast<map_literal_expr*>(e)->entries;
			for (size_t k = 0; k < entries.size(); ++k) {
				if (k > 0) { out.push_back(marker::callout_free<true>(entries[k].first.get())); }
				out.push_back(marker::callout_free<true>(entries[k].second.get()));
			}
			break;
		}
		default: break;
		}
	};
	walker.stmt(root);
}

// The root's own code (never a nested function's or lambda's, which run as frames of their own) took a decision that the name's retype
// from `before` to `after` changes. Every name reads as the checker typed it (declared_fact, which no compile clears), so each backend
// answers alike
// An operation whose meaning rests on the kind of the enum `kind` names (| & ^ ~ on its values; the checker's enum_kind)
inline bool rests_on_kind(const expression* e, const type_info* kind) {
	switch (e->get_type()) {
	case node_type::binary_expr: return static_cast<const binary_expr*>(e)->enum_kind == kind;
	case node_type::unary_expr: return static_cast<const unary_expr*>(e)->enum_kind == kind;
	case node_type::assignment_expr: return static_cast<const assignment_expr*>(e)->enum_kind == kind;
	default: return false;
	}
}

// | & ^ ~ or a compound of them the checker typed without an enum (enum_kind null): the code was checked before the enum's declaration
// ran (a module a run-time import or execute_file declares it in), so an operand that spells the enum's value (E.v, E::v, a name the code
// declares E) is what rests on its kind
inline std::string_view last_name(std::string_view written) {
	const size_t cut = written.rfind(':');
	return cut == std::string_view::npos ? written : written.substr(cut + 1);
}

inline bool spells_enum_type(const type_info* t, std::string_view name) { return t && last_name(t->type_name) == name; }

inline bool spells_enum_value(const expression* e, std::string_view name, const std::vector<std::string_view>& declared) {
	if (!e) { return false; }
	switch (e->get_type()) {
	case node_type::member_expr: {
		const expression* o = static_cast<const member_expr*>(e)->object.get();
		if (!o) { return false; }
		if (o->get_type() == node_type::identifier_expr) { return static_cast<const identifier_expr*>(o)->name == name; }
		return o->get_type() == node_type::member_expr && static_cast<const member_expr*>(o)->is_static && static_cast<const member_expr*>(o)->member == name;
	}
	case node_type::identifier_expr: return std::find(declared.begin(), declared.end(), static_cast<const identifier_expr*>(e)->name) != declared.end();
	default: return false;
	}
}

inline bool unstamped_kind_operation(const expression* e, std::string_view name, const std::vector<std::string_view>& declared) {
	switch (e->get_type()) {
	case node_type::binary_expr: {
		const auto* b = static_cast<const binary_expr*>(e);
		const token_type op = b->op.type;
		return !b->enum_kind && (op == token_type::pipe || op == token_type::ampersand || op == token_type::caret) &&
		       (spells_enum_value(b->left.get(), name, declared) || spells_enum_value(b->right.get(), name, declared));
	}
	case node_type::unary_expr: {
		const auto* u = static_cast<const unary_expr*>(e);
		return !u->enum_kind && u->op.type == token_type::tilde && spells_enum_value(u->operand.get(), name, declared);
	}
	case node_type::assignment_expr: {
		const auto* a = static_cast<const assignment_expr*>(e);
		const token_type op = a->op.type;
		return !a->enum_kind && (op == token_type::pipe_equal || op == token_type::ampersand_equal || op == token_type::caret_equal) &&
		       (spells_enum_value(a->target.get(), name, declared) || spells_enum_value(a->value.get(), name, declared));
	}
	default: return false;
	}
}

// A callable's parameters of an object type, by name: a running frame's, which the walk of its body reads with it
using declared_parameters = std::vector<std::pair<std::string_view, const type_info*>>;

inline declared_parameters object_parameters(const std::vector<parameter>& a_parameters) {
	declared_parameters result;
	for (const parameter& p : a_parameters) {
		if (p.type && p.type->base_type == script_value_type::jai_object_type) { result.emplace_back(p.name, p.type.get()); }
	}
	return result;
}

inline bool code_relies(const std::vector<statement_ptr>& roots, uint64_t id, uint8_t origin, const type_info* before, const type_info* after,
                        const declared_parameters* parameters = nullptr) {
	if (origin == name_binding::origin_enum) {   // an enum declared again as the other kind: the root's own code rests on its kind (before)
		const std::string_view name = last_name(before->type_name);
		bool relies = false;
		std::vector<std::string_view> declared;
		if (parameters) {
			for (const auto& [named, type] : *parameters) { if (spells_enum_type(type, name)) { declared.push_back(named); } }
		}
		std::vector<const expression*> unstamped;
		body_walker kinds;
		kinds.symbolizer = nullptr;
		kinds.on_variable = [&](const variable_decl& d) { if (spells_enum_type(d.type.get(), name)) { declared.push_back(d.name); } };
		kinds.on_expression = [&](expression* e) {
			relies = relies || rests_on_kind(e, before);
			const node_type t = e->get_type();
			if (!relies && (t == node_type::binary_expr || t == node_type::unary_expr || t == node_type::assignment_expr)) { unstamped.push_back(e); }
		};
		for (const auto& r : roots) { kinds.stmt(r); }
		for (const expression* e : unstamped) { relies = relies || unstamped_kind_operation(e, name, declared); }
		return relies;
	}
	std::vector<std::pair<identifier_expr*, const type_info*>> stamped;
	body_walker walker;
	walker.symbolizer = nullptr;
	walker.on_identifier = [&](identifier_expr* e) { if (e->binding.declared_origin) { stamped.emplace_back(e, e->binding.declared_value); } };
	for (const auto& r : roots) { walker.stmt(r); }
	auto rests_on_name = [&](const identifier_expr* e) { return e->binding.fact_symbol(e->symbol_id) == id && e->binding.declared_origin == origin; };
	bool named = false;
	for (auto& [e, held] : stamped) { named = named || rests_on_name(e); }
	if (!named) { return false; }
	auto signature = [&](const type_info* as) {
		for (auto& [e, held] : stamped) {
			e->binding.declared_value = rests_on_name(e) ? transient_read_marker::declared_below(as, e->binding.declared_depth) : e->binding.declared_fact;
		}
		std::vector<uint8_t> out;
		for (const auto& r : roots) { decision_signature(r, out); }
		return out;
	};
	const bool differs = signature(before) != signature(after);
	for (auto& [e, held] : stamped) { e->binding.declared_value = held; }
	return differs;
}

inline bool body_relies(const block_stmt* body, uint64_t id, uint8_t origin, const type_info* before, const type_info* after,
                        const declared_parameters* parameters = nullptr) {
	return body && code_relies(std::vector<statement_ptr>(body->declarations.begin(), body->declarations.end()), id, origin, before, after, parameters);
}

inline bool program_relies(const std::vector<declaration_ptr>& program, uint64_t id, uint8_t origin, const type_info* before, const type_info* after) {
	return code_relies(std::vector<statement_ptr>(program.begin(), program.end()), id, origin, before, after);
}

// The verdict of each write or binding site a root's own code holds (never a nested function's or lambda's) and the const use each of its
// nodes is stamped with, in walk order: what a re-run that changes a name's const-ness compares before and after the loaded units are
// judged again (engine::change_const)
using const_verdicts = std::vector<std::pair<const ast_node*, uint16_t>>;
inline uint16_t node_const_verdict(const ast_node* node) {
	const const_site* site = const_site_at(node);
	return static_cast<uint16_t>((site && site->verdict != const_bound ? site->verdict : const_none) | node->const_argument << 4 | node->const_use << 8);   // a const_bound's writes have their own
}
inline void collect_const_verdicts(const std::vector<declaration_ptr>& roots, const_verdicts& out) {
	body_walker walker;
	walker.symbolizer = nullptr;
	auto take = [&](const ast_node* node) { out.emplace_back(node, node_const_verdict(node)); };
	walker.on_expression = [&](expression* e) { take(e); };
	walker.on_statement = [&](statement* s) { take(s); };
	for (const auto& r : roots) { walker.stmt(r); }
}
// (a use's stamp counts once some class can write: until then no running code judges one)
inline bool const_verdicts_moved(const const_verdicts& held, bool uses_judged) {
	return std::any_of(held.begin(), held.end(), [&](const auto& h) { return ((node_const_verdict(h.first) ^ h.second) & (uses_judged ? 0xffff : 0xff)) != 0; });
}

inline checked_result<void> const_change_refusal(string_symbolizer& symbols, std::string_view shown, std::string_view running) {
	const std::string text = "Cannot change whether '" + std::string(shown) + "' is const while '" + std::string(running) + "' runs";
	return checked_result<void>(make_error_code(runtime_error_code::invalid_operation), "{0}", symbols.intern(text));
}

inline checked_result<void> retype_refusal(string_symbolizer& symbols, std::string_view shown, const std::string& before, const std::string& after, std::string_view running) {
	const std::string text = "Cannot retype '" + std::string(shown) + "' from " + before + " to " + after + " while '" + std::string(running) + "' runs";
	return checked_result<void>(make_error_code(runtime_error_code::invalid_operation), "{0}", symbols.intern(text));
}
}

#endif
