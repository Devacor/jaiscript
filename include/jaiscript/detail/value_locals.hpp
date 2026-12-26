#pragma once

#ifndef __JAISCRIPT_DETAIL_VALUE_LOCALS_HPP__
#define __JAISCRIPT_DETAIL_VALUE_LOCALS_HPP__

#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/detail/alias_slot_marks.hpp>
#include <jaiscript/detail/environment.hpp>

namespace jai::detail {

	// reflect::instances' class-value locals (docs/site/guide/12-reflection.html): a frame slot holding an object of exactly the class its
	// stamp names. Both backends list them after the standalone instances and before the arrays' elements, and relink such an object to its
	// class's registry tail when it outlives its local (value_local_leaves)
	inline class_instance* value_local_instance(const script_value& a_slot) noexcept {
		if (a_slot.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
		const type_info* stamp = a_slot.type_info_raw();
		if (!stamp || stamp->base_type != script_value_type::jai_object_type || stamp->is_enum || !stamp->id) { return nullptr; }
		const auto& holder = a_slot.unchecked_object_handle();
		if (!holder || !holder->is_instance()) { return nullptr; }
		class_instance* instance = holder->unchecked_instance();
		const class_definition* cls = instance->get_class_definition();
		const type_info_ptr own = cls ? cls->get_type_info() : type_info_ptr{};
		return own && own->id == stamp->id ? instance : nullptr;
	}

	// A slot the frame marked as holding its caller's object read-only (alias_slot_marks::note under owner): that object is not
	// the local's own
	inline bool value_local_alias(const alias_slot_marks& a_marks, const call_frame& a_frame, const void* a_owner, size_t a_slot) noexcept {
		return a_marks.marked(a_frame, a_owner, a_slot);
	}

	// The value a dying or moving local slot held: a class-value local's object something else still holds (or that a return carries
	// out) counts as created now
	inline void value_local_leaves(const script_value& a_value, bool a_carried) {
		class_instance* instance = value_local_instance(a_value);
		if (!instance || (!a_carried && a_value.unchecked_object_handle().use_count() < 2)) { return; }
		if (class_definition* cls = instance->get_class_definition()) { cls->relink_leaving_local(instance); }
	}

	// What a range-for's variable holds ends with its pass, and what a captured local's cell holds ends at the local's turn: a value of its
	// own whose end a script may see. A view of an element or an entry stays for the next pass to re-aim, and nothing sees a scalar's or a
	// string's end
	inline bool pass_value_ends(const script_value& a_value) noexcept {
		switch (a_value.raw_storage_index()) {
			case script_value::TYPEID_ARRAY: case script_value::TYPEID_MAP: case script_value::TYPEID_OBJECT: case script_value::TYPEID_FUNCTION: return true;
			case script_value::TYPEID_REFERENCE: {   // a variable its closures share
				const auto* shared = a_value.holds_place() ? nullptr : a_value.get_reference_holder();
				return shared && shared->plain_cell() && pass_value_ends(*shared->cell());
			}
			default: return false;
		}
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_VALUE_LOCALS_HPP__
