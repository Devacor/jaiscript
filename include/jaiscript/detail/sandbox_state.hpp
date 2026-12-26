#pragma once

#ifndef __JAISCRIPT_DETAIL_SANDBOX_STATE_HPP__
#define __JAISCRIPT_DETAIL_SANDBOX_STATE_HPP__

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace jai {
    class script_value;
    class class_definition;
    class script_class_definition;
    class ast_node;
    class type_info;
    namespace sandbox_detail { struct sandbox_frame; }
}

namespace jai::detail {

    struct sandbox_static_root {
        class_definition* cls = nullptr;
        uint64_t field_id = 0;
        script_value* cell = nullptr;
    };

    struct sandbox_root_lists {
        std::vector<script_value*> root_cells;
        std::vector<sandbox_static_root> static_roots;
        std::vector<script_value*> held_roots;
        std::vector<std::pair<uint64_t*, uint64_t>> static_local_applied;
    };

    struct sandbox_scope_state {
        uint8_t status = 0; // static_cast<uint8_t>(sandbox_status)
        size_t hook_errors = 0;
        std::string last_hook_error;
    };

    struct control_block_base;
    struct execution_limits;
    void sandbox_park_dealloc_array(control_block_base* cb) noexcept;
    void sandbox_park_dealloc_map(control_block_base* cb) noexcept;
    void sandbox_park_dealloc_fn(control_block_base* cb) noexcept;
    bool bind_homed_block_account(control_block_base* cb, int kind, execution_limits& limits) noexcept;
    engine* engine_of_homed_block(const void* home) noexcept;

    struct clone_context {
        std::vector<uint64_t> sym_map;
        std::unordered_map<const type_info*, type_info*> type_map;
        std::unordered_map<const ast_node*, std::shared_ptr<ast_node>> ast_shared_map;
        std::unordered_map<const ast_node*, ast_node*> ast_raw_map;
        std::vector<std::pair<const script_value*, script_value*>> static_local_cells;
    };

    struct engine_sandbox_state;

    // A snapshot_scope that holds nothing, made by its bound class (stdlib/rollback.cpp): what a rollback brings back for a
    // scope held by value that died since the checkpoint
    script_value make_spent_snapshot_scope(engine& eng);

    // Cross-engine cloning helpers for stdlib::script_pair (avoids per-engine map registration in register_all)
    bool script_pair_extract(const void* raw_pair, const script_value*& out_first,
                             const script_value*& out_second, bool& out_key_first) noexcept;
    std::shared_ptr<void> script_pair_create_empty(engine* eng, bool key_first);
    script_value* script_pair_slot(void* raw_pair, bool is_second) noexcept;

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_SANDBOX_STATE_HPP__
