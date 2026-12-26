#pragma once

#ifndef __JAISCRIPT_DETAIL_TYPE_PROOFS_HPP__
#define __JAISCRIPT_DETAIL_TYPE_PROOFS_HPP__

// The VM's identity guard for typed stores, declarations, arguments and returns: TRUE only
// when the skipped conversion is provably the identity on the value actually in hand. Guard failure = the conversion runs.

#include <jaiscript/core/value.hpp>
#include <cstdint>

namespace jai::detail {

    static_assert(script_value::TYPEID_INT == 1 && script_value::TYPEID_FLOAT == 2 && script_value::TYPEID_STRING == 3 &&
                  script_value::TYPEID_CHAR == 4 && script_value::TYPEID_BOOL == 5 && script_value::TYPEID_OBJECT == 8,
                  "type_proofs: storage indices moved - re-audit same_type_payload");

    // TRUE iff the unproven conversion for `target` is the identity on `v` (v deref-normalized):
    // mirrors the typed-slot table's identity rows (detail::convert_for_typed_slot_core: same-base
    // scalars/strings, the exact class-name tag) as every site consumes them. tag_agrees reproduces
    // defined_type(): a non-any tag must name the base.
    // an enum's value entering a slot, or any value entering an enum slot: the table's enum rows decide (a stamp goes or comes)
    inline bool enum_store(const script_value& v, const type_info& target) noexcept {
        const type_info* tag = v.type_info_raw();
        return target.is_enum || (tag && tag->is_enum);
    }

    // the storage index a value of each base type holds where same_type_payload can find the identity (0xFF: never)
    inline constexpr uint8_t k_payload_index_of_base[static_cast<size_t>(k_last_script_value_type) + 1] = {
        0xFF, 0xFF, script_value::TYPEID_INT, script_value::TYPEID_FLOAT, script_value::TYPEID_STRING, script_value::TYPEID_CHAR,
        script_value::TYPEID_BOOL, 0xFF, 0xFF, script_value::TYPEID_OBJECT, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, script_value::TYPEID_VEC2,
        script_value::TYPEID_VEC3, script_value::TYPEID_IVEC2, script_value::TYPEID_IVEC3, script_value::TYPEID_VEC4, script_value::TYPEID_COLOR, 0xFF};
    static_assert(static_cast<size_t>(script_value_type::jai_object_type) == 9 && static_cast<size_t>(script_value_type::jai_vec2_type) == 17 &&
                  static_cast<size_t>(script_value_type::jai_color_type) == 22 && static_cast<size_t>(k_last_script_value_type) == 23,
                  "type_proofs: script_value_type moved - re-audit k_payload_index_of_base");

    inline bool same_type_payload(const script_value& v, const type_info* target) noexcept {
        if (!target || target->is_enum) return false;   // an enum slot's row decides (it stamps)
        const size_t ri = v.raw_storage_index();
        if (ri != k_payload_index_of_base[static_cast<size_t>(target->base_type)]) return false;   // any/null/array/map/handles/functions: never
        const type_info* tag = v.type_info_raw();
        if (ri == script_value::TYPEID_OBJECT) return tag == target && !target->type_name.empty();
        // an enum's value sheds its stamp in the int row
        return !tag || tag == target || tag->base_type == script_value_type::jai_any_type || (tag->base_type == target->base_type && !tag->is_enum);
    }

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_TYPE_PROOFS_HPP__
