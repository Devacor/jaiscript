#pragma once

#include <jaiscript/core/engine.hpp>
#include <memory>

namespace jai {
namespace stdlib {

    // Opt-in snapshot scopes for scripts: registers [[nodiscard]] snapshot() and the
    // snapshot_scope handle class (rollback / discard / active / expired / hook_error_count /
    // last_hook_error). Intentionally NOT called by register_all(): hosts that reserve
    // checkpoints for C++ (such as request servers like jai_spider) simply omit this call.
    void register_rollback(engine& eng_ref);
    inline void register_rollback(const std::shared_ptr<engine>& eng_ptr) { register_rollback(*eng_ptr); }
    inline void register_rollback(engine* eng_ptr) { register_rollback(*eng_ptr); }

} // namespace stdlib
} // namespace jai
