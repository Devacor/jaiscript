#pragma once

#ifndef __JAISCRIPT_DETAIL_MATH_COMPONENT_STORE_HPP__
#define __JAISCRIPT_DETAIL_MATH_COMPONENT_STORE_HPP__

// `base.x = v` on a math value, shared VERBATIM by both backends: a math value is
// a value, so the store lands in the storage the base NAMES, never in the evaluated copy. The base resolves by
// shape: an evaluated reference (a subscript read, a ref alias, a member over an evaluated base:
// transient_read_marker::stamp_place_read) writes through; an identifier is its variable's
// cell (the backend's own ladder: slot, member scope, environment); a pure lvalue path (members and literal or
// identifier subscripts over an identifier or this) binds through the ref-lvalue kernel exactly like `f(obj.pos)`
// binds a reference parameter - pure resolution, so nothing the base names runs twice; anything else is a
// temporary, which C++ rejects ([expr.ass]: assignment to a member of a class prvalue).

#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/math_values.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/static_store.hpp>
#include <jaiscript/detail/structural_equality.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <algorithm>
#include <vector>

namespace jai::detail::math {

	// An arithmetic or compound assignment token as its operator row (only + - * / % and their compounds reach here)
	inline bop bop_of(token_type t) noexcept {
		switch (t) {
			case token_type::minus: case token_type::minus_equal: return bop::sub;
			case token_type::star: case token_type::star_equal: return bop::mul;
			case token_type::slash: case token_type::slash_equal: return bop::div;
			case token_type::percent: case token_type::percent_equal: return bop::mod;
			default: return bop::add;
		}
	}

	struct component_target {
		script_value pin;                 // the reference pinning the storage (null for an identifier's cell)
		script_value* storage = nullptr;  // the math value the store writes (null = a temporary)

		explicit component_target(engine* eng) : pin(std::monostate{}, eng) {}
		// Scratch-backed pins (a typed element, a PROPERTY reference) write the updated scratch back
		void commit() {
			if (auto* sr = pin.scratch_ref_holder()) { sr->commit_scratch(); }
		}
	};

	inline script_value* final_referent(script_value& v) {
		script_value* p = &v.deref();
		while (p->is_reference()) { p = &p->deref(); }
		return p;
	}

	// base: the evaluated base as the store site holds it (a reference for subscript reads and aliases);
	// ident_cell: the backend's identifier ladder (returns the variable's storage or null)
	template <typename IdentCell>
	inline component_target resolve_component_target(script_value& base, const expression* base_expr, IdentCell&& ident_cell,
	                                                 const caller_frame_view& caller, environment* caller_env,
	                                                 engine* eng, string_symbolizer* symbolizer) {
		component_target t(eng);
		if (base.is_reference()) {
			t.pin = base;
			t.storage = final_referent(t.pin);
		} else if (base_expr && base_expr->get_type() == node_type::identifier_expr) {
			if (script_value* cell = ident_cell(static_cast<const identifier_expr*>(base_expr))) {
				if (cell->scratch_ref_holder()) {   // an alias of a typed element or a property: the store lands in its scratch, then commits
					t.pin = *cell;
					t.storage = final_referent(t.pin);
				} else {
					t.storage = &cell->deref();
				}
			}
		} else if (base_expr && is_ref_bindable_lvalue(base_expr)) {
			auto resolved = resolve_ref_lvalue(base_expr, caller, caller_env, eng, symbolizer, class_definition::k_user_getter);
			if (resolved && resolved.value().is_reference()) {
				t.pin = std::move(resolved.value());
				t.storage = final_referent(t.pin);
			}
		}
		if (t.storage && !is_kind(t.storage->raw_storage_index())) { t.storage = nullptr; }
		return t;
	}

	// A static base (`C::s.x = 1`, `ns::v.x = 1`): the namespace scope's cell or the class's static field, by the ladder
	// and texts the whole-value stores take
	inline checked_result<script_value*> static_component_cell(const member_expr* m, engine& eng, const environment& env,
	                                                           string_symbolizer& symbols, const class_definition* access_context) {
		if (auto ns = resolve_namespace_store(eng, m, symbols)) {
			if (ns->missing) {
				return checked_result<script_value*>(namespace_member_missing(env, m, symbols));
			}
			if (!ns->cell) {
				return checked_result<script_value*>(make_error_code(runtime_error_code::type_mismatch), "Cannot assign to '{0}': it is read-only", m->member_id);
			}
			return ns->cell;
		}
		auto cls = resolve_static_store_class(m, env, symbols, access_context);
		if (!cls) {
			return cls.error_value();
		}
		script_value* cell = cls.value()->get_static_field_ptr(m->member_id);
		if (!cell) {
			return checked_result<script_value*>(make_error_code(runtime_error_code::undefined_variable),
				"Cannot assign to static member: field '{0}' not found", m->member_id);
		}
		return cell;
	}

	// `'v.xy' is a new vec2`: what the letters `m` read of a vector of kind k are, for the errors that ask for storage there
	inline std::string letters_read_text(vk k, const member_expr* m) {
		return "'" + target_spelling(m) + "' is a new " + (kind_name(letters_of(k, m->member).kind) + std::string_view("math::").size());
	}
	// `v.xy = ..` would be lost: the text names the components to assign, by the letters written
	JAI_NOINLINE inline std::string letters_store_text(vk k, const member_expr* m) {
		const std::string_view word = m->member;
		std::string letters;   // each once
		for (const char c : word) { if (letters.find(c) == std::string::npos) { letters += c; } }
		std::string stem = target_spelling(m);
		stem.resize(stem.size() - word.size());
		std::string text = letters_read_text(k, m) + " and cannot be written: assign ";
		for (size_t i = 0; i < letters.size(); ++i) { text += (i == 0 ? "" : i + 1 < letters.size() ? ", " : " and ") + stem + letters[i]; }
		return text;
	}

	// The whole store: the component named, the target resolved, the value narrowed into place. Returns the stored
	// component (the value a consumed assignment expression yields)
	template <typename IdentCell, typename StaticCell>
	inline checked_result<script_value> assign_component(script_value& base, const member_expr* member, const script_value& value,
	                                                     IdentCell&& ident_cell, StaticCell&& static_cell, const caller_frame_view& caller,
	                                                     environment* caller_env, engine* eng, string_symbolizer* symbolizer) {
		const vk k = base.deref().unchecked_vec_kind();
		const int c = component_of(k, member->member);
		if (c < 0 && letters_of(k, member->member).kind == vk::jai_invalid_type) {
			return checked_result<script_value>(make_error_code(runtime_error_code::member_not_found), no_member_text(k, member->member), member->member_id);
		}
		const expression* base_expr = member->object.get();
		component_target t(eng);
		if (!base.is_reference() && base_expr->get_type() == node_type::member_expr && static_cast<const member_expr*>(base_expr)->is_static) {
			auto cell = static_cell(static_cast<const member_expr*>(base_expr));
			if (!cell) {
				return cell.error_value();
			}
			t.storage = final_referent(*cell.value());
			if (!is_kind(t.storage->raw_storage_index())) { t.storage = nullptr; }
		} else {
			t = resolve_component_target(base, base_expr, ident_cell, caller, caller_env, eng, symbolizer);
		}
		if (!t.storage || (c < 0 && symbolizer->frozen())) {   // a parallel worker interns no text
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_assignment_target), temporary_member_text);
		}
		if (c < 0) {
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_assignment_target), "{0}", symbolizer->intern(letters_store_text(k, member)));
		}
		const script_value& rhs = value.deref();
		auto stored = rhs.raw_storage_index() == script_value::TYPEID_CPP_BOUND
			? store_component(*t.storage, c, rhs.bound_decoded_temp(), eng)
			: store_component(*t.storage, c, rhs, eng);
		if (stored) { t.commit(); }
		return stored;
	}

	// `v.x` where a reference binds (a component is an lvalue, as in C++): a COMPONENT reference over
	// the storage the vector lives in. The base binds as a reference base does - a bare identifier's variable (share turns
	// its storage into a reference: the backend's cell), a static's cell, the pure lvalue path (a field, an element, a C++
	// property). A non-reference when the expression is no component of a math value.
	template <typename Share>
	inline checked_result<script_value> component_reference(const expression* e, const caller_frame_view& caller, environment* caller_env,
	                                                        const class_definition* access, engine* eng, string_symbolizer* symbolizer,
	                                                        Share&& share) {
		script_value none(std::monostate{}, eng);
		if (!e || e->get_type() != node_type::member_expr || symbolizer->frozen()) {
			return none;
		}
		const auto* m = static_cast<const member_expr*>(e);
		const expression* base_expr = m->object.get();
		if (!base_expr || m->is_static || m->null_safe || !any_component_name(m->member)) {
			return none;
		}
		script_value base(std::monostate{}, eng);
		if (base_expr->get_type() == node_type::identifier_expr) {
			std::optional<checked_result<void>> access_error;
			class_instance* field_owner = nullptr;
			const auto* ident = static_cast<const identifier_expr*>(base_expr);
			const script_value* storage = ref_identifier_storage(ident, caller, caller_env, eng, symbolizer, access_error, &field_owner);
			if (access_error) {
				return access_error->error_value();
			}
			if (!storage) {
				return none;
			}
			auto field = field_owner ? bare_field_reference(field_owner, ident->symbol_id, *storage, eng) : std::nullopt;
			base = field ? std::move(*field) : share(*const_cast<script_value*>(storage));
		} else if (base_expr->get_type() == node_type::member_expr && static_cast<const member_expr*>(base_expr)->is_static) {
			if (!caller_env) {
				return none;
			}
			auto cell = static_member_lvalue(*eng, static_cast<const member_expr*>(base_expr), *caller_env, *symbolizer, access);
			if (!cell) {
				return none;
			}
			if (!*cell) {
				return cell->error_value();
			}
			base = share(*cell->value());
		} else if (is_ref_bindable_lvalue(base_expr)) {
			auto resolved = resolve_ref_lvalue(base_expr, caller, caller_env, eng, symbolizer, class_definition::k_user_getter);
			if (!resolved) {
				return resolved.error() == make_error_code(runtime_error_code::invalid_reference) ? checked_result<script_value>(none) : resolved;
			}
			base = std::move(resolved.value());
		}
		if (!base.is_reference()) {
			return none;
		}
		auto value = ref_checked_deref(base);
		if (!value || !is_kind(value.value().raw_storage_index())) {
			return none;
		}
		const int c = component_of(value.value().unchecked_vec_kind(), m->member);
		if (c < 0) {
			return none;
		}
		return script_value::make_component_reference(base, static_cast<size_t>(c), eng);
	}

	// A stamped component read (member_expr::place_read) whose base evaluated to a reference: the COMPONENT reference
	// over that reference, else a non-reference and the ordinary read
	inline script_value evaluated_component_reference(const script_value& object, const member_expr* m, engine* eng) {
		script_value none(std::monostate{}, eng);
		if (!object.is_reference()) {
			return none;
		}
		auto value = ref_checked_deref(object);
		if (!value || !is_kind(value.value().raw_storage_index())) {
			return none;
		}
		const int c = component_of(value.value().unchecked_vec_kind(), m->member);
		return c < 0 ? none : script_value::make_component_reference(object, static_cast<size_t>(c), eng);
	}

} // namespace jai::detail::math

namespace jai::detail {

	// A script class value, no handle, that only the `held` copies in the caller's hand hold (the object's one count is every holder's)
	inline bool sole_class_value(const script_value& value, long held) {
		if (value.raw_storage_index() != script_value::TYPEID_OBJECT || value.is_shared_ptr_type()) { return false; }
		const auto& holder = value.unchecked_object_handle();
		return holder && holder->is_instance() && holder->object_use_count() == held;
	}

	// `base.f = v` where base is a script class VALUE no storage holds (a by-value call result, a constructor call, an
	// operator's or a value cast's result): C++ rejects built-in assignment to a member of a class prvalue, so the store
	// raises the math temporary's text. A handle, a reference or an object something else owns (a host shared_ptr's
	// layer) names its object; a name, member, element or conditional of lvalues (its arms read as references) names storage.
	inline bool class_temporary_member_store(const member_expr* m, const script_value& base_raw, long held = 1) {
		const expression* base = m->object.get();
		switch (base->get_type()) {
			case node_type::identifier_expr: case node_type::member_expr: case node_type::this_expr: return false;
			case node_type::binary_expr:
				if (static_cast<const binary_expr*>(base)->op.type == token_type::left_bracket) { return false; }
				break;
			default: break;
		}
		return sole_class_value(base_raw, held);
	}

	inline constexpr std::string_view temporary_element_text = "Cannot assign to rvalue expression: store the value in a variable first";

	// The property's getter hands back a part of its object by reference, whichever body runs (receiver_write_analysis::hands_back_part)
	bool getter_hands_own_part(const class_definition& cls, uint64_t getter_id, engine* eng, string_symbolizer* symbols);

	// make().w += v, where an operator of w's class would take it: `current`, the class value read from w, is held by w alone or by nothing (a getter's
	// result), or is the object's own part by a T& getter, so what the operator writes goes with the temporary. A handle or another reference there
	// names an object that stays
	inline bool class_temporary_compound_store(const member_expr* m, const script_value& base_raw, const script_value& current, engine* eng, string_symbolizer* symbols) {
		if (current.is_shared_ptr_type() || !class_temporary_member_store(m, base_raw)) { return false; }
		const uint64_t getter_id = symbols->get_getter_id_with_view(m->member_id).first;
		if (const script_value* const field = plain_field_cell(base_raw, m->member_id, getter_id)) { return sole_class_value(*field, 2); }
		return sole_class_value(current, 1) || getter_hands_own_part(*operand_instance_class(base_raw), getter_id, eng, symbols);
	}

	JAI_NOINLINE inline checked_result<void> class_temporary_member_error() {
		return checked_result<void>(make_error_code(runtime_error_code::invalid_assignment_target), math::temporary_member_text);
	}

	// The property's getter is a script's that declares a result of its own: no T&, no handle and no var, which may hold one
	inline bool getter_gives_value(const class_definition& cls, uint64_t getter_id) {
		const script_value* const getter = cls.user_accessor(getter_id);
		const script_method_dispatch* const method = getter ? method_dispatch_of(*getter) : nullptr;
		const function_decl* const decl = method ? method->cls->single_method_overload(getter_id) : nullptr;
		const type_info* const returned = decl ? decl->return_type.get() : nullptr;
		return returned && returned->base_type != script_value_type::jai_any_type && !returns_a_place(returned);
	}

	// o.h op= v over a getter with no setter beside it
	inline bool property_without_setter(const script_value& object, uint64_t member_id, string_symbolizer* symbols) {
		const class_definition* const cls = operand_instance_class(object);
		return cls && cls->user_accessor(symbols->get_getter_id_with_view(member_id).first) && !cls->user_accessor(symbols->get_setter_id_with_view(member_id).first);
	}

	// and no field of its name either: = raises there
	inline bool property_takes_no_store(const script_value& object, uint64_t member_id, string_symbolizer* symbols) {
		return object.raw_storage_index() == script_value::TYPEID_OBJECT && property_without_setter(object, member_id, symbols) && !object.unchecked_object_handle()->unchecked_instance()->find_field_value(member_id);
	}

	// What the links from `link` to the store's own, `last`, name in `part`, whichever element a computed index takes: `part` alone where it holds all of it by
	// value, something else where a reference, handle, getter or other holder is on the way of one element, nothing where no element has the link. A
	// compound writes what its last link holds: past a handle there, the object the handle names
	enum class store_reach : uint8_t { nothing, part, beyond };
	inline store_reach stores_within(const script_value& part, long held, const expression* const* link, const expression* const* last, bool compound, engine* eng, string_symbolizer* symbols) {
		const size_t kind = part.raw_storage_index();
		const bool reference = kind == script_value::TYPEID_REFERENCE || kind == script_value::TYPEID_CPP_BOUND || kind == script_value::TYPEID_PARALLEL_BORROW;
		if (link > last) { return reference || (kind == script_value::TYPEID_OBJECT && !sole_class_value(part, held)) ? store_reach::beyond : store_reach::part; }
		const bool subscript = (*link)->get_type() == node_type::binary_expr, replaces = link == last && !compound;
		if (kind == script_value::TYPEID_OBJECT) {
			if (subscript || !sole_class_value(part, held)) { return store_reach::beyond; }
			if (replaces) { return store_reach::part; }
			const uint64_t id = static_cast<const member_expr*>(*link)->member_id, getter_id = symbols->get_getter_id_with_view(id).first;
			const script_value* field = plain_field_cell(part, id, getter_id);
			if (field) { return stores_within(*field, 1, link + 1, last, compound, eng, symbols); }
			const class_definition& cls = *part.unchecked_object_handle()->unchecked_instance()->get_class_definition();
			return link == last && (getter_gives_value(cls, getter_id) || getter_hands_own_part(cls, getter_id, eng, symbols)) ? store_reach::part : store_reach::beyond;
		}
		const bool array = kind == script_value::TYPEID_ARRAY, map = kind == script_value::TYPEID_MAP;
		if (link == last && (subscript ? (replaces && (array || map)) || kind == script_value::TYPEID_STRING : math::is_kind(kind))) { return store_reach::part; }
		if (reference) { return store_reach::beyond; }
		if (!subscript || !(array || map)) { return store_reach::nothing; }
		store_reach result = link == last ? store_reach::part : store_reach::nothing;
		const auto reaches_beyond = [&](const script_value& element, long holders) {
			const store_reach reach = stores_within(element, holders, link + 1, last, compound, eng, symbols);
			result = std::max(result, reach);
			return reach == store_reach::beyond;
		};
		const expression* const key = static_cast<const binary_expr*>(*link)->right.get();
		const script_value* const written = key->get_type() == node_type::literal_expr ? &static_cast<const literal_expr*>(key)->value : nullptr;   // `["p"]` takes that one,
		const bool text = written && written->is_string();   // and names nothing in a map without it or in an array
		if (map) {
			const script_map& entries = part.unchecked_as_map();
			if (const auto* const entry = written ? entries.lookup(*written) : nullptr) { reaches_beyond(entry->second, 1); return result; }
			if (text && (entries.empty() || entries.begin()->first.is_string())) { return result; }
			(void)std::any_of(entries.begin(), entries.end(), [&](const auto& entry) { return reaches_beyond(entry.second, 1); });
			return result;
		}
		if (text) { return result; }
		const script_array& elements = *part.unchecked_array_node();
		if (const script_int at = written && written->is_int() ? written->unchecked_as_int() : -1; at >= 0 && at < static_cast<script_int>(elements.size())) {
			reaches_beyond(elements.get(static_cast<size_t>(at), eng), 2);
			return result;
		}
		for (size_t i = 0; i < elements.size() && !reaches_beyond(elements.get(i, eng), 2); ++i) {}   // the array's and the copy in hand
		return result;
	}

	// An array or a map the `held` copies in the caller's hand do not hold alone: (a ?? b) and (c ? a : [2]) hand over the variable's own
	inline bool container_held_elsewhere(const script_value& value, long held) {
		const size_t kind = value.raw_storage_index();
		if (kind == script_value::TYPEID_ARRAY) { return static_cast<long>(value.unchecked_get_array_storage().use_count()) > held; }
		return kind == script_value::TYPEID_MAP && static_cast<long>(value.unchecked_get_map_storage().use_count()) > held;
	}

	// make().size.x = v and make().items[i] = v: the same store with links below its own. `root` is the value of the temporary the target's chain starts
	// at (held_chain_root), judged as it is made: what the chain names in it by value alone dies with it. `from`: the link that gave it, where one did
	JAI_NOINLINE inline checked_result<void> temporary_part_store_guard(const assignment_expr& store, const script_value& root, long held, engine* eng, string_symbolizer* symbols, const expression* from = nullptr) {
		if (container_held_elsewhere(root, held)) { return {}; }
		const expression* const target = store.target.get();
		std::vector<const expression*> links;
		for (const expression* e = target; e != from && read_chain_link(e); e = link_base(e)) { links.push_back(e); }
		std::reverse(links.begin(), links.end());
		if (stores_within(root, held, links.data(), &links.back(), store.op.type != token_type::equal, eng, symbols) != store_reach::part) { return {}; }
		return target->get_type() == node_type::member_expr ? class_temporary_member_error()
		       : checked_result<void>(make_error_code(runtime_error_code::invalid_assignment_target), temporary_element_text);
	}

	// o.size.x = v and o.items[i] = v over a getter the script declares, `read` the target's link: the same store, in the value the getter returned
	inline checked_result<void> getter_part_store_guard(const assignment_expr& store, const expression* read, uint64_t getter_id, const class_definition& cls, const script_value& result, engine* eng, string_symbolizer* symbols) {
		return cls.script_declares_user_accessor(getter_id) ? temporary_part_store_guard(store, result, 1, eng, symbols, read) : checked_result<void>();
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_MATH_COMPONENT_STORE_HPP__
