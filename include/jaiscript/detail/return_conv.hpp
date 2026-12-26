#pragma once

#ifndef __JAISCRIPT_DETAIL_RETURN_CONV_HPP__
#define __JAISCRIPT_DETAIL_RETURN_CONV_HPP__

// Typed-return classification shared by both backends: which route a `return` takes
// through the one typed-slot table (typed_slot.hpp). Derived from the declared return
// type alone (engine-independent), memoized per function through return_conv_of.
// none = untyped/any/void/auto (deref only); ref = the pass-through kernel
// (ref_lvalue.hpp ref_return_pass_through); prim_* = a storage-matching plain result is
// the identity (exactly what the table's identity row yields); check = the full table, math_* too,
// but for a result under the declared type's own word.

#include <jaiscript/core/type_info.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/uniquely_held.hpp>

namespace jai::detail {

    enum class return_conv : uint8_t {
        unclassified = 0,
        none,
        ref,
        prim_int,
        prim_float,
        prim_bool,
        prim_char,
        prim_string,
        prim_shared,
        check,
        math_vec2, math_ivec2, math_vec3, math_ivec3, math_vec4, math_color,   // in the order of the storages
    };

    constexpr return_conv math_return_conv(size_t storage) noexcept {
        return static_cast<return_conv>(static_cast<size_t>(return_conv::math_vec2) + storage - script_value::TYPEID_VEC2);
    }
    static_assert(math_return_conv(script_value::TYPEID_COLOR) == return_conv::math_color, "math_return_conv: the math storages moved");

    inline return_conv classify_return_conv(const type_info* t) {
        if (!t || t->base_type == script_value_type::jai_any_type) {
            return return_conv::none;
        }
        if (t->base_type == script_value_type::jai_reference_type) {
            return return_conv::ref;
        }
        if ((t->type_name.empty() && !t->is_signature()) || t->type_name == "void" || t->type_name == "auto") {   // a signature has no name
            return return_conv::none;
        }
        switch (t->base_type) {
            case script_value_type::jai_int_type: return return_conv::prim_int;
            case script_value_type::jai_float_type: return return_conv::prim_float;
            case script_value_type::jai_bool_type: return return_conv::prim_bool;
            case script_value_type::jai_char_type: return return_conv::prim_char;
            case script_value_type::jai_string_type: return return_conv::prim_string;
            case script_value_type::jai_shared_ptr_type: return return_conv::prim_shared;   // a handle binds a handle slot as-is, whatever its pointee
            case script_value_type::jai_vec2_type: case script_value_type::jai_ivec2_type: case script_value_type::jai_vec3_type:
            case script_value_type::jai_ivec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
                return math_return_conv(script_value::math_index_of(t->base_type));
            default: return return_conv::check;   // a weak_ptr<T> among them: the table judges the pointer's class
        }
    }

    // Memo on script_defined_function / function_decl::backend_return_conv (mutable; the function's is atomic, the
    // lanes of a parallel region filling one callback's at once)
    template <typename F>
    inline return_conv return_conv_of(const F& fn) {
        uint8_t conv = fn.backend_return_conv;
        if (conv == 0) {
            conv = static_cast<uint8_t>(classify_return_conv(fn.return_type.get()));
            fn.backend_return_conv = conv;
        }
        return static_cast<return_conv>(conv);
    }

    // prim_* lanes: a plain result of the declared storage under the declared type's own stamp, or under none, needs no conversion (the
    // raw index excludes bound values and references, which take the full route; another stamp takes the table's row, which leaves the
    // declared one)
    inline constexpr uint8_t return_prim_storage[] = {   // by prim_* class, from prim_int: the storage its declared type holds
        static_cast<uint8_t>(script_value::TYPEID_INT), static_cast<uint8_t>(script_value::TYPEID_FLOAT), static_cast<uint8_t>(script_value::TYPEID_BOOL),
        static_cast<uint8_t>(script_value::TYPEID_CHAR), static_cast<uint8_t>(script_value::TYPEID_STRING)};
    static_assert(static_cast<uint8_t>(return_conv::prim_string) - static_cast<uint8_t>(return_conv::prim_int) == 4, "return_prim_storage: the prim_* classes moved");
    constexpr bool return_conv_scalar(return_conv conv) noexcept { return conv >= return_conv::prim_int && conv <= return_conv::prim_string; }
    inline bool return_conv_identity(return_conv conv, const script_value& v, const type_info* declared) noexcept {
        return return_conv_scalar(conv) && (v.type_info_raw() == declared || !v.type_info_raw()) &&
               v.raw_storage_index() == return_prim_storage[static_cast<uint8_t>(conv) - static_cast<uint8_t>(return_conv::prim_int)];
    }


    // ---- By-value return materialization (C++ [stmt.return]) ----
    // The result of a by-value `return e;` aliases nothing the callee could name. Operand
    // classes (return_stmt::return_operand_class memo on the interpreter, the compiler's
    // operand on the vm): a temporary (call, literal, operator, construction) moves; `this` is the
    // receiver its caller still holds, so it copies (C++'s `return *this;`: classify_returned);
    // an lvalue read (member, element, ternary over lvalues, assignment) copies through the
    // ONE store kernel (clone_for_assignment: values deep-copy, shared_ptr handles share,
    // scalars/strings are copies already), unless a getter or a class's operator[] made what was read, which nothing else
    // holds then; an identifier copies too unless it names the
    // callee's OWN slot, whose payload moves out of the dying frame instead (NRVO /
    // implicit move; never a reference parameter's or declaration's). A member read off a call's result (`make().m`, C++'s xvalue) moves when
    // nothing else holds the value it read (the temporary died with the read) and copies when
    // something does (a handle's object other handles keep). A reference result (element read,
    // ref-returning call) copies its target the same way. `-> T&` returns and the top-level
    // program's `return` never enter here. Both backends run exactly these functions.
    inline constexpr uint8_t return_operand_unclassified = 0;
    inline constexpr uint8_t return_operand_temporary = 1;
    inline constexpr uint8_t return_operand_ident = 2;
    inline constexpr uint8_t return_operand_lvalue = 3;
    inline constexpr uint8_t return_operand_temporary_member = 4;   // a member chain over a call that may yield a handle
    inline constexpr uint8_t return_operand_value_member = 5;       // a member chain over a call that yields a class by value: an xvalue
    inline constexpr uint8_t return_operand_parameter = 6;          // the callee's own by-value parameter
    inline constexpr uint8_t return_operand_place = 7;              // a member or element a name reaches, or a conditional over those and names

    // the call a member chain reads through (null: the chain starts elsewhere)
    inline const call_expr* member_chain_call(const expression* e) noexcept {
        while (e && e->get_type() == node_type::member_expr) {
            const auto* m = static_cast<const member_expr*>(e);
            if (m->is_static) return nullptr;
            e = m->object.get();
        }
        return e && e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
    }
    inline bool member_of_call_result(const expression* e) noexcept { return member_chain_call(e) != nullptr; }

    // either operand's value, a conditional's or a ??'s
    inline uint8_t either_return_operand(uint8_t a, uint8_t b) noexcept {
        if (a == return_operand_temporary && b == return_operand_temporary) { return return_operand_temporary; }
        const auto unshared_is_made = [](uint8_t c) { return c == return_operand_temporary || c == return_operand_ident || c == return_operand_place; };
        return unshared_is_made(a) && unshared_is_made(b) ? return_operand_place : return_operand_lvalue;
    }

    inline uint8_t classify_return_operand(const expression* e) noexcept {
        if (!e) return return_operand_temporary;
        const auto chain = [e] { return reads_part_of_temporary(e) ? return_operand_lvalue : return_operand_place; };
        switch (e->get_type()) {
            // a reference names its caller's storage, whatever its slot holds: a T& operator's holds the operand itself
            case node_type::identifier_expr: return static_cast<const identifier_expr*>(e)->binding.reference_declaration ? return_operand_lvalue : return_operand_ident;
            case node_type::member_expr: return member_of_call_result(e) ? return_operand_temporary_member : chain();
            case node_type::assignment_expr: return return_operand_lvalue;
            case node_type::binary_expr: {
                const auto* b = static_cast<const binary_expr*>(e);
                if (b->op.type == token_type::question_question) { return either_return_operand(classify_return_operand(b->left.get()), classify_return_operand(b->right.get())); }
                return b->op.type == token_type::left_bracket ? chain() : return_operand_temporary;
            }
            case node_type::ternary_expr: {
                const auto* t = static_cast<const ternary_expr*>(e);
                return either_return_operand(classify_return_operand(t->then_expression.get()), classify_return_operand(t->else_expression.get()));
            }
            default: return return_operand_temporary;
        }
    }

    // Raw indexes a by-value return hands out as they are: scalars, strings, math values, functions and
    // handles are copies already (the prim_* identity lanes see exactly the value they saw).
    // The ONE-test fast head of every return door: a plain result runs the pre-materialization
    // door byte for byte.
    inline constexpr uint32_t return_plain_mask =
        (1u << script_value::TYPEID_NULL) | (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) |
        (1u << script_value::TYPEID_STRING) | (1u << script_value::TYPEID_CHAR) | (1u << script_value::TYPEID_BOOL) |
        (1u << script_value::TYPEID_FUNCTION) | (1u << script_value::TYPEID_WEAK_PTR) |
        script_value::k_math_storages;   // a copy shares its node, which a write unshares
    inline bool return_value_plain(const script_value& v) noexcept {
        return ((1u << v.raw_storage_index()) & return_plain_mask) != 0;
    }

    // In place: a reference copies its target; a heavy lvalue read and a host object a T& result lends deep-copy (bound
    // values decode); a heavy temporary and every plain value stay as they are. An object a scalar return type converts is
    // read in place (slot_converts_object).
    inline void materialize_return_value(script_value& v, bool lvalue_read, const type_info* declared = nullptr) {
        if (return_value_plain(v)) return;
        if (slot_converts_object(v.deref(), declared)) [[unlikely]] {
            if (v.is_reference()) { v = script_value(v.deref()); }
            return;
        }
        if (!v.is_reference()) {
            const type_info* tag = v.type_info_raw();
            if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) return;   // a shared handle's copy is itself (clone_for_assignment shares it)
        }
        if (lvalue_read || v.is_reference() || borrows_host_object(v)) { v = clone_for_assignment(v); }
    }

    // The operand class with C++'s category of a member chain over a call: an xvalue when the call yields a class by value
    // (value_call(call), the backend's engine-aware test), else the chain may read through a handle
    template <class ValueCall>
    inline uint8_t classify_source(const expression* e, ValueCall&& value_call) {
        const uint8_t operand_class = classify_return_operand(e);
        if (operand_class != return_operand_temporary_member) { return operand_class; }
        const call_expr* call = member_chain_call(e);
        return call && value_call(*call) ? return_operand_value_member : operand_class;
    }

    // `this`, or a conditional that may yield it
    inline bool returns_receiver(const expression* e) noexcept {
        if (!e) return false;
        switch (e->get_type()) {
            case node_type::this_expr: return true;
            case node_type::ternary_expr: {
                const auto* t = static_cast<const ternary_expr*>(e);
                return returns_receiver(t->then_expression.get()) || returns_receiver(t->else_expression.get());
            }
            case node_type::binary_expr: {
                const auto* b = static_cast<const binary_expr*>(e);
                return b->op.type == token_type::question_question && (returns_receiver(b->left.get()) || returns_receiver(b->right.get()));
            }
            default: return false;
        }
    }

    // A by-value return's operand class: the receiver is an lvalue (a method returning T hands back a copy, one returning T& the object)
    template <class ValueCall>
    inline uint8_t classify_returned(const expression* e, ValueCall&& value_call) {
        return returns_receiver(e) ? return_operand_lvalue : classify_source(e, value_call);
    }

    // A value taken in place of its copy (a by-value return, argument or capture) is the copy C++ would make or skip: a
    // prvalue is its destination, and when the copy can be observed (a destructor or a user copy constructor in its tree)
    // nothing but a prvalue, or an xvalue whose copy runs no user copy constructor, stands for it
    inline bool source_skips_copy(uint8_t operand_class, const script_value& v) {
        if (operand_class == return_operand_temporary) { return true; }
        if (!uniquely_held(v)) { return false; }
        if (operand_class == return_operand_place) { return true; }
        if (operand_class == return_operand_value_member) { return !move_runs_copy_constructor(v); }
        return operand_class == return_operand_temporary_member && !value_copies_observably(v);
    }

    // A by-value argument nothing else holds when its parameter binds is the parameter itself, whatever expression read it: an
    // argument that stood ahead of code that could write what it read took its copy when it was evaluated (C++ initializes
    // the parameter there, once), and any other value without a second holder never had a source to copy from. A member read
    // off a call's result keeps source_skips_copy's rule. KEEP the one rule for every by-value bind of both backends.
    inline bool argument_is_parameter(uint8_t operand_class, const script_value& v) {
        if (operand_class == return_operand_temporary_member || operand_class == return_operand_value_member) { return source_skips_copy(operand_class, v); }
        return operand_class == return_operand_temporary || uniquely_held(v);
    }

    // A by-value return or yield of this operand class copies the value it read: a temporary never, any other unless it stands for its copy
    inline bool return_operand_copies(uint8_t operand_class, const script_value& v) { return !source_skips_copy(operand_class, v); }

    // A yield hands out what a return of the same operand would (materialize_return_value), except that no slot moves
    // out: the body resumes and still owns its locals, so a named local copies like any lvalue
    inline void materialize_yield_value(script_value& v, uint8_t operand_class) { materialize_return_value(v, return_operand_copies(operand_class, v)); }

    inline bool same_heavy_node(const script_value& a, const script_value& b) noexcept {
        const size_t idx = a.raw_storage_index();
        if (idx != b.raw_storage_index()) return false;
        switch (idx) {
            case script_value::TYPEID_ARRAY: return a.unchecked_array_node() == b.unchecked_array_node();
            case script_value::TYPEID_MAP: return &a.unchecked_as_map() == &b.unchecked_as_map();
            case script_value::TYPEID_OBJECT: return a.unchecked_object_handle().get() == b.unchecked_object_handle().get();
            default: return false;
        }
    }

    // A conversion's result that reads nothing of its source (a converting constructor's new object, held nowhere else)
    inline bool converted_temporary(const script_value& converted, const script_value& source) {
        return !converted.is_reference() && uniquely_held(converted) && !same_heavy_node(converted, source.deref());
    }

    // The dying frame slot behind `return <ident>;` when it carries the returned heavy node
    // itself (unboxed) or through a cell nobody else holds (a finished ref-param bind): the
    // payload to release so the returned copy becomes a move. Null = copy (a global, a
    // member, a cell a live closure or alias shares, a scalar).
    inline script_value* return_own_slot_payload(script_value* slot, const script_value& returned) noexcept {
        if (!slot) return nullptr;
        script_value* payload = slot->raw_storage_index() == script_value::TYPEID_REFERENCE
            ? slot->unique_cell_payload() : slot;
        return payload && same_heavy_node(*payload, returned) ? payload : nullptr;
    }

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_RETURN_CONV_HPP__
