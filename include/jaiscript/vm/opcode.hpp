#pragma once

#ifndef __JAISCRIPT_VM_OPCODE_HPP__
#define __JAISCRIPT_VM_OPCODE_HPP__

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <jaiscript/detail/lexer.hpp>

namespace jai::vm {

    inline constexpr uint32_t k_invalid_u32 = 0xFFFFFFFFu;

    enum class opcode : uint16_t {
        op_const,           // a=const index: materialize constants[a] with the engine, push
        op_null,            // push null; a = k_receiver_position: the position of a receiver its call reads after the arguments
        op_true,            // push true
        op_false,           // push false
        op_pop,             // pop and discard; a = pop_liveness_read: the value was a reference read for its liveness alone (it raises where it names nothing)
        op_dup,             // duplicate top of stack
        op_to_bool,         // pop v, push bool(is_truthy(v))

        op_load,            // a=slot (k_invalid_u32 = env), b=symbol index, c=flags(load_flag_*)
        op_store,           // a=symbol index, b=slot, c=flags(store_flag_*); pops value, pushes result
        op_compound_store,  // a=symbol index, b=slot, c=(compound kind | flags); pops rhs, pushes result
        op_incdec,          // a=symbol index, b=slot, c=flags(incdec_flag_*); pushes result

        op_decl_var,        // a=node index (variable_decl), b=has_initializer, c=initializer-is-lvalue
        op_decl_ref_ident,  // a=node index (variable_decl), b=target symbol index
        op_decl_ref_value,  // a=node index (variable_decl), c=1 declared stamp | 2 admission | 4 the INDEX_FUSED before it binds the element; pops evaluated initializer
        op_destructure,     // a=proto index; pops source array

        op_binary,          // a=token_type, b=binary_shape_*, c=1 for a template string's `+` (join_text); pops rhs,lhs, pushes result
        op_index,           // a=flags(index_flag_*), b=the instructions between its container's last and it where none runs code (a register body's source; else 0);
                            // pops index,container, pushes element/reference
        op_unary,           // a=token_type; pops operand, pushes result
        op_array,           // a=element count (| k_array_literal_typed); pops elements (literal_positions), pushes array
        op_map,             // a=entry count; pops key/value pairs (literal_positions), pushes map

        op_jump,            // a=target instruction index
        op_jump_if_false,   // a=target, b=condition proved bool at compile time; pops condition
        op_jump_if_true,    // a=target, b=proved bool; pops condition
        op_loop_back,       // a=target; execution-budget check on the back edge

        op_call,            // a=argc, b=call site index; pops args+callee, pushes result
        op_return,          // a=has value (pops it), b=return mode: 0, or return_mode_converted
                            // (converted at an in-region return site),
                            // c=detail::return_operand_* class of the operand (0 = nothing to
                            // materialize: ref return, no value, or already done by op_return_convert)
        op_implicit_return, // pops value into the program result (deref'd)

        op_scope_push,      // push a child environment
        op_scope_pop,       // pop one environment
        op_scope_pop_n,     // a=count
        op_kill_slot,       // a=frame slot, b=further slots below it (and k_kill_value_local, k_kill_inlined_local): their values die here, a first (a scope exit destroys the locals that may own an instance); c=the jump that follows it, its target + 1 (0: none)

        op_func_decl,       // a=function proto index; defines the thunk in the current env
        op_closure,         // a=closure proto index; pushes the closure function value
        op_bind_captures,   // a=first capture slot, b=count: a converted closure's body binds its captured cells into those slots (its first instruction)

        op_this,            // push 'this' from the environment (error outside methods)
        op_super,           // push 'this' for super:: access (distinct error text)
        op_from_this,       // a=1 weak_from_this / 0 shared_from_this, b=symbol index (name for errors)
        op_null_guard,      // a=target; if top derefs to null, replace top with null and jump; b=1: `??`, an empty or expired weak_ptr too
        op_get_member,      // a=node index (member_expr); b=0 pops object, b=slot+1 reads that local, b=k_get_member_this the receiver; c=k_get_member_no_fold: an enum value read its site never folds; pushes member/bound method
        op_get_static,      // a=node index (member_expr with ::), b=an enum's name + 1, c=the qualified name's symbol + 1 (a register body's); pushes static member
        op_set_member,      // a=node index, b=set_member_flag_*; stack [value, object] -> pushes value (none in statement position)
        op_set_static,      // a=node index, b=the qualified name's symbol + 1 (a register body's); stack [value] -> pushes value
        op_member_compound, // a=node index, c=compound kind; stack [object, current, rhs] (no object for a :: target; b=the qualified name's symbol + 1, a register body's: [rhs] alone) -> pushes result
        op_call_method,     // a=argc, b=call site (member_node/receiver_symbol); stack [object, args...]
        op_new,             // a=node index (new_expr), b=argc; pops args, pushes instance
        op_class_decl,      // a=node index (class_decl); defines/redefines the class
        op_namespace_decl,  // a=node index (namespace_decl)
        op_enum_decl,       // a=node index (enum_decl)
        op_extern_decl,     // a=node index (extern_decl): records the name (environment::note_extern), declares nothing.
        op_field_init,      // a=chunk::field_inits index: pops a level's field initializer value into this's field (a constructor's prologue, vm_compiler::compile_level_initializers)
        op_decl_keep,       // a=node index (a program-scope variable_decl written without an initializer, an inline one or a static local); pushes bool: a same-unit re-run keeps the variable (detail::redeclaration_keeps_value), an inline one finds its variable, a static local's slot binds to the storage it holds
        op_decl_ref_path,   // a=node index (variable_decl), c as op_decl_ref_value's; ahead of the code that reads its initializer, a path of members: pushes bool, the declaration took its place
        op_decl_share,      // a=node index (an inline variable_decl or a static local just declared): its cell is shared (environment::share), or the static's storage takes the slot's value

        op_throw,           // a=has value (pops it), b=node index for location; sets unwinding
        op_try_push,        // a=handler instruction index, b=catch var symbol index, c=catch var frame slot (k_invalid_u32 = scope env)
        op_try_pop,         // normal try-block completion
        op_catch_end,       // normal catch-block completion
        op_case_eq,         // pops case value + switch value copy, pushes the language's v == cv (an error raises)
        op_iter_init,       // a=iter proto index; pops container, pushes iteration state + loop-var scope
        op_iter_next,       // a=iter proto index; assigns loop var, pushes bool(has element); budget check
        op_iter_pop,        // pops iteration state + loop-var scope

        op_yield,           // a=has value (pops it), b=detail::return_operand_* class of the operand (an existing object is copied out); suspends the active fiber, resume value is null
        op_include,         // a=literal path message index (k_invalid_u32 = expr), b=path-is-expr, c=1+its node where names or a class stand around it (0 = none); pushes result
        op_import,          // a=node index of the site (import_decl or import_expr), b=computed path values popped, c=1: pushes whether a module (re)ran

        op_ref_return_bind,   // a=slot (k_invalid_u32 = env-only), b=symbol index, c=load flags
                              // (load_flag_global_only for ::name, ref_return_flag_parameter); pushes a
                              // shared/boxed reference to the named storage (ref-return producer)
        op_ref_return_lvalue, // a=node index (ref-return producer);
                              // c=ref_return_static: C::s / ns::x, the read's storage replaces it;
                              // c=ref_return_element | op_index's flags << ref_return_index_shift: op_index's subscript, whose
                              // reference keeps the variable the chain starts at (b=1: no value slot of the frame)

        op_probe_callee,    // a=site index, b=argc: resolve the identifier callee at the
                            // callee-first observation point (callee-before-args IS the
                            // language, matching C++17) into the
                            // pending-callee register stack - no value-stack materialization
        op_call_from_scratch, // a=argc, b=site index: call the pending callee (args at stack top)
        op_probe_member,    // a=site index, b=0 member lookup / 1 callable check: raise the
                            // callee's lookup error at the callee-first observation point
                            // (receiver / callee at stack top); a function a field, an element or an entry holds takes the top itself, any method leaves
                            // the receiver there; c=1 the receiver holds the kind whose built-in the checker found

        op_math,            // a=detail::math_fn id, b=argc, c=1 over a vector local's own components (call_expr::split_local): math:: language intrinsic; pops
                            // argc args, evaluates via the shared kernel, pushes the result
        op_vec_words,       // a=first slot, b=words$'s code: pops a value, lands what the code names of it in the slots and pushes
                            // true, or false where it is of another kind (detail/math_intrinsics.hpp land_words)

        op_index_store,     // a=index_flag_lvalue_shape?, b as op_index's; pops index,container,value: in-place
                            // element store (array fast path skips the reference mint; other
                            // shapes replay the exact INDEX(lvalue_write)+INDEX_ASSIGN
                            // semantics); pushes the assigned value
        op_index_compound_fused, // a=compound kind, b=index_flag_lvalue_shape? | op_index's b << index_behind_shift; pops
                            // rhs,index,container: in-place compound element store (numeric
                            // array fast path skips mint + operator consult; other shapes
                            // replay INDEX(shape)+INDEX_COMPOUND); pushes the result

        op_parallel_for,    // a=node index (parallel_for_stmt); pops the container, runs the
                            // in-place fork-join region (detail::run_parallel_for)

        op_call_temp,          // a = frame slot (a compiler temp): the call's result, popped from the stack, lands in it: a call an
                               // expression consumes as an operand (the partner a literal or a private local); the door's temp consumer.
                               // b = 1: slot a from the base of the frame's stack, a kept temporary of a chunk without slots of its own
                               // c = 1: a kept temporary, which a reference is not: the slot stays as it is; c = 2: an assignment's, whose handle is none either

        op_cast,            // a=node index (cast_expr), b=detail::cast_operand_mode (0 pops the
                            // evaluated operand, c=the target of the store that starts at a cast<T&>
                            // as a node index, else k_invalid_u32; 1 binds the identifier operand by reference with
                            // c=symbol index, 2 resolves the member-final chain via the shared
                            // kernel); pushes the cast result

        op_error,           // a=runtime_error_code, b=message index (k_invalid_u32 = none), c=symbol index
        op_const_guard,     // a=node index: a node whose const verdict the run time decides (detail::const_guard);
                            // b=0: c, 1 + the local a reading method is called on (vm_compiler::read_only_receiver);
                            // b=1 judges the values on the stack, b=2 stamps the top as a var's (assignment_expr::first_is_var), b=3 judges
                            // the top as the temporary the chain of the store a's target starts at (detail::temporary_part_store_guard);
                            // b=5 judges a behind the last computed key of its path, the top, b=4 notes one ahead of it (detail::const_key_guard;
                            // c: the key's node); b=6 judges the call a behind its c arguments, the top ones, b=7 with its callee
                            // below them (detail::const_arguments_guard)
        op_const_folded,    // a=const index, b=the fold site (vm_backend::fold_sites_): a scoped const read (C::K, ns::x, E::v) the first
                            // execution resolved, then constants[a] (patched or rewritten back when the const's declaration runs again)
        op_return_convert,  // in-region `return` (a try/catch is
                            // open) converts the stack top against the frame's declared return
                            // type HERE, inside this frame's try records; the op_return after the
                            // region exits lands it as return_mode_converted. b=detail::return_operand_*
                            // class of the operand (materialized first: own slot moves, lvalue
                            // reads copy), c=the identifier's own-frame slot (k_invalid_u32 = none). a=how many temporaries the
                            // returned expression leaves to the frame's end (chunk::first_kept_slot on)
        op_parallel_advance,   // parallel_for chunk loop: pops the counter, advances the worker's
                               // element cursor to the next slot, pushes counter + 1
        op_parallel_element,   // pushes the worker's element cursor (a by-value body copies through it); b=1: the counted
                               // form's value at the cursor's element instead, 2: the one its loop over the worker's block ends before
        op_call_builtin,    // a = argc, b = call site, c = receiver kind (1 string, 2 array, 3 map, 4 open, 5 open with the string builtins, 6 a string mutator writing its frame-slot receiver) | inline << 4 (1 size/length, 2 empty, 3 find, 4 contains, 5 starts_with, 6 ends_with, 7 substr, 8 at, 9 map has, 10 map get, 11 array pop, 12 to_float, 14 array push; 13 the map get row: a = its chunk::text_map_get_proto, at the receiver's load); stack [object, args...]: a method the checker proved builtin, guarded on the kind, else op_call_method
        op_deref_top,       // the top's dereferenced value in its place: an element read ahead of a sibling that may run user code; a = 1: its copy (a literal's existing object ahead of such a sibling; b = 1, a call's result: where it is a reference; b = 2, a member or element a name reaches: unless nothing else holds it); a = deref_operand, deref_operand_result
        op_capture_arg,     // a = call site (new: expression node; stack: argument count; a receiver: capture_form_receiver's step), b = argument index, c = capture kind | form << 2 | place node + 1 << capture_place_shift: the argument on top takes its value as the callee binds it (detail/arg_capture.hpp)
        op_ref_target_store, // a = node index (the assignment_expr): stack [value, reference] -> the expression's value; cast<T&>(e) = v, op= v, ++ and -- store through the reference (detail::ref_target_assign)
        op_halt,
        op_iter_entry,      // a=iter proto index, b=node index (the half's member_expr), c=member_expr::entry_half: a structured binding's half from the loop variable's entry cursor, pushed for its declaration (no cursor: the member read)
        op_regex_constant,  // a = call site, b = chunk::regex_constants index, c = argc: regex(literal pattern[, flags]); while the callee
                            // resolves to the engine's regex constructor a new regex over the pattern compiled at load, else the call
        // `s = s + x1 + ... + xn;` (a string right side whose leftmost operand is the target): the target's snapshot, then each operand's
        // text joins a tail at its own step under the concatenation's charge, and the store appends the tail to the target's own node
        op_concat_pending,  // a = 1 for x1: [snapshot, x1] -> [snapshot, tail]; later [snapshot, tail, x] -> [snapshot, tail + x]; a step that joins no plain text (an object's to_string, a utf8_string, a non-string snapshot, a registered operator) materializes and runs the general `+`: [null, value]
        op_concat_store,    // a = symbols index, b = frame slot (k_invalid_u32 = env), c = store_flag_*: [snapshot, tail] -> the target takes the tail in place when it still holds the snapshot's node, else op_store's tail over snapshot + tail; [null, value] -> op_store's tail
        op_sleep,           // op_call_from_scratch's word for `sleep(x)`: the pending callee is the core sleep, so engine::sleep_builtin runs in place; any other callee is the call
        op_format_call,     // op_call_from_scratch's word for print/format with a string literal first (call_expr::literal_format_call): the pending callee a builtin formatter, its literal entry runs; any other callee is the call
        op_get_member_path, // a=nodes index (the chain's outer member_expr), b=member_path_protos index: `a.b.c`, `grid[y][x].cost` read through, each inner link borrowed where it lives, the final value pushed as op_get_member pushes it
        op_switch_table,    // b=switch_tables index: an int subject jumps through the table to its case's body; anything else runs the case tests that follow. In a cell copy a=the subject's cell, c=the first of the loop's switch_targets (per case, then no match)
        // A constructor's prologue (vm_compiler::constructor_prologue), a=chunk::ctor_steps index
        op_ctor_base,       // b=argc, c=call site (k_invalid_u32: none): constructs the frame's base `a` from the argc arguments on top (its constructor's frame pushed in the loop, answering as the base; a host base or a default-constructed one here); pushes the call's result
        op_ctor_delegate,   // b=argc, c=call site: the level's constructor the arguments pick, its frame pushed in the loop; pushes the call's result
        op_ctor_done,       // the step's class is constructed: a throw from here on destroys it
        op_ctor_again,      // op_ctor_done in a constructor whose class was declared again while it runs: the frame goes on in the constructor as it compiles now
        op_ctor_literals,   // the level's literal field initializers stamped, unless nothing ran since create_instance seeded them
        op_ctor_scope,      // a prologue that evaluates opens at the constructor's line: a parameter that fails to bind reads it
        // `s += x0 + ... + xn;` and `s = s + x1 + ... + xn;` onto a private string local (vm_compiler::try_emit_text_append): each piece
        // appends to the target's own node at its step, under the chain's charges; a raise restores the target's length first, and a piece
        // that joins no plain text (a non-string target, a registered operator) hands the chain to the general `+` and store
        op_text_append,     // a = text_append_protos index
        op_fresh_cell,      // a=nodes index (a for loop's variable_decl a lambda captures by reference): a cell the iteration shared is replaced by one holding a copy, ahead of the update
        op_try_types,       // a=nodes index (a try_stmt with clause_types), after its op_try_push: the record takes only what those clauses take
        // a = the operands past the left one, b = call site (its member the operator's name), c = the operator's token: a class operator
        // the checker proved (proven_operator of binary_expr, unary_expr and call_expr) over the operands on the stack, entered as
        // op_call_method's lane enters a method while the site's row holds the left operand's class and no registered operator function takes
        // the operands; else the operation as op_binary, op_unary (no operand past the left one), op_index ('['), op_call ('(') or
        // op_get_member ('.', a property's getter: member_expr::proven_getter) runs it, which arms the row
        op_class_operator,
        op_literal_piece,   // a = the operands of a literal of more than k_literal_piece, b = those collected so far: the next k_literal_piece of them, or the rest, move off the stack into the array below them that collects them (b = 0: a new one)
    };
    inline constexpr size_t k_opcode_space = 128;   // tables indexed by opcode (the coverage report's) are this long
    // op_capture_arg forms: where the callee stands while its arguments evaluate
    inline constexpr uint32_t capture_form_probe = 0;    // the pending callee register (op_probe_callee)
    inline constexpr uint32_t capture_form_stack = 1;    // the callee value below the arguments (op_call)
    inline constexpr uint32_t capture_form_method = 2;   // the receiver below the arguments, the member from the call site; where a null stands there, or (k_receiver_kept beside the site) what a path is read from, the receiver as it is now
    inline constexpr uint32_t capture_form_new = 3;      // the class's constructor, looked up by name (op_new)
    inline constexpr uint32_t capture_form_opaque = 4;   // a builtin or intrinsic: the value is dereferenced; a method known as the code compiles: a = its detail::arg_binding
    inline constexpr uint32_t capture_form_ctor = 5;     // a constructor prologue's base or delegation: its class's constructors (where = chunk::ctor_steps index)
    inline constexpr uint32_t capture_form_receiver = 7; // a method call's receiver on top, around arguments that may run code: a is one of the steps below, b the arguments above the receiver, the place the receiver's node
    // an element's or a member's reference, or a call's result (b = 1: a handle's is its object, unless the node, a reset()'s callee, writes the
    // handle), becomes a view of its element. k_receiver_late in b, beside the count of the instructions that read the element: a subscript's container whose
    // index runs nothing but a getter behind a T& container. A register body reads the element plain, and an exit ahead of that getter goes back to that read
    inline constexpr uint32_t receiver_view = 0;
    // op_deref_top's a over a binary operator's left operand, read ahead of a call: an object's or a container's reference (detail::operand_is_receiver)
    // becomes that view, any other its value. deref_operand_result: a call's result, whose handle is its object
    inline constexpr uint32_t deref_operand = 3, deref_operand_result = 4;
    // op_deref_top's a around the end of a temporary a const T& may bind a part of: the part's value pushed on its reference ahead of it
    // (detail::part_of_temporary), and after it the one of the two the name binds in their place (detail::outlive_temporary)
    inline constexpr uint32_t deref_part = 5, deref_temporary = 6;
    // op_deref_top's a over a member or an element read from a temporary kept in slot b, taken by a value: the array or map on top leaves it
    // (detail::take_part; c = the read's node)
    inline constexpr uint32_t deref_part_taken = 7;
    // a variable, or a path from one or from `this`, read whole: ahead of a call it becomes what it is found from again (detail::receiver_path::keep),
    // and behind the arguments what that names then. A binary operator's left operand is so where it is an object or a container, any other value
    // stays as it is; a subscript's container and a method's receiver whatever it is (k_receiver_any beside b of both). k_receiver_late beside the
    // first's: nothing up to the second runs code but the calls written there, so a register body keeps it ahead of the first that is no copied leaf
    inline constexpr uint32_t receiver_keep = 1, receiver_take_kept = 2;
    inline constexpr uint32_t k_receiver_any = 1u << 31, k_receiver_late = 1u << 30;
    // beside the b of a method call's receiver_keep and receiver_path_let_go: a function there is the one its probe took out of a field, which stays
    inline constexpr uint32_t k_receiver_probed = 1u << 29;
    // a receiver known to have the method is read after the arguments alone: the value on top takes the position kept for it (op_null's
    // k_receiver_position), read through a copy of the handle that waits there where the path has one
    inline constexpr uint32_t receiver_replace = 3, receiver_reach = 4;
    // any other path (detail::receiver_path): its base becomes what the call reads it from and its value now, the value goes unless the call
    // takes it (a handle; b = 1, a binary operator's left operand: anything but an object or a container), and after the arguments the base
    // read again on top (a null: found by the step, for a T& that may name nothing by then) makes the first the receiver. A method call's
    // receiver_path_ahead has b = 1 where its node is a reset()'s callee, whose object is the path
    inline constexpr uint32_t receiver_path_ahead = 5, receiver_path_let_go = 6, receiver_path_read = 7;
    inline constexpr uint32_t k_receiver_kept = 1u << 31;
    // the handle on top, whose member (the node) is read after the arguments, raises here where it is null
    inline constexpr uint32_t receiver_holds = 8;
    inline constexpr uint32_t k_receiver_position = 1;   // op_null's a: the position of a receiver read after the arguments; nothing reads the null
    inline constexpr uint32_t capture_place_shift = 5;   // above the form: the argument's chunk node + 1 when it names a place (0 = none)

    inline constexpr uint32_t k_slot_limit = (1u << 30) - 1;   // no body's slot reaches it
    inline constexpr uint32_t k_kept_slots = 1u << 24;   // a kept temporary's slot while its chunk compiles (vm_compiler::keep_result)

    // op_load c flags
    inline constexpr uint32_t load_flag_type_ctor = 1;   // name begins with weak_ptr</shared_ptr<
    inline constexpr uint32_t load_flag_global_only = 2; // ::name - resolve in the GLOBAL env only
                                                         // (locals/captures/member scope all skipped)
    // op_kill_slot's b, above the count: the kill ends a slot that can hold a class value's object, which relinks when it outlives the
    // slot (detail/value_locals.hpp); with k_kill_inlined_local the slots are an inlined callee's locals, temps above the frame's own
    inline constexpr uint32_t k_kill_value_local = 0x80000000u;
    inline constexpr uint32_t k_kill_inlined_local = 0x40000000u;
    inline constexpr uint32_t k_kill_count_mask = 0x3FFFFFFFu;
    inline constexpr uint32_t load_flag_take = 4;        // a compiler temp's last read: its value leaves the slot
    inline constexpr uint32_t load_flag_namespace_cell = 8;   // a callee operand that is chunk::namespace_cells[namespace_cell]: no scope is searched
    inline constexpr uint32_t load_flags_unscoped = load_flag_type_ctor | load_flag_global_only | load_flag_namespace_cell;   // no lookup cache serves these
    inline constexpr uint32_t load_flag_own_member = 32;   // a callee operand written this.name: the receiver's member, whatever else the frame's scopes call by that name
    inline constexpr uint32_t ref_return_flag_parameter = 16;   // op_ref_return_bind c, beside the load flags: the slot is a reference parameter's
    inline constexpr uint32_t ref_return_static = 1;     // op_ref_return_lvalue c
    inline constexpr uint32_t ref_return_element = 2;
    inline constexpr uint32_t ref_return_index_shift = 8;
    // op_return b: 0 plain, return_mode_converted = the value
    // was already converted at its in-region return site (op_return_convert)
    inline constexpr uint32_t return_mode_converted = 2;

    // op_store c flags
    inline constexpr uint32_t store_flag_rhs_lvalue = 1; // RHS was identifier/member/subscript
    inline constexpr uint32_t store_flag_no_result = 2;  // statement position: run() pops the result
    inline constexpr uint32_t store_flag_ref_alias = 4;  // target names a reference decl (ref param /
                                                         // auto& decl): a cell in the slot stores THROUGH
                                                         // instead of writing the cell as the variable
    inline constexpr uint32_t store_flag_temporary_part = 8; // the right side reads a part of a temporary (detail::reads_part_of_temporary)
    inline constexpr uint32_t store_flag_global_only = 16; // ::name store target (global env only)
    // op_concat_store's target: c >> concat_store_mode_shift (the low bits are op_store's flags in the identifier mode)
    inline constexpr uint32_t concat_store_mode_shift = 24;
    inline constexpr uint32_t concat_store_ident = 0;   // a = symbols index, b = frame slot
    inline constexpr uint32_t concat_store_member = 1;  // a = member node; [snapshot, tail, receiver]
    inline constexpr uint32_t concat_store_index = 2;   // a = index flags, b = string site; [snapshot, tail, container, index]
    inline constexpr uint32_t store_flag_same_type = 32; // assignment_expr::static_store_proof == proof_same_type
                                                         // (frozen at compile; exec skips enforcement only behind
                                                         // detail::same_type_payload, so a stale bit costs the skip)
    inline constexpr uint32_t store_flag_var_target = 64; // the target names a by-value var declaration (identifier_expr::names_var_decl)
    inline constexpr uint32_t store_flag_takes_temporary = 128; // a store through a reference whose referent can hold a container, of a
                                                                // right side that names no variable: a temporary container there moves in

    // op_compound_store c layout: low 4 bits = kind, upper bits = flags
    inline constexpr uint32_t compound_kind_mask = 0xF;
    inline constexpr uint32_t compound_plus = 0;
    inline constexpr uint32_t compound_minus = 1;
    inline constexpr uint32_t compound_star = 2;
    inline constexpr uint32_t compound_slash = 3;
    inline constexpr uint32_t compound_percent = 4;
    inline constexpr uint32_t compound_and = 5;
    inline constexpr uint32_t compound_or = 6;
    inline constexpr uint32_t compound_xor = 7;
    inline constexpr uint32_t compound_shl = 8;
    inline constexpr uint32_t compound_shr = 9;
    inline constexpr uint32_t compound_flag_result_needed = 0x10;
    inline constexpr uint32_t compound_flag_no_result = 0x20; // statement position: nothing pushed
    inline constexpr uint32_t compound_flag_global_only = 0x40; // ::name target (global env only)
    inline constexpr uint32_t compound_flag_old_result = 0x80;  // postfix x++ on an element/member target: push the OLD value
    inline constexpr uint32_t compound_flag_incdec = 0x100;     // ++/-- desugar: the target must be numeric (identifier-path gate)
    inline constexpr uint32_t compound_flag_value_first = 0x200; // C++17 order: the right-hand side was evaluated before the target (it sits under the target's operands)
    inline constexpr uint32_t compound_flag_ref_alias = 0x400;   // the target names a reference declaration: its slot holds the reference, never a cell's value
    inline constexpr uint32_t k_get_member_this = k_invalid_u32;   // op_get_member's b: the first member of what a T& function returns, a plain field of its class: THIS_REF's, as a bare name's
    inline constexpr uint32_t k_get_member_no_fold = 1;   // op_get_member's c: an enum value read in a body that keeps it (vm_backend::fold_enum_read)
    inline constexpr uint32_t k_get_member_value = 2;     // the same: part of a call's argument its callee takes by value: the member is read, whatever place_read asks. An outdated chunk has none (vm_backend::read_places_again)
    inline constexpr uint32_t probe_flag_quiet = 1u << 17;   // op_probe_callee, op_probe_member c: no argument runs code (vm_compiler::runs_nothing): a register body finds the callee at the call

    // a compound kind's binary operator, and back
    inline token_type compound_kind_token(uint32_t kind) noexcept {
        switch (kind & compound_kind_mask) {
            case compound_minus: return token_type::minus;
            case compound_star: return token_type::star;
            case compound_slash: return token_type::slash;
            case compound_percent: return token_type::percent;
            case compound_and: return token_type::ampersand;
            case compound_or: return token_type::pipe;
            case compound_xor: return token_type::caret;
            case compound_shl: return token_type::left_shift;
            case compound_shr: return token_type::right_shift;
            default: return token_type::plus;
        }
    }
    inline uint32_t compound_kind_for_token(token_type assign_op) noexcept {
        switch (assign_op) {
            case token_type::minus_equal: return compound_minus;
            case token_type::star_equal: return compound_star;
            case token_type::slash_equal: return compound_slash;
            case token_type::percent_equal: return compound_percent;
            case token_type::ampersand_equal: return compound_and;
            case token_type::pipe_equal: return compound_or;
            case token_type::caret_equal: return compound_xor;
            case token_type::left_shift_equal: return compound_shl;
            case token_type::right_shift_equal: return compound_shr;
            default: return compound_plus;
        }
    }
    inline bool compound_kind_bitwise(uint32_t kind) noexcept { return (kind & compound_kind_mask) >= compound_and; }

    // op_incdec c flags
    inline constexpr uint32_t incdec_flag_postfix = 1;
    inline constexpr uint32_t incdec_flag_increment = 2;
    inline constexpr uint32_t incdec_flag_no_result = 4;  // statement position: run() pops the result
    inline constexpr uint32_t incdec_flag_global_only = 8; // ::name target (global env only)
    inline constexpr uint32_t set_member_flag_no_result = 1;  // op_set_member b: statement position, no result pushed (no POP follows)
    inline constexpr uint32_t k_array_literal_typed = 0x80000000u;   // op_array a: the literal builds its declaration's array type, c indexes chunk::array_literal_rows
    inline constexpr uint32_t k_literal_piece = 64;   // the most operands of one literal on the stack at a time (op_literal_piece)
    // the positions op_array and op_map pop: the literal's operands, or the array that collected them
    inline constexpr uint32_t literal_positions(uint32_t a_operands) noexcept { return a_operands > k_literal_piece ? 1 : a_operands; }

    // op_binary b, what the checker expects of its operands. math: + - * / of a math value and another or a number, which the register form's
    // VEC_VV answers; the operands' values decide what the op does
    inline constexpr uint32_t binary_shape_none = 0, binary_shape_math = 1;

    // op_index a flags
    inline constexpr uint32_t k_member_path_links = 8;   // op_get_member_path's longest chain
    inline constexpr uint32_t pop_liveness_read = 1;
    inline constexpr uint32_t index_flag_lvalue_shape = 1; // container expr was identifier/member/subscript
    inline constexpr uint32_t index_flag_lvalue_write = 2; // outermost target of an assignment
    inline constexpr uint32_t index_flag_transient_read = 4; // read consumed transiently: elide the reference mint (transient_read.hpp)
    inline constexpr uint32_t index_flag_string_target = 8;  // a store target: a string base mints a STRING-ELEMENT reference, c = chunk::string_target_sites index
    inline constexpr uint32_t index_flag_no_result = 16;     // an op_index_store whose caller pops the result: nothing reads it back
    inline constexpr uint32_t index_flag_value_argument = 32; // a call's argument its callee takes by value, as long as the chunk is not outdated: a register body reads the element's value
    inline constexpr uint32_t index_flag_key_plain = 64;     // the container is declared a map whose key type refuses no key (type_info::map_key_cannot_refuse): no key check
    inline constexpr uint32_t index_flag_index_first = 128;  // the index stands below the container, which was read behind it
    inline constexpr uint32_t index_behind_shift = 8;        // op_index_compound_fused's b: above its flags

    struct vm_instruction {
        opcode op{};
        // range-for cursor mark on op_iter_next (1 = cursor row admitted; 0 = closed or not a cursor loop)
        uint8_t lean = 0;
        // cursor mark back-off count (high four bits): vm_backend::close_iter_cursor_mark
        uint8_t lean_misses = 0;
        uint32_t a = 0;
        uint32_t b = 0;
        uint32_t c = 0;
        constexpr vm_instruction() noexcept = default;
        constexpr vm_instruction(opcode op_, uint32_t a_ = 0, uint32_t b_ = 0, uint32_t c_ = 0) noexcept : op(op_), a(a_), b(b_), c(c_) {}
    };
    static_assert(sizeof(vm_instruction) == 16, "cursor marks ride in the opcode's padding");

    inline std::string_view opcode_name(opcode op) {
        switch (op) {
            case opcode::op_const: return "CONST";
            case opcode::op_null: return "NULL";
            case opcode::op_true: return "TRUE";
            case opcode::op_false: return "FALSE";
            case opcode::op_pop: return "POP";
            case opcode::op_dup: return "DUP";
            case opcode::op_to_bool: return "TO_BOOL";
            case opcode::op_load: return "LOAD";
            case opcode::op_store: return "STORE";
            case opcode::op_compound_store: return "COMPOUND_STORE";
            case opcode::op_incdec: return "INCDEC";
            case opcode::op_decl_var: return "DECL_VAR";
            case opcode::op_decl_ref_ident: return "DECL_REF_IDENT";
            case opcode::op_decl_ref_value: return "DECL_REF_VALUE";
            case opcode::op_destructure: return "DESTRUCTURE";
            case opcode::op_binary: return "BINARY";
            case opcode::op_index: return "INDEX";
            case opcode::op_index_store: return "INDEX_STORE";
            case opcode::op_index_compound_fused: return "INDEX_COMPOUND_FUSED";
            case opcode::op_math: return "MATH";
            case opcode::op_vec_words: return "VEC_WORDS";
            case opcode::op_unary: return "UNARY";
            case opcode::op_array: return "ARRAY";
            case opcode::op_map: return "MAP";
            case opcode::op_literal_piece: return "LITERAL_PIECE";
            case opcode::op_jump: return "JUMP";
            case opcode::op_jump_if_false: return "JUMP_IF_FALSE";
            case opcode::op_jump_if_true: return "JUMP_IF_TRUE";
            case opcode::op_loop_back: return "LOOP_BACK";
            case opcode::op_call: return "CALL";
            case opcode::op_return: return "RETURN";
            case opcode::op_implicit_return: return "IMPLICIT_RETURN";
            case opcode::op_scope_push: return "SCOPE_PUSH";
            case opcode::op_scope_pop: return "SCOPE_POP";
            case opcode::op_scope_pop_n: return "SCOPE_POP_N";
            case opcode::op_kill_slot: return "KILL_SLOT";
            case opcode::op_func_decl: return "FUNC_DECL";
            case opcode::op_closure: return "CLOSURE";
            case opcode::op_this: return "THIS";
            case opcode::op_super: return "SUPER";
            case opcode::op_from_this: return "FROM_THIS";
            case opcode::op_null_guard: return "NULL_GUARD";
            case opcode::op_get_member: return "GET_MEMBER";
            case opcode::op_get_static: return "GET_STATIC";
            case opcode::op_set_member: return "SET_MEMBER";
            case opcode::op_set_static: return "SET_STATIC";
            case opcode::op_member_compound: return "MEMBER_COMPOUND";
            case opcode::op_call_method: return "CALL_METHOD";
            case opcode::op_new: return "NEW";
            case opcode::op_class_decl: return "CLASS_DECL";
            case opcode::op_namespace_decl: return "NAMESPACE_DECL";
            case opcode::op_enum_decl: return "ENUM_DECL";
            case opcode::op_extern_decl: return "EXTERN_DECL";
            case opcode::op_decl_keep: return "DECL_KEEP";
            case opcode::op_decl_ref_path: return "DECL_REF_PATH";
            case opcode::op_decl_share: return "DECL_SHARE";
            case opcode::op_throw: return "THROW";
            case opcode::op_try_push: return "TRY_PUSH";
            case opcode::op_try_pop: return "TRY_POP";
            case opcode::op_catch_end: return "CATCH_END";
            case opcode::op_case_eq: return "CASE_EQ";
            case opcode::op_switch_table: return "SWITCH_TABLE";
            case opcode::op_field_init: return "FIELD_INIT";
            case opcode::op_bind_captures: return "BIND_CAPTURES";
            case opcode::op_iter_init: return "ITER_INIT";
            case opcode::op_iter_next: return "ITER_NEXT";
            case opcode::op_iter_pop: return "ITER_POP";
            case opcode::op_iter_entry: return "ITER_ENTRY";
            case opcode::op_yield: return "YIELD";
            case opcode::op_include: return "INCLUDE";
            case opcode::op_import: return "IMPORT";
            case opcode::op_ref_return_bind: return "REF_RETURN_BIND";
            case opcode::op_ref_return_lvalue: return "REF_RETURN_LVALUE";
            case opcode::op_return_convert: return "RETURN_CONVERT";
            case opcode::op_probe_callee: return "PROBE_CALLEE";
            case opcode::op_call_from_scratch: return "CALL_FROM_SCRATCH";
            case opcode::op_probe_member: return "PROBE_MEMBER";
            case opcode::op_cast: return "CAST";
            case opcode::op_error: return "ERROR";
            case opcode::op_const_guard: return "CONST_GUARD";
            case opcode::op_const_folded: return "CONST_FOLDED";
            case opcode::op_parallel_for: return "PARALLEL_FOR";
            case opcode::op_get_member_path: return "GET_MEMBER_PATH";
            case opcode::op_call_temp: return "CALL_TEMP";
            case opcode::op_parallel_advance: return "PARALLEL_ADVANCE";
            case opcode::op_parallel_element: return "PARALLEL_ELEMENT";
            case opcode::op_call_builtin: return "CALL_BUILTIN";
            case opcode::op_deref_top: return "DEREF_TOP";
            case opcode::op_capture_arg: return "CAPTURE_ARG";
            case opcode::op_class_operator: return "CLASS_OP";
            case opcode::op_regex_constant: return "REGEX_CONSTANT";
            case opcode::op_concat_pending: return "CONCAT_PENDING";
            case opcode::op_concat_store: return "CONCAT_STORE";
            case opcode::op_text_append: return "TEXT_APPEND";
            case opcode::op_fresh_cell: return "FRESH_CELL";
            case opcode::op_try_types: return "TRY_TYPES";
            case opcode::op_sleep: return "SLEEP";
            case opcode::op_format_call: return "FORMAT_CALL";
            case opcode::op_ref_target_store: return "REF_TARGET_STORE";
            case opcode::op_ctor_base: return "CTOR_BASE";
            case opcode::op_ctor_delegate: return "CTOR_DELEGATE";
            case opcode::op_ctor_done: return "CTOR_DONE";
            case opcode::op_ctor_again: return "CTOR_AGAIN";
            case opcode::op_ctor_literals: return "CTOR_LITERALS";
            case opcode::op_ctor_scope: return "CTOR_SCOPE";
            case opcode::op_halt: return "HALT";
        }
        return "UNKNOWN";
    }

} // namespace jai::vm

#endif // __JAISCRIPT_VM_OPCODE_HPP__
