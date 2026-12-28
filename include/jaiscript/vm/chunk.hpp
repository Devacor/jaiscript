#pragma once

#ifndef __JAISCRIPT_VM_CHUNK_HPP__
#define __JAISCRIPT_VM_CHUNK_HPP__

#include "opcode.hpp"
#include "reg_opcode.hpp"
#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/format_spec.hpp>
#include <jaiscript/detail/host_member.hpp>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <memory>
#include <string>
#include <vector>

namespace jai {
    class class_definition;
    class script_class_definition;
    struct script_method_dispatch;
}

namespace jai::vm {

    struct chunk;

    // An operand read where it stands: an identifier (slot + symbol index) or a literal (constant index), as op_load/op_const would resolve it
    struct fused_operand {
        uint32_t slot = k_invalid_u32;        // function-frame slot (k_invalid_u32 = env)
        uint32_t symbol = k_invalid_u32;      // index into chunk::symbols; invalid = literal
        uint32_t const_index = k_invalid_u32; // index into chunk::constants; invalid = identifier
        uint32_t load_flags = 0;              // load_flag_* (type-ctor names)
        // Env-resolved plain identifier: chunk::nodes index of its identifier_expr, read live
        // for field proofs; invalid = slotted / literal / subscript
        uint32_t ident_node = k_invalid_u32;
        uint32_t member_node = k_invalid_u32;      // a switch case's E.v or E::v: chunk::nodes index of its member_expr
        uint32_t namespace_cell = k_invalid_u32;   // load_flag_namespace_cell: the chunk::namespace_cells row
        // a bare name the body's class resolves to a plain field (chunk::member_class): its slot + 1 there, 0 for none
        uint32_t this_slot = 0;
        // a bare name the body's class resolves past its members: read from the environment while the frame's layout holds (chunk::this_global_uses)
        bool this_global = false;
        // A plain frame-slot identifier (or a compiler temp): the typed heads address it
        // straight off the frame, no resolution ladder
        bool direct = false;
    };

    // op_get_member_path: the chain's links, the outer member first; a subscript link reads its index from a frame slot or a constant
    // and replays as op_index under its flags, a member link names its member_expr through the chain
    struct member_path_proto {
        struct link {
            fused_operand index;
            uint32_t index_flags = 0;
            bool subscript = false;
        };
        std::vector<link> links;
        uint32_t root_slot = k_invalid_u32;   // the root identifier's frame slot (k_invalid_u32: the root's value was pushed)
    };
    // The overloads a site's calls took, each for arguments of its keys: what the scorer reads of an argument (its storage, its enum's or empty
    // handle's tag, the class of the instance it holds and whether a handle does). They stand for the definition epoch and a function's set, pinned so
    // that no recycled address answers; a method's name the receiver's class and its method epoch instead. An argument that is a plain value keeps its
    // header word too: a value with the same word has the key
    struct overload_site_rows {
        struct arg_key {
            uint32_t kind = 0;
            const void* tag = nullptr;
            const void* cls = nullptr;
            bool handle = false;   // a handle holds the instance: f(shared_ptr<A>) takes it ahead of f(A), which a value takes
            bool operator==(const arg_key&) const = default;
        };
        struct argument {
            uint64_t word = ~uint64_t{0};    // no value's word: the key is read
            uint64_t lands = ~uint64_t{0};   // the word a value of `word` has once its parameter is bound; itself where the bind changes nothing
            arg_key key;
        };
        struct row {
            std::vector<argument> taken;
            size_t argc = 0;
            const script_defined_function* fn = nullptr;   // a function's, which member keeps
            strong_ptr<script_function_node> member;
            const class_definition* cls = nullptr;         // a method's
            uint64_t cls_epoch = 0;
            std::shared_ptr<function_decl> decl;
            const void* plan = nullptr;      // a method's entry plan (vm_backend::lean_entry_plan), which its dispatcher keeps
            const void* enters = nullptr;    // what a register call enters: the function's body, or a method's plan (vm_backend::ready_overload_row)
            uint8_t stands = 0;              // k_probe_word_stands where the function's environment is the caller's
            bool binds = false;              // the method's frame binds cls's layout (reg_method_pic_entry::binds)
        };
        static constexpr size_t k_rows = 8;
        strong_ptr<script_function_node> set;
        uint64_t epoch = 0;
        size_t next = 0;   // the row a new one replaces
        std::vector<row> rows;
        void clear() noexcept { rows.clear(); set = {}; }
    };

    // `T op= v;` compiled as a call of the operator the checker proved (op_class_operator): the compound as the general form runs it, which the
    // site takes while its row does not answer for the target's object
    struct class_compound {
        vm_instruction general;       // op_compound_store on a name or an element's reference, op_member_compound on a field
        vm_instruction object;        // the field's object: op_load of the slot it stands in, or op_this
        uint32_t skip = 0;            // the instructions behind the call that store a binary operator's result; 0: the class's own op=
        std::string result;           // the class that binary operator gives, by name
    };

    // Per-call-site argument metadata: symbol id per argument (UINT64_MAX = not an identifier)
    struct call_site {
        std::vector<uint64_t> arg_symbols;
        std::vector<uint32_t> arg_slots;           // caller frame slot per argument (k_invalid_u32 = env-resolved)
        std::vector<uint8_t> arg_global;           // ::name argument (ref binding = GLOBAL env only)
        // chunk::nodes index per ref-bindable lvalue argument (k_invalid_u32 = none);
        // lazily materialized - empty when no argument qualifies
        std::vector<uint32_t> arg_lvalue_nodes;
        // the variable each argument a T& took from the environment names, sized when one is kept (vm_backend::keep_named_argument)
        mutable std::vector<reg_kept_cell> arg_cells;
        uint32_t member_node = k_invalid_u32;      // op_call_method: member_expr node index
        uint32_t call_node = k_invalid_u32;        // chunk::nodes index of the call_expr
        uint32_t arguments_stay = 0;               // bit i: argument i gives what it names, and nothing in the rest of the call can replace that (vm_compiler::arguments_stay)
        const std::vector<expression_ptr>* construction_arguments = nullptr;   // the argument expressions where no call_expr holds them (op_new's node, a constructor step's initializer)
        // what its T& parameters bind by a rule of their own: class_operand, op_class_operator's argument, which binds as the general
        // operation's does, by no expression; const_argument(i), an argument that starts from a const (ast_node::const_argument)
        static constexpr uint16_t class_operand = 1;
        static constexpr uint16_t const_argument(size_t i) { return static_cast<uint16_t>(2u << (i < 14 ? i : 14)); }
        uint16_t binding = 0;
        bool operand_asked = false;                // op_class_operator: the general operation asks what else answers where the operator does not take the operand
        bool operand_placed = false;               // op_class_operator: the operand is read as a method's argument is (detail::operand_is_argument), and where it is a reference or a name binds as one
        uint32_t property_node = k_invalid_u32;    // op_class_operator over a getter: the member_expr of the property's read, its general operation
        uint64_t answers_for = UINT64_MAX;         // op_class_operator: the comparison its operator answers for a class that declares none of that name (a != b: ==, a < b: <=>), the property a getter answers
        uint64_t receiver_symbol = UINT64_MAX;     // op_call_method: identifier receiver symbol id
        uint32_t receiver_slot = k_invalid_u32;    // op_call_method: caller frame slot of that receiver (k_invalid_u32 = env)
        // Compile-time builtin dispatch indices (name-sorted, engine-independent — see
        // builtin_method_registries): 0xFFFF = the member is not a builtin of that
        // registry. Valid only when the owning chunk's builtin_indexed is set.
        uint16_t bi_array = 0xFFFF;
        uint16_t bi_map = 0xFFFF;
        uint16_t bi_string = 0xFFFF;
        // op_call_method whose result is used under the name of an in-place builtin: the call raises when the receiver's kind
        // runs that builtin (detail/in_place_result.hpp); such a site never takes op_call_builtin
        bool in_place_check = false;
        bool takes_function = false;               // op_call_method, op_call_builtin: a probe ahead of the arguments puts the function a field holds in the receiver's place
        uint32_t receiver_distance = 0;            // op_call_builtin in a register body's source, no argument of which runs code: its receiver's last instruction stands so far ahead of it
        // Monomorphic in-loop callee cache: keyed on the address of
        // the loaded function value's shared script_function payload; ic_pin keeps that
        // object alive so a hit can never be a recycled address (ABA) — a redefined name
        // mints a new script_function, so the site misses and revalidates (at most one
        // superseded function stays pinned per site until the refill). Never WRITTEN on
        // parallel workers (chunks are shared across worker function copies; same
        // cached_global_env_ gate as the env-lookup caches).
        // Identifier callee operand (op_probe_callee sites): resolved like op_load
        fused_operand callee;
        mutable const script_function* ic_identity = nullptr;
        // a `::name` callee: the program scope's binding for the name, kept while that scope and the environment's epoch are the ones it was
        // found under (vm_backend::program_callee_binding); the cached callee answers when the binding still holds ic_identity
        mutable const script_value* program_binding = nullptr;
        mutable const void* program_binding_scope = nullptr;
        mutable uint64_t program_binding_epoch = 0;
        mutable const script_defined_function* ic_fn = nullptr;
        mutable strong_ptr<script_function_node> ic_pin;
        mutable uint32_t ic_argc = 0;
        mutable bool ic_native = false;   // the cached callee is a host callable (ic_fn null): the call invokes it with the arguments as they are
        mutable bool ic_host_checked = false;   // the lane was looked for since the last refill (filled on a hit: a binding that holds)
        // The overloads the call took where its arguments decide: an overload set's members (detail/function_overloads.hpp), a method's that share the count
        mutable std::shared_ptr<overload_site_rows> overload_rows;
        // The overload the call takes of the set its callee holds, by its arguments' types (vm_compiler::settled_overload); none once a later
        // declaration outdated the chunk. The callee's cache holds that member as a function's own, under the set's identity and pin
        std::weak_ptr<const function_decl> overload;
        // Monomorphic method-dispatch cache: validated on
        // (class identity, method_epoch) per class_definition::bump_method_epoch's
        // contract (derived-propagating; definitions engine-lifetime pinned, no ABA).
        // Caches the resolve ladder's outcome for one receiver class: the pre-minted
        // dispatcher value, its dispatch payload, the overload the site's argument count
        // decides (mic_static), or, where several overloads take that count, none: the
        // arguments' row answers (overload_rows). Instances can grow fields at runtime and a
        // field shadows the method, so a hit re-probes has_field. Same cached_global_env_
        // gate as the caches above.
        mutable const class_definition* mic_cd = nullptr;
        mutable uint64_t mic_epoch = 0;
        mutable script_value mic_method{std::monostate{}, nullptr};
        mutable const script_method_dispatch* mic_dispatch = nullptr;
        // a bare sibling call of the receiver's C++ base method (mic_dispatch null, mic_method the host method): its direct lane
        mutable detail::host_method_hit mic_native;
        mutable std::shared_ptr<function_decl> mic_resolved;
        mutable bool mic_static = false;
        mutable bool mic_field_free = false;   // no field in the class chain is named like the method
        mutable uint8_t mic_lean = 0;   // a member site's own conditions for the lean lane (vm_backend::lean_method_site): 1 hold, 2 not, 0 not asked
        // a super:: call's rows answer the parent's method for the receiver's class (vm_backend::arm_super_row)
        // the classes a polymorphic method site met before the one above, each under the same (class identity, method_epoch) rule
        struct mic_entry {
            const class_definition* cd = nullptr;
            uint64_t epoch = 0;
            bool field_free = false;
            script_value method{std::monostate{}, nullptr};
            const script_method_dispatch* dispatch = nullptr;
            std::shared_ptr<function_decl> resolved;   // null for a name whose overloads share the count: overload_rows answers
        };
        static constexpr uint8_t k_mic_poly = 3;
        mutable mic_entry mic_poly[k_mic_poly];
        mutable uint8_t mic_poly_next = 0;
        // the classes met past the polymorphic row, under the same rule: a row the polymorphic row evicts moves here and never rotates
        // out; a site holding k_mic_overflow_cap of them arms no other class (that class pays the resolution at each call) and
        // refreshes in place the row a held class has. Allocated at the site's first eviction; the keys apart, for the scan, and past
        // k_mic_overflow_scan of them an open-addressed index of key positions (1-based, 0 empty) by the class pointer's hash
        struct mic_overflow {
            std::vector<const class_definition*> keys;
            std::vector<mic_entry> rows;
            std::vector<uint8_t> index;
        };
        static constexpr size_t k_mic_overflow_scan = 16;
        static constexpr size_t k_mic_overflow_index = 256;
        static constexpr size_t k_mic_overflow_cap = 128 - 1 - k_mic_poly;   // with the mono and polymorphic rows, 128 classes a site
        mutable std::unique_ptr<mic_overflow> mic_more;
        // op_probe_member memo for sites the mic never arms (multi-overload methods):
        // "the lookup succeeds for this class at this method_epoch"; same gates as mic_*
        mutable const class_definition* probe_cd = nullptr;
        mutable uint64_t probe_epoch = 0;
        mutable bool probe_field_free = false;
        // Host native-lane memo (class_definition::native_entry) for one receiver class, null entry included: validated on
        // (class identity, native_stamp, field_shape_epoch); a hit still asks the instance for a field of the method's name
        mutable const class_definition* nat_cd = nullptr;
        mutable uint64_t nat_stamp = 0;   // a host class's native_stamp; a script layer's method_epoch
        mutable uint64_t nat_shape = 0;
        mutable detail::host_method_hit nat_hit;   // the entry (null: no lane) and the receiver layout it was measured under
        // The member ladder's answer for a host method no lane takes: the class's method value at (class identity, method
        // epoch), where no access check, user getter, field or builtin handle method of the name sits in front of it
        mutable const class_definition* ord_cd = nullptr;
        mutable uint64_t ord_epoch = 0;
        mutable script_value ord_method{std::monostate{}, nullptr};
        mutable bool nat_field_free = false;
        std::vector<uint32_t> staged_argument_slots;   // immutable owned temps released if this call is abandoned before invocation
        std::shared_ptr<const class_compound> compound;   // op_class_operator's, for a compound assignment
        // op_capture_arg: how the script method this site's capture met last binds each argument position, a function of its
        // class's overload table: validated on (class identity, method_epoch, name). Same cached_global_env_ gate as the caches above.
        struct capture_memo { const class_definition* cd = nullptr; uint64_t epoch = 0; uint64_t name = 0; uint8_t binding = 0; };
        mutable std::vector<capture_memo> capture_memos;
        // op_new: the class name's symbol, interned when the site compiles
        uint64_t new_symbol = UINT64_MAX;
        // Constructor memo (op_new, class-name calls): the constructor value's thunk read once per value identity (a
        // redefinition mints a new value; the pin keeps a cached identity from being recycled) and its script class
        // cast once per class (definitions are engine-lifetime pinned). Same cached_global_env_ gate as the caches above.
        mutable const script_function* ctor_identity = nullptr;
        mutable strong_ptr<script_function_node> ctor_pin;
        mutable const void* ctor_thunk = nullptr;
        mutable const class_definition* ctor_cls_key = nullptr;
        mutable std::shared_ptr<script_class_definition> ctor_cls;
        // the cached host callable's one direct overload (engine::overload_dispatch::direct_entry): a call whose arguments are of its
        // parameters' kinds runs the binding through the invoker, the callee borrowed from the site; kept off the lines every call reads
        mutable const void* ic_host_target = nullptr;
        mutable checked_result<script_value> (*ic_host_invoke)(const void*, const script_value*, size_t) = nullptr;
        mutable uint32_t ic_host_argc = 0;
        mutable script_value_type ic_host_kinds[8]{};
        mutable strong_ptr<script_function_node> ic_host_owner;
        mutable const uint64_t* ic_host_gen = nullptr;   // the overload set's mutation count: a registration of the name since the fill declines the lane
        mutable uint64_t ic_host_at = 0;
        // that overload's entry over payload words, when its parameters and result are ints, floats, bools and strings (engine::host_scalar_entry:
        // each parameter's storage index, four bits a parameter, and the result's): no value is built for an argument or the result
        mutable bool (*ic_host_scalar)(const void*, const int64_t*, int64_t*) = nullptr;
        mutable uint32_t ic_host_scalar_kinds = 0;
        mutable uint8_t ic_host_scalar_result = 0;
        mutable const void* call_host_seen = nullptr;   // op_call: the callee identity the site last looked a direct entry up for
        // A method row's plan (its overload's entry plan once a lane found it): the monomorphic row's, then each polymorphic row's by its
        // index. An overflow row keeps none. Kept after the lines every call reads
        mutable const void* mic_plan = nullptr;
        mutable const void* mic_poly_plan[k_mic_poly] = {};
    };

    struct function_proto {
        std::shared_ptr<script_defined_function> fn;
        std::shared_ptr<function_decl> decl;
        bool is_coroutine = false;
    };

    struct closure_proto {
        std::shared_ptr<lambda_expr> lambda;
        std::shared_ptr<block_stmt> body;                  // block-wrapped lambda body
        std::shared_ptr<chunk> body_chunk;
        // lambda_expr::outer_slots, and a constructor initializer's names of the constructor's parameters
        std::vector<std::pair<uint64_t, size_t>> outer_slot_plan;
        std::vector<uint64_t> used_variables;              // for [=]/[&] default capture
        struct explicit_capture {
            uint64_t symbol_id;
            bool by_reference;
            size_t outer_slot = SIZE_MAX;
            bool init = false;   // an init-capture: its value is on the stack under op_closure, in capture order
            bool weak_instance = false;   // [weak_this]
        };
        std::vector<explicit_capture> captures;
        uint8_t default_capture = 0;                       // lambda_expr::capture_default
        bool captures_this = false;
        bool uses_instance = false;                        // this/super in the body
        bool namespace_view = false;                       // made by a namespace's top-level code: it closes over the unit's view (detail::closure_scope_of)
        // The converted form, made at the node's first creation that can use it: the
        // captured names in the order the environment form defines them, their slots after the parameters, the chunk over them
        struct converted_form {
            std::shared_ptr<const std::vector<uint64_t>> ids;
            std::vector<size_t> outer_slots;               // each name's slot in the creating frame
            std::vector<uint8_t> read_only;                // the body only reads the name (no store, no call argument, no method receiver)
            std::vector<uint8_t> by_reference;             // 1 if captured by reference, 0 if by value
            uint64_t by_ref_mask = 0;                      // bit k = by_reference[k]
            std::shared_ptr<chunk> body_chunk;
            std::shared_ptr<const std::vector<parameter>> shared_params;
            class_definition* member_class = nullptr;      // non-null when captures_this == true
            uint64_t unit_id = 0;                          // unit_stamp::id for which body_chunk was compiled
            size_t outer_slot_end = 0;                     // one past the highest of outer_slots, for one-compare live check
            bool captures_this = false;
            bool all_used_in_ids = false;                  // every non-this name in proto.used_variables is in ids
            bool has_reference_parameters = false;
            uint8_t return_conv = 0;
            uint8_t lean_bind = 0;
            uint8_t frame_plan = 0;
            uint64_t lean_kinds = 0;
        };
        mutable std::shared_ptr<const converted_form> converted;
        mutable uint8_t convert_state = 0;                 // 0 not judged, 1 converts, 2 never
    };

    struct destructure_proto {
        std::vector<std::pair<uint64_t, size_t>> names;    // (symbol id, slot index)
        bool declares_vars = false;                        // var [a, b], or an auto over elements without a static type
    };

    struct iter_proto {
        uint64_t var_symbol = UINT64_MAX;
        size_t slot = SIZE_MAX;                            // SIZE_MAX = define through the environment
        bool is_reference = false;
        bool is_const = false;                             // const T&: an element the reference does not bind is converted (detail::range_for_bind)
        type_info_ptr element_type;                        // a declared loop variable type the binding converts to (null: auto, var)
        std::string_view var_name;                         // the variable, for the binding's rejection text
        bool conversion_free = true;                       // the checker saw the elements hold the declared type
        const type_info* element_proof = nullptr;          // the container's proven element type (range_for_stmt::element_proof)
        bool binds_map_entry = false;                      // for (auto [k, v] : m): over a map the variable holds the entry's cursor
        uint64_t binding_text = UINT64_MAX;                // its "[k, v]" spelling, interned (a non-decomposing element's text)
        const range_for_stmt* loop = nullptr;              // a value-bound candidate's statement (detail::range_for_binds_values; the chunk's nodes hold it)
        bool key_guarded = false;                          // a const guard in the body asks whether a name is a map's key, which reads the entry cursor
        bool keeps_names = false;                          // a predicted map's const auto& names: kept_names' slots end with the loop, over any other range with each pass
        uint32_t kept_names[2] = {k_invalid_u32, k_invalid_u32};
        std::string_view range_name;                       // the range when it is a name (detail::range_name): an enum is walked by its own name
    };

    // A range-for whose steps the cursor row may take (vm_backend::iter_cursor_step, ITER_INIT arms it over an array): a by-reference
    // variable in a frame slot (auto and var take every element, a class the row declares over an inline array of it, any other type needs no admission
    // over an array of exactly it; the checker does not class a container behind a reference, the common `array<string>&` parameter, so ITER_INIT
    // decides by the array it meets); a by-value variable that is auto, var, int, float, bool, char or string, which the row gives each element's
    // copy over an array of exactly that type or an untyped one
    inline bool iter_cursor_row_admits(const iter_proto& p) noexcept {
        if (p.slot == SIZE_MAX || p.binds_map_entry) { return false; }
        if (p.is_reference) { return true; }
        const type_info* t = p.element_type.get();   // a copy of a scalar or a string element (vm_backend::iter_bind_element_value), as the general step copies it
        if (!t || t->base_type == script_value_type::jai_any_type || t->base_type == script_value_type::jai_null_type) { return true; }
        if (t->is_enum) { return false; }
        switch (t->base_type) {
            case script_value_type::jai_int_type: return !t->is_byte_element();
            case script_value_type::jai_float_type: case script_value_type::jai_bool_type: case script_value_type::jai_char_type:
            case script_value_type::jai_string_type: return true;
            default: return false;
        }
    }

    // Per-instruction env-lookup inline cache, two heads. FAST head {fast_env,
    // fast_serial, fast_ptr}: valid while the CURRENT env identity and the engine-wide
    // env serial (string_symbolizer::env_epoch - every env construct/reset/clear/define/
    // parent change draws from it) are both unchanged, which proves the whole chain
    // unmodified - two compares, no transparency walk, arbitrary (even shadowing) chains.
    // Armed only with env-LOCAL cells (vm_storage_lookup's kept_under), never
    // this/static-field fallbacks: rebind_method_this deliberately doesn't advance the
    // serial. SLOW head {env, epoch, ptr}: valid while the resolve env's OWN epoch
    // (environment::local_epoch) is unchanged - survives the unrelated env churn that
    // advances the engine serial (method scopes resetting per call), so call-heavy code
    // keeps hitting when the fast head can't. Stored pointers target stable deque
    // storage in the entry's env or an ancestor (a parent cannot be pool-recycled while
    // its child chain lives; the global env is engine-lifetime with in-place
    // redefinition).
    struct env_lookup_cache_entry {
        const environment* env = nullptr;
        uint64_t epoch = 0;
        script_value* ptr = nullptr;
        const environment* fast_env = nullptr;
        uint64_t fast_serial = 0;
        script_value* fast_ptr = nullptr;
        // This-field IC (bare method-field reads): the engine-wide env serial recorded
        // when this site's FULL WALK missed and the this-fallback resolved a field.
        // While the serial holds (no define/reparent anywhere), the walk provably still
        // misses, so resolution may jump straight to the receiver's field cell. 0 = unarmed.
        // class+slot skip the per-access field_slot hash find: the id->slot mapping is
        // append-only for a class object's lifetime (ensure_field_slots only emplaces),
        // so a matching class pointer makes the slot valid forever; a different class
        // (polymorphic site) or no slot (overflow field) takes the generic find.
        uint64_t this_field_serial = 0;
        const void* this_field_class = nullptr;
        uint64_t this_field_sym = 0;       // the symbol that armed the proof: cache roles are per ip, not per symbol
        uint32_t this_field_slot = 0xFFFFFFFFu;
        // Store twin (bare method-field WRITES): the same serial + class proof names the
        // cell; the arm banks what the store landing needs on top - no C++ property
        // setter for the id, the declared type (null = auto: infer from the cell's tag) -
        // under the class's method_epoch (declared types are replaced wholesale on reload)
        uint8_t this_store_state = 0;   // 0 unarmed, 1 armed
        uint64_t this_store_epoch = 0;
        type_info* this_store_type = nullptr;
        // Member-miss proof (a bare name in a method that no member answers, a global read): the receiver's script class and the
        // declaring class, each under its method_epoch (every field, method and static change bumps it, derived classes too),
        // when the full member probe missed for miss_sym. While both hold and the instance grew no runtime field, the probe
        // provably misses again and resolution goes straight to the environment.
        const void* miss_dynamic = nullptr;
        const void* miss_static = nullptr;
        uint64_t miss_sym = 0;
        uint64_t miss_dynamic_epoch = 0;
        uint64_t miss_static_epoch = 0;
    };

    // A template splice's spec, `${x:spec}` (a concat step's or a text-append piece's format): the built-in formatter's,
    // parsed when the chunk compiles; raw is the spec as written, for its error text
    struct splice_format {
        detail::format_spec spec;
        std::string raw;
    };

    // op_text_append: the target (op_store's or op_compound_store's symbol and frame slot) and the chain's pieces in order, each a constant,
    // a name read at its step or a compiler temp an earlier instruction of the statement landed (reads_ip: the first such instruction, the
    // statement's own ip when none). assign: `s = s + ...`, whose snapshot is the target itself, else `s += ...`, whose first piece heads
    struct text_append_proto {
        std::vector<fused_operand> pieces;
        uint32_t symbol = k_invalid_u32;
        uint32_t slot = k_invalid_u32;
        uint32_t store_flags = 0;   // assign: op_store's flags for the general tail
        uint32_t reads_ip = k_invalid_u32;
        uint32_t release = 0;   // bit k: piece k is a temp the op gives up once it is done (vm_compiler::consumer_releases)
        std::vector<uint32_t> formats;   // per piece, its chunk::splice_formats row + 1 (0: a plain piece); empty when no piece has a spec
        bool assign = false;
        bool joins_text = false;   // `s += template`: a scalar piece joins as its text
    };

    // A subscript store target (op_index_store c, op_index_compound_fused c): a string base mints a STRING-ELEMENT reference pinned through the base
    // (detail/string_element.hpp) - an identifier base through its slot and symbol (the
    // string receiver ladder), a member base through the ref-lvalue kernel on the node
    struct string_target_site {
        uint32_t node = k_invalid_u32;          // chunk::nodes index of the subscript binary_expr
        uint32_t base_slot = k_invalid_u32;     // identifier base: frame slot (k_invalid_u32 = env)
        uint32_t base_symbol = k_invalid_u32;   // identifier base: chunk::symbols index
    };

    struct reg_chunk;

    struct chunk {
        std::vector<vm_instruction> code;
        std::shared_ptr<reg_chunk> reg_body;   // the body in register form (engine register_vm), null when it stays on this chunk
#ifdef JAISCRIPT_REG_DEPTH_CHECK
        mutable std::vector<int32_t> reg_depths;         // the translator's operand depth per ip (vm_backend::reg_depth_check)
        mutable bool reg_depths_done = false;
        mutable std::vector<uint64_t> reg_exec_counts;   // per ip: how often it ran (vm_backend::reg_census_report)
#endif
        // Lazily sized to 3*code.size(): role slots per ip (0=left/load, 1=fused right,
        // 2=store target) so fused superinstructions never collide
        mutable std::vector<env_lookup_cache_entry> env_lookup_cache;
        mutable std::vector<uint64_t> static_fold_refused;   // per ip: the fold epoch under which op_get_static's read was found unfoldable
        // Per instruction: the statement node in effect (raw pointer into the pinned tree)
        std::vector<const ast_node*> stmt_nodes;
        // Each for statement's update, [begin, end): a trace places it at the for statement, where it is written (stmt_nodes keeps the body's
        // last statement, which the block translation's statement spans read)
        struct update_span { uint32_t begin; uint32_t end; const ast_node* for_stmt; };
        std::vector<update_span> update_spans;
        // The statements the debugger stops at, each with its instruction range [start, end): a statement's range holds its
        // children's. The compiler records them; the first armed dispatch sorts them, links parents and fills debug_innermost.
        struct debug_span { uint32_t start; uint32_t end; const ast_node* node; uint32_t parent; };
        mutable std::vector<debug_span> debug_spans;
        mutable std::vector<uint32_t> debug_innermost;   // per instruction: 1 + the innermost span holding it, 0 for none
        // The debugger's locals, outermost declaration first: the name `symbol` lives in `slot` while the frame's ip is in [first_ip, end_ip);
        struct debug_local { uint32_t slot; uint32_t first_ip; uint32_t end_ip; uint64_t symbol; };
        std::vector<debug_local> debug_locals;

        std::vector<script_value> constants;               // engine-less AST-literal templates
        // regex(pattern[, flags]) sites with literal texts (op_regex_constant): the pattern the checker compiled, and how many
        // texts the call passes should `regex` bind something else
        struct regex_constant { std::shared_ptr<const detail::regex::compiled> re; uint32_t argc = 1; };
        std::vector<regex_constant> regex_constants;
        // A reserved namespace's variable (it lives as long as the engine) read by a call's callee operand, and the
        // member_expr a parallel worker reads it through instead. A qualified callee's row (ns::f, a::b::f, C::f) holds no cell: the cell
        // the qualified read reaches is kept while the environment and both epochs are the ones it was found under
        // (vm_backend::qualified_callee_cell; null: no cell answers, and the read itself does). A bare row's node is the identifier: a static
        // method of the body's class (vm_compiler::bare_static_class)
        struct namespace_cell {
            const script_value* cell = nullptr;
            uint32_t node = k_invalid_u32;
            bool bare = false;
            mutable const script_value* binding = nullptr;
            mutable const script_value* callee = nullptr;   // what a call by the name runs: the binding, or a free static's plain function
            mutable const class_definition* granted = nullptr;   // the class a nonpublic static was found for: another's frame asks again
            mutable const void* binding_env = nullptr;
            mutable uint64_t binding_epoch = 0;
            mutable uint64_t binding_definitions = 0;
        };
        std::vector<namespace_cell> namespace_cells;
        // Instruction ranges [begin, end) evaluating call arguments; consulted only on the
        // C++-exception path (interpreter parity: visit_call converts arg-eval throws into
        // script unwinding at the frame making the call, so its own try/catch can fire)
        std::vector<std::pair<uint32_t, uint32_t>> call_arg_zones;
        std::vector<uint32_t> alias_slots;       // the slots declared as references that reference_slots leaves out: each names a value this unit declares
        std::vector<uint32_t> reference_slots;   // slots declared as references (a by-reference parameter, a local bound to something other than a value this unit declares): their load dereferences, possibly through a getter
        std::vector<uint32_t> operand_slots;     // slots an operand's read may box (cast_expr::placed), which their declarations do not say (ref_escaping)
        std::vector<uint64_t> symbols;
        std::vector<std::string_view> messages;            // kept by the symbolizer: a checked_result raised from them outlives the chunk
        std::vector<std::shared_ptr<ast_node>> nodes;      // pins referenced AST nodes alive
        std::vector<std::pair<uint64_t, const expression*>> field_inits;   // a field-init store's field and initializer (pinned in nodes)
        // a field-init store's row (main engine): the instance's class at its method epoch names the field's slot, its declared type and
        // the value kind the store takes as it is (vm_backend.cpp's field_init_row); a parallel worker stores through the general path
        struct field_init_row { const class_definition* cd = nullptr; uint64_t epoch = 0; type_info* declared = nullptr; uint32_t slot = 0; uint8_t kind = 0; };
        mutable std::vector<field_init_row> field_init_rows;
        // A constructor's prologue steps (vm_compiler::constructor_prologue): what each op_ctor_* constructs. The chunk is rebuilt
        // when a class is (re)defined, so the classes and declarations it names hold while it runs
        struct ctor_step {
            const class_definition* level = nullptr;    // the constructor's class
            const class_definition* target = nullptr;   // the base (op_ctor_base), the level (op_ctor_delegate, op_ctor_literals)
            uint32_t index = 0;                         // the base's place among the level's bases (op_ctor_literals: the first of its initializers)
            bool named = false;                         // an initializer names it
            bool super_without_base = false;            // super(...) in a class with no base
            std::vector<std::shared_ptr<function_decl>> targets;   // op_ctor_delegate: the level's other constructors
            std::shared_ptr<class_definition> target_ref;           // op_ctor_base, op_ctor_delegate: the target, for its frame
            std::vector<std::pair<uint64_t, expression_ptr>> initializers;   // op_ctor_literals: the ones it makes; none: every one the level has by then
            uint64_t definitions = 0;                   // the class definitions they were read under
        };
        std::vector<ctor_step> ctor_steps;
        bool level_initializers = false;   // vm_compiler::compile_level_initializers' body: a throwing field store is rethrown natively
        std::vector<std::unique_ptr<type_info>> owned_types;   // the declared reference types the compiler makes (it has no engine to intern one)
        // Per ip (lazily sized, never longer than code): nodes index of the env-resolved
        // identifier_expr behind an op_load / op_store, read live for field proofs; k_invalid_u32 = none
        std::vector<uint32_t> ident_nodes;
        // A method body compiled against its declaring class: the bare names that class resolves to plain fields (no local, no
        // method, getter or user accessor of the name, not a C++ property) carry the field's slot + 1 per instruction (loads and
        // stores) and per operand (fused_operand::this_slot). A frame whose receiver's class lays those fields out at the same
        // slots (member_class itself, or a class whose verdict row says so) reads them straight from its receiver
        const class_definition* member_class = nullptr;
        // A static method's body: its class and, compiled for the static's plain function (vm_backend::static_free_twin), which binds the
        // statics it calls bare and runs with no scope of its class, the environment that function runs in; null: its frames keep the scope
        struct static_body {
            class_definition* cls = nullptr;
            environment* plain_in = nullptr;
            static constexpr uint64_t k_no_names = 4;   // compiled where its class had already outgrown it: no names of the class equal this
            uint64_t names = 0;   // and the statics it was compiled over (static_free_of_scope)
            bool outgrown = false;   // the class has other names now (vm_backend::settle_static_twins)
            bool declared_inside = false;   // a function's that a method declares: a member of its receiver's class takes a bare name ahead of the program's
            bool names_fields() const noexcept { return plain_in && (names & 2) != 0; }   // a static field bare, or a static method as a value: a register row finds it, and an op no row answers takes the scope
        };
        static_body statics;
        // the class whose code this is, whoever runs it: what a row's verdict on a private member asks
        const class_definition* written_in() const noexcept { return member_class ? member_class : statics.cls ? statics.cls : access_sole ? access_class : nullptr; }
        // A lambda's, a nested function's or such a static's body: the class whose code made its value (script_defined_function::access_class),
        // stamped where the first such value is made, so a frame with no scope of its own answers
        // for its access from its code. A value another class's code makes of the same body (one file two classes include by
        // a computed path) runs in frames that keep their scope. Null for every other chunk (a method's frame answers from
        // its receiver or its scope)
        const class_definition* access_class = nullptr;
        bool access_stamped = false;
        bool access_sole = false;   // written in the code of that one class, which the compiler knew (a lambda, a worker's copy of a function): no other class's code makes its value
        std::vector<uint32_t> this_field_slots;                  // per instruction: slot + 1, 0 = none
        // per instruction of a register translator's source: the kind the checker predicts of the value the instruction leaves (static_kind_*,
        // the innermost expression that ends at it)
        std::vector<uint8_t> static_kinds;
        std::vector<std::pair<uint64_t, uint32_t>> this_field_uses;   // (field id, slot) the body addresses
        // per call site, sized when a site has one: an argument that names a field of the body's class, bare or as this.name (slot + 1, 0 =
        // none, and the field), with the receiver class, field shape and declared type its reference place was last made under
        // (vm_backend::bind_this_field_place). A register body's source names a frame slot's field (o.name) beside them: base is the frame slot + 1
        // where no other argument is that local, so the callee can write it by none of its parameters and it holds the object until the call returns.
        // root: the argument is reached through members from the field at that slot + 1
        struct this_field_argument { uint32_t slot = 0; uint64_t field = 0; const class_definition* cd = nullptr; uint64_t epoch = 0; type_info* declared = nullptr; uint32_t base = 0; uint32_t root = 0; };
        std::vector<std::vector<this_field_argument>> call_site_this_fields;
        this_field_argument* this_field_of(const call_site& site, size_t argument) noexcept {
            const size_t index = static_cast<size_t>(&site - call_sites.data());
            return index < call_site_this_fields.size() && argument < call_site_this_fields[index].size() && &call_sites[index] == &site ? &call_site_this_fields[index][argument] : nullptr;
        }
        std::vector<uint32_t> this_global_ips;                   // per instruction: the symbols index + 1 its load, store, compound or step has for a bare name the body's class resolves past its members (an environment read once the frame's layout holds)
        std::vector<uint64_t> this_global_uses;                  // those names: the receiver's class takes none of them as a member
        static constexpr uint32_t k_names_static = 1u << 31;     // beside a symbols index + 1 in this_global_ips: a static field of the body's class, never read from the environment
        std::vector<uint64_t> this_static_fields;                // those statics' names: the receiver's class takes none of them as a field or a method
        std::vector<uint64_t> this_static_uses;                  // the statics the body calls bare: the receiver's class takes none of them as anything else
        struct member_layout_row { const class_definition* cd = nullptr; uint64_t gen = 0; bool same = false; };   // gen: engine::layout_generation
        static constexpr uint8_t k_member_layout_rows = 4;
        mutable member_layout_row member_layout_rows[k_member_layout_rows];
        mutable uint8_t member_layout_next = 0;
        // per frame slot of a slot-resident `T& name = e;` declaration with a concrete T: T and its kind byte
        // (detail::declared_ref_kind); a store through the name decides by them, nothing is stamped at the binding
        std::vector<type_info*> slot_declared_refs;
        std::vector<uint8_t> slot_declared_kinds;
        // a switch's dispatch (op_switch_table): the subject, each case's key (an int constant or a program-scope const name) and body,
        // the no-match target (the default body or the end); the dense table is built at run time from the keys and rebuilt when a
        // program-scope const or the names' environment changes
        struct switch_table {
            fused_operand subject;
            std::vector<fused_operand> keys;
            std::vector<uint32_t> targets;
            uint32_t no_match = 0;
            bool constant_keys = false;   // every key an int constant: the table, once built, never goes stale
            mutable bool built = false, usable = false;
            mutable const void* env = nullptr;
            mutable uint64_t env_serial = 0, const_epoch = 0, definition_epoch = 0;
            mutable int64_t low = 0;
            mutable std::vector<uint32_t> dense;   // subject - low -> the case index, k_invalid_u32 = no case
        };
        std::vector<switch_table> switch_tables;
        std::vector<call_site> call_sites;
        // op_array / op_map with c != 0: the bits from word c - 1 mark the operands written as an existing object (is_lvalue_shaped_expr)
        // and not copied when evaluated (copy_ahead_of): the op asks their nodes, and takes the others as they are
        std::vector<uint64_t> literal_places;
        // op_array with a's k_array_literal_typed bit: the literal initializes a declaration of `type` (an array<E>, E named), c indexes
        // this row, and `places` is the word c would otherwise name; the declaration node the chunk holds keeps the type alive
        struct array_literal_row { uint32_t places = 0; type_info* type = nullptr; };
        std::vector<array_literal_row> array_literal_rows;
        std::vector<function_proto> function_protos;
        std::vector<closure_proto> closure_protos;
        std::vector<destructure_proto> destructure_protos;
        std::vector<iter_proto> iter_protos;
        // A declared type's position kind, the one list the entry plans (plan_table) and the inliner read, each
        // admitting its own kinds: the storage a value of the type takes in a slot (script_value::TYPEID_*),
        // 0 for a type no position names; a plain enum's position is an int's. position_row_of adds the header word an argument of the type
        // carries (its storage under the type, an enum's value under its value stamp) and the bare word a scalar of no stamp carries, which no
        // enum's row takes
        struct position_row { uint8_t kind = 0; uint64_t word = ~uint64_t{0}; const type_info* tag = nullptr; uint64_t bare = ~uint64_t{0}; };
        static uint8_t position_kind(const type_info* a_type) noexcept {
            if (!a_type) { return 0; }
            if (a_type->is_enum) { return !a_type->enum_flags && a_type->enum_value_type ? static_cast<uint8_t>(script_value::TYPEID_INT) : 0; }
            switch (a_type->base_type) {
            case script_value_type::jai_int_type: return static_cast<uint8_t>(script_value::TYPEID_INT);
            case script_value_type::jai_float_type: return static_cast<uint8_t>(script_value::TYPEID_FLOAT);
            case script_value_type::jai_bool_type: return static_cast<uint8_t>(script_value::TYPEID_BOOL);
            case script_value_type::jai_char_type: return static_cast<uint8_t>(script_value::TYPEID_CHAR);
            case script_value_type::jai_string_type: return static_cast<uint8_t>(script_value::TYPEID_STRING);
            case script_value_type::jai_shared_ptr_type: return static_cast<uint8_t>(script_value::TYPEID_OBJECT);
            default: return script_value::math_index_of(a_type->base_type);
            }
        }
        static position_row position_row_of(const type_info* a_type) noexcept {
            if (a_type && a_type->is_enum && a_type->enum_value_type) {
                const uint8_t held = static_cast<uint8_t>(script_value::TYPEID_INT);
                return position_row{held, script_value::kind_stamp_word(held, a_type->enum_value_type), a_type->enum_value_type, ~uint64_t{0}};
            }
            const uint8_t kind = position_kind(a_type);
            if (!kind) { return position_row{}; }
            return position_row{kind, script_value::kind_stamp_word(kind, a_type), a_type, kind > script_value::TYPEID_BOOL ? ~uint64_t{0} : uint64_t{kind}};
        }
        std::vector<text_append_proto> text_append_protos;
        std::vector<splice_format> splice_formats;
        std::vector<string_target_site> string_target_sites;
        std::vector<member_path_proto> member_path_protos;
        // A coroutine body's yields (compile_yield), by their number in detail::coroutine_sites: the op_yield and what the
        // constructs around it keep on the frame's stacks while their bodies run, outermost first, so a coroutine can be paused
        // at one from data (vm_backend::pause_coroutine_at). A chunk with no yield has none.
        struct resume_step {
            enum class kind : uint8_t { scope, try_block, range_for, switch_pair, switch_branches };
            kind what = kind::scope;
            uint32_t ip = 0;   // the op_try_push / op_iter_init that opens it
            uint32_t subject_slot = k_invalid_u32;   // a switch_pair whose subject its frame slot holds: the pair's first value stands in
        };
        struct yield_site {
            uint32_t site = 0;
            uint32_t ip = 0;
            std::vector<resume_step> steps;
        };
        std::vector<yield_site> yield_sites;
        const yield_site* yield_site_of(uint32_t a_site) const noexcept {
            for (const yield_site& entry : yield_sites) { if (entry.site == a_site) { return &entry; } }
            return nullptr;
        }

        // Default-argument expressions compiled per parameter (function-body chunks only)
        std::vector<std::shared_ptr<chunk>> param_default_chunks;

        // What a planned frame of the body runs and what that asks of the frame: the part of a plan that changes when the body is compiled again
        // (vm_backend::set_frame_form)
        struct frame_form {
            chunk* code = nullptr;
            uint32_t declared_slots = 0;   // the declaration's own count: the window holds the wider of the two
            uint32_t window_slots = 0;
            uint32_t plain_accept = 0;   // the frame's plain exit (vm_backend::frame::plain_accept)
            uint8_t scope_state = 0;   // what a function's frame opens its member scope with (call_frame::scope_state; 0: asked where a name needs it)
            // the class whose field layout the code's member slots last matched (member_layout_same) and the layout generation it matched under
            const class_definition* layout_cd = nullptr;
            uint64_t layout_gen = 0;
        };
        // a function body's chunk keeps its body alive: a holder's body-keyed check (script_method_dispatch::body_cache_key) never meets a
        // recycled address
        std::shared_ptr<const block_stmt> owner_body;
        // the program variables and bare fields whose declared type the code relies on (name_binding::declared_origin): a retype of one
        // compiles the chunk again (vm_backend::retyped)
        std::vector<std::pair<uint64_t, uint8_t>> trusted_names;
        // a function body's parameters of an object type, by name: what a retype's walk of a frame running it reads (detail::body_relies)
        std::vector<std::pair<std::string_view, const type_info*>> object_parameters;
        const ast_node* constructor_origin = nullptr;   // a constructor's frame stands here while its parameters bind (vm_backend::k_entry_ip)
        std::string function_name;                         // empty = top level
        size_t local_count = 0;
        size_t first_temp_slot = 0;   // the parser's locals end here; every slot from it on is a compiler's temp
        bool is_function_body = false;
        // Compile-time lazy-env gate: false = every op proven not to need the per-call
        // scope environment, so plain in-loop callees skip creating it (fail-closed default)
        bool needs_frame_env = true;
        bool awaits_registers = false;   // a program's unit in its general form, not translated yet (vm_backend::unit_to_registers): no read of it folds
        std::vector<script_value> constants_read;   // the table a unit's running op may hold a row of, once its translation has replaced it
        // A lambda captures one of the body's locals by reference (block_stmt::shares_cells): the frame ends its locals slot by slot
        // (vm_backend::end_shared_window). A frame with an environment asks this there; a register body gets none for it, and its frame
        // does so once a lambda took a cell (vm_backend::note_shared_cells)
        bool shares_cells = false;
        // compiled while no class could run a writing operator or conversion, so its const uses went unguarded, or resting on a name
        // (rests_on; vm_backend::note_compiled); once that ends, no entry takes it and the next compiles the body again (vm_backend::drop_outdated_code)
        mutable bool outdatable = false;
        mutable bool outdated = false;
        bool holds_const_uses = false;   // a const use stamp reached its compile
        // A read of a const that held its number as this was compiled (vm_compiler::held_const): a register form takes the number, and the code here goes by
        // the name, so a frame that leaves such a form reads what the name holds now (reg_op::r_const_moved). wide: an enum's E.v, two instructions
        struct held_read { uint32_t ip = 0; uint32_t constant = 0; bool wide = false; script_value value{std::monostate{}, nullptr}; };
        std::vector<held_read> held_reads;
        std::vector<uint64_t> rests_on;   // the names whose one declaration an answer of the checker's taken in it stands by (vm_compiler::rests_on)
        bool holds_super_calls = false;   // a super:: call (or a lambda's nested in it) reads its base's stamps: a reload's restamp compiles it again
        // A plan's bind (vm_backend::plan_parameter_table): every parameter by value in its own slot, of a type that takes one storage as it
        // is (a handle parameter its exact tag beside it), and from min_argc on a default compiled to one constant of that storage, which a
        // call passing fewer arguments binds as the default's own chunk would push it (every other default is the general call's: such a call
        // passes at least min_argc); argc k_none: no table. A T& parameter is k_place, its referent type the tag: a register call binds
        // the caller's frame-slot local it names as the plain frame's bind does (vm_backend::place_operand_admits), and the stack's arguments
        // take the plain frame's rows
        // Which by-value object parameters of a function read their argument only (parallel_design.md section 15), decided in one definition
        // epoch for one set of its var parameters' arguments (vm_backend::decide_aliases)
        struct alias_verdicts {
            uint64_t epoch = ~uint64_t{0};   // no epoch: nothing is decided
            uint32_t mask = 0;
            uintptr_t key[16] = {};
        };
        struct plan_table {
            // A var parameter is k_var, a class's, an array's or a map's k_object: a plain call takes its argument where it stands, under the
            // var's stamp or as the object the parameter holds (vm_backend::plan_row_takes, object_row_takes)
            static constexpr uint8_t k_parameters = 16, k_none = 0xFF, k_place = 0xFD, k_var = 0xFA, k_object = 0xF9;
            static constexpr std::array<uint64_t, k_parameters> no_words() noexcept {
                std::array<uint64_t, k_parameters> result{};
                result.fill(~uint64_t{0});
                return result;
            }
            uint8_t argc = k_none;
            uint8_t min_argc = k_none;
            uint8_t kind[k_parameters] = {};
            bool has_place = false;
            bool bind_decides = false;   // a k_var or a k_object row stands in it
            bool follows_argument = false;   // an auto parameter stands in it: what a C++ caller passes keeps its type, what a builtin passes is a var's
            uint32_t var_rows = 0;   // the parameters spelled var, a T& among them: the arguments `aliases` is decided for
            uint32_t object_rows = 0;   // the k_object rows and the k_var rows that take an object
            uint16_t asks = 0;   // what of a call_site::binding the T& rows leave to the general binding
            const chunk* proven_over = nullptr;   // a function's body, whose object rows go by `aliases`; null: each takes a copy
            mutable alias_verdicts aliases;
            const type_info* tag[k_parameters] = {};   // each row's declared type (a k_place row's referent)
            mutable uint64_t function_taken[k_parameters] = {};   // a function<R(A...)> row's last argument that fits it: the serial of its body's plan, which no later body has
            const chunk* default_chunk[k_parameters] = {};
            uint32_t default_const[k_parameters] = {};
            // a k_place row's last place over a plain local: the local's header word and the place's stamp, which the word alone decides, or the
            // word and the class of the object under it (vm::row_places). ~0 is no value's word
            mutable std::array<uint64_t, k_parameters> place_word = no_words();
            mutable type_info* place_tag[k_parameters] = {};
            mutable bool place_remembered = false;   // some row holds such a word
            // a k_place row's admitted inline class element (or script-class local): keyed on (cd, cd->method_epoch(), elem_declared)
            mutable const class_definition* place_elem_cd[k_parameters] = {};
            mutable uint64_t place_elem_epoch[k_parameters] = {};
            mutable const type_info* place_elem_declared[k_parameters] = {};
            mutable type_info* place_elem_stamp[k_parameters] = {};
            // the header an argument its row takes where it stands carries: its storage under its parameter's declared type (a scalar's, a
            // handle's tag), the kind test and the stamp test in one compare. ~0 (no value's word) for a k_place row
            std::array<uint64_t, k_parameters> word = no_words();
            // a scalar row's storage alone: the header its argument carries under no stamp (a literal where the chunk holds it, a text a
            // concatenation made), which is its parameter's type as it stands. ~0 for every other row
            std::array<uint64_t, k_parameters> bare = no_words();
            bool takes(size_t a_argc) const noexcept { return !bind_decides && (a_argc == argc || (a_argc >= min_argc && a_argc < argc)); }
        };
        // What every planned entry of a function over this body decides alike (vm_backend::plan_function_entry), written once by the
        // backend that compiled the body, outside every parallel region: the parameter list and return type it was built for (a function
        // value of other ones takes the general push), the window, the return conversion, the cells and the bind
        struct function_plan {
            const void* parameters = nullptr;
            type_info* return_type = nullptr;
            uint64_t serial = 0;   // the record shape's mark (vm_backend::call_record::lean_shape), its top bit set
            uint32_t capture_first = 0;   // a converted closure's body: the capture slots its first instruction binds, which the push binds instead
            uint32_t capture_count = 0;
            uint8_t return_conv = 0;
            bool built = false;
            frame_form form;
            plan_table table;
        };
        mutable function_plan entry_plan;
        // Compiler had the builtin registries: call_site bi_* indices are authoritative
        // (invalid = not a builtin). False (raw-compiler tests) keeps the find fallback.
        bool builtin_indexed = false;
        uint32_t serial = 0;   // its compiler's count of the chunks it made: a per-chunk row index that does not hang on the allocation's address
        // GET_MEMBER field-read site cache (flat classes tier-1 stage B): per-ip
        // {receiver class, method_epoch, field slot}; slot UINT32_MAX = negative
        // (a member the code may not reach / sp-builtin name / getter shadow / no slot —
        // the resolve ladder speaks). Lazily sized to code.size(); main-engine only
        // (same cached_global_env_ gate as the caches above).
        struct member_ic_entry {
            const class_definition* cd = nullptr;
            uint64_t epoch = 0;
            uint32_t slot = UINT32_MAX;
            type_info* scalar_type = nullptr;   // a store site's int, float or bool field: its declared type and storage kind
            uint8_t scalar_kind = 0;            // or k_var_field, k_handle_field
            static constexpr uint8_t k_var_field = 0xFF;      // a store row's field declared var (no scalar_type)
            static constexpr uint8_t k_handle_field = 0xFE;   // a store row's field declared shared_ptr<T> (scalar_type holds that type)
            static constexpr uint8_t k_bare_host = 0xFD;      // a bare C++ holder filled the row (vm_backend::touch_bare_host_member)
            detail::host_member_hit host;       // slot UINT32_MAX on a bound C++ class: the member's in-place lane, when it has one
        };
        mutable std::vector<member_ic_entry> member_ic;
        // a handle field's store row, main engine only: the subclass stamp it last admitted, at the engine's definition epoch, by instruction;
        // sized on the first admission (the entry above stays its size for the stores that never meet a subclass)
        struct member_admit_row { const type_info* tag = nullptr; uint64_t epoch = 0; };
        mutable std::vector<member_admit_row> member_admits;
        // the field IC's second class per env cache slot (a base method running on several subclasses), main engine only; sized on the
        // first receiver of another class
        struct this_field_row { const class_definition* cd = nullptr; uint32_t slot = 0; };
        mutable std::vector<this_field_row> this_field_alt;
        // the member-miss proof's second receiver class per env cache slot (the name is no member of that class either, at its method
        // epoch), main engine only; sized when a site first meets a second class
        struct member_miss_row { const class_definition* dyn = nullptr; uint64_t epoch = 0; };
        mutable std::vector<member_miss_row> member_miss_alt;
        // A bare name in a method that reads a C++ member of the receiver, by env cache slot (ip * 3 + operand): the receiver
        // class, its method epoch and the member's lane. Sized on the first such read.
        struct bare_host_entry {
            const class_definition* cd = nullptr;
            uint64_t epoch = 0;
            detail::host_member_hit hit;
        };
        mutable std::vector<bare_host_entry> bare_host_ic;
        // Compile-time sticky-method-scope gate: true = no op parks per-call state in the
        // scope env or captures its identity beyond the call (closures/refs/try/scopes/env
        // decls), so a method body may run in ONE persistent per-dispatch method env
        // (vm_backend::push_method_frame). Superset of the lazy list: member-access ops are
        // allowed here (they read this/access-context, both re-stamped per call).
        bool method_env_reusable = false;

        // Pins the whole program tree for top-level chunks
        std::vector<declaration_ptr> pinned_decls;


        std::shared_ptr<const std::vector<parameter>> region_parameters;   // the body's parameters, for its observed forms
        // every register form the body was given, its general one first (vm_backend::observe_loop): a frame may stand in any of them, and reg_body is
        // the one its calls enter. Empty: reg_body is the general one
        std::vector<std::shared_ptr<reg_chunk>> reg_forms;
        size_t general_row = 0;   // among them; not the first once a const the body took the number of moved while a frame ran it
        const std::shared_ptr<reg_chunk>& general_reg() const noexcept { return reg_forms.empty() ? reg_body : reg_forms[general_row]; }
        bool outgrown() const noexcept { return statics.outgrown || outdated; }   // outdated code is its function's no more, so settle_consts does not find what a running frame stands in
        bool takes_static_scope() const noexcept { return statics.plain_in && (statics.names_fields() || outgrown()); }   // a static's plain function some name of which is its class's

        // a member store or compound whose member is a vector component name (x, y, z, w, width, height, depth) on an identifier
        // base: (member node, the identifier's frame slot operand; k_invalid_u32 = not a frame slot), so a component store resolves
        // the variable it names (detail/math_component_store.hpp). Last, so the hot members keep their offsets
        std::vector<std::pair<uint32_t, uint32_t>> component_base_slots;
        // The member reads a store's chain goes through: the read as compiled, where that is a copy too (vm_compiler's element_places), and the
        // link of the store's target it is (detail::getter_part_store_guard)
        struct store_link { std::shared_ptr<const expression> read; std::shared_ptr<const assignment_expr> store; const expression* link; };
        std::vector<store_link> stores_through;
        const store_link* store_through(const expression* read) const noexcept {
            for (const store_link& s : stores_through) { if (s.read.get() == read) { return &s; } }
            return nullptr;
        }
        uint32_t component_base_slot(uint32_t node) const noexcept {
            for (const auto& [n, slot] : component_base_slots) { if (n == node) { return slot; } }
            return 0xFFFFFFFFu;
        }
        std::unordered_map<uint32_t, uint32_t> member_this_symbols;   // a this-field base's member node: its symbols index
        bool value_local_slots = false;   // a parameter or local is declared a class value: the frame's exit relinks what outlives it (detail/value_locals.hpp)
        uint32_t first_kept_slot = 0, kept_slots = 0;   // the slots of the temporaries a full expression keeps to its end (vm_compiler::keep_result)
        bool kept_on_stack = false;   // they stand over the values the frame pushes: the chunk has no frame of its own slots
        bool level_holds_objects = false;   // a parameter or local may hold an object: a self tail call asks whether letting one go shows (vm_backend::record_takes_tail_splice)
        // a function body's slots that may hold a counted value, ascending: all but the named, non-escaping, by-value slots declared int, float or
        // bool (a plain exit releases only these); counted_slots_known false: the body was not compiled as a callable and has no plain exit
        std::vector<uint32_t> counted_slots;
        bool counted_slots_known = false;
        std::vector<uint32_t> value_slot_list;   // the named slots the exit looks at, last first: declared a class value, untyped, or never typed
        // per handler (its first instruction): the slots its catch block declares, last declared first; an error leaving the handler
        // ends them ahead of the value it caught, as the handler's own end would
        std::vector<std::pair<uint32_t, std::vector<uint32_t>>> catch_kills;
        // Cached raw data pointers for run_dispatch_loop<false> so MSVC emits direct loads rather than de-inlined std::vector::data() calls.
        const vm_instruction* code_ptr = nullptr;
        const ast_node_ptr* nodes_ptr = nullptr;
        const script_value* constants_ptr = nullptr;
        mutable member_ic_entry* member_ic_ptr = nullptr;
        void refresh_hot_ptrs() noexcept {
            code_ptr = code.data();
            nodes_ptr = nodes.data();
            constants_ptr = constants.data();
            member_ic_ptr = member_ic.data();
        }

        // compile-time records, last: nothing on the run path reads them
        // each root it compiled as written and in normal form (normal_form.hpp): what its listing prints, the program's form and the compiled one
        // the written root is the program's (a weak name: a version the program replaced dies as it did); a rewritten one only the chunk owns
        struct normal_root {
            std::weak_ptr<const ast_node> written;
            std::shared_ptr<const ast_node> rewritten;
            std::shared_ptr<const ast_node> normal() const { return rewritten ? rewritten : written.lock(); }
        };
        std::vector<normal_root> normal_form;
        std::vector<std::shared_ptr<const ast_node>> dropped;   // nodes the normal form left out that something still names: a dropped statement's stop (debug_spans)
    };

} // namespace jai::vm

#endif // __JAISCRIPT_VM_CHUNK_HPP__
