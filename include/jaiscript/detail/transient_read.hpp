#pragma once

#ifndef __JAISCRIPT_DETAIL_TRANSIENT_READ_HPP__
#define __JAISCRIPT_DETAIL_TRANSIENT_READ_HPP__

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/format_spec.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>

namespace jai::detail {

    // ---- Transient-read pass (element-read overhead) ----
    // Stamps binary_expr::transient_element_read on subscript READS whose result is provably
    // consumed as a transient value, so both backends (vm_compiler emit / interpreter subscript
    // branch - parity by construction, ONE classifier) can push a shallow element copy instead
    // of minting a heap reference_holder. Default is MINT-WHEN-UNKNOWN: a position is only
    // marked when enumerated below; every lvalue-consuming context (store/compound target,
    // ref-param, reference-decl initializer, reference-return, mutating receiver, ++/--,
    // range-for subject, call argument, base of an outer lvalue chain) is simply never marked.
    // A method receiver that names an element is read again by its index at the call unless an argument may run
    // user code: stamp_taken_receiver marks that one, and the call takes it where it is evaluated.
    //
    // CHECKLIST - any NEW syntax that can consume a subscript as an lvalue (bind a reference,
    // write through it, or expose its identity) must keep its operand positions UNMARKED here.
    //
    // Marked positions (the transient set):
    //   - operands of builtin binary value ops (arith/compare/bitwise/shift/spaceship);
    //     the LEFT operand only when the right subtree calls_nothing (its copy is held
    //     while the right side evaluates - user code running there could observe use_count)
    //   - operands of && and || (each is truthiness-tested before anything else runs)
    //   - conditions of if / while / for / ternary (consumed immediately by is_truthy), a switch's subject (C++ takes its value
    //     once, ahead of the cases)
    //   - the index/key expression of ANY subscript (always dereferenced before use)
    //   - the base of a subscript chain that is itself marked (grid[y][x] as an operand),
    //     again only when the index subtree calls_nothing
    //   - the VALUE of an assignment (simple or compound) when no call is written in the
    //     target (both backends deref the RHS before storing - byte-parallel)
    //   - the object of a member read used as a value (anything but a bind, a write or a call through it): the read only
    //     looks through the object, so `grid[y][x].cost` and `a[i].pos.x` copy the final field and mint no element reference
    //   - both branches of a ternary propagate the ternary's own consumer context
    //   - the initializer of an int/float/bool/char declaration and the value of a by-value return from a function or lambda
    //     declaring one, or a string, a shared_ptr<T> or a weak_ptr<T> as those declarations below (the slot converts it; coroutines excluded)
    //   - the value of any other by-value return, what a name's element or entry holds: the return copies what something else still
    //     holds. A part of a temporary keeps the reference, and so the temporary, until the copy is made
    //   - the initializer of a string declaration (a string element's handle is its copy; anything else converts or raises)
    //   - the operand of a cast by value to a builtin type (as that type's declaration reads it: a class's conversion runs on the object)
    //   - the initializer of a shared_ptr<T> or weak_ptr<T> declaration (it shares the handle or raises; a class value, a
    //     container, auto and var declarations keep the reference: they copy an lvalue and keep a temporary as it is)
    //
    // Runtime gate: the mark only takes effect while the engine has no GLOBAL
    // binary-operator or "[]" registration (has_custom_binary_ops, latched at the
    // register_overload_impl / add_global chokepoints) - globally overridden ops receive
    // operand copies whose transient +1 would be observable via use_count()/cpp_ref_count
    // inside the override, so the mint path is kept in that case.
    //
    // Class operator/"[]" METHODS deliberately do NOT latch the gate (an engine-wide
    // latch would kill the elision for any host binding operator types). Consequences,
    // both deliberate: (1) a subscript operand feeding a class operator method is READ
    // (copied) at operand-evaluation time - the interpreter's historical order, which the
    // old VM's late deref silently diverged from; (2) use_count observed inside a class
    // operator method may sit one higher than the pre-elision VM - calibration, not
    // semantics, per the transient-copy rule.
    //
    // Unary value ops are deliberately NOT in the set: -/~ do not deref references today
    // (a subscript operand errors on both backends), and marking would make that shape's
    // behavior depend on the runtime gate.

    struct transient_read_marker {
        native_stack_mark stack;

        static bool is_value_binary_op(token_type t) noexcept {
            switch (t) {
                case token_type::plus:
                case token_type::minus:
                case token_type::star:
                case token_type::slash:
                case token_type::percent:
                case token_type::less:
                case token_type::less_equal:
                case token_type::greater:
                case token_type::greater_equal:
                case token_type::equal_equal:
                case token_type::bang_equal:
                case token_type::spaceship:
                case token_type::ampersand:
                case token_type::pipe:
                case token_type::caret:
                case token_type::left_shift:
                case token_type::right_shift:
                    return true;
                default:
                    return false;
            }
        }

        // A value of this declared type is one no user operator, conversion or operator[] can take: a scalar, a string, a math value
        static bool builtin_type(const type_info* t) noexcept {
            if (!t) {
                return false;
            }
            switch (t->base_type) {
                case script_value_type::jai_int_type:
                case script_value_type::jai_float_type:
                case script_value_type::jai_string_type:
                case script_value_type::jai_utf8_string_type:
                case script_value_type::jai_char_type:
                case script_value_type::jai_bool_type:
                case script_value_type::jai_vec2_type:
                case script_value_type::jai_vec3_type:
                case script_value_type::jai_ivec2_type:
                case script_value_type::jai_ivec3_type:
                case script_value_type::jai_vec4_type:
                case script_value_type::jai_color_type:
                    return true;
                default:
                    return false;
            }
        }

        // The declared type a name, or an element read over one, holds by the checker's facts (name_binding::declared_value)
        static const type_info* declared_type(const expression* e) noexcept {
            e = written_operand(e);
            if (e->get_type() == node_type::identifier_expr) {
                return static_cast<const identifier_expr*>(e)->binding.declared_value;
            }
            if (e->get_type() != node_type::binary_expr || static_cast<const binary_expr*>(e)->op.type != token_type::left_bracket) {
                return nullptr;
            }
            return declared_below(declared_type(static_cast<const binary_expr*>(e)->left.get()), 1);
        }

        // The declared type `depth` element reads below a container of type t hold (an array's element, a map's value)
        static const type_info* declared_below(const type_info* t, uint8_t depth) noexcept {
            for (; t && depth > 0; --depth) {
                t = t->is_array() ? t->element_type().get() : t->is_map() ? t->value_type().get() : nullptr;
            }
            return t;
        }

        static bool text_type(const type_info* t) noexcept {
            return t && (t->base_type == script_value_type::jai_string_type || t->base_type == script_value_type::jai_utf8_string_type);
        }

        static bool container_type(const type_info* t) noexcept { return t && (t->is_array() || t->is_map() || text_type(t)); }

        // cast<int>(e), cast<float>(e) or cast<bool>(e) in value form: one operand in, an int, a float or a bool out (or a raise), as a unary is
        static const cast_expr* number_cast(const expression* e) noexcept {
            if (!e || e->get_type() != node_type::cast_expr) return nullptr;
            const auto* cast = static_cast<const cast_expr*>(e);
            if (cast->by_reference || cast->implicit_ref || cast->binding_ref || cast->dynamic || cast->type_value || !cast->return_of.empty()) return nullptr;
            if (!cast->operand || !cast->target || cast->target->is_enum || cast->target->is_byte_element()) return nullptr;
            const script_value_type to = cast->target->base_type;
            return to == script_value_type::jai_int_type || to == script_value_type::jai_float_type || to == script_value_type::jai_bool_type ? cast : nullptr;
        }

        // The value e computes is builtin (builtin_type): a literal, an enum's value, a name or element declared so, a math intrinsic's
        // result, a cast to a number, and the operators over those
        static bool builtin_operand(const expression* e) noexcept {
            e = written_operand(e);   // a graft's temp holds what the program wrote there
            switch (e->get_type()) {
                case node_type::literal_expr:
                    return true;
                case node_type::identifier_expr:
                    return builtin_type(declared_type(e));
                case node_type::binary_expr: {
                    auto* b = static_cast<const binary_expr*>(e);
                    if (b->op.type == token_type::left_bracket) {
                        return builtin_type(declared_type(e)) || text_type(declared_type(b->left.get()));
                    }
                    return builtin_operand(b->left.get()) && builtin_operand(b->right.get());
                }
                case node_type::unary_expr:
                    return builtin_operand(static_cast<const unary_expr*>(e)->operand.get());
                case node_type::ternary_expr: {
                    auto* t = static_cast<const ternary_expr*>(e);
                    return builtin_operand(t->then_expression.get()) && builtin_operand(t->else_expression.get());
                }
                case node_type::member_expr:
                    return static_cast<const member_expr*>(e)->enum_constant;
                case node_type::call_expr: {
                    return calls_math(static_cast<const call_expr*>(e));
                }
                case node_type::cast_expr:
                    return number_cast(e) != nullptr;
                default:
                    return false;
            }
        }

        // A math:: function both backends run as the kernel
        static bool calls_math(const call_expr* c) noexcept {
            return c->callee && c->callee->get_type() == node_type::member_expr && c->arguments.size() <= 8 &&
                   math_intrinsic_for_call(static_cast<const member_expr*>(c->callee.get())) != math_fn::none;
        }

        // A subscript no user code answers: its container declared an array, a map of builtin values (a missing key's default runs
        // nothing) or a string, its index builtin
        static bool builtin_subscript(const binary_expr* b) noexcept {
            const type_info* container = declared_type(b->left.get());
            if (!container || !builtin_operand(b->right.get())) {
                return false;
            }
            return container->is_array() || text_type(container) || (container->is_map() && builtin_type(container->value_type().get()));
        }

        // No user code can run while evaluating this subtree: an operator (a subscript, an arithmetic or comparison operator, && ||,
        // a unary, a conditional's test) runs none only over builtin operands, since a class operator, operator[], to_bool or
        // to_string answers any other (a global operator registration flips the engine's runtime gate instead).
        // intrinsics: a math:: intrinsic call counts too (both backends run it as the kernel).
        template<bool intrinsics = false>
        static bool callout_free(const expression* e) noexcept {
            if (!e) {
                return true;
            }
            switch (e->get_type()) {
                case node_type::literal_expr:
                case node_type::identifier_expr:
                case node_type::this_expr:
                case node_type::super_expr:
                    return true;
                case node_type::binary_expr: {
                    auto* b = static_cast<const binary_expr*>(e);
                    if (!callout_free<intrinsics>(b->left.get()) || !callout_free<intrinsics>(b->right.get())) {
                        return false;
                    }
                    if (b->op.type == token_type::left_bracket) {
                        return builtin_subscript(b);
                    }
                    return (is_value_binary_op(b->op.type) || b->op.type == token_type::ampersand_ampersand || b->op.type == token_type::pipe_pipe) &&
                           builtin_operand(b->left.get()) && builtin_operand(b->right.get());
                }
                case node_type::unary_expr: {
                    auto* u = static_cast<const unary_expr*>(e);
                    if (u->op.type == token_type::bang || u->op.type == token_type::minus ||
                        u->op.type == token_type::plus || u->op.type == token_type::tilde) {
                        return callout_free<intrinsics>(u->operand.get()) && builtin_operand(u->operand.get());
                    }
                    return false;   // ++/-- mutate; anything else is unknown
                }
                case node_type::ternary_expr: {
                    auto* t = static_cast<const ternary_expr*>(e);
                    return callout_free<intrinsics>(t->condition.get()) && builtin_operand(t->condition.get()) &&
                           callout_free<intrinsics>(t->then_expression.get()) && callout_free<intrinsics>(t->else_expression.get());
                }
                case node_type::call_expr: {
                    if constexpr (intrinsics) {
                        auto* c = static_cast<const call_expr*>(e);
                        if (!calls_math(c)) { return false; }
                        for (const auto& a : c->arguments) {
                            if (!callout_free<intrinsics>(a.get())) return false;
                        }
                        return true;
                    }
                    return false;
                }
                case node_type::cast_expr: {   // a class's conversion answers any other
                    const cast_expr* const cast = number_cast(e);
                    return cast && callout_free<intrinsics>(cast->operand.get()) && builtin_operand(cast->operand.get());
                }
                case node_type::member_expr:
                    return static_cast<const member_expr*>(e)->enum_constant;   // an enum's value; any other member may be a getter
                default:
                    return false;   // member (getters), call, assignment, new, lambda, literals, ...
            }
        }

        // A name declared `before`, then `after`, gets every answer above alike, for itself and through a subscript for its elements: code
        // that relied on `before` stays right (detail/redeclaration.hpp). A var (after null) answers like no declared type
        static bool answers_alike(const type_info* before, const type_info* after) noexcept {
            if (!before || !after) {
                return before == after;
            }
            if (builtin_type(before) != builtin_type(after) || text_type(before) != text_type(after) || before->is_array() != after->is_array() ||
                before->is_map() != after->is_map()) {
                return false;
            }
            if (before->is_array()) {
                return answers_alike(before->element_type().get(), after->element_type().get());
            }
            return !before->is_map() || answers_alike(before->value_type().get(), after->value_type().get());
        }

        // The transient marks' test: no call, store, getter or ++/-- in the subtree, whatever its operators' operands (a copy a mark
        // keeps across a class operator shows only in use_count: calibration, and the copy is taken at evaluation as the order wants).
        // written: only what is written counts, so a getter, a conversion or a math:: function is none: what an operator's left operand and a
        // subscript's container ask of the right one, which they stay a place for where a call, a store, ++/--, new or yield is written there
        template<bool written = false>
        static bool calls_nothing(const expression* e) noexcept {
            if (!e) {
                return true;
            }
            switch (e->get_type()) {
                case node_type::literal_expr:
                case node_type::identifier_expr:
                case node_type::this_expr:
                case node_type::super_expr:
                    return true;
                case node_type::binary_expr: {
                    auto* b = static_cast<const binary_expr*>(e);
                    if (b->op.type == token_type::left_bracket || is_value_binary_op(b->op.type) ||
                        b->op.type == token_type::ampersand_ampersand || b->op.type == token_type::pipe_pipe) {
                        return calls_nothing<written>(b->left.get()) && calls_nothing<written>(b->right.get());
                    }
                    return written && b->op.type == token_type::question_question && calls_nothing<written>(b->left.get()) && calls_nothing<written>(b->right.get());
                }
                case node_type::unary_expr: {
                    auto* u = static_cast<const unary_expr*>(e);
                    return (u->op.type == token_type::bang || u->op.type == token_type::minus || u->op.type == token_type::plus ||
                            u->op.type == token_type::tilde) && calls_nothing<written>(u->operand.get());
                }
                case node_type::ternary_expr: {
                    auto* t = static_cast<const ternary_expr*>(e);
                    return calls_nothing<written>(t->condition.get()) && calls_nothing<written>(t->then_expression.get()) && calls_nothing<written>(t->else_expression.get());
                }
                case node_type::cast_expr:   // one written may run a class's conversion while the copy is held
                    return (written || static_cast<const cast_expr*>(e)->arm_conversion) && calls_nothing<written>(static_cast<const cast_expr*>(e)->operand.get());
                case node_type::member_expr:
                    return written && calls_nothing<written>(static_cast<const member_expr*>(e)->object.get());
                case node_type::call_expr: {
                    const auto* c = static_cast<const call_expr*>(e);
                    if (!written || !c->callee) { return false; }
                    const bool splice = c->callee->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(c->callee.get())->name == k_splice_formatter;   // `${x:spec}`
                    return (splice || calls_math(c)) && std::all_of(c->arguments.begin(), c->arguments.end(), calls_nothing_in<written>);
                }
                case node_type::array_literal_expr: {
                    const auto& elements = static_cast<const array_literal_expr*>(e)->elements;
                    return written && std::all_of(elements.begin(), elements.end(), calls_nothing_in<written>);
                }
                case node_type::map_literal_expr: {
                    const auto& entries = static_cast<const map_literal_expr*>(e)->entries;
                    return written && std::all_of(entries.begin(), entries.end(), [](const auto& entry) { return calls_nothing_in<written>(entry.first) && calls_nothing_in<written>(entry.second); });
                }
                default:
                    return false;   // an enum's value too: the checker names it after this walk
            }
        }

        template<bool written>
        static bool calls_nothing_in(const expression_ptr& e) noexcept { return calls_nothing<written>(e.get()); }

        // The marks walk_expr leaves on an expression in a transient position, for an arm the checker converts after the walk
        static void stamp_converted_arm(expression* e) noexcept {
            while (e) {
                if (e->get_type() == node_type::member_expr) {
                    e = static_cast<member_expr*>(e)->object.get();
                } else if (e->get_type() == node_type::ternary_expr) {
                    stamp_converted_arm(static_cast<ternary_expr*>(e)->then_expression.get());
                    e = static_cast<ternary_expr*>(e)->else_expression.get();
                } else if (e->get_type() == node_type::binary_expr && static_cast<binary_expr*>(e)->op.type == token_type::left_bracket) {
                    auto* b = static_cast<binary_expr*>(e);
                    b->transient_element_read = true;
                    if (!calls_nothing(b->right.get())) { return; }
                    e = b->left.get();
                } else {
                    return;
                }
            }
        }

        // A call argument's value is taken when it is evaluated: a read of storage (a reference, a heavy handle, a host-bound
        // value) that a later argument may write is captured before that argument runs. ref: only a reference result needs it
        // (a by-value call or operator result is fresh); full: any read of storage.
        static constexpr uint8_t arg_capture_ref = 1;
        static constexpr uint8_t arg_capture_full = 2;
        static constexpr uint8_t arg_capture_kind_mask = 3;
        // beside the kind: an lvalue whose place evaluation decides (a receiver, an index), so a reference parameter's binding
        // mints its reference when the argument is evaluated
        static constexpr uint8_t arg_capture_lvalue = 4;

        static bool place_lvalue_argument(const expression* e) noexcept {
            if (!e || e->get_type() == node_type::identifier_expr) return false;
            if (e->get_type() == node_type::member_expr) {
                const auto* m = static_cast<const member_expr*>(e);
                if (m->is_static) return false;
                if (math::any_component_name(m->member)) return true;
            }
            return is_ref_bindable_lvalue(e);
        }

        static uint8_t arg_capture_kind(const expression* e) noexcept {
            switch (e->get_type()) {
                case node_type::literal_expr:
                case node_type::lambda_expr:
                case node_type::new_expr:
                    return 0;
                case node_type::call_expr:
                case node_type::unary_expr:
                    return arg_capture_ref;
                case node_type::binary_expr:
                    return static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket ? arg_capture_full : arg_capture_ref;
                default:
                    return arg_capture_full;
            }
        }

        // every argument ahead of the last one that may run user code; empty when none needs a capture
        static void stamp_arg_captures(const std::vector<expression_ptr>& args, std::vector<uint8_t>& out) {
            out.clear();
            size_t last = args.size();
            while (last > 0 && callout_free<true>(args[last - 1].get())) { --last; }
            bool any = false;
            for (size_t i = 0; i + 1 < last; ++i) {
                const uint8_t kind = arg_capture_kind(args[i].get());
                if (kind == 0) { continue; }
                if (!any) { out.assign(last - 1, 0); any = true; }
                out[i] = kind | (place_lvalue_argument(args[i].get()) ? arg_capture_lvalue : 0);
            }
        }

        // A reference binds this expression (an argument, a reference declaration's initializer, a cast<T&> operand, a
        // reference return) or a vector component's store writes into it: a member over a base only evaluation names (a computed
        // subscript, a string key) reads as a reference, every member of the chain, so a field reads as its FIELD reference and a
        // math component as its COMPONENT reference (a by-value parameter's binding reads the value through it). A structural chain
        // binds at the bind point instead (detail/ref_lvalue.hpp resolve_ref_lvalue), a returned one reads so too. In a chain a call starts, a reference that is to bind asks the
        // container of each subscript as well (`f().xs[0]`): an element is a place where that is one. A store's and a method's object is kept instead.
        static void stamp_place_read(expression* e, uint8_t kind) {
            const expression* root = e;
            while (root && read_chain_link(root)) { root = link_base(root); }
            const bool binds = kind != member_expr::place_read_argument && !(kind & member_expr::place_read_written);
            const bool in_result = binds && root && (root->get_type() == node_type::call_expr || root->get_type() == node_type::new_expr);
            const bool returned = (kind & member_expr::place_read_returned) != 0;
            uint8_t container = 0;
            while (e) {
                if (in_result && e->get_type() == node_type::binary_expr && read_chain_link(e)) {
                    auto* b = static_cast<binary_expr*>(e);
                    if (b->left_receiver) return;   // the index runs code: the container is taken as a receiver
                    e = b->left.get();
                    if (e->get_type() == node_type::binary_expr) { static_cast<binary_expr*>(e)->transient_element_read = false; }
                    kind &= member_expr::place_read_argument;
                    container = member_expr::place_read_container;
                    continue;
                }
                if (e->get_type() != node_type::member_expr) return;
                auto* m = static_cast<member_expr*>(e);
                if (m->is_static || m->null_safe || !m->object) return;
                const node_type t = m->object->get_type();
                if (!returned && (t == node_type::identifier_expr || t == node_type::this_expr || is_ref_bindable_lvalue(e))) return;
                m->place_read = static_cast<uint8_t>(kind | std::exchange(container, uint8_t{0}));
                kind &= member_expr::place_read_argument;   // the members on the way are read
                e = m->object.get();
            }
        }

        // What a T& function returns or a T& parameter defaults to, either arm of a conditional and past cast<T&>: an element or a member. An arm the
        // parser bound no place for (parser::bound_conditional) stands beside a value, and its member is one (kind 0)
        static void stamp_returned(expression* e, uint8_t kind = member_expr::place_read_field | member_expr::place_read_bound) {
            const node_type t = e ? e->get_type() : node_type::literal_expr;
            if (t == node_type::ternary_expr) {
                for (expression* arm : { static_cast<ternary_expr*>(e)->then_expression.get(), static_cast<ternary_expr*>(e)->else_expression.get() }) {
                    stamp_returned(arm, arm->get_type() == node_type::cast_expr || arm->get_type() == node_type::ternary_expr ? kind : uint8_t{0});
                }
            } else if (t == node_type::cast_expr && static_cast<cast_expr*>(e)->by_reference) {
                stamp_bound_cast(e);
                stamp_returned(static_cast<cast_expr*>(e)->operand.get(), kind);
            } else {
                if (t == node_type::binary_expr && read_chain_link(e)) { static_cast<binary_expr*>(e)->returned_element = true; }
                if (kind) { stamp_place_read(e, static_cast<uint8_t>(kind | member_expr::place_read_returned)); }
            }
        }

        // A call's argument: the place a T& parameter binds
        static void stamp_argument(expression* e) {
            stamp_place_read(e, member_expr::place_read_argument | member_expr::place_read_bound);
            stamp_bound_cast(e, true);
        }

        // What a reference binds or a store replaces whole: a member behind cast<T&> or a conditional's arm is the member itself, which its setter
        // refuses. A cast of one, or of an element, that names no place hands over the value it read, which the binder refuses; a call's value, but for an
        // argument, is a temporary the reference keeps
        static bool stamp_bound_cast(expression* e, bool argument = false) {
            if (e->get_type() == node_type::ternary_expr) {
                const bool part = stamp_bound_cast(static_cast<ternary_expr*>(e)->then_expression.get(), argument);
                return stamp_bound_cast(static_cast<ternary_expr*>(e)->else_expression.get(), argument) || part;
            }
            if (e->get_type() != node_type::cast_expr || !static_cast<cast_expr*>(e)->by_reference) { return false; }
            auto* c = static_cast<cast_expr*>(e);
            const auto* m = c->operand->get_type() == node_type::member_expr ? static_cast<const member_expr*>(c->operand.get()) : nullptr;
            stamp_place_read(c->operand.get(), member_expr::place_read_field | member_expr::place_read_bound);
            const bool part = stamp_bound_cast(c->operand.get(), argument) || (read_chain_link(c->operand.get()) && !(m && m->null_safe));
            c->hands_over = !c->implicit_ref && (argument || part);
            return part;
        }

        // The member a method or a store writes where it stands (`a[i+1].name.append(t)`, `f().owner.reset()`, `a[i+1].name[0] = c`), over a base no
        // structural chain names; not written, it is read as any other
        static void stamp_written_place(expression* e, bool written) {
            for (expression* link = e; link && link->get_type() == node_type::member_expr; link = static_cast<member_expr*>(link)->object.get()) {
                static_cast<member_expr*>(link)->place_read = 0;
            }
            if (written) { stamp_place_read(e, member_expr::place_read_argument | member_expr::place_read_written); }
        }

        // C++ [class.temporary]: `make().part`, `make()->parts[i].x = v` and `make().f()` work on a part of make()'s object, which lives to the end
        // of the full expression. What a name starts keeps nothing
        static void keep_result(expression* e, bool kept = true) {
            e = const_cast<expression*>(written_operand(e));
            if (gives_temporary(e)) { e->result_kept = kept; }
        }

        // `e` is taken by a value: members alone read from a temporary leave it, and of a chain that starts with a subscript the element
        // (ast_node::part_taken), which the links after it then read from alone
        static void stamp_part_taken(expression* e) {
            e = const_cast<expression*>(written_operand(e));
            if (!e) { return; }
            if (e->get_type() == node_type::ternary_expr) {
                stamp_part_taken(static_cast<ternary_expr*>(e)->then_expression.get());
                stamp_part_taken(static_cast<ternary_expr*>(e)->else_expression.get());
                return;
            }
            const expression* root = e;
            expression* first = e;
            bool members = true;
            for (; read_chain_link(root); root = written_operand(link_base(root))) {
                first = const_cast<expression*>(root);
                if (root->get_type() != node_type::member_expr) { members = false; }
                else if (static_cast<const member_expr*>(root)->null_safe || !link_base(root)) { return; }
            }
            if (root != e && root->result_kept && (members || first->get_type() == node_type::binary_expr)) { (members ? e : first)->part_taken = true; }
        }

        // A method call's receiver names a container element or a part of one: a subscript, or members read over one
        static bool element_receiver(const expression* e) noexcept {
            while (e && e->get_type() == node_type::member_expr) {
                const auto* m = static_cast<const member_expr*>(e);
                if (m->is_static || m->null_safe || m->enum_constant) return false;
                e = m->object.get();
            }
            return e && e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket;
        }

        // An element read marked transient, or a conditional of one: its value was taken where it was evaluated
        static bool value_element(const expression* e) noexcept {
            if (e->get_type() == node_type::ternary_expr) {
                const auto* t = static_cast<const ternary_expr*>(e);
                return value_element(t->then_expression.get()) || value_element(t->else_expression.get());
            }
            return e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->transient_element_read;
        }

        // It names a variable, a static or a namespace's variable (a graft's temp, whose name starts with \x01, is read once)
        static bool names_variable(const expression* e) noexcept {
            return e->get_type() == node_type::identifier_expr ? !static_cast<const identifier_expr*>(e)->name.starts_with('\x01')
                                                               : e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static;
        }

        // It is members read from a variable, `this`, a call's result or any value but an element (detail::receiver_path)
        static bool path_receiver(const expression* e) noexcept {
            if (e->get_type() != node_type::member_expr || static_cast<const member_expr*>(e)->is_static || element_receiver(e)) return false;
            for (; e->get_type() == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static; e = static_cast<const member_expr*>(e)->object.get()) {
                const auto* m = static_cast<const member_expr*>(e);
                if (m->null_safe || m->enum_constant || !m->object) return false;
            }
            return e->get_type() != node_type::super_expr;
        }

        // A receiver ahead of an argument that may run user code: an element is taken where it is evaluated, as `auto& r = E;` binds it, and
        // read again at the call: it follows its element while the arguments run, and a removed element raises at the call. So is a T& result,
        // and a variable or members read from one, which the call reads again where it holds no handle (detail::receiver_path). A receiver no
        // argument can move keeps the plain read.
        static bool takes_receiver(const call_expr* c) noexcept {
            if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
            const auto* m = static_cast<const member_expr*>(c->callee.get());
            if (m->is_static || !m->object) return false;
            if (m->object->get_type() == node_type::super_expr) return false;
            for (const auto& a : c->arguments) {
                if (!callout_free<true>(a.get())) return true;
            }
            return false;
        }

        // The verdict on the call's callee, and on its receiver's member links: an element's read as references where the call takes it, any other's
        // the place the method writes (written). The parse stamps with no checker fact (the interpreter's answer, the widest); the vm's compiler
        // stamps again with them.
        static bool stamp_taken_receiver(const call_expr* c, bool arguments_run_code, bool written) noexcept {
            if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
            auto* m = static_cast<member_expr*>(c->callee.get());
            if (m->is_static || !m->object) return false;
            m->receiver_taken = arguments_run_code && takes_receiver(c);
            if (!m->receiver_taken || !element_receiver(m->object.get())) {
                stamp_written_place(m->object.get(), written);
                return m->receiver_taken;
            }
            for (expression* link = m->object.get(); link->get_type() == node_type::member_expr; link = static_cast<member_expr*>(link)->object.get()) {
                static_cast<member_expr*>(link)->place_read = member_expr::place_read_field;
            }
            return true;
        }

        // A string's mutator or a handle's reset, which writes where its receiver stands. A string a taken receiver's path ends at the call finds
        // again itself (detail::receiver_path)
        static bool writes_receiver(const call_expr* c) noexcept {
            if (!c->callee || c->callee->get_type() != node_type::member_expr) return false;
            const std::string_view method = static_cast<const member_expr*>(c->callee.get())->member;
            return takes_receiver(c) ? method == k_handle_reset_name : writes_receiver_storage(method);
        }

        // int/float/bool/char consume a value in every outcome: a matching scalar copies, anything else converts to a fresh
        // value or raises, so nothing retains an un-cloned payload
        static bool hard_scalar(const type_info_ptr& t) noexcept {
            return t && (t->base_type == script_value_type::jai_int_type || t->base_type == script_value_type::jai_float_type ||
                         t->base_type == script_value_type::jai_bool_type || t->base_type == script_value_type::jai_char_type);
        }

        // shared_ptr<T> and weak_ptr<T> take a handle as it is in every outcome: the declaration shares the referent or raises (a class
        // value never becomes a handle) and runs no user code taking it, so a copy of the element is the handle a reference gives
        // a string declaration takes a string element's text as a copy of its handle (a string writes through its copy-on-write gate)
        // and converts anything else to a fresh string or raises, so the element's copy is what a reference would give it
        static bool takes_text(const type_info_ptr& t) noexcept {
            return t && t->base_type == script_value_type::jai_string_type;
        }

        static bool takes_handle(const type_info_ptr& t) noexcept {
            return t && (t->base_type == script_value_type::jai_shared_ptr_type || t->base_type == script_value_type::jai_weak_ptr_type);
        }

        // a declared type every value of which the slot takes as a copy: a declaration's, a by-value return's
        static bool takes_copy(const type_info_ptr& t) noexcept { return hard_scalar(t) || takes_handle(t) || takes_text(t); }

        // what the innermost function returns by value is read for its copy: nothing (no function, a coroutine), what a name's element holds, any element (takes_copy)
        enum class return_reads : uint8_t { none, named, all };
        static return_reads reads_of_return(const type_info_ptr& t) noexcept { return takes_copy(t) ? return_reads::all : return_reads::named; }
        return_reads copied_return = return_reads::none;
        bool store_target = false;   // the expression walked next is what an assignment writes

        // transient_ctx: this expression's RESULT is consumed as a transient value by its parent. place: the parent may bind,
        // write or call through the result (an lvalue use); a value use (place false) of a member only looks through its object.
        void walk_expr(expression* e, bool transient_ctx, bool place = true) {
            if (!e) {
                return;
            }
            stack.guard(e->location);
            const bool stored_into = std::exchange(store_target, false);
            switch (e->get_type()) {
                case node_type::binary_expr: {
                    auto* b = static_cast<binary_expr*>(e);
                    if (b->op.type == token_type::left_bracket) {
                        if (transient_ctx) {
                            b->transient_element_read = true;
                        }
                        // Chain base: its value where the index writes no call and this read is transient, or a getter or an
                        // operator there may take the base's element away (a store's stays the element it writes into, and what a
                        // call returned the reference that tells a place).
                        // Index: always deref'd to a scalar/key immediately, in read AND store-target position.
                        b->left_receiver = !calls_nothing<true>(b->right.get());
                        const bool element = b->left->get_type() == node_type::binary_expr || b->left->get_type() == node_type::ternary_expr;
                        walk_expr(b->left.get(), !b->left_receiver && (transient_ctx || (element && !stored_into && !callout_free<true>(b->right.get()) && is_lvalue_shaped_container(b->left.get()))));
                        walk_expr(b->right.get(), true);
                        keep_result(b->left.get());
                        return;
                    }
                    if (b->op.type == token_type::ampersand_ampersand || b->op.type == token_type::pipe_pipe) {
                        walk_expr(b->left.get(), true);    // truthiness-tested before right runs
                        walk_expr(b->right.get(), true);
                        return;
                    }
                    if (is_value_binary_op(b->op.type)) {
                        const bool stays = !calls_nothing<true>(b->right.get());
                        walk_expr(b->left.get(), !stays, false);
                        walk_expr(b->right.get(), true);   // consumed by the op immediately
                        b->left_receiver = stays && !b->op.joins_text;
                        return;
                    }
                    walk_expr(b->left.get(), false);
                    walk_expr(b->right.get(), false);
                    return;
                }
                case node_type::unary_expr:
                    walk_expr(static_cast<unary_expr*>(e)->operand.get(), false);
                    return;
                case node_type::assignment_expr: {
                    auto* a = static_cast<assignment_expr*>(e);
                    store_target = true;
                    walk_expr(a->target.get(), false);     // store/compound target: always mint
                    if (read_chain_link(a->target.get())) {   // `make()->x = v`: the store is the last to use the object, and who else holds it decides whether it may
                        if (const expression* stored = link_base(a->target.get()); !read_chain_link(stored)) { keep_result(const_cast<expression*>(stored), false); }
                    }
                    if (a->target->get_type() == node_type::member_expr) {
                        const auto* component = static_cast<const member_expr*>(a->target.get());
                        if (!component->is_static && math::any_component_name(component->member)) { stamp_place_read(component->object.get(), member_expr::place_read_argument); }
                    } else if (read_chain_link(a->target.get())) {
                        auto* element = static_cast<binary_expr*>(a->target.get());
                        if (!element->left_receiver) { stamp_written_place(element->left.get(), true); }   // else the index runs code, and what it is read from is taken as a receiver
                    } else {
                        stamp_bound_cast(a->target.get());
                    }
                    walk_expr(a->value.get(), calls_nothing<true>(a->target.get()), false);
                    if (a->op.type == token_type::equal) { stamp_part_taken(a->value.get()); }
                    return;
                }
                case node_type::call_expr: {
                    auto* c = static_cast<call_expr*>(e);
                    const bool element = c->callee && c->callee->get_type() == node_type::binary_expr && std::all_of(c->arguments.begin(), c->arguments.end(), calls_nothing_in<true>);
                    walk_expr(c->callee.get(), element);   // t["go"](x): the function it holds, which no argument replaces
                    const bool math = calls_math(c);       // its arguments are operands: each one's value, taken as it is evaluated
                    for (const auto& arg : c->arguments) {
                        walk_expr(arg.get(), math, !math);
                        if (!math) { stamp_argument(arg.get()); }   // ref-params: always mint
                    }
                    stamp_arg_captures(c->arguments, c->arg_captures);
                    stamp_taken_receiver(c, true, writes_receiver(c));
                    return;
                }
                case node_type::member_expr:
                    walk_expr(static_cast<member_expr*>(e)->object.get(), transient_ctx || !place);
                    if (!static_cast<member_expr*>(e)->is_static) { keep_result(static_cast<member_expr*>(e)->object.get()); }
                    return;
                case node_type::lambda_expr: {
                    auto* l = static_cast<lambda_expr*>(e);
                    for (auto& p : l->parameters) {
                        walk_expr(p.default_value.get(), false);
                        if (p.is_reference) { stamp_returned(p.default_value.get()); }
                    }
                    for (auto& cap : l->captures) {
                        walk_expr(cap.initializer.get(), false);
                        if (!cap.by_reference) { stamp_part_taken(cap.initializer.get()); }
                    }
                    const return_reads outer_copied_return = std::exchange(copied_return, reads_of_return(l->return_type));
                    walk_stmt(l->body.get());
                    copied_return = outer_copied_return;
                    return;
                }
                case node_type::new_expr: {
                    auto* n = static_cast<new_expr*>(e);
                    for (const auto& arg : n->arguments) {
                        walk_expr(arg.get(), false);
                        stamp_argument(arg.get());
                    }
                    stamp_arg_captures(n->arguments, n->arg_captures);
                    return;
                }
                case node_type::include_expr:
                    walk_expr(static_cast<include_expr*>(e)->path_expr.get(), false);
                    return;
                case node_type::import_expr:
                    for (const auto& a : static_cast<import_expr*>(e)->path_exprs) walk_expr(a.get(), false);
                    return;
                case node_type::ternary_expr: {
                    auto* t = static_cast<ternary_expr*>(e);
                    walk_expr(t->condition.get(), true);   // consumed before either branch runs
                    walk_expr(t->then_expression.get(), transient_ctx, place);
                    walk_expr(t->else_expression.get(), transient_ctx, place);
                    return;
                }
                case node_type::array_literal_expr:
                    for (const auto& el : static_cast<array_literal_expr*>(e)->elements) {
                        walk_expr(el.get(), false, false);
                        stamp_part_taken(el.get());
                    }
                    return;
                case node_type::map_literal_expr:
                    for (const auto& [k, v] : static_cast<map_literal_expr*>(e)->entries) {
                        walk_expr(k.get(), false, false);
                        walk_expr(v.get(), false, false);
                        stamp_part_taken(v.get());
                    }
                    return;
                case node_type::throw_expr:
                    walk_expr(static_cast<throw_expr*>(e)->value.get(), false, false);
                    return;
                case node_type::yield_expr:
                    walk_expr(static_cast<yield_expr*>(e)->value.get(), false);
                    stamp_part_taken(static_cast<yield_expr*>(e)->value.get());
                    return;
                case node_type::cast_expr:
                    walk_expr(static_cast<cast_expr*>(e)->operand.get(), !static_cast<cast_expr*>(e)->by_reference && builtin_type(static_cast<cast_expr*>(e)->target.get()));
                    if (static_cast<cast_expr*>(e)->by_reference) { stamp_place_read(static_cast<cast_expr*>(e)->operand.get(), member_expr::place_read_field); }
                    return;
                default:
                    return;   // literal/identifier/this/super: leaves
            }
        }

        void walk_stmt(statement* s) {
            if (!s) {
                return;
            }
            stack.guard(s->location);
            switch (s->get_type()) {
                case node_type::expression_stmt:
                    walk_expr(static_cast<expression_stmt*>(s)->expression.get(), false);
                    return;
                case node_type::block_stmt:
                    for (const auto& d : static_cast<block_stmt*>(s)->declarations) {
                        walk_stmt(d.get());
                    }
                    return;
                case node_type::if_stmt: {
                    auto* i = static_cast<if_stmt*>(s);
                    walk_expr(i->condition.get(), true);
                    walk_stmt(i->then_statement.get());
                    walk_stmt(i->else_statement.get());
                    return;
                }
                case node_type::while_stmt: {
                    auto* w = static_cast<while_stmt*>(s);
                    walk_expr(w->condition.get(), true);
                    walk_stmt(w->body.get());
                    return;
                }
                case node_type::for_stmt: {
                    auto* f = static_cast<for_stmt*>(s);
                    walk_stmt(f->initializer.get());
                    walk_expr(f->condition.get(), true);
                    walk_expr(f->update.get(), false);
                    walk_stmt(f->body.get());
                    return;
                }
                case node_type::range_for_stmt: {
                    auto* r = static_cast<range_for_stmt*>(s);
                    walk_expr(r->container.get(), false);  // subject may be iterated by reference
                    walk_stmt(r->body.get());
                    return;
                }
                case node_type::parallel_for_stmt: {
                    auto* pf = static_cast<parallel_for_stmt*>(s);
                    walk_expr(pf->container.get(), false);  // container is bound live for the region
                    walk_stmt(pf->body.get());
                    return;
                }
                case node_type::return_stmt: {
                    auto* r = static_cast<return_stmt*>(s);
                    const bool copied = copied_return == return_reads::all || (copied_return == return_reads::named && !reads_part_of_temporary(r->value.get()));
                    walk_expr(r->value.get(), copied && !r->binds_reference, r->binds_reference);
                    if (r->binds_reference) { stamp_returned(r->value.get()); }
                    else if (copied_return != return_reads::all) { stamp_part_taken(r->value.get()); }
                    return;
                }
                case node_type::try_stmt: {
                    auto* t = static_cast<try_stmt*>(s);
                    walk_stmt(t->try_block.get());
                    walk_stmt(t->catch_block.get());
                    return;
                }
                case node_type::switch_stmt: {
                    auto* sw = static_cast<switch_stmt*>(s);
                    walk_expr(sw->condition.get(), true);   // its value, taken once ahead of the cases
                    for (const auto& c : sw->cases) {
                        walk_stmt(c.get());
                    }
                    walk_stmt(sw->default_case.get());
                    return;
                }
                case node_type::case_stmt: {
                    auto* c = static_cast<case_stmt*>(s);
                    walk_expr(c->value.get(), false);
                    for (const auto& b : c->body) {
                        walk_stmt(b.get());
                    }
                    return;
                }
                case node_type::default_stmt:
                    for (const auto& b : static_cast<default_stmt*>(s)->body) {
                        walk_stmt(b.get());
                    }
                    return;
                case node_type::statement_decl:
                    walk_stmt(static_cast<statement_decl*>(s)->statement.get());
                    return;
                case node_type::variable_decl: {
                    // HARD-SCALAR declared types (int/float/bool/char - not auto/var)
                    // consume the initializer as a VALUE in every outcome: a matching
                    // scalar copies (copy IS clone), anything else converts to a fresh
                    // value or errors before storing - no path can retain the un-cloned
                    // payload, so the read is transient (the profiled dominant GLOOM
                    // shape: `float d = ch[ci]` minted a holder the decl then dropped).
                    // auto/var stay unmarked (they store heavy payloads as-is - an
                    // un-cloned transient copy would alias the element); reference-typed
                    // decls bind their initializer and compile via the decl_ref ops.
                    auto* d = static_cast<variable_decl*>(s);
                    walk_expr(d->initializer.get(), takes_copy(d->type), d->type && d->type->base_type == script_value_type::jai_reference_type);
                    if (d->type && d->type->base_type == script_value_type::jai_reference_type) {
                        stamp_place_read(d->initializer.get(), static_cast<uint8_t>(member_expr::place_read_field | (d->is_const ? 0 : member_expr::place_read_bound)));
                        if (d->initializer && !d->is_const) { stamp_bound_cast(d->initializer.get()); }
                    } else if (!takes_copy(d->type)) {
                        stamp_part_taken(d->initializer.get());
                    }
                    return;
                }
                case node_type::function_decl: {
                    auto* fd = static_cast<function_decl*>(s);
                    for (auto& p : fd->parameters) {
                        walk_expr(p.default_value.get(), false);
                        if (p.is_reference) { stamp_returned(p.default_value.get()); }
                    }
                    for (auto& ci : fd->initializers) {
                        for (const auto& arg : ci.arguments) {
                            walk_expr(arg.get(), false);
                        }
                        walk_expr(ci.value.get(), false);
                        stamp_part_taken(ci.value.get());
                        stamp_arg_captures(ci.arguments, ci.arg_captures);
                    }
                    const return_reads outer_copied_return = std::exchange(copied_return, fd->is_coroutine ? return_reads::none : reads_of_return(fd->return_type));
                    walk_stmt(fd->body.get());
                    copied_return = outer_copied_return;
                    return;
                }
                case node_type::class_decl:
                    for (const auto& m : static_cast<class_decl*>(s)->members) {
                        walk_stmt(m.declaration.get());
                    }
                    return;
                case node_type::namespace_decl:
                    for (const auto& d : static_cast<namespace_decl*>(s)->declarations) {
                        walk_stmt(d.get());
                    }
                    return;
                case node_type::expression_decl:
                    walk_expr(static_cast<expression_decl*>(s)->expression.get(), false);
                    return;
                case node_type::destructuring_decl:
                    walk_expr(static_cast<destructuring_decl*>(s)->initializer.get(), false);
                    return;
                case node_type::include_decl:
                    walk_expr(static_cast<include_decl*>(s)->path_expr.get(), false);
                    return;
                case node_type::import_decl:
                    walk_expr(static_cast<import_decl*>(s)->path_expr.get(), false);
                    return;
                default:
                    return;   // break/continue/fallthrough/enum: leaves
            }
        }
    };

    inline void mark_transient_reads(const std::vector<declaration_ptr>& program) {
        transient_read_marker marker;
        for (const auto& d : program) {
            marker.walk_stmt(d.get());
        }
    }

    // ---- Read chains ("Temporaries") ----
    // A link is a member read or a subscript. held_chain_root: the temporary the chain a link reads from starts at, which a store through it is
    // guarded by, else null
    inline const expression* held_chain_root(const expression* outer) {
        const expression* e = read_chain_link(outer) ? link_base(outer) : nullptr;
        if (!e || !read_chain_link(e)) { return nullptr; }
        while (e && read_chain_link(e)) { e = link_base(e); }
        return e && chain_root_is_temporary(e) ? e : nullptr;
    }

    // `const T& r = make().parts.back();`: r may name a part only the temporary a call, a constructor or a literal made keeps, reached by members,
    // subscripts and method calls. `lends` knows a call that hands out a T&, which is no temporary
    template <class Lends>
    bool names_into_temporary(const expression* e, Lends&& lends, bool linked = false) {
        for (;;) {
            e = written_operand(e);
            if (!e) { return false; }
            if (e->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(e)->by_reference) { e = static_cast<const cast_expr*>(e)->operand.get(); continue; }
            if (e->get_type() == node_type::ternary_expr) {
                const auto* t = static_cast<const ternary_expr*>(e);
                return names_into_temporary(t->then_expression.get(), lends, linked) || names_into_temporary(t->else_expression.get(), lends, linked);
            }
            if (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::question_question) {
                const auto* b = static_cast<const binary_expr*>(e);
                return names_into_temporary(b->left.get(), lends, linked) || names_into_temporary(b->right.get(), lends, linked);
            }
            if (read_chain_link(e)) {
                e = link_base(e);
            } else if (e->get_type() == node_type::call_expr) {
                const auto* call = static_cast<const call_expr*>(e);
                if (linked && !lends(*call)) { return true; }
                if (!read_chain_link(call->callee.get())) { return false; }
                e = link_base(call->callee.get());
            } else {
                return linked && chain_root_is_temporary(e);
            }
            linked = true;
        }
    }

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_TRANSIENT_READ_HPP__
