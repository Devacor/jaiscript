#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <jaiscript/core/value.hpp>
#include <jaiscript/core/type_info.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/numeric_conversion.hpp>
#include <jaiscript/detail/arity_diagnostic.hpp>
#include <jaiscript/detail/math_values.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/uniquely_held.hpp>

// Typed-container enforcement kernel, shared VERBATIM by both backends and the field
// kernel (parity by construction). Two layers:
//  - the element predicate/converter pair push and subscript stores use (consolidated
//    from the interpreter/vm twins),
//  - the whole-value BOUNDARY check: an array/map value crossing into a concretely
//    typed container binding (decl, assign, field write) validates every element with
//    push's rules, coerces int<->float payloads, and retags the result to the declared
//    type so later pushes stay enforced. Pre-fix, the same-base fast path admitted ANY
//    array behind an array<T> tag — the hole that silently broke the parallel
//    all-primitive proof.
// Scope: concrete PRIMITIVE element targets get full validate+convert semantics;
// nested container/object element targets keep push's one-level tag-based compat.

namespace jai::detail {

	inline std::string container_base_type_name(script_value_type type) { return std::string(base_type_spelling(type)); }

	// engine.cpp: the class rows of the element boundary judge the instance behind the value's
	// tag (a var-held Animal, a shared_ptr<Dog> handle) with the scalar table's own admission
	bool object_element_admits(const script_value& v, const type_info& element_type, engine* eng);
	// a handle into a shared_ptr<T> element: a variable's rule (a typed handle's declared pointee, else the class of its object)
	bool shared_element_admits(const script_value& v, const type_info_ptr& element_type, engine* eng);
	// a shared handle into a weak_ptr<T> element: the declaration's row (C++: weak = shared), the handle downgrades
	bool weak_element_takes_shared(const script_value& v, const type_info_ptr& element_type, engine* eng);
	// a weak pointer into a weak_ptr<T> element: one to T or a subclass (detail::weak_handle_admits)
	bool weak_element_admits(const script_value& v, const type_info_ptr& element_type, engine* eng);
	checked_result<script_value> weak_element_from_shared(const script_value& v, engine* eng);
	// The class a tag names for the subclass walk: a handle tag's pointee, else the tag itself
	inline uint64_t class_tag_id(const type_info& t) {
		const bool handle = t.base_type == script_value_type::jai_shared_ptr_type || t.base_type == script_value_type::jai_weak_ptr_type;
		return handle && t.element_type() ? t.element_type()->id : t.id;
	}

	// A weak pointer as a text names it: the weak_ptr<T> of the class of the object it still reaches. An expired pointer is
	// read through its own tag to the class it was made under, and one with no class to name is a bare weak_ptr
	inline std::string weak_pointer_spelling(const script_value& v) {
		if (auto reached = v.get_weak_ptr().lock(); reached && !reached->type_name().empty()) { return "weak_ptr<" + std::string(reached->type_name()) + ">"; }
		const type_info_ptr& tag = v.get_type_info();
		const type_info* pointee = tag && tag->base_type == script_value_type::jai_weak_ptr_type ? tag->element_type().get() : nullptr;
		while (pointee && (pointee->base_type == script_value_type::jai_shared_ptr_type || pointee->base_type == script_value_type::jai_weak_ptr_type)) {
			pointee = pointee->element_type().get();
		}
		const bool named = pointee && !pointee->type_name.empty() && pointee->base_type != script_value_type::jai_any_type;
		return named ? "weak_ptr<" + std::string(pointee->type_name) + ">" : std::string("weak_ptr");
	}

	// The source spelling of every element and key text: the payload's type, never a var tag
	inline std::string container_value_type_name(const script_value& val) {
		const script_value& v = val.is_reference() ? val.deref() : val;
		if (v.raw_storage_index() == script_value::TYPEID_WEAK_PTR) { return weak_pointer_spelling(v); }
		auto info = v.get_type_info();
		if (info && (info->base_type == script_value_type::jai_shared_ptr_type || info->base_type == script_value_type::jai_weak_ptr_type)) {
			return info->canonical_name();
		}
		auto holder = v.get_object_holder();
		if (holder && holder->is_instance() && !holder->type_name().empty()) { return std::string(holder->type_name()); }   // its own class, whatever slot type it is stamped with
		if (info && !info->type_name.empty() && info->base_type != script_value_type::jai_any_type) {
			return info->type_name;
		}
		if (holder && !holder->type_name().empty()) {
			return std::string(holder->type_name());
		}
		return container_base_type_name(v.current_type());
	}

	// The target spelling of every element, key and slot text: the declared type in full
	inline std::string type_info_display_name(const type_info_ptr& info) {
		return info ? info->canonical_name() : "unknown";
	}

	// A typed map's key boundary: the declared kind, or a char for a string key and a string for a char key (one key either way,
	// stored as the declared kind); any other kind refuses, since a numeric conversion could merge distinct entries
	// The kind a declared key type's boundary checks: an enum's values are ints
	inline script_value_type map_key_kind(const type_info& declared) noexcept {
		return declared.is_enum ? script_value_type::jai_int_type : declared.base_type;
	}
	// an enum's value where a plain int is declared: it stores as the int it is
	inline bool enum_in_int_slot(const script_value& given, const type_info& declared) noexcept {
		if (declared.base_type != script_value_type::jai_int_type || declared.is_enum || given.raw_storage_index() != script_value::TYPEID_INT) { return false; }
		const type_info* const stamp = given.type_info_raw();
		return stamp && stamp->is_enum;
	}
	inline bool map_key_kind_admits(script_value_type key, script_value_type declared) noexcept {
		return key == declared || (key == script_value_type::jai_char_type && declared == script_value_type::jai_string_type) ||
		       (key == script_value_type::jai_string_type && declared == script_value_type::jai_char_type);
	}
	// the key in the declared kind once map_key_kind_admits holds: a string of other than one character raises the char slot's text
	inline checked_result<script_value> map_key_in_kind(const script_value& key, script_value_type declared, engine* eng) {
		if (declared == script_value_type::jai_int_type) { return script_value(key.unchecked_as_int(), eng); }   // an enum's value, as the int it is
		if (key.type() == declared) { return key; }
		if (declared == script_value_type::jai_string_type) { return script_value(std::string(1, key.unchecked_as_char()), eng); }
		auto converted = key.raw_storage_index() == script_value::TYPEID_STRING ? char_of_text(key.unchecked_as_string()) : char_of_text(key.to_string());
		if (!converted) { return converted.error_value(); }
		return script_value(converted.value(), eng);
	}

	// What an enum slot takes: its own enum's value, as it is. A load also brings an unstamped int that is one of the enum's numbers
	// (what a save holds) and a name the enum declares. Nothing for any other value
	inline std::optional<script_value> enum_slot_value(const type_info& enum_type, const script_value& given, engine* eng, bool loading) {
		int64_t number = 0;
		if (given.raw_storage_index() == script_value::TYPEID_INT) {
			number = given.unchecked_as_int();
			if (const type_info* tag = given.type_info_raw(); tag && tag->is_enum) {
				if (!enum_type.enum_owns(tag)) { return std::nullopt; }
			} else if (!loading || !enum_type.enum_holds(number)) {
				return std::nullopt;
			}
		} else if (const std::string* text = loading ? given.text_bytes() : nullptr) {
			if (!enum_type.enum_number_of(*text, number)) { return std::nullopt; }
		} else {
			return std::nullopt;
		}
		script_value stamped(static_cast<script_int>(number), eng);
		stamped.set_type_info(enum_type.enum_value_type);
		return stamped;
	}
	inline bool enum_slot_takes(const type_info& enum_type, const script_value& given, engine* eng) {
		if (given.raw_storage_index() == script_value::TYPEID_INT && enum_type.enum_owns(given.type_info_raw())) { return true; }
		return eng && engine_access::restoring_data(*eng) && enum_slot_value(enum_type, given, eng, true).has_value();
	}
	// A typed map's key boundary by its declared type: an enum key type takes what its slot takes, an int that is no value of its
	// own enum refused like another kind. map_key_off_kind is the entry test, map_key_admits the verdict, map_key_in_type the stored key
	inline bool map_key_off_kind(const script_value& key, const type_info& declared) noexcept {
		return key.type() != map_key_kind(declared) || (declared.is_enum ? !declared.enum_owns(key.type_info_raw()) : enum_in_int_slot(key, declared));
	}
	inline bool map_key_admits(const script_value& key, const type_info& declared, engine* eng) {
		return declared.is_enum ? enum_slot_takes(declared, key, eng) : map_key_kind_admits(key.type(), declared.base_type);
	}
	inline checked_result<script_value> map_key_in_type(const script_value& key, const type_info& declared, engine* eng) {
		if (declared.is_enum) { return std::move(*enum_slot_value(declared, key, eng, eng && engine_access::restoring_data(*eng))); }
		return map_key_in_kind(key, declared.base_type, eng);
	}

	inline bool container_element_compatible(const script_value& element, const type_info_ptr& element_type, engine* eng = nullptr) {
		const script_value& actual_element = element.is_reference() ? element.deref() : element;

		if (element_type && element_type->base_type == script_value_type::jai_any_type) {
			return true;
		}
		if (!element_type) {
			return true;
		}

		auto elem_type = actual_element.type();
		auto target_type = element_type->base_type;

		if (element_type->is_enum) { return enum_slot_takes(*element_type, actual_element, eng); }   // the enum slot's row
		if (target_type == script_value_type::jai_weak_ptr_type && elem_type == script_value_type::jai_shared_ptr_type) {
			return weak_element_takes_shared(actual_element, element_type, eng);
		}

		// A handle-typed element takes null (C++: a vector of handles
		// holds empty handles); by-value elements stay non-nullable like std::vector<T>
		if (actual_element.raw_storage_index() == script_value::TYPEID_NULL) {
			return target_type == script_value_type::jai_shared_ptr_type || target_type == script_value_type::jai_weak_ptr_type;
		}

		if (elem_type == target_type) {
			if (target_type == script_value_type::jai_object_type) {
				auto elem_type_info = actual_element.get_type_info();
				if (elem_type_info && !element_type->type_name.empty()) {
					// exact class by interned id (one compare), else the instance's class (a var
					// tag says nothing about it) and the subclass walk
					return elem_type_info->id == element_type->id ||
					       elem_type_info->type_name == element_type->type_name ||
					       object_element_admits(actual_element, *element_type, eng);
				}
			}
			if (target_type == script_value_type::jai_shared_ptr_type && !element_type->type_name.empty()) {
				return shared_element_admits(actual_element, element_type, eng);
			}
			if (target_type == script_value_type::jai_weak_ptr_type) { return weak_element_admits(actual_element, element_type, eng); }
			return true;
		}
		// A live instance stores into a shared_ptr<T> element the way it
		// stores into a shared_ptr<T> variable or field (the slot owns the handle)
		if (target_type == script_value_type::jai_shared_ptr_type && elem_type == script_value_type::jai_object_type) {
			return element_type->type_name.empty() || object_element_admits(actual_element, *element_type, eng);
		}

		if (target_type == script_value_type::jai_float_type && elem_type == script_value_type::jai_int_type) {
			return true;
		}
		// JSON has one text kind. A declared element recovers the character view when loading.
		if (target_type == script_value_type::jai_utf8_string_type && elem_type == script_value_type::jai_string_type) {
			return eng && engine_access::restoring_data(*eng);
		}
		// Bool and int convert both ways at the element boundary, like the
		// scalar slots (a number never becomes a string element: to_string / cast<string> spell it)
		if ((target_type == script_value_type::jai_int_type && elem_type == script_value_type::jai_bool_type) ||
		    (target_type == script_value_type::jai_bool_type && elem_type == script_value_type::jai_int_type)) {
			return true;
		}
		// math kinds: an ivec widens into the vec of its dimensions, as at a typed slot
		if (is_math_type(target_type) && is_math_type(elem_type)) {
			return math::converts(elem_type, target_type) && !math::narrows(elem_type, target_type);
		}
		// a char element takes a string (of one character: the conversion raises for any other) and a string element a char
		if ((target_type == script_value_type::jai_char_type && elem_type == script_value_type::jai_string_type) ||
		    (target_type == script_value_type::jai_string_type && elem_type == script_value_type::jai_char_type)) {
			return true;
		}

		// A shared_ptr-tagged instance stores into an object-typed element slot exactly
		// like field writes accept it (shared, not cloned — convert_container_element's
		// shared_ptr branch). Same exact-class-name rule the object==object branch uses.
		if (target_type == script_value_type::jai_object_type &&
		    elem_type == script_value_type::jai_shared_ptr_type) {
			if (element_type->type_name.empty()) {
				return true;
			}
			auto elem_type_info = actual_element.get_type_info();
			return elem_type_info && (elem_type_info->type_name == element_type->type_name ||
			                          object_element_admits(actual_element, *element_type, eng));
		}

		if (target_type == script_value_type::jai_array_type && elem_type == script_value_type::jai_array_type) {
			auto inner_target = element_type->element_type();
			auto elem_type_info = actual_element.get_type_info();
			auto inner_elem = elem_type_info ? elem_type_info->element_type() : nullptr;
			if (inner_target && inner_elem) {
				return inner_target->base_type == inner_elem->base_type;
			}
			if (inner_target && !inner_elem) {
				return false;
			}
			return true;
		}

		if (target_type == script_value_type::jai_map_type && elem_type == script_value_type::jai_map_type) {
			auto target_key = element_type->key_type();
			auto target_val = element_type->value_type();
			auto elem_type_info = actual_element.get_type_info();
			auto elem_key = elem_type_info ? elem_type_info->key_type() : nullptr;
			auto elem_val = elem_type_info ? elem_type_info->value_type() : nullptr;
			if (target_key && elem_key && target_key->base_type != elem_key->base_type) {
				return false;
			}
			if (target_val && elem_val && target_val->base_type != elem_val->base_type) {
				return false;
			}
			return true;
		}

		return false;
	}

	inline constexpr const char* container_boundary_mismatch_text = "Cannot store {0} in {1}";
	inline constexpr const char* uint8_range_text = "Cannot store {0} in array<uint8> (0..255)";
	inline constexpr const char* int8_range_text = "Cannot store {0} in array<int8> (-128..127)";
	// a parallel worker cannot intern the value: the same text without it
	inline constexpr const char* uint8_range_text_slotless = "Cannot store a value outside 0..255 in array<uint8>";
	inline constexpr const char* int8_range_text_slotless = "Cannot store a value outside -128..127 in array<int8>";

	inline bool byte_element_fits(bool is_signed, script_int v) noexcept {
		return is_signed ? (v >= -128 && v <= 127) : (v >= 0 && v <= 255);
	}

	// The byte range kernel's verdict (array<uint8> / array<int8> elements), the one text every store path raises
	inline error_propagator byte_range_error(engine* eng, bool is_signed, script_int v) {
		auto* sym = eng ? engine_access::get_symbolizer(*eng) : nullptr;
		const auto code = make_error_code(runtime_error_code::array_element_type_mismatch);
		if (!sym || sym->frozen()) {
			return error_propagator{ code, is_signed ? int8_range_text_slotless : uint8_range_text_slotless, 0, 0 };
		}
		return error_propagator{ code, is_signed ? int8_range_text : uint8_range_text, sym->intern(std::to_string(v)), 0 };
	}

	struct container_boundary_outcome {
		std::optional<script_value> value;      // engaged on success
		std::string offending;                  // failure: the mismatched element/key/value type
		std::string expected;                   // failure: the target container's canonical name
		std::optional<error_propagator> error;  // failure already worded by a kernel: a float outside the int range, a nested boundary's verdict
	};

	inline container_boundary_outcome enforce_container_boundary(script_value value, const type_info_ptr& target_type, engine* eng, bool source_stays = false);

	// environment.cpp: why a slot declared function<R(A...)> does not hold a script callable, as its declaration tells; none for any other value
	std::optional<error_propagator> signature_slot_refusal(const script_value& callable, const type_info& signature, engine* eng);

	// The one text for an element that does not belong, interned the way the backends do
	JAI_NOINLINE inline error_propagator container_mismatch_error(engine* eng, const std::string& offending, const std::string& expected) {
		auto* sym = eng ? engine_access::get_symbolizer(*eng) : nullptr;
		return error_propagator{ make_error_code(runtime_error_code::array_element_type_mismatch), container_boundary_mismatch_text,
		                         sym ? sym->intern(offending) : 0, sym ? sym->intern(expected) : 0 };
	}

	// The element stores' mismatch texts, spelled out of line (the per-element store stays free of string temporaries)
	JAI_NOINLINE inline error_propagator element_kind_mismatch_error(engine* eng, const script_value& actual, const type_info& element_type) {
		return container_mismatch_error(eng, container_value_type_name(actual), element_type.canonical_name());
	}
	JAI_NOINLINE inline error_propagator byte_element_mismatch_error(engine* eng, const script_value& actual, const type_info& element_type) {
		return container_mismatch_error(eng, container_value_type_name(actual), "array<" + element_type.canonical_name() + ">");
	}

	// A typed container's element or key text: {0} the value's spelling, {1} the declared type's
	JAI_NOINLINE inline error_propagator element_type_error(string_symbolizer* sym, runtime_error_code code, std::string_view text,
	                                                        const script_value& value, const type_info_ptr& declared) {
		const uint64_t value_id = sym->intern(container_value_type_name(value));
		const uint64_t declared_id = sym->intern(type_info_display_name(declared));
		return error_propagator{make_error_code(code), text, value_id, declared_id};
	}

	inline constexpr std::string_view array_index_out_of_bounds_text = "Array index {0} out of bounds for array of size {1}";
	inline constexpr std::string_view string_index_out_of_bounds_text = "String index {0} out of bounds for string of size {1}";
	inline constexpr std::string_view array_index_out_of_bounds_slotless = "Array index out of bounds";
	inline constexpr std::string_view string_index_out_of_bounds_slotless = "String index out of bounds";
	// An index past the end: the numbers ride interned spellings; a parallel worker cannot intern them and gets the text without
	JAI_NOINLINE inline error_propagator index_out_of_bounds_error(string_symbolizer* sym, std::string_view text, std::string_view text_slotless,
	                                                               script_int index, size_t size) {
		const auto code = make_error_code(runtime_error_code::index_out_of_bounds);
		if (sym->frozen()) {   // a parallel region: the barrier interned the out-of-range indices its index writes can name
			const auto index_id = sym->find(std::to_string(index));
			const auto size_id = sym->find(std::to_string(size));
			if (index_id && size_id) { return error_propagator{code, text, *index_id, *size_id}; }
			return error_propagator{code, text_slotless, 0, 0};
		}
		const uint64_t index_id = sym->intern(std::to_string(index));
		const uint64_t size_id = sym->intern(std::to_string(size));
		return error_propagator{code, text, index_id, size_id};
	}

	inline constexpr std::string_view map_key_not_found_text = "Key {0} not found in map";
	inline constexpr std::string_view map_key_not_found_slotless = "Key not found in map";
	// A read of a key the map does not hold (value_text.cpp): a key of the wrong type for a typed map says that, any other key is
	// shown as a container shows it (a string quoted); a parallel worker cannot intern the text and gets the slotless form
	error_propagator map_key_missing_error(string_symbolizer* sym, const type_info* map_tag, const script_value& key);
	// A key the map's declared key type refuses (an enum key type takes its own enum's values only, as a store does), else none
	std::optional<error_propagator> map_key_refusal(string_symbolizer* sym, const type_info* map_tag, const script_value& key);
	inline bool map_declares_enum_key(const type_info* map_tag) noexcept {
		return map_tag && !map_tag->map_key_cannot_refuse && map_tag->base_type == script_value_type::jai_map_type && !map_tag->type_params.empty() &&
		       map_tag->type_params[0] && map_tag->type_params[0]->is_enum;
	}
	// A hit asks the declared key type only where the found key carries an enum's stamp the given key lacks: an int finds an enum's
	// value by its number, so only an enum-keyed map's hit can come from a refused key
	JAI_FORCEINLINE bool map_hit_asks_key(const script_value& found_key, const script_value& key) noexcept {
		if (found_key.header_word() == key.header_word()) [[likely]] { return false; }   // one kind under one stamp
		const type_info* stamp = found_key.type_info_raw();
		return stamp != key.deref().type_info_raw() && stamp && stamp->is_enum;
	}
	JAI_FORCEINLINE std::optional<error_propagator> map_hit_key_refusal(string_symbolizer* sym, const type_info* map_tag, const script_value& found_key, const script_value& key) {
		if (!map_hit_asks_key(found_key, key)) [[likely]] { return std::nullopt; }
		return map_key_refusal(sym, map_tag, key);
	}
	static_assert(script_value::TYPEID_INT == 1 && script_value::TYPEID_FLOAT == 2 && script_value::TYPEID_STRING == 3 && script_value::TYPEID_CHAR == 4 &&
	              script_value::TYPEID_BOOL == 5 && script_value::TYPEID_UTF8_STRING == 16, "type_info::derive_map_key_facts names these indices");
	// A miss's question of the key: whether its storage is a kind the declared key type may refuse (map_key_refusal answers)
	JAI_FORCEINLINE bool map_miss_asks_key(const type_info* map_tag, const script_value& key) noexcept {
		if (!map_tag) { return false; }
		const uint8_t want = map_tag->map_key_miss_index;
		return want != 0xFF && key.raw_storage_index() != want;
	}
	// contains, has, get and remove: the key admitted as a subscript admits one, found or not (a hit asks only where an enum key type
	// may have found it by its number)
	inline std::optional<error_propagator> map_method_key_refusal(string_symbolizer* sym, const type_info* map_tag, const script_value* found_key, const script_value& key) {
		if (found_key) { return map_hit_key_refusal(sym, map_tag, *found_key, key); }
		if (!map_miss_asks_key(map_tag, key.deref())) [[likely]] { return std::nullopt; }
		return map_key_refusal(sym, map_tag, key);
	}

	inline bool names_handle_type(const type_info* t) noexcept {
		return t && (t->base_type == script_value_type::jai_shared_ptr_type || t->base_type == script_value_type::jai_weak_ptr_type);
	}

	// An empty handle that does not carry its slot's type yet: a container that takes it is rebuilt, which gives it
	inline bool null_of_another_type(const script_value& v, const type_info* slot) noexcept {
		return v.raw_storage_index() == script_value::TYPEID_NULL && names_handle_type(slot) && v.type_info_raw() != slot;
	}

	// An element, once admitted, holds the class or handle type its container declares, as a declared variable does: what `auto` takes from
	// it, and an empty handle's reset(). The object names its own class (a Derived in an array<Base> stays a Derived)
	inline void element_declared_stamp(script_value& element, const type_info_ptr& element_type) {
		const type_info* const tag = element.type_info_raw();
		const bool open = !tag || tag->base_type == script_value_type::jai_any_type;
		const bool takes = element.raw_storage_index() == script_value::TYPEID_NULL ? names_handle_type(element_type.get())
		                 : open ? element_type->base_type == script_value_type::jai_object_type && element.raw_storage_index() == script_value::TYPEID_OBJECT
		                        : tag->base_type == element_type->base_type;
		const bool names = element_type->base_type == script_value_type::jai_object_type ? !element_type->type_name.empty() : static_cast<bool>(element_type->element_type());
		if (takes && names) { element.set_type_info(element_type); }
	}

	// A handle stored into a class-typed element: the element takes a copy of the object the handle names, as
	// std::vector<T>{*h} does in C++ (a shared_ptr<T> element or an untyped one keeps the handle)
	JAI_NOINLINE inline script_value handle_pointee_element(const script_value& handle, const type_info_ptr& element_type) {
		script_value out = handle.clone();
		out.set_type_info(element_type);
		return out;
	}

	// The class and handle elements of a container that becomes the declared one as it stands (a literal of handles, a loaded map). One its
	// owner keeps, or another holder shares, is left alone: `value` and the caller's are the two holds of one that goes
	JAI_NOINLINE inline void stamp_taken_elements(script_value& value, const type_info_ptr& element_type, bool source_stays) {
		if (source_stays || !element_type || element_type->is_enum ||
		    (element_type->base_type != script_value_type::jai_object_type && element_type->base_type != script_value_type::jai_shared_ptr_type &&
		     element_type->base_type != script_value_type::jai_weak_ptr_type)) { return; }
		if (value.raw_storage_index() == script_value::TYPEID_MAP) {
			const auto& map = value.unchecked_get_map_storage();
			if (map.use_count() > 2) { return; }
			map->for_each_unordered([&](const script_map::value_type& entry) { element_declared_stamp(const_cast<script_value&>(entry.second), element_type); });
			return;
		}
		const auto& node = value.unchecked_get_array_storage();
		if (node.use_count() > 2 || node->is_typed()) { return; }
		for (script_value& element : node->values()) { element_declared_stamp(element, element_type); }
	}

	// The element boundary's numeric rows are the scalar slot's rows: a float into an int
	// element runs the same checked kernel (`int x = 1e100` and `array<int> x = [1e100]`
	// reject with one text), an int into a float element widens.
	// owned: the element goes with its container, so what a nested one holds moves into the rebuilt one instead of being copied
	inline checked_result<script_value> convert_container_element(engine* eng, const script_value& element, const type_info_ptr& element_type, bool owned = false) {
		const script_value& actual_element = element.is_reference() ? element.deref() : element;

		auto actual_type_info = actual_element.get_type_info();
		if (actual_type_info && actual_type_info->base_type == script_value_type::jai_shared_ptr_type) {
			if (element_type && element_type->base_type == script_value_type::jai_weak_ptr_type &&
			    actual_element.raw_storage_index() != script_value::TYPEID_NULL) {
				auto weak = weak_element_from_shared(actual_element, eng);
				if (weak) { element_declared_stamp(weak.value(), element_type); }
				return weak;
			}
			if (element_type && element_type->base_type == script_value_type::jai_object_type &&
			    actual_element.raw_storage_index() == script_value::TYPEID_OBJECT) {
				return handle_pointee_element(actual_element, element_type);
			}
			script_value shared = actual_element;
			if (element_type) { element_declared_stamp(shared, element_type); }
			return shared;
		}

		if (!element_type || element_type->base_type == script_value_type::jai_any_type) {
			return actual_element.clone_element();
		}
		if (element_type->is_enum) { return std::move(*enum_slot_value(*element_type, actual_element, eng, eng && engine_access::restoring_data(*eng))); }   // admitted by container_element_compatible

		auto elem_type = actual_element.type();
		auto target_type = element_type->base_type;

		if (target_type == script_value_type::jai_array_type || target_type == script_value_type::jai_map_type) {
			// a nested container element: the same boundary one level down, reading the
			// source in place. A rebuild (inner literal -> typed node) IS the store's copy;
			// a node that already fits comes back as the same handle and gets the one copy
			// value semantics owe the store, exactly like a flat element.
			if (elem_type != target_type) {
				return element_kind_mismatch_error(eng, actual_element, *element_type);
			}
			auto inner = enforce_container_boundary(actual_element, element_type, eng, !owned);
			if (inner.error) { return *inner.error; }
			if (!inner.value) { return container_mismatch_error(eng, inner.offending, inner.expected); }
			const bool rebuilt = inner.value->raw_storage_index() != actual_element.raw_storage_index() ||
			                     (target_type == script_value_type::jai_array_type
			                          ? inner.value->unchecked_array_node() != actual_element.unchecked_array_node()
			                          : &inner.value->unchecked_as_map() != &actual_element.unchecked_as_map());
			return rebuilt ? std::move(*inner.value) : inner.value->clone_element();
		}

		if (target_type == script_value_type::jai_int_type && element_type->is_byte_element()) {
			// the int rows, then the kind's range
			script_int v = 0;
			if (elem_type == script_value_type::jai_int_type) {
				v = actual_element.unchecked_as_int();
			} else if (elem_type == script_value_type::jai_bool_type) {
				v = actual_element.unchecked_as_bool() ? 1 : 0;
			} else {
				return byte_element_mismatch_error(eng, actual_element, *element_type);
			}
			if (!byte_element_fits(element_type->is_signed, v)) { return byte_range_error(eng, element_type->is_signed, v); }
			return script_value(v, eng);
		}
		if (target_type == script_value_type::jai_int_type && elem_type == script_value_type::jai_int_type) { return script_value(actual_element.unchecked_as_int(), eng); }   // an enum's value too
		if (target_type == script_value_type::jai_float_type && elem_type == script_value_type::jai_int_type) {
			return script_value(static_cast<script_float>(actual_element.unchecked_as_int()), eng);
		}
		if (target_type == script_value_type::jai_int_type && elem_type == script_value_type::jai_float_type) {
			return byte_element_mismatch_error(eng, actual_element, *element_type);   // a host store arrives unchecked
		}
		if (target_type == script_value_type::jai_int_type && elem_type == script_value_type::jai_bool_type) {
			return script_value(static_cast<script_int>(actual_element.unchecked_as_bool() ? 1 : 0), eng);
		}
		if (target_type == script_value_type::jai_bool_type && elem_type == script_value_type::jai_int_type) {
			return script_value(actual_element.unchecked_as_int() != 0, eng);
		}
		if (target_type == script_value_type::jai_char_type && elem_type == script_value_type::jai_string_type) {
			auto converted = actual_element.raw_storage_index() == script_value::TYPEID_STRING ? char_of_text(actual_element.unchecked_as_string())
			                                                                                    : char_of_text(actual_element.to_string());
			if (!converted) { return converted.error_value(); }
			return script_value(converted.value(), eng);
		}
		if (target_type == script_value_type::jai_string_type && elem_type == script_value_type::jai_char_type) {
			return script_value(std::string(1, actual_element.unchecked_as_char()), eng);
		}
		if (target_type == script_value_type::jai_utf8_string_type && elem_type == script_value_type::jai_string_type && eng && engine_access::restoring_data(*eng)) {
			return script_value::make_utf8(actual_element.as_string(), eng);
		}
		if (target_type == script_value_type::jai_shared_ptr_type && elem_type == script_value_type::jai_object_type) {
			if (const std::string held = value_for_handle_slot(actual_element); !held.empty()) { refuse_value_into_handle(held); }   // as in C++
			return clone_for_assignment(actual_element);
		}
		if (is_math_type(target_type) && is_math_type(elem_type)) {
			if (math::narrows(elem_type, target_type)) { return byte_element_mismatch_error(eng, actual_element, *element_type); }   // a host store arrives unchecked
			auto converted = math::convert(actual_element, target_type, eng);
			if (!converted) { return converted.error_value(); }
			script_value out = std::move(converted.value());
			out.set_type_info(element_type);
			return out;
		}
		if ((target_type == script_value_type::jai_object_type && elem_type == script_value_type::jai_object_type) ||
		    (target_type == script_value_type::jai_weak_ptr_type && elem_type == script_value_type::jai_weak_ptr_type) ||
		    actual_element.raw_storage_index() == script_value::TYPEID_NULL) {
			script_value out = actual_element.clone_element();
			element_declared_stamp(out, element_type);
			return out;
		}
		if (element_type->is_signature()) {
			if (auto refused = signature_slot_refusal(actual_element, *element_type, eng)) { return std::move(*refused); }
		}

		return actual_element.clone_element();
	}

	// A field store's source: the store's own copy, or the operand itself when the store owns it (consumable) and nothing else holds it
	// (a class value, container or handle a call returned is taken, as a declaration takes it)
	inline script_value field_store_source(const script_value& value, script_value* consumable) {
		if (consumable && uniquely_held(*consumable)) { return std::move(*consumable); }
		return clone_for_assignment(value);
	}

	// convert_container_element of a value the caller owns: an argument, a temporary, a copy it just made. An argument's container may be a variable's too
	inline checked_result<script_value> convert_owned_element(engine* eng, const script_value& element, const type_info_ptr& element_type) {
		return convert_container_element(eng, element, element_type, uniquely_held(element));
	}

	// A replacing element store: a prvalue (uniquely held) moves in and is the stored object, as it is into a var element and
	// stamped for a class element as the object row's copy is; a prvalue array or map the element boundary leaves
	// as it is moves in as the handle the boundary hands back (the copy's node would hold the same elements); anything else takes
	// the converting copy
	inline checked_result<script_value> convert_container_element_taking(engine* eng, script_value& element, const type_info_ptr& element_type) {
		if (element_type && element_type->base_type == script_value_type::jai_any_type && uniquely_held(element)) { return std::move(element); }
		if (element_type && element_type->base_type == script_value_type::jai_object_type &&
		    element.raw_storage_index() == script_value::TYPEID_OBJECT && !element.is_shared_ptr_type() && uniquely_held(element)) {
			element_declared_stamp(element, element_type);
			JAI_CENSUS_F(move_hit, 7);
			return std::move(element);
		}
		if (element_type && (element_type->base_type == script_value_type::jai_array_type || element_type->base_type == script_value_type::jai_map_type) &&
		    element.type() == element_type->base_type && uniquely_held(element)) {
			auto inner = enforce_container_boundary(element, element_type, eng);
			if (!inner.error && inner.value) {
				script_value taken = std::move(*inner.value);
				element = script_value(std::monostate{}, eng);
				return taken;
			}
		}
		return convert_container_element(eng, element, element_type);
	}

	// An element of a container a load rebuilds. What was read belongs to the load, so a value goes in as it is, the object whose post_load
	// still waits included; a handle where a class value is declared copies its object
	inline checked_result<script_value> convert_loaded_element(engine* eng, const script_value& element, const type_info_ptr& element_type) {
		script_value taken = element.deref();
		const auto kind = element_type ? element_type->base_type : script_value_type::jai_any_type;
		if (kind == script_value_type::jai_any_type) { return taken; }
		if (kind == script_value_type::jai_object_type && taken.raw_storage_index() == script_value::TYPEID_OBJECT && !taken.is_shared_ptr_type()) {
			element_declared_stamp(taken, element_type);
			return taken;
		}
		if ((kind == script_value_type::jai_array_type || kind == script_value_type::jai_map_type) && taken.type() == kind) {
			auto inner = enforce_container_boundary(std::move(taken), element_type, eng);
			if (inner.error) { return *inner.error; }
			if (!inner.value) { return container_mismatch_error(eng, inner.offending, inner.expected); }
			return std::move(*inner.value);
		}
		return convert_container_element(eng, element, element_type, true);
	}

	// push's element from the call's own list (C++ moves a temporary into push_back): a temporary container, or a prvalue instance whose
	// copy's extra death and copy cannot be observed (a copyable class with no destructor or user copy constructor in its value tree, its
	// C++ object held by nothing else), moves in; anything else is the copy (builtin_methods.cpp)
	checked_result<script_value> convert_pushed_element(engine* eng, script_value& element, const type_info_ptr& element_type);

	// m[k] = value where the store made the entry and value is no T: the entry takes a default T, as C++'s m[k] makes it, and T's operator=
	// runs on that; none where no operator takes the value (entry: the entry's reference; builtin_methods.cpp)
	std::optional<checked_result<void>> made_entry_assigned(script_value& entry, const script_value& value, const type_info_ptr& element_type, engine* eng);

	// A temporary container stored as an element (a reference's referent, push's argument): taken through the element type's boundary
	inline checked_result<script_value> container_taken_element(engine* eng, script_value& value, const type_info_ptr& element_type) {
		if (!element_type || element_type->base_type == script_value_type::jai_any_type) { return std::move(value); }
		return convert_container_element_taking(eng, value, element_type);
	}

	// engine.cpp: subclass admission walk
	bool class_derives_from(engine* eng, uint64_t derived_id, uint64_t base_id);

	inline bool byte_kind(script_array::kind_t k) noexcept {
		return k == script_array::kind_t::u8 || k == script_array::kind_t::i8;
	}

	// Kind <-> primitive element type (the representation rule's one table)
	inline script_array::kind_t kind_for_element(const type_info& element) {
		switch (element.base_type) {
			case script_value_type::jai_int_type:
				return !element.is_byte_element() ? script_array::kind_t::i64 : element.is_signed ? script_array::kind_t::i8 : script_array::kind_t::u8;
			case script_value_type::jai_float_type: return script_array::kind_t::f64;
			case script_value_type::jai_bool_type: return script_array::kind_t::b8;
			case script_value_type::jai_char_type: return script_array::kind_t::c8;
			case script_value_type::jai_string_type: return script_array::kind_t::str;
			case script_value_type::jai_object_type: return element.is_enum ? script_array::kind_t::hetero : script_array::kind_t::obj;
			default: return script_array::vec_kind_of(element.base_type);
		}
	}
	inline script_value_type typed_kind_element_base(script_array::kind_t kind) {
		switch (kind) {
			case script_array::kind_t::i64:
			case script_array::kind_t::u8:
			case script_array::kind_t::i8: return script_value_type::jai_int_type;
			case script_array::kind_t::f64: return script_value_type::jai_float_type;
			case script_array::kind_t::b8: return script_value_type::jai_bool_type;
			case script_array::kind_t::c8: return script_value_type::jai_char_type;
			case script_array::kind_t::str: return script_value_type::jai_string_type;
			case script_array::kind_t::obj: return script_value_type::jai_object_type;
			case script_array::kind_t::hetero: return script_value_type::jai_any_type;
			default: return script_array::vec_value_type(kind);
		}
	}
	// An object buffer is homogeneous by EXACT class (the element rule today); the class
	// lives in the array value's tag, not in the kind
	inline bool same_object_class(const type_info_ptr& array_tag, const type_info_ptr& element_type, engine* eng = nullptr) {
		type_info_ptr src_elem = array_tag ? array_tag->element_type() : nullptr;
		return src_elem && element_type && src_elem->base_type == script_value_type::jai_object_type &&
		       (src_elem->type_name == element_type->type_name ||
		        class_derives_from(eng, class_tag_id(*src_elem), class_tag_id(*element_type)));
	}
	inline type_info* typed_kind_element_type(script_array::kind_t kind, engine* eng) {
		switch (kind) {
			case script_array::kind_t::i64: return engine_access::get_type_info_int(*eng);
			case script_array::kind_t::f64: return engine_access::get_type_info_float(*eng);
			case script_array::kind_t::b8: return engine_access::get_type_info_bool(*eng);
			case script_array::kind_t::c8: return engine_access::get_type_info_char(*eng);
			case script_array::kind_t::u8: return engine_access::get_type_info_uint8(*eng);
			case script_array::kind_t::i8: return engine_access::get_type_info_int8(*eng);
			case script_array::kind_t::str: return engine_access::get_type_info_string(*eng);
			default: return engine_access::get_type_info_math(*eng, script_array::vec_value_type(kind));
		}
	}

	// The type a uniform literal's ints have: the enum every one of them is a value of, int when one is a plain int or two enums meet
	template <class Values, class Read>
	inline type_info* uniform_int_type(const Values& values, Read&& read, engine* eng) {
		const type_info* owner = nullptr;
		bool first = true;
		for (const auto& item : values) {
			const type_info* stamp = read(item).deref().type_info_raw();
			const type_info* held = stamp && stamp->is_enum ? stamp->enum_value_type : nullptr;
			if (!held || (!first && held != owner)) { return engine_access::get_type_info_int(*eng); }
			owner = held;
			first = false;
		}
		return owner ? engine_access::get_type_info_object(*eng, owner->id) : engine_access::get_type_info_int(*eng);
	}

	// Map twin of the array rule: an `auto` key or value slot
	// (the parser leaves it null: plain `auto m`, `map<auto,V>`, `map<K,auto>`) infers its
	// type from a uniform primitive literal; an empty literal stays dynamic; mixed kinds
	// answer null with mixed_part set (1 = keys, 2 = values) so the caller raises. Spelled
	// `var` slots (base any) are never inferred. Callers already validated value
	// homogeneity for auto-value declarations.
	inline type_info_ptr infer_uniform_map_type(const script_value& map_value, type_info_ptr declared, engine* eng, int& mixed_part) {
		mixed_part = 0;
		if (!eng || map_value.raw_storage_index() != script_value::TYPEID_MAP) {
			return nullptr;
		}
		if (declared && !declared->is_map()) {
			return nullptr;   // `var m = {...}` (any) is not an auto slot: fully dynamic
		}
		const bool key_auto = !declared || !declared->key_type();
		const bool value_auto = !declared || !declared->value_type();
		if (!key_auto && !value_auto) {
			return nullptr;
		}
		const auto& entries = map_value.unchecked_as_map();
		if (entries.empty()) {
			return nullptr;
		}
		auto primitive_of = [&](const script_value& v, size_t& kind) -> bool {
			kind = v.deref().raw_storage_index();
			return kind == script_value::TYPEID_INT || kind == script_value::TYPEID_FLOAT || kind == script_value::TYPEID_STRING ||
			       kind == script_value::TYPEID_BOOL || kind == script_value::TYPEID_CHAR;
		};
		auto type_of_kind = [&](size_t kind) -> type_info* {
			switch (kind) {
				case script_value::TYPEID_INT: return engine_access::get_type_info_int(*eng);
				case script_value::TYPEID_FLOAT: return engine_access::get_type_info_float(*eng);
				case script_value::TYPEID_STRING: return engine_access::get_type_info_string(*eng);
				case script_value::TYPEID_BOOL: return engine_access::get_type_info_bool(*eng);
				default: return engine_access::get_type_info_char(*eng);
			}
		};
		type_info* key_type = key_auto ? nullptr : declared->key_type().get();
		type_info* value_type = value_auto ? nullptr : declared->value_type().get();
		if (key_auto) {
			size_t first = 0;
			if (primitive_of(entries.begin()->first, first)) {
				bool uniform = true;
				for (const auto& entry : entries) {
					size_t k = 0;
					if (!primitive_of(entry.first, k) || k != first) { uniform = false; break; }
				}
				if (!uniform) { mixed_part = 1; return nullptr; }
				key_type = first == script_value::TYPEID_INT ? uniform_int_type(entries, [](const auto& entry) -> const script_value& { return entry.first; }, eng) : type_of_kind(first);
			}
		}
		if (value_auto) {
			size_t first = 0;
			if (primitive_of(entries.begin()->second, first)) {
				bool uniform = true;
				for (const auto& entry : entries) {
					size_t k = 0;
					if (!primitive_of(entry.second, k) || k != first) { uniform = false; break; }
				}
				if (!uniform) { mixed_part = 2; return nullptr; }
				value_type = first == script_value::TYPEID_INT ? uniform_int_type(entries, [](const auto& entry) -> const script_value& { return entry.second; }, eng) : type_of_kind(first);
			}
		}
		if (!key_type && !value_type) {
			return nullptr;   // nothing primitive to infer: stays as declared (dynamic)
		}
		return type_info_ptr{engine_access::get_type_info_map(*eng, key_type ? key_type : engine_access::get_type_info_any(*eng),
		                                            value_type ? value_type : engine_access::get_type_info_any(*eng))};
	}

	// The one message both backends raise at a failed boundary (byte-identical errors).

	// A byte buffer on either side of an int, float or byte buffer: the element rows (int into a byte range-checked,
	// a byte widening into int or float) on the raw payloads; any other
	// pair is the boxed loop's
	inline std::optional<container_boundary_outcome> convert_byte_buffer(const script_array& src, script_array::kind_t expected,
	                                                                    const type_info_ptr& element_type, const type_info_ptr& target_type, engine* eng) {
		using k = script_array::kind_t;
		const k sk = src.kind();
		const bool numeric_src = sk == k::i64 || byte_kind(sk);
		const bool numeric_dst = expected == k::i64 || expected == k::f64 || byte_kind(expected);
		if (!numeric_src || !numeric_dst || sk == expected) { return std::nullopt; }
		const size_t count = src.size();
		container_boundary_outcome out;
		script_value rebuilt = script_value::make_array(element_type, eng);
		script_array& dest = *rebuilt.get_array_storage();
		auto byte_at = [&](size_t i) -> script_int {
			return sk == k::u8 ? static_cast<script_int>(src.bytes()[i]) : static_cast<script_int>(static_cast<int8_t>(src.bytes()[i]));
		};
		if (byte_kind(expected)) {
			const bool is_signed = expected == k::i8;
			auto& bytes = dest.bytes();
			bytes.resize(count);
			for (size_t i = 0; i < count; ++i) {
				script_int v = 0;
				if (sk == k::i64) {
					v = src.ints()[i];
				} else {
					v = byte_at(i);
				}
				if (!byte_element_fits(is_signed, v)) { out.error = byte_range_error(eng, is_signed, v); return out; }
				bytes[i] = static_cast<uint8_t>(v);
			}
		} else if (expected == k::i64) {
			auto& ints = dest.ints();
			ints.resize(count);
			for (size_t i = 0; i < count; ++i) { ints[i] = byte_at(i); }
		} else {
			auto& floats = dest.floats();
			floats.resize(count);
			for (size_t i = 0; i < count; ++i) { floats[i] = static_cast<script_float>(byte_at(i)); }
		}
		rebuilt.set_type_info(target_type);
		out.value = std::move(rebuilt);
		return out;
	}

	// A rebuilt container of containers converts them one native level down: true when the stack has no room for it
	inline bool rebuild_too_deep(const type_info& element_type, container_boundary_outcome& out) {
		if ((element_type.base_type != script_value_type::jai_array_type && element_type.base_type != script_value_type::jai_map_type) || !native_stack_nesting_low()) { return false; }
		out.error = error_propagator{ make_error_code(runtime_error_code::max_recursion_depth), k_nesting_too_deep };
		return true;
	}

	// Every key and value a scalar or a text under the very type `declared` gives it: the map is a `declared` once it is called one
	inline bool map_holds_declared(const script_map& entries, const type_info& declared) {
		const type_info* const key = declared.key_type().get(), *const value = declared.value_type().get();
		const auto storage_of = [](const type_info* type) -> size_t {
			if (!type || type->is_enum) { return script_value::TYPEID_REFERENCE; }
			switch (type->base_type) {
				case script_value_type::jai_int_type: return script_value::TYPEID_INT;
				case script_value_type::jai_float_type: return script_value::TYPEID_FLOAT;
				case script_value_type::jai_string_type: return script_value::TYPEID_STRING;
				case script_value_type::jai_bool_type: return script_value::TYPEID_BOOL;
				case script_value_type::jai_char_type: return script_value::TYPEID_CHAR;
				default: return script_value::TYPEID_REFERENCE;   // which no entry of its own type is
			}
		};
		const size_t key_storage = storage_of(key), value_storage = storage_of(value);
		if (key_storage == script_value::TYPEID_REFERENCE || value_storage == script_value::TYPEID_REFERENCE) { return false; }
		return entries.every_unordered([=](const script_map::value_type& entry) {
			return entry.first.raw_storage_index() == key_storage && entry.first.type_info_raw() == key && entry.second.raw_storage_index() == value_storage && entry.second.type_info_raw() == value;
		});
	}

	// source_stays: the value goes on being its variable's or its container's, so a rebuilt array holds copies of its objects, never the objects themselves
	inline container_boundary_outcome enforce_container_boundary(script_value value, const type_info_ptr& target_type, engine* eng, bool source_stays) {
		container_boundary_outcome out;
		if (!target_type) {
			out.value = std::move(value);
			return out;
		}

		const auto target_base = target_type->base_type;
		if (target_base == script_value_type::jai_array_type &&
		    value.raw_storage_index() == script_value::TYPEID_ARRAY) {
			type_info_ptr element_type = target_type->element_type();
			const script_array* src = value.unchecked_array_node();
			if (!element_type || element_type->base_type == script_value_type::jai_any_type) {
				// open element type: allow-all. array<var> IS the script_value-vector form
				// (the representation rule), so a typed source reboxes into a fresh node
				// under the declared tag - its own buffer is untouched; a hetero source
				// passes through and keeps its own (possibly tighter) tag
				if (!element_type || !src->is_typed()) {
					out.value = std::move(value);
					return out;
				}
				const size_t count = src->size();
				script_value rebuilt = script_value::make_array(element_type, eng);
				auto& dest = *rebuilt.get_array_storage();
				dest.reserve(count);
				const bool copied = source_stays && src->kind() == script_array::kind_t::obj;
				for (size_t i = 0; i < count; ++i) {
					dest.push(copied ? src->get(i, eng).clone_element() : src->get(i, eng));
				}
				rebuilt.set_type_info(target_type);
				out.value = std::move(rebuilt);
				return out;
			}
			const auto target_elem_base = element_type->base_type;

			// The node kind this binding wants: raw buffers for the primitive element
			// types (the boundary kernel is THE typed-node producer)
			const script_array::kind_t expected_kind = kind_for_element(*element_type);

			// Proof by kind: a same-kind typed node cannot hold a mismatched element
			// (object buffers also need the same class: the kind alone says "objects")
			if (src->is_typed() && src->kind() == expected_kind &&
			    (expected_kind != script_array::kind_t::obj || same_object_class(value.get_type_info(), element_type, eng))) {
				value.set_type_info(target_type);
				out.value = std::move(value);
				return out;
			}

			if (byte_kind(expected_kind) || byte_kind(src->kind())) {
				if (auto direct = convert_byte_buffer(*src, expected_kind, element_type, target_type, eng)) { return std::move(*direct); }
			}

			bool needs_conversion = src->is_typed() || src->kind() != expected_kind;
			const size_t count = src->size();
			if (src->is_typed() && src->kind() != script_array::kind_t::obj) {
				// typed source elements are one primitive by construction: int/float cross-
				// convert into numeric targets, everything else is a mismatch
				const script_value_type src_elem = typed_kind_element_base(src->kind());
				const bool numeric_pair = src_elem == script_value_type::jai_int_type && target_elem_base == script_value_type::jai_float_type;
				const bool bool_int_pair = (src_elem == script_value_type::jai_bool_type && target_elem_base == script_value_type::jai_int_type) ||
				                           (src_elem == script_value_type::jai_int_type && target_elem_base == script_value_type::jai_bool_type);
				const bool math_pair = is_math_type(src_elem) && is_math_type(target_elem_base) && math::converts(src_elem, target_elem_base) && !math::narrows(src_elem, target_elem_base);
				const bool text_pair = (src_elem == script_value_type::jai_string_type && target_elem_base == script_value_type::jai_char_type) ||
				                       (src_elem == script_value_type::jai_char_type && target_elem_base == script_value_type::jai_string_type);
				if (!numeric_pair && !bool_int_pair && !math_pair && !text_pair && src_elem != target_elem_base) {
					out.offending = container_base_type_name(src_elem);
					out.expected = target_type->canonical_name();
					return out;
				}
			} else {
				// hetero elements by reference, object slots boxed: the same per-element check
				for (size_t i = 0; i < count; ++i) {
					script_value boxed(std::monostate{}, eng);
					const script_value* elem = nullptr;
					if (src->is_typed()) { boxed = src->get(i, eng); elem = &boxed; } else { elem = &src->values()[i]; }
					const script_value& element = *elem;
					const script_value& actual = element.is_reference() ? element.deref() : element;
					if (!container_element_compatible(actual, element_type, eng)) {
						out.offending = container_value_type_name(actual);
						out.expected = target_type->canonical_name();
						return out;
					}
					if (target_elem_base == script_value_type::jai_shared_ptr_type) {   // a class value never becomes a handle element
						if (const std::string held = value_for_handle_slot(actual); !held.empty()) { refuse_value_into_handle(held); }
					}
					if (element_type->is_signature()) {
						out.error = signature_slot_refusal(actual, *element_type, eng);
						if (out.error) { return out; }
					}
					if (actual.type() != target_elem_base &&
					    (target_elem_base == script_value_type::jai_int_type ||
					     target_elem_base == script_value_type::jai_float_type ||
					     target_elem_base == script_value_type::jai_bool_type || target_elem_base == script_value_type::jai_utf8_string_type || is_math_type(target_elem_base))) {
						needs_conversion = true;
					}
					if (element_type->is_enum && actual.type_info_raw() != element_type->enum_value_type) { needs_conversion = true; }
					if ((target_elem_base == script_value_type::jai_weak_ptr_type || target_elem_base == script_value_type::jai_object_type) &&
					    actual.type() == script_value_type::jai_shared_ptr_type) {
						needs_conversion = true;   // a shared handle downgrades, or a class element copies the object it names
					}
					if (null_of_another_type(actual, element_type.get())) { needs_conversion = true; }
					if (target_elem_base == script_value_type::jai_array_type || target_elem_base == script_value_type::jai_map_type) {
						// nested: the inner tag decides; an untagged or differently tagged inner
						// node is rebuilt through its own boundary
						if (actual.get_type_info().get() != element_type.get()) { needs_conversion = true; }
					}
				}
			}
			if (!needs_conversion) {
				stamp_taken_elements(value, element_type, source_stays);
				value.set_type_info(target_type);
				out.value = std::move(value);
				return out;
			}
			if (rebuild_too_deep(*element_type, out)) { return out; }
			const bool source_dies = !src->is_typed() && uniquely_held(value);   // a literal's elements are the copies it already made
			const bool loaded = eng && engine_access::restoring_data(*eng);
			script_value rebuilt = script_value::make_array(element_type, eng);
			auto& dest = *rebuilt.get_array_storage();
			dest.reserve(count);
			for (size_t i = 0; i < count; ++i) {
				// an array that goes gives its objects as they are, and a handle copies the object it names into the class element
				if (expected_kind == script_array::kind_t::obj && !source_stays) {
					script_value element = src->get(i, eng);
					if (element.is_shared_ptr_type()) { element = handle_pointee_element(element, element_type); } else { element_declared_stamp(element, element_type); }
					dest.push(std::move(element));
					continue;
				}
				auto converted = loaded ? convert_loaded_element(eng, src->get(i, eng), element_type) : source_dies ? convert_owned_element(eng, src->values()[i], element_type) : convert_container_element(eng, src->get(i, eng), element_type, !source_stays);
				if (!converted) {
					out.error = converted.error_value();
					return out;
				}
				dest.push(std::move(converted.value()));
			}
			rebuilt.set_type_info(target_type);
			out.value = std::move(rebuilt);
			return out;
		}

		if (target_base == script_value_type::jai_map_type &&
		    value.raw_storage_index() == script_value::TYPEID_MAP) {
			type_info_ptr key_type = target_type->key_type();
			type_info_ptr value_type = target_type->value_type();
			const bool key_open = !key_type || key_type->base_type == script_value_type::jai_any_type;
			const bool value_open = !value_type || value_type->base_type == script_value_type::jai_any_type;
			if (key_open && value_open) {
				out.value = std::move(value);
				return out;
			}
			const auto& entries = value.unchecked_as_map();
			if (map_holds_declared(entries, *target_type)) {
				value.set_type_info(target_type);
				out.value = std::move(value);
				return out;
			}
			bool needs_conversion = false;
			// A plain JSON object can supply UTF-8 keys. A mixed map must never merge a string with a utf8_string.
			const bool text_keys = !key_open && key_type->base_type == script_value_type::jai_utf8_string_type && eng && engine_access::restoring_data(*eng) &&
			                       std::all_of(entries.begin(), entries.end(), [](const auto& entry) { return entry.first.is_string(); });
			// the offending key or value, else null; keys never coerce numerically (converting 1.5 -> 1 could merge entries)
			auto mismatch = [&](const script_map::value_type& entry) -> const script_value* {
				const script_value& actual_key = entry.first.is_reference() ? entry.first.deref() : entry.first;
				if (!key_open && !text_keys && !(key_type->is_enum ? enum_slot_takes(*key_type, actual_key, eng) : map_key_kind_admits(actual_key.type(), map_key_kind(*key_type)))) { return &actual_key; }
				const script_value& actual = entry.second.is_reference() ? entry.second.deref() : entry.second;
				if (!value_open && !container_element_compatible(actual, value_type, eng)) { return &actual; }
				if (value_type && value_type->base_type == script_value_type::jai_shared_ptr_type) {   // a class value never becomes a handle entry
					if (const std::string held = value_for_handle_slot(actual); !held.empty()) { refuse_value_into_handle(held); }
				}
				return nullptr;
			};
			// the checks are pure: they run in the index's order, and only a failure walks the keys in order for the first one
			bool fits = true;
			entries.for_each_unordered([&](const script_map::value_type& entry) { if (fits && mismatch(entry)) { fits = false; } });
			if (!fits) {
				for (const auto& entry : entries) {
					if (const script_value* bad = mismatch(entry)) {
						out.offending = container_value_type_name(*bad);
						out.expected = target_type->canonical_name();
						return out;
					}
				}
			}
			if (value_type && value_type->is_signature()) {
				for (const auto& entry : entries) {
					out.error = signature_slot_refusal(entry.second.deref(), *value_type, eng);
					if (out.error) { return out; }
				}
			}
			entries.for_each_unordered([&](const script_map::value_type& entry) {
				if (!key_open && map_key_off_kind(entry.first.is_reference() ? entry.first.deref() : entry.first, *key_type)) {
					needs_conversion = true;   // a char key of a string map, or the reverse, stores in the declared kind, and an enum's value as an int
				}
				if (!key_open && key_type->is_enum && entry.first.deref().type_info_raw() != key_type->enum_value_type) { needs_conversion = true; }
				if (!value_open) {
					const script_value& actual = entry.second.is_reference() ? entry.second.deref() : entry.second;
					const auto value_base = value_type->base_type;
					if (enum_in_int_slot(actual, *value_type)) { needs_conversion = true; }
					if (actual.type() != value_base &&
					    (value_base == script_value_type::jai_int_type ||
					     value_base == script_value_type::jai_float_type ||
					     value_base == script_value_type::jai_bool_type || value_base == script_value_type::jai_char_type ||
					     value_base == script_value_type::jai_string_type || value_base == script_value_type::jai_utf8_string_type || is_math_type(value_base))) {
						needs_conversion = true;
					}
					if (value_type->is_enum && actual.type_info_raw() != value_type->enum_value_type) { needs_conversion = true; }
					if ((value_base == script_value_type::jai_weak_ptr_type || value_base == script_value_type::jai_object_type) &&
					    actual.type() == script_value_type::jai_shared_ptr_type) {
						needs_conversion = true;   // a shared handle downgrades, or a class value copies the object it names
					}
					if (null_of_another_type(actual, value_type.get())) { needs_conversion = true; }
					if ((value_base == script_value_type::jai_array_type || value_base == script_value_type::jai_map_type) &&
					    actual.get_type_info().get() != value_type.get()) {
						needs_conversion = true;   // nested value: rebuilt through its own boundary below
					}
				}
			});
			if (!needs_conversion) {
				stamp_taken_elements(value, value_type, source_stays);
				value.set_type_info(target_type);
				out.value = std::move(value);
				return out;
			}
			if (value_type && rebuild_too_deep(*value_type, out)) { return out; }
			const bool source_dies = uniquely_held(value);
			const bool loaded = eng && engine_access::restoring_data(*eng);
			script_value rebuilt = script_value::make_map(key_type, value_type, eng);
			auto& dest = rebuilt.get_map_storage();
			for (const auto& entry : entries) {
				const script_value& actual_key = entry.first.is_reference() ? entry.first.deref() : entry.first;
				auto converted = loaded ? convert_loaded_element(eng, entry.second, value_type) : source_dies ? convert_owned_element(eng, entry.second, value_type) : convert_container_element(eng, entry.second, value_type, !source_stays);
				if (!converted) {
					out.error = converted.error_value();
					return out;
				}
				if (text_keys) {
					dest->emplace(script_value::make_utf8(actual_key.as_string(), eng), std::move(converted.value()));
					continue;
				}
				if (!key_open && (key_type->is_enum || map_key_off_kind(actual_key, *key_type))) {   // admitted above
					auto key = map_key_in_type(actual_key, *key_type, eng);
					if (!key) {
						out.error = key.error_value();
						return out;
					}
					dest->emplace(std::move(key.value()), std::move(converted.value()));
					continue;
				}
				dest->emplace(loaded ? script_value(actual_key) : actual_key.clone(), std::move(converted.value()));   // a loaded key's hook is still to run
			}
			rebuilt.set_type_info(target_type);
			if (loaded && dest->has_class_keys()) { engine_access::defer_post_load(*eng, rebuilt, 0); }
			out.value = std::move(rebuilt);
			return out;
		}

		// not the shapes this kernel guards (incl. reference/borrow-backed values):
		// unchanged, exactly today's behavior
		out.value = std::move(value);
		return out;
	}

	// What one depth of an auto container literal holds, unified across every sibling at that depth (deduce_auto_container)
	struct auto_level {
		enum kind_t : uint8_t { empty, scalar, ints, object_value, handle, array, map, opaque };
		kind_t kind = empty;
		script_value_type type = script_value_type::jai_null_type;   // scalar: float, string, bool, char, a math kind; opaque: the kind, no type deduced
		const type_info* exact = nullptr;   // scalar: a typed buffer's element type no kind spells (array<uint8>)
		const type_info* enum_owner = nullptr;   // ints: the enum every one is a value of
		bool plain_int = false;                  // ints: a plain int, or two enums, met: int
		const class_definition* cls = nullptr;   // object_value, handle: the class, the nearest common base so far
		bool weak = false;                       // handle: a weak_ptr
		auto_level* element = nullptr;           // array: its elements; map: its values (auto_level_pool's)
		auto_level* key = nullptr;               // map: its keys
		// nothing, and a null beside handles, say no type: the other side's stands
		bool yields_to(const auto_level& a_other) const { return kind == empty || (kind == opaque && type == script_value_type::jai_null_type && a_other.kind == handle); }
	};

	// One deduction's levels: a small fixed block on the stack, the heap only past it
	struct auto_level_pool {
		std::array<auto_level, 16> fixed;
		size_t used = 0;
		std::vector<std::unique_ptr<auto_level>> spilled;
		auto_level* make() {
			if (used < fixed.size()) { return &fixed[used++]; }
			return spilled.emplace_back(std::make_unique<auto_level>()).get();
		}
	};

	// a class with its ancestors (itself first), each once
	inline void auto_class_ancestors(const class_definition* a_class, std::vector<const class_definition*>& a_out) {
		if (std::find(a_out.begin(), a_out.end(), a_class) != a_out.end()) { return; }
		a_out.push_back(a_class);
		for (const auto& parent : a_class->get_parent_classes()) {
			if (parent) { auto_class_ancestors(parent.get(), a_out); }
		}
		if (const auto base = a_class->get_cpp_base_class()) { auto_class_ancestors(base.get(), a_out); }
	}

	// The nearest common base of two classes: the common ancestor no other common ancestor derives from. Null when there is none, or
	// when several are (a host class's several jai::bases): two_bases says which
	inline const class_definition* auto_common_base(const class_definition* a_left, const class_definition* a_right, bool& a_two_bases) {
		a_two_bases = false;
		if (a_left == a_right) { return a_left; }
		std::vector<const class_definition*> left, right, common;
		auto_class_ancestors(a_left, left);
		auto_class_ancestors(a_right, right);
		for (const class_definition* c : left) {
			if (std::find(right.begin(), right.end(), c) != right.end()) { common.push_back(c); }
		}
		const class_definition* result = nullptr;
		for (const class_definition* c : common) {
			bool below = false;
			for (const class_definition* d : common) {
				if (d != c && d->derives_from(c)) { below = true; break; }
			}
			if (below) { continue; }
			if (result) { a_two_bases = true; return nullptr; }
			result = c;
		}
		return result;
	}

	enum class auto_mismatch : uint8_t { none, kind, no_base, two_bases };

	// The level two siblings share: a scalar its exact kind, ints their one enum or int, class values and class handles their nearest common
	// base, containers their elements' (keys') level, an empty side the other's and a null beside handles theirs
	inline auto_mismatch auto_unify(auto_level& a_into, auto_level& a_level, const class_definition*& a_left, const class_definition*& a_right) {
		if (a_level.yields_to(a_into)) { return auto_mismatch::none; }
		if (a_into.yields_to(a_level)) { a_into = std::move(a_level); return auto_mismatch::none; }
		if (a_into.kind != a_level.kind || a_into.weak != a_level.weak) { return auto_mismatch::kind; }
		switch (a_into.kind) {
			case auto_level::scalar:
			case auto_level::opaque:
				return a_into.type == a_level.type && a_into.exact == a_level.exact ? auto_mismatch::none : auto_mismatch::kind;
			case auto_level::ints:
				if (a_level.plain_int || a_into.enum_owner != a_level.enum_owner) { a_into.plain_int = true; }
				return auto_mismatch::none;
			case auto_level::object_value:
			case auto_level::handle: {
				if (!a_into.cls || !a_level.cls) { return a_into.cls == a_level.cls ? auto_mismatch::none : auto_mismatch::kind; }
				bool two_bases = false;
				const class_definition* base = auto_common_base(a_into.cls, a_level.cls, two_bases);
				if (!base) { a_left = a_into.cls; a_right = a_level.cls; return two_bases ? auto_mismatch::two_bases : auto_mismatch::no_base; }
				a_into.cls = base;
				return auto_mismatch::none;
			}
			case auto_level::map:
				if (auto_mismatch keys = auto_unify(*a_into.key, *a_level.key, a_left, a_right); keys != auto_mismatch::none) { return keys; }
				[[fallthrough]];
			case auto_level::array:
				return auto_unify(*a_into.element, *a_level.element, a_left, a_right);
			default:
				return auto_mismatch::none;
		}
	}

	template <bool Map, class Symbolizer>
	error_propagator auto_mismatch_error(auto_mismatch a_mismatch, size_t a_index, const class_definition* a_left, const class_definition* a_right,
	                                     const arity_count_symbols& a_counts, const Symbolizer& a_symbols) {
		const runtime_error_code code = Map ? runtime_error_code::map_value_type_mismatch : runtime_error_code::array_element_type_mismatch;
		if (a_mismatch == auto_mismatch::kind) {
			return homogeneity_error(code, Map ? auto_map_values : auto_array_elements, Map ? auto_map_values_at : auto_array_elements_at, a_index, a_counts, a_symbols);
		}
		return error_propagator{make_error_code(code), a_mismatch == auto_mismatch::no_base ? (Map ? auto_map_no_base : auto_array_no_base) : (Map ? auto_map_two_bases : auto_array_two_bases),
		                        a_symbols.intern(a_left->get_name()), a_symbols.intern(a_right->get_name())};
	}

	// The class an element of an auto literal has to the checker: the one its value is declared (a P local that holds a D is a P), the object's
	// own for a value under a var's stamp
	inline const class_definition* auto_element_class(const script_value& a_value, const class_definition* a_own, engine* a_engine) {
		const type_info* const tag = a_value.type_info_raw();
		if (!a_own || !tag || tag->base_type == script_value_type::jai_any_type || tag->dynamic_pointee || class_tag_id(*tag) == a_own->get_type_id()) { return a_own; }
		const auto declared = engine_access::get_class_definition(*a_engine, class_tag_id(*tag));
		return declared && a_own->derives_from(declared.get()) ? declared.get() : a_own;
	}

	// The level one value of an auto literal holds (a container's: its elements' every depth, unified, the first mismatch raised at the
	// index it sits at)
	template <class Symbolizer>
	checked_result<void> auto_level_of(const script_value& a_value_in, auto_level& a_out, auto_level_pool& a_pool, engine* a_engine, const arity_count_symbols& a_counts, const Symbolizer& a_symbols);

	template <bool Map, class Entries, class Symbolizer>
	checked_result<void> auto_entries_level(const Entries& a_entries, auto_level& a_out, auto_level_pool& a_pool, engine* a_engine, const arity_count_symbols& a_counts, const Symbolizer& a_symbols) {
		script_value_type kind = script_value_type::jai_null_type;
		size_t index = 0;
		for (const auto& entry : a_entries) {
			const script_value* raw;
			if constexpr (Map) { raw = &entry.second; } else { raw = &entry; }
			const script_value& value = raw->deref();
			const script_value_type type = value.type();
			if (kind == script_value_type::jai_null_type) {
				kind = type;
			} else if (type != kind && type != script_value_type::jai_null_type) {
				return auto_mismatch_error<Map>(auto_mismatch::kind, index, nullptr, nullptr, a_counts, a_symbols);
			}
			auto_level level;
			if (auto nested = auto_level_of(value, level, a_pool, a_engine, a_counts, a_symbols); !nested) { return nested; }
			const class_definition* left = nullptr;
			const class_definition* right = nullptr;
			if (auto_mismatch mismatch = auto_unify(a_out, level, left, right); mismatch != auto_mismatch::none) {
				return auto_mismatch_error<Map>(mismatch, index, left, right, a_counts, a_symbols);
			}
			++index;
		}
		return {};
	}

	template <class Symbolizer>
	checked_result<void> auto_level_of(const script_value& a_value_in, auto_level& a_out, auto_level_pool& a_pool, engine* a_engine, const arity_count_symbols& a_counts, const Symbolizer& a_symbols) {
		const script_value& value = a_value_in.deref();
		switch (value.raw_storage_index()) {
			case script_value::TYPEID_INT: {
				const type_info* stamp = value.type_info_raw();
				a_out.kind = auto_level::ints;
				a_out.enum_owner = stamp && stamp->is_enum ? stamp->enum_value_type : nullptr;
				a_out.plain_int = !a_out.enum_owner;
				return {};
			}
			case script_value::TYPEID_FLOAT: case script_value::TYPEID_STRING: case script_value::TYPEID_BOOL: case script_value::TYPEID_CHAR:
				a_out.kind = auto_level::scalar;
				switch (value.raw_storage_index()) {
					case script_value::TYPEID_FLOAT: a_out.exact = engine_access::get_type_info_float(*a_engine); break;
					case script_value::TYPEID_STRING: a_out.exact = engine_access::get_type_info_string(*a_engine); break;
					case script_value::TYPEID_BOOL: a_out.exact = engine_access::get_type_info_bool(*a_engine); break;
					default: a_out.exact = engine_access::get_type_info_char(*a_engine); break;
				}
				return {};
			case script_value::TYPEID_ARRAY: {
				a_out.kind = auto_level::array;
				a_out.element = a_pool.make();
				const script_array* node = value.unchecked_array_node();
				if (!node->is_typed()) { return auto_entries_level<false>(node->values(), *a_out.element, a_pool, a_engine, a_counts, a_symbols); }
				if (node->empty()) { return {}; }
				if (node->kind() == script_array::kind_t::i64) { a_out.element->kind = auto_level::ints; a_out.element->plain_int = true; return {}; }
				if (node->kind() == script_array::kind_t::obj) {   // class values: their classes unified as a hetero literal's
					std::vector<script_value> elements;
					elements.reserve(node->size());
					for (size_t i = 0; i < node->size(); ++i) { elements.push_back(node->get(i, a_engine)); }
					return auto_entries_level<false>(elements, *a_out.element, a_pool, a_engine, a_counts, a_symbols);
				}
				a_out.element->kind = auto_level::scalar;
				a_out.element->exact = typed_kind_element_type(node->kind(), a_engine);
				return {};
			}
			case script_value::TYPEID_MAP: {
				a_out.kind = auto_level::map;
				a_out.element = a_pool.make();
				a_out.key = a_pool.make();
				const script_map& map = value.unchecked_as_map();
				if (auto values = auto_entries_level<true>(map, *a_out.element, a_pool, a_engine, a_counts, a_symbols); !values) { return values; }
				for (const auto& entry : map) {   // the values' texts first, as the map rule gave them
					auto_level key;
					if (auto nested = auto_level_of(entry.first, key, a_pool, a_engine, a_counts, a_symbols); !nested) { return nested; }
					const class_definition* left = nullptr;
					const class_definition* right = nullptr;
					if (auto_unify(*a_out.key, key, left, right) != auto_mismatch::none) {
						return checked_result<void>(make_error_code(runtime_error_code::map_key_type_mismatch), "Map 'auto' requires homogeneous keys");
					}
				}
				return {};
			}
			case script_value::TYPEID_OBJECT: {
				const class_instance* instance = value.peek_class_instance();
				a_out.kind = value.is_shared_ptr_type() ? auto_level::handle : auto_level::object_value;
				a_out.cls = instance ? auto_element_class(value, instance->get_class_definition(), a_engine) : nullptr;
				if (!a_out.cls) { a_out.kind = auto_level::opaque; a_out.type = value.type(); }
				return {};
			}
			case script_value::TYPEID_NULL: case script_value::TYPEID_WEAK_PTR:
				a_out.weak = value.is_weak_ptr_type();
				if ((a_out.weak || value.is_shared_ptr_type()) && value.type_info_raw()->element_type()) {   // a null handle, a weak_ptr: the class it is declared with
					a_out.cls = engine_access::get_class_definition(*a_engine, class_tag_id(*value.type_info_raw())).get();
				}
				a_out.kind = a_out.cls ? auto_level::handle : auto_level::opaque;
				a_out.type = value.type();
				return {};
			default:
				a_out.kind = math::is_kind(value.raw_storage_index()) ? auto_level::scalar : auto_level::opaque;
				a_out.type = value.type();
				if (a_out.kind == auto_level::scalar) { a_out.exact = engine_access::get_type_info_math(*a_engine, value.type()); }
				return {};
		}
	}

	// The type a deduced level names: null where nothing is deduced (an opaque kind anywhere); an empty depth below the literal is var
	inline type_info* auto_level_type(const auto_level& a_level, engine* a_engine) {
		switch (a_level.kind) {
			case auto_level::empty: return engine_access::get_type_info_any(*a_engine);
			case auto_level::scalar: return const_cast<type_info*>(a_level.exact);
			case auto_level::ints:
				return !a_level.plain_int && a_level.enum_owner ? engine_access::get_type_info_object(*a_engine, a_level.enum_owner->id) : engine_access::get_type_info_int(*a_engine);
			case auto_level::object_value:
				return engine_access::get_type_info_object(*a_engine, a_level.cls->get_type_id());
			case auto_level::handle: {
				type_info* const object = engine_access::get_type_info_object(*a_engine, a_level.cls->get_type_id());
				return a_level.weak ? engine_access::get_type_info_weak_ptr(*a_engine, object) : engine_access::get_type_info_shared_ptr(*a_engine, object);
			}
			case auto_level::array: {
				type_info* element = auto_level_type(*a_level.element, a_engine);
				return element ? engine_access::get_type_info_array(*a_engine, element) : nullptr;
			}
			case auto_level::map: {
				type_info* key = auto_level_type(*a_level.key, a_engine);
				type_info* element = key ? auto_level_type(*a_level.element, a_engine) : nullptr;
				return element ? engine_access::get_type_info_map(*a_engine, key, element) : nullptr;
			}
			default: return nullptr;
		}
	}

	// The type an auto container literal deduces at every depth (the guide's auto section): one element type per depth, unified across
	// all siblings at that depth; the mismatches raise. Null: nothing to deduce (an empty literal, a kind no slot types), and the
	// declaration stays dynamic. A map declared with its key or value type spelled keeps the spelled part (map<auto, V>, map<K, auto>)
	// A flat array of one plain scalar kind (ints under one enum or none, floats, strings, bools, chars), its typed buffers included: the
	// element type in one pass. Null for any other shape, which the levels deduce (and whose mismatches they raise)
	inline type_info* auto_flat_scalar_element(const script_array& a_node, engine* a_engine) {
		if (a_node.is_typed()) {
			if (a_node.empty()) { return nullptr; }
			if (a_node.kind() == script_array::kind_t::i64) { return engine_access::get_type_info_int(*a_engine); }
			if (a_node.kind() == script_array::kind_t::obj) { return nullptr; }
			return const_cast<type_info*>(typed_kind_element_type(a_node.kind(), a_engine));
		}
		const auto& values = a_node.values();
		if (values.empty()) { return nullptr; }
		const script_value& first = values[0].deref();
		const size_t kind = first.raw_storage_index();
		const type_info* owner = nullptr;
		bool plain = true;
		switch (kind) {
			case script_value::TYPEID_INT: {
				const type_info* stamp = first.type_info_raw();
				owner = stamp && stamp->is_enum ? stamp->enum_value_type : nullptr;
				plain = !owner;
				break;
			}
			case script_value::TYPEID_FLOAT: case script_value::TYPEID_STRING: case script_value::TYPEID_BOOL: case script_value::TYPEID_CHAR: break;
			default: return nullptr;
		}
		for (size_t i = 1; i < values.size(); ++i) {
			const script_value& v = values[i].deref();
			if (v.raw_storage_index() != kind) { return nullptr; }
			if (kind == script_value::TYPEID_INT && !plain) {
				const type_info* stamp = v.type_info_raw();
				if (!stamp || !stamp->is_enum || stamp->enum_value_type != owner) { plain = true; }
			}
		}
		switch (kind) {
			case script_value::TYPEID_INT: return !plain ? engine_access::get_type_info_object(*a_engine, owner->id) : engine_access::get_type_info_int(*a_engine);
			case script_value::TYPEID_FLOAT: return engine_access::get_type_info_float(*a_engine);
			case script_value::TYPEID_STRING: return engine_access::get_type_info_string(*a_engine);
			case script_value::TYPEID_BOOL: return engine_access::get_type_info_bool(*a_engine);
			default: return engine_access::get_type_info_char(*a_engine);
		}
	}

	template <class Symbolizer>
	checked_result<type_info_ptr> deduce_auto_container(const script_value& a_container, const type_info* a_declared, const type_info_ptr* a_proven, engine* a_engine,
	                                                    const arity_count_symbols& a_counts, const Symbolizer& a_symbols) {
		const script_value& held = a_container.deref();
		// only a literal is given a type: a container declared with one keeps it
		if (const type_info* own = a_declared ? nullptr : held.type_info_raw(); own && (own->is_array() ? own->element_type() : own->is_map() && own->value_type())) {
			return type_info_ptr{};
		}
		const bool made = a_proven && *a_proven && (*a_proven)->base_type == script_value_type::jai_any_type;   // by a library call
		if (a_proven && !made && (!*a_proven || (*a_proven)->is_map() == held.is_map())) { return *a_proven; }   // the checker's (variable_decl::auto_literal_exact)
		JAI_CENSUS(container_validate);
		if (held.raw_storage_index() == script_value::TYPEID_ARRAY) {
			if (type_info* element = auto_flat_scalar_element(*held.unchecked_array_node(), a_engine)) { return type_info_ptr{engine_access::get_type_info_array(*a_engine, element)}; }
		}
		auto_level_pool pool;
		auto_level level;
		if (auto checked = auto_level_of(a_container, level, pool, a_engine, a_counts, a_symbols); !checked) {
			if (made) { return held.is_map() ? type_info_ptr{} : type_info_ptr{engine_access::get_type_info_array(*a_engine, engine_access::get_type_info_any(*a_engine))}; }
			return checked.error_value();
		}
		if ((level.kind != auto_level::array && level.kind != auto_level::map) || level.element->kind == auto_level::empty) { return type_info_ptr{}; }
		if (level.kind == auto_level::array) { return type_info_ptr{auto_level_type(level, a_engine)}; }
		// a part with nothing to deduce stays var, as the map rule always kept it
		type_info* key = a_declared && a_declared->is_map() && a_declared->key_type() ? a_declared->key_type().get() : auto_level_type(*level.key, a_engine);
		type_info* value = a_declared && a_declared->is_map() && a_declared->value_type() ? a_declared->value_type().get() : auto_level_type(*level.element, a_engine);
		if (!key && !value) { return type_info_ptr{}; }
		type_info* any = engine_access::get_type_info_any(*a_engine);
		return type_info_ptr{engine_access::get_type_info_map(*a_engine, key ? key : any, value ? value : any)};
	}

} // namespace jai::detail
