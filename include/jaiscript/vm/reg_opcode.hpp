#pragma once

#ifndef __JAISCRIPT_VM_REG_OPCODE_HPP__
#define __JAISCRIPT_VM_REG_OPCODE_HPP__

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <jaiscript/jaiscript_fwd.hpp>

namespace jai {
    class ast_node;
    class class_definition;
    class member_expr;
    class class_instance;
    class environment;
    class function_decl;
    class script_value;
    class type_info;
    struct script_defined_function;
}

namespace jai::vm {

    // =========================================================================
    // The 4-byte register instructions
    //
    // Encoding (little-endian uint32_t, 16 instructions per 64-byte cache line):
    //   ABC  : [ C:8 | B:8 | A:8 | op:8 ]
    //   ABx  : [    Bx:16  | A:8 | op:8 ]   (unsigned 0..65535)
    //   AsBx : [   sBx:16  | A:8 | op:8 ]   (signed -32768..32767)
    //   sJ   : [        sJ:24    | op:8 ]   (signed -8388608..8388607)
    //
    // Two-word, single-dispatch forms (8 bytes total, 1 dispatch):
    //   - Compare-and-branch (r_cmp_jmp_*): Word 0 = ABC(A, B, cmp_flags),
    //     Word 1 = int32_t rel (relative to pc AFTER fetching Word 1).
    //     Execution: const int32_t rel = static_cast<int32_t>(*pc++);
    //                if (cmp(...) != bool(C & k_cmp_when_false)) { if (back_edge) check_limits(); pc += rel; }
    //   - Generic binary / value-producing compare / element copy:
    //     Word 0 = ABC(dst, lhs, rhs), Word 1 = uint32_t aux (token/cond/reg).
    //
    // Register limit: 250 registers per function (indices 0..249). Functions
    // exceeding k_reg_limit fall back whole to the stack VM during transition.
    // =========================================================================

    inline constexpr uint8_t k_reg_limit = 250;
    inline constexpr uint8_t k_reg_none  = 0xFF;   // discard result / implicit `this`
    inline constexpr uint8_t k_reg_field = 0xFE;   // r_guard_class A: the receiver is a field of `this` (reg_inline_site::recv_field)
    // a frame's probe words (a direct call site's callee_reg names one): the callee a probe fixed while its arguments run. The word at index
    // k_reg_probe_words belongs to every probe that parks its callee as a pending entry: it reads 0 at each of their calls
    inline constexpr uint8_t k_reg_probe_words = 4;

    // Compare sub-codes in C[2:0] of r_cmp_jmp_* and Word 1 of r_cmp_val.
    enum class reg_cmp : uint8_t {
        lt = 0,
        le = 1,
        eq = 2,
        ne = 3,
        gt = 4,
        ge = 5,
    };

    // Flag bits in C of r_cmp_jmp_*
    inline constexpr uint8_t k_cmp_op_mask   = 0x07u;
    inline constexpr uint8_t k_cmp_when_false = 0x08u;  // branch when the compare fails: !(a < b) is not a >= b for a NaN or a class's operators
    inline constexpr uint8_t k_cmp_enum = 0x10u;        // r_cmp_jmp_ck: over an enum's number and an int8, not a char's byte
    inline constexpr uint8_t k_cmp_back_edge = 0x80u;   // run budget/memory check when branch is taken

    // Flag bits in C of r_mov_v
    inline constexpr uint8_t k_mov_steal     = 0x01u;   // move (relocate + null src) instead of copy
    inline constexpr uint8_t k_mov_keep      = 0x02u;   // the copy keeps a temporary: a reference is none
    // r_mov_s C: 0 the source is a proven scalar; else its low bits are the storage kind it must hold, under that kind's own stamp, and any other
    // value runs the word's source op (a store or a declaration) on the operand positions up to R[B], which is the top one
    inline constexpr uint8_t k_mov_kind      = 0x07u;
    inline constexpr uint8_t k_mov_any       = 0x08u;  // a var's stamp will do, and none
    inline constexpr uint8_t k_mov_exit      = 0x10u;  // any other value takes the word's exit
    inline constexpr uint8_t k_step_up       = 1u;   // r_this_step and r_step_v C
    inline constexpr uint8_t k_step_old      = 2u;
    inline constexpr uint8_t k_member_value_first = 1u;   // r_member_compound C: the right side stands under the object
    inline constexpr uint8_t k_member_old    = 2u;   // R[A] = the value before
    // r_to_int C beside 0, a float's truncation
    inline constexpr uint8_t k_int_floor     = 1u;   // of a float: its floor
    inline constexpr uint8_t k_int_sign      = 2u;   // of a float: -1, 0 or 1
    inline constexpr uint8_t k_int_abs       = 3u;   // of an int: its absolute value
    inline constexpr uint8_t k_math_f_of_int = 0xFFu;   // r_math_f C: the int R[B] to binary32 in one rounding
    // r_math_many Word 1, over the register of the third operand and those behind it (of two, the second's). k_many_quick: min, max, clamp or lerp over floats.
    // k_many_kept: min, max or clamp over ints and floats, each as its register says, whose answer is the operand it picks
    inline constexpr uint32_t k_many_fn_shift = 8u, k_many_floats = 0x10000u, k_many_quick = 0x20000u, k_many_kept = 0x40000u, k_many_count_shift = 20u;
    inline constexpr uint8_t k_scalar_count  = 0x0Fu;   // r_scalar_v B: the operand count, under the source op's family
    inline constexpr uint8_t k_scalar_math   = 0x00u;
    inline constexpr uint8_t k_scalar_cast   = 0x10u;
    inline constexpr uint8_t k_scalar_unary  = 0x20u;
    // r_arr_compound Word 1: the right side stands under the container (the source's order of the three positions); ++ / -- (the right side is 1)
    inline constexpr uint32_t k_arr_compound_value_first = 1u << 16;
    inline constexpr uint32_t k_arr_compound_step        = 1u << 17;
    // r_elem_put Word 1: the array written, a register or a field of `this`; int8 added to the index R[C]; what A names; the words done
    inline constexpr uint32_t k_put_offset_shift = 8;
    inline constexpr uint32_t k_put_words_shift  = 16;
    inline constexpr uint32_t k_put_words_mask   = 0x3Fu;
    inline constexpr uint32_t k_put_to_field     = 1u << 24;
    inline constexpr uint32_t k_put_element      = 1u << 25;   // R[A][R[B]], else the value R[A]
    inline constexpr uint32_t k_put_from_field   = 1u << 26;   // this_fields[A][R[B]]
    inline constexpr uint32_t k_put_to_name      = 1u << 22;   // the container is name_rows' variable
    inline constexpr uint32_t k_put_from_name    = 1u << 23;
    inline constexpr uint32_t k_put_to_held      = k_put_to_field | k_put_to_name;       // the container's cell is a HELD_INDEX register's
    inline constexpr uint32_t k_put_from_held    = k_put_from_field | k_put_from_name;
    inline constexpr uint32_t k_put_lets_go      = 1u << 27;   // A is an operand's position, let go after the store
    inline constexpr uint32_t k_put_misses_shift = 28;         // what it left to the words after it, 15 kept: the next retires the site (element_put_missed)

    // r_kill_regs C: a class value local (op_kill_slot's k_kill_value_local), whose object another holder may have to keep; an inlined body's
    inline constexpr uint8_t k_kill_regs_value_local = 1u;
    inline constexpr uint8_t k_kill_regs_inlined_local = 2u;

    // r_capture_arg B, above the kind: the argument names a place, which a reference parameter binds now; the callee is the one the probe word
    // at B's top bits holds
    inline constexpr uint8_t k_capture_kind_mask  = 0x03u;
    inline constexpr uint8_t k_capture_place      = 0x04u;
    inline constexpr uint8_t k_capture_probed     = 0x08u;
    inline constexpr uint8_t k_capture_word_shift = 4;
    // ... and with k_capture_place alone: what a call's receiver is behind its arguments (opcode.hpp's receiver_take_kept), of any kind or not (k_receiver_any)
    inline constexpr uint8_t k_capture_receiver = 0x10u, k_capture_receiver_any = 0x20u;

    // Compare-value operand kind in Word 1[15:8] of r_cmp_val
    inline constexpr uint8_t k_cmp_kind_int   = 0;
    inline constexpr uint8_t k_cmp_kind_float = 1;
    inline constexpr uint8_t k_cmp_kind_any   = 2;

    // Every float + - * whose value the next word takes: as the B or the C of a float + - * or /, or to round it to binary32
#define JAI_FLOAT_PAIRS_OF(X, FIRST) \
    X(FIRST, add, b) X(FIRST, add, c) X(FIRST, sub, b) X(FIRST, sub, c) X(FIRST, mul, b) X(FIRST, mul, c) X(FIRST, div, b) X(FIRST, div, c) X(FIRST, narrow, b)
#define JAI_FLOAT_PAIRS(X) JAI_FLOAT_PAIRS_OF(X, add) JAI_FLOAT_PAIRS_OF(X, sub) JAI_FLOAT_PAIRS_OF(X, mul)

    enum class reg_op : uint8_t {
        // --- Moves, constants & scope lifecycle (Stage 1) ---
        r_halt = 0,       // sentinel at end of chunk (never falls off)
        r_mov_s,          // ABC:  R[A] = R[B] (trivial scalar/null copy, 2 words); C: k_mov_* guards an unproven source
        r_mov_v,          // ABC:  R[A] = R[B] (general copy; C & k_mov_steal -> move & null R[B])
        r_load_i16,       // AsBx: R[A] = int64_t(sBx) (stamps int_hdr_)
        r_load_b,         // ABC:  R[A] = bool(B != 0) (stamps bool_hdr_)
        r_load_k_s,       // ABx:  R[A] = constants[Bx] (trivial scalar constant, 2 words)
        r_load_k_v,       // ABx:  R[A] = materialize(worker_constants()[Bx]) (string/array/fn/etc.)
        r_load_null,      // A:    R[A] = null (releases managed payload if any)
        r_kill_regs,      // ABC:  release managed regs in [A .. A+B-1] in reverse order (dtor order)
        r_value_leave,    // -:    a return's first word in a body with class-value locals: what another holder keeps of them counts as created now

        // --- Conversions & type boundaries (Stage 1) ---
        r_i2f,            // ABC:  R[A] = double(R[B].i) (stamps float_hdr_)
        r_to_int,         // ABC:  R[A] = the int C (k_int_*) makes of R[B], for 0 the float's truncation; where there is none it leaves the register form at the word,
        r_c2i,            // AB:   R[A] = the int of the byte of the char R[B], as it stands beside a number (detail/char_promotion.hpp). R[B] is predicted a char: any other value leaves the register form at the op that reads it
        r_to_bool,        // ABC:  R[A] = is_truthy(R[B]) (stamps bool_hdr_)

        // --- Proven-int arithmetic & bitwise (Stage 1; all checked via jai::ints::try_* per B3) ---
        r_add_ii,         // ABC:  R[A] = ints::try_add(R[B].i, R[C].i) (int_hdr_; wraps only under JAISCRIPT_WRAP_ON_OVERFLOW)
        r_sub_ii,         // ABC:  R[A] = ints::try_sub(R[B].i, R[C].i)
        r_mul_ii,         // ABC:  R[A] = ints::try_mul(R[B].i, R[C].i)
        r_div_ii,         // ABC:  R[A] = ints::try_div(R[B].i, R[C].i) (zero divisor: "Division by zero"; INT64_MIN / -1 overflows; detail::int_arith's rule)
        r_mod_ii,         // ABC:  R[A] = ints::mod(R[B].i, R[C].i) (zero divisor: "Modulo by zero"; a % -1 == 0)
        r_add_ik,         // ABC:  R[A] = ints::try_add(R[B].i, int8_t(C)) (covers i++, i-1, loop steps)
        r_add_ik_lt_ii,   // ABC:  R[A] += int8_t(C), then the r_cmp_jmp_ii behind it, a loop's `<` back edge over R[A], in the same dispatch
        r_add_ik_lt_ik,   // ABC:  the same over an r_cmp_jmp_ik
        r_neg_i,          // ABC:  R[A] = ints::try_neg(R[B].i)
        r_bit_and_ii,     // ABC:  R[A] = R[B].i & R[C].i (plain int operands only: an enum pair keeps its type, so enums run r_bin_vv)
        r_bit_or_ii,      // ABC:  R[A] = R[B].i | R[C].i
        r_bit_xor_ii,     // ABC:  R[A] = R[B].i ^ R[C].i
        r_shl_ii,         // ABC:  R[A] = R[B].i << R[C].i (amount outside 0..63: "Shift amount must be between 0 and 63", binary_handlers' rule)
        r_shr_ii,         // ABC:  R[A] = R[B].i >> R[C].i (same amount rule)
        r_not_b,          // ABC:  R[A] = !R[B].b (bool_hdr_)

        // --- Proven-float arithmetic (Stage 1) ---
        r_add_ff,         // ABC:  R[A] = R[B].f + R[C].f (float_hdr_)
        r_sub_ff,         // ABC:  R[A] = R[B].f - R[C].f
        r_mul_ff,         // ABC:  R[A] = R[B].f * R[C].f
        r_div_ff,         // ABC:  R[A] = R[B].f / R[C].f
        r_neg_f,          // ABC:  R[A] = -R[B].f
        r_narrow_f,       // ABC:  R[A] = R[B].f rounded to binary32

        // --- Generic / dynamic arithmetic & value compare (Stage 1) ---
        r_bin_vv,         // ABC + Word1(token|flags): R[A] = binary(R[B], R[C], token) (var/str/overloads)
        r_vector_vv,      // ABC + Word1(token): the same where the checker expects math values (binary_shape_math); BIN_VV for anything else it finds
        r_cmp_val,        // ABC + Word1(kind<<8 | reg_cmp): R[A] = bool(cmp(R[B], R[C]))

        // --- Control flow & compare-and-branch (Stage 1) ---
        r_jmp,            // sJ:   pc += sJ
        r_loop_jmp,       // sJ:   check_limits(); pc += sJ
        r_jtrue_b,        // AsBx: if (R[A].b) pc += sBx
        r_jfalse_b,       // AsBx: if (!R[A].b) pc += sBx
        r_jfalse_v,       // AsBx: if (!is_truthy(R[A])) pc += sBx
        r_jtrue_v,        // AsBx: if (is_truthy(R[A])) pc += sBx
        r_cmp_jmp_ii,     // ABC + Word1(rel): if (cmp_i(R[A].i, R[B].i, C) != when_false(C)) [limits] pc += rel
        r_cmp_jmp_ik,     // ABC + Word1(rel): if (cmp_i(R[A].i, int8_t(B), C)) [limits] pc += rel
        r_cmp_jmp_ff,     // ABC + Word1(rel): if (cmp_f(R[A].f, R[B].f, C)) [limits] pc += rel
        r_cmp_jmp_vv,     // ABC + Word1(rel): if (cmp_v(R[A], R[B], C)) [limits] pc += rel
        r_switch_i,       // ABx:  dense jump table / binary search on proven int R[A] via switch_tables[Bx]

        // --- Globals / names / captures (Stage 1 + Stage 2) ---
        r_get_name,       // ABx:  R[A] = read cached env/namespace cell name_rows[Bx] (S1)
        r_set_name,       // ABx:  the source's STORE, COMPOUND_STORE or INCDEC on a variable found by name, written in its cell name_rows[Bx]; R[A] = the value, then the result

        // --- Arrays, maps, strings & iteration (S1 basic + range-for + builtin, S3 deep) ---
        r_arr_get_v,      // ABC:  R[A] = index_read(R[B], R[C]) (all array kinds / map / string / vec / op[]) (S1)
        r_arr_set_v,      // ABC+aux: index_write(R[B], R[C]) = R[A], Word 1 = the value's position, where the assignment's own value lands (S1)
        r_elem_put,       // ABC + Word1(k_put_*): ahead of a statement's a[i] = v or a[i] = b[j], the whole statement where the arrays are kept: no handle copied, no element's view or value landed. R[A] = v, or the array b with its index R[B]; R[C] = i (k_reg_none: 0). Anything it does not do is the words after it, untouched (S1)
        r_arr_compound,   // ABC+aux: R[B][R[C]] op= R[A] over an int or a float buffer or a map's int or float, + - * computed where the element lives. Word 1 = the first operand's position, where the result lands | kind << 8 | k_arr_compound_*; anything else is the source's INDEX_COMPOUND_FUSED on the positions (S1)


        // --- Members, fields & objects (S1 basic + bridged construct, S2 fast construct, S3 elem-field) ---
        // A method's bare field at its compiled slot, read from the frame's receiver while its layout holds; any other receiver, kind or
        // value runs the word's source op. R[A] is the position the source op reads its value from and leaves its result at
        r_iter_step,      // A:    range-for step ahead of its r_jfalse_v on R[A]: a string's next char, an armed array cursor's next element; else the verdict lands in R[A] (S1)
        r_decl_v,         // ABC:  declare managed local R[B] = R[A], a value its declared type holds as it is (C: its row, reg_chunk::landings); after r_arr_get_v, a copy of an inline element (S1)
        r_this_get_v,     // ABx:  R[A] = this_fields[Bx] (S1)
        r_this_set_v,     // ABx:  this_fields[Bx] = R[A], a plain scalar over its own kind (S1)
        r_this_step,      // ABC:  ++ / -- on this_fields[B], an int (C & k_step_up, k_step_old: R[A] = the value before) (S1)
        r_this_compound,  // ABC:  this_fields[B] op= R[A], C = compound_plus / minus / star over int or float, plus over text; R[A] = the result (S1)
        r_slot_compound,  // ABC:  R[B] op= R[A], the same on a plain local (S1)
        r_field_get_ic,   // ABx:  R[A] = get_field(R[ic.obj_reg], ic_sites[Bx]) (handles OBJECT inline + REFERENCE deref; epoch+cd guard) (S1)
        r_field_path,     // ABx:  R[A] = a.b[i].c over R[ic.obj_reg], ic_sites[Bx] its first link's row and the rows after it the links that follow (k_ic_more): each field, element, map entry and vector component read where its object, array or vector keeps it, the last one's value landed as FIELD_GET_IC lands it; anything else is the source's own instructions, one after another (S1)
        r_vec_words,      // ABx:  the components of the vector FIELD_PATH's rows ic_sites[Bx] lead to (one whose node_index is k_invalid_u32: their root is it), or the one of them, into the slots scalar_kinds names (k_words_*). One of another kind stands in R[A] and leaves the register form at the source's VEC_WORDS
        r_vec_put,        // ABx + Word1(rel): a statement's `a.b[i] = math::vec3(x, y, z);` whole, of numbers in the registers scalar_kinds names in ic_sites[Bx] (the first in the low byte): the vector of the kind expected_scalar_typeid names (k_put_opaque: a color of three numbers) that FIELD_PATH's rows lead to, as VEC_WORDS finds it, takes them where it lives, each rounded once, then pc += rel, past the statement. Anything else is the constructor's and the statement's own words, which follow
        r_field_path_set, // ABx + Word1(rel): a statement's `a.b[i].c = R[A];` or `op= R[A];` whole, ic_sites[Bx] its first link's row as FIELD_PATH's are: the store made where the last link's field, element, map entry or component lives, then pc += rel, past the statement. Anything else is the statement's own words, which follow (S1)

        // --- Calls, C++17 probe/capture/place (B2), references & returns (S1 iterative -> S2 fast windows) ---
        r_probe_callee,   // ABx:  resolve callee (fn / method on recv_reg / ctor class) BEFORE args evaluate -> R[A] (B2, B5, S1)
        r_call_direct,    // ABx:  call call_sites[Bx], args in R[A..A+argc-1], result -> R[site.ret_dst] (S1 iterative reg/trampoline, S2 fast window)
        r_call_method,    // ABx:  method call call_sites[Bx], args in R[A..A+argc-1], recv = R[site.recv_reg] or `this` (S1 iterative, S2 fast window)
        r_call_builtin,   // ABx:  builtin_sites[Bx] on recv R[site.recv_reg], args R[A..A+argc-1] -> R[site.ret_dst] (S1: pop/back/empty/clear/resize/insert/remove/reverse/substr/etc.)
        r_ret_s,          // A:    return trivial scalar R[A] (S1)
        r_ret_v,          // A:    return general/managed R[A] (steals/converts per frame.return_conv_class) (S1)
        r_ret_void,       // -:    void return (S1)
        r_yield,          // A:    a coroutine's yield at operand depth A: the frame parks in its stack form (S1)
        r_deref_v,        // ABC:  R[A] = the slot R[B]'s LOAD: a copy, or what a reference (a cell's, a place's, a holder's) names (S1)
        r_this_index,     // ABC:  THIS_GET_V R[A] = this_fields[B], and the ARR_GET_V R[A] = R[A][R[C]] after it: over a field that holds an array, the element read where the field keeps it and both words done (S1)
        r_deref_index,    // ABC:  DEREF_V R[A] = *R[B], and the ARR_GET_V R[A] = R[A][R[C]] after it: over an array or a string the slot holds or a reference in it names where it is kept, the same (S1)
        r_this_index_t,   // ABC:  THIS_INDEX whose index is a field too: the THIS_GET_V after it (this_fields[C] into its register) done here when the field holds a plain int, then the ARR_GET_V (S1)
        r_recv,           // ABC:  the THIS_GET_V (C & k_recv_field: this_fields[B]) or DEREF_V (*R[B]) into R[A], and the CALL_BUILTIN after it whose receiver R[A] is: the builtin reads the receiver where it lives (S1)
        r_size,           // ABC:  R[A] = size() or empty() of the container C names (k_size_*) by B, read where it lives, over the words behind it (reg_size_words) that fetch it and call its method: whatever this one does not answer, they do (S1)
        r_add_vv,         // ABC:  R[A] = R[B] + R[C] over values of no proven kind: two plain ints or two plain floats here, anything else BIN_VV's general form with the source's operator (S1)
        r_sub_vv,         // ABC:  R[A] = R[B] - R[C], the same
        r_mul_vv,         // ABC:  R[A] = R[B] * R[C], the same
        r_div_vv,         // ABC:  R[A] = R[B] / R[C], the same
        r_add_vk,         // ABC:  R[A] = R[B] + int8(C), a small literal: a plain int or float here, anything else the general form over the literal written to R[A + 1] (S1)
        r_sub_vk,         // ABC:  R[A] = R[B] - int8(C), the same
        r_field_init,     // ABx:  the constructor prologue's FIELD_INIT of field_inits[Bx] from R[A] (moved out of a position, copied from a slot) (S1)
        r_store_v,        // ABC:  a plain local R[A] takes R[B], a scalar under the header the local holds, as its payload; anything else is the source's STORE on the positions. C = 1: no result (S1)
        r_ref_store,      // ABC:  R[B] through the reference local R[A] (a T& parameter, an auto& declaration), C = 0, or C = 1 + a compound's kind, its operator's result there (past * on any local): written where the value lives, R[B] = the result, a statement's pop after it done; anything else is the source's STORE or COMPOUND_STORE (S1)
        r_member_compound, // ABC: o.f op= v over R[A..A+2] (object, current, right; C & k_member_value_first: right, object, current), B = the compound kind: a plain int or float field its store row names computes where it lives, anything else is the source's MEMBER_COMPOUND. R[A] = the result (S1)
        r_construct,      // ABx:  construct via ctor_sites[Bx], args R[A..A+argc-1] -> R[site.ret_dst] (S1/S2: enum default, frameless, aggregate, reg ctor)
        r_call_val,       // ABx:  indirect call via R[site.recv_reg] (callable), args R[A..A+argc-1] -> R[site.ret_dst] (S1/S2: script fn/closure direct in-loop)
        r_capture_arg,    // ABC:  capture R[A] (B = capture kind | k_capture_*, C = operand depth): nothing where the value may share no storage, or where the probed function takes a handle, a null or a scalar by value; else stack op_capture_arg (B2, S1)
        r_place_arg,      // ABx:  R[A] = the place over the plain local place_args[Bx] names, or the reference its variable shares, the argument a T& parameter took there at the call's last bind; any other local gives the site its loads back
        r_closure,        // ABx:  R[A] = closure over closure_protos[Bx] (init-free closure fast path)

        // A read whose word names the plain int, float or bool the checker predicts lands that kind's canonical word or leaves the register form:
        // any other value is the source op's, left at the read's own operand position, and the activation goes on in the general form at the
        // instruction after it (reg_chunk::kind_exits, ext_deopt). The typed ops after such a read test nothing
        r_cmp_jmp_ck,     // ABC + Word1(rel): if (cmp_i(byte of the char R[A], uint8(B), C) != when_false(C)) [limits] pc += rel; k_cmp_enum: the number of the enum's value R[A], int8(B). R[A] is predicted one: any other value leaves the register form at the compare
        r_cmp_jmp_null,   // ABC + Word1(rel): if ((R[A] == null) under C, == or !=, != when_false(C)) [limits] pc += rel. R[B] is the null's own operand position, which the general compare reads it from
        r_load_k_eq,      // ABx:  LOAD_K_V R[A] = constants[Bx], a text, and the == or != after it (CMP_JMP_VV or CMP_VAL) whose right side it is: over a string or a char in the left side's register the bytes are compared there and both words are done; anything else is LOAD_K_V (S1)
        r_arr_get_si,     // ABC:  R[A] = R[B][R[C]], an element predicted a plain int: read from an int buffer, and always the element itself (never its reference)
        r_arr_get_sf,     // ABC:  the same, a float from a float buffer
        r_this_index_s,   // ABC:  THIS_INDEX ahead of an ARR_GET_SI or ARR_GET_SF
        r_name_index,     // ABx:  the GET_NAME of R[A] = name_rows[Bx], read where the variable lives by the ARR_GET_V after it, as THIS_INDEX a field
        r_name_index_s,   // ABx:  NAME_INDEX ahead of an ARR_GET_SI or ARR_GET_SF
        r_deref_index_s,  // ABC:  DEREF_INDEX ahead of an ARR_GET_SI or ARR_GET_SF
        r_held_index,     // ABC:  a THIS_INDEX, DEREF_INDEX or NAME_INDEX in a loop that keeps what it finds: the container's cell from R[B], found again where a slow path let it go
        r_held_index_s,   // ABC:  the same ahead of an ARR_GET_SI or ARR_GET_SF
        r_loop_enter,     // -:    the entry of a loop that keeps containers: its held registers name nothing yet
        r_field_set_s,    // A:    R[A + 1].f = R[A], an int, float or bool over the field's own kind and stamp through the SET_MEMBER's store row; anything else is the source op. R[A] = the value. An object in hand that nothing else holds (a call's result may be a class value no storage holds) is the source op's
        r_this_get_k,     // ABC:  R[A] = this_fields[B], a field predicted of storage kind C (int, float or bool): its two words where it holds that kind's canonical word
        r_deref_k,        // ABC:  DEREF_V R[A] = *R[B] whose value is predicted of storage kind C (int, float or bool), as THIS_GET_K reads a field's
        r_mov_t,          // ABC:  R[A] = R[B], a proven scalar into a slot that may still hold a value to release (a compiler temp)
        r_deref_top,      // ABC:  DEREF_TOP over R[A], C its mode: nothing where R[A] is no reference (C = 1: where it copies as its two words); anything else is the source op

        // A math:: call over plain numbers. The typed words read operands of a proven kind and test nothing, and their result's kind is the one the
        // kernel's rule gives those operands (detail/math_intrinsics.hpp)
        r_this_ref,       // ABC:  R[A] = the reference a T& return makes of this_fields[B] (REF_RETURN_BIND of a field, GET_MEMBER of this.field)
        r_math_f,         // ABC:  R[A] = the float row C (detail::float_unary_row; f32_ is NARROW_F's) of the float R[B]
        r_math_many,      // ABC + Word1(D | k_many_*): R[A] = the row over two to five numbers (detail::math_scalar_pair, math_scalar_many) of R[B], R[C], R[D] and what stands behind R[D], all ints, all floats or each as it is (k_many_kept)
        r_vec_make,       // ABC + Word1(four registers, the first in the low byte): R[A] = the math value of storage kind B out of the C numbers the word names, each int or float rounded once; an ivec component outside int32 leaves the register form at the word
        r_step_v,         // ABC:  ++ / -- on the slot R[B] where it holds a plain int or a float, stepped under the stamp it has (C & k_step_up, k_step_old: R[A] = the value before); anything else is the source op
        r_dyn_cast,       // ABx:  R[A] = dynamic_cast<T>(R[A]), the cast expression the source's nodes[Bx]: over an object of a script class its handle under T's type or T's null; anything else is the general cast
        r_scalar_v,       // ABC:  R[A] = the source op over its operands at R[A..] (B: k_scalar_* and their count; C: a math:: call's math_fn, a cast's target kind, a unary operator's token): where they are plain scalars its kernel's answer, anything else the source op
        r_guard_class,    // ABx + Word1(rel): guard inlined method/sibling site inline_sites[Bx]: the class of its receiver (`this` for A = k_reg_none, this_fields[recv_field] for k_reg_field, else R[A]) is expected_cd, or one below it that reg_guard_subclass took; sets inline_inst; any other jumps to pc + 2 + rel (the slow twin)
        r_inlined_field,  // ABC:  read field slot B from inline_inst (C>>4 == 0) or inline_arg0/1 (C>>4 == 1/2): low nibble 1/2/4/5 = TYPEID scalar -> R[A]; 14 (k_ifield_arr_index) -> elem_cont + L_arr_get_s; 15 and 13 (k_ifield_size, k_ifield_empty) -> R[A]; miss -> L_guard_failed -> twin_pc
        r_inlined_arg,    // ABC + Word1(inline_idx): bind read-only const T& inline arg slot (C&1: 0/1) from local R[A] (form 0), inline_inst.field(B)[R[A]] (form 1), R[B][R[A]] (form 2) or this_fields[B] (form 3) verifying inline_sites[inline_idx].arg_cd/arg_min_slots; miss -> twin_pc
        r_inlined_set,    // ABC:  inline_inst.field(B) = R[A], a scalar of the kind the field holds; miss -> twin_pc. Stands only where nothing before it in the leaf had an effect, or where the field is known to hold the kind
        r_inlined_name,   // ABx:  R[A] = the program variable name_rows[Bx] names, a scalar of the row's kind (reg_inlined_name finds its cell again once the environment's epoch moved); miss -> twin_pc
        r_inlined_new,    // ABx:  R[A] = `T(R[A], R[A + 1], ...)` as inlined_news[Bx] holds the construction: a new object whose plain scalar fields take the arguments, with no frame; a name, a depth or a memory cap that no longer lets it -> twin_pc
        r_inlined_array,  // ABx + Word1(k_array_* | array_types row): R[A] = the cell an array lives in that an inlined leaf names, for the leaf's words to read as a HELD_INDEX register; none, or an array of another type or storage -> twin_pc
        r_inlined_elem,   // ABC + Word1(k_elem_*): what an inlined leaf does with an element of an array in the register an INLINED_ARRAY filled. An index past the end raises here; anything else it does not do, before it touched a thing -> twin_pc
        r_guard_kind,     // ABC:  an inlined call's argument R[A], captured behind its read (a place where the callee takes a reference) or of no known kind, or the first value of an auto of the callee's, holds the scalar of storage kind B, or a value as a k_guard_* takes it, and R[C] takes it; anything else -> twin_pc
        r_guard_probe,    // A:    an inlined direct call behind arguments its probe came before: the frame's probe word A holds the callee the probe fixed, which this leaf is while its site stands; 0 (the probe left a pending entry) -> twin_pc
        r_guard_ref,      // ABC:  a copied leaf's T& parameter B may name what its argument does. C, the storage kind the declared types give the argument, 0 where none do: R[A] holds one, the caller's own local or a temporary; else its bind answers (vm_backend::reg_leaf_reference), which makes the argument at R[A] the parameter under k_ref_placed
                          //       and reads a handle's object through the handle under k_ref_members, where the leaf asks the name for nothing but members
        r_leaf_exit,      // -:    a copied leaf's word that is left to the callee: the frame its call would have made goes on in the callee's own code at the word this one stands for (vm_backend::reg_leaf_exit)
        r_leaf_base,      // AB:   a copied leaf that holds managed values begins or ends: the frame's operands start at R[A] (frame::operand_base). B: a method's ends, and the frame's own `this` is back from R[B], R[B + 1]
        r_leaf_count,     // Bx:   a pass of copied leaf Bx while its passes are counted (reg_chunk::count_leaf_pass): its entry goes by here, and on behind the words it begins with, which stand here again

        // A frame of more slots than an operand names (reg_chunk::far_slots): the ones below register 0
        r_far_get,        // ABC + Word1(k_far_*): R[A] = the slot that far below register 0, as its LOAD reads it. B: the storage kind its declaration gives it, 0 for none:
                          //       a slot that shares its value leaves the register form at the word. C: with every operand at its position, so by no row of kind_exits
        r_far_put,        // ABC + Word1(k_far_*): the slot that far below register 0 = R[A], a value of the kind B its declaration gives it; else the same

        // --- Cold semantic escape (Stage 1) ---
        r_extended,       // ABx:  exec_reg_extended(frame, chunk.extended_ops[Bx]) (out-of-line)
        r_const_moved,    // -:    in place of a word an instruction begins at (reg_chunk::beginnings), once a const the form took the number of holds another: the activation goes
                          //       on in the source's code there. A, B and C stay that word's own, whose work a frame may stand in

        // ABC:  R[A] = R[B].f + - or * R[C].f, then the float word behind it, which takes R[A] as its B or its C, in the same dispatch
#define JAI_PAIR_OP(FIRST, SECOND, AT) r_##FIRST##_##SECOND##_##AT,
        JAI_FLOAT_PAIRS(JAI_PAIR_OP)
#undef JAI_PAIR_OP
        r_op_count
    };

    static_assert(static_cast<size_t>(reg_op::r_op_count) <= 255, "reg_op must fit in uint8_t");

    // Word1 of r_far_get and r_far_put: how far below register 0 the slot stands, and the operands at their positions where the word runs
    inline constexpr uint32_t k_far_distance = 0xFFFFFFu, k_far_depth_shift = 24;

    // The words with a function of their own (typed_words, reg_loop.cpp), each of which jumps straight to the next word's: X(NAME) does its work and steps, Y(NAME) moves pc itself
#define JAI_CHAINED_WORDS(X, Y) \
    X(mov_s) X(load_i16) X(load_b) X(load_k_s) X(i2f) X(to_int) X(not_b) \
    X(add_ii) X(sub_ii) X(mul_ii) X(div_ii) X(mod_ii) X(add_ik) X(neg_i) X(bit_and_ii) X(bit_or_ii) X(bit_xor_ii) X(shl_ii) X(shr_ii) \
    X(add_ff) X(sub_ff) X(mul_ff) X(div_ff) X(neg_f) X(narrow_f) X(math_f) X(math_many) X(arr_get_si) X(arr_get_sf) \
    Y(jmp) Y(loop_jmp) Y(jtrue_b) Y(jfalse_b) Y(cmp_jmp_ii) Y(cmp_jmp_ik) Y(cmp_jmp_ff) Y(add_ik_lt_ii) Y(add_ik_lt_ik) Y(arr_get_v) Y(deref_index_s) Y(held_index) Y(held_index_s) Y(get_name) Y(this_get_k) Y(deref_k) Y(size) Y(deref_index) Y(place_arg) \
    Y(mov_v) Y(mov_t) Y(load_null) Y(kill_regs) Y(load_k_v) Y(load_k_eq) Y(c2i) Y(to_bool) Y(jtrue_v) Y(jfalse_v) Y(cmp_jmp_ck) Y(cmp_jmp_vv) Y(cmp_jmp_null) Y(cmp_val) Y(deref_top) \
    Y(this_get_v) Y(this_set_v) Y(this_index) Y(store_v) Y(decl_v) Y(extended) Y(arr_compound) Y(field_set_s) Y(field_get_ic) Y(field_path) Y(field_path_set) Y(arr_set_v) \
    Y(set_name) Y(step_v) Y(ref_store) Y(recv) Y(call_builtin) Y(call_direct) Y(call_method) Y(probe_callee) Y(switch_i) Y(loop_enter) Y(ret_s) Y(ret_v) Y(ret_void) Y(halt) \
    Y(guard_class) Y(guard_kind) Y(guard_ref) Y(guard_probe) Y(leaf_base) Y(capture_arg) Y(inlined_field) \
    Y(iter_step) Y(far_get) Y(far_put) Y(deref_v) Y(this_step) Y(this_compound) Y(slot_compound) Y(value_leave) Y(elem_put) Y(add_vv) Y(sub_vv) Y(mul_vv) Y(div_vv) Y(add_vk) Y(sub_vk) Y(bin_vv) Y(call_val)

    // The op of a pair's first word by itself; any other op as it is
    constexpr reg_op reg_op_alone(reg_op op) noexcept {
        switch (op) {
#define JAI_CASE(FIRST, SECOND, AT) case reg_op::r_##FIRST##_##SECOND##_##AT: return reg_op::r_##FIRST##_ff;
        JAI_FLOAT_PAIRS(JAI_CASE)
#undef JAI_CASE
        default:
            return op;
        }
    }

    // The ops whose second word is an operand: whatever walks a chunk's words steps over it
    constexpr bool reg_op_two_words(reg_op op) noexcept {
        switch (op) {
        case reg_op::r_bin_vv: case reg_op::r_vector_vv: case reg_op::r_cmp_val: case reg_op::r_cmp_jmp_ii: case reg_op::r_cmp_jmp_ik: case reg_op::r_cmp_jmp_ff:
        case reg_op::r_cmp_jmp_vv: case reg_op::r_arr_set_v: case reg_op::r_elem_put: case reg_op::r_field_path_set: case reg_op::r_vec_put:
        case reg_op::r_cmp_jmp_ck: case reg_op::r_cmp_jmp_null: case reg_op::r_math_many: case reg_op::r_vec_make: case reg_op::r_arr_compound: case reg_op::r_guard_class: case reg_op::r_inlined_arg:
        case reg_op::r_inlined_array: case reg_op::r_inlined_elem: case reg_op::r_far_get: case reg_op::r_far_put:
            return true;
        default:
            return false;
        }
    }

    // r_inlined_field mode C encoding: low nibble = TYPEID_INT(1)/FLOAT(2)/CHAR(4)/BOOL(5) or k_ifield_*; high nibble = source (0=this, 1=arg0, 2=arg1)
    inline constexpr uint8_t k_ifield_arr_index = 14;
    inline constexpr uint8_t k_ifield_size      = 15;   // R[A] = the field's size()
    inline constexpr uint8_t k_ifield_empty     = 13;   // R[A] = the field's empty()

    // r_guard_ref C
    inline constexpr uint8_t k_ref_placed = 0x80, k_ref_members = 0x40, k_ref_kind = 0x3F;

    // r_vec_make C: how many numbers, and what is known of them: each a float, or a vector's own component, which nothing rounds
    inline constexpr uint32_t k_make_count = 0x0F;
    inline constexpr uint8_t k_make_floats = 0x40, k_make_own = 0x80;

    // r_recv C
    inline constexpr uint8_t k_recv_field = 1;

    // r_size C: where the container is, and what is asked of it. From k_size_reference on a fetch stands before the CALL_BUILTIN
    inline constexpr uint8_t k_size_position  = 0;   // R[A] itself, let go once it has answered
    inline constexpr uint8_t k_size_slot      = 1;   // R[B]
    inline constexpr uint8_t k_size_reference = 2;   // R[B], or what a reference in it names
    inline constexpr uint8_t k_size_field     = 3;   // this_fields[B]
    inline constexpr uint8_t k_size_name      = 4;   // the variable of the GET_NAME behind the word
    inline constexpr uint8_t k_size_from      = 7;
    inline constexpr uint8_t k_size_empty     = 8;   // empty()

    // r_inlined_arg mode C encoding: bit 0 = arg slot (0/1); bits 1..2 = source form
    inline constexpr uint8_t k_iarg_local       = 0 << 1;
    inline constexpr uint8_t k_iarg_this_elem   = 1 << 1;
    inline constexpr uint8_t k_iarg_local_elem  = 2 << 1;
    inline constexpr uint8_t k_iarg_this_field  = 3 << 1;

    // r_inlined_array Word 1, above the type's row: what Bx names, and the storage the elements are in (k_elements_*)
    inline constexpr uint32_t k_array_reg        = 0u << 16;   // R[Bx], or what it names
    inline constexpr uint32_t k_array_own_field  = 1u << 16;   // this_fields[Bx]
    inline constexpr uint32_t k_array_leaf_field = 2u << 16;   // inline_inst.field(Bx)
    inline constexpr uint32_t k_array_name       = 3u << 16;   // name_rows[Bx]
    inline constexpr uint32_t k_array_from       = 3u << 16;
    inline constexpr uint32_t k_array_kind_shift = 18;
    // The storage a leaf takes an array's elements by, as its type declares them: a script_array::kind_t (hetero an untyped array's, obj that of class
    // values kept inline), or one whose elements it does not touch, or a type that is no array
    inline constexpr uint8_t k_elements_called = 0xF, k_elements_none = 0xFF;

    // r_inlined_elem Word 1: the act in the top bits, the array's register in the low byte
    inline constexpr uint32_t k_elem_act_shift = 28;
    inline constexpr uint32_t k_elem_store     = 0;   // r_elem_put's own words, over k_put_to_held and k_put_from_held
    inline constexpr uint32_t k_elem_read      = 1;   // R[A] = the scalar at R[C]
    inline constexpr uint32_t k_elem_size      = 2;   // R[A] = size()
    inline constexpr uint32_t k_elem_empty     = 3;   // R[A] = empty()

    // 4-byte packed instruction word
    struct reg_insn {
        uint32_t raw = 0;

        static constexpr reg_insn abc(reg_op op, uint8_t a, uint8_t b = 0, uint8_t c = 0) noexcept {
            return { static_cast<uint32_t>(op)
                   | (static_cast<uint32_t>(a) << 8)
                   | (static_cast<uint32_t>(b) << 16)
                   | (static_cast<uint32_t>(c) << 24) };
        }
        static constexpr reg_insn abx(reg_op op, uint8_t a, uint16_t bx) noexcept {
            return { static_cast<uint32_t>(op)
                   | (static_cast<uint32_t>(a) << 8)
                   | (static_cast<uint32_t>(bx) << 16) };
        }
        static constexpr reg_insn asbx(reg_op op, uint8_t a, int16_t sbx) noexcept {
            return abx(op, a, static_cast<uint16_t>(sbx));
        }
        static constexpr reg_insn sj(reg_op op, int32_t offset) noexcept {
            return { static_cast<uint32_t>(op)
                   | ((static_cast<uint32_t>(offset) & 0x00FFFFFFu) << 8) };
        }
        static constexpr reg_insn word(uint32_t w) noexcept { return { w }; }
        static constexpr reg_insn rel(int32_t r) noexcept { return { static_cast<uint32_t>(r) }; }

        JAI_FORCEINLINE constexpr reg_op   op()  const noexcept { return static_cast<reg_op>(raw & 0xFFu); }
        JAI_FORCEINLINE constexpr uint8_t  a()   const noexcept { return static_cast<uint8_t>((raw >> 8) & 0xFFu); }
        JAI_FORCEINLINE constexpr uint8_t  b()   const noexcept { return static_cast<uint8_t>((raw >> 16) & 0xFFu); }
        JAI_FORCEINLINE constexpr uint8_t  c()   const noexcept { return static_cast<uint8_t>((raw >> 24) & 0xFFu); }
        JAI_FORCEINLINE constexpr uint16_t bx()  const noexcept { return static_cast<uint16_t>(raw >> 16); }
        JAI_FORCEINLINE constexpr int16_t  sbx() const noexcept { return static_cast<int16_t>(raw >> 16); }
        JAI_FORCEINLINE constexpr int32_t  off() const noexcept { return static_cast<int32_t>(raw) >> 8; }   // arithmetic sign-extend 24-bit
        JAI_FORCEINLINE constexpr int32_t  i32() const noexcept { return static_cast<int32_t>(raw); }
        // the word as it was compiled, ahead of being joined with the one behind it: what a copy into another body reads
        constexpr reg_insn alone() const noexcept { return { (raw & ~0xFFu) | static_cast<uint32_t>(reg_op_alone(op())) }; }
        // the declaration of `T& x = a[i]` right behind its element read, or of `T& x = f(i)` behind the read f returns: a() holds the name's slot under 0x80
        // (reg_rename_element)
        JAI_FORCEINLINE constexpr bool names_element() const noexcept { return (raw & 0x80FFu) == (static_cast<uint32_t>(reg_op::r_extended) | 0x8000u); }
    };

    static_assert(sizeof(reg_insn) == 4 && alignof(reg_insn) == 4, "reg_insn must be 4 bytes");

    // =========================================================================
    // Extended opcodes (dispatched out-of-line via r_extended ABx)
    // =========================================================================
    enum class reg_ext_op : uint16_t {
        ext_nop = 0,
        ext_try_push,           // register try_record (catch_pc, catch_reg, live_managed_mask)
        ext_try_pop,            // pop try_record on normal try-block exit
        ext_throw,              // throw R[r0]
        ext_rethrow,            // rethrow active exception
        ext_yield,              // coroutine yield R[r0] -> resume value in R[dst]
        ext_closure,            // create closure from closure_protos[payload] -> R[dst]
        ext_bind_captures,      // bind converted closure captures into R[r0..r0+aux-1]
        ext_array_lit,          // build array from R[r0..r0+aux-1] -> R[dst]
        ext_map_lit,            // build map from R[r0..r0+2*aux-1] -> R[dst]
        ext_destructure,        // destructure R[r0] via destructure_protos[payload]
        ext_format,             // template/format string from R[r0..r0+aux-1] -> R[dst]
        ext_cast,               // cast / as / is on R[r0] against types[payload] -> R[dst]
        ext_super_member,       // super:: access
        ext_from_this,          // shared_from_this / weak_from_this -> R[dst]
        ext_get_static,         // static class field read -> R[dst]
        ext_set_static,         // static class field write <- R[r0]
        ext_profile_marker,     // profile::section open/land via profile_markers[payload]
        ext_ref_field,          // reference_place to a class field -> R[dst]
        ext_decl_ref,           // local reference declaration / B2a repoint
        ext_null_guard,         // null-coalescing / safe-nav jump
        ext_stack_op,           // run the source's stack op at payload in place: its operands at their positions, depth aux
        ext_this,               // the frame's receiver -> R[dst] (op_this with no handle test)
        ext_deopt,              // a kind exit's last word: the activation leaves its register form at source ip payload, operand depth aux
        ext_iter_init,          // a range-for's ITER_INIT at source ip payload over the range in R[r0], which it takes
        ext_source_op,          // the source op at payload by its own work, no stack op around it: a range-for's ITER_POP, a step of a call's receiver (vm_backend::capture_receiver) with its top in R[r0], or a chunk loop's PARALLEL_ADVANCE or PARALLEL_ELEMENT on R[a]
        ext_iter_entry,         // a map binding's ITER_ENTRY at source ip payload: the half -> R[dst], or its declaration skipped where the step bound the name
        ext_name,               // the DECL_REF_IDENT or DECL_REF_PATH at payload, bound in place where nothing runs (a path's answer -> R[dst]), else as ext_stack_op runs it
        ext_unnamed,            // behind an element read a copied call returns, which did not name the caller's declaration itself: on at word payload, the call's own way
        ext_note,               // a watched body's: what R[dst] holds joins the kinds seen at row payload (aux 1: a subscript's container, whose elements a typed read may take)
    };

    struct reg_extended_op {
        reg_ext_op subop = reg_ext_op::ext_nop;
        uint8_t    dst   = k_reg_none;
        uint8_t    r0    = k_reg_none;
        uint8_t    r1    = k_reg_none;
        uint8_t    r2    = k_reg_none;
        uint16_t   aux   = 0;          // count, flags, or small immediate
        uint32_t   payload = 0;        // index into chunk side table (node, proto, type, marker)
    };

    // =========================================================================
    // Side-table rows referenced by ABx indices (cold-fetched only at sites)
    // =========================================================================
    struct reg_chunk;

    enum reg_call_flags : uint16_t {
        k_rcall_none          = 0,
        k_rcall_discard       = 1u << 0,   // statement position: ret_dst == k_reg_none
        k_rcall_tail          = 1u << 5,   // tail call
        k_rcall_probed        = 1u << 7,   // r_probe_callee already resolved callee into R[callee_reg] (B2)
        k_rcall_parks         = 1u << 9,   // no word of the frame is free for the probe: it leaves the pending entry
        k_rcall_overloads     = 1u << 10,  // the row's callee is an overload set: its arguments say which member it is (set with the row)
    };

    struct reg_call_site {
        uint64_t name_id     = 0;          // callee function/method symbol id (for errors & slow resolve)
        uint32_t node_index  = 0;          // AST call_expr index in chunk.nodes (exact errors/traces)
        uint8_t  argc        = 0;
        uint8_t  recv_reg    = k_reg_none; // r_call_method: receiver reg (k_reg_none = implicit `this`)
        uint8_t  callee_reg  = k_reg_none; // r_probe_callee / r_call_val: register holding probed callable (B2); a method's whose probe has no word: its receiver's local
        uint8_t  arg_base    = 0;          // r_call_val: first arg reg (for direct/method, ins.a() is arg_base)
        // the caller register receiving the return value (k_reg_none = discard) and, above it, the kind the checker predicts of that value
        // (a TYPEID_*, 0 = none): where the result lands, any other word leaves the register form (reg_chunk::typed_landings)
        uint16_t ret_land    = k_reg_none;
        uint16_t flags       = k_rcall_none;
        uint16_t placed_args = 0;          // bit k: argument k is a plain name loaded right ahead of the call, a row of reg_chunk::place_args
        // --- Runtime inline cache (never written by parallel workers; scrubbed on reload/sandbox) ---
        uint8_t  placings    = 0;          // how many more binds may find its arguments' words unfit to be PLACE_ARG, or no longer fit: at 0 they stay loads
        bool     placed      = false;      // they are PLACE_ARG
        uint64_t cached_epoch = 0;         // layout/env generation when cached_* was filled
        const class_definition* cached_cd = nullptr;   // r_call_method receiver class guard
        const reg_chunk* cached_reg       = nullptr;   // fast target when callee is a register function
        const script_defined_function* cached_fn = nullptr;
        const void* placed_for = nullptr;  // the callee's chunk::plan_table whose every T& parameter's argument is a PLACE_ARG (`placed`; null: an answer forgotten since)
        uint32_t place_args = 0;           // placed_args' first row, the others after it
        constexpr uint8_t ret_dst() const noexcept { return static_cast<uint8_t>(ret_land); }
        constexpr uint8_t ret_want() const noexcept { return static_cast<uint8_t>(ret_land >> 8); }
    };

    // Construction kind for r_construct (B5: Stage 1 trampoline bridge -> Stage 2 fast pooled + reg ctor)
    enum class reg_ctor_kind : uint8_t {
        value_ctor  = 0,   // T(args...)
        brace_init  = 1,   // T{args...}
        new_shared  = 2,   // new T(args...)
        make_shared = 3,   // make_shared<T>(args...)
        array_ctor  = 4,   // array<T>(n, v)
    };

    struct reg_ctor_site {
        uint32_t node_index      = 0;          // AST new_expr / call_expr / brace_init index (exact errors/traces)
        uint16_t type_index      = 0xFFFFu;    // index into chunk.types (target class/array type)
        uint8_t  argc            = 0;
        uint8_t  ret_dst         = k_reg_none;
        uint8_t  callee_reg      = k_reg_none; // probed ctor/class handle from r_probe_callee (B2, B5)
        reg_ctor_kind kind       = reg_ctor_kind::value_ctor;
        uint16_t flags           = k_rcall_none;
        uint32_t arg_meta_offset = 0;          // argument-source metadata (lvalue/symbol/capture stamps, B2/B5)
        // --- Runtime inline cache (Stage 2 fast path; scrubbed on reload/sandbox) ---
        uint64_t cached_epoch    = 0;
        const class_definition* cached_cd = nullptr;
        const reg_chunk* cached_ctor_reg  = nullptr;
    };

    // reg_ic_site::flags. k_ic_through: obj_reg is a window slot read as its LOAD reads it (the source instruction before the member read),
    // so the read looks through a reference the slot holds and no register takes the object
    inline constexpr uint16_t k_ic_through = 1;
    // a path's first row: a subscript whose key was computed into the position member_id names, which the word lets go of, and of the root's
    inline constexpr uint16_t k_ic_keyed = 1;
    // the rows of r_field_path and r_field_path_set: another link's row follows this one. The first row holds the path's object register and what
    // its value lands as; node_index is the link's row in the source chunk's member_ic
    inline constexpr uint16_t k_ic_more = 2;
    // a subscript link's row: its index is the value of the register member_id names, or (k_ic_index_const) the int member_id is or the text
    // key at it (k_text_key). It keeps no class: a map lends its entry, an untyped array its element, an array of class values the field the member row after it found for the element's class,
    // an array of vectors the component that row names; the last link's array, its element in whatever form the array keeps it
    inline constexpr uint16_t k_ic_index = 4;
    inline constexpr uint16_t k_ic_index_const = 8;
    // a path's first row: one of its rows never answers (a getter, a host member, an object with its own []), so the path is the source op's from
    // here on (the walk would only fail again)
    inline constexpr uint16_t k_ic_general = 16;
    // with k_ic_general on a read path's first row: the walk ends at this member's link, and the source's instructions read the ones behind it
    inline constexpr uint16_t k_ic_cut = 128;
    // r_field_path_set's first row: a root that no frame slot holds is the receiver, its field at slot root, or the program's name in
    // name_rows[root]. expected_scalar_typeid is the compound's kind, k_path_store for a plain store
    inline constexpr uint16_t k_ic_root_this = 32;
    inline constexpr uint16_t k_ic_root_field = 64;
    inline constexpr uint16_t k_ic_root_name = k_ic_root_this | k_ic_root_field;
    inline constexpr uint8_t k_path_store = 0xF;
    // the flags' upper byte there: how often the statement was left to its own words, k_ic_left_step a time and k_ic_left back for a store made. At
    // k_ic_left_most the place is k_ic_general: a store it never makes costs no more walks
    inline constexpr uint16_t k_ic_left = 0x100;
    inline constexpr uint16_t k_ic_written = (k_ic_left - 1) & ~(k_ic_general | k_ic_cut);   // what the translator wrote of a row's flags, the rest learned as it ran
    inline constexpr uint16_t k_ic_left_step = 4 * k_ic_left;
    inline constexpr uint16_t k_ic_left_most = 0xF000;
    // r_vec_words' first row, scalar_kinds: the first slot, the vector's storage kind, the first component and how many, and whether they are ints, a slot
    // holds managed values too, and there are links past the first or a root to let go
    inline constexpr uint32_t k_words_kind_shift = 8, k_words_first_shift = 16, k_words_count_shift = 20, k_words_integral = 1u << 24, k_words_managed = 1u << 25, k_words_walked = 1u << 26;
    // r_vec_put's first row, expected_scalar_typeid: the vector's storage kind, a color whose alpha is 1, and numbers that are floats each
    inline constexpr uint8_t k_put_kind = 0x3F, k_put_floats = 0x40, k_put_opaque = 0x80;
    // reg_ic_site::component, what a member's name is to a vector: x y z w (width height depth) from 0, r g b a from k_color_component, no component
    inline constexpr uint8_t k_color_component = 0x10, k_no_component = 0xFF;
    inline constexpr uint8_t k_text_key = 0xFE;        // a subscript link's: member_id is the address of the script_map::spelled_key its literal is

    struct reg_ic_site {
        uint64_t member_id   = 0;
        uint32_t node_index  = 0;
        uint8_t  obj_reg     = 0;          // object register (value register is ins.a())
        uint8_t  expected_scalar_typeid = 0; // non-zero: the read lands this kind's canonical word alone, and leaves the register form on any other value
        uint16_t flags       = 0;          // k_ic_*
        // --- Runtime inline cache (never written by parallel workers; scrubbed on reload/sandbox) ---
        uint64_t cached_epoch = 0;
        const class_definition* cached_cd = nullptr;
        uint32_t cached_slot = 0xFFFFFFFFu;
        uint32_t scalar_kinds = 0x8037u;   // the storage kinds the read lands as two words (reg_detail::k_scalar_kinds); none where expected_scalar_typeid names the one word it lands, an int's alone under k_kind_int_storage
        uint32_t root_ip = 0;              // a path's first row: the instruction that pushes its root, where obj_reg is a slot
        uint16_t root = 0;                 // and the receiver's field or the name row its root is, under k_ic_root_field and k_ic_root_name
        uint8_t  component = k_no_component;   // a member link's
        bool     place = false;            // a member the source op reads for its value and, once its body is outdated, for its place
        bool keyed() const noexcept { return (flags & (k_ic_index | k_ic_keyed)) == (k_ic_index | k_ic_keyed); }
    };

    // The cell a scope gave a name, kept by a word that will ask again (vm_backend::keep_cell). It stands while the scope has the serial it had.
    // An answer that rests on more keeps the serial's complement, which no scope has, and stands while each thing `rests` names does too: the
    // frame's member layout, the last change to a program scope or to any scope, the last definition (a qualified name's: a class's static)
    inline constexpr uint8_t k_rests_on_layout = 1, k_rests_on_program = 2, k_rests_on_every = 4, k_rests_on_definitions = 8;
    struct reg_kept_cell {
        script_value* cell = nullptr;
        uint64_t scope_serial = 0;         // environment::local_epoch, or its complement; 0: nothing is kept
        uint64_t rests_on = 0;             // vm_backend::rested_on, as it was
        uint8_t  rests = 0;
    };
    // What a name row holds: a field of this (type_index its slot), or the kept cell
    inline constexpr uint8_t k_name_field = 1, k_name_cell = 2;
    // The write a SET_NAME makes over a scalar in the word itself (its row's expected_scalar_typeid): =, += -= *= (k_write_compound + the compound's
    // kind), ++ and -- (k_write_step | incdec_flag_postfix, incdec_flag_increment); 0: every other operator, the write's helper
    inline constexpr uint8_t k_write_store = 1, k_write_compound = 2, k_write_step = 8;

    struct reg_name_row {
        uint64_t symbol_id   = 0;
        uint32_t node_index  = 0;
        uint8_t  flags       = 0;          // k_name_*, 0 = not armed
        uint8_t  expected_scalar_typeid = 0;
        uint16_t type_index  = 0xFFFFu;    // index into chunk.types if write requires conversion
        class_definition* statics = nullptr;   // a static method's: the class whose static fields stand ahead of the program's variables
        const member_expr* qualified = nullptr;   // C::n, ns::n: the name as written, symbol_id its spelling whole
        // --- Runtime cache (scrubbed on reload/sandbox; a parallel worker fills its own chunks') ---
        reg_kept_cell kept;

        void forget() noexcept {
            flags = 0;
            type_index = 0xFFFFu;
            kept = {};
        }
    };

    // A word that leaves the register form where its value is not of the kind it names, or ahead of a host's getter, and the first word of its exit: the words that write
    // the operand entries still lazy at it to their positions, then an ext_deopt, to the LOAD of the first read still pending where there is one. A typed read
    // through a T& may have both, the kind's row first
    struct reg_kind_exit {
        uint32_t pc      = 0;
        uint32_t exit_pc = 0;
        uint32_t depth   = 0;          // the operand depth the general form takes over at: a read's own value is the top one
        bool     getter  = false;      // ahead of a host's getter
    };

    // A predicted kind beside the TYPEID_* of a plain int, float or bool (reg_ic_site::expected_scalar_typeid, reg_call_site::ret_land,
    // reg_builtin_site::expected_scalar_typeid, reg_chunk::typed_landings): an int under any stamp, which an enum's value is. Its test reads
    // the storage alone, so no op that follows reads the stamp or takes the payload for a plain int's
    inline constexpr uint8_t k_kind_int_storage = 6;

    // r_guard_kind's B beside a storage kind. plain: a number, a bool, a char or null as it is; scalar: but null; var: under the stamp a var gives it
    // (vm_backend::k_var_stamp)
    inline constexpr uint8_t k_guard_plain = 0, k_guard_scalar = 7, k_guard_var = 8;

    struct reg_switch_table {
        int64_t  min_key     = 0;
        int32_t  default_rel = 0;          // PC-relative jump when key not matched
        std::vector<int32_t> targets;      // dense table: targets[key - min_key]
    };

    // A SIZE and the words behind it that do its work where it does not
    constexpr uint32_t reg_size_words(reg_insn size) noexcept { return (size.c() & k_size_from) >= k_size_reference ? 3 : 2; }

    // Builtin method call site (r_call_builtin ABx): one opcode over the shared builtin registry
    struct reg_builtin_site {
        uint64_t method_id   = 0;          // interned method name (pop/back/empty/clear/resize/insert/remove/reverse/substr/...)
        uint32_t node_index  = 0;          // AST call_expr for exact error texts
        uint8_t  recv_reg    = 0;          // receiver container/string register (derefs if TYPEID_REFERENCE)
        uint8_t  argc        = 0;          // args sit in R[ins.a() .. ins.a() + argc - 1]
        uint8_t  ret_dst     = k_reg_none; // k_reg_none = statement discard
        uint8_t  expected_scalar_typeid = 0; // non-zero: the kind the checker predicts of the result, which lands under that kind's canonical word or leaves the register form
        bool     takes_handle = false;     // builtin_method_context::takes_handle
        // --- Runtime cache (never written by parallel workers; scrubbed on reload/sandbox) ---
        uint8_t  cached_recv_typeid = 0xFFu;
        const void* cached_builtin  = nullptr;   // const builtin_method* for cached_recv_typeid
    };

    // Per-register static classification (used by compiler, DAP debugger, reload guard, Debug asserts).
    // B4: plain scalar headers (int_hdr_/float_hdr_/bool_hdr_/char_hdr_) are written ONLY into plain
    // scalar_{int,float,bool,char} slots; enums and sized ints (int8/uint8/...) use scalar_stamped
    // so r_mov_s preserves their 16-byte type_info* stamp.
    enum class reg_slot_kind : uint8_t {
        managed        = 0,   // general script_value; cleaned up on exit via managed_mask
        scalar_int     = 1,   // proven plain `int` local/param (int_hdr_)
        scalar_float   = 2,   // proven plain `float` local/param (float_hdr_)
        scalar_bool    = 3,   // proven plain `bool` local/param (bool_hdr_)
        scalar_char    = 4,   // proven plain `char` local/param (char_hdr_)
        scalar_stamped = 5,   // proven enum or sized int (trivial payload, custom type_info* stamp preserved)
    };

    std::string_view reg_op_name(reg_op op) noexcept;

} // namespace jai::vm

#endif // __JAISCRIPT_VM_REG_OPCODE_HPP__
