#pragma once

#ifndef __JAISCRIPT_CORE_TYPE_INFO_HPP__
#define __JAISCRIPT_CORE_TYPE_INFO_HPP__

#include "types.hpp"
#include <jaiscript/jaiscript_fwd.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/math/adapter.hpp>
#include <vector>
#include <memory>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <string_view>

namespace jai {

    // The script spelling of a math kind (the type name, reflect::type_of, diagnostics); null for any other type
    constexpr const char* math_type_name(script_value_type kind) noexcept {
        switch (kind) {
            case script_value_type::jai_vec2_type: return "math::vec2";
            case script_value_type::jai_vec3_type: return "math::vec3";
            case script_value_type::jai_vec4_type: return "math::vec4";
            case script_value_type::jai_color_type: return "math::color";
            case script_value_type::jai_ivec2_type: return "math::ivec2";
            case script_value_type::jai_ivec3_type: return "math::ivec3";
            default: return nullptr;
        }
    }
    constexpr bool is_math_type(script_value_type kind) noexcept { return math_type_name(kind) != nullptr; }

    // A base type's script spelling in diagnostics
    inline constexpr std::string_view base_type_spelling(script_value_type type) {
        switch (type) {
            case script_value_type::jai_null_type: return "null";
            case script_value_type::jai_int_type: return "int";
            case script_value_type::jai_float_type: return "float";
            case script_value_type::jai_string_type: return "string";
            case script_value_type::jai_utf8_string_type: return "utf8_string";
            case script_value_type::jai_char_type: return "char";
            case script_value_type::jai_bool_type: return "bool";
            case script_value_type::jai_array_type: return "array";
            case script_value_type::jai_map_type: return "map";
            case script_value_type::jai_object_type: return "object";
            case script_value_type::jai_function_type: return "function";
            case script_value_type::jai_reference_type: return "reference";
            case script_value_type::jai_shared_ptr_type: return "shared_ptr";
            case script_value_type::jai_weak_ptr_type: return "weak_ptr";
            case script_value_type::jai_any_type: return "any";
            case script_value_type::jai_invalid_type: return "invalid";
            case script_value_type::jai_profile_section_type: return "profile::section";
            default: return math_type_name(type) ? math_type_name(type) : "unknown";
        }
    }
    // The math kind a fused type token names ("math::vec3", lexer.cpp); jai_null_type for any other spelling
    constexpr script_value_type math_type_from_name(std::string_view name) noexcept {
        if (name == "math::vec2") return script_value_type::jai_vec2_type;
        if (name == "math::vec3" || name == "math::color3") return script_value_type::jai_vec3_type;   // one type of two names
        if (name == "math::vec4") return script_value_type::jai_vec4_type;
        if (name == "math::color") return script_value_type::jai_color_type;
        if (name == "math::ivec2") return script_value_type::jai_ivec2_type;
        if (name == "math::ivec3") return script_value_type::jai_ivec3_type;
        return script_value_type::jai_null_type;
    }

    // A template instance's registered name: the base, then each argument's spelling (type_info::spelling for a script
    // type, type_name_helper for a C++ one), so the parser's Box<array<int>> and a host's Box<std::vector<int64_t>> name
    // one class. The arguments are joined with ", " (Pair<string, int>); a builtin container's own name is not
    // (map<string,int>, type_info::canonical_name).
    inline std::string template_instance_name(std::string_view base, const std::vector<std::string>& arguments) {
        std::string name(base);
        name += '<';
        for (size_t i = 0; i < arguments.size(); ++i) {
            if (i) { name += ", "; }
            name += arguments[i];
        }
        name += '>';
        return name;
    }

    // Name<A, B>: the base name and the text of each argument, cut at the commas of the name's own brackets; false for a
    // name that spells no argument list
    bool template_name_arguments(std::string_view name, std::string_view& base, std::vector<std::string_view>& arguments);

    // The sized numbers a host template's argument is spelled by (jai::type_name_helper, core/template_binder.hpp: int8 int16
    // int32, uint8 uint16 uint32 uint, float32) are no script types: the kind a value of one reads as, jai_int_type or
    // jai_float_type, and jai_null_type for any other name
    script_value_type sized_number_kind(std::string_view spelling);

    // Where a class's qualified name parts from its namespace: its last "::" outside the brackets of an instance's arguments
    // (shop::Shelf<shop::Item> is Shelf<shop::Item> of shop), npos for a name no namespace qualifies
    size_t class_qualifier_cut(std::string_view name);

    // Forward declarations
    class type_info;

    // Wrapper for type_info* to enable operator overloading and prevent pointer comparison bugs
    struct type_info_ptr {
        type_info* ptr = nullptr;

        type_info_ptr() = default;
        JAI_FORCEINLINE type_info_ptr(type_info* p) : ptr(p) {}
        type_info_ptr(std::nullptr_t) : ptr(nullptr) {}

        type_info* operator->() const { return ptr; }
        type_info& operator*() const { return *ptr; }
        operator type_info*() const { return ptr; }
        explicit operator bool() const { return ptr != nullptr; }

        // Get the raw pointer
        type_info* get() const { return ptr; }
    };

    // Represents complete type information including generic parameters
    class engine;

    // a value's tag word holds a type_info pointer above its index byte and engine-made flag (value.hpp)
    inline constexpr size_t k_value_tag_alignment = 512;

    class alignas(k_value_tag_alignment) type_info {
    public:
        script_value_type base_type;
        // An enum's types, set when its declaration runs (engine::note_enum): the interned object spelling of its name, which a
        // slot declares, and the int type its values are stamped with (a stamp of the first lands as the second: set_type_info)
        bool is_enum = false;
        bool enum_flags = false;   // an enum_flags: its values are its flags' bits combined, enum_mask the bits it declares
        // coroutine<Y>, a coroutine handle's type: an object type named by its spelling whose one parameter is the type each yield
        // and the return convert to (engine::get_type_info_coroutine)
        bool is_coroutine = false;
        // A type (or compound type wrapping one) that may only live in function locals (e.g. snapshot_scope)
        bool local_only = false;
        // a class's: a constructor that converts into it takes its argument by a T&, which binds what the argument names (C++). Never cleared: the
        // constructor a conversion picks decides
        bool converts_places = false;
        std::string type_name;  // For Object<T>, this would be the class name
        uint64_t id = 0;        // Interned canonical name for O(1) type comparison

        // Generic type parameters
        std::vector<type_info_ptr> type_params;

        // Native type information for serialization
        size_t native_size = 0;     // Size in bytes of the native C++ type
        bool is_signed = true;      // For integral types

        // shared_ptr held by a var-DECLARED variable: '=' with a
        // handle rhs REBINDS unchecked across classes. Same name/id/element as the
        // plain spelling (every other read behaves identically); interned as a twin
        // via engine::get_type_info_var. Excluded from equals().
        bool dynamic_pointee = false;

        // A typed container held by a var slot: the container keeps its element/key/value types (every element
        // boundary reads it), the slot stays dynamic ('=' takes any value). Same name/id/element as the plain spelling;
        // interned as a twin via engine::get_type_info_var. Excluded from equals().
        bool dynamic_slot = false;

        // On a map type: its key type is none, any, a float, a bool, a char, a string or the plain int, which no enum can be, so no
        // key a read gives is refused (an enum-keyed map's reads take a key as its stores do). Derived from the key type wherever the
        // map type is made or interned (derive_map_key_facts), so a type a cached bite names carries it as a parsed one does
        bool map_key_cannot_refuse = false;
        // the storage index (script_value::TYPEID_*) of a key a miss asks nothing of: 0xFF no key is asked (no key type), 0xFE every key is
        // (an enum's, a key type no scalar index names)
        uint8_t map_key_miss_index = 0xFF;
        type_info_ptr map_plain_value_type;   // the value type where map_key_cannot_refuse holds, else null: a read's one load answers both
        void derive_map_key_facts();

        // A reference whose DECLARED type is T (`int& r = v`, cast<int&>(v)): the T& twin a store through
        // it converts by T's table before the storage's own rules. Same name/id/element as the plain T&; interned via
        // engine::get_type_info_declared_reference. Excluded from equals().
        bool declared_reference = false;
        type_info* declared_referent = nullptr;   // on the declared twin: T, one load from the reference value's stamp
        // on the declared twin: the storage index a value of T's kind has (int, float, bool, string), or 0xFF when every store
        // runs T's table; 0 on every other type_info (a store through it decides with one compare)
        uint8_t declared_kind = 0;

        // Engine-interned "T&" twin cache (engine::get_type_info_reference fast path -
        // elides the intern-map lookup on every reference mint). Only meaningful on the
        // INTERNED instance; pre-intern copies carry a discarded value. Excluded from
        // equals(). Written only outside parallel regions (workers read prewarmed values).
        type_info* cached_reference_type = nullptr;
        type_info* cached_declared_reference_type = nullptr;   // the declared_reference twin, the same way

        // The twin a var holds this type's values as (an enum's, a handle's, a typed container's), kept as cached_reference_type is, so a
        // var store stamps with no lookup; note_enum sets it on each of an enum's types.
        type_info* var_type = nullptr;

        // enum_value_type on both of an enum's types; enum_numbers and enum_names in declaration order, a name beside its number. Excluded from equals().
        type_info* enum_value_type = nullptr;
        std::vector<int64_t> enum_numbers;
        std::vector<std::string> enum_names;
        int64_t enum_mask = 0;
        bool enum_holds(int64_t number) const {
            if (enum_flags) { return (number & ~enum_mask) == 0; }
            for (int64_t held : enum_numbers) { if (held == number) { return true; } }
            return false;
        }
        // on an enum's type: the name a number shows and saves as, the first declared with it; null when no name has it
        const std::string* enum_name_of(int64_t number) const noexcept {
            for (size_t i = 0; i < enum_names.size(); ++i) { if (enum_numbers[i] == number) { return &enum_names[i]; } }
            return nullptr;
        }
        // on an enum's type: the number a declared name has, an enum_flags' also names joined by '|' and {} for none; false for text
        // that names no value
        bool enum_number_of(std::string_view name, int64_t& number) const noexcept {
            if (enum_flags) { return flags_number_of(enum_names, enum_numbers, name, number); }
            for (size_t i = 0; i < enum_names.size(); ++i) { if (enum_names[i] == name) { number = enum_numbers[i]; return true; } }
            return false;
        }
        // an enum_flags' names joined by '|' (spaces around each) or {}, among names (a host enum's registration reads its own)
        static bool flags_number_of(const std::vector<std::string>& names, const std::vector<int64_t>& numbers, std::string_view text, int64_t& number) noexcept;
        // on an enum's type: whether an int's stamp is this enum's, a declared slot's or a var's (the int is one of its values)
        bool enum_owns(const type_info* stamp) const noexcept { return stamp && stamp->is_enum && stamp->enum_value_type == enum_value_type; }

        // Constructors
        type_info(script_value_type type) : base_type(type) {}
        type_info(script_value_type type, std::string_view name) : base_type(type), type_name(name) {}

        // Type checking
        bool is_array() const { return base_type == script_value_type::jai_array_type; }
        bool is_map() const { return base_type == script_value_type::jai_map_type; }
        bool is_object() const { return base_type == script_value_type::jai_object_type; }
        bool is_function() const { return base_type == script_value_type::jai_function_type; }
        // function<R(A...)>: a callable slot with a signature (the bare `function` spelling has none)
        bool is_signature() const { return base_type == script_value_type::jai_function_type && !type_params.empty(); }
        bool is_reference() const { return base_type == script_value_type::jai_reference_type; }
        bool is_weak_ptr() const { return base_type == script_value_type::jai_weak_ptr_type; }
        // a value of this type can own an instance (its end observable through a destructor, a weak_ptr or a use count): anything
        // but a scalar, a string, a math vector, a weak_ptr or a reference
        bool may_own_instance() const {
            switch (base_type) {
            case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
            case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
            case script_value_type::jai_reference_type: case script_value_type::jai_weak_ptr_type:
            case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_ivec2_type:
            case script_value_type::jai_ivec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
                return false;
            default:
                return true;
            }
        }
        // ...or hold one in an element, a key or a value
        bool may_hold_instance() const {
            if (base_type != script_value_type::jai_array_type && base_type != script_value_type::jai_map_type) { return may_own_instance(); }
            for (const type_info_ptr& part : type_params) { if (!part || part->may_hold_instance()) { return true; } }
            return type_params.empty();
        }
        // uint8 / int8: the one-byte element types of array<uint8> / array<int8> (a host's uint8_t stays a plain int)
        bool is_byte_element() const {
            return base_type == script_value_type::jai_int_type && native_size == 1 && (type_name == "uint8" || type_name == "int8");
        }

        // Get type parameters
        type_info_ptr element_type() const {  // For Array<T>, weak_ptr<T>, etc.
            return type_params.empty() ? nullptr : type_params[0];
        }

        type_info_ptr key_type() const {  // For Map<K,V>
            return type_params.empty() ? nullptr : type_params[0];
        }

        type_info_ptr value_type() const {  // For Map<K,V>
            return type_params.size() < 2 ? nullptr : type_params[1];
        }

        type_info_ptr return_type() const {  // For Function
            return type_params.empty() ? nullptr : type_params[0];
        }

        std::vector<type_info_ptr> arg_types() const {  // For Function
            if (type_params.size() <= 1) return {};

            return std::vector<type_info_ptr>(type_params.begin() + 1, type_params.end());
        }

        // script_string representation for debugging
        std::string to_string() const;

        // Canonical name for type interning (unique identifier for this type structure)
        // Examples: "int", "array<int>", "array<>", "map<string,int>", "map<,>"
        std::string canonical_name() const;

        // The script spelling a reader sees (reflection, reports): canonical_name with an untyped container spelled bare
        // ("array", "map") and a dynamic element as var ("map<string,var>"); "var" for any
        std::string spelling() const;

        // An instance's name from its arguments' types (template_instance_name over each one's spelling: Box<var>, never
        // Box<any>); "auto" for an argument still to be named
        static std::string instance_name(std::string_view base, const std::vector<type_info_ptr>& arguments);

        // Equality comparison
        bool equals(const type_info& other) const;

    private:
        friend class engine;  // Engine is responsible for creating and interning type_info objects
        friend class parser;  // Parser needs to create type_info during parsing
        friend class class_definition;  // Class definitions need to create type_info for their types

        // Factory methods for common types - private, only accessible by engine/parser/class_definition
        // These create type_info objects with interned canonical names
        static type_info make_int(string_symbolizer& symbolizer);

        static type_info make_float(string_symbolizer& symbolizer);

        static type_info make_string(string_symbolizer& symbolizer);

        static type_info make_utf8_string(string_symbolizer& symbolizer);

        static type_info make_math(string_symbolizer& symbolizer, script_value_type kind);
        // profile::section (profile::scoped's result)
        static type_info make_profile_section(string_symbolizer& symbolizer);

        static type_info make_bool(string_symbolizer& symbolizer);

        static type_info make_char(string_symbolizer& symbolizer);

        static type_info make_void(string_symbolizer& symbolizer);

        // any type (var keyword) - dynamic typing, any value allowed
        static type_info make_any(string_symbolizer& symbolizer);

        static type_info make_invalid(string_symbolizer& symbolizer);

        // Factory methods for specific native types
        static type_info make_int8(string_symbolizer& symbolizer);

        static type_info make_uint8(string_symbolizer& symbolizer);

        // Array<T>
        static type_info make_array(string_symbolizer& symbolizer, type_info_ptr element_type);

        // Map<K,V>
        static type_info make_map(string_symbolizer& symbolizer, type_info_ptr keyType, type_info_ptr valueType);

        // Object<T>
        static type_info make_object(string_symbolizer& symbolizer, std::string_view className);

        // weak_ptr<T>
        static type_info make_weak_ptr(string_symbolizer& symbolizer, type_info_ptr pointee_type);

        // shared_ptr<T>
        static type_info make_shared_ptr(string_symbolizer& symbolizer, type_info_ptr pointee_type);

        // T&
        static type_info make_reference(string_symbolizer& symbolizer, type_info_ptr referenced_type);

        // C++ bound value
        static type_info make_cpp_bound(string_symbolizer& symbolizer, type_info_ptr bound_type);

        // Function<ReturnType(Args...)>
        // The `function` spelling (a slot taking any callable or null, a std::function's rule)
        static type_info make_callable(string_symbolizer& symbolizer);

        static type_info make_function(string_symbolizer& symbolizer, type_info_ptr return_type, std::vector<type_info_ptr> arg_types);

        // coroutine<Y>
        static type_info make_coroutine(string_symbolizer& symbolizer, type_info_ptr yield_type);

        // An integral or floating C++ type of that size, as make<T> reaches it
        static type_info make_native_int(string_symbolizer& symbolizer, size_t native_size, bool is_signed);
        static type_info make_native_float(string_symbolizer& symbolizer, size_t native_size);

        // Template factory method for C++ types
        template<typename T>
        static type_info make(string_symbolizer& symbolizer) {
            if constexpr (std::is_same_v<T, script_int>) {
                return make_int(symbolizer);
            } else if constexpr (std::is_same_v<T, script_float>) {
                return make_float(symbolizer);
            } else if constexpr (std::is_same_v<T, script_string>) {
                return make_string(symbolizer);
            } else if constexpr (std::is_same_v<T, script_bool>) {
                return make_bool(symbolizer);
            } else if constexpr (std::is_same_v<T, script_char>) {
                return make_char(symbolizer);
            } else if constexpr (std::is_same_v<T, void>) {
                return make_void(symbolizer);
            } else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
                // All integral types (int, long, etc.) map to script_int
                return make_native_int(symbolizer, sizeof(T), std::is_signed_v<T>);
            } else if constexpr (std::is_floating_point_v<T>) {
                // All floating point types (float, double) map to script_float
                return make_native_float(symbolizer, sizeof(T));
            } else if constexpr (math_adapted<T>) {
                return make_math(symbolizer, math_adapter<std::remove_cv_t<T>>::kind);
            } else {
                // For custom types, create an object type with the type name
                return make_object(symbolizer, typeid(T).name());
            }
        }
    };

    // Equality operators for type_info_ptr - compares content, not addresses
    inline bool operator==(type_info_ptr lhs, type_info_ptr rhs) {
        if (lhs.ptr == rhs.ptr) return true;
        if (!lhs.ptr || !rhs.ptr) return false;
        return lhs.ptr->equals(*rhs.ptr);
    }

    inline bool operator!=(type_info_ptr lhs, type_info_ptr rhs) {
        return !(lhs == rhs);
    }

    // Example usage in JaiScript syntax:
    // int x = 5;                           // type_info::make_int()
    // array<int> nums = {1, 2, 3};         // type_info::make_array(make_int())
    // map<string, int> scores;             // type_info::make_map(make_string(), make_int())
    // weak_ptr<Creature> creature;         // type_info::make_weak_ptr(make_object("Creature"))
    // Function<int(float, float)> add;     // type_info::make_function(make_int(), {make_float(), make_float()})
    
} // namespace jai

#endif // __JAISCRIPT_CORE_TYPE_INFO_HPP__