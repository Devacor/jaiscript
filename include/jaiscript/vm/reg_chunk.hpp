#pragma once

#ifndef __JAISCRIPT_VM_REG_CHUNK_HPP__
#define __JAISCRIPT_VM_REG_CHUNK_HPP__

#include <jaiscript/vm/chunk.hpp>
#include <jaiscript/vm/reg_opcode.hpp>
#include <jaiscript/vm/vm_compiler.hpp>

#include <cassert>
#include <memory>
#include <vector>

namespace jai::vm {

    // Polymorphic method inline-cache row (checked after reg_call_site's monomorphic slot 0).
    struct reg_method_pic_entry {
        const class_definition* cd = nullptr;
        uint64_t epoch = 0;
        const reg_chunk* reg = nullptr;
        chunk* body = nullptr;
        const void* plan = nullptr;
        const class_definition* level = nullptr; // the class whose method answers the name: edited in place by a reload, so its address outlives the method's
        bool field_free = false;
        bool binds = false;                      // the callee's frame binds cd's layout (reg_call_runtime::binds)
    };

    inline constexpr uint16_t k_no_leaf = 0xFFFF;           // reg_call_runtime::leaf
    inline constexpr uint32_t k_element_receiver = 0xFF;    // reg_chunk::element_arguments
    inline constexpr uint32_t k_element_read = 0xFE;        // the same: a read of the element alone, by its handle where it is of one of the kinds from bit 8 on
    inline constexpr uint32_t k_element_place = k_element_read;   // of none: an operator's argument, which its T& of a class takes by its place
    inline constexpr uint32_t k_element_text = k_element_read | 0x100u << script_value::TYPEID_STRING;   // a builtin's receiver
    inline constexpr uint32_t k_element_containers = k_element_read | 0x100u << script_value::TYPEID_ARRAY | 0x100u << script_value::TYPEID_MAP;   // what a store or another subscript goes into; with k_element_text what size() or empty() counts
    inline constexpr uint8_t k_path_container = script_value::TYPEID_MAP;   // a read path's expected_scalar_typeid: it lands the handle of an array or a map, and any other value by the source's instructions
    inline constexpr uint8_t k_path_words = script_value::TYPEID_VEC2;      // the same, r_vec_words'
    inline constexpr uint32_t k_element_constructs = 1u << 31;   // the same: an argument of the construction whose site stands in the call site's place

    // Per-call-site translation metadata and runtime IC fields complementing reg_call_site
    // (parallel vector reg_chunk::call_runtime, same index as reg_chunk::call_sites).
    struct reg_call_runtime {
        // Static metadata written by reg_compiler (never cleared by scrub_reg_caches):
        uint32_t probe_ip = k_invalid_u32;   // source ip of op_probe_callee / op_probe_member (k_invalid_u32 if none)
        uint32_t call_ip  = k_invalid_u32;   // source ip of op_call_from_scratch / op_call_method
        uint32_t site_idx = k_invalid_u32;   // index into source chunk::call_sites
        uint32_t probe_pc = k_invalid_u32;   // a direct site's r_probe_callee and r_call_direct words (call_pc set: the site is a paired direct one)
        uint32_t call_pc  = k_invalid_u32;
        uint16_t leaf     = k_no_leaf;       // the inline_sites row of the leaf that stands in the call's place, whose slow twin the call is
        uint8_t  post_op  = 0;               // 0 = result at ret_dst position, 1 = fused op_pop, 2 = fused op_call_temp
        uint8_t  builtin_probe_kinds = 0;    // non-zero on standalone op_probe_member for builtin: bit0 str, bit1 arr, bit2 map

        // Mutable runtime IC (a parallel worker writes only the chunks it translated, reference mode none; cleared by scrub_reg_caches):
        uint8_t  kind       = 0;             // 0 = empty, 1 = free script fn, 2 = sibling script method, 3 = instance script method, 4 = script class ctor, 5 = callable field
        uint8_t  poly_count = 0;             // number of populated entries in poly[] (kind == 2/3)
        bool     field_free = false;         // kind 2/3: cached_cd declares no field with name_id
        uint8_t  probe_tag  = 0;             // kind 1: the tag bits of its probe's word (vm_backend::k_probe_word_fn, and k_probe_word_stands; an overload set's k_probe_word_ctor)
        bool     binds      = false;         // kind 2/3: the callee's frame binds cached_cd's layout (vm_backend::member_layout_same when the site was filled)
        bool     implicit_copy = false;      // kind 4: cached_cd's picks_implicit_copy, of a site with one argument; cached_plan is null where only the copy is kept
        const class_definition* probed_cd = nullptr; // a method's probe before its arguments: the class it last found the method on, while no call has filled the site
        uint32_t cached_field_slot = 0xFFFFFFFFu; // kind 5: the field that holds the function, of a receiver of class cached_cd or, a bare name, of the frame's own; none: a local does
        chunk*   cached_body = nullptr;      // callee chunk* (with reg_body ready)
        const void* cached_plan = nullptr;   // const lean_entry_plan* (kind 2/3/4); kind 1: what its probe's word names, the function or the overload set
        const class_definition* cached_level = nullptr;   // reg_method_pic_entry::level (kind 2/3)
        const void* cached_identity = nullptr; // &fast->unchecked_as_function() (kind 1/4)
        reg_kept_cell callee;                // kind 0/1/4: the cell the callee's name was last found in, kept as its probe answers (kind 0: a host function the call site has a lane for)
        uint64_t cached_class_epoch = 0;     // kind 4: engine class_definition_epoch
        uint64_t cached_method_epoch = 0;    // kind 4: cached_cd->method_epoch()
        static constexpr uint8_t k_max_poly = 5;
        reg_method_pic_entry poly[k_max_poly]{};
    };

    // A field read site's rows for the classes it meets after its first (reg_ic_site's own slot): a read whose receiver is of another class
    // than the site holds reads the slot its row keeps for that class (parallel vector reg_chunk::ic_runtime, same index as
    // reg_chunk::ic_sites). Rows stand only under a site that holds a class: what clears the site clears them
    struct reg_field_pic_entry {
        const class_definition* cd = nullptr;
        uint32_t slot = 0xFFFFFFFFu;
    };
    struct reg_ic_runtime {
        static constexpr uint8_t k_max_poly = 4;
        uint8_t poly_count = 0;
        reg_field_pic_entry poly[k_max_poly]{};
    };

    // A call's argument that is a plain name, loaded by one of the last words ahead of the call: none between that word and the bind writes a slot (one
    // may run a host's getter, reg_place_args), so the word may leave what the bind would make of it in it (PLACE_ARG) where the callee took it by reference:
    // the place over a local, the reference a variable's storage shares (a program's variable, a captured local, a T& parameter bound to either), the place
    // the local itself holds over an element or an object, or the one over the object of the handle it names
    struct reg_place_arg {
        uint32_t pc       = 0;
        uint16_t site     = 0;
        uint8_t  local    = 0;               // the local's register
        enum class argument : uint8_t { place, shared, handed_on, object };
        argument made     = argument::place;
        uint16_t name     = k_no_name;       // else the name row of a variable no slot holds
        static constexpr uint16_t k_no_name = 0xFFFF;
        // --- What the bind placed, for the next run of the word ---
        reg_insn load{};                     // the word PLACE_ARG stands for
        uint64_t held     = ~uint64_t{0};    // the variable's header word; handed on or an object's: the type the element, or the handle, is declared
        uint64_t placed   = 0;               // the argument's
        uint64_t shared   = 0;               // the word of the reference in the variable's storage; 0: the storage holds the value, and the argument is a place over it
        const class_definition* cd = nullptr;   // a class parameter's: the class of the object the local held
    };

    // Cached field descriptor for plain aggregate construction (ctor_kind == 4).
    struct reg_agg_field {
        uint32_t   slot          = 0xFFFFFFFFu;
        uint8_t    storage_kind  = 0;        // TYPEID_INT/FLOAT/BOOL/CHAR/STRING/FUNCTION/OBJECT(shared_ptr)
        uint8_t    any_field     = 0;        // 1 if !declared || declared->base_type == jai_any_type
        uint8_t    object_field  = 0;        // 1 for a class value, an array or a map, which the field holds a copy of (vm_backend::field_argument)
        uint64_t   expected_word = 0;        // exact scalar header_word when scalar & !any_field
        type_info* declared      = nullptr;  // borrowed from class_definition (guarded by class/method/layout epochs)
    };

    // Per-ctor-site translation metadata and runtime IC complementing reg_ctor_site
    // (parallel vector reg_chunk::ctor_runtime, same index as reg_chunk::ctor_sites).
    struct reg_ctor_runtime {
        // Static metadata written by reg_compiler (never cleared by scrub_reg_caches):
        uint32_t source_ip = k_invalid_u32;  // source ip of op_new
        uint32_t site_idx  = k_invalid_u32;  // index into source chunk::call_sites (k_invalid_u32 if ins.c == 0)
        uint8_t  post_op   = 0;              // 0 = result at ret_dst position, 1 = fused op_pop, 2 = fused op_call_temp

        // Mutable runtime IC (never written by parallel workers / reference mode; cleared by scrub_reg_caches):
        uint8_t  agg_whole = 0;              // ctor_kind == 4: every field is given, so no initializer runs and the class needs no plan of defaults
        uint8_t  ctor_kind = 0;              // 0 = empty, 1 = script ctor (frameless/reg), 2 = literal-default (argc==0), 3 = enum default (argc==0), 4 = plain aggregate (argc>0), 5 = the implicit copy alone
        bool     implicit_copy = false;      // cached_cd's picks_implicit_copy, of a site with one argument, whatever else it keeps
        uint64_t cached_class_epoch  = 0;
        uint64_t cached_method_epoch = 0;
        uint64_t cached_layout_gen   = 0;
        reg_kept_cell named;                    // the cell the class's name was found in
        const void* cached_identity  = nullptr;
        const class_definition* cached_cd = nullptr;
        const void* cached_plan      = nullptr; // const lean_entry_plan* (ctor_kind == 1)
        chunk* cached_body           = nullptr; // ctor chunk* (ctor_kind == 1)
        const reg_chunk* cached_reg  = nullptr; // ctor reg_chunk* (ctor_kind == 1)
        type_info* result_stamp      = nullptr; // shared_ptr<T> type_info* (nullptr for value T)
        int64_t  cached_bits         = 0;       // ctor_kind == 3: enum default payload bits
        uint64_t cached_hdr          = 0;       // ctor_kind == 3: enum default header word
        std::vector<reg_agg_field> agg_fields;  // ctor_kind == 4: cached positional fields
    };

    // reg_builtin_runtime::valid_kinds: the loop's own back and pop may land an int array's element, a float array's (each unless the site
    // predicts another kind of its result)
    inline constexpr uint8_t k_builtin_lands_int = 8, k_builtin_lands_float = 16;

    // Per-builtin-site static metadata complementing reg_builtin_site
    // (parallel vector reg_chunk::builtin_runtime, same index as reg_chunk::builtin_sites).
    struct reg_builtin_runtime {
        uint32_t source_ip     = k_invalid_u32; // source ip of op_call_builtin
        uint32_t site_idx      = k_invalid_u32; // index into source chunk::call_sites
        uint8_t  inline_op     = 0;             // 1 size, 2 empty, 3..8/12 text, 9 map has, 10 map get, 11 pop, 14 push, 15 back, 16 front, 17 clear, 18 a proven array's insert
        uint8_t  receiver_rule = 0;             // source ins.c & 15u (1..7)
        uint8_t  valid_kinds   = 0;             // bit 0: string, bit 1: array, bit 2: map; k_builtin_lands_*
        uint8_t  post_op       = 0;             // 0 = result at ret_dst position, 1 = fused op_pop, 2 = fused op_call_temp
        uint8_t  recv_depth    = 0;             // operand stack depth of receiver before op_call_builtin
        uint16_t method        = 0;             // its place in the registry of the kind a rule of 1 to 3 names
        uint32_t method_pc     = 0;             // an open receiver's (rules 4 to 6): the out-of-line words that call the method where it is an object
    };

    // Register-level inlined leaf call site metadata (Option B, Stage 1).
    // Free-function sites carry zero per-call check; reload / rebinding atomically rewrites
    // code[entry_pc] to r_jmp -> twin_pc. Sibling/method sites guard receiver class via r_guard_class
    // at entry_pc and are likewise rewritten on forget_class_sites().
    enum reg_inline_kind : uint8_t {
        k_rinline_free    = 0,
        k_rinline_sibling = 1,
        k_rinline_method  = 2,
        k_rinline_static  = 3,   // a static method's plain function: guarded where a method names it bare, retired with its class
    };

    // A leaf of an inlined leaf, whose words stand among the site's: what the site rests on beside its own callee
    struct reg_nested_leaf {
        uint32_t entry_pc         = 0;
        uint32_t end_pc           = 0;
        uint32_t call_ip          = 0;        // the call it stands for, in the site's callee
        uint64_t callee_name_id   = 0;
        uint32_t argc             = 0;
        reg_inline_kind kind      = k_rinline_free;   // k_rinline_sibling: a method of the site's receiver
        std::shared_ptr<const chunk> callee_chunk;
        std::shared_ptr<const function_decl> callee_decl;
    };

    // A frame a leaf's word runs in: the call it stands for has none of its own
    struct reg_leaf_frame {
        const chunk* code = nullptr;
        const function_decl* decl = nullptr;
        uint32_t ip = 0;                      // the callee's ip the word stands for
        const ast_node* statement() const noexcept { return ip < code->stmt_nodes.size() ? code->stmt_nodes[ip] : nullptr; }
    };

    // A word an inlined callee's own code holds, copied as it is with its registers shifted: the word of callee_reg it stands for, and its site. Where it
    // cannot go on, the frame the call would have made takes the registers it wrote and goes on in callee_reg at that word (vm_backend::reg_leaf_exit)
    struct reg_copied_word {
        uint32_t pc = 0;
        uint16_t site = 0;
        mutable uint32_t exits = 0;           // how often it was left to the callee
        bool learned = false;                 // it has the callee's row of the word since its last exit
        bool stands() const noexcept { return pc != 0xFFFFFFFFu; }   // else the rest of a return, which nothing resumes at
    };
    inline constexpr uint8_t k_note_copied = 128;   // reg_chunk::word_notes: a copied word
    inline constexpr uint8_t k_note_flags  = 0x5F;  // an element read's index_flag_* bits, its source op's or the callee's

    struct reg_inline_site {
        uint32_t entry_pc         = 0;        // first word of inlined region (rewritten in place to r_jmp -> twin_pc on invalidation)
        uint32_t end_pc           = 0;        // first word after inlined region (slow twin jumps back here)
        uint32_t twin_pc          = 0;        // first word of out-of-line slow twin (ordinary call words + r_jmp -> end_pc)
        uint32_t call_source_ip   = 0;        // caller's op_call_from_scratch / op_call_method ip
        uint32_t callee_ip_base   = 0;        // offset into reg_chunk::inline_callee_ips for [entry_pc, end_pc)
        uint64_t callee_name_id   = 0;        // symbol id of callee (for callee_rebound / note_program_binding invalidation)
        uint32_t argc             = 0;        // the arguments the call passes, which pick the method's overload
        const class_definition* expected_cd = nullptr;   // class the callee resolved under (nulled on forget_class_sites, and on a worker while its pins answer for it otherwise)
        const class_definition* made_for = nullptr;      // that class as the leaf was made
        const class_definition* below_cd[4]{};            // classes below expected_cd whose objects answer the call with this leaf (vm_backend::reg_guard_subclass; nulled with it)
        uint8_t classes_asked     = 0;                    // how many classes were asked, k_classes_asked at most: a receiver of ever another class costs the site no more
        static constexpr uint8_t k_classes_asked = 8;
        uint8_t recv_field        = 0;                    // r_guard_class A = k_reg_field: the receiver is this_fields[recv_field]
        const class_definition* arg_cd[2]{ nullptr, nullptr }; // expected class for read-only const T& inline args (nulled on forget_class_sites)
        uint16_t arg_min_slots[2]{ 0, 0 };               // minimum implicit field slots / inline stride needed for arg_cd[0..1]
        std::shared_ptr<const chunk> callee_chunk;       // pinned callee chunk (for error traces & profiler attribution)
        std::shared_ptr<const function_decl> callee_decl;// pinned callee decl (for profiler attribution)
        std::vector<reg_nested_leaf> nested;
        reg_inline_kind kind      = k_rinline_free;
        bool needs_class_guard    = false;    // true for sibling/method, or free fn called from a member-class method
        bool invalidated          = false;    // true once code[entry_pc] has been rewritten to r_jmp -> twin_pc
        // --- a copied callee's (reg_copied_word) ---
        bool copied               = false;
        uint8_t base              = 0;                    // the callee's register 0
        uint8_t own_this          = 0;                    // a method's: the first of the two registers that keep the frame's own receiver while the leaf's stands in frame::this_inst
        uint8_t receiver          = k_reg_none;           // a method's, read where it is: its register or k_reg_field, as r_guard_class names it. k_reg_none: it stands below the arguments
        uint16_t call_row         = 0;                    // the twin's row in call_sites
        std::vector<reg_insn> settles;                    // what its exit writes first (MOV_V, LOAD_I16, LOAD_B, VEC_MAKE): the operands under the call and the arguments read where they are; then the T& parameters it binds (GUARD_REF: B the local or k_reg_none, C the parameter)
        std::shared_ptr<const reg_chunk> callee_reg;
        std::shared_ptr<const script_defined_function> entered;   // a free function's: the one a call enters
        std::shared_ptr<const void> entry_plan;                   // a method's vm_backend::lean_entry_plan
        uint32_t exits = 0, count_at = 64;                        // how often it was left to its function, and at which of these its passes are counted
        uint32_t passes = 0, entry_word = 0;                      // while they are: how many came, and the word its entry has again behind the count; else 0
        uint32_t count_pc = 0, count_words = 0;                   // r_leaf_count, and how many of the entry's words stand behind it
        // the region's own word a word of the counted entry stands for
        uint32_t region_pc(uint32_t pc_idx) const noexcept { return pc_idx - count_pc - 1 < count_words ? entry_pc + (pc_idx - count_pc - 1) : pc_idx; }
    };

    // `T(args)` inside an inlined leaf, as T's one constructor for the arguments makes it with no frame (vm_backend::frameless_constructor): the
    // stores its body makes. It stands with its site, which no change of a class outlives; the program's name of T is asked at each run
    struct reg_inlined_new {
        uint64_t symbol_id = 0;
        std::shared_ptr<script_class_definition> cls;
        std::vector<vm_compiler::ctor_field_store> stores;
        // --- Runtime cache ---
        uint64_t program_serial = 0;         // the program scope's serial when the name was last found to bind cls's constructor
    };

    // What a watched body held: per source ip what the op left in the slot it writes or on the operand stack, then one entry a parameter;
    // and per frame slot what the frame's live variable held when the watch ended
    struct reg_observation {
        enum kinds : uint8_t {
            an_int = 1, a_float = 2, a_bool = 4, a_char = 8,
            loose = 16,   // under another stamp than the kind's own, or an element ARR_GET_SI and ARR_GET_SF do not read in line
            other = 32,
        };
        std::vector<uint8_t> left;
        std::vector<uint8_t> held;
    };

    // A function body in register form, translated from the body's general-form stack chunk (source), whose frame it keeps:
    // register r < frame_slots is the stack frame's slot far_slots + r, the loop constants follow, and register operand_base + d is the operand
    // stack's position d, so a stack op whose operands sit at their positions runs on a register frame in place (ext_stack_op) and
    // a callee it pushes never reaches a constant. The source's constants, nodes, call sites, protos and statement rows are the
    // tables the register ops index.
    // A DECL_V's row (its C): the header word of the last value that landed there as it was, as every later one under that word does (an object
    // too, where a script class made it)
    struct reg_landing {
        uint64_t word = ~uint64_t{0};
        uint64_t lands = 0;   // the word the local gets for it: the same value, under the declared type
        uint64_t element = ~uint64_t{0};   // a handle's, read out of an array: what the declaration takes as it is
        uint64_t copied = ~uint64_t{0};   // a class value's, copied out of an array of its class
        bool text = false;   // the local takes any text
        bool handle = false;   // the word is a declared handle's, which null itself may become
    };

    struct reg_chunk {
        std::vector<reg_insn> code;
        std::vector<uint32_t> source_ips;            // per word: the stack ip it stands for (statement rows, error positions, traces)
        std::vector<uint32_t> pc_of_ip;              // per stack ip: its first word; debug_locals' ranges and jump targets map through it
        std::vector<std::pair<uint32_t, uint32_t>> late_loads;   // (a container's LOAD, the ip its fetch stands at): the words of the index between them come first
        std::shared_ptr<const chunk> source;         // r_load_k_s / r_load_k_v index its constants
        const void* home = nullptr;                  // the backend that translated it: a parallel worker runs no other's, whose rows another thread may fill
        const reg_chunk* general = nullptr;          // a watching or an observed form's: the body's general one, which chunk::reg_forms keeps beside it
        std::shared_ptr<reg_observation> watched;    // a watching form's notes
        uint8_t leaves = 0;                          // an observed form's: activations a value of another kind made leave it
        uint8_t watches = 0;                         // a general form's: the times it was watched, and its loops' polls since the last one
        uint32_t polls = 0;
        uint32_t general_words = 0;                  // its words that take values of no proven kind, counted at the first of those polls
        bool observed() const noexcept { return general && !watched; }
        std::vector<reg_slot_kind> slot_kinds;       // per register
        std::vector<uint8_t> plain_slots;            // the locals its words take for the value itself: every other is read through the cell it may hold
        std::vector<uint8_t> observed_slots;         // an observed form's vars it holds raw: under their kinds' own stamps, each behind a test of the form's own
        uint8_t slot_storage(uint8_t slot) const noexcept {   // the storage kind a raw slot holds
            return static_cast<uint8_t>(slot_kinds[slot] == reg_slot_kind::scalar_int ? script_value::TYPEID_INT : slot_kinds[slot] == reg_slot_kind::scalar_float ? script_value::TYPEID_FLOAT : script_value::TYPEID_BOOL);
        }
        std::vector<uint8_t> managed_slots;          // the registers that may own a value where the body returns, highest first
        uint32_t far_slots = 0;                      // the frame's first slots where it has more than an operand names: only FAR_GET, FAR_PUT and the source's own ops reach them
        uint32_t frame_slots = 0;                    // the slots that are registers, the frame's last: with far_slots the source's local_count
        uint32_t operand_base = 0;                   // frame_slots + the loop constants: position 0's register
        uint32_t operand_depth = 0;                  // the source's deepest operand stack
        uint32_t frame_size = 0;                     // operand_base + operand_depth
        uint32_t held_base = 0;                      // the registers above the operand positions that keep a loop's containers (HELD_INDEX), each the address of a cell
        std::vector<reg_insn> held_from;             // the fetch each of them stands for, by its register
        std::vector<std::pair<uint32_t, reg_insn>> held_words;   // the fetch a HELD_INDEX was, by its pc: the word again where nothing can be kept (reg_unhold)
        uint32_t param_count = 0;
        uint32_t stack_escapes = 0;                  // ext_stack_op words
        std::vector<reg_call_site> call_sites;
        std::vector<reg_call_runtime> call_runtime;  // parallel to call_sites (same indices)
        std::vector<reg_place_arg> place_args;       // by site (reg_call_site::place_args), in argument order
        std::vector<reg_ctor_site> ctor_sites;
        std::vector<reg_ctor_runtime> ctor_runtime;  // parallel to ctor_sites (same indices)
        std::vector<reg_ic_site> ic_sites;
        std::vector<reg_ic_runtime> ic_runtime;      // parallel to ic_sites (same indices)
        std::vector<std::shared_ptr<const script_map::spelled_key>> spelled_keys;   // the text keys its paths spell (k_text_key), each its own text: a leaf's rows run on when its body has new constants
        std::vector<reg_name_row> name_rows;
        mutable std::vector<reg_landing> landings = std::vector<reg_landing>(1);   // the first: every declaration's past the 255th, which keeps no word
        std::vector<reg_switch_table> switch_tables;   // per source table (same index): each case body's and the no-match's offset from SWITCH_I's next word
        std::vector<reg_builtin_site> builtin_sites;
        std::vector<reg_builtin_runtime> builtin_runtime; // parallel to builtin_sites (same indices)
        std::vector<reg_extended_op> extended_ops;
        // A form that took the numbers of consts (chunk::held_reads): by word, ascending, where the source's code can take the activation over, its operands all
        // at their positions there (reg_op::r_const_moved)
        struct beginning { uint32_t word = 0; uint32_t ip = 0; uint32_t depth = 0; };
        std::vector<beginning> beginnings;
        std::vector<reg_kind_exit> kind_exits;       // by pc, ascending; the exits follow the body's last word, and nothing else reaches them
        uint32_t body_words = 0;                     // the words ahead of the exits
        std::vector<reg_inline_site> inline_sites;   // register-inlined leaf call sites
        std::vector<reg_inlined_new> inlined_news;
        std::vector<type_info_ptr> array_types;      // what r_inlined_array words ask for: an array's exact type, null for an untyped one's
        std::vector<uint32_t> inline_callee_ips;     // per-word callee source_ip for each [entry_pc, end_pc) slice
        std::vector<uint8_t> word_notes;             // per word: k_note_*
        std::vector<reg_copied_word> copied_words;   // per word where the body holds a copied one, else empty
        // a class changed or the callee was bound again: the site's entry is a jump to its slow twin from here on
        void retire_inline_site(reg_inline_site& s) noexcept;
        void leaf_left(reg_inline_site& s) noexcept;
        void leaf_kept(reg_inline_site& s) noexcept;         // the count ends: the entry is its own word again
        bool count_leaf_pass(reg_inline_site& s) noexcept;   // true: the site was given back
        // The direct call at row cs finds its callee itself, no probe ahead of its arguments, and what goes on at the source ip next stands among them
        bool finds_callee_at_call(size_t cs, uint32_t next) const noexcept {
            return !(call_sites[cs].flags & k_rcall_probed) && call_runtime[cs].probe_ip < next && next <= call_runtime[cs].call_ip;
        }
        const reg_inline_site* inline_site_at(uint32_t pc_idx) const noexcept {
            for (const reg_inline_site& s : inline_sites) {
                if (const uint32_t at = s.region_pc(pc_idx); at >= s.entry_pc && at < s.end_pc) { return &s; }
            }
            return nullptr;
        }
        // The leaf whose words a frame at pc_idx and source ip `ip` runs. They carry the call's own ip: a frame that called out rests at its
        // next word, which may open a leaf it has not entered
        const reg_inline_site* inlined_leaf_at(uint32_t pc_idx, size_t ip) const noexcept {
            const reg_inline_site* const s = inline_sites.empty() ? nullptr : inline_site_at(pc_idx);
            return s && s->callee_chunk && s->call_source_ip == ip ? s : nullptr;
        }
        // The callee's ip a leaf's word stands for; k_invalid_u32: it runs once the callee's frame is gone
        uint32_t inlined_ip(const reg_inline_site& s, uint32_t pc_idx) const noexcept {
            const size_t at = size_t{s.callee_ip_base} + (s.region_pc(pc_idx) - s.entry_pc);
            return at < inline_callee_ips.size() ? inline_callee_ips[at] : 0u;
        }
        // The frames of the leaf's word at pc_idx, the innermost first; their count
        static constexpr size_t k_leaf_levels = 2;
        static constexpr uint32_t k_step_failed = k_invalid_u32 - 1;   // a frame's reg_pc once a chained step raised: no leaf's word, which leaves its leaf ahead of what may raise
        size_t leaf_frames(const reg_inline_site& s, uint32_t pc_idx, reg_leaf_frame (&out)[k_leaf_levels]) const noexcept {
            pc_idx = s.region_pc(pc_idx);
            const uint32_t ip = inlined_ip(s, pc_idx);
            const size_t own = ip == k_invalid_u32 ? 0 : 1;
            for (const reg_nested_leaf& n : s.nested) {
                if (pc_idx < n.entry_pc || pc_idx >= n.end_pc) { continue; }
                if (own) { out[0] = { n.callee_chunk.get(), n.callee_decl.get(), ip }; }
                out[own] = { s.callee_chunk.get(), s.callee_decl.get(), n.call_ip };
                return own + 1;
            }
            if (own) { out[0] = { s.callee_chunk.get(), s.callee_decl.get(), ip }; }
            return own;
        }
        // leaf_frames of the leaf a frame at pc_idx and source ip `ip` runs (inlined_leaf_at), 0 for none
        size_t leaf_frames_at(uint32_t pc_idx, size_t ip, reg_leaf_frame (&out)[k_leaf_levels]) const noexcept {
            assert((pc_idx < code.size() || pc_idx == k_step_failed) && "a frame is asked where it stands before its word named it");
            const reg_inline_site* const leaf = inlined_leaf_at(pc_idx, ip);
            return leaf ? leaf_frames(*leaf, pc_idx, out) : 0;
        }
        static constexpr uint32_t k_leaf_chain = 8;
        uint32_t leaf_levels = 0;                    // the calls below this body's that its leaves stand for, those of a leaf's callee included; k_leaf_chain at most
        // per source ip, sized where a call predicted its result's kind: the register and kind (reg_call_site::ret_land's packing) of the call
        // the ip follows, 0 for none. A frame that takes its registers again at that ip holds the call's result there, and leaves them where
        // it is not of that kind. k_landing_value: what takes the result reads its value alone, so a reference landed there gives way to the value
        // it names (reg_lands_named_value)
        static constexpr uint16_t k_landing_value = 0x8000;
        std::vector<uint16_t> typed_landings;
        // Per-word bitmask: bit `pc` is 1 when an r_arr_get_v at `pc` feeds a call argument or non-place member read
        // (so creating a counted element place pays off; compound stores / assignments / decls leave the bit 0).
        std::vector<uint64_t> arr_place_bits;
        JAI_FORCEINLINE bool arr_wants_place(uint32_t pc_idx) const noexcept {
            const size_t w = pc_idx >> 6;
            return w < arr_place_bits.size() && ((arr_place_bits[w] >> (pc_idx & 63u)) & 1u) != 0;
        }
        // Per word, up to the last that has one: the argument an r_arr_get_v reads for a probed call (its call_sites row << 8 | its position + 1),
        // 0 for any other. A callee that takes it by value is given the element's value (vm_backend::reg_argument_by_value). k_element_receiver in the
        // position's place: the read is a method call's receiver, and no argument's code runs before the call (vm_backend::reg_receiver_object)
        std::vector<uint32_t> element_arguments;
        uint32_t element_argument(uint32_t pc_idx) const noexcept { return pc_idx < element_arguments.size() ? element_arguments[pc_idx] : 0u; }
#ifdef JAISCRIPT_REG_DEPTH_CHECK
        std::vector<uint8_t> slot_notes;             // per slot: why its LOAD is not a register read (reg_census_report's LOAD.slot split)
#endif
    };

    // A call enters the body's register form itself. One with far slots goes by the general push, which lays them below register 0 (vm_backend::attach_reg_frame)
    inline bool enters_in_registers(const chunk& body) noexcept { return body.reg_body && body.reg_body->far_slots == 0; }

} // namespace jai::vm

#endif // __JAISCRIPT_VM_REG_CHUNK_HPP__
