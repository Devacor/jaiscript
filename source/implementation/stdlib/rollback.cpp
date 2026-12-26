#include <jaiscript/stdlib/rollback.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/sandbox_state.hpp>
#include <jaiscript/serialization/archive.hpp>

#include <memory>
#include <string>

namespace jai {
namespace stdlib {

namespace rollback_detail {

    // Copyable script-side handle sharing one RAII jai::snapshot_scope so scripts can pass scopes
    // between functions or hold them in a local array<snapshot_scope> ring without double-rollback.
    struct script_snapshot_scope {
        std::shared_ptr<snapshot_scope> scope;

        script_snapshot_scope() = default;
        explicit script_snapshot_scope(snapshot_scope&& s)
            : scope(std::make_shared<snapshot_scope>(std::move(s))) {}

        void rollback() {
            if (!scope) { return; }
            engine* eng = detail::engine_access::sandbox_scope_engine(*scope);
            const uint64_t id = detail::engine_access::sandbox_scope_id(*scope);
            const bool alive = detail::engine_access::sandbox_scope_engine_alive(*scope);
            if (!eng || !alive || id == 0) {
                detail::engine_access::sandbox_scope_disarm_local(*scope);
                return;
            }
            if (detail::engine_access::parallel_region_active(*eng)) {
                throw runtime_error("snapshot_scope::rollback() cannot be called inside a parallel region");
            }
            if (eng->rolling_back()) {
                throw runtime_error("Cannot open, discard, or roll back a snapshot inside a rollback hook");
            }
            try {
                detail::engine_access::sandbox_rollback_checked(*eng, id);
                detail::engine_access::sandbox_scope_disarm_local(*scope);
            } catch (...) {
                // If sandbox_rollback() already popped/expired this frame (e.g. Rule D expired error),
                // disarm the handle so its destructor will not attempt a redundant rollback.
                // If a budget check threw BEFORE popping, leave it armed so stack unwind still rolls back.
                if (!scope->active()) {
                    detail::engine_access::sandbox_scope_disarm_local(*scope);
                }
                throw;
            }
        }

        void discard() {
            if (!scope) { return; }
            engine* eng = detail::engine_access::sandbox_scope_engine(*scope);
            const bool alive = detail::engine_access::sandbox_scope_engine_alive(*scope);
            if (eng && alive) {
                if (detail::engine_access::parallel_region_active(*eng)) {
                    throw runtime_error("snapshot_scope::discard() cannot be called inside a parallel region");
                }
                if (eng->rolling_back()) {
                    throw runtime_error("Cannot open, discard, or roll back a snapshot inside a rollback hook");
                }
            }
            scope->discard();
        }

        bool active() const {
            return scope && scope->active();
        }

        bool expired() const {
            return scope && scope->expired();
        }

        script_int hook_error_count() const {
            return scope ? static_cast<script_int>(scope->hook_error_count()) : 0;
        }

        std::string last_hook_error() const {
            return scope ? scope->last_hook_error() : std::string{};
        }
    };

    script_value refuse_snapshot_scope_archive(const script_value&, const class_definition&, engine*) {
        throw serialization_error("Cannot serialize a snapshot_scope");
    }

} // namespace rollback_detail

} // namespace stdlib

script_value detail::make_spent_snapshot_scope(engine& eng) {
    return eng.make_object<stdlib::rollback_detail::script_snapshot_scope>();
}

namespace stdlib {

    void register_rollback(engine& eng_ref) {
        detail::engine_access::library_names own_names(eng_ref);
        using handle = rollback_detail::script_snapshot_scope;

        // Mark snapshot_scope local_only BEFORE dynamic_binder::build() so prewarm_handle_type
        // propagates local_only to shared_ptr<snapshot_scope> and reference twins automatically.
        type_info* scope_ti = detail::engine_access::get_type_info_object(eng_ref, "snapshot_scope");
        if (scope_ti) {
            scope_ti->local_only = true;
            detail::engine_access::set_local_only_type(eng_ref, scope_ti);
        }

        dynamic_binder<handle>(eng_ref, "snapshot_scope")
            .strict_signatures()
            .constructor<>(jai::serial)
            .method("rollback", [](handle& self) { self.rollback(); }, jai::serial)
            .method("discard", [](handle& self) { self.discard(); }, jai::serial)
            .method("active", [](const handle& self) -> bool { return self.active(); }, jai::serial)
            .method("expired", [](const handle& self) -> bool { return self.expired(); }, jai::serial)
            .method("hook_error_count", [](const handle& self) -> script_int { return self.hook_error_count(); }, jai::serial)
            .method("last_hook_error", [](const handle& self) -> std::string { return self.last_hook_error(); }, jai::serial)
            .build();

        if (auto cls = detail::engine_access::get_class_definition(eng_ref, "snapshot_scope")) {
            cls->set_archive_form(&rollback_detail::refuse_snapshot_scope_archive);
        }
        detail::engine_access::library_class(eng_ref, "snapshot_scope");

        engine* eng = &eng_ref;
        eng_ref.add_function("snapshot", [eng]() -> handle {
            return handle(eng->snapshot());
        }, jai::nodiscard, jai::serial);
        detail::engine_access::register_host_object_result(
            eng_ref, "snapshot", 0, detail::engine_access::get_type_info_object(eng_ref, "snapshot_scope"));
    }

} // namespace stdlib
} // namespace jai
