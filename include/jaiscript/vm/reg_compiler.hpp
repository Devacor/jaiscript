#pragma once

#ifndef __JAISCRIPT_VM_REG_COMPILER_HPP__
#define __JAISCRIPT_VM_REG_COMPILER_HPP__

#include <jaiscript/vm/reg_chunk.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jai {
    class class_definition;
    class function_decl;
    class script_value;
    class type_info;
    struct parameter;
}

namespace jai::vm {

    // general: the body as its declarations and the checker know it. watching: that form with notes of what its untyped values hold.
    // observed: translated over those notes, each kind behind a guard that leaves for the stack's form
    enum class reg_form : uint8_t { general, watching, observed };

    struct reg_translation {
        std::shared_ptr<reg_chunk> code;   // null: the body stays on the stack VM
        const char* refusal = nullptr;     // why, for the census
        uint32_t refusal_ip = k_invalid_u32;
    };

    // the engine's plain int, float and bool types: a slot declared one of them (no enum, no sized int) may be a raw register
    struct reg_scalar_types {
        const type_info* int_type = nullptr;
        const type_info* float_type = nullptr;
        const type_info* bool_type = nullptr;
        const type_info* char_type = nullptr;
    };

    // Parameter/return kind classification for register-level leaf inlining
    enum class reg_inline_vkind : uint8_t {
        any_var = 0,
        plain_int = 1,
        plain_float = 2,
        plain_bool = 3,
        plain_char = 4,
        void_kind = 5,
        enum_kind = 6,
        const_ref_obj = 7,
        class_value = 8,     // a return's alone: an object of return_cd by value
        array_ref = 9,       // a parameter's alone: a T& or const T& to an array of param_types' type, or a var&, which may name one
        by_reference = 10,   // a parameter's alone: any other T&, which only a copied leaf takes
        place = 11,          // a return's alone: a T&, whose T is return_type
        vector = 12,         // a math value, which only a copied leaf takes: a parameter by value, or by const T& over one the call's words make (vector_references), or the return, of return_vector's kind
        unsupported = 0xFF,
    };
    inline constexpr bool names_its_argument(reg_inline_vkind kind) noexcept {
        return kind == reg_inline_vkind::const_ref_obj || kind == reg_inline_vkind::array_ref || kind == reg_inline_vkind::by_reference;
    }

    // How a copied leaf has a T& parameter's argument. lent: the caller's own local, read where it is. placed: its bind makes it the parameter at its
    // position. held: a temporary, at its position. kind: the storage kind the two declared types give a lent or a held one, 0 where the guard asks
    struct reg_named_argument {
        enum class way : uint8_t { refused, lent, placed, held };
        way how = way::refused;
        uint8_t kind = 0;
        bool stores = false;   // a store through a lent one is the local's own: the two are declared one type, or the parameter none
        bool members = false;  // a lent class T& the body asks for nothing but members: a handle reaches them as its object does
        bool temporary = false;   // it is, or is a part of, what a call or a literal made: a store through the parameter would be lost
    };

    struct reg_inline_candidate {
        reg_inline_kind kind = k_rinline_free;
        uint64_t callee_name_id = 0;
        const class_definition* expected_cd = nullptr;
        std::shared_ptr<const chunk> callee_chunk;
        std::shared_ptr<const reg_chunk> callee_reg;
        std::shared_ptr<const function_decl> callee_decl;
        bool needs_class_guard = false;
        std::shared_ptr<const script_defined_function> entered;   // a free function's, with its entry plan built; null: a call of it is not pushed by one
        std::shared_ptr<const void> entry_plan;                   // a method's
        std::vector<reg_inline_vkind> param_kinds;
        std::vector<const class_definition*> param_cds;
        uint8_t vector_kinds[16] = {};   // a vector parameter's storage kind
        uint32_t vector_references = 0;
        uint8_t return_vector = 0;
        uint32_t var_parameters = 0;
        bool takes_var(uint32_t parameter) const noexcept { return (var_parameters >> parameter & 1u) != 0; }   // declared var: a scalar takes the var's stamp
        std::vector<type_info_ptr> param_types;      // an array_ref parameter's array type, null for a var&
        std::vector<reg_named_argument> named_arguments;   // a T& parameter's
        bool overloaded = false;                     // a method's class declares its name more than once: an argument captured ahead of a later one is held for a T as well as for a T&
        reg_inline_vkind return_kind = reg_inline_vkind::unsupported;
        std::vector<reg_inline_vkind> field_kinds;   // a method's: per slot of expected_cd its body names, the declared kind of a plain field
        std::vector<type_info_ptr> field_types;      // the same slots' declared types
        const class_definition* return_cd = nullptr;
        const type_info* return_type = nullptr;   // a place's: null where it takes any type
        std::function<type_info_ptr(reg_inline_vkind& kind)> returned;   // the one type every place it returns is declared, null where there is none; kind: a number's
        std::function<bool(const reg_inline_site&)> nests;   // a leaf of the callee's own runs in the leaf too: the receiver of the one is the other's
        std::function<bool(const reg_call_site&, const reg_call_runtime&, reg_inlined_new&)> constructs;   // the callee's call at a site constructs a script class with no frame
        std::function<const script_value*(const reg_name_row&)> reads_program;   // the variable of the program a row of the callee's names, wherever the callee runs, null for any other name; empty: none is
        std::function<uint8_t(const type_info*)> elements_of;
    };

    struct reg_inline_hooks {
        std::function<bool(uint32_t site_idx, uint32_t argc, bool is_method, reg_inline_candidate& out)> resolve;
        std::function<uint16_t(const script_value& value)> add_constant;
        uint32_t word_cutoff = 60;       // engine::inline_word_cutoff
        uint8_t forms = 3;               // a test's switch: 1 the leaf words, 2 the copied ones
        uint32_t exit_every = 0;         // a test's switch: each word a copied leaf's number divides by it is left to the callee
    };

    // source: a body's general-form chunk (vm_compiler::reference). escapes: an op with no register form runs in place through
    // ext_stack_op; false refuses the body at its first such op instead
    reg_translation translate_to_registers(const std::shared_ptr<const chunk>& source, const std::vector<parameter>* parameters,
                                           const reg_scalar_types& scalars, bool escapes, const reg_inline_hooks* inliner = nullptr,
                                           reg_form form = reg_form::general, const reg_observation* seen = nullptr, uint32_t slot_limit = 0);

    // the operand depth before each ip of a general-form chunk (-1: unreached); empty when an op's effect is unknown
    std::vector<int32_t> operand_depths(const chunk& code);


} // namespace jai::vm

#endif // __JAISCRIPT_VM_REG_COMPILER_HPP__
