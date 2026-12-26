#pragma once

#ifndef __JAISCRIPT_DETAIL_REF_LVALUE_HPP__
#define __JAISCRIPT_DETAIL_REF_LVALUE_HPP__

// Reference-argument lvalue machinery shared VERBATIM by the vm and the interpreter
// (parity by construction): classification of ref-bindable argument shapes
// (f(obj.field), f(arr[i]), chains), bind-time resolution to an owner-pinned
// field/element reference, and constrained store-through enforcement.

#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/element_access.hpp>
#include <jaiscript/detail/string_element.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/member_scope.hpp>
#include <jaiscript/detail/operator_table.hpp>
#include <jaiscript/detail/numeric_conversion.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/static_store.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/detail/scalar_ops.hpp>
#include <vector>

namespace jai::detail {

	// cast<T>(e) / cast<T&>(e) error texts (cast_kernel.hpp casts; a cast<T&> link of a reference chain checks here too)
	inline constexpr std::string_view cast_error_text = "Cannot cast '{0}' to '{1}'";

	inline std::string cast_target_spelling(const cast_expr& c) {
		std::string out;
		if (c.target->base_type == script_value_type::jai_shared_ptr_type) {
			const type_info* pointee = c.target->element_type().get();
			out = "shared_ptr<" + (pointee ? pointee->canonical_name() : std::string("auto")) + ">";
		} else {
			out = c.target->canonical_name();
		}
		if (c.by_reference) {
			out += "&";
		}
		return out;
	}

	// The operand's DYNAMIC class (the instance, never the value tag: a T stored in an
	// S-typed field carries S's tag and is still a T)
	inline const class_definition* cast_dynamic_class(const script_value& seen) {
		auto holder = seen.get_object_holder();
		if (!holder || !holder->is_instance()) {
			return nullptr;
		}
		auto* instance = holder->unchecked_instance();
		return instance ? instance->get_class_definition() : nullptr;
	}

	inline std::string cast_source_spelling(const script_value& seen) {
		if (seen.is_null()) {
			return "null";
		}
		if (const class_definition* def = cast_dynamic_class(seen)) {
			return def->get_name();
		}
		const type_info_ptr tag = seen.get_type_info();
		if (tag && (tag->base_type == script_value_type::jai_object_type ||
		            tag->base_type == script_value_type::jai_shared_ptr_type || tag->is_enum) && !tag->type_name.empty()) {
			return tag->type_name;
		}
		return container_base_type_name(seen.type());
	}

	// a parallel worker cannot intern a spelling it has not seen: the same text without them
	inline constexpr std::string_view cast_error_text_slotless = "Cannot cast the value to the target type";

	JAI_NOINLINE inline error_propagator cast_error_propagator(const script_value& seen, const cast_expr& c, string_symbolizer* sym) {
		const std::string source = cast_source_spelling(seen);
		const std::string target = cast_target_spelling(c);
		if (sym->frozen()) {
			const auto source_id = sym->find(source);
			const auto target_id = sym->find(target);
			if (!source_id || !target_id) {
				return error_propagator{make_error_code(runtime_error_code::type_mismatch), cast_error_text_slotless, 0, 0};
			}
			return error_propagator{make_error_code(runtime_error_code::type_mismatch), cast_error_text, *source_id, *target_id};
		}
		return error_propagator{make_error_code(runtime_error_code::type_mismatch), cast_error_text, sym->intern(source), sym->intern(target)};
	}

	template <typename T = script_value>
	inline checked_result<T> cast_error(const script_value& seen, const cast_expr& c, string_symbolizer* sym) {
		return cast_error_propagator(seen, c, sym);
	}

	// a string& takes any string temporary, written or not, as a private cell (an lvalue argument binds before this)
	inline bool is_string_reference_temporary(const parameter& param, const script_value& value) {
		return param.is_reference && param.type && param.type->base_type == script_value_type::jai_string_type && value.is_string();
	}

	inline bool concrete_reference_type(const type_info* t) {
		if (!t || t->base_type == script_value_type::jai_any_type || t->type_name.empty() || t->type_name == "auto") { return false; }
		for (const auto& parameter : t->type_params) {
			if (!concrete_reference_type(parameter.get())) { return false; }
		}
		return true;
	}

	// An array or a map temporary that names no type for what it holds (a literal) becomes the T& parameter's type, as a by-value parameter makes
	// it; one that cannot stays, judged where it is read. null: nothing to make
	inline std::optional<script_value> container_temporary_in_type(const parameter& param, const script_value& value, engine* eng) {
		const size_t kind = value.raw_storage_index();
		if ((kind != script_value::TYPEID_ARRAY && kind != script_value::TYPEID_MAP) || !param.type || value.type_info_raw() == param.type.get() ||
		    param.type->base_type != (kind == script_value::TYPEID_ARRAY ? script_value_type::jai_array_type : script_value_type::jai_map_type) ||
		    !concrete_reference_type(param.type.get()) || concrete_reference_type(value.type_info_raw())) { return std::nullopt; }
		return enforce_container_boundary(value, param.type, eng, !uniquely_held(value)).value;
	}

	// a string temporary shares its copy-on-write node, a C++-bound one detaches from native storage
	inline script_value make_reference_argument_temporary(const parameter& param, const script_value& value, engine* eng) {
		if (auto typed = container_temporary_in_type(param, value, eng)) { return script_value::make_cell_reference(std::move(*typed), eng); }
		return script_value::make_cell_reference(
			is_string_reference_temporary(param, value) ? clone_for_assignment(value) : script_value(value.deref()), eng);
	}

	// The declared types a binding admits by the value's own type alone: an array, a map or a handle type
	inline bool reference_admits_by_type(const type_info* declared) {
		if (!declared) { return false; }
		switch (declared->base_type) {
			case script_value_type::jai_array_type: case script_value_type::jai_map_type:
			case script_value_type::jai_shared_ptr_type: case script_value_type::jai_weak_ptr_type:
				return true;
			default: return false;
		}
	}

	// reference_admits_by_type's row: exactly the declared type when both are concrete, and any type that is not
	inline bool reference_type_admits(const type_info* declared, const type_info* held) {
		if (held == declared) { return true; }
		if (!concrete_reference_type(declared) || !concrete_reference_type(held)) { return true; }
		return held->equals(*declared);
	}

	// A slot declared a handle type is that type whatever handle it holds (an element of an array<shared_ptr<Base>>, a typed map's value,
	// a typed field: a handle to a subclass keeps its own type there), so a reference declared the slot's type binds it
	inline bool reference_slot_declares(const type_info* declared, const type_info* slot) {
		if (!slot || !declared || (declared->base_type != script_value_type::jai_shared_ptr_type && declared->base_type != script_value_type::jai_weak_ptr_type)) { return false; }
		return slot == declared || (concrete_reference_type(declared) && concrete_reference_type(slot) && slot->equals(*declared));
	}

	// The text a touch of the reference raises once what it names is gone (its element or entry removed, its object destroyed, its
	// field dropped by a reload), null while it names storage
	inline const char* gone_reference_text(const script_value& ref) noexcept {
		if (ref.raw_storage_index() != script_value::TYPEID_REFERENCE) return nullptr;
		if (ref.holds_place()) return ref.place_record()->object_gone() ? "Reference to a destroyed object" : nullptr;
		const auto* holder = ref.get_reference_holder();
		if (!holder || holder->has_cell) return nullptr;
		if (holder->has_map_key) return holder->map_entry_value() ? nullptr : "Reference to a removed map entry";
		if (holder->container) return holder->container_index < holder->container->size_inline() ? nullptr : holder->element_gone_text();
		if (holder->owner_instance) return holder->field_cell() ? nullptr : holder->field_gone_text();
		return holder->object_view && holder->owner_gone() ? "Reference to a destroyed object" : nullptr;
	}

	// A T& binds an lvalue that holds a T and never converts (C++): a primitive or math value its exact
	// kind, a class T or a subclass (a typed null of one too), a container or handle exactly its type
	// when both types are concrete; var& and auto& bind any lvalue, and a container of unknown element type stays lenient
	inline bool reference_binding_admits(const type_info* declared, const script_value& current_in, engine* eng) {
		if (!declared) { return true; }
		if (current_in.is_reference()) {
			const auto* named = current_in.get_reference_holder();
			if (named && !named->object_view && reference_slot_declares(declared, named->container_element_type.get())) {
				if (gone_reference_text(current_in)) [[unlikely]] { (void)current_in.deref(); }   // admitted unread: one that names nothing raises here as the read below does
				return true;
			}
		}
		const script_value* cur = &current_in;
		for (int depth = 0; depth < 8 && cur->is_reference(); ++depth) { cur = &cur->deref(); }   // a property's value can be a reference
		std::optional<script_value> decoded;
		if (cur->raw_storage_index() == script_value::TYPEID_CPP_BOUND) { decoded.emplace(cur->bound_decoded_temp()); cur = &*decoded; }
		const script_value& value = *cur;
		if (declared->is_enum) { return value.raw_storage_index() == script_value::TYPEID_INT && declared->enum_owns(value.type_info_raw()); }
		// an int reference names an int: an enum's value is its enum's, which an int slot converts (a const int& takes that temporary)
		if (declared->base_type == script_value_type::jai_int_type && value.raw_storage_index() == script_value::TYPEID_INT && value.type_info_raw() && value.type_info_raw()->is_enum) { return false; }
		switch (declared->base_type) {
			case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
			case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
			case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_vec4_type:
			case script_value_type::jai_ivec2_type: case script_value_type::jai_ivec3_type: case script_value_type::jai_color_type:
				return value.current_type() == declared->base_type;
			case script_value_type::jai_object_type: {
				if (declared->type_name.empty()) { return true; }
				if (value.is_null()) {
					const auto* tag = value.get_type_info().get();
					if (!tag || tag->base_type != script_value_type::jai_object_type || tag->type_name.empty()) { return true; }
					return tag->type_name == declared->type_name || class_derives_from(eng, tag->id, declared->id);
				}
				if (!value.is_object()) { return false; }
				if (value.raw_storage_index() == script_value::TYPEID_OBJECT) {
					// an instance of the declared class or one below it, read in place (no handle copies, no class looked up)
					const auto& holder = value.unchecked_object_handle();
					if (holder && holder->is_instance()) {
						const auto* inst = holder->unchecked_instance();
						const class_definition* def = inst->get_class_definition();
						if (def && (def->get_type_id() == declared->id || def->is_subtype_of(declared->type_name)) && !def->wrapped_object_has_layer(*inst)) { return true; }
					}
				}
				auto view = resolve_slot_class(value, eng);
				if (!view.def) { return true; }
				return view.def->get_name() == declared->type_name || class_derives_from(eng, view.def->get_type_id(), declared->id);
			}
			case script_value_type::jai_array_type:
			case script_value_type::jai_map_type:
			case script_value_type::jai_shared_ptr_type:
				return reference_type_admits(declared, value.type_info_raw());
			case script_value_type::jai_weak_ptr_type:   // a null that no weak_ptr slot holds is none: a const T& makes its empty one of it
				return (!value.is_null() || (value.type_info_raw() && value.type_info_raw()->base_type == script_value_type::jai_weak_ptr_type)) &&
				       reference_type_admits(declared, value.type_info_raw());
			default: return true;
		}
	}

	// `T& name = e;` binds e's storage only when it holds a T (a var too - a reference must reference):
	// the declaration's text names the value's type and T&
	inline std::optional<error_propagator> reference_decl_rejection(const variable_decl& decl, const script_value& value, engine* eng) {
		const type_info* t = decl.type.get();
		if (!t || t->base_type != script_value_type::jai_reference_type || t->type_params.empty()) { return std::nullopt; }
		if (reference_binding_admits(t->type_params[0].get(), value, eng)) { return std::nullopt; }
		return typed_slot_rejection(value.deref(), *t, slot_site{slot_kind::declaration, decl.name, {}}, eng);
	}

	// The handle whose object a view names (bind_handle_object)
	inline script_value viewed_handle(const script_value& view, engine* eng) {
		script_value handle = view.deref();
		if (const type_info_ptr& pointee = view.get_reference_holder()->container_element_type) { handle.set_type_info(engine_access::get_type_info_shared_ptr(*eng, pointee)); }
		return handle;
	}

	// What a const T& converts when the reference given it names no T: the value named, or the handle this very binding made a view of
	// (viewed: bind_handle_object's answer; a Q& passed on names a Q)
	inline bool names_temporary(const script_value& bound, size_t holders = 1);
	inline script_value const_reference_source(const script_value& bound, bool viewed, const type_info* referent, engine* eng) {
		script_value source = bound.deref();
		if (referent->base_type == script_value_type::jai_reference_type) { referent = referent->element_type().get(); }
		if (!viewed) { return referent->converts_places && !names_temporary(bound) ? bound : source; }
		return handle_converts_itself(source, *referent) ? viewed_handle(bound, eng) : source;
	}

	// `const T& r = e;` over a temporary: the temporary, converted to T as a declaration of T would convert it, held in a cell only r
	// holds, so it dies when r does (C++ lifetime extension); convert(value, T) is the backend's declaration conversion
	template <class Convert>
	inline checked_result<script_value> const_reference_temporary(const variable_decl& decl, script_value value, engine* eng, Convert&& convert) {
		const type_info* t = decl.type.get();
		const type_info* referent = t && t->base_type == script_value_type::jai_reference_type && !t->type_params.empty() ? t->type_params[0].get() : nullptr;
		if (referent && referent->base_type != script_value_type::jai_any_type && referent->type_name != "auto") {
			auto converted = convert(std::move(value), t->type_params[0]);
			if (!converted) { return converted; }
			value = std::move(converted.value());
		}
		return script_value::make_cell_reference(std::move(value), eng);
	}

	// The reference whose end or view decides whether an element, an entry or a field is still named (a component's is its vector's), null for any other
	inline script_value part_reference(const script_value& reference, engine* eng) {
		script_value named = reference;
		const auto* holder = named.get_reference_holder();
		while (holder && holder->component_base) {
			named = script_value::make_component_pin(*holder, eng);
			holder = named.get_reference_holder();
		}
		const bool part = holder && (holder->container || holder->container_map || holder->owner_instance) && !holder->range_cursor;
		return part ? named : script_value(std::monostate{}, eng);
	}

	// `const T& r = make().parts.back();` takes the value its reference names before the temporary ends (part_of_temporary), and holds that value,
	// as it holds a temporary, where nothing else kept the part (outlive_temporary); a part another owner keeps is bound as any other
	inline script_value part_of_temporary(const script_value& reference, engine* eng) {
		const script_value named = part_reference(reference, eng);
		if (!named.is_reference() || gone_reference_text(named)) { return reference; }
		script_value part = reference.deref();
		script_value::bind_view(reference);   // the temporary ends as it would unnamed
		return part;
	}
	JAI_NOINLINE inline script_value outlive_temporary(script_value reference, script_value part, engine* eng) {
		const script_value named = part_reference(reference, eng);
		if (!named.is_reference()) { return reference; }
		{   // one handle more, let go: a container only references hold ends its elements (partial_release)
			const auto* holder = named.get_reference_holder();
			const strong_ptr<script_array> element = holder->container, parent = holder->elem_parent, root = holder->elem_root;
			const strong_ptr<script_map> entry = holder->container_map;
		}
		return gone_reference_text(named) ? part : reference;
	}

	// Whether `kept`, a handle a full expression holds on a temporary, is the object or the handle `value` is
	inline bool keeps_object(const script_value& kept, const script_value& value) noexcept {
		return kept.raw_storage_index() == script_value::TYPEID_OBJECT && value.raw_storage_index() == script_value::TYPEID_OBJECT &&
		       kept.unchecked_object_handle().get() == value.unchecked_object_handle().get();
	}

	// The field `members` name in the object of `kept`, the temporary they are read from: null where an object on the way is not held by
	// value and by that alone, runs a destructor, which finds its object whole, or answers the name itself (a getter, a host property)
	inline script_value* sole_part(const expression* members, script_value& kept) {
		if (members->get_type() != node_type::member_expr) { return &kept; }
		const auto* m = static_cast<const member_expr*>(members);
		script_value* const owner = sole_part(written_operand(m->object.get()), kept);
		if (!owner || owner->raw_storage_index() != script_value::TYPEID_OBJECT || owner->is_shared_ptr_type() || !uniquely_held(*owner)) { return nullptr; }
		class_instance* const object = owner->unchecked_object_handle()->unchecked_instance();
		if (object->destructor_armed()) { return nullptr; }
		const uint32_t slot = object->plain_field_slot(m->member_id, class_definition::k_user_accessors);
		return slot != class_definition::k_no_field_slot ? object->field_slot_value(slot) : nullptr;
	}

	inline bool same_storage(const script_value& a, const script_value& b) noexcept {
		const size_t kind = a.raw_storage_index();
		if (kind != b.raw_storage_index()) { return false; }
		if (kind == script_value::TYPEID_ARRAY) { return a.unchecked_get_array_storage().get() == b.unchecked_get_array_storage().get(); }
		return kind == script_value::TYPEID_MAP && a.unchecked_get_map_storage().get() == b.unchecked_get_map_storage().get();
	}

	// The element of the temporary array or map `kept` that `part` was read as
	inline script_value* sole_element(script_value& kept, const script_value& part) {
		if (!uniquely_held(kept)) { return nullptr; }
		if (kept.raw_storage_index() == script_value::TYPEID_MAP) {
			for (auto& entry : *kept.unchecked_get_map_storage()) { if (same_storage(entry.second, part)) { return &entry.second; } }
		} else if (kept.raw_storage_index() == script_value::TYPEID_ARRAY && kept.unchecked_get_array_storage()->kind() == script_array::kind_t::hetero) {
			for (script_value& element : kept.unchecked_get_array_storage()->values()) { if (same_storage(element, part)) { return &element; } }
		}
		return nullptr;
	}

	// `auto a = make().xs;`, `auto a = make()[k];`: the array or map just read (ast_node::part_taken) leaves the temporary, so `value` alone holds
	// it and moves on as a call's result does. C++ moves a member and copies an element: an element leaves where it holds no object that could tell.
	// A value anything else could still see stays where it is, and what takes it copies
	JAI_NOINLINE inline void take_part(const expression* read, script_value& kept, const script_value& value) {
		const bool member = read->get_type() == node_type::member_expr;
		script_value* const part = member ? sole_part(read, kept) : sole_element(kept, value);
		if (part && same_storage(*part, value) && (member || !value_holds_objects(value))) { *part = script_value(std::monostate{}, value.payload_engine()); }
	}

	inline bool reference_decl_checks_admission(const variable_decl& decl) {
		const type_info* t = decl.type.get();
		if (!t || t->base_type != script_value_type::jai_reference_type || t->type_params.empty()) { return false; }
		const type_info* referent = t->type_params[0].get();
		return referent && referent->base_type != script_value_type::jai_any_type && referent->type_name != "auto" &&
		       !decl.declared_ref_storage_enforced && !decl.reference_admission_proven;
	}

	inline checked_result<script_value> ref_non_lvalue_error() {
		return checked_result<script_value>(
			make_error_code(runtime_error_code::invalid_reference),
			"Cannot pass non-lvalue to reference parameter");
	}

	// A fields_ node is the member's TRUTH only for script-declared fields. C++
	// .property() members (dynamic_binder) keep a dead null placeholder in fields_ -
	// reads/writes route through the bound accessors - so a ref bound to the node
	// would silently swallow writes (they take the CPP-MEMBER / PROPERTY mint instead).
	// Instance-local fields with no class declarer have no accessor to bypass and stay
	// bindable.
	inline bool ref_field_is_script_backed(const strong_ptr<class_instance>& instance, uint64_t member_id) {
		const class_definition* class_def = instance->get_class_definition();
		if (!class_def) {
			return true;
		}
		const class_definition* declarer = class_def->find_field_declaring_class(member_id);
		return !declarer || !declarer->is_cpp_class();
	}

	// A field with a user _get_/_set_ anywhere in its chain is a computed property from the
	// outside: an alias to the backing cell would bypass the accessor (a part of the field's value, its getter alone). A frozen
	// symbolizer (a parallel region's) names no accessor, so there a field's slot alone answers.
	inline bool ref_field_has_user_accessor(const strong_ptr<class_instance>& instance, uint64_t member_id, string_symbolizer* symbolizer,
	                                        uint8_t accessors = class_definition::k_user_accessors) {
		const class_definition* class_def = instance->get_class_definition();
		return class_def && (!symbolizer->frozen() || class_def->field_slot(member_id) != class_definition::k_no_field_slot) &&
		       class_def->member_has_user_accessor(member_id, accessors);
	}

	// The accessors a declared reference to a member would bypass: a const one writes nothing
	inline uint8_t declared_name_accessors(const variable_decl& decl) noexcept {
		return decl.is_const ? class_definition::k_user_getter : class_definition::k_user_accessors;
	}

	// A parallel worker's note of a step, kept from region to region while the code that holds the step stands (parallel_transform.cpp)
	plain_field_note* region_field_note(const parallel_method_pin_table& region, const member_expr* step);

	// Where a bind notes what it finds at a member step: on the step, in a region in the worker's own table
	inline plain_field_note* member_step_note(const member_expr* m, const environment* env, const string_symbolizer* symbolizer) {
		if (!symbolizer->frozen()) [[likely]] { return &m->plain_field; }
		const parallel_method_pin_table* const region = env ? env->region_pins() : nullptr;
		return region ? region_field_note(*region, m) : nullptr;
	}

	// The instance behind a member step's receiver when the site's verdict for its class still holds: the member is a plain script
	// field (the full ladder found no C++ property, a script-backed declaration, no user accessor, and the site's code may access it), so only the
	// instance's own field is left to read
	inline class_instance* ref_plain_script_field(const script_value& receiver, const plain_field_note& note) {
		if (receiver.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		const auto* holder = receiver.peek_object_holder();
		if (!holder || !holder->is_instance()) { return nullptr; }
		auto* instance = holder->unchecked_instance();
		const class_definition* def = instance->get_class_definition();
		return def && def == note.cls && def->field_shape_epoch() == note.shape && def->method_epoch() == note.methods ? instance : nullptr;
	}

	inline void ref_note_plain_script_field(const class_definition* def, plain_field_note& note, uint64_t member_id) {
		if (!def || !def->is_script_class()) { return; }   // a non-public member reached here passed its access check: the site's code belongs to one class, so the answer holds while the epochs do
		note = {def, member_id, def->field_shape_epoch(), def->method_epoch(), def->get_field_declared_type(member_id).get(), def->field_slot(member_id)};
	}

	// The reference a T& binds to a plain script field of `plain` (whose class the site's verdict holds for): the cell's own reference
	// when it holds one, else a field reference over the slot the site remembers
	inline checked_result<script_value> plain_field_reference(class_instance* plain, const plain_field_note& note, engine* eng) {
		const uint32_t slot = note.slot;
		script_value* field_value = slot != class_definition::k_no_field_slot ? plain->field_slot_value(slot) : plain->find_field_value(note.member);
		if (!field_value) {
			return ref_non_lvalue_error();
		}
		if (field_value->is_reference()) {
			return script_value(*field_value);
		}
		type_info_ptr tag = note.declared ? type_info_ptr{note.declared} : field_value->get_type_info();
		type_info_ptr constraint = nullptr;
		if (tag && tag->base_type != script_value_type::jai_any_type && tag->base_type != script_value_type::jai_null_type) {
			constraint = tag;
		}
		return script_value::make_field_reference(plain->strong_from_this(), note.member, eng, std::move(constraint), *field_value, slot);
	}

	// The reference to the receiver's field at `slot` (k_no_field_slot: found by its name alone), whose cell is `storage`, no reference itself
	inline script_value field_reference_at(class_instance* receiver, uint32_t slot, uint64_t member_id, const script_value& storage, engine* eng) {
		const bool placed = slot != class_definition::k_no_field_slot;
		type_info_ptr tag = placed ? receiver->get_class_definition()->field_declared_type_at(slot, member_id) : receiver->get_class_definition()->get_field_declared_type(member_id);
		if (!tag) { tag = storage.get_type_info(); }
		type_info_ptr constraint = nullptr;
		if (tag && tag->base_type != script_value_type::jai_any_type && tag->base_type != script_value_type::jai_null_type) {
			constraint = tag;
		}
		return script_value::make_field_reference(receiver->strong_from_this(), member_id, eng, std::move(constraint), storage, placed ? slot : UINT32_MAX);
	}

	// The reference a bare field name binds, the one `this.name` binds: a field reference over the receiver with the field's declared
	// type as its constraint, so a narrower reference and a destroyed receiver judge alike under both spellings. Nothing when storage
	// is not the receiver's cell of that field (a local, a static, a global) or is already a reference (the binding shares it)
	inline std::optional<script_value> bare_field_reference(class_instance* receiver, uint64_t member_id, const script_value& storage, engine* eng) {
		if (!receiver || storage.is_reference()) { return std::nullopt; }
		const class_definition* def = receiver->get_class_definition();
		if (!def) { return std::nullopt; }
		const uint32_t slot = def->field_slot(member_id);
		const script_value* cell = slot != class_definition::k_no_field_slot ? receiver->field_slot_value(slot) : nullptr;
		if (!cell) { cell = receiver->find_field_value(member_id); }
		if (cell != &storage) { return std::nullopt; }
		return field_reference_at(receiver, slot, member_id, storage, eng);
	}

	// The same under the receiver value a frame's member scope holds (`this`: an object or a handle to one)
	inline std::optional<script_value> bare_field_reference(const script_value* receiver, uint64_t member_id, const script_value& storage, engine* eng) {
		if (!receiver || storage.is_reference()) { return std::nullopt; }
		if (receiver->is_reference()) {
			const auto* holder = receiver->get_reference_holder();
			if (!holder || !holder->plain_cell()) { return std::nullopt; }
			receiver = holder->cell();
		}
		const auto type = receiver->type();
		if (receiver->is_null() || (type != script_value_type::jai_object_type && type != script_value_type::jai_shared_ptr_type)) { return std::nullopt; }
		return bare_field_reference(receiver->peek_class_instance(), member_id, storage, eng);
	}

	// Mirrors script_value::deref() with checked errors instead of throws (bind-time
	// resolution must never throw). Returns a shallow copy of the dereferenced value.
	inline checked_result<script_value> ref_checked_deref(const script_value& v);

	// A reference's place while its storage answers for itself (invariants.md 3a): a field, a local still unboxed, or an entry of a map that declares no
	// type for it. A local boxed since the place was made mints here, and the holder's rows go on
	inline const script_value::reference_place* ref_settled_place(const script_value& ref) {
		if (!ref.holds_place()) { return nullptr; }
		const script_value::reference_place* place = ref.place_record();
		if ((place->is_element() && (!place->entry || place->elem_declared)) || (place->local && place->local->is_reference()) || place->object_gone()) {
			ref.mint_place();
			return nullptr;
		}
		return place;
	}
	// what the place's storage enforces: its local's stamp (a cell's), its field's declared type or its array's element type (a holder's constraint)
	inline const type_info* place_enforced_type(const script_value::reference_place* place) {
		return place->local ? place->local->type_info_raw() : place->instance ? place->field_declared : place->elem_declared;
	}
	// A field place read as ref_field_store reads a field's holder
	struct place_field_view {
		const script_value& reference;
		class_instance* owner_instance;
		type_info_ptr container_element_type;
		uint64_t field_id;
		bool field_gone() const noexcept { return false; }
		const char* field_gone_text() const noexcept { return "Reference to a removed field"; }
		const script_value* field_cell() const { return reference.place_referent(); }
	};

	// A slot a U& never names itself: a handle's, whose object it names, or one that holds null, which has none
	inline bool holds_handle_or_null(const script_value& held) noexcept {
		const type_info* const tag = held.type_info_raw();
		return held.raw_storage_index() == script_value::TYPEID_NULL ? !tag || tag->base_type != script_value_type::jai_object_type : tag && tag->base_type == script_value_type::jai_shared_ptr_type;
	}

	// The class U a U& names, as a parameter's or a reference's type says it; null for any other type
	inline const type_info* referenced_class(const type_info* type) noexcept {
		if (type && type->base_type == script_value_type::jai_reference_type) { type = type->element_type().get(); }
		return type && type->base_type == script_value_type::jai_object_type && !type->type_name.empty() ? type : nullptr;
	}

	// Whether a reference is the cell of a temporary, which its `holders` alone name: the binding it was handed to, and what still hands it on
	inline bool names_temporary(const script_value& bound, size_t holders) {
		return bound.is_reference() && !bound.holds_place() && bound.get_reference_holder()->plain_cell() && script_value::reference_holders(bound) == holders;
	}

	// A view that keeps the hold its handle had on the object, whoever else has one (script_value::bind_view would give it back)
	inline script_value make_keeping_view(const script_value& handle, engine* eng) {
		script_value view = script_value::make_object_view(handle, eng);
		view.get_reference_holder()->owner_weak = handle.unchecked_object_handle();
		return view;
	}

	// A U& binding over a handle lvalue (shared_ptr<U> p, a handle field or element) names the handle's object, as C++ binds
	// U& r = *p: never the handle, so no later store to the handle reseats or nulls it. Null, a handle's or a var's, has no object to name.
	// True: this call made the view. KEEP BYTE-PARALLEL: both backends' reference declarations and T& parameters bind through it
	inline checked_result<bool> bind_handle_object(script_value& bound, const type_info* referent, engine* eng) {
		const type_info* const cls = referenced_class(referent);
		if (!cls) { return false; }
		if (!bound.is_reference()) {   // the handle itself (an operator's operand, a setter's value, a host's argument), which the slot held: so does the view, for good
			if (bound.is_shared_ptr_type() && bound.raw_storage_index() == script_value::TYPEID_OBJECT && bound.unchecked_object_handle()) {
				bound = make_keeping_view(bound, eng);
				return true;
			}
			return false;
		}
		if (bound.get_reference_holder()->object_view) { return false; }
		auto target = ref_checked_deref(bound);
		if (!target) { return false; }
		const script_value& object = target.value();
		if (!holds_handle_or_null(object)) { return false; }   // a value: the binding names its slot
		if (object.raw_storage_index() != script_value::TYPEID_OBJECT || !object.unchecked_object_handle()) {
			return checked_result<bool>(make_error_code(runtime_error_code::invalid_reference), "Reference target is null");
		}
		if (cls->converts_places && handle_converts_itself(object, *cls)) { return false; }   // a constructor of the class may bind the handle by its T&
		bound = names_temporary(bound) ? make_keeping_view(object, eng) : script_value::make_object_view(object, eng);
		return true;
	}

	// The lean call's test: a T& parameter of a class type given a handle lvalue, or one that holds null, binds through bind_handle_object
	inline bool binds_handle_object(const type_info* referent, const script_value& bound) {
		if (!bound.is_reference() || !referenced_class(referent) || bound.get_reference_holder()->object_view) { return false; }
		auto target = ref_checked_deref(bound);
		return target && holds_handle_or_null(target.value());
	}

	inline checked_result<script_value> ref_checked_deref(const script_value& v) {
		const script_value* cur = &v;
		while (cur->is_reference()) {
			if (cur->holds_place()) {
				if (const script_value* named = cur->place_referent()) {
					cur = named;
					continue;
				}
				if (!cur->place_record()->is_element()) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference),
					                                    cur->place_record()->object_gone() ? "Reference to a destroyed object" : "Reference to a removed field");
				}
				cur->mint_place();
			}
			const auto* holder = cur->get_reference_holder();
			if (holder->has_cell) {
				cur = holder->cell();
				continue;
			}
			if (holder->has_map_key) {
				const script_value* entry_value = holder->map_entry_value();
				if (!entry_value) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Reference to a removed map entry");
				}
				cur = entry_value;
				continue;
			}
			if (holder->container) {
				if (holder->container_index >= holder->container->size_inline()) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), holder->element_gone_text());
				}
				if (holder->container->is_typed()) {
					// materialized view per touch (no script_value element exists)
					return holder->container->get(holder->container_index, holder->owner);
				}
				cur = &holder->container->values()[holder->container_index];
				continue;
			}
			if (holder->owner_instance) {
				const script_value* field_value = holder->field_cell();
				if (!field_value) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), holder->field_gone_text());
				}
				cur = field_value;
				continue;
			}
			if (holder->property) {
				// CPP-MEMBER: the live box; PROPERTY: the getter (native only at a bind point)
				if (holder->property->live_member) {
					return script_value(*holder->cell());
				}
				return holder->read_property(holder->owner, /*bind_point*/ true);
			}
			if (holder->component_base) {
				try {
					return script_value(const_cast<std::remove_const_t<std::remove_reference_t<decltype(*holder)>>*>(holder)->materialize_component(holder->owner));
				} catch (const std::exception&) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Reference to a component of a value that is no longer a vector");
				}
			}
			if (holder->object_view) {
				if (holder->owner_gone()) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Reference to a destroyed object");
				}
				cur = holder->cell();
				continue;
			}
			// unreachable: every factory sets a mode
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Null reference");
		}
		return script_value(*cur);
	}
	// The storage a name's cell stands for: the cell, or what its reference names, a removed element or entry the language's error
	inline checked_result<script_value*> ref_checked_target(script_value& cell) {
		if (const auto* holder = cell.is_reference() ? cell.get_reference_holder() : nullptr; holder && !holder->plain_cell()) {
			auto alive = ref_checked_deref(cell);
			if (!alive) { return alive.error_value(); }
		}
		return &cell.deref();
	}

	// C++ property reference mint - the bare name, this.name and obj.name spellings on
	// every receiver kind (hybrid layer, plain wrapper, raw handle). A member-pointer
	// property the cpp_bound box decodes binds the MEMBER ITSELF (CPP-MEMBER) unless a
	// script _get_/_set_ override sits in the chain; everything else binds through the
	// accessors (PROPERTY). A parallel worker binds through those its region pinned
	// (`region`; none: nothing to bind through), never the member's memory. Never throws.
	inline checked_result<script_value> bind_cpp_property_ref(const script_value& receiver, const cpp_property_site& site,
	                                                          uint64_t member_id, engine* eng, const string_symbolizer* symbolizer,
	                                                          const parallel_method_pin_table* region) {
		if (!site || (!region && symbolizer->frozen())) {
			return ref_non_lvalue_error();
		}
		if (region) { return worker_property_place(*region, receiver, site.getter_id, member_id, eng); }
		class_instance* instance = site.view.instance.get();
		if (instance && instance->script_layer_retired()) {
			return checked_result<script_value>(make_error_code(runtime_error_code::script_layer_retired),
				"Script layer '{0}' was detached (script_layer_detach, or a move to another engine): this handle no longer reaches its object",
				site.view.def->get_type_id());
		}
		const auto* member = site.accessor_class ? site.accessor_class->get_property_member_accessor(member_id) : nullptr;
		if (member && !cpp_property_has_script_override(site)) {
			void* address = nullptr;
			try {
				address = member->address(receiver);
			} catch (const std::exception&) {
				address = nullptr;
			}
			if (!address) {
				return ref_non_lvalue_error();
			}
			return script_value::make_cpp_member_reference(receiver, pin_cpp_object(receiver, instance), address,
			                                               member->size_and_sign, member->semantic_index, member_id, eng);
		}
		return script_value::make_property_reference(receiver, member_id, eng);
	}

	inline checked_result<script_value> bind_cpp_property_ref(const script_value& receiver, uint64_t member_id,
	                                                          engine* eng, const string_symbolizer* symbolizer, const parallel_method_pin_table* region) {
		return bind_cpp_property_ref(receiver, resolve_cpp_property(receiver, member_id, eng), member_id, eng, symbolizer, region);
	}

	// A bare name with no storage of its own: the place of the C++ property `self`, the running method's object or the `this` a lambda captured,
	// has under it (nullopt: it has none)
	inline std::optional<checked_result<script_value>> bind_bare_cpp_property_ref(const script_value* self, uint64_t symbol_id, engine* eng,
	                                                                              const string_symbolizer* symbolizer, const parallel_method_pin_table* region) {
		if (!self || !self->is_object() || self->is_null()) { return std::nullopt; }
		const auto instance = const_cast<script_value*>(self)->get_class_instance();
		if (!instance || !cpp_property_getter_id(instance.get(), symbol_id)) { return std::nullopt; }
		return bind_cpp_property_ref(*self, symbol_id, eng, symbolizer, region);
	}

	// The accessors the region of a parallel worker's code pinned; null on every other thread
	inline const parallel_method_pin_table* region_accessors(const environment* env, const string_symbolizer* symbolizer) {
		return env && symbolizer->frozen() ? env->region_pins() : nullptr;
	}

	// The value of a C++ property a reference chain goes on from
	inline checked_result<script_value> read_cpp_property_link(const script_value& receiver, const cpp_property_site& site, uint64_t member_id,
	                                                           const string_symbolizer* symbolizer, const parallel_method_pin_table* region) {
		if (region) { return call_worker_accessor(*region, receiver, site.getter_id, member_id); }
		if (symbolizer->frozen()) { return ref_non_lvalue_error(); }
		return read_cpp_property_site(receiver, site, /*bind_point*/ true);
	}

	// Caller-frame view for the kernel's base-identifier / this resolution. The
	// interpreter's frames keep slot storage in call_frame; the vm's stage-2 frames keep
	// it in value-stack windows — the view abstracts ONLY the slot read (window_data +
	// window_live set by the vm; resolution never runs script, so the raw window pointer
	// cannot be invalidated by stack growth mid-resolve). Method metadata (is_method /
	// this) stays on call_frame either way.
	struct caller_frame_view {
		call_frame* metadata = nullptr;
		const script_value* window_data = nullptr;
		size_t window_live = 0;

		const script_value* slot(size_t idx) const {
			if (window_data) { return idx < window_live ? window_data + idx : nullptr; }
			return metadata ? metadata->get_local(idx) : nullptr;
		}
		const script_value* this_ptr() const {
			return (metadata && metadata->is_method) ? &metadata->get_this() : nullptr;
		}
		// The class whose code the frame runs. A method frame that keeps no scope of its own runs in its definition's
		// environment, which answers for no class, so its backend states the class; every other frame's environment answers
		const class_definition* access_class = nullptr;
		bool states_access = false;
		const class_definition* access_context(const environment* frame_env) const {
			return states_access ? access_class : frame_env ? frame_env->find_access_context() : nullptr;
		}
	};

	// The storage a bare identifier names at a reference bind point: the caller's frame slot, its member scope (a field or
	// static outranks a same-named global), its environment, a method-lazy caller's receiver field. Null when out of reach;
	// an access failure lands in access_error. field_owner learns the receiver whose field the storage is.
	inline const script_value* ref_identifier_storage(const identifier_expr* ident, const caller_frame_view& caller,
	                                                  environment* caller_env, engine* eng, string_symbolizer* symbolizer,
	                                                  std::optional<checked_result<void>>& base_access_error,
	                                                  class_instance** field_owner = nullptr) {
		if (ident->binding.slot_index != SIZE_MAX) {
			if (const script_value* slot_ptr = caller.slot(ident->binding.slot_index)) {
				return slot_ptr;
			}
		}
		uint64_t symbol_id = ident->symbol_id;
		if (symbol_id == UINT64_MAX) {
			symbol_id = symbolizer->intern(ident->name);
			const_cast<identifier_expr*>(ident)->symbol_id = symbol_id;
		}
		const bool in_region = caller_env && symbolizer->frozen();
		// ::name bases resolve against the GLOBAL env only (a parallel worker's: the root of its own chain)
		if (ident->binding.global_qualified) {
			environment* const program = in_region ? chain_root(caller_env) : eng ? engine_access::get_global_environment(*eng).get() : nullptr;
			return program ? program->get_value_ptr(symbol_id) : nullptr;
		}
		const parallel_method_pin_table* const region = in_region ? caller_env->region_pins() : nullptr;
		// Caller member scope (call_frame stamp): fields/statics outrank globals
		// between the function's own scopes and the definition/global chain
		const auto scope_state = caller.metadata
			? static_cast<member_scope_state>(caller.metadata->scope_state)
			: member_scope_state::none;
		if (scope_state == member_scope_state::instance ||
		    scope_state == member_scope_state::statics) {
			if (caller_env) {
				if (script_value* own = own_scope_lookup(caller_env, caller.metadata->scope_floor, symbol_id)) {
					return own;
				}
			}
			auto member = probe_member_scope(scope_state, caller.metadata->scope_this,
			                                 caller.metadata->scope_static, symbol_id,
			                                 /*want_methods*/ false, region);
			if (member) {
				if (auto access = bare_member_access(member, symbol_id, caller.access_context(caller_env)); !access) {
					base_access_error = std::move(access);
					return nullptr;
				}
			}
			if (member.what == member_probe_hit::kind::cpp_property) { return nullptr; }   // the host object holds it: no global of its name is meant
			if (member.value_ptr) {
				if (field_owner && member.what == member_probe_hit::kind::field) { *field_owner = member.instance; }
				return member.value_ptr;
			}
			if (member_scope_has_method(scope_state, caller.metadata->scope_this,
			                            caller.metadata->scope_static, symbol_id)) {
				return nullptr;   // a member METHOD shadows: never fall past the class scope
			}
			if (caller.metadata->scope_floor) {
				return caller.metadata->scope_floor->get_value_ptr(symbol_id);
			}
			return caller_env ? caller_env->get_value_ptr(symbol_id) : nullptr;
		}
		if (caller_env) {
			if (const script_value* env_ptr = caller_env->get_value_ptr(symbol_id)) {
				return env_ptr;
			}
		}
		// Method-LAZY caller frames carry no method env: bare field names resolve
		// through the frame's receiver (twin of environment::get_value_ptr's
		// method-kind fallback — env-resolved eager frames never reach this)
		if (const script_value* tp = caller.this_ptr()) {
			if (tp->is_object() && !tp->is_null()) {
				if (auto instance = const_cast<script_value*>(tp)->get_class_instance()) {
					script_value& field_ref = instance->get_field(symbol_id, false);
					if (!field_ref.is_invalid()) {
						if (field_owner) { *field_owner = instance.get(); }
						return &field_ref;
					}
					class_definition* declaring = caller.metadata && caller.metadata->is_method ? caller.metadata->scope_static : nullptr;
					return bare_static_cell(declaring, instance->get_class_definition(), symbol_id, region);
				}
			}
		}
		return nullptr;
	}

	// One member step of a reference chain over `cur`, the dereferenced value its base names: the final step's reference (or
	// its error), else nullopt with cur advanced to the member's value. `rooted` pins what a final step mints under the chain's
	// array root; `accessors` are the user accessors that refuse the member.
	template <class Rooted>
	inline std::optional<checked_result<script_value>> ref_member_step(script_value& cur, const member_expr* m, bool is_final,
	                                                                 const caller_frame_view& caller, environment* caller_env, engine* eng,
	                                                                 string_symbolizer* symbolizer, Rooted&& rooted, uint8_t accessors) {
		const uint64_t member_id = m->member_id != UINT64_MAX ? m->member_id : symbolizer->intern(m->member);
		plain_field_note* const note = member_step_note(m, caller_env, symbolizer);
		if (class_instance* plain = note ? ref_plain_script_field(cur, *note) : nullptr) {
			if (is_final) {
				auto ref = plain_field_reference(plain, *note, eng);
				if (!ref) { return ref; }
				return rooted(std::move(ref.value()));
			}
			// the site's slot for this class (ref_plain_script_field proved the class and its epochs), with find_field_value's
			// ladder kept for a field outside the slots
			const uint32_t slot = note->slot;
			script_value* field_value = slot != class_definition::k_no_field_slot ? plain->field_slot_value(slot) : plain->find_field_value(member_id);
			if (!field_value) {
				return ref_non_lvalue_error();
			}
			auto derefed = ref_checked_deref(*field_value);
			if (!derefed) { return derefed; }
			cur = std::move(derefed.value());
			return std::nullopt;
		}
		// Binder .property() members bind on every receiver kind (a same-named
		// script field shadows: getter_id 0 keeps the FIELD path below); a
		// non-final property step reads through a native getter only
		auto property = resolve_cpp_property(cur, member_id, eng);
		if (property.view.def && property.view.def->chain_has_nonpublic()) [[unlikely]] {
			// Access enforcement at the bind site: the ref is minted in the CALLER's
			// context, so a private field can't escape by-reference either
			auto access_ok = enforce_member_access(property.view.def, member_id, caller.access_context(caller_env));
			if (!access_ok) { return access_ok.error_value(); }
		}
		if (property) {
			const parallel_method_pin_table* const region = region_accessors(caller_env, symbolizer);
			if (is_final) {
				return bind_cpp_property_ref(cur, property, member_id, eng, symbolizer, region);
			}
			auto read = read_cpp_property_link(cur, property, member_id, symbolizer, region);
			if (!read) { return read; }
			auto derefed = ref_checked_deref(read.value());   // a map entry's half is a reference
			if (!derefed) { return derefed; }
			cur = std::move(derefed.value());
			return std::nullopt;
		}
		auto instance = property.view.instance;
		if (!instance) {
			return ref_non_lvalue_error();   // raw C++ handles without such a property, non-objects: not supported
		}
		script_value* field_value = instance->find_field_value(member_id);
		if (!field_value || !ref_field_is_script_backed(instance, member_id)) {
			return ref_non_lvalue_error();
		}
		if (!ref_field_has_user_accessor(instance, member_id, symbolizer)) {
			if (note) { ref_note_plain_script_field(property.view.def, *note, member_id); }
		} else if (ref_field_has_user_accessor(instance, member_id, symbolizer, accessors)) {
			return ref_non_lvalue_error();
		}
		if (is_final) {
			if (field_value->is_reference()) {
				// Field already holds a reference: share its holder (matches
				// set_field's write-through semantics)
				return script_value(*field_value);
			}
			// DECLARED field type wins as the constraint (typed fields enforce like
			// locals; 'var' declares any and stays unconstrained); undeclared ('auto')
			// fields fall back to the bind-time value tag
			type_info_ptr tag = nullptr;
			if (const class_definition* field_class_def = instance->get_class_definition()) {
				tag = field_class_def->get_field_declared_type(member_id);
			}
			if (!tag) {
				tag = field_value->get_type_info();
			}
			type_info_ptr constraint = nullptr;
			if (tag && tag->base_type != script_value_type::jai_any_type &&
			    tag->base_type != script_value_type::jai_null_type) {
				constraint = tag;
			}
			return rooted(script_value::make_field_reference(instance, member_id, eng, std::move(constraint), *field_value));
		}
		auto derefed = ref_checked_deref(*field_value);
		if (!derefed) { return derefed; }
		cur = std::move(derefed.value());
		return std::nullopt;
	}

	// The receiver a bind point's `this` names: the caller's method frame, else the `this` a lambda or nested function captured
	inline const script_value* ref_this_storage(const caller_frame_view& caller, environment* caller_env, string_symbolizer* symbolizer) {
		const script_value* this_ptr = caller.this_ptr();
		return this_ptr || !caller_env ? this_ptr : caller_env->get_value_ptr(symbolizer->get_this_id());
	}

	// `this` bound by reference is the object (C++'s *this), as `T& self = this;` binds it: a receiver reached through a handle names
	// the handle's object
	JAI_NOINLINE inline checked_result<script_value> this_object_reference(const caller_frame_view& caller, environment* caller_env, engine* eng,
	                                                                       string_symbolizer* symbolizer) {
		const script_value* self = ref_this_storage(caller, caller_env, symbolizer);
		if (!self) { return ref_non_lvalue_error(); }
		if (self->is_reference()) { return script_value(*self); }
		const type_info* tag = self->type_info_raw();
		if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) { return script_value::make_object_view(*self, eng); }
		return script_value::make_cell_reference(script_value(*self), eng);
	}

	// Binds a field/subscript/chain lvalue argument to a reference parameter. Resolution
	// is pure pointer/value chasing over already-evaluated state - it never runs script,
	// never throws, and never mutates the instance (a NATIVE property getter may run for
	// a non-final property step). Bindability = a binder .property() member (CPP-MEMBER /
	// PROPERTY mint, every receiver kind) or an INSTANCE fields_ node (find_field_value,
	// never has_field/get_field: those consult class defaults and lazy-insert) whose
	// declaring class is script-side (ref_field_is_script_backed). Script-class fields
	// qualify, while computed
	// script properties (a user _get_/_set_ in the chain) keep the non-lvalue error.
	// Field refs pin the instance, element refs pin the vector; typed fields/elements
	// carry their current tag as the assign-through constraint. Who writes a part of the last member's value, or nothing,
	// asks its getter alone: that member is read, never replaced.
	inline checked_result<script_value> resolve_ref_lvalue(const expression* arg, const caller_frame_view& caller,
	                                                       environment* caller_env,
	                                                       engine* eng, string_symbolizer* symbolizer,
	                                                       uint8_t accessors = class_definition::k_user_accessors) {
		// Collect steps outermost-first; applied base-first (reverse)
		const expression* inline_steps[8];
		std::vector<const expression*> heap_steps;
		size_t step_count = 0;
		const expression* base = arg;
		while (base) {
			const node_type t = base->get_type();
			if (t == node_type::member_expr && !static_cast<const member_expr*>(base)->is_static) {
				if (step_count < 8) { inline_steps[step_count] = base; } else { heap_steps.push_back(base); }
				++step_count;
				base = static_cast<const member_expr*>(base)->object.get();
			} else if (t == node_type::binary_expr) {
				if (step_count < 8) { inline_steps[step_count] = base; } else { heap_steps.push_back(base); }
				++step_count;
				base = static_cast<const binary_expr*>(base)->left.get();
			} else if (t == node_type::cast_expr && static_cast<const cast_expr*>(base)->by_reference && step_count > 0) {
				if (step_count < 8) { inline_steps[step_count] = base; } else { heap_steps.push_back(base); }
				++step_count;
				base = static_cast<const cast_expr*>(base)->operand.get();
			} else {
				break;
			}
		}
		if (!base || step_count == 0) {
			return base && base->get_type() == node_type::this_expr ? this_object_reference(caller, caller_env, eng, symbolizer) : ref_non_lvalue_error();
		}
		auto step_at = [&](size_t i) -> const expression* {
			return i < 8 ? inline_steps[i] : heap_steps[i - 8];
		};

		std::optional<checked_result<void>> base_access_error;   // a bare base out of reach (bare_member_access)
		auto resolve_identifier_ptr = [&](const identifier_expr* ident) -> const script_value* {
			return ref_identifier_storage(ident, caller, caller_env, eng, symbolizer, base_access_error);
		};

		// A bare C++ property as the chain's BASE (f(child.x) inside a hybrid method): no
		// cell to point at, so the caller's member scope reads it through a native getter
		auto bare_property_base = [&](const identifier_expr* ident) -> checked_result<script_value> {
			const auto scope_state = caller.metadata
				? static_cast<member_scope_state>(caller.metadata->scope_state)
				: member_scope_state::none;
			if (scope_state != member_scope_state::instance || !caller.metadata->scope_this ||
			    ident->binding.global_qualified) {
				return ref_non_lvalue_error();
			}
			const parallel_method_pin_table* const region = region_accessors(caller_env, symbolizer);
			auto member = probe_member_scope(scope_state, caller.metadata->scope_this, nullptr,
			                                 ident->symbol_id, /*want_methods*/ false, region);
			if (member.what != member_probe_hit::kind::cpp_property) {
				return ref_non_lvalue_error();
			}
			const script_value& receiver = *caller.metadata->scope_this;
			return read_cpp_property_link(receiver, resolve_cpp_property(receiver, ident->symbol_id, eng), ident->symbol_id, symbolizer, region);
		};

		script_value cur(std::monostate{}, eng);
		const script_value* base_slot = nullptr;   // a boxed local's cell: what the chain mints keeps it alive
		// the container the chain stands in when the base is a declared container reference over an untyped container: its declared type,
		// which each element the chain touches is held to and each reference it mints carries (detail/element_access.hpp)
		const type_info* untyped_declared = nullptr;
		if (base->get_type() == node_type::identifier_expr) {
			const auto* ident = static_cast<const identifier_expr*>(base);
			const script_value* base_ptr = resolve_identifier_ptr(ident);
			base_slot = base_ptr;
			if (base_access_error) { return base_access_error->error_value(); }
			if (!base_ptr) {
				auto read = bare_property_base(ident);
				if (!read) { return read; }
				cur = std::move(read.value());
			} else {
				auto derefed = ref_checked_deref(*base_ptr);
				if (!derefed) { return derefed; }
				cur = std::move(derefed.value());
			}
		} else if (base->get_type() == node_type::member_expr) {   // C::o, ns::o
			const auto cell = caller_env ? static_member_lvalue(*eng, static_cast<const member_expr*>(base), *caller_env, *symbolizer, caller.access_context(caller_env)) : std::nullopt;
			if (!cell) { return ref_non_lvalue_error(); }
			if (!*cell) { return cell->error_value(); }
			base_slot = cell->value();
			auto derefed = ref_checked_deref(*base_slot);
			if (!derefed) { return derefed; }
			cur = std::move(derefed.value());
		} else {   // this_expr
			const script_value* this_ptr = ref_this_storage(caller, caller_env, symbolizer);
			if (!this_ptr) {
				return ref_non_lvalue_error();
			}
			auto derefed = ref_checked_deref(*this_ptr);
			if (!derefed) { return derefed; }
			cur = std::move(derefed.value());
		}

		// The outermost array a non-final subscript descended into: every reference minted
		// below it counts in that array's live_elem_refs (parallel forks prove exclusivity
		// from the declared type when it is zero)
		strong_ptr<script_array> chain_root;
		strong_ptr<script_array> chain_parent;   // the array whose element holds the object the next member steps read (no handle between)
		size_t chain_parent_index = SIZE_MAX;
		auto rooted = [&chain_root, &chain_parent, &chain_parent_index, base_slot](script_value ref) -> checked_result<script_value> {
			if (chain_root) { script_value::pin_element_root(ref, chain_root, chain_parent, chain_parent_index); }
			if (base_slot && base_slot->is_reference()) { script_value::pin_root_cell(ref, *base_slot); }
			return ref;
		};
		if (base_slot && base_slot->is_reference()) {
			if (const type_info* stamped = base_slot->type_info_raw(); stamped && stamped->declared_referent && &base_slot->deref_elements() == base_slot) [[unlikely]] {
				untyped_declared = &untyped_referent_declared(*base_slot);
			}
		}
		// a base that is itself a view of an element (a reference parameter or loop variable over arr[i]) roots the chain there
		if (const auto* base_view = base_slot && base_slot->is_reference() ? base_slot->get_reference_holder() : nullptr;
		    base_view && !base_view->range_cursor && !cur.is_shared_ptr_type() && !cur.is_weak_ptr_type()) {
			if (base_view->container) {
				chain_root = base_view->elem_root ? base_view->elem_root : base_view->container;
				chain_parent = base_view->container;
				chain_parent_index = base_view->container_index;
			} else if (base_view->elem_parent) {
				chain_root = base_view->elem_root;
				chain_parent = base_view->elem_parent;
				chain_parent_index = base_view->elem_parent_index;
			}
		}
		for (size_t i = step_count; i-- > 0;) {
			const bool is_final = (i == 0);
			const expression* step = step_at(i);
			if (step->get_type() == node_type::cast_expr) {
				const auto* c = static_cast<const cast_expr*>(step);
				if (cur.is_null() || !reference_binding_admits(c->target.get(), cur, eng)) {
					return cast_error(cur, *c, symbolizer);
				}
				continue;
			}
			if (step->get_type() == node_type::member_expr) {
				if (auto done = ref_member_step(cur, static_cast<const member_expr*>(step), is_final, caller, caller_env, eng, symbolizer, rooted,
				                                is_final ? accessors : class_definition::k_user_getter)) {
					return std::move(*done);
				}
				if (chain_parent && (cur.is_shared_ptr_type() || cur.is_weak_ptr_type())) { chain_parent.reset(); }   // past a handle: the pointee
			} else {
				const auto* b = static_cast<const binary_expr*>(step);
				script_value key(std::monostate{}, eng);
				if (b->right->get_type() == node_type::literal_expr) {
					key = static_cast<const literal_expr*>(b->right.get())->value;
				} else {
					const script_value* index_ptr = resolve_identifier_ptr(static_cast<const identifier_expr*>(written_right(*b)));
					if (!index_ptr) {
						return ref_non_lvalue_error();
					}
					auto index_derefed = ref_checked_deref(*index_ptr);
					if (!index_derefed) { return index_derefed; }
					key = std::move(index_derefed.value());
				}
				if (cur.is_map()) {
					// an existing entry only: a reference binding reads the map, and a read never inserts
					const strong_ptr<script_map> map_storage = cur.get_map_storage();
					if (untyped_declared) [[unlikely]] {
						if (const type_info_ptr key_type = untyped_declared->key_type(); key_type && key_type->base_type != script_value_type::jai_any_type &&
						    map_key_off_kind(key.deref(), *key_type) && !map_key_admits(key.deref(), *key_type, eng)) {
							return checked_result<script_value>(element_type_error(symbolizer, runtime_error_code::map_key_type_mismatch, "Cannot use '{0}' as a key of type '{1}'", key.deref(), key_type));
						}
					}
					auto entry = map_storage->find(key);
					if (entry == map_storage->end()) {
						return ref_non_lvalue_error();
					}
					script_value& value_ref = const_cast<script_value&>(entry->second);
					const type_info* entry_declared = untyped_declared;
					if (untyped_declared) [[unlikely]] {
						hold_declared_entry(*untyped_declared, entry->first, entry->second, eng);
						untyped_declared = untyped_chain_next(*untyped_declared);
					}
					if (!is_final) {
						auto derefed = ref_checked_deref(value_ref);
						if (!derefed) { return derefed; }
						cur = std::move(derefed.value());
						chain_parent.reset();
						continue;
					}
					if (value_ref.is_reference()) {
						return script_value(value_ref);
					}
					if (entry_declared) [[unlikely]] {
						const type_info_ptr value_type = declared_element_type(*entry_declared);
						script_value minted = script_value::make_map_entry_reference(map_storage, entry->first, &value_ref, eng, value_type);
						declare_untyped_element_reference(minted, value_type, eng);
						return rooted(std::move(minted));
					}
					auto map_type_info = cur.get_type_info();
					return rooted(script_value::make_map_entry_reference(map_storage, entry->first, &value_ref, eng,
						map_type_info ? map_type_info->value_type() : nullptr));
				}
				// is_int (not raw index) so a bound-int index stays a valid lvalue index
				if (!cur.is_array() || !key.is_int()) {
					return ref_non_lvalue_error();   // strings keep the non-lvalue error
				}
				const script_int index = key.unchecked_as_int();
				auto storage = cur.get_array_storage();
				if (index < 0 || static_cast<size_t>(index) >= storage->size()) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Reference to a removed array element");
				}
				if (untyped_declared) [[unlikely]] {
					hold_declared_element(*untyped_declared, storage->get(static_cast<size_t>(index), eng), eng);
					if (is_final) {
						const type_info_ptr element_type = declared_element_type(*untyped_declared);
						script_value minted = script_value::make_element_reference(storage, static_cast<size_t>(index), eng, element_type);
						declare_untyped_element_reference(minted, element_type, eng);
						return rooted(std::move(minted));
					}
					untyped_declared = untyped_chain_next(*untyped_declared);
				}
				if (is_final) {
					// typed nodes: elements are never references, straight to the mint
					if (!storage->is_typed()) {
						script_value& element = storage->values()[static_cast<size_t>(index)];
						if (element.is_reference()) {
							return script_value(element);
						}
					}
					auto array_type_info = cur.get_type_info();
					type_info_ptr element_type = array_type_info ? array_type_info->element_type() : nullptr;
					return rooted(script_value::make_element_reference(storage, static_cast<size_t>(index), eng, element_type));
				}
				if (!chain_root) { chain_root = storage; }
				if (storage->is_typed()) {
					// no element cell: a boxed read (an object slot's handle) carries the chain on
					cur = storage->get(static_cast<size_t>(index), eng);
					chain_parent = cur.is_shared_ptr_type() || cur.is_weak_ptr_type() ? strong_ptr<script_array>() : storage;
					chain_parent_index = static_cast<size_t>(index);
					continue;
				}
				auto derefed = ref_checked_deref(storage->values()[static_cast<size_t>(index)]);
				if (!derefed) { return derefed; }
				cur = std::move(derefed.value());
				chain_parent = cur.is_shared_ptr_type() || cur.is_weak_ptr_type() ? strong_ptr<script_array>() : storage;
				chain_parent_index = static_cast<size_t>(index);
			}
		}
		return ref_non_lvalue_error();   // unreachable: step_count >= 1
	}

	inline bool is_weak_handle(const script_value& v) noexcept {   // a weak_ptr slot that holds null tells it by its tag
		return v.raw_storage_index() == script_value::TYPEID_WEAK_PTR || (v.type_info_raw() && v.type_info_raw()->base_type == script_value_type::jai_weak_ptr_type);
	}
	inline bool is_resettable_handle(const script_value& v) noexcept {
		return is_weak_handle(v) || names_handle_type(v.type_info_raw());
	}
	// `v == null` for what a ?? b tests: a null, an empty weak_ptr, one whose object is gone
	inline bool holds_nothing(const script_value& v) {
		return v.raw_storage_index() == script_value::TYPEID_WEAK_PTR ? v.get_weak_ptr().expired() : v.is_null();
	}

	// `link` gave a value and no place, which says it is a part of a temporary: every link down to what a call, a construction or an operator made is
	// asked for its place (stamp_place_read)
	inline bool part_by_value(const expression* link) {
		if (!read_chain_link(link)) { return false; }
		for (; read_chain_link(link); link = link_base(link)) {
			if (link->get_type() == node_type::member_expr) {
				const auto* m = static_cast<const member_expr*>(link);
				if (!m->place_read || m->is_arrow) { return false; }
			} else if (const auto* element = static_cast<const binary_expr*>(link); element->left_receiver || element->transient_element_read) {
				return false;
			}
		}
		return gives_temporary(link);
	}

	// A stamped member read (member_expr::place_read) whose base evaluated to a reference, a handle or an object read by value
	// (`(c ? this : m).name`): the reference the chain's member step mints over the referent, pinned under the array the base names; else a
	// non-reference and the ordinary read. An argument's keeps a call's handle where the full expression does not (`kept_handles`), as C++ keeps
	// the temporary for the call; any other owns nothing, so a member of an object nothing but the full expression holds (itself, or the
	// temporary the object is a part of) is read as a value. A written one names a string or a handle alone
	inline checked_result<script_value> evaluated_member_reference(const script_value& object, const member_expr* m, const caller_frame_view& caller,
	                                                               environment* caller_env, engine* eng, string_symbolizer* symbolizer, size_t kept_handles = 0) {
		script_value none(std::monostate{}, eng);
		const bool argument = (m->place_read & member_expr::place_read_argument) == member_expr::place_read_argument;
		const bool written = (m->place_read & member_expr::place_read_written) != 0;
		const auto* holder = object.is_reference() ? object.get_reference_holder() : nullptr;
		script_value cell(std::monostate{}, eng);
		if (!holder) {
			const bool handle = object.is_shared_ptr_type(), by_handle = handle && (!symbolizer->frozen() || (m->place_read & member_expr::place_read_container));
			if ((handle && !by_handle && !written) || object.raw_storage_index() != script_value::TYPEID_OBJECT) { return none; }
			if (argument && by_handle) {
				if (kept_handles == 0) { cell = script_value::make_cell_reference(script_value(object), eng); }
			} else {
				const auto& held = object.unchecked_object_handle();
				const long only = written ? 1 : 1 + static_cast<long>(kept_handles);
				if (static_cast<long>(held.use_count()) == only && held->object_use_count() == (held->is_instance() ? only : 1)) { return none; }
				if (!written && !handle && part_by_value(m->object.get())) { return none; }
			}
		}
		auto value = ref_checked_deref(object);
		if (!value) { return none; }
		const bool rootless = !holder || holder->range_cursor;
		const strong_ptr<script_array> root = rootless ? strong_ptr<script_array>() : holder->elem_root ? holder->elem_root : holder->container;
		const bool handle = value.value().is_shared_ptr_type() || value.value().is_weak_ptr_type();
		const strong_ptr<script_array> parent = handle || rootless ? strong_ptr<script_array>() : holder->container ? holder->container : holder->elem_parent;
		const size_t parent_index = rootless ? SIZE_MAX : holder->container ? holder->container_index : holder->elem_parent_index;
		const auto kept = holder ? holder->root_cell : strong_from_object(cell.get_reference_holder());
		auto rooted = [&root, &parent, parent_index, &kept, argument](script_value ref) -> checked_result<script_value> {
			if (root) { script_value::pin_element_root(ref, root, parent, parent_index); }
			if (auto* minted = argument && kept ? ref.get_reference_holder() : nullptr; minted && !minted->plain_cell()) { minted->root_cell = kept; }
			return ref;
		};
		auto bound = ref_member_step(value.value(), m, true, caller, caller_env, eng, symbolizer, rooted,
		                             m->place_read & member_expr::place_read_bound ? class_definition::k_user_accessors : class_definition::k_user_getter);
		if (!bound || (!*bound && (written || bound->error() == make_error_code(runtime_error_code::invalid_reference)))) { return none; }
		if (written) {
			const script_value& held = bound->value().deref();
			if (!held.is_string() && !held.is_utf8_string() && !is_resettable_handle(held)) { return none; }
		}
		return std::move(*bound);
	}

	// What a T& function returns by evaluation, an element or a member of one, whatever its keys: the variable its chain starts at lives as long as the
	// reference, as resolve_ref_lvalue's chains keep theirs. A component keeps it through its vector's reference
	inline void keep_returned_variable(script_value& reference, const expression* chain, const caller_frame_view& caller, environment* caller_env,
	                                   engine* eng, string_symbolizer* symbolizer) {
		auto* reached = reference.is_reference() ? reference.get_reference_holder() : nullptr;
		if (reached && reached->component_base) { reached = reached->component_base.get(); }
		const expression* start = chain_start(chain);
		if (!reached || reached->plain_cell() || reached->root_cell || start->get_type() != node_type::identifier_expr) { return; }
		std::optional<checked_result<void>> out_of_reach;
		const script_value* variable = ref_identifier_storage(static_cast<const identifier_expr*>(start), caller, caller_env, eng, symbolizer, out_of_reach);
		auto* cell = variable && variable->is_reference() ? const_cast<script_value*>(variable)->get_reference_holder() : nullptr;
		if (cell && cell->plain_cell()) { reached->root_cell = strong_from_object(cell); }
	}

	// ---- Constrained store-through enforcement ----
	// An element reference runs the direct subscript store's kernel and a field reference the direct field store's table:
	// the same store passes or fails with one text whether spelled directly or through a bound ref.

	// engine.cpp: subclass admission walk (same symbol as container_enforce.hpp)
	bool class_derives_from(engine* eng, uint64_t derived_id, uint64_t base_id);

	JAI_NOINLINE inline checked_result<void> ref_element_error(string_symbolizer* symbolizer, const script_value& value, type_info_ptr constraint) {
		uint64_t value_type_id = symbolizer->intern(container_value_type_name(value));
		uint64_t expected_type_id = symbolizer->intern(type_info_display_name(constraint));
		return checked_result<void>(make_error_code(runtime_error_code::array_element_type_mismatch),
			"Cannot assign '{0}' to element of type '{1}'", value_type_id, expected_type_id);
	}

	// The source a replacing store writes: the store's own copy, or the source itself when the store may take it and it is a
	// temporary container (container_moves_in)
	inline script_value store_source(script_value& value, const type_info* declared, bool take) {
		if (take && container_moves_in(value)) { return std::move(value); }
		return copy_unless_converted(value, declared);
	}

	// A field reference stores what the direct field store stores, with its text; script_threw as typed_store_convert sets it
	template <bool Take = false>
	inline checked_result<script_value> ref_field_store(const auto& holder, script_value& value, engine* eng, bool* script_threw) {
		if (holder.field_gone()) {
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), holder.field_gone_text());
		}
		const class_definition* owner = holder.owner_instance ? holder.owner_instance->get_class_definition() : nullptr;
		if (holder.owner_instance && holder.container_element_type &&
		    holder.container_element_type->base_type == script_value_type::jai_object_type) {
			if (const script_value* current = holder.field_cell()) {
				if (auto assigned = user_assign_operator(*current, value, eng, holder.container_element_type.get())) {
					if (!*assigned) { return assigned->error_value(); }
					current = holder.field_cell();   // the operator may have run code that moved the fields
					return current ? *current : script_value(std::monostate{}, eng);
				}
			}
		}
		return field_store_convert(store_source(value, holder.container_element_type.get(), Take), holder.container_element_type, eng,
		                           holder.field_id == UINT64_MAX ? 0 : holder.field_id, owner, false, script_threw);
	}

	JAI_NOINLINE inline error_propagator ref_return_mismatch(string_symbolizer* symbolizer, const script_value& actual, const type_info& return_type) {
		uint64_t got = symbolizer->intern(container_value_type_name(actual));
		uint64_t want = symbolizer->intern(return_type.type_name);
		return error_propagator{make_error_code(runtime_error_code::type_mismatch),
			"Cannot return reference to '{0}' from a function returning '{1}'", got, want};
	}

	// Typed reference-return epilogue (int& f() / -> auto&): the result passes through
	// as the reference HANDLE - the cell/element/field/map-entry pin is the lifetime,
	// so a returned reference outliving its frame is legal. Non-reference results
	// reject (a reference cannot bind a temporary). A T& of a class T over a handle names the
	// handle's object, as `T& r = h;` does. A declared referent type must match
	// the referent's current base type (no conversion can apply through a reference;
	// null referents pass - typed object refs stay nullable like typed fields do).
	inline checked_result<script_value> ref_return_pass_through(script_value&& result, type_info_ptr return_type,
	                                                            string_symbolizer* symbolizer, engine* eng) {
		if (result.holds_place()) { result.mint_place(); }   // the reference leaves the frames its place holds for
		if (!result.is_reference()) {
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference),
				"Function with reference return type must return an lvalue reference");
		}
		type_info_ptr referent = return_type->type_params.empty() ? nullptr : return_type->type_params[0];
		if (referent && referent->base_type != script_value_type::jai_any_type &&
		    referent->base_type != script_value_type::jai_null_type &&
		    referent->type_name != "auto") {
			if (!reference_binding_admits(referent.get(), result, eng)) {
				return ref_return_mismatch(symbolizer, result.deref(), *return_type);
			}
			if (const auto* const holder = result.get_reference_holder(); !holder->property && holder->container_element_type.get() != referent.get()) {
				(void)bind_handle_object(result, referent.get(), eng);   // a null handle passes on: its reader names the call
			}
		}
		return std::move(result);
	}

	// Write-through for a (pre-converted) value: TYPED elements store into the raw
	// buffer (a mutable deref would hand back the holder SCRATCH and the write would be
	// silently lost); every other mode keeps the exact deref()= line. Bounds text
	// matches deref's own re-resolve error.
	inline void ref_write_through(script_value& refLocal, script_value&& v) {
		if (refLocal.holds_place()) {   // its caller's slot holds the object while the old value goes
			if ((refLocal.place_record()->is_element() && !refLocal.place_record()->entry) || refLocal.place_record()->object_gone()) {
				refLocal.mint_place();
			} else {
				refLocal.deref() = std::move(v);
				return;
			}
		}
		const auto* holder = refLocal.get_reference_holder();
		if (holder && (holder->property || holder->component_base)) [[unlikely]] {
			// CPP-MEMBER writes the box's memory (a deref()= would replace the box and
			// detach); PROPERTY runs the setter and COMPONENT the component store (their deref is a scratch)
			refLocal.assign_through(std::move(v));
			return;
		}
		if (holder && holder->field_gone()) { throw runtime_error(holder->field_gone_text()); }
		if (holder && holder->object_view) {   // the object's own assignment, never a rebind of the reference
			refLocal.assign_through(std::move(v));
			return;
		}
		if (holder && holder->typed_element()) {
			if (holder->container_index >= holder->container->size()) {
				throw runtime_error(holder->element_gone_text());
			}
			holder->container->set(holder->container_index, std::move(v));
			return;
		}
		const auto held = holder ? holder->owner_weak.lock() : decltype(holder->owner_weak.lock())();   // the old value may let the object go
		refLocal.deref() = std::move(v);
	}

	// What a store through a reference copied for it, unless the copy constructor threw: the referent keeps its value
	inline void ref_write_copied(script_value& refLocal, script_value&& stored, engine* eng) {
		if (!plain_element(stored) && eng && engine_access::backend_unwinding(*eng)) [[unlikely]] { return; }
		ref_write_through(refLocal, std::move(stored));
	}

	// A store into a variable's own storage (a cell's value, a frame slot) obeys the variable's declared type: the assignment
	// table and its text (the slot-less shape unless the caller names the slot, a store through `int& r`)
	// Take: the store takes a temporary container (store_source)
	// storage_of(): the storage, found again after a conversion or an assignment ran script, which moves the VM's value stack
	template <bool Take = false, class StorageOf, class SiteFn>
	inline checked_result<void> variable_store_with(const StorageOf& storage_of, script_value& value, engine* eng, SiteFn&& site_of) {
		script_value& storage = storage_of();
		assert(!(eng && engine_access::backend_unwinding(*eng)) && "a variable is stored through a reference while a throw unwinds");
		bool script_threw = false;   // a conversion that threw leaves the variable as it was
		if (storage.raw_storage_index() == script_value::TYPEID_CPP_BOUND) [[unlikely]] {   // a host-bound variable (add_global_ref): the C++ memory
			auto stored = typed_store_convert(copy_unless_converted(value.deref(), storage.type_info_raw()), storage.get_type_info(), eng, site_of, &script_threw);
			if (!stored) { return stored.error_value(); }
			if (script_threw) [[unlikely]] { return {}; }
			storage_of().assign_through(stored.value());
			return {};
		}
		type_info_ptr tag = storage.get_type_info();
		if (tag && tag->base_type == script_value_type::jai_shared_ptr_type && !tag->dynamic_pointee &&
			(value.raw_storage_index() == script_value::TYPEID_NULL ||
			 (value.raw_storage_index() == script_value::TYPEID_OBJECT && value.type_info_raw() == tag.get()))) {
			// a handle tagged with the slot's exact type (or null) shares as it is; a reference operand takes the path below
			script_value result = value;
			result.set_type_info(tag);
			storage = std::move(result);
			return {};
		}
		if (slot_value_assign_candidate(storage)) {   // the held object decides
			if (auto stored = slot_value_assign(storage, value, eng)) {
				if (!*stored) { return stored->error_value(); }
				if (stored->value() == value_store::rebind) {
					script_value v = store_source(value, nullptr, Take);
					var_stamp(v, nullptr, eng);
					storage = std::move(v);
				}
				return {};
			}
		}
		if (tag && var_slot(tag.get())) {   // a var stays a var (a typed array keeps its element type)
			script_value v = store_source(value, nullptr, Take);
			var_stamp(v, tag, eng);
			storage = std::move(v);
			return {};
		}
		if (tag && tag->base_type == script_value_type::jai_object_type) {
			script_value object = storage;
			if (auto assigned = user_assign_operator(object, value, eng, tag.get())) {   // the slot's class: its converting constructor takes the source
				if (!*assigned) { return assigned->error_value(); }
				keep_assigned_tag(storage_of(), object);
				return {};
			}
		}
		if (tag && tag->base_type != script_value_type::jai_reference_type) {
			// the value copy first (value semantics: an array store never aliases its source), then the variable's table
			auto stored = typed_store_convert(store_source(value, tag.get(), Take), tag, eng, site_of, &script_threw);
			if (!stored) { return stored.error_value(); }
			if (script_threw) [[unlikely]] { return {}; }
			script_value v = std::move(stored.value());
			v.set_type_info(tag);
			storage_of() = std::move(v);
			return {};
		}
		storage = store_source(value, nullptr, Take);
		return {};
	}
	inline checked_result<void> variable_store(script_value& storage, script_value& value, engine* eng, slot_site site = {}) {
		return variable_store_with([&storage]() -> script_value& { return storage; }, value, eng, [site]() { return site; });
	}

	// The declared type of a reference (`int& r = v`, cast<int&>(v)): null for var&/auto& and every minted reference
	inline type_info* ref_declared_type(const script_value& ref) {
		const type_info* t = ref.type_info_raw();
		return t ? t->declared_referent : nullptr;
	}

	// The type the storage behind the reference holds its values to (null: none it tells)
	inline const type_info* ref_enforced_type(const script_value& ref) {
		if (ref.holds_place() && ref.place_record()->is_element()) { return ref.place_record()->elem_declared; }   // a mint's holder would say no more
		if (const auto* place = ref_settled_place(ref)) { return place_enforced_type(place); }
		const auto* holder = ref.get_reference_holder();
		if (!holder || holder->property || holder->component_base) { return nullptr; }
		return holder->container_element_type ? holder->container_element_type.get() : holder->plain_cell() ? holder->cell()->type_info_raw() : nullptr;
	}

	// The storage behind the reference applies T's table itself (a typed element of T's kind, a variable declared T): the declared
	// type adds nothing, and the storage's own rule and text stand
	inline bool ref_storage_enforces(const script_value& ref, const type_info* declared) {
		const type_info* const enforced = ref_enforced_type(ref);
		if (!enforced || var_slot(enforced)) { return false; }
		const uint8_t kind = declared_ref_kind(declared);
		return kind && kind != 0xFF && declared_ref_kind(enforced) == kind;
	}

	// An element, a map entry or a field its container or class declares no type for is a var's storage: the reference carries no
	// constraint then, and what the value there holds now binds no later store
	inline bool ref_names_var_storage(const script_value& ref) {
		const auto* holder = ref.is_reference() ? ref.get_reference_holder() : nullptr;
		return holder && !holder->plain_cell() && !holder->property && !holder->scratch_backed() &&
		       (!holder->container_element_type || var_slot(holder->container_element_type.get()));
	}

	// null or a handle tagged T stored through a shared_ptr<T>& into a variable or field declared exactly T: T's step is the
	// identity (typed_store_convert's handle head) and the storage's own step, the same table, stamps T
	inline bool ref_identity_handle_store(const script_value& ref, const type_info* declared, const script_value& value) {
		if (!declared || declared->base_type != script_value_type::jai_shared_ptr_type || declared->dynamic_pointee) { return false; }
		const size_t vi = value.raw_storage_index();
		if (vi != script_value::TYPEID_NULL && !(vi == script_value::TYPEID_OBJECT && value.type_info_raw() == declared)) { return false; }
		if (const auto* place = ref_settled_place(ref)) { return place_enforced_type(place) == declared; }
		const auto* holder = ref.get_reference_holder();
		if (!holder || holder->property || holder->component_base) { return false; }
		if (holder->owner_instance) { return holder->container_element_type.get() == declared; }
		return !holder->container_element_type && holder->plain_cell() && holder->cell()->type_info_raw() == declared;
	}

	// The value a declared reference names, a variable's cell read directly (no out-of-line dereference)
	inline const script_value& ref_declared_current(const script_value& ref) {
		if (const auto* place = ref_settled_place(ref)) { return place->local ? *place->local : ref.deref(); }
		const auto* holder = ref.get_reference_holder();
		return holder && holder->plain_cell() ? *holder->cell() : ref.deref();
	}

	// what a `T& x = a[i]` declaration judges beyond the view, settled for every element of `node` under `constraint`: a class reference over a
	// class value names the element itself (no handle's object), and the admission (the declaration's c & 2) holds by the storage's own type
	// or kind, or by the array's class: every element is of it or below it
	inline bool element_declaration_settled(const type_info* referent, uint32_t bits, const script_array& node, const type_info* constraint) {
		const bool names_class = referent && referent->base_type == script_value_type::jai_object_type && !referent->type_name.empty();
		if (names_class && (!constraint || constraint->base_type != script_value_type::jai_object_type)) { return false; }
		if (!(bits & 2) || (constraint && constraint == referent)) { return true; }
		if (names_class) {
			if (node.is_inline()) { return node.inline_tag() == referent || node.inline_class()->is_subtype_of(referent->type_name); }
			const auto held = engine_access::get_class_definition(node.owner, constraint->type_name);
			return held && held->is_subtype_of(referent->type_name);
		}
		const uint8_t kind = declared_ref_kind(referent);
		return kind && kind != 0xFF && constraint && !var_slot(constraint) && declared_ref_kind(constraint) == kind;
	}

	// Whether a T& over storage that enforces `enforced` (null: nothing) carries T itself: the storage takes values T does not
	inline bool ref_carries_type(const type_info* declared, const type_info* enforced, engine* eng) {
		if (enforced == declared || declared->base_type == script_value_type::jai_any_type || declared->base_type == script_value_type::jai_reference_type) {
			return false;
		}
		// an enum's slot is declared its name and stamps its values with their int type: either enforces the enum
		if (declared->is_enum && declared->enum_owns(enforced) && !enforced->dynamic_slot) { return false; }
		if (!enforced || var_slot(enforced) || enforced->base_type != declared->base_type) { return true; }
		if (declared->base_type == script_value_type::jai_array_type || declared->base_type == script_value_type::jai_map_type) {   // an array<var> under an array<int>&
			return concrete_reference_type(declared) && !concrete_reference_type(enforced);
		}
		// a class reference narrower than its class slot (Dog& over an Animal) is held to its type as one over a var is
		if (declared->base_type != script_value_type::jai_object_type || declared->type_name.empty() || enforced->type_name == declared->type_name) { return false; }
		const auto slot_class = engine_access::get_class_definition(eng, enforced->type_name);
		return !slot_class || !slot_class->is_subtype_of(declared->type_name);
	}

	// ref_declare over the type the reference's storage enforces (a holder's constraint or its cell's stamp; a place's field type or its
	// local's stamp)
	inline void ref_declare_over(script_value& ref, type_info* declared, const type_info* enforced, engine* eng) {
		if (!ref_carries_type(declared, enforced, eng)) { return; }
		type_info* twin = declared->cached_declared_reference_type;
		ref.set_type_info(twin ? twin : engine_access::get_type_info_declared_reference(*eng, declared));
	}

	// Stamps the declared type where the storage would not already apply T's table (a var, an untyped element), so a store
	// through a reference to typed storage keeps its fast paths; declared is a concrete T (never auto: callers decide that)
	JAI_FORCEINLINE void ref_declare(script_value& ref, type_info* declared, engine* eng) {   // every T& bind asks: its no-op answer stays a few loads
		if (!declared || !ref.is_reference()) { return; }
		const auto* holder = ref.get_reference_holder();
		if (!holder || holder->property || holder->component_base) { return; }
		const type_info* enforced = holder->container_element_type ? holder->container_element_type.get() : holder->plain_cell() ? holder->cell()->type_info_raw() : nullptr;
		if (enforced != declared) { ref_declare_over(ref, declared, enforced, eng); }
	}
	// An object out of a var given as a value (the operand of an operator that only reads) where a shared_ptr<T>& stands: no reference is there whose uses judge it
	inline bool object_at_handle_reference(const type_info* declared, const script_value& given) noexcept {
		return declared && declared->base_type == script_value_type::jai_shared_ptr_type && given.raw_storage_index() == script_value::TYPEID_OBJECT && !holds_handle_or_null(given);
	}
	// A bound T& parameter's declared type; such an object gets the reference a method's argument has
	inline void declare_parameter(script_value& bound, type_info* declared, engine* eng) {
		if (object_at_handle_reference(declared, bound)) { bound = script_value::make_cell_reference(script_value(bound), eng); }
		ref_declare(bound, declared, eng);
	}
	// The declared type is decided at the store: a value already of T's kind passes T's table unchanged, so the storage's own
	// path stores it with no extra work
	inline bool ref_declared_matches(const type_info* declared, const script_value& v) {
		switch (v.raw_storage_index()) {
			case script_value::TYPEID_INT: return declared->base_type == script_value_type::jai_int_type && !declared->is_byte_element();
			case script_value::TYPEID_FLOAT: return declared->base_type == script_value_type::jai_float_type;
			case script_value::TYPEID_BOOL: return declared->base_type == script_value_type::jai_bool_type;
			case script_value::TYPEID_STRING: return declared->base_type == script_value_type::jai_string_type;
			default: return false;
		}
	}

	// The hot form of the store-time decision, from the reference value's own stamp: 0 = no declared type, else whether the value
	// is of another kind than T's
	inline uint8_t ref_declared_kind(const script_value& ref) {
		const type_info* t = ref.type_info_raw();
		return t ? t->declared_kind : uint8_t{0};
	}

	// x op= v through a declared reference whose value has T's kind and keeps it (int op int, float op number, string += string or
	// char): the storage's in-place path applies
	inline bool ref_declared_compound_keeps(uint8_t kind, const script_value& current, const script_value& right, token_type base_op) {
		const size_t ci = current.raw_storage_index();
		const size_t ri = right.raw_storage_index();
		if (kind == script_value::TYPEID_INT) {
			return ci == script_value::TYPEID_INT && ri == script_value::TYPEID_INT;
		}
		if (kind == script_value::TYPEID_STRING) {
			return base_op == token_type::plus && ci == script_value::TYPEID_STRING && (ri == script_value::TYPEID_STRING || ri == script_value::TYPEID_CHAR);
		}
		if (kind == script_value::TYPEID_FLOAT) {
			return ci == script_value::TYPEID_FLOAT && (ri == script_value::TYPEID_INT || ri == script_value::TYPEID_FLOAT) &&
			       (base_op == token_type::plus || base_op == token_type::minus || base_op == token_type::star ||
			        base_op == token_type::slash || base_op == token_type::percent);
		}
		return false;
	}

	// A store through a reference with a declared type T runs T's table first (`var v; int& r = v;
	// r = 2.5` stores int 2), a class T its operator= on the referent; the storage's own rules follow. nullopt when the
	// operator wrote it.
	template <bool Take = false, class SiteFn>
	inline std::optional<checked_result<script_value>> ref_declared_convert_with(const script_value& refLocal, type_info* declared,
	                                                                             script_value& value, engine* eng, SiteFn&& site_of) {
		if (declared->base_type == script_value_type::jai_object_type) {
			auto current = ref_checked_deref(refLocal);
			if (current) {
				const auto* place = ref_settled_place(refLocal);
				const auto* holder = place ? nullptr : refLocal.get_reference_holder();
				const type_info* storage = place ? place->field_declared : holder && holder->container_element_type ? holder->container_element_type.get() : nullptr;
				if (auto assigned = user_assign_operator(current.value(), value, eng, storage, declared)) {
					if (!*assigned) { return checked_result<script_value>(assigned->error_value()); }
					return std::nullopt;
				}
				// T's converting constructor takes the source as its parameter and the referent's object is assigned from the result
				if (auto constructed = converting_copy_assign(current.value(), value, eng, declared, nullptr)) {
					if (!*constructed) { return checked_result<script_value>(constructed->error_value()); }
					return std::nullopt;
				}
			}
		}
		const script_value& plain = value.deref();
		if (ref_declared_matches(declared, plain)) { return script_value(plain); }
		if (Take && container_moves_in(value)) { return typed_store_convert(script_value(std::move(value)), type_info_ptr{declared}, eng, site_of); }
		return typed_store_convert(copy_unless_converted(plain, declared), type_info_ptr{declared}, eng, site_of);
	}
	inline std::optional<checked_result<script_value>> ref_declared_convert(const script_value& refLocal, type_info* declared,
	                                                                        script_value& value, engine* eng, slot_site site = {}) {
		return ref_declared_convert_with(refLocal, declared, value, eng, [site]() { return site; });
	}

	template <bool Take = false, class SiteFn>
	inline checked_result<void> ref_store_through_storage_with(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                           SiteFn&& site_of);
	template <class SiteFn>
	JAI_NOINLINE inline checked_result<void> ref_store_through_storage_taking(script_value& refLocal, script_value& value, engine* eng,
	                                                                          string_symbolizer* symbolizer, SiteFn&& site_of) {
		return ref_store_through_storage_with<true>(refLocal, value, eng, symbolizer, site_of);
	}

	// A store through a reference takes a temporary container into script storage (a variable, an element, a field, a map entry); a
	// host property or component keeps its setter's copy
	JAI_FORCEINLINE bool ref_store_takes(const script_value& refLocal, const script_value& value) {
		if (!container_moves_in(value)) { return false; }
		if (refLocal.holds_place()) { return true; }
		const auto* holder = refLocal.get_reference_holder();
		return !holder || !(holder->property || holder->component_base);
	}

	// A consumed assignment's value through a reference: a copy of what the referent now holds
	inline checked_result<script_value> ref_stored_copy(const script_value& refLocal) {
		auto back = ref_checked_deref(refLocal);
		if (!back) { return back; }
		return clone_for_assignment(back.value());
	}

	// Identifier-assignment through a reference local: unconstrained refs keep today's
	// exact clone-through-deref line; constrained element/field refs enforce like the
	// subscript-assign paths do.
	// name: the reference variable a store names (`ry = v`), so a rejection reads `Cannot assign string to 'ry' (declared int&)`
	// NameOf: the variable's name, read only by a rejection
	// Take: the source is a temporary container the store takes (ref_store_takes), and a taken source leaves `value` the
	// stored container
	template <bool Take, class NameOf>
	inline checked_result<void> ref_store_through_with(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                   type_info* declared_static, uint8_t static_kind, NameOf&& name_of) {
		auto site_of = [&name_of]() { const std::string_view name = name_of(); return slot_site{slot_kind::assignment, name, {}, !name.empty()}; };
		auto read_back = [&]() { if (auto back = ref_checked_deref(refLocal)) { value = std::move(back.value()); } };
		if (const uint8_t kind = static_kind ? static_kind : ref_declared_kind(refLocal);
		    kind && kind != value.deref().raw_storage_index() && !ref_storage_enforces(refLocal, static_kind ? declared_static : ref_declared_type(refLocal)) &&
		    !ref_identity_handle_store(refLocal, static_kind ? declared_static : ref_declared_type(refLocal), value)) [[unlikely]] {
			auto converted = ref_declared_convert_with<Take>(refLocal, static_kind ? declared_static : ref_declared_type(refLocal), value, eng, site_of);
			if (!converted) { return {}; }
			if (!*converted) { return converted->error_value(); }
			if (eng && engine_access::backend_unwinding(*eng)) { return {}; }   // the converting constructor threw: the referent keeps its value
			// the converted value is the store's own (taken or copied): the storage takes it rather than copying it again
			auto stored = ref_store_takes(refLocal, converted->value()) ? ref_store_through_storage_taking(refLocal, converted->value(), eng, symbolizer, site_of)
			                                                            : ref_store_through_storage_with(refLocal, converted->value(), eng, symbolizer, site_of);
			if (Take && stored && value.raw_storage_index() == script_value::TYPEID_NULL) { read_back(); }
			return stored;
		}
		auto stored = ref_store_through_storage_with<Take>(refLocal, value, eng, symbolizer, site_of);
		if (Take && stored && value.raw_storage_index() == script_value::TYPEID_NULL) { read_back(); }
		return stored;
	}
	template <class NameOf>
	JAI_NOINLINE inline checked_result<void> ref_store_through_taking(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                                  type_info* declared_static, uint8_t static_kind, NameOf&& name_of) {
		return ref_store_through_with<true>(refLocal, value, eng, symbolizer, declared_static, static_kind, name_of);
	}

	// A store through a reference of a source it copies (anything but a temporary container: the caller asks ref_store_takes and
	// sends that one to ref_store_through_taking)
	template <class NameOf>
	inline checked_result<void> ref_store_through_named(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                    type_info* declared_static, uint8_t static_kind, NameOf&& name_of) {
		assert(!(eng && engine_access::backend_unwinding(*eng)) && "a reference is stored through while a throw unwinds");
		return ref_store_through_with<false>(refLocal, value, eng, symbolizer, declared_static, static_kind, name_of);
	}
	inline checked_result<void> ref_store_through(script_value& refLocal, script_value& value,
	                                              engine* eng, string_symbolizer* symbolizer,
	                                              type_info* declared_static = nullptr, uint8_t static_kind = 0, std::string_view name = {}) {
		auto name_of = [name]() { return name; };
		if (ref_store_takes(refLocal, value)) [[unlikely]] {
			return ref_store_through_taking(refLocal, value, eng, symbolizer, declared_static, static_kind, name_of);
		}
		return ref_store_through_named(refLocal, value, eng, symbolizer, declared_static, static_kind, name_of);
	}
	inline checked_result<void> ref_store_through_storage(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                      slot_site site = {}) {
		return ref_store_through_storage_with(refLocal, value, eng, symbolizer, [site]() { return site; });
	}

	inline error_propagator gone_reference_error(const script_value& ref) { return error_propagator{make_error_code(runtime_error_code::invalid_reference), gone_reference_text(ref)}; }

	// A subscript target's store that runs script (element_store_runs_script). The reference is bound as `auto& r = a[i]` binds one, so it follows its
	// element or entry wherever that script moves it; one that is gone with a value left to write raises
	JAI_NOINLINE inline bool store_element_following(script_value& target, script_value& value, const type_info_ptr& element_type, string_symbolizer* symbols, engine* eng, error_propagator& error) {
		auto* const holder = target.get_reference_holder();
		if (!holder->owner_instance) { script_value::bind_view(target); }   // a field's reference keeps its object for the store, as c.f = v does
		if (value.is_reference()) { script_value read = value.deref(); value = std::move(read); }
		script_value object = *element_cell(*holder, eng);   // apart from the cell, which the assignment may move
		const type_info* const tag = object.type_info_raw();
		auto in_place = element_copy_assign(object, value, element_type, eng);
		if (!in_place && holder->entry_made) { in_place = made_entry_assigned(target, value, element_type, eng); }
		if (in_place && !*in_place) { error = in_place->error_value(); return false; }
		script_value stored(std::monostate{}, eng);
		if (!in_place) {
			object = script_value(std::monostate{}, eng);   // the old value ends as the new one lands
			if (!element_store_value(stored, value, element_type, symbols, eng, error)) { return false; }
		}
		if (engine_access::backend_unwinding(*eng)) { return true; }   // the element keeps its value
		if (in_place) { keep_element_object(*holder, std::move(object), tag, eng); return true; }
		script_value* const cell = element_cell(*holder, eng);
		if (!cell) { error = gone_reference_error(target); return false; }
		put_element(*holder, cell, std::move(stored));
		return true;
	}

	// The same through a reference that names no element, entry or field (what an operator[] returned: a variable, a handle's object, a C++ member; a
	// string's character)
	JAI_NOINLINE inline bool store_named_target(script_value& target, script_value& value, bool result_needed, string_symbolizer* symbols, engine* eng, error_propagator& error) {
		if (value.is_reference()) { script_value read = value.deref(); value = std::move(read); }
		const auto* const holder = target.get_reference_holder();
		const auto stored = holder->string_element() ? store_string_element(*holder, value, eng) : ref_store_through(target, value, eng, symbols);
		if (!stored) { error = stored.error_value(); return false; }
		if (!result_needed || engine_access::backend_unwinding(*eng)) { return true; }
		auto back = holder->string_element() ? checked_result<script_value>(clone_for_assignment(value)) : ref_stored_copy(target);
		if (!back) { error = back.error_value(); return false; }
		value = std::move(back.value());
		return true;
	}

	// a[i] = v, m[k] = v and the store of a[i] op= v on both backends, through the reference the target's read minted, never a cached address. It leaves
	// the expression's value in `value`: a copy of the stored element where result_needed, else the operand. False: the store's error is in `error`
	inline bool store_element(script_value& target, script_value& value, bool result_needed, string_symbolizer* symbols, engine* eng, error_propagator& error) {
		auto* const holder = target.get_reference_holder();
		if (!holder->container && !holder->container_map && !holder->owner_instance) [[unlikely]] { return store_named_target(target, value, result_needed, symbols, eng, error); }
		script_value* const cell = element_cell(*holder, eng);
		if (!cell) [[unlikely]] { error = gone_reference_error(target); return false; }
		const type_info_ptr element_type = holder->container_element_type;
		made_entry_scope entry(*holder);
		const bool plain = plain_element_store(*cell, value);
		bool follows = !plain && element_store_runs_script(*cell, value, element_type.get(), result_needed, *eng);
		if (!follows) {
			if (plain ? element_store_value(*cell, value, element_type, symbols, eng, error) : store_container_element(*cell, value, element_type, symbols, eng, error)) {
				if (holder->typed_element()) { holder->container->set(holder->container_index, *cell); }
			} else if (entry.made && names_class(element_type.get())) {   // no T: T's operator= may take it into the entry's default T
				error = {};
				follows = true;
			} else {
				return false;
			}
		}
		if (follows && !store_element_following(target, value, element_type, symbols, eng, error)) { return false; }
		entry.done(*eng);
		if (follows && engine_access::backend_unwinding(*eng)) {
			value = script_value(std::monostate{}, eng);
			return true;
		}
		if (result_needed) {
			const script_value* const now = element_cell(*holder, eng);
			if (!now) [[unlikely]] { error = gone_reference_error(target); return false; }
			const script_value held = *now;
			value = clone_for_assignment(held);
		}
		return true;
	}

	template <bool Take, class SiteFn>
	inline checked_result<void> ref_store_through_storage_with(script_value& refLocal, script_value& value, engine* eng, string_symbolizer* symbolizer,
	                                                           SiteFn&& site_of) {
		const auto referent = [&refLocal]() -> script_value& { return refLocal.deref(); };
		if (const auto* place = ref_settled_place(refLocal)) {   // a holder's rows below, read from the place: a variable, an untyped field or entry, a typed field
			if (place->local) { return variable_store_with<Take>(referent, value, eng, site_of); }
			if (!place->field_declared) {
				assert(!(eng && engine_access::backend_unwinding(*eng)) && "an untyped referent is written while a throw unwinds");
				if (auto in_place = var_slot_assign_in_place(refLocal.deref(), value, eng)) { return *in_place; }
				ref_write_copied(refLocal, store_source(value, nullptr, Take), eng);
				return {};
			}
			bool script_threw = false;
			auto stored = ref_field_store<Take>(place_field_view{refLocal, place->instance, type_info_ptr{place->field_declared}, place->field_id}, value, eng, &script_threw);
			if (!stored) { return stored.error_value(); }
			if (script_threw) [[unlikely]] { return {}; }
			ref_write_through(refLocal, std::move(stored.value()));
			return {};
		}
		const auto* holder = refLocal.get_reference_holder();
		if (holder && holder->plain_cell() && !holder->container_element_type) {
			return variable_store_with<Take>(referent, value, eng, site_of);
		}
		if (!holder || !holder->container_element_type) {
			assert(!(eng && engine_access::backend_unwinding(*eng)) && "an untyped referent is written while a throw unwinds");
			if (holder && !holder->property && !holder->component_base && !holder->string_element() && !holder->object_view && !holder->typed_element()) {
				// a var element, map value or field: the object it holds decides, as the direct store's does
				if (auto in_place = var_slot_assign_in_place(refLocal.deref(), value, eng)) { return *in_place; }
			}
			ref_write_copied(refLocal, store_source(value, nullptr, Take), eng);
			return {};
		}
		type_info_ptr constraint = holder->container_element_type;
		if (holder->owner_instance) {
			bool script_threw = false;
			auto stored = ref_field_store<Take>(*holder, value, eng, &script_threw);
			if (!stored) { return stored.error_value(); }
			if (script_threw) [[unlikely]] { return {}; }   // the field keeps its value
			ref_write_through(refLocal, std::move(stored.value()));
			return {};
		}
		if (script_value object = refLocal.deref(); object.raw_storage_index() == script_value::TYPEID_OBJECT) {   // apart from the cell, which the assignment may move
			const type_info* const tag = object.type_info_raw();
			if (auto in_place = element_copy_assign(object, value, constraint, eng)) {   // a class element keeps its object
				keep_element_object(*refLocal.get_reference_holder(), std::move(object), tag, eng);
				return *in_place;
			}
		}
		if (!container_element_compatible(value, constraint, eng)) {
			return ref_element_error(symbolizer, value, constraint);
		}
		auto converted = Take && container_moves_in(value) ? container_taken_element(eng, value, constraint) : convert_container_element(eng, value, constraint);
		if (!converted) { return converted.error_value(); }
		ref_write_copied(refLocal, std::move(converted.value()), eng);
		return {};
	}

	// `x += text` through a field, element or map-entry reference whose storage still holds the string the compound read (`current`,
	// released here): the bytes append to that storage's own node under the concatenation's charge, a node another holder shares copied
	// first, leaving what the computed concatenation and the reference's store would leave (the store's identity rows: a string, var
	// or untyped slot; a declared field stamps its type). Both backends run it, so it keeps their parity by construction. nullopt for
	// any other shape: a property, a string element or a component, a constraint that converts, storage holding another value.
	inline std::optional<checked_result<script_value>> ref_text_append_in_place(script_value& refLocal, script_value& current, const script_value& right,
	                                                                           type_info* declared_static, engine* eng) {
		const size_t ri = right.raw_storage_index();
		if (!eng || current.raw_storage_index() != script_value::TYPEID_STRING || (ri != script_value::TYPEID_STRING && ri != script_value::TYPEID_CHAR)) {
			return std::nullopt;
		}
		auto* holder = refLocal.get_reference_holder();
		if (!holder || holder->property || holder->string_element() || holder->component_element() || holder->has_cell) { return std::nullopt; }
		auto texty = [](const type_info* t) {
			return !t || t->base_type == script_value_type::jai_any_type || t->base_type == script_value_type::jai_string_type;
		};
		const type_info* constraint = holder->container_element_type.get();
		if (!texty(constraint) || !texty(declared_static ? declared_static : ref_declared_type(refLocal))) { return std::nullopt; }
		strong_ptr<script_string>* handle = nullptr;
		script_value* target = nullptr;
		if (holder->typed_element()) {
			if (holder->container->kind() != script_array::kind_t::str || holder->container_index >= holder->container->size()) { return std::nullopt; }
			handle = &holder->container->strs()[holder->container_index];
			if (!*handle || handle->get() != current.unchecked_string_handle().get()) { return std::nullopt; }
		} else {
			target = holder->owner_instance ? holder->field_cell() : holder->resolve_target();
			if (!target || target->raw_storage_index() != script_value::TYPEID_STRING ||
			    target->unchecked_string_handle().get() != current.unchecked_string_handle().get()) {
				return std::nullopt;
			}
		}
		execution_limits& limits = engine_access::execution_limits(*eng);
		if (limits.memory_tripped()) [[unlikely]] {
			return checked_result<script_value>(raise_memory_cap(limits));
		}
		const std::string appended = ri == script_value::TYPEID_CHAR ? std::string(1, right.unchecked_as_char()) : std::string();
		const std::string& text = ri == script_value::TYPEID_CHAR ? appended : right.unchecked_as_string();
		current = script_value(std::monostate{}, eng);
		if (holder->has_elem_scratch) { *holder->cell() = script_value(std::monostate{}, eng); }   // the scratch's hold on the node released too
		strong_ptr<script_string>& node = handle ? *handle : target->unchecked_get_string_storage();
		if (!node.unique()) { node = script_value::acquire_string_box(eng, script_string(*node)); }   // the concatenation's copy, which its charge counts
		if (&text == node.get()) { node->append(std::string(text)); } else { node->append(text); }
		if (limits.memory_armed()) [[unlikely]] { memory_charge_string(limits, node); }
		if (handle) { return script_value(*handle, eng); }
		type_info* tag = holder->owner_instance && constraint && constraint->base_type == script_value_type::jai_string_type
			? const_cast<type_info*>(constraint) : engine_access::get_type_info_string(*eng);
		if (target->type_info_raw() != tag) { target->set_type_info(type_info_ptr{tag}); }
		return script_value(*target);
	}

	// Constrained-ref compound assignment (x op= v where x is bound to a typed element
	// or field): mirrors the subscript-compound semantics - the arithmetic and its
	// operators, then constraint check + convert + write-through. `arith` is the
	// backend's evaluate_arithmetic. Returns the (pre-conversion) expression result.
	// name_of: the reference variable the compound names (`r += v`), read only by a rejection, which then spells the plain store's
	// text (`Cannot assign float to 'r' (declared int&)`)
	template <typename Arith, typename NameOf>
	inline checked_result<script_value> ref_compound_store_constrained_named(
			script_value& refLocal, const script_value& rightArg, token_type op, engine* eng, string_symbolizer* symbolizer, Arith&& arith,
			type_info* declared_static, NameOf&& name_of) {
		auto site_of = [&name_of]() { const std::string_view name = name_of(); return slot_site{slot_kind::assignment, name, {}, !name.empty()}; };
		// Current-value read raw-derefs exactly like the unconstrained compound path: a
		// removed element/field surfaces as the same caller-frame-catchable throw whether
		// or not the bound container was typed
		script_value currentValue = refLocal.deref();
		const script_value& rightDeref = rightArg.deref();
		// a bound rhs decodes up front so the /= and %= zero pre-checks below keep
		// today's error codes/texts (shared by both backends; `arith` normalizes bound lhs)
		const bool rightBound = rightDeref.raw_storage_index() == script_value::TYPEID_CPP_BOUND;
		const script_value rightNorm = rightBound ? rightDeref.bound_decoded_temp() : script_value(std::monostate{}, eng);
		const script_value& rightValue = rightBound ? rightNorm : rightDeref;
		script_value resultValue(std::monostate{}, eng);
		if (op == token_type::plus) {
			if (auto appended = ref_text_append_in_place(refLocal, currentValue, rightValue, declared_static, eng)) { return std::move(*appended); }
			// one '+=' table for every destination: a text target appends text, a text operand never stringifies
			if (compound_plus_text(currentValue.deref(), rightValue) == compound_text::mismatch && !compound_text_joins(currentValue.deref(), rightValue, eng)) {
				return compound_mismatch(0, currentValue.deref(), rightValue, eng);
			}
		}
		if ((op == token_type::slash || op == token_type::percent) && math::integer_zero_divisor(currentValue, rightValue)) {
			return op == token_type::slash ? checked_result<script_value>(make_error_code(runtime_error_code::division_by_zero), "Division by zero")
			                               : checked_result<script_value>(make_error_code(runtime_error_code::modulo_by_zero), "Modulo by zero");
		}
		JAISCRIPT_TRY_ASSIGN(resultValue, arith(currentValue, op, rightValue));
		// only an operator over something other than two numbers runs script: when it threw, the referent keeps its value
		const size_t current_kind = currentValue.deref().raw_storage_index(), right_kind = rightValue.raw_storage_index();
		if ((current_kind != script_value::TYPEID_INT && current_kind != script_value::TYPEID_FLOAT) ||
		    (right_kind != script_value::TYPEID_INT && right_kind != script_value::TYPEID_FLOAT)) {
			if (auto* backend = engine_access::calling_backend(*eng); backend && backend->is_unwinding()) [[unlikely]] { return resultValue; }
			currentValue = script_value(std::monostate{}, eng);   // the operator's receiver is done with ahead of the store, as in x = x op v
		}
		if (type_info* declared = declared_static ? declared_static : ref_declared_type(refLocal); declared && !ref_storage_enforces(refLocal, declared)) [[unlikely]] {
			auto converted = ref_declared_convert_with(refLocal, declared, resultValue, eng, site_of);
			if (!converted) { return resultValue; }
			if (!*converted) { return converted->error_value(); }
			assert(!(eng && engine_access::backend_unwinding(*eng)) && "a compound result is stored through a declared reference while a throw unwinds");
			auto stored = ref_store_through_storage_with(refLocal, converted->value(), eng, symbolizer, site_of);
			if (!stored) { return stored.error_value(); }
			return resultValue;
		}
		if (auto stored = ref_store_through_storage_with(refLocal, resultValue, eng, symbolizer, site_of); !stored) { return stored.error_value(); }
		return resultValue;
	}

	template <typename Arith>
	inline checked_result<script_value> ref_compound_store_constrained(
			script_value& refLocal, const script_value& rightArg, token_type op, engine* eng, string_symbolizer* symbolizer, Arith&& arith,
			type_info* declared_static = nullptr) {
		return ref_compound_store_constrained_named(refLocal, rightArg, op, eng, symbolizer, arith, declared_static,
		                                            []() { return std::string_view{}; });
	}

	inline script_value ref_detached_value(script_value v) {
		if (v.raw_storage_index() == script_value::TYPEID_CPP_BOUND) { return v.bound_decoded_temp(); }
		return clone_for_assignment(v);
	}

	// x++ and x--: x += 1 on an int, a float or a char (which promotes, so the result is its int); the stepped value, or the
	// operator's error on any other kind
	inline checked_result<script_value> incdec_step(const script_value& current_in, bool increment, engine* eng) {
		const script_value& current = current_in.deref();
		switch (current.raw_storage_index()) {
			case script_value::TYPEID_CPP_BOUND: {
				const script_value decoded = current.bound_decoded_temp();
				if (decoded.raw_storage_index() == script_value::TYPEID_CPP_BOUND) { return incdec_mismatch(increment, current, eng); }
				return incdec_step(decoded, increment, eng);
			}
			case script_value::TYPEID_INT: {
				script_int out;
				if (increment ? !ints::try_add(current.unchecked_as_int(), 1, out) : !ints::try_sub(current.unchecked_as_int(), 1, out)) {
					return checked_result<script_value>(make_error_code(runtime_error_code::invalid_numeric_operand),
						compound_overflow_text(increment ? k_compound_increment : k_compound_decrement));
				}
				return script_value(out, eng);
			}
			case script_value::TYPEID_FLOAT: return script_value(current.unchecked_as_float() + (increment ? 1.0 : -1.0), eng);
			case script_value::TYPEID_CHAR: {
				const script_int code = static_cast<unsigned char>(current.unchecked_as_char());
				return script_value(code + (increment ? 1 : -1), eng);
			}
			default: return incdec_mismatch(increment, current, eng);
		}
	}

	// the value a postfix ++ or -- yields: the value as it was, an enum's whole and any other number (a bound variable's decoded) untagged
	inline script_value incdec_old_value(const script_value& current_in, engine* eng) {
		const script_value& current = current_in.deref();
		switch (current.raw_storage_index()) {
			case script_value::TYPEID_CPP_BOUND: return incdec_old_value(current.bound_decoded_temp(), eng);
			case script_value::TYPEID_INT: {
				const type_info* const tag = current.type_info_raw();
				return tag && tag->is_enum ? script_value(current) : script_value(current.unchecked_as_int(), eng);
			}
			case script_value::TYPEID_FLOAT: return script_value(current.unchecked_as_float(), eng);
			case script_value::TYPEID_CHAR: return script_value(current.unchecked_as_char(), eng);
			default: return current;
		}
	}

	// cast<T&>(e) = v, op= v, ++ and --: a store through the reference the target evaluated to, by the rules of the storage
	// it names (a variable's declared type, a typed element, a field, a static, a property's setter, a component). `op` is
	// the compound's base operator, or token_type::equal. The expression's value: the old value for a postfix, else the
	// stored value read back when consumed, else what was stored.
	// name_of: the reference variable a ++ or -- names (`r++`), read only by a rejection
	template <typename Arith, typename NameOf>
	inline checked_result<script_value> ref_target_assign_named(script_value& ref, script_value&& value, token_type op, bool incdec,
	                                                            bool old_result, bool result_needed, engine* eng, string_symbolizer* symbolizer, Arith&& arith,
	                                                            type_info* declared_static, NameOf&& name_of) {
		script_value outcome(std::monostate{}, eng);
		if (op == token_type::equal) {
			script_value incoming = value.is_reference() ? script_value(value.deref()) : std::move(value);
			auto stored = ref_store_takes(ref, incoming) ? ref_store_through_taking(ref, incoming, eng, symbolizer, declared_static, declared_ref_kind(declared_static), name_of)
			                                             : ref_store_through_named(ref, incoming, eng, symbolizer, declared_static, declared_ref_kind(declared_static), name_of);
			if (!stored) { return stored.error_value(); }
			if (!result_needed) { return incoming; }
		} else if (incdec) {
			auto current = ref_checked_deref(ref);
			if (!current) { return current; }
			auto stepped = incdec_step(current.value(), op == token_type::plus, eng);
			if (!stepped) { return stepped; }
			if (old_result) { outcome = ref_detached_value(std::move(current.value())); }
			auto stored = ref_store_through_named(ref, stepped.value(), eng, symbolizer, declared_static, declared_ref_kind(declared_static), name_of);
			if (!stored) { return stored.error_value(); }
			if (old_result) { return outcome; }
			if (!result_needed) { return std::move(stepped.value()); }
		} else {
			auto current = ref_checked_deref(ref);
			if (!current) { return current; }
			if (old_result) { outcome = ref_detached_value(std::move(current.value())); }
			auto result = ref_compound_store_constrained_named(ref, value, op, eng, symbolizer, arith, declared_static, name_of);
			if (!result) { return result; }
			if (old_result) { return outcome; }
			if (!result_needed) { return result; }
		}
		auto back = ref_checked_deref(ref);
		if (!back) { return back; }
		return ref_detached_value(std::move(back.value()));
	}
	template <typename Arith>
	inline checked_result<script_value> ref_target_assign(script_value& ref, script_value&& value, token_type op, bool incdec,
	                                                      bool old_result, bool result_needed, engine* eng, string_symbolizer* symbolizer, Arith&& arith,
	                                                      type_info* declared_static = nullptr) {
		return ref_target_assign_named(ref, std::move(value), op, incdec, old_result, result_needed, eng, symbolizer, arith, declared_static,
		                               []() { return std::string_view{}; });
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_REF_LVALUE_HPP__
