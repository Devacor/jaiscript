#pragma once
// Truthiness. Script's rule (truthy_of) answers both backends' is_truthy and the typed-slot bool row; a class value answers through
// object_truthy (its to_bool, which only the backend can call). The untrusted templates keep their own (template_truthy_of).
#include <jaiscript/core/value.hpp>
#include <string>

namespace jai::detail {

	script_value parallel_by_value(const script_value& value);   // detail/object_borrow.hpp

	// What a condition refuses (truthy_of's refuse): its text, built on the failing path (class_registry.cpp)
	std::string truthiness_refusal_text(const script_value& value);

	// C++'s bool conversions: a bool; an int, float or char, nonzero; null false; a handle non-null; a function set; a class value
	// through its to_bool. Text, a container, a weak_ptr, a math value and an enum_flags value have none: refuse answers them (it raises)
	template<class ObjectTruthy, class Refuse>
	inline bool truthy_of(const script_value& a_value, ObjectTruthy&& a_objectTruthy, Refuse&& a_refuse) {
		switch (a_value.raw_storage_index()) {
			case script_value::TYPEID_BOOL: return a_value.unchecked_as_bool();
			case script_value::TYPEID_NULL: return false;
			case script_value::TYPEID_INT: {
				const type_info* tag = a_value.type_info_raw();
				if (tag && tag->enum_flags) [[unlikely]] { return a_refuse(a_value); }   // an enum_flags value: contains or empty() asks what it holds
				return a_value.unchecked_as_int() != 0;
			}
			case script_value::TYPEID_FLOAT: return a_value.unchecked_as_float() != 0.0;
			case script_value::TYPEID_CHAR: return a_value.unchecked_as_char() != 0;
			case script_value::TYPEID_FUNCTION: return true;
			case script_value::TYPEID_OBJECT: return a_value.is_shared_ptr_type() || a_objectTruthy(a_value);
			case script_value::TYPEID_CPP_BOUND:
				if (a_value.is_bool()) { return a_value.unchecked_as_bool(); }
				if (a_value.is_int()) { return a_value.unchecked_as_int() != 0; }
				if (a_value.is_float()) { return a_value.unchecked_as_float() != 0.0; }
				if (a_value.is_string()) { return a_refuse(a_value); }
				if (a_value.is_char()) { return a_value.unchecked_as_char() != 0; }
				return a_value.get_cpp_bound_ptr() != nullptr;
			case script_value::TYPEID_PARALLEL_BORROW:   // a shared handle is non-null; a shared class value answers as the worker's own copy of it
				return a_value.parallel_object_borrow() ? (a_value.is_shared_ptr_type() || a_objectTruthy(parallel_by_value(a_value))) : true;
			case script_value::TYPEID_REFERENCE:
				// element reads reach conditions as reference wrappers
				return truthy_of(a_value.deref(), a_objectTruthy, a_refuse);
			case script_value::TYPEID_INVALID: return true;
			default: return a_refuse(a_value);
		}
	}

	// A template's {% if %}: strings and containers test their emptiness, an object is true
	inline bool template_truthy_of(const script_value& a_value) {
		switch (a_value.raw_storage_index()) {
			case script_value::TYPEID_BOOL: return a_value.unchecked_as_bool();
			case script_value::TYPEID_NULL: return false;
			case script_value::TYPEID_INT: return a_value.unchecked_as_int() != 0;
			case script_value::TYPEID_FLOAT: return a_value.unchecked_as_float() != 0.0;
			case script_value::TYPEID_STRING: return !a_value.unchecked_as_string().empty();
			case script_value::TYPEID_UTF8_STRING: return !a_value.unchecked_as_utf8().bytes.empty();
			case script_value::TYPEID_VEC2: case script_value::TYPEID_IVEC2: case script_value::TYPEID_VEC3: case script_value::TYPEID_IVEC3: case script_value::TYPEID_VEC4: case script_value::TYPEID_COLOR: return a_value.math_truthy();
			case script_value::TYPEID_CHAR: return a_value.unchecked_as_char() != 0;
			case script_value::TYPEID_ARRAY: {
				auto& arr = const_cast<script_value&>(a_value).get_array_storage();
				return arr && !arr->empty();
			}
			case script_value::TYPEID_MAP: {
				auto& map = const_cast<script_value&>(a_value).get_map_storage();
				return map && !map->empty();
			}
			case script_value::TYPEID_CPP_BOUND:
				if (a_value.is_bool()) { return a_value.unchecked_as_bool(); }
				if (a_value.is_int()) { return a_value.unchecked_as_int() != 0; }
				if (a_value.is_float()) { return a_value.unchecked_as_float() != 0.0; }
				if (a_value.is_string()) { return !a_value.unchecked_as_string().empty(); }
				if (a_value.is_char()) { return a_value.unchecked_as_char() != 0; }
				return a_value.get_cpp_bound_ptr() != nullptr;
			case script_value::TYPEID_REFERENCE: return template_truthy_of(a_value.deref());
			default: return true;
		}
	}

}
