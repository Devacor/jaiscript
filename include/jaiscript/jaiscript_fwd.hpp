#pragma once
#include <cstdint>
#include <type_traits>

#ifndef __JAISCRIPT_JAISCRIPT_FWD_HPP__
#define __JAISCRIPT_JAISCRIPT_FWD_HPP__

// Forced inlining for hot-path leaf functions the compiler's inline budget abandons in
// the giant interpreter/vm TUs (each use is WPR-justified — cite the row). GCC/Clang's
// always_inline is the same hard demand as MSVC's __forceinline; plain `inline` is the
// portable floor for anything else.
#if defined(_MSC_VER)
#define JAI_FORCEINLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define JAI_FORCEINLINE inline __attribute__((always_inline))
#else
#define JAI_FORCEINLINE inline
#endif
// The same demand for a lambda's call operator, written after its parameter list.
#if defined(__GNUC__) || defined(__clang__)
#define JAI_FORCEINLINE_LAMBDA __attribute__((always_inline))
#elif defined(_MSC_VER)
#define JAI_FORCEINLINE_LAMBDA [[msvc::forceinline]]
#else
#define JAI_FORCEINLINE_LAMBDA
#endif
// Before a return: the call it returns becomes a jump. Undefined where a compiler has none (Emscripten drops it without a word; MSVC has it for x64 alone, and refuses it unoptimized and in a function with an assert)
#if defined(__EMSCRIPTEN__) || (defined(_MSC_VER) && !defined(__clang__) && (!defined(_M_X64) || defined(_M_ARM64EC) || !defined(NDEBUG))) || !defined(__has_cpp_attribute)
#elif __has_cpp_attribute(clang::musttail)
#define JAI_MUST_TAIL [[clang::musttail]]
#elif __has_cpp_attribute(msvc::musttail)
#define JAI_MUST_TAIL [[msvc::musttail]]
#endif
// On a function that only such jumps leave: it saves no register for its caller. Empty where a compiler has none (MSVC has it for C alone)
#if defined(JAI_MUST_TAIL) && defined(__has_attribute) && (defined(__x86_64__) || defined(__aarch64__))
#if __has_attribute(preserve_none)
#define JAI_SAVES_NOTHING __attribute__((preserve_none))
#endif
#endif
#ifndef JAI_SAVES_NOTHING
#define JAI_SAVES_NOTHING
#endif
#if defined(_MSC_VER)
#define JAI_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define JAI_NOINLINE __attribute__((noinline))
#else
#define JAI_NOINLINE
#endif
// On a block: every call it makes directly is inlined, whatever the function's size (MSVC runs out of its inlining budget in a large
// function and calls one-line accessors; GCC and Clang inline those anyway). A long or cold callee of the block is JAI_NOINLINE
#if defined(_MSC_VER) && !defined(__clang__)
#define JAI_INLINE_CALLS [[msvc::forceinline_calls]]
#else
#define JAI_INLINE_CALLS
#endif

// Inline header code holds locks and guards across throws; without unwinding their destructors never run
#if defined(_MSC_VER) && !defined(_CPPUNWIND)
#error "JaiScript requires C++ exception unwinding (/EHsc)"
#endif

namespace jai {
    
    class engine;
    class script_value;
    class held_value;
    namespace detail {
        // a binding treats a held value (an execute result the host passes back in) as the script_value it is
        template <typename T> inline constexpr bool is_script_value_v = std::is_same_v<std::remove_cvref_t<T>, script_value> || std::is_same_v<std::remove_cvref_t<T>, held_value>;
        struct engine_access;
        // engine_access from a template written before the engine is complete: naming the engine type E defers the lookup to
        // the instantiation
        template <typename E, typename Access = engine_access> struct engine_access_of : Access {};
    }
    class type_info;
    class wrapped_function;
    class class_definition;
    class class_instance;
    template<typename T> class dynamic_binder;
    class variable_scope;
    class parse_error;
    class runtime_error;
    class serialization_error;
    
    struct source_location;
    
    enum class script_value_type {
        jai_null_type,
        jai_any_type,            // Dynamic type (var keyword) - any value allowed
        jai_int_type,
        jai_float_type,
        jai_string_type,
        jai_char_type,
        jai_bool_type,
        jai_array_type,          // Array<T>
        jai_map_type,            // Map<K,V>
        jai_object_type,         // Object<T> - typed object
        jai_function_type,       // Function<ReturnType(Args...)>
        jai_reference_type,      // T& - Reference to another value
        jai_weak_ptr_type,       // weak_ptr<T>
        jai_shared_ptr_type,     // shared_ptr<T>
        jai_cpp_bound_type,      // C++ bound value
        jai_invalid_type,        // Invalid/non-existent value (used as sentinel)
        jai_utf8_string_type,    // utf8_string: the same bytes as a string, character semantics
        jai_vec2_type,           // math::vec2 (2 x f32)
        jai_vec3_type,           // math::vec3 (3 x f32)
        jai_ivec2_type,          // math::ivec2 (2 x i32)
        jai_ivec3_type,          // math::ivec3 (3 x i32)
        jai_vec4_type,           // math::vec4 (4 x f32)
        jai_color_type,          // math::color (r, g, b, a f32, straight alpha)
        jai_profile_section_type // profile::section (profile::scoped's result): every copy is the same section
    };
    inline constexpr script_value_type k_last_script_value_type = script_value_type::jai_profile_section_type;   // the bound a .jaibite's type numbers are read against: move it with a new last member
    
    // The unit whose code is running and the execution that compiled it:
    // id numbers units by first execution (0 = the host), seq numbers executions engine-wide
    struct unit_stamp {
        unsigned int id = 0;
        std::uint64_t seq = 0;   // a host that runs a hundred hook strings a frame passes 32 bits in days
        bool operator==(const unit_stamp&) const = default;
    };

    // The vm's counters (engine::cells_counters): how often its rows and fast paths answered. Counted on those paths, never per instruction; the interpreter reports zeros. The per-call rows (planned_entries,
    // plain_exits, lean_env_entries, mic_overflow_hits, reg_tail_calls, general_members) count only in a JAISCRIPT_VM_STATS build
    struct cell_counters {
        unsigned long long lean_constructions = 0;   // constructions entered on a lean frame over the fresh instance (vm_backend::enter_lean_constructor)
        unsigned long long static_fold_refusals = 0;   // op_get_static sites found unfoldable, once per site and fold epoch (vm_backend::fold_static_read)
        unsigned long long enum_read_folds = 0;   // E.v reads made constants, once per site (vm_backend::fold_enum_read)
        unsigned long long lean_env_entries = 0;   // lean method frames entered from another environment than the method's definition environment, which the frame stands in
        unsigned long long mic_overflow_hits = 0;   // method calls a site's overflow row answered (call_site::mic_more: a class met past the polymorphic row)
        unsigned long long member_store_rows = 0;   // member stores a field-store row wrote with a constant, a handle or a null (vm_backend::member_store_handle_row)
        unsigned long long field_init_rows = 0;   // field initializers a field-init row stored as they are (vm_backend.cpp's field_init_row)
        unsigned long long handle_push_rows = 0;   // pushes of a handle stamped exactly an array<shared_ptr<T>>'s element type the append rows took (vm_backend::typed_push_append)
        unsigned long long member_fused_rows = 0;   // statement member stores of a value on the stack over a frame slot's instance a field row wrote in place (vm_backend::exec_set_member_fused)
        unsigned long long typed_literals = 0;   // array literals initializing a declaration of array<E> built as E's representation at once (vm_backend::typed_literal_lands)
        unsigned long long kind_exits = 0;   // register activations that went on in the general form because a read or a call's result was of another kind than its word predicts (reg_chunk::kind_exits, typed_landings)
        unsigned long long observed_forms = 0, observed_entries = 0, observed_leaves = 0;   // register bodies translated again over the kinds their loops held (vm_backend::observe_loop), frames that went on in one at a poll, and activations a value of another kind made leave one
        unsigned long long copied_words = 0, leaf_exits = 0;   // words of functions the register form took in (engine::inline_word_cutoff), and how often one was left to the function's own code
        unsigned long long leaves_given_back = 0;   // calls that run their function again as calls, since too many passes of its copied words were left to it (reg_chunk::count_leaf_pass)
        unsigned long long translations = 0, translation_ns = 0;   // bodies translated to register form, and the time it took
        unsigned long long reg_tail_calls = 0;   // self tail calls whose register frame went on as the next activation (vm_backend::reg_self_tail_call)

        unsigned long long entry_plans = 0;   // entry plans built: one for each method overload a call's lane pushed a lean frame for (vm_backend::plan_lean_entry)
        unsigned long long planned_entries = 0;   // lean method frames a call instruction pushed from an entry plan (push_planned_method_frame)
        unsigned long long overload_choices = 0;   // overloads a method site's row of an overloaded name took as choices, each once (vm_backend::overload_choice_for)
        unsigned long long planned_callbacks = 0;   // a builtin's callback calls entered by the function's plan (vm_backend::call_back)
        unsigned long long planned_host_calls = 0;   // a C++ caller's calls entered by the function's plan (vm_backend::enter_from_host)
        unsigned long long bound_captures = 0;   // converted closure frames whose push bound their captures (vm_backend::bind_window_captures)
        unsigned long long function_plans = 0;   // entry plans built for function bodies (vm_backend::plan_function_entry)
        unsigned long long plain_exits = 0;   // returns a plan frame left through its plain exit (vm_backend::return_plain)
        unsigned long long lean_upcast_binds = 0;   // arguments a lean bind took in place as their shared_ptr<T> parameter from a handle of another static type the parameter admits (vm_backend::lean_upcasts_bind)
        unsigned long long bool_element_rows = 0;   // bool buffer elements a typed row stored, landed or appended in place (vm_backend::typed_index_store, typed_decl_land_bool, typed_push_append)
        unsigned long long class_operator_frames = 0;   // class operators the checker proved entered on a method frame from their site's row (vm_backend::exec_class_operator)
        unsigned long long frames_unbound = 0;   // frames that held their receiver's layout when a layout move let it go (vm_backend::unbind_frame_layouts)
        unsigned long long class_sites_forgotten = 0;   // register sites that held a method or a field slot found for a class when a class change cleared them (vm_backend::forget_class_sites, forget_outdated_callees)
        unsigned long long name_rows_filled = 0;   // times a register word asked the environment for the cell of a name and kept it in its row (vm_backend::keep_cell, reg_inlined_name)
        unsigned long long general_named_calls = 0;   // calls by a name, of a function a field holds, and constructions a register body made the general way, its site's row empty or stale (vm_backend::exec_reg_call_direct_slow, reg_exec_construct)
        unsigned long long iter_cursor_rows = 0;   // range-for steps a by-reference loop's cursor row took (vm_backend::iter_cursor_step)
        unsigned long long iter_cursor_marks_closed = 0, iter_cursor_marks_opened = 0;   // cursor marks a loop the row could not take closed (vm_backend::close_iter_cursor_mark), and those whose back-off ran out
        unsigned long long compound_rows = 0;   // compounds the general executors wrote in place over a name's own int or float, or an array's int or float element (vm_backend::exec_compound_fused, exec_compound_store_full, typed_index_store)
        unsigned long long member_layout_plans = 0;   // the entry plans whose body reads its class's layout (a bare field from the receiver's cell, a bare global past the members)
        unsigned long long frameless_constructions = 0;   // constructions whose constructor's stores were made with no frame (vm_backend::frameless_constructor)
        unsigned long long elements_made_in_place = 0;   // constructions a register body's push takes, made in the inline array's own buffer with no object (vm_backend::reg_pushed_element)
        unsigned long long range_for_value_binds = 0;   // range-for steps that gave a by-reference map binding's names the entry's values (detail::range_for_binds_values)
        unsigned long long element_places = 0;   // no count: the element places on the backend's stack as this was asked (vm_backend::bind_elem_place_at)
        unsigned long long place_slots_searched = 0;   // stack slots looked at for places that turn to holders, ahead of an array's change most often (vm_backend::mint_element_places)
        unsigned long long range_for_copy_binds = 0;   // range-for steps that gave a by-value variable an element's copy, or a by-value map binding the entry's (vm_backend::iter_bind_element_value)
        unsigned long long general_members = 0;   // member reads, stores and calls no row answered: resolved by name (vm_backend::member_access_value, assign_member)
    };

} // namespace jai

#endif // __JAISCRIPT_JAISCRIPT_FWD_HPP__