#pragma once

// Capture-source ladder shared VERBATIM by the interpreter (visit_lambda_expr) and the vm
// (exec_closure): the SOURCE a captured name binds to, resolved in the runtime's own
// order - the enclosing frame's slot (locals and parameters), the member scope when
// active (the function's own env scopes below the floor, then fields / static fields /
// a hybrid's C++ property; a default capture takes the instance for any of them), then the environment
// chain from the creating env (definition env -> global). A same-named global never wins
// over a slot or a member. The capture KIND is the caller's: [&]/[&x] cell-share the
// source, [=]/[x] snapshot it, [] captures nothing; a C++ property binds through
// bind_cpp_property_ref / read_bare_cpp_property. An explicit [x]/[&x] takes variables
// only (slot, own scope, chain): a member is not a capturable variable (C++: ill-formed),
// so [field] keeps the undefined-capture text whether or not a global shares the name.
// A program-scope (global or namespace) variable is never captured by default: [=], [&]
// and capture-free [] resolve it when the lambda runs; [&g] is the same as not listing it, and only
// an explicit [g] (or an init-capture [x = g]) copies it at creation.

#include <jaiscript/detail/member_scope.hpp>
#include <functional>
#include <utility>
#include <vector>

namespace jai::detail {

struct capture_source {
    enum class kind : uint8_t { miss, slot, own_scope, member, cpp_property, shadow, chain, denied };
    kind what = kind::miss;
    script_value* cell = nullptr;   // slot / own_scope / member / chain: stable storage
    member_probe_hit property;      // cpp_property: the probe (instance, _get_ accessor, getter id)
    std::optional<error_propagator> access_error;   // denied: a member out of reach (bare_member_access)
    bool global = false;            // chain: the root environment owns the cell (a program-scope variable)
    bool class_static = false;      // member: a static field, which no lambda captures: every capture list names it through its one cell; shadow: a static method

    // Default captures take every cell; explicit captures take variables only
    bool is_variable() const {
        return what == kind::slot || what == kind::own_scope || what == kind::chain;
    }
};

// The environment that owns sym along the chain from `from` is the root (no parent)
inline bool owned_by_root(environment* from, uint64_t sym) {
    for (environment* e = from; e; e = e->parent_raw()) {
        if (e->get_own_value_ptr(sym)) { return e->is_program_scope(); }
    }
    return false;
}

// A closure parents on its program scope (the global environment or a namespace's), never a creating frame
inline environment* program_scope_of(environment* env) {
    while (env && !env->is_program_scope()) {
        env = env->parent_raw();
    }
    return env;
}

inline std::shared_ptr<environment> lambda_parent_scope(std::shared_ptr<environment> env) {
    while (env && !env->is_program_scope()) {
        env = env->get_parent();
    }
    return env;
}

// written_in: the class the creating code is written in, for a caller whose environment does not name it (the vm's lazy frame); null:
// the environment's
inline capture_source resolve_capture_source(script_value* frame_slot_cell,
                                             environment* current,
                                             const member_scope_ctx& scope,
                                             uint64_t sym,
                                             const class_definition* const* written_in = nullptr) {
    capture_source src;
    if (frame_slot_cell) {
        src.what = capture_source::kind::slot;
        src.cell = frame_slot_cell;
        return src;
    }
    if (scope.active()) {
        if (script_value* own = own_scope_lookup(current, scope.floor, sym)) {
            src.what = capture_source::kind::own_scope;
            src.cell = own;
            return src;
        }
        auto hit = probe_member_scope(scope.state, scope.this_storage, scope.statics, sym, /*want_methods*/ true);
        if (hit) {
            if (auto access = bare_member_access(hit, sym, written_in ? *written_in : current ? current->find_access_context() : nullptr); !access) [[unlikely]] {
                src.what = capture_source::kind::denied;   // capturing reads the member: the closure's creation raises
                src.access_error = access.error_value();
                return src;
            }
        }
        switch (hit.what) {
        case member_probe_hit::kind::field:
        case member_probe_hit::kind::static_field:
            src.what = capture_source::kind::member;
            src.cell = hit.value_ptr;
            src.class_static = hit.what == member_probe_hit::kind::static_field;
            return src;
        case member_probe_hit::kind::cpp_property:
            src.what = capture_source::kind::cpp_property;
            src.property = std::move(hit);
            return src;
        case member_probe_hit::kind::method:
            src.what = capture_source::kind::shadow;
            src.class_static = !hit.instance;
            return src;
        case member_probe_hit::kind::miss:
            break;
        }
        environment* start = scope.floor ? scope.floor : current;
        src.cell = start->get_value_ptr(sym);
        if (src.cell) { src.global = owned_by_root(start, sym); }
    } else {
        src.cell = current->get_value_ptr(sym);
        if (src.cell) { src.global = owned_by_root(current, sym); }
    }
    if (src.cell) src.what = capture_source::kind::chain;
    return src;
}

// A capture check that probed an instance's members holds for its receiver's class alone: a base method's lambda may meet a derived one
inline bool capture_check_reads_receiver(const member_scope_ctx& scope) {
    return scope.state == member_scope_state::instance && scope.this_storage;
}

// The class whose members a receiver's probe reads (probe_member_scope's instance row); null where it reads none
inline const class_definition* capture_check_receiver_class(script_value* this_storage) {
    if (!this_storage || this_storage->is_null()) { return nullptr; }
    const auto type = this_storage->type();
    if (type != script_value_type::jai_object_type && type != script_value_type::jai_shared_ptr_type) { return nullptr; }
    const class_instance* instance = this_storage->peek_class_instance();
    return instance ? instance->get_class_definition() : nullptr;
}

// A receiver's verdict is kept for its class until any class is declared again or a class's members or layout move
struct capture_check_key {
    const class_definition* receiver = nullptr;
    uint64_t class_epoch = 0;
    uint64_t layout_epoch = 0;
};
inline bool capture_check_kept_for(const lambda_expr& lambda, const capture_check_key& key) {
    return key.receiver && lambda.capture_list_receiver == key.receiver && lambda.capture_list_class_epoch == key.class_epoch &&
           lambda.capture_list_layout_epoch == key.layout_epoch;
}
inline void keep_capture_check(const lambda_expr& lambda, const capture_check_key& key) {
    lambda.capture_list_receiver = key.receiver;
    lambda.capture_list_class_epoch = key.class_epoch;
    lambda.capture_list_layout_epoch = key.layout_epoch;
}

// A default capture that names a member of the enclosing instance (a field, a C++ property, a method) captures the instance,
// as one that names this does (C++: [=] and [&] capture this); the body reaches the member through it
inline bool default_capture_takes_instance(const capture_source& src, const member_scope_ctx& scope) {
    return scope.this_storage && (src.what == capture_source::kind::member || src.what == capture_source::kind::cpp_property ||
                                  src.what == capture_source::kind::shadow);
}

// A static field named where no instance is (a static method) is never copied: [=] reads the one static, as C++ does
inline bool default_capture_shares(const capture_source& src, bool by_reference) {
    return by_reference || src.what == capture_source::kind::member;
}

// The vm keeps its member scope on the frame (call_frame scope_*; the interpreter passes
// member_scope_ itself). An uncomputed frame reads as no scope.
inline member_scope_ctx frame_member_scope(const call_frame& locals) {
    member_scope_ctx ctx;
    ctx.state = static_cast<member_scope_state>(locals.scope_state);
    ctx.floor = locals.scope_floor;
    ctx.this_storage = locals.scope_this;
    ctx.statics = locals.scope_static;
    return ctx;
}

// Where a parallel region finds a bare name: as a lambda written there would, the enclosing frame's own locals ahead of all
struct name_standpoint {
    std::shared_ptr<environment> env;
    member_scope_ctx members;
    const class_definition* written_in = nullptr;
    const std::vector<std::pair<uint64_t, size_t>>* frame_names = nullptr;     // (symbol, slot)
    const std::function<const script_value*(size_t)>* frame_slot = nullptr;   // null for a slot that is not live
    std::vector<bool> const_loops = {};   // the auto& loop variables that walk a const's own elements (detail::const_loops_walked)

    capture_source find(uint64_t id) const {
        const script_value* local = nullptr;
        for (size_t i = 0; frame_names && !local && i < frame_names->size(); ++i) {
            if ((*frame_names)[i].first == id) { local = (*frame_slot)((*frame_names)[i].second); }
        }
        return resolve_capture_source(const_cast<script_value*>(local), env.get(), members, id, &written_in);
    }
};
// A closure's, by its environment (a function with none: the scope its names stand in)
inline name_standpoint closure_standpoint(std::shared_ptr<environment> env) {
    call_frame locals;
    compute_member_scope(locals, env.get(), env.get());
    const class_definition* const written_in = env->find_access_context();
    return {std::move(env), frame_member_scope(locals), written_in};
}

} // namespace jai::detail
