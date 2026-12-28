// Sandbox (mutable-state checkpoint / rollback) and engine memory census.
// Snapshot-copy implementation with zero hot-path hooks when no sandbox is open:
// - E1: rollback suppresses script ~T() on displaced objects; C++ destructors and exiting stack
//   locals run normally. Opt-in rollback hooks (on_rollback_destroy, on_rollback_create,
//   on_rollback_update / on_rollback_update(prev)) run with engine::rolling_back() == true.
// - E-prime (instances & containers): open checkpoints are invisible to script. Pure script
//   class_instance and sandbox_scope handles are held via weaker_ptr<object_holder>; snapshotted
//   script_array / script_map / script_function_node blocks are watched via cb->dealloc_fn parking
//   (0 instructions added to normal loads, stores, allocations, or frees) so dropping a container
//   or closure runs ~T(), updates use_count(), and expires weak_ptr at the exact drop point while
//   rollback resurrects parked shells in place at their exact address.
// - C: container restoration routes through script_array / script_map / script_utf8 view invalidation.
// - D: keyed on script call depth at rollback time (depth 0 restores structural changes BEFORE
//   instance resurrection; depth > 0 expires scopes whose program changed structurally without
//   deleting code under live frames).
// - Budgets: snapshot/rollback work is metered via detail::work_meter; retained checkpoint bytes
//   (including retained instance blocks and parked container shells) are charged to
//   execution_limits::memory_used and refunded on release/rollback/teardown; terminal_error is never
//   cleared mid-script.

#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/script_map.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/coroutine_snapshot.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/release_machine.hpp>
#include <jaiscript/detail/sandbox_state.hpp>
#include <jaiscript/detail/work_budget.hpp>

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace jai {

namespace sandbox_detail {

// ============================================================================
// Container E-prime: zero-overhead cb->dealloc_fn park registry
// ============================================================================
// Only touched when a sandbox checkpoint is open (and only for containers/closures actually
// snapshotted). Normal execution pays 0 branches on loads, stores, allocations, and frees.
struct park_entry {
    void (*orig_dealloc)(detail::control_block_base*) = nullptr;
    uint32_t watch_count = 0;
    bool parked = false;
    bool pending_charge = false;
    size_t shell_bytes = 0;
    size_t charged_shell = 0;
    engine* owner = nullptr;
};

struct park_registry {
    std::mutex mu;
    std::unordered_map<detail::control_block_base*, park_entry> entries;
    std::atomic<size_t> pending_count{0};

    void apply_pending_locked(park_entry& e) noexcept {
        if (!e.pending_charge || !e.owner) { return; }
        if (detail::engine_access::parallel_region_active(*e.owner)) { return; }
        e.pending_charge = false;
        pending_count.fetch_sub(1, std::memory_order_relaxed);
        auto& lim = detail::engine_access::execution_limits(*e.owner);
        if (lim.memory_armed() && e.charged_shell == 0) {
            const size_t charge = detail::rounded_charge(e.shell_bytes);
            lim.memory_used += charge;
            e.charged_shell = charge;
        }
    }

    void flush_pending_charges(engine* eng) noexcept {
        if (!eng || pending_count.load(std::memory_order_relaxed) == 0) { return; }
        if (detail::engine_access::parallel_region_active(*eng)) { return; }
        std::scoped_lock lock(mu);
        for (auto& [cb, e] : entries) {
            (void)cb;
            apply_pending_locked(e);
        }
    }

    void on_park_dealloc(detail::control_block_base* cb) noexcept {
        void (*fallback)(detail::control_block_base*) = nullptr;
        {
            std::scoped_lock lock(mu);
            auto it = entries.find(cb);
            if (it == entries.end()) {
                return;
            }
            if (it->second.watch_count == 0) {
                fallback = it->second.orig_dealloc;
                entries.erase(it);
            } else {
                it->second.parked = true;
                if (it->second.owner) {
                    // Thread safety: never write non-atomic execution_limits::memory_used from a parallel worker thread;
                    // defer shell charge until fold on owner thread (flushed on watch/unwatch/sandbox/rollback/release).
                    if (detail::engine_access::parallel_region_active(*it->second.owner)) {
                        if (!it->second.pending_charge) {
                            it->second.pending_charge = true;
                            pending_count.fetch_add(1, std::memory_order_relaxed);
                        }
                    } else {
                        auto& lim = detail::engine_access::execution_limits(*it->second.owner);
                        if (lim.memory_armed() && it->second.charged_shell == 0) {
                            const size_t charge = detail::rounded_charge(it->second.shell_bytes);
                            lim.memory_used += charge;
                            it->second.charged_shell = charge;
                        }
                    }
                }
                return;
            }
        }
        if (fallback) { fallback(cb); }
    }

    // kind: 0 = script_array, 1 = script_map, 2 = script_function_node
    bool watch(detail::control_block_base* cb, size_t shell_bytes, engine* eng, int kind) {
        if (!cb || !eng) { return false; }
        auto& lim = detail::engine_access::execution_limits(*eng);
        if (!detail::bind_homed_block_account(cb, kind, lim)) { return false; }
        std::scoped_lock lock(mu);
        auto it = entries.find(cb);
        if (it == entries.end()) {
            park_entry e;
            e.orig_dealloc = cb->dealloc_fn;
            e.watch_count = 1;
            e.parked = false;
            e.shell_bytes = shell_bytes;
            e.owner = eng;
            cb->dealloc_fn = (kind == 0) ? &detail::sandbox_park_dealloc_array
                           : (kind == 1) ? &detail::sandbox_park_dealloc_map
                                         : &detail::sandbox_park_dealloc_fn;
            entries.emplace(cb, e);
        } else {
            ++it->second.watch_count;
            apply_pending_locked(it->second);
        }
        return true;
    }

    bool is_parked(detail::control_block_base* cb) noexcept {
        if (!cb) { return false; }
        std::scoped_lock lock(mu);
        auto it = entries.find(cb);
        return it != entries.end() && it->second.parked;
    }

    bool claim_parked(detail::control_block_base* cb) noexcept {
        if (!cb) { return false; }
        std::scoped_lock lock(mu);
        auto it = entries.find(cb);
        if (it == entries.end() || !it->second.parked) { return false; }
        it->second.parked = false;
        if (it->second.pending_charge) {
            it->second.pending_charge = false;
            pending_count.fetch_sub(1, std::memory_order_relaxed);
        }
        if (it->second.owner && it->second.charged_shell) {
            auto& lim = detail::engine_access::execution_limits(*it->second.owner);
            lim.memory_used -= (std::min)(lim.memory_used, it->second.charged_shell);
            it->second.charged_shell = 0;
        }
        return true;
    }

    void unwatch(detail::control_block_base* cb) noexcept {
        if (!cb) { return; }
        void (*to_free)(detail::control_block_base*) = nullptr;
        {
            std::scoped_lock lock(mu);
            auto it = entries.find(cb);
            if (it == entries.end()) { return; }
            if (it->second.watch_count > 1) {
                --it->second.watch_count;
                apply_pending_locked(it->second);
                return;
            }
            if (it->second.pending_charge) {
                it->second.pending_charge = false;
                pending_count.fetch_sub(1, std::memory_order_relaxed);
            }
            if (it->second.owner && it->second.charged_shell) {
                auto& lim = detail::engine_access::execution_limits(*it->second.owner);
                lim.memory_used -= (std::min)(lim.memory_used, it->second.charged_shell);
                it->second.charged_shell = 0;
            }
            if (it->second.parked) {
                to_free = it->second.orig_dealloc;
            } else {
                cb->dealloc_fn = it->second.orig_dealloc;
            }
            entries.erase(it);
        }
        if (to_free) { to_free(cb); }
    }
};

// ============================================================================
// Non-owning snapshot values & per-node snapshots (E-prime)
// ============================================================================
struct snap_value {
    enum class kind_t : uint8_t { plain, weak_instance, weak_scope, weak_array, weak_map, weak_function, weak_coroutine, weak_ref_cell };
    kind_t kind = kind_t::plain;
    script_value plain{std::monostate{}, nullptr};
    weaker_ptr<script_value::object_holder> weak_holder;
    void* raw_node = nullptr;
    type_info_ptr stamp = nullptr;

    snap_value() = default;
    explicit snap_value(script_value v) : kind(kind_t::plain), plain(std::move(v)) {}
};

struct snap_obj_slot {
    bool is_weak = false;
    bool is_scope = false;
    bool is_coroutine = false;
    strong_ptr<script_value::object_holder> strong_holder;
    weaker_ptr<script_value::object_holder> weak_holder;
    coroutine_handle* raw_coroutine = nullptr;
    type_info_ptr tag = nullptr;
};

struct array_snapshot {
    script_array* raw_ptr = nullptr;
    detail::control_block_base* cb = nullptr;
    strong_ptr<script_array> strong_arr; // populated ONLY for dense scalar/vec/string/inline arrays (no park needed!)
    bool is_parked_watch = false;
    script_array::kind_t kind = script_array::kind_t::hetero;
    bool was_inline = false;
    bool had_class_record = false;
    class_definition* elem_cls = nullptr;
    const type_info* elem_tag = nullptr;
    size_t inline_count = 0;
    std::vector<snap_value> values;
    std::vector<script_int> ints;
    std::vector<script_float> floats;
    std::vector<uint8_t> bytes;
    std::vector<strong_ptr<script_string>> strs;
    std::vector<snap_obj_slot> objs;
};

struct map_snapshot {
    script_map* raw_ptr = nullptr;
    detail::control_block_base* cb = nullptr;
    std::vector<std::pair<snap_value, snap_value>> entries;
    bool enum_values = false;
};

struct instance_snapshot {
    // Non-owning weak handle for pure script instances (E-prime); strong handle only for instances with a C++ native base.
    bool is_weak = false;
    weaker_ptr<script_value::object_holder> weak_holder;
    strong_ptr<script_value::object_holder> strong_holder;
    class_instance* raw_ptr = nullptr;
    class_definition* cls = nullptr;
    uint64_t type_id = 0;
    uint64_t birth_order = 0;
    bool script_layer_retired = false;
    bool seeded_from_plan = false;
    bool destructor_armed = false;
    bool late_destructor = false;
    bool was_trailing = false;
    bool was_registered = false;
    weaker_ptr<script_value::object_holder> reg_prev_weak;
    weaker_ptr<script_value::object_holder> reg_next_weak;
    uint16_t constructed_levels = 0;
    size_t flat_size = 0;
    std::optional<script_value> native;   // a script class's instance's C++ object, which an assignment may replace
    const class_definition::rollback_rule* rule = nullptr;   // a library value's C++ object: its state and the script values it holds
    std::shared_ptr<void> state;
    std::vector<snap_value> cells;
    std::vector<std::pair<uint32_t, snap_value>> fields;
};

struct utf8_snapshot {
    strong_ptr<script_utf8> node;
    std::string bytes;
};

struct vec_snapshot {
    strong_ptr<script_vec_node> node;
    uint32_t words[4] = {0, 0, 0, 0};
};

// Weakly watched closure function node (so `f = null` destroys captured instances immediately!)
struct closure_node_snapshot {
    script_function_node* raw_node = nullptr;
    detail::control_block_base* cb = nullptr;
    uint8_t binds_instance = 0;

    // Immutable metadata needed to reconstruct script_defined_function if node was parked/died
    std::weak_ptr<script_defined_function> weak_fn;
    std::string_view name;
    std::shared_ptr<const std::vector<parameter>> shared_parameters;
    type_info_ptr return_type;
    std::shared_ptr<block_stmt> body;
    size_t local_count = 0;
    bool has_reference_parameters = false;
    unit_stamp unit{};
    std::weak_ptr<environment> declaring_scope;
    const environment* declaring_scope_raw = nullptr;
    bool captures_this = false;
    snap_value captured_this;
    class_definition* access_class = nullptr;
    bool declared = false;
    size_t line = 0;
    uint64_t context = 0;
    std::string_view saved_source;
    uint64_t generic_stamp = 0;
    std::shared_ptr<const function_decl> decl;
    detail::namespace_member home;
    std::shared_ptr<void> backend_body_cache;

    bool has_converted_captures = false;
    uint64_t capture_by_ref_mask = 0;
    std::shared_ptr<const std::vector<uint64_t>> capture_ids;
    std::vector<snap_value> capture_cells;

    std::weak_ptr<environment> weak_closure_env;
    const environment* closure_env_raw = nullptr;
    std::weak_ptr<environment> closure_env_parent;
    const environment* closure_env_parent_raw = nullptr;
    std::vector<uint64_t> closure_env_ids;
    std::vector<snap_value> closure_env_cells;
};

struct coroutine_loop_snapshot {
    snap_value range;
    size_t at = 0;
    snap_value key;
};

struct coroutine_snapshot {
    coroutine_handle* raw_ptr = nullptr;
    std::weak_ptr<coroutine_handle> weak_handle;
    weaker_ptr<script_value::object_holder> weak_holder;
    uint64_t type_id = 0;
    uint64_t sandbox_id = 0;
    coroutine_handle::status status = coroutine_handle::status::created;
    bool was_running = false;
    bool has_frame = false;
    bool is_uncopied = false;
    std::string uncopied_name;
    std::string uncopied_reason;
    uint32_t site_index = UINT32_MAX;

    std::shared_ptr<function_decl> function;
    snap_value receiver;
    snap_value result_value;
    std::vector<snap_value> initial_args;

    std::weak_ptr<environment> weak_closure_env;
    const environment* closure_env_raw = nullptr;
    std::weak_ptr<environment> closure_env_parent;
    const environment* closure_env_parent_raw = nullptr;
    bool closure_is_method = false;
    bool closure_is_static_method = false;
    class_definition* closure_access_ctx = nullptr;
    std::shared_ptr<class_definition> closure_static_cls;
    std::vector<uint64_t> closure_env_ids;
    std::vector<snap_value> closure_env_cells;

    std::shared_ptr<const std::vector<detail::coroutine_site>> sites;
    std::vector<snap_value> frame_slots;
    std::vector<coroutine_loop_snapshot> frame_loops;
    std::vector<snap_value> frame_subjects;
};

struct coroutine_sites_cache_entry {
    const block_stmt* body = nullptr;
    std::shared_ptr<const std::vector<detail::coroutine_site>> sites;
};
using coroutine_sites_cache_map = std::unordered_map<const function_decl*, coroutine_sites_cache_entry>;

struct saved_cell_entry {
    script_value* cell = nullptr;
    snap_value value;
};

struct saved_static_entry {
    class_definition* cls = nullptr;
    uint64_t field_id = 0;
    bool existed = false;
    snap_value value;
};

struct suppress_dtors_guard {
    bool& flag;
    bool prev_flag;
    detail::release_machine* machine;
    uint32_t prev_limit;
    suppress_dtors_guard(bool& f, engine* eng) noexcept
        : flag(f), prev_flag(f),
          machine(eng ? detail::engine_access::release_machine_here(*eng) : nullptr),
          prev_limit(machine ? machine->depth_limit : 0) {
        flag = true;
        if (machine) { machine->depth_limit = 0; }
    }
    ~suppress_dtors_guard() {
        if (machine) { machine->depth_limit = prev_limit; }
        flag = prev_flag;
    }
    suppress_dtors_guard(const suppress_dtors_guard&) = delete;
    suppress_dtors_guard& operator=(const suppress_dtors_guard&) = delete;
};

// ============================================================================
// sandbox_frame: owns one checkpoint
// ============================================================================
struct sandbox_frame {
    struct ref_cell_snapshot {
        script_value::reference_holder* raw_ptr = nullptr;
        weaker_ptr<script_value::reference_holder> weak_holder;
        bool key_view = false;
        bool const_view = false;
        snap_value value;
    };

    static std::shared_ptr<void>& state_slot(const engine* eng) noexcept {
        return eng->sandbox_state_slot();
    }

    static script_value wrap_array(strong_ptr<script_array> a, type_info_ptr stamp) noexcept {
        script_value v;
        v.storage_ = script_value::storage(std::move(a));
        v.set_stamp(stamp.get());
        return v;
    }

    static script_value wrap_map(strong_ptr<script_map> m, type_info_ptr stamp) noexcept {
        script_value v;
        v.storage_ = script_value::storage(std::move(m));
        v.set_stamp(stamp.get());
        return v;
    }

    static script_value wrap_function(strong_ptr<script_function_node> fn, type_info_ptr stamp) noexcept {
        script_value v;
        v.storage_ = script_value::storage(std::move(fn));
        v.set_stamp(stamp.get());
        return v;
    }

    static script_value wrap_ref_cell(strong_ptr<script_value::reference_holder> rh, type_info_ptr stamp) noexcept {
        script_value v;
        v.storage_ = script_value::storage(std::move(rh));
        v.set_stamp(stamp.get());
        return v;
    }

    static strong_ptr<script_function_node> get_function_node(const script_value& v) noexcept {
        if (v.raw_storage_index() != script_value::TYPEID_FUNCTION) { return {}; }
        if (const auto* p = v.storage_.get_if<script_value::TYPEID_FUNCTION>()) { return *p; }
        return {};
    }

    uint64_t id = 0;
    bool baseline_cache_hit = false;
    std::shared_ptr<detail::sandbox_scope_state> scope_state;
    std::vector<detail::sandbox_signal_undo> signal_undos;

    // Memory cap charge held by this checkpoint (refunded on rollback/release/teardown)
    size_t charged_bytes = 0;

    // Watched container/closure control blocks (always unwatched on release/rollback/destruction)
    park_registry* park_reg = nullptr;
    std::unordered_map<coroutine_handle*, uint64_t>* coroutine_owners = nullptr;
    std::vector<detail::control_block_base*> watched_cbs;

    // O(1) watermark for on_rollback_destroy() — any instance of a hook-declaring class with
    // birth_order() > birth_watermark was created inside this checkpoint!
    uint64_t birth_watermark = 0;
    // the births this rollback revived in place: no longer un-created, so an older scope's rollback un-creates them again
    std::vector<uint64_t> revived_births;

    // Root & static snapshots (stored in deterministic vector order)
    std::vector<saved_cell_entry> saved_cells;
    std::vector<saved_static_entry> saved_statics;
    std::unordered_set<const void*> visited_nodes;

    // Heap-node snapshots (indexed by raw pointer for O(1) resurrection lookup during rollback)
    std::vector<array_snapshot> arrays;
    std::unordered_map<const script_array*, size_t> array_index;
    std::vector<map_snapshot> maps;
    std::unordered_map<const script_map*, size_t> map_index;
    std::vector<instance_snapshot> instances;
    std::unordered_map<const class_instance*, size_t> instance_index;
    std::vector<closure_node_snapshot> closures;
    std::unordered_map<const script_function_node*, size_t> closure_index;
    std::vector<coroutine_snapshot> coroutines;
    std::unordered_map<const coroutine_handle*, size_t> coroutine_index;
    std::vector<utf8_snapshot> utf8s;
    std::vector<vec_snapshot> vecs;
    std::vector<ref_cell_snapshot> ref_cells;
    std::unordered_map<const script_value::reference_holder*, size_t> ref_cell_index;

    // What an unconverted closure holds: the names of its environment, and the object of the instance scope that is or stands behind it
    static std::vector<std::pair<uint64_t, const script_value*>> closure_values(const environment& scope, uint64_t this_id) {
        auto held = scope.own_definitions();
        const environment* const instance = scope.is_method_env() ? &scope : scope.parent_raw();
        if (instance && instance->is_method_env()) { held.emplace_back(this_id, &instance->get_this_object()); }
        return held;
    }

    static std::unordered_set<const class_instance*> collect_live_native_instances(
        const detail::sandbox_root_lists& roots) {
        std::vector<const script_value*> work;
        work.reserve(roots.root_cells.size() + roots.static_roots.size() + roots.held_roots.size());
        for (script_value* c : roots.root_cells) { if (c) { work.push_back(c); } }
        for (const auto& sr : roots.static_roots) { if (sr.cell) { work.push_back(sr.cell); } }
        for (script_value* c : roots.held_roots) { if (c) { work.push_back(c); } }
        return reachable_instances(std::move(work), true);
    }

    // The instances a walk from these values reaches (native_only: those with a C++ object). With `restored`, the walk stops at what
    // that frame's rollback restores: the restore cuts off whatever those nodes reach now
    static std::unordered_set<const class_instance*> reachable_instances(std::vector<const script_value*> work, bool native_only,
                                                                         const sandbox_frame* restored = nullptr) {
        std::unordered_set<const class_instance*> out;
        std::unordered_set<const void*> visited;

        auto visit_inst = [&](class_instance* ci) {
            if (!ci || !visited.insert(ci).second) { return; }
            if (restored && restored->instance_index.count(ci)) { return; }
            if (!native_only || ci->has_native_cpp()) { out.insert(ci); }
            for (uint32_t s = 0; s < static_cast<uint32_t>(ci->flat_fields_.size()); ++s) {
                if (script_value* cell = ci->flat_fields_.present_cell(s)) { work.push_back(cell); }
            }
        };

        while (!work.empty()) {
            const script_value* cur = work.back();
            work.pop_back();
            if (!cur) { continue; }
            switch (cur->raw_storage_index()) {
                case script_value::TYPEID_OBJECT: {
                    const auto& h = cur->unchecked_get_object_holder();
                    if (h && h->is_instance()) { visit_inst(h->unchecked_instance()); }
                    break;
                }
                case script_value::TYPEID_ARRAY: {
                    const auto& arr = cur->unchecked_get_array_storage();
                    if (!arr || !visited.insert(arr.get()).second) { break; }
                    if (restored && restored->array_index.count(arr.get())) { break; }
                    if (arr->inline_ || arr->kind_ == script_array::kind_t::hetero) {
                        for (const auto& elem : arr->values_) { work.push_back(&elem); }
                    } else if (arr->kind_ == script_array::kind_t::obj) {
                        for (const auto& slot : arr->objs_) {
                            if (slot.handle && slot.handle->is_instance()) {
                                visit_inst(slot.handle->unchecked_instance());
                            }
                        }
                    }
                    break;
                }
                case script_value::TYPEID_MAP: {
                    const auto& m = cur->unchecked_get_map_storage();
                    if (!m || m->enum_values() || !visited.insert(m.get()).second) { break; }
                    if (restored && restored->map_index.count(m.get())) { break; }
                    for (auto it = m->begin(); it != m->end(); ++it) {
                        work.push_back(&it->first);
                        work.push_back(&it->second);
                    }
                    break;
                }
                case script_value::TYPEID_REFERENCE: {
                    if (cur->holds_place()) { break; }
                    const auto* rh_ptr = cur->storage_.get_if<script_value::TYPEID_REFERENCE>();
                    if (!rh_ptr || !*rh_ptr || !visited.insert(rh_ptr->get()).second) { break; }
                    if (restored && restored->ref_cell_index.count(rh_ptr->get())) { break; }
                    if ((*rh_ptr)->plain_cell() && (*rh_ptr)->cell()) {
                        work.push_back((*rh_ptr)->cell());
                    }
                    break;
                }
                case script_value::TYPEID_FUNCTION: {
                    if (restored && restored->closure_index.count(get_function_node(*cur).get())) { break; }
                    const script_function& fn = cur->unchecked_as_function();
                    if (const auto* thunk = fn.target<script_callable_thunk>()) {
                        if (thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn) {
                            const auto& f = thunk->payload.fn;
                            if (visited.insert(f.get()).second) {
                                if (f->converted()) {
                                    for (size_t i = 0; i < f->captures_storage.size(); ++i) { work.push_back(&f->captures_storage.at(i)); }
                                }
                                if (f->captures_this) { work.push_back(&f->captured_this); }
                                if (f->closure_env && !f->closure_env->is_program_scope()) {   // an unconverted closure's captures
                                    for (const auto& [id, cell] : closure_values(*f->closure_env, 0)) { if (cell) { work.push_back(cell); } }
                                }
                            }
                        } else if (thunk->payload.kind == script_callable::kind_type::bound_method && thunk->payload.this_obj()) {
                            work.push_back(&*thunk->payload.this_obj());
                        }
                    } else if (const auto* bm = fn.target<bound_method_fn>()) {
                        work.push_back(&bm->this_obj);
                    } else if (const auto* mint = fn.target<coroutine_mint>()) {
                        work.push_back(&mint->object);
                    }
                    break;
                }
                default:
                    break;
            }
        }
        return out;
    }

    // Structural watermark (owned by engine.cpp bridge)
    std::shared_ptr<const void> baseline;
    size_t hot_reload_field_migrations = 0;
    size_t hot_reload_reports_size = 0;
    size_t program_scope_births_size = 0;
    std::vector<std::pair<uint64_t*, uint64_t>> saved_static_local_applied;

    ~sandbox_frame() {
        unwatch_all();
    }

    void unwatch_all() noexcept {
        if (watched_cbs.empty() || !park_reg) { watched_cbs.clear(); return; }
        for (detail::control_block_base* cb : watched_cbs) {
            park_reg->unwatch(cb);
        }
        watched_cbs.clear();
    }

    void set_status(snapshot_status s) noexcept {
        if (scope_state) { scope_state->status = static_cast<uint8_t>(s); }
    }

    void record_hook_error(const std::string& msg) noexcept {
        if (!scope_state) { return; }
        ++scope_state->hook_errors;
        try { scope_state->last_hook_error = msg; } catch (...) {}
    }

    static bool is_weak_trackable_instance(const script_value::object_holder* h) noexcept {
        return h && h->is_instance() && !h->unchecked_instance()->has_native_cpp();
    }

    static bool is_weak_trackable_closure(const script_value& v) noexcept {
        if (v.raw_storage_index() != script_value::TYPEID_FUNCTION) { return false; }
        const script_function& fn = v.unchecked_as_function();
        const auto* thunk = fn.target<script_callable_thunk>();
        if (!thunk || thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn) {
            return false;
        }
        const auto& def = thunk->payload.fn;
        return def->converted() || def->captures_this ||
               (def->closure_env && !def->closure_env->is_program_scope());
    }

    snap_value capture_value(const script_value& v, const engine* eng, std::vector<const script_value*>& work, size_t& bytes) {
        bytes += sizeof(snap_value);
        switch (v.raw_storage_index()) {
            case script_value::TYPEID_OBJECT: {
                const auto& holder_sp = v.unchecked_get_object_holder();
                const script_value::object_holder* h = holder_sp.get();
                if (is_weak_trackable_instance(h)) {
                    snap_value sv;
                    sv.kind = snap_value::kind_t::weak_instance;
                    sv.weak_holder = weaker_ptr<script_value::object_holder>(holder_sp);
                    sv.stamp = v.stamp();
                    work.push_back(&v);
                    return sv;
                }
                if (eng && eng->sandbox_is_scope_holder(h)) {
                    snap_value sv;
                    sv.kind = snap_value::kind_t::weak_scope;
                    sv.weak_holder = weaker_ptr<script_value::object_holder>(holder_sp);
                    sv.stamp = v.stamp();
                    return sv;
                }
                if (h && h->is_coroutine_handle()) {
                    if (auto* raw_co = static_cast<coroutine_handle*>(h->host_object().get())) {
                        snap_value sv;
                        sv.kind = snap_value::kind_t::weak_coroutine;
                        sv.weak_holder = weaker_ptr<script_value::object_holder>(holder_sp);
                        sv.raw_node = raw_co;
                        sv.stamp = v.stamp();
                        work.push_back(&v);
                        return sv;
                    }
                }
                if (h && h->is_instance()) {
                    work.push_back(&v);
                }
                return snap_value(v);
            }
            case script_value::TYPEID_ARRAY: {
                const auto& arr = v.unchecked_get_array_storage();
                if (!arr) { return snap_value(v); }
                // Only park arrays that can hold class_instances with ~T()/use_count()/weak_ptr (hetero or boxed obj).
                // Dense scalar/vec/string/inline arrays skip the park table completely!
                const bool needs_park = arr->kind_ == script_array::kind_t::hetero ||
                                        (arr->kind_ == script_array::kind_t::obj && !arr->inline_);
                work.push_back(&v);
                if (needs_park) {
                    snap_value sv;
                    sv.kind = snap_value::kind_t::weak_array;
                    sv.raw_node = arr.get();
                    sv.stamp = v.stamp();
                    return sv;
                }
                return snap_value(v);
            }
            case script_value::TYPEID_MAP: {
                const auto& m = v.unchecked_get_map_storage();
                // Enum maps are immutable and VM cell loops cache raw
                // entry pointers into them while the map node stays alive; never park or clear them.
                if (!m || m->enum_values()) { return snap_value(v); }
                snap_value sv;
                sv.kind = snap_value::kind_t::weak_map;
                sv.raw_node = m.get();
                sv.stamp = v.stamp();
                work.push_back(&v);
                return sv;
            }
            case script_value::TYPEID_FUNCTION: {
                if (is_weak_trackable_closure(v)) {
                    auto node = get_function_node(v);
                    if (node) {
                        snap_value sv;
                        sv.kind = snap_value::kind_t::weak_function;
                        sv.raw_node = node.get();
                        sv.stamp = v.stamp();
                        work.push_back(&v);
                        return sv;
                    }
                }
                work.push_back(&v);
                return snap_value(v);
            }
            case script_value::TYPEID_UTF8_STRING:
            case script_value::TYPEID_VEC2:
            case script_value::TYPEID_IVEC2:
            case script_value::TYPEID_VEC3:
            case script_value::TYPEID_IVEC3:
            case script_value::TYPEID_VEC4:
            case script_value::TYPEID_COLOR:
                work.push_back(&v);
                return snap_value(v);
            case script_value::TYPEID_REFERENCE: {
                if (!v.holds_place()) {
                    if (const auto* sp_ptr = v.storage_.get_if<script_value::TYPEID_REFERENCE>();
                        sp_ptr && *sp_ptr && (*sp_ptr)->plain_cell()) {
                        snap_value sv;
                        sv.kind = snap_value::kind_t::weak_ref_cell;
                        sv.raw_node = sp_ptr->get();
                        sv.stamp = v.stamp();
                        work.push_back(&v);
                        return sv;
                    }
                }
                work.push_back(&v);
                return snap_value(v);
            }
            default:
                return snap_value(v);
        }
    }

    void snapshot_instance_holder(const strong_ptr<script_value::object_holder>& holder_sp, engine* eng,
                                  std::vector<const script_value*>& work,
                                  detail::work_meter& meter, size_t& bytes) {
        if (!holder_sp || !holder_sp->is_instance()) { return; }
        class_instance* inst = holder_sp->unchecked_instance();
        if (!inst || !visited_nodes.insert(inst).second) { return; }
        if (meter.spend(2)) { meter.throw_spent(); }

        instance_snapshot snap;
        snap.raw_ptr = inst;
        if (!inst->has_native_cpp()) {
            snap.is_weak = true;
            snap.weak_holder = weaker_ptr<script_value::object_holder>(holder_sp);
        } else {
            snap.is_weak = false;
            snap.strong_holder = holder_sp;
        }
        snap.cls = inst->get_class_definition();
        snap.type_id = snap.cls ? snap.cls->get_type_id() : eng->symbolize(inst->get_class_name());
        snap.birth_order = inst->birth_order();
        snap.script_layer_retired = inst->script_layer_retired();
        snap.seeded_from_plan = inst->is_seeded_from_plan();
        snap.destructor_armed = inst->is_destructor_armed();
        snap.late_destructor = inst->is_late_destructor();
        snap.was_trailing = inst->has_trailing_cells();
        snap.was_registered = inst->is_registered();
        if (snap.was_registered) {
            if (class_instance* prev = inst->registry_prev()) {
                snap.reg_prev_weak = weaker_ptr<script_value::object_holder>(
                    detail::strong_from_object<script_value::object_holder>(static_cast<script_value::object_holder*>(prev)));
            }
            if (class_instance* next = inst->registry_next()) {
                snap.reg_next_weak = weaker_ptr<script_value::object_holder>(
                    detail::strong_from_object<script_value::object_holder>(static_cast<script_value::object_holder*>(next)));
            }
        }
        snap.constructed_levels = inst->constructed_levels_raw();
        snap.flat_size = inst->flat_fields_.size();
        if (snap.cls && snap.cls->is_script_class() && inst->native()) { snap.native = *inst->native(); }
        snap.fields.reserve(snap.flat_size);

        // Charge snapshot metadata + retained control-block size for weak-tracked instances
        // (dead retained blocks cannot bypass memory_cap).
        bytes += sizeof(instance_snapshot) + snap.flat_size * sizeof(std::pair<uint32_t, snap_value>);
        if (snap.is_weak) {
            bytes += sizeof(detail::control_block<class_instance>) +
                     (snap.was_trailing ? snap.flat_size * sizeof(script_value) : 0);
        }

        for (uint32_t slot = 0; slot < snap.flat_size; ++slot) {
            if (const script_value* fv = inst->flat_fields_.cell(slot)) {
                snap.fields.emplace_back(slot, capture_value(*fv, eng, work, bytes));
            }
        }
        if (!snap.is_weak && snap.cls && (snap.rule = snap.cls->get_rollback_rule())) {
            const auto object = class_instance::extract_cpp_object_impl(*inst->native());
            if (!object) {
                snap.rule = nullptr;
            } else {
                if (snap.rule->copy) {
                    snap.state = snap.rule->copy(object.get());
                    bytes += snap.rule->bytes(object.get());
                }
                if (snap.rule->cell) {
                    while (const script_value* cell = snap.rule->cell(object.get(), snap.cells.size())) { snap.cells.push_back(capture_value(*cell, eng, work, bytes)); }
                }
            }
        }
        const size_t idx = instances.size();
        instance_index.emplace(inst, idx);
        instances.push_back(std::move(snap));
    }

    void snapshot_array_ptr(script_array* arr, engine* eng,
                            std::vector<const script_value*>& work,
                            std::deque<script_value>& transient_roots,
                            coroutine_sites_cache_map& sites_cache,
                            detail::work_meter& meter, size_t& bytes) {
        if (!arr || !visited_nodes.insert(arr).second) { return; }
        const size_t n = arr->size();
        if (meter.spend(1 + n / 8)) { meter.throw_spent(); }

        const bool needs_park = arr->kind_ == script_array::kind_t::hetero ||
                                (arr->kind_ == script_array::kind_t::obj && !arr->inline_);
        detail::control_block_base* cb = needs_park ? detail::cb_from_object(arr) : nullptr;
        if (cb && park_reg && park_reg->watch(cb, sizeof(detail::homed_block<script_array>), eng, 0)) {
            watched_cbs.push_back(cb);
        } else {
            cb = nullptr;
        }

        array_snapshot snap;
        snap.raw_ptr = arr;
        snap.cb = cb;
        snap.is_parked_watch = (cb != nullptr);
        if (!snap.is_parked_watch) {
            snap.strong_arr = detail::strong_from_object<script_array>(arr);
        }
        snap.kind = arr->kind_;
        snap.was_inline = arr->inline_;
        snap.had_class_record = (arr->class_record_ != nullptr);
        if (snap.had_class_record) {
            snap.elem_cls = arr->inline_class();
            snap.elem_tag = arr->inline_tag();
        }
        bytes += sizeof(array_snapshot);

        if (arr->inline_) {
            snap.inline_count = arr->inline_count();
            snap.values.reserve(arr->values_.size());
            bytes += arr->values_.size() * sizeof(snap_value);
            for (const auto& cell : arr->values_) {
                snap.values.push_back(capture_value(cell, eng, work, bytes));
            }
        } else {
            switch (arr->kind_) {
                case script_array::kind_t::hetero:
                    snap.values.reserve(arr->values_.size());
                    bytes += arr->values_.size() * sizeof(snap_value);
                    for (const auto& elem : arr->values_) {
                        snap.values.push_back(capture_value(elem, eng, work, bytes));
                    }
                    break;
                case script_array::kind_t::i64:
                    snap.ints = arr->ints_;
                    bytes += snap.ints.size() * sizeof(script_int);
                    break;
                case script_array::kind_t::f64:
                    snap.floats = arr->floats_;
                    bytes += snap.floats.size() * sizeof(script_float);
                    break;
                case script_array::kind_t::str:
                    snap.strs = arr->strs_;
                    bytes += snap.strs.size() * sizeof(strong_ptr<script_string>);
                    break;
                case script_array::kind_t::obj:
                    snap.objs.reserve(arr->objs_.size());
                    bytes += arr->objs_.size() * sizeof(snap_obj_slot);
                    for (const auto& slot : arr->objs_) {
                        snap_obj_slot ss;
                        ss.tag = slot.tag;
                        const script_value::object_holder* h = slot.handle.get();
                        if (is_weak_trackable_instance(h)) {
                            ss.is_weak = true;
                            ss.weak_holder = weaker_ptr<script_value::object_holder>(slot.handle);
                            snapshot_instance_holder(slot.handle, eng, work, meter, bytes);
                        } else if (eng && eng->sandbox_is_scope_holder(h)) {
                            ss.is_weak = true;
                            ss.is_scope = true;
                            ss.weak_holder = weaker_ptr<script_value::object_holder>(slot.handle);
                        } else if (h && h->is_coroutine_handle()) {
                            ss.is_weak = true;
                            ss.is_coroutine = true;
                            ss.weak_holder = weaker_ptr<script_value::object_holder>(slot.handle);
                            ss.raw_coroutine = static_cast<coroutine_handle*>(h->host_object().get());
                            snapshot_coroutine_holder(slot.handle, eng, work, transient_roots, sites_cache, meter, bytes);
                        } else {
                            ss.strong_holder = slot.handle;
                            if (h && h->is_instance()) {
                                snapshot_instance_holder(slot.handle, eng, work, meter, bytes);
                            }
                        }
                        snap.objs.push_back(std::move(ss));
                    }
                    break;
                default:
                    snap.bytes = arr->bytes_;
                    bytes += snap.bytes.size();
                    break;
            }
        }
        const size_t idx = arrays.size();
        array_index.emplace(arr, idx);
        arrays.push_back(std::move(snap));
    }

    void snapshot_map_ptr(script_map* m, engine* eng,
                          std::vector<const script_value*>& work,
                          detail::work_meter& meter, size_t& bytes) {
        if (!m || m->enum_values() || !visited_nodes.insert(m).second) { return; }
        if (meter.spend(2 + m->size() / 4)) { meter.throw_spent(); }

        detail::control_block_base* cb = detail::cb_from_object(m);
        if (cb && park_reg && park_reg->watch(cb, sizeof(detail::homed_block<script_map>), eng, 1)) {
            watched_cbs.push_back(cb);
        } else {
            cb = nullptr;
        }

        map_snapshot snap;
        snap.raw_ptr = m;
        snap.cb = cb;
        snap.enum_values = m->enum_values();
        snap.entries.reserve(m->size());
        bytes += sizeof(map_snapshot) + m->size() * sizeof(std::pair<snap_value, snap_value>);
        for (auto it = m->begin(); it != m->end(); ++it) {
            snap_value sk = capture_value(it->first, eng, work, bytes);
            snap_value sv = capture_value(it->second, eng, work, bytes);
            snap.entries.emplace_back(std::move(sk), std::move(sv));
        }
        const size_t idx = maps.size();
        map_index.emplace(m, idx);
        maps.push_back(std::move(snap));
    }

    void snapshot_closure_node(script_function_node* node, const std::shared_ptr<script_defined_function>& fn_sp,
                               engine* eng, std::vector<const script_value*>& work,
                               detail::work_meter& meter, size_t& bytes) {
        if (!node || !fn_sp || !visited_nodes.insert(node).second) { return; }
        if (meter.spend(2)) { meter.throw_spent(); }

        detail::control_block_base* cb = detail::cb_from_object(node);
        if (cb && park_reg && park_reg->watch(cb, sizeof(detail::homed_block<script_function_node>), eng, 2)) {
            watched_cbs.push_back(cb);
        } else {
            cb = nullptr;
        }

        closure_node_snapshot snap;
        snap.raw_node = node;
        snap.cb = cb;
        snap.binds_instance = node->binds_instance;
        snap.weak_fn = fn_sp;
        snap.name = fn_sp->name;
        snap.shared_parameters = fn_sp->shared_parameters;
        snap.return_type = fn_sp->return_type;
        snap.body = fn_sp->body;
        snap.local_count = fn_sp->local_count;
        snap.has_reference_parameters = fn_sp->has_reference_parameters;
        snap.unit = fn_sp->unit;
        snap.declaring_scope = fn_sp->declaring_scope;
        snap.declaring_scope_raw = fn_sp->declaring_scope_raw;
        snap.captures_this = fn_sp->captures_this;
        if (fn_sp->captures_this) {
            snap.captured_this = capture_value(fn_sp->captured_this, eng, work, bytes);
        }
        snap.access_class = fn_sp->access_class;
        snap.declared = fn_sp->declared;
        snap.line = fn_sp->line;
        snap.context = fn_sp->context;
        snap.saved_source = fn_sp->saved_source;
        snap.generic_stamp = fn_sp->generic_stamp;
        snap.decl = fn_sp->decl;
        snap.home = fn_sp->home;
        snap.backend_body_cache = fn_sp->backend_body_cache;

        bytes += sizeof(closure_node_snapshot);
        if (fn_sp->converted()) {
            snap.has_converted_captures = true;
            snap.capture_by_ref_mask = fn_sp->captures_storage.by_ref_mask;
            snap.capture_ids = fn_sp->captures_storage.ids;
            const size_t n = fn_sp->captures_storage.size();
            snap.capture_cells.reserve(n);
            bytes += n * sizeof(snap_value);
            for (size_t i = 0; i < n; ++i) {
                snap.capture_cells.push_back(capture_value(fn_sp->captures_storage.at(i), eng, work, bytes));
            }
        }
        if (fn_sp->closure_env && !fn_sp->closure_env->is_program_scope()) {
            snap.weak_closure_env = fn_sp->closure_env;
            snap.closure_env_raw = fn_sp->closure_env.get();
            auto parent_sp = fn_sp->closure_env->get_parent();
            snap.closure_env_parent = parent_sp;
            snap.closure_env_parent_raw = parent_sp.get();
            const auto defs = closure_values(*fn_sp->closure_env, eng->get_symbolizer()->get_this_id());
            snap.closure_env_ids.reserve(defs.size());
            snap.closure_env_cells.reserve(defs.size());
            bytes += defs.size() * (sizeof(uint64_t) + sizeof(snap_value));
            for (const auto& [nid, cell] : defs) {
                snap.closure_env_ids.push_back(nid);
                if (cell) {
                    snap.closure_env_cells.push_back(capture_value(*cell, eng, work, bytes));
                } else {
                    snap.closure_env_cells.emplace_back(script_value::make_invalid(eng));
                }
            }
        }
        const size_t idx = closures.size();
        closure_index.emplace(node, idx);
        closures.push_back(std::move(snap));
    }

    void snapshot_coroutine_holder(const strong_ptr<script_value::object_holder>& holder_sp,
                                   engine* eng,
                                   std::vector<const script_value*>& work,
                                   std::deque<script_value>& transient_roots,
                                   coroutine_sites_cache_map& sites_cache,
                                   detail::work_meter& meter, size_t& bytes) {
        if (!holder_sp || !holder_sp->is_coroutine_handle()) { return; }
        auto co = std::static_pointer_cast<coroutine_handle>(holder_sp->host_object());
        if (!co || !visited_nodes.insert(co.get()).second) { return; }
        if (meter.spend(4)) { meter.throw_spent(); }

        coroutine_snapshot snap;
        snap.raw_ptr = co.get();
        snap.weak_handle = co;
        snap.weak_holder = weaker_ptr<script_value::object_holder>(holder_sp);
        snap.type_id = holder_sp->type_id();
        snap.sandbox_id = 0;
        if (coroutine_owners) {
            if (auto oit = coroutine_owners->find(co.get()); oit != coroutine_owners->end()) {
                snap.sandbox_id = oit->second;
            }
        }
        snap.status = co->get_status();
        snap.was_running = (snap.status == coroutine_handle::status::running);
        snap.function = co->get_function();
        snap.receiver = capture_value(co->receiver(), eng, work, bytes);
        snap.result_value = capture_value(co->raw_result(), eng, work, bytes);
        if (const auto* u = co->uncopied()) {
            snap.is_uncopied = true;
            snap.uncopied_name = u->name;
            snap.uncopied_reason = u->reason;
        }
        bytes += sizeof(coroutine_snapshot);

        if (auto cenv = co->get_closure_env()) {
            snap.weak_closure_env = cenv;
            snap.closure_env_raw = cenv.get();
            auto parent_sp = cenv->get_parent();
            snap.closure_env_parent = parent_sp;
            snap.closure_env_parent_raw = parent_sp.get();
            if (cenv->is_method_env()) {
                snap.closure_is_method = true;
                snap.closure_access_ctx = cenv->get_access_context();
                snap.closure_static_cls = cenv->get_class_definition();
            } else if (cenv->is_static_method_env()) {
                snap.closure_is_static_method = true;
                snap.closure_static_cls = cenv->get_class_definition();
            } else if (!cenv->is_program_scope()) {
                const auto defs = cenv->own_definitions();
                snap.closure_env_ids.reserve(defs.size());
                snap.closure_env_cells.reserve(defs.size());
                bytes += defs.size() * (sizeof(uint64_t) + sizeof(snap_value));
                for (const auto& [nid, cell] : defs) {
                    snap.closure_env_ids.push_back(nid);
                    if (cell) {
                        snap.closure_env_cells.push_back(capture_value(*cell, eng, work, bytes));
                    } else {
                        snap.closure_env_cells.emplace_back(script_value::make_invalid(eng));
                    }
                }
            }
        }

        if (snap.status == coroutine_handle::status::created) {
            const auto& args = co->get_args();
            snap.initial_args.reserve(args.size());
            bytes += args.size() * sizeof(snap_value);
            for (const auto& a : args) {
                snap.initial_args.push_back(capture_value(a, eng, work, bytes));
            }
        } else if (snap.status == coroutine_handle::status::suspended && !snap.is_uncopied &&
                   snap.function && snap.function->body) {
            auto& entry = sites_cache[snap.function.get()];
            if (!entry.sites || entry.body != snap.function->body.get()) {
                entry.body = snap.function->body.get();
                entry.sites = std::make_shared<std::vector<detail::coroutine_site>>(
                    detail::coroutine_sites(snap.function->parameters, *snap.function->body));
            }
            snap.sites = entry.sites;
            execution_backend* backend = detail::engine_access::get_execution_backend(*eng);
            uint32_t at = UINT32_MAX;
            detail::coroutine_frame_view frame_view;
            if (!backend || !backend->paused_coroutine_frame(*co, *snap.sites, at, frame_view) ||
                at >= snap.sites->size() || (*snap.sites)[at].refusal != detail::coroutine_refusal::none) {
                throw runtime_error("Cannot snapshot coroutine '" + detail::coroutine_display_name(*co) +
                                    "': its paused frame cannot be snapshotted");
            }
            snap.has_frame = true;
            snap.site_index = at;
            snap.frame_slots.reserve(frame_view.slot_count);
            bytes += frame_view.slot_count * sizeof(snap_value);
            for (size_t i = 0; i < frame_view.slot_count; ++i) {
                snap.frame_slots.push_back(capture_value(frame_view.slots[i], eng, work, bytes));
            }
            snap.frame_loops.reserve(frame_view.loops.size());
            bytes += frame_view.loops.size() * sizeof(coroutine_loop_snapshot);
            for (auto& loop : frame_view.loops) {
                coroutine_loop_snapshot ls;
                transient_roots.push_back(std::move(loop.range));
                ls.range = capture_value(transient_roots.back(), eng, work, bytes);
                ls.at = loop.at;
                transient_roots.push_back(std::move(loop.key));
                ls.key = capture_value(transient_roots.back(), eng, work, bytes);
                snap.frame_loops.push_back(std::move(ls));
            }
            snap.frame_subjects.reserve(frame_view.subjects.size());
            bytes += frame_view.subjects.size() * sizeof(snap_value);
            for (auto& subj : frame_view.subjects) {
                transient_roots.push_back(std::move(subj));
                snap.frame_subjects.push_back(capture_value(transient_roots.back(), eng, work, bytes));
            }
        }

        const size_t idx = coroutines.size();
        coroutine_index.emplace(co.get(), idx);
        coroutines.push_back(std::move(snap));
    }

    void drain_work(engine* eng, std::vector<const script_value*>& work,
                    std::deque<script_value>& transient_roots,
                    coroutine_sites_cache_map& sites_cache,
                    detail::work_meter& meter, size_t& bytes) {
        while (!work.empty()) {
            const script_value* cur = work.back();
            work.pop_back();
            if (!cur) { continue; }
            switch (cur->raw_storage_index()) {
                case script_value::TYPEID_ARRAY:
                    snapshot_array_ptr(cur->unchecked_get_array_storage().get(), eng, work, transient_roots, sites_cache, meter, bytes);
                    break;
                case script_value::TYPEID_MAP:
                    snapshot_map_ptr(cur->unchecked_get_map_storage().get(), eng, work, meter, bytes);
                    break;
                case script_value::TYPEID_OBJECT: {
                    const auto& holder_sp = cur->unchecked_get_object_holder();
                    if (holder_sp && holder_sp->is_coroutine_handle()) {
                        snapshot_coroutine_holder(holder_sp, eng, work, transient_roots, sites_cache, meter, bytes);
                    } else {
                        snapshot_instance_holder(holder_sp, eng, work, meter, bytes);
                    }
                    break;
                }
                case script_value::TYPEID_UTF8_STRING: {
                    auto u = cur->unchecked_get_utf8_storage();
                    if (!u || !visited_nodes.insert(u.get()).second) { break; }
                    if (meter.spend(1 + u->bytes.size() / 64)) { meter.throw_spent(); }
                    bytes += sizeof(utf8_snapshot) + u->bytes.size();
                    utf8s.push_back({u, u->bytes});
                    break;
                }
                case script_value::TYPEID_VEC2:
                case script_value::TYPEID_IVEC2:
                case script_value::TYPEID_VEC3:
                case script_value::TYPEID_IVEC3:
                case script_value::TYPEID_VEC4:
                case script_value::TYPEID_COLOR: {
                    const auto& vn = cur->unchecked_get_vec_storage();
                    if (!vn || !visited_nodes.insert(vn.get()).second) { break; }
                    vec_snapshot snap;
                    snap.node = vn;
                    std::memcpy(snap.words, vn->words, sizeof(snap.words));
                    bytes += sizeof(vec_snapshot);
                    vecs.push_back(std::move(snap));
                    break;
                }
                case script_value::TYPEID_REFERENCE: {
                    if (cur->holds_place()) { break; }
                    const auto* sp_ptr = cur->storage_.get_if<script_value::TYPEID_REFERENCE>();
                    if (!sp_ptr) { break; }
                    const auto& rh = *sp_ptr;
                    if (!rh || !visited_nodes.insert(rh.get()).second) { break; }
                    if (rh->plain_cell()) {
                        ref_cell_snapshot snap;
                        snap.raw_ptr = rh.get();
                        snap.weak_holder = weaker_ptr<script_value::reference_holder>(rh);
                        snap.key_view = rh->key_view;
                        snap.const_view = rh->const_view;
                        snap.value = capture_value(*rh->cell(), eng, work, bytes);
                        bytes += sizeof(ref_cell_snapshot) + sizeof(detail::control_block<script_value::reference_holder>);
                        const size_t idx = ref_cells.size();
                        ref_cell_index.emplace(rh.get(), idx);
                        ref_cells.push_back(std::move(snap));
                    } else if (rh->container) {
                        snapshot_array_ptr(rh->container.get(), eng, work, transient_roots, sites_cache, meter, bytes);
                    } else if (rh->container_map) {
                        snapshot_map_ptr(rh->container_map.get(), eng, work, meter, bytes);
                    } else if (rh->owner_instance && !rh->owner_gone()) {
                        auto holder = detail::strong_from_object<script_value::object_holder>(
                            static_cast<script_value::object_holder*>(rh->owner_instance));
                        snapshot_instance_holder(holder, eng, work, meter, bytes);
                    }
                    break;
                }
                case script_value::TYPEID_FUNCTION: {
                    const script_function& fn = cur->unchecked_as_function();
                    if (const auto* thunk = fn.target<script_callable_thunk>()) {
                        if (thunk->payload.kind == script_callable::kind_type::function && thunk->payload.fn) {
                            if (is_weak_trackable_closure(*cur)) {
                                auto node = get_function_node(*cur);
                                snapshot_closure_node(node.get(), thunk->payload.fn, eng, work, meter, bytes);
                            }
                        } else if (thunk->payload.kind == script_callable::kind_type::bound_method && thunk->payload.this_obj()) {
                            work.push_back(&*thunk->payload.this_obj());
                        }
                    } else if (const auto* bm = fn.target<bound_method_fn>()) {
                        work.push_back(&bm->this_obj);
                    } else if (const auto* mint = fn.target<coroutine_mint>()) {
                        work.push_back(&mint->object);
                    }
                    break;
                }
                default:
                    break;
            }
        }
    }

    // Resurrected temporary pins kept alive during restore_mutations until parents re-take ownership
    struct resurrection_pins {
        std::vector<strong_ptr<script_value::object_holder>> instances;
        std::vector<strong_ptr<script_array>> arrays;
        std::vector<strong_ptr<script_map>> maps;
        std::vector<strong_ptr<script_function_node>> functions;
        std::vector<strong_ptr<script_value::reference_holder>> refs;
        std::unordered_map<const coroutine_handle*, strong_ptr<script_value::object_holder>> revived_coroutines;
        std::unordered_map<const environment*, std::shared_ptr<environment>> revived_envs;
        std::vector<class_instance*> revived_create_hooks;
        std::vector<size_t> revived_reg_indices;
    };

    strong_ptr<script_value::object_holder> ensure_coroutine_alive(
        const coroutine_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (auto locked = snap.weak_holder.lock()) { return locked; }
        if (auto it = pins.revived_coroutines.find(snap.raw_ptr); it != pins.revived_coroutines.end()) {
            return it->second;
        }
        try {
            auto co = std::make_shared<coroutine_handle>(eng);
            if (coroutine_owners) {
                if (snap.sandbox_id != 0) {
                    (*coroutine_owners)[co.get()] = snap.sandbox_id;
                } else {
                    coroutine_owners->erase(co.get());
                }
            }
            if (snap.is_uncopied) {
                co->mark_uncopied(snap.uncopied_name, snap.uncopied_reason);
            }
            script_value wrapped = script_value::make_coroutine_handle(snap.type_id, std::static_pointer_cast<void>(co), eng);
            strong_ptr<script_value::object_holder> holder = wrapped.unchecked_get_object_holder();
            pins.revived_coroutines.emplace(snap.raw_ptr, holder);
            return holder;
        } catch (const std::exception& e) {
            record_hook_error(std::string("restore coroutine: ") + e.what());
            return {};
        } catch (...) {
            record_hook_error("restore coroutine: unknown exception");
            return {};
        }
    }

    // E-prime in-place resurrection for pure script class_instance
    strong_ptr<script_value::object_holder> ensure_instance_alive(
        const instance_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (!snap.is_weak) { return snap.strong_holder; }
        if (auto locked = snap.weak_holder.lock()) { return locked; }

        class_instance* raw = snap.raw_ptr;
        if (!raw) { return {}; }
        detail::control_block_base* cb = detail::cb_from_object(raw);
        if (!cb) { return {}; }

        cb->add_weak();
        cb->strong_count = 1;
        if (std::shared_ptr<class_definition>* pin = detail::object_block::definition_pin(cb);
            pin && !*pin && snap.cls) {
            *pin = snap.cls->shared_from_this();
        }
        if (uint64_t* b = detail::object_block::birth(cb)) {
            *b = snap.birth_order;
        }
        revived_births.push_back(snap.birth_order);
        using block_cb = detail::control_block<class_instance>;
        auto* inst = new (static_cast<block_cb*>(cb)->storage) class_instance(class_instance::interned_name_t{}, snap.type_id, eng);
        if (snap.was_trailing) {
            inst->adopt_raw_cells(static_cast<uint32_t>(snap.flat_size));
            inst->construct_cells();
        }
        inst->set_class_definition(snap.cls);
        inst->restore_sandbox_flags(snap.script_layer_retired, snap.seeded_from_plan,
                                    snap.destructor_armed, snap.late_destructor, snap.constructed_levels);
        if (snap.was_registered && snap.cls) {
            auto idx_it = instance_index.find(inst);
            if (idx_it != instance_index.end()) {
                pins.revived_reg_indices.push_back(idx_it->second);
            } else {
                snap.cls->register_live_instance_after(nullptr, inst);
            }
        }
        if (snap.cls && (snap.cls->rollback_hook_mask() & class_definition::k_rollback_create_hook)) {
            pins.revived_create_hooks.push_back(inst);
        }
        strong_ptr<script_value::object_holder> resurrected =
            detail::adopt_pooled<script_value::object_holder>(static_cast<script_value::object_holder*>(inst));
        pins.instances.push_back(resurrected);
        return resurrected;
    }

    // Container E-prime in-place resurrection for parked script_array
    strong_ptr<script_array> ensure_array_alive(const array_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (!snap.raw_ptr || !snap.cb) { return {}; }
        if (park_reg && park_reg->claim_parked(snap.cb)) {
            snap.cb->strong_count = 1;
            snap.cb->weak_count = 1;
            using block_cb = detail::control_block<script_array>;
            auto* arr = new (static_cast<block_cb*>(snap.cb)->storage) script_array(snap.kind);
            arr->owner = eng;
            if (snap.was_inline && snap.elem_cls) {
                arr->make_inline(snap.elem_cls, snap.elem_tag);
            } else if (snap.kind == script_array::kind_t::obj && snap.had_class_record && snap.elem_cls) {
                arr->register_class_elements(snap.elem_cls, snap.elem_tag);
            }
            strong_ptr<script_array> resurrected = detail::adopt_pooled<script_array>(arr);
            pins.arrays.push_back(resurrected);
            return resurrected;
        }
        return detail::strong_from_object<script_array>(snap.raw_ptr);
    }

    // Container E-prime in-place resurrection for parked script_map
    strong_ptr<script_map> ensure_map_alive(const map_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (!snap.raw_ptr || !snap.cb) { return {}; }
        if (park_reg && park_reg->claim_parked(snap.cb)) {
            snap.cb->strong_count = 1;
            snap.cb->weak_count = 1;
            using block_cb = detail::control_block<script_map>;
            auto* m = new (static_cast<block_cb*>(snap.cb)->storage) script_map(eng);
            strong_ptr<script_map> resurrected = detail::adopt_pooled<script_map>(m);
            pins.maps.push_back(resurrected);
            return resurrected;
        }
        return detail::strong_from_object<script_map>(snap.raw_ptr);
    }

    // E-prime in-place resurrection for dead by-ref capture cell (reference_holder)
    strong_ptr<script_value::reference_holder> ensure_ref_cell_alive(
        const ref_cell_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (auto locked = snap.weak_holder.lock()) { return locked; }
        auto* raw = snap.raw_ptr;
        if (!raw) { return {}; }
        detail::control_block_base* cb = detail::cb_from_object(raw);
        if (!cb) { return {}; }
        cb->add_weak();
        cb->strong_count = 1;
        using block_cb = detail::control_block<script_value::reference_holder>;
        auto* rh = new (static_cast<block_cb*>(cb)->storage) script_value::reference_holder();
        rh->owner = eng;
        new (rh->cell_storage) script_value(script_value::make_null(eng));
        rh->has_cell = true;
        rh->key_view = snap.key_view;
        rh->const_view = snap.const_view;
        strong_ptr<script_value::reference_holder> resurrected =
            detail::adopt_pooled<script_value::reference_holder>(rh);
        pins.refs.push_back(resurrected);
        return resurrected;
    }

    static std::shared_ptr<environment> resolve_parent_env(
        const std::weak_ptr<environment>& weak_parent, const environment* raw_parent,
        engine* eng, const resurrection_pins& pins) noexcept {
        if (auto p = weak_parent.lock()) { return p; }
        if (raw_parent) {
            if (auto it = pins.revived_envs.find(raw_parent); it != pins.revived_envs.end()) {
                return it->second;
            }
        }
        return eng ? eng->get_global_environment() : nullptr;
    }

    // Container E-prime in-place resurrection for parked closure script_function_node
    strong_ptr<script_function_node> ensure_closure_alive(closure_node_snapshot& snap, engine* eng, resurrection_pins& pins) noexcept {
        if (!snap.raw_node || !snap.cb) { return {}; }
        if (park_reg && park_reg->claim_parked(snap.cb)) {
            snap.cb->strong_count = 1;
            snap.cb->weak_count = 1;
            auto env = snap.weak_closure_env.lock();
            if (!env && snap.closure_env_raw) {
                auto it = pins.revived_envs.find(snap.closure_env_raw);
                if (it != pins.revived_envs.end()) {
                    env = it->second;
                } else {
                    auto parent = resolve_parent_env(snap.closure_env_parent, snap.closure_env_parent_raw, eng, pins);
                    env = std::make_shared<environment>(std::move(parent), eng->get_symbolizer());
                    env->bind_engine(eng);
                    for (uint64_t nid : snap.closure_env_ids) {
                        env->define(nid, script_value::make_null(eng));
                    }
                    pins.revived_envs.emplace(snap.closure_env_raw, env);
                }
                snap.weak_closure_env = env;
            }
            auto fn_sp = std::make_shared<script_defined_function>(
                snap.name, snap.shared_parameters, snap.return_type, snap.body, std::move(env), snap.local_count);
            fn_sp->has_reference_parameters = snap.has_reference_parameters;
            fn_sp->unit = snap.unit;
            fn_sp->declaring_scope = snap.declaring_scope;
            fn_sp->declaring_scope_raw = snap.declaring_scope_raw;
            fn_sp->captures_this = snap.captures_this;
            fn_sp->access_class = snap.access_class;
            fn_sp->declared = snap.declared;
            fn_sp->line = snap.line;
            fn_sp->context = snap.context;
            fn_sp->saved_source = snap.saved_source;
            fn_sp->generic_stamp = snap.generic_stamp;
            fn_sp->decl = snap.decl;
            fn_sp->home = snap.home;
            fn_sp->backend_body_cache = snap.backend_body_cache;
            if (snap.has_converted_captures) {
                fn_sp->is_converted = true;
                fn_sp->captures_storage.by_ref_mask = snap.capture_by_ref_mask;
                fn_sp->captures_storage.ids = snap.capture_ids;
            }
            snap.weak_fn = fn_sp;
            script_callable payload;
            payload.kind = script_callable::kind_type::function;
            payload.fn = fn_sp;
            script_function callable{script_callable_thunk{eng, std::move(payload)}};
            using block_cb = detail::control_block<script_function_node>;
            auto* node = new (static_cast<block_cb*>(snap.cb)->storage) script_function_node(std::move(callable), eng);
            node->binds_instance = snap.binds_instance;
            strong_ptr<script_function_node> resurrected = detail::adopt_pooled<script_function_node>(node);
            pins.functions.push_back(resurrected);
            return resurrected;
        }
        return detail::strong_from_object<script_function_node>(snap.raw_node);
    }

    // A class value is never null: a scope held by value that died since the checkpoint comes back spent, made by its bound class
    // (no script runs, whatever a script declares under the name). A handle or a weak_ptr to it reads null.
    static script_value spent_scope(const type_info* stamp, engine* eng) noexcept {
        try {
            const type_info* scope_type = detail::engine_access::local_only_type(*eng);
            if (stamp && scope_type && stamp->base_type == script_value_type::jai_object_type && stamp->type_name == scope_type->type_name) {
                return detail::make_spent_snapshot_scope(*eng);
            }
        } catch (...) {}
        return script_value::make_null(eng);
    }

    script_value materialize_value(const snap_value& sv, engine* eng, resurrection_pins& pins) noexcept {
        switch (sv.kind) {
            case snap_value::kind_t::plain:
                return sv.plain;
            case snap_value::kind_t::weak_instance: {
                if (auto locked = sv.weak_holder.lock()) {
                    return script_value::from_object_holder(std::move(locked), sv.stamp);
                }
                if (const void* raw_h = sv.weak_holder.owner_identity()) {
                    auto it = instance_index.find(static_cast<const class_instance*>(raw_h));
                    if (it != instance_index.end()) {
                        auto live = ensure_instance_alive(instances[it->second], eng, pins);
                        if (live) { return script_value::from_object_holder(std::move(live), sv.stamp); }
                    }
                }
                return script_value::make_null(eng);
            }
            case snap_value::kind_t::weak_scope: {
                if (auto locked = sv.weak_holder.lock()) {
                    return script_value::from_object_holder(std::move(locked), sv.stamp);
                }
                return spent_scope(sv.stamp.get(), eng);
            }
            case snap_value::kind_t::weak_array: {
                auto it = array_index.find(static_cast<const script_array*>(sv.raw_node));
                if (it != array_index.end()) {
                    auto live = ensure_array_alive(arrays[it->second], eng, pins);
                    if (live) { return wrap_array(std::move(live), sv.stamp); }
                }
                return script_value::make_null(eng);
            }
            case snap_value::kind_t::weak_map: {
                auto it = map_index.find(static_cast<const script_map*>(sv.raw_node));
                if (it != map_index.end()) {
                    auto live = ensure_map_alive(maps[it->second], eng, pins);
                    if (live) { return wrap_map(std::move(live), sv.stamp); }
                }
                return script_value::make_null(eng);
            }
            case snap_value::kind_t::weak_function: {
                auto it = closure_index.find(static_cast<const script_function_node*>(sv.raw_node));
                if (it != closure_index.end()) {
                    auto live = ensure_closure_alive(closures[it->second], eng, pins);
                    if (live) { return wrap_function(std::move(live), sv.stamp); }
                }
                return script_value::make_null(eng);
            }
            case snap_value::kind_t::weak_coroutine: {
                if (auto locked = sv.weak_holder.lock()) {
                    return script_value::from_object_holder(std::move(locked), sv.stamp);
                }
                auto it = coroutine_index.find(static_cast<const coroutine_handle*>(sv.raw_node));
                if (it != coroutine_index.end()) {
                    auto live = ensure_coroutine_alive(coroutines[it->second], eng, pins);
                    if (live) { return script_value::from_object_holder(std::move(live), sv.stamp); }
                }
                return script_value::make_null(eng);
            }
            case snap_value::kind_t::weak_ref_cell: {
                auto it = ref_cell_index.find(static_cast<const script_value::reference_holder*>(sv.raw_node));
                if (it != ref_cell_index.end()) {
                    auto live = ensure_ref_cell_alive(ref_cells[it->second], eng, pins);
                    if (live) { return wrap_ref_cell(std::move(live), sv.stamp); }
                }
                return script_value::make_null(eng);
            }
        }
        return script_value::make_null(eng);
    }

    // Unified iterative work-stack value copier (zero recursion, zero depth cap):
    // - detached_prev (allowed_classes == nullptr): clones value fields for 1-arg on_rollback_update(prev)
    //   without running script copy constructors or ~T() (destructor_owner = nullptr), preserving
    //   shared_ptr<T> handle identity so prev.n matches pre-rollback handles.
    // - sandbox_escape (allowed_classes != nullptr): copies a return graph out of sandbox_execute(),
    //   validating EVERY nested class, handle, coroutine, closure, weak_ptr, and sandbox_scope at any depth.
    struct value_copy_opts {
        bool detached_prev = false;
        const std::unordered_set<std::string>* allowed_classes = nullptr;
        std::vector<class_instance*>* defer_registration = nullptr;
    };

    static script_value iterative_copy_value(const script_value& root, engine* eng, const value_copy_opts& opts) {
        if (!eng) { return script_value::make_null(nullptr); }

        std::unordered_map<const script_array*, strong_ptr<script_array>> copied_arrays;
        std::unordered_map<const script_map*, strong_ptr<script_map>> copied_maps;
        std::unordered_map<const class_instance*, strong_ptr<class_instance>> copied_instances;

        struct array_task {
            strong_ptr<script_array> src;
            strong_ptr<script_array> dst;
        };
        struct instance_task {
            strong_ptr<class_instance> src;
            strong_ptr<class_instance> dst;
        };
        struct map_entry_pair {
            script_value key;
            script_value val;
        };
        struct map_task {
            strong_ptr<script_map> dst;
            bool enum_values = false;
            std::vector<map_entry_pair> entries;
        };

        std::vector<array_task> array_tasks;
        std::vector<instance_task> instance_tasks;
        std::vector<map_task> map_tasks;

        auto make_instance_shell = [&](class_instance* ci, bool inline_view) -> strong_ptr<class_instance> {
            class_definition* cls = ci->get_class_definition();
            if (opts.allowed_classes && cls && cls->is_script_class() && !opts.allowed_classes->count(cls->get_name())) {
                throw runtime_error("snapshot_execute() cannot return an instance of snapshot-local class '" + cls->get_name() + "'");
            }
            if (!inline_view) {
                if (auto it = copied_instances.find(ci); it != copied_instances.end()) {
                    return it->second;
                }
            }
            const uint32_t slots = static_cast<uint32_t>(ci->flat_fields_.size());
            const uint64_t tid = cls ? cls->get_type_id() : eng->symbolize(ci->get_class_name());
            strong_ptr<class_instance> copy;
            if (opts.detached_prev) {
                copy = class_instance::make(tid, eng, slots, nullptr, nullptr);
                copy->set_class_definition(cls);
                copy->restore_sandbox_flags(ci->script_layer_retired(), false, false, false, class_instance::k_nothing_constructed);
            } else {
                copy = cls ? cls->allocate_instance() : class_instance::make(tid, eng, slots, nullptr, nullptr);
                copy->set_class_definition(cls);
                copy->restore_sandbox_flags(ci->script_layer_retired(), ci->is_seeded_from_plan(),
                                            ci->is_destructor_armed(), ci->is_late_destructor(), ci->constructed_levels_raw());
                if (cls) {
                    if (opts.defer_registration) {
                        opts.defer_registration->push_back(copy.get());
                    } else {
                        cls->register_live_instance(copy.get());
                    }
                }
            }
            if (!inline_view) { copied_instances.emplace(ci, copy); }
            instance_tasks.push_back({detail::strong_from_object<class_instance>(ci), copy});
            return copy;
        };

        auto shell_of = [&](const script_value& raw_v) -> script_value {
            const script_value* vp = &raw_v;
            while (vp->is_reference()) { vp = &vp->deref(); }
            const script_value& v = *vp;
            switch (v.raw_storage_index()) {
                case script_value::TYPEID_NULL:
                case script_value::TYPEID_INVALID:
                case script_value::TYPEID_INT:
                case script_value::TYPEID_FLOAT:
                case script_value::TYPEID_CHAR:
                case script_value::TYPEID_BOOL:
                case script_value::TYPEID_STRING:
                    return v;
                case script_value::TYPEID_UTF8_STRING:
                    return v.clone();
                case script_value::TYPEID_VEC2:
                case script_value::TYPEID_IVEC2:
                case script_value::TYPEID_VEC3:
                case script_value::TYPEID_IVEC3:
                case script_value::TYPEID_VEC4:
                case script_value::TYPEID_COLOR:
                    return script_value::make_vec(v.type(), v.unchecked_vec_node().words, eng);
                case script_value::TYPEID_ARRAY: {
                    auto src = v.unchecked_get_array_storage();
                    if (!src) { return v; }
                    if (auto it = copied_arrays.find(src.get()); it != copied_arrays.end()) {
                        return wrap_array(it->second, v.stamp());
                    }
                    const type_info_ptr elem_t = v.stamp() && !v.stamp()->type_params.empty() ? v.stamp()->type_params[0] : nullptr;
                    script_value res = script_value::make_array(elem_t, eng, src->size());
                    auto dst = res.unchecked_get_array_storage();
                    copied_arrays.emplace(src.get(), dst);
                    if (src->kind() == script_array::kind_t::i64 ||
                        src->kind() == script_array::kind_t::f64 ||
                        src->kind() == script_array::kind_t::b8 ||
                        src->kind() == script_array::kind_t::c8 ||
                        src->kind() == script_array::kind_t::u8 ||
                        src->kind() == script_array::kind_t::i8 ||
                        script_array::is_vec_kind(src->kind())) {
                        dst->assign_buffer(*src);
                    } else {
                        array_tasks.push_back({src, dst});
                    }
                    return res;
                }
                case script_value::TYPEID_MAP: {
                    auto src = v.unchecked_get_map_storage();
                    if (!src) { return v; }
                    if (auto it = copied_maps.find(src.get()); it != copied_maps.end()) {
                        return wrap_map(it->second, v.stamp());
                    }
                    const type_info_ptr kt = v.stamp() && v.stamp()->type_params.size() >= 1 ? v.stamp()->type_params[0] : nullptr;
                    const type_info_ptr vt = v.stamp() && v.stamp()->type_params.size() >= 2 ? v.stamp()->type_params[1] : nullptr;
                    script_value res = script_value::make_map(kt, vt, eng);
                    auto dst = res.unchecked_get_map_storage();
                    copied_maps.emplace(src.get(), dst);
                    dst->reserve(src->size());
                    map_task mt;
                    mt.dst = dst;
                    mt.enum_values = src->enum_values();
                    mt.entries.reserve(src->size());
                    for (auto it = src->begin(); it != src->end(); ++it) {
                        mt.entries.push_back({it->first, it->second});
                    }
                    map_tasks.push_back(std::move(mt));
                    return res;
                }
                case script_value::TYPEID_OBJECT: {
                    auto h = v.unchecked_get_object_holder();
                    if (!h) { return script_value::make_null(eng); }
                    if (opts.allowed_classes) {
                        if (h->is_coroutine_handle()) {
                            throw runtime_error("snapshot_execute() cannot return a coroutine handle out of a rolled-back snapshot");
                        }
                        if (eng->sandbox_is_scope_holder(h.get())) {
                            throw runtime_error("snapshot_execute() cannot return a snapshot_scope out of a rolled-back snapshot");
                        }
                    }
                    const bool is_shared = v.stamp() && v.stamp()->base_type == script_value_type::jai_shared_ptr_type;
                    if (opts.detached_prev && is_shared) {
                        return v;
                    }
                    if (!h->is_instance()) { return v; }
                    class_instance* ci = h->unchecked_instance();
                    if (!ci) { return v; }
                    if (ci->has_native_cpp()) {
                        if (opts.allowed_classes) {
                            class_definition* cls = ci->get_class_definition();
                            if (cls && cls->is_script_class() && !opts.allowed_classes->count(cls->get_name())) {
                                throw runtime_error("snapshot_execute() cannot return an instance of snapshot-local class '" + cls->get_name() + "'");
                            }
                        }
                        return v;
                    }
                    const bool inline_view = ci->flat_fields_.embedded();
                    strong_ptr<class_instance> copy = make_instance_shell(ci, inline_view);
                    class_definition* cls = ci->get_class_definition();
                    if (!cls) { return script_value::make_null(eng); }
                    script_value res = script_value::make_class_object(*cls, std::move(copy), eng);
                    if (is_shared) { res.set_stamp(v.stamp()); }
                    return res;
                }
                case script_value::TYPEID_FUNCTION:
                    if (opts.allowed_classes) {
                        throw runtime_error("snapshot_execute() cannot return a closure or function out of a rolled-back snapshot");
                    }
                    return v;
                case script_value::TYPEID_WEAK_PTR:
                    if (opts.allowed_classes) {
                        throw runtime_error("snapshot_execute() cannot return a weak_ptr out of a rolled-back snapshot");
                    }
                    return v;
                default:
                    return v;
            }
        };

        script_value result = shell_of(root);

        std::vector<map_task> ready_maps;
        while (!array_tasks.empty() || !instance_tasks.empty() || !map_tasks.empty()) {
            while (!array_tasks.empty() || !instance_tasks.empty()) {
                if (!array_tasks.empty()) {
                    array_task t = std::move(array_tasks.back());
                    array_tasks.pop_back();
                    if (t.src->inline_) {
                        class_definition* src_cls = t.src->inline_class();
                        const size_t n = t.src->inline_count();
                        const uint32_t stride = t.src->inl_stride_;
                        if (src_cls && stride > 0) {
                            if (opts.allowed_classes && src_cls->is_script_class() && !opts.allowed_classes->count(src_cls->get_name())) {
                                throw runtime_error("snapshot_execute() cannot return an instance of snapshot-local class '" + src_cls->get_name() + "'");
                            }
                            const uint32_t slots = src_cls->field_slot_count();
                            for (size_t i = 0; i < n; ++i) {
                                strong_ptr<class_instance> copy = opts.detached_prev
                                    ? class_instance::make(src_cls->get_type_id(), eng, slots, nullptr, nullptr)
                                    : src_cls->allocate_instance();
                                copy->set_class_definition(src_cls);
                                if (opts.detached_prev) {
                                    copy->restore_sandbox_flags(false, false, false, false, class_instance::k_nothing_constructed);
                                } else {
                                    src_cls->register_live_instance(copy.get());
                                }
                                const size_t base = i * stride;
                                for (uint32_t s = 0; s < stride && base + s < t.src->values_.size(); ++s) {
                                    script_value fv = shell_of(t.src->values_[base + s]);
                                    if (copy->flat_fields_.implicit()) {
                                        *copy->flat_fields_.cell(s) = std::move(fv);
                                    } else {
                                        copy->flat_fields_[s] = copy->make_cell(std::move(fv));
                                    }
                                }
                                t.dst->push(script_value::make_class_object(*src_cls, std::move(copy), eng));
                            }
                        }
                    } else {
                        const size_t n = t.src->size();
                        for (size_t i = 0; i < n; ++i) {
                            t.dst->push(shell_of(t.src->get(i, eng)));
                        }
                    }
                } else {
                    instance_task t = std::move(instance_tasks.back());
                    instance_tasks.pop_back();
                    const uint32_t slots = static_cast<uint32_t>(t.src->flat_fields_.size());
                    for (uint32_t slot = 0; slot < slots; ++slot) {
                        if (const script_value* fv = t.src->flat_fields_.cell(slot)) {
                            if (fv->raw_storage_index() != script_value::TYPEID_INVALID) {
                                script_value cloned = shell_of(*fv);
                                if (t.dst->flat_fields_.implicit()) {
                                    *t.dst->flat_fields_.cell(slot) = std::move(cloned);
                                } else {
                                    t.dst->flat_fields_[slot] = t.dst->make_cell(std::move(cloned));
                                }
                            }
                        }
                    }
                }
            }
            if (!map_tasks.empty()) {
                map_task mt = std::move(map_tasks.back());
                map_tasks.pop_back();
                for (auto& kv : mt.entries) {
                    kv.key = shell_of(kv.key);
                    kv.val = shell_of(kv.val);
                }
                ready_maps.push_back(std::move(mt));
            }
        }
        for (size_t i = ready_maps.size(); i-- > 0;) {
            auto& mt = ready_maps[i];
            for (auto& kv : mt.entries) {
                mt.dst->emplace(std::move(kv.key), std::move(kv.val));
            }
            mt.dst->mark_enum_values(mt.enum_values);
        }
        return result;
    }

    static script_value build_detached_prev_instance(class_instance* inst, engine* eng) {
        if (!inst || !eng) { return script_value::make_null(eng); }
        class_definition* cls = inst->get_class_definition();
        if (!cls) { return script_value::make_null(eng); }
        script_value root = script_value::make_class_object(*cls, detail::strong_from_object<class_instance>(inst), eng);
        return iterative_copy_value(root, eng, value_copy_opts{/*detached_prev=*/true, /*allowed_classes=*/nullptr});
    }

    // Iterative work-stack value-diff for on_rollback_update (zero recursion, zero depth cap):
    // compares live state reachable by value from `root_ci` against its checkpoint snapshot.
    // Handles (shared_ptr/weak_ptr/host) compare by pointer identity; value classes & containers
    // compare by contents at arbitrary nesting depth.
    bool instance_differs(const class_instance* root_ci, const instance_snapshot& root_snap,
                          std::unordered_map<const void*, bool>& /*memo*/) const noexcept {
        if (!root_ci) { return true; }
        struct diff_pair {
            const script_value* cur;
            const snap_value* sv;
        };
        std::vector<diff_pair> work;
        std::unordered_set<const void*> visited;

        auto push_instance = [&](const class_instance* ci, const instance_snapshot& snap) -> bool {
            if (!ci) { return true; }
            if (!visited.insert(ci).second) { return false; }
            if (ci->flat_fields_.size() != snap.flat_size) { return true; }
            for (const auto& [slot, sv] : snap.fields) {
                const script_value* fv = ci->flat_fields_.cell(slot);
                if (!fv) { return true; }
                work.push_back({fv, &sv});
            }
            return false;
        };

        auto push_array = [&](const script_array* arr, const array_snapshot& snap) -> bool {
            if (!arr) { return true; }
            if (!visited.insert(arr).second) { return false; }
            if (arr->inline_ != snap.was_inline || arr->kind_ != snap.kind) { return true; }
            if (snap.was_inline) {
                if (arr->values_.size() != snap.values.size()) { return true; }
                for (size_t i = 0; i < snap.values.size(); ++i) {
                    work.push_back({&arr->values_[i], &snap.values[i]});
                }
                return false;
            }
            switch (snap.kind) {
                case script_array::kind_t::hetero:
                    if (arr->values_.size() != snap.values.size()) { return true; }
                    for (size_t i = 0; i < snap.values.size(); ++i) {
                        work.push_back({&arr->values_[i], &snap.values[i]});
                    }
                    return false;
                case script_array::kind_t::i64: return arr->ints_ != snap.ints;
                case script_array::kind_t::f64:
                    if (arr->floats_.size() != snap.floats.size()) { return true; }
                    return !snap.floats.empty() &&
                           std::memcmp(arr->floats_.data(), snap.floats.data(), snap.floats.size() * sizeof(script_float)) != 0;
                case script_array::kind_t::str:
                    if (arr->strs_.size() != snap.strs.size()) { return true; }
                    for (size_t i = 0; i < snap.strs.size(); ++i) {
                        if (arr->strs_[i].get() != snap.strs[i].get() &&
                            (!arr->strs_[i] || !snap.strs[i] || *arr->strs_[i] != *snap.strs[i])) {
                            return true;
                        }
                    }
                    return false;
                case script_array::kind_t::obj:
                    if (arr->objs_.size() != snap.objs.size()) { return true; }
                    for (size_t i = 0; i < snap.objs.size(); ++i) {
                        const auto& cur_slot = arr->objs_[i];
                        const auto& ss = snap.objs[i];
                        const void* cur_raw = cur_slot.handle.get();
                        const void* snap_raw = ss.is_weak ? ss.weak_holder.owner_identity() : ss.strong_holder.get();
                        if (cur_raw != snap_raw) { return true; }
                        const bool is_handle = cur_slot.tag && cur_slot.tag->base_type == script_value_type::jai_shared_ptr_type;
                        if (!is_handle && cur_slot.handle && cur_slot.handle->is_instance()) {
                            auto iit = instance_index.find(cur_slot.handle->unchecked_instance());
                            if (iit != instance_index.end()) {
                                if (push_instance(cur_slot.handle->unchecked_instance(), instances[iit->second])) { return true; }
                            }
                        }
                    }
                    return false;
                default:
                    return arr->bytes_ != snap.bytes;
            }
        };

        auto push_map = [&](const script_map* m, const map_snapshot& snap) -> bool {
            if (!m) { return true; }
            if (!visited.insert(m).second) { return false; }
            if (m->size() != snap.entries.size()) { return true; }
            size_t i = 0;
            for (auto it = m->begin(); it != m->end(); ++it, ++i) {
                work.push_back({&it->first, &snap.entries[i].first});
                work.push_back({&it->second, &snap.entries[i].second});
            }
            return false;
        };

        if (push_instance(root_ci, root_snap)) { return true; }

        while (!work.empty()) {
            const diff_pair item = work.back();
            work.pop_back();
            const script_value& cur = *item.cur;
            const snap_value& sv = *item.sv;
            switch (sv.kind) {
                case snap_value::kind_t::weak_instance: {
                    if (cur.raw_storage_index() != script_value::TYPEID_OBJECT) { return true; }
                    const auto& h = cur.unchecked_get_object_holder();
                    if (h.get() != sv.weak_holder.owner_identity()) { return true; }
                    const bool is_handle = (sv.stamp && sv.stamp->base_type == script_value_type::jai_shared_ptr_type) ||
                                           (cur.stamp() && cur.stamp()->base_type == script_value_type::jai_shared_ptr_type);
                    if (!is_handle && h && h->is_instance()) {
                        auto it = instance_index.find(h->unchecked_instance());
                        if (it != instance_index.end()) {
                            if (push_instance(h->unchecked_instance(), instances[it->second])) { return true; }
                        }
                    }
                    break;
                }
                case snap_value::kind_t::weak_scope:
                case snap_value::kind_t::weak_coroutine:
                    if (cur.raw_storage_index() != script_value::TYPEID_OBJECT) { return true; }
                    if (cur.unchecked_get_object_holder().get() != sv.weak_holder.owner_identity()) { return true; }
                    break;
                case snap_value::kind_t::weak_array: {
                    if (cur.raw_storage_index() != script_value::TYPEID_ARRAY) { return true; }
                    const script_array* arr = cur.unchecked_get_array_storage().get();
                    if (arr != static_cast<const script_array*>(sv.raw_node)) { return true; }
                    auto it = array_index.find(arr);
                    if (it != array_index.end() && push_array(arr, arrays[it->second])) { return true; }
                    break;
                }
                case snap_value::kind_t::weak_map: {
                    if (cur.raw_storage_index() != script_value::TYPEID_MAP) { return true; }
                    const script_map* m = cur.unchecked_get_map_storage().get();
                    if (m != static_cast<const script_map*>(sv.raw_node)) { return true; }
                    auto it = map_index.find(m);
                    if (it != map_index.end() && push_map(m, maps[it->second])) { return true; }
                    break;
                }
                case snap_value::kind_t::weak_function:
                    if (cur.raw_storage_index() != script_value::TYPEID_FUNCTION) { return true; }
                    if (get_function_node(cur).get() != static_cast<const script_function_node*>(sv.raw_node)) { return true; }
                    break;
                case snap_value::kind_t::weak_ref_cell: {
                    if (cur.raw_storage_index() != script_value::TYPEID_REFERENCE || cur.holds_place()) { return true; }
                    const auto* rh_ptr = cur.storage_.get_if<script_value::TYPEID_REFERENCE>();
                    if (!rh_ptr || rh_ptr->get() != static_cast<const script_value::reference_holder*>(sv.raw_node)) { return true; }
                    break;
                }
                case snap_value::kind_t::plain: {
                    const size_t k = cur.raw_storage_index();
                    if (k != sv.plain.raw_storage_index()) { return true; }
                    switch (k) {
                        case script_value::TYPEID_NULL:
                        case script_value::TYPEID_INVALID: break;
                        case script_value::TYPEID_INT:
                            if (cur.unchecked_as_int() != sv.plain.unchecked_as_int()) { return true; }
                            break;
                        case script_value::TYPEID_FLOAT: {
                            const double a = cur.unchecked_as_float(), b = sv.plain.unchecked_as_float();
                            if (std::memcmp(&a, &b, sizeof(double)) != 0) { return true; }
                            break;
                        }
                        case script_value::TYPEID_BOOL:
                            if (cur.unchecked_as_bool() != sv.plain.unchecked_as_bool()) { return true; }
                            break;
                        case script_value::TYPEID_CHAR:
                            if (cur.unchecked_as_char() != sv.plain.unchecked_as_char()) { return true; }
                            break;
                        case script_value::TYPEID_STRING:
                            if (cur.unchecked_as_string() != sv.plain.unchecked_as_string()) { return true; }
                            break;
                        case script_value::TYPEID_UTF8_STRING: {
                            const auto& u = cur.unchecked_get_utf8_storage();
                            if (u.get() != sv.plain.unchecked_get_utf8_storage().get()) { return true; }
                            for (const auto& us : utf8s) {
                                if (us.node.get() == u.get()) {
                                    if (u->bytes != us.bytes) { return true; }
                                    break;
                                }
                            }
                            break;
                        }
                        case script_value::TYPEID_VEC2:
                        case script_value::TYPEID_IVEC2:
                        case script_value::TYPEID_VEC3:
                        case script_value::TYPEID_IVEC3:
                        case script_value::TYPEID_VEC4:
                        case script_value::TYPEID_COLOR: {
                            const auto& vn = cur.unchecked_get_vec_storage();
                            if (vn.get() != sv.plain.unchecked_get_vec_storage().get()) { return true; }
                            for (const auto& vs : vecs) {
                                if (vs.node.get() == vn.get()) {
                                    if (std::memcmp(vn->words, vs.words, sizeof(vs.words)) != 0) { return true; }
                                    break;
                                }
                            }
                            break;
                        }
                        case script_value::TYPEID_ARRAY: {
                            const script_array* arr = cur.unchecked_get_array_storage().get();
                            if (arr != sv.plain.unchecked_get_array_storage().get()) { return true; }
                            auto it = array_index.find(arr);
                            if (it != array_index.end() && push_array(arr, arrays[it->second])) { return true; }
                            break;
                        }
                        case script_value::TYPEID_OBJECT:
                            if (cur.unchecked_get_object_holder().get() != sv.plain.unchecked_get_object_holder().get()) { return true; }
                            break;
                        case script_value::TYPEID_WEAK_PTR: {
                            const auto* a = cur.storage_.get_if<script_value::TYPEID_WEAK_PTR>();
                            const auto* b = sv.plain.storage_.get_if<script_value::TYPEID_WEAK_PTR>();
                            if ((a ? a->owner_identity() : nullptr) != (b ? b->owner_identity() : nullptr)) { return true; }
                            break;
                        }
                        default: break;
                    }
                    break;
                }
            }
        }
        return false;
    }

    // O(1) slot-identity comparison (no deep traversal) used to skip rebuilding untouched maps.
    static bool snap_value_same_slot(const script_value& cur, const snap_value& sv) noexcept {
        switch (sv.kind) {
            case snap_value::kind_t::weak_instance:
            case snap_value::kind_t::weak_scope:
            case snap_value::kind_t::weak_coroutine:
                return cur.raw_storage_index() == script_value::TYPEID_OBJECT &&
                       cur.unchecked_get_object_holder().get() == sv.weak_holder.owner_identity();
            case snap_value::kind_t::weak_array:
                return cur.raw_storage_index() == script_value::TYPEID_ARRAY &&
                       cur.unchecked_get_array_storage().get() == static_cast<const script_array*>(sv.raw_node);
            case snap_value::kind_t::weak_map:
                return cur.raw_storage_index() == script_value::TYPEID_MAP &&
                       cur.unchecked_get_map_storage().get() == static_cast<const script_map*>(sv.raw_node);
            case snap_value::kind_t::weak_function:
                return cur.raw_storage_index() == script_value::TYPEID_FUNCTION &&
                       get_function_node(cur).get() == static_cast<const script_function_node*>(sv.raw_node);
            case snap_value::kind_t::weak_ref_cell: {
                if (cur.raw_storage_index() != script_value::TYPEID_REFERENCE || cur.holds_place()) { return false; }
                const auto* rh_ptr = cur.storage_.get_if<script_value::TYPEID_REFERENCE>();
                return rh_ptr && rh_ptr->get() == static_cast<const script_value::reference_holder*>(sv.raw_node);
            }
            case snap_value::kind_t::plain: {
                const size_t k = cur.raw_storage_index();
                if (k != sv.plain.raw_storage_index()) { return false; }
                switch (k) {
                    case script_value::TYPEID_NULL:
                    case script_value::TYPEID_INVALID: return true;
                    case script_value::TYPEID_INT: return cur.unchecked_as_int() == sv.plain.unchecked_as_int();
                    case script_value::TYPEID_FLOAT: {
                        const double a = cur.unchecked_as_float(), b = sv.plain.unchecked_as_float();
                        return std::memcmp(&a, &b, sizeof(double)) == 0;
                    }
                    case script_value::TYPEID_BOOL: return cur.unchecked_as_bool() == sv.plain.unchecked_as_bool();
                    case script_value::TYPEID_CHAR: return cur.unchecked_as_char() == sv.plain.unchecked_as_char();
                    case script_value::TYPEID_STRING: return cur.unchecked_as_string() == sv.plain.unchecked_as_string();
                    case script_value::TYPEID_UTF8_STRING:
                        return cur.unchecked_get_utf8_storage().get() == sv.plain.unchecked_get_utf8_storage().get();
                    case script_value::TYPEID_VEC2:
                    case script_value::TYPEID_IVEC2:
                    case script_value::TYPEID_VEC3:
                    case script_value::TYPEID_IVEC3:
                    case script_value::TYPEID_VEC4:
                    case script_value::TYPEID_COLOR:
                        return cur.unchecked_get_vec_storage().get() == sv.plain.unchecked_get_vec_storage().get();
                    case script_value::TYPEID_ARRAY:
                        return cur.unchecked_get_array_storage().get() == sv.plain.unchecked_get_array_storage().get();
                    case script_value::TYPEID_OBJECT:
                        return cur.unchecked_get_object_holder().get() == sv.plain.unchecked_get_object_holder().get();
                    case script_value::TYPEID_WEAK_PTR: {
                        const auto* a = cur.storage_.get_if<script_value::TYPEID_WEAK_PTR>();
                        const auto* b = sv.plain.storage_.get_if<script_value::TYPEID_WEAK_PTR>();
                        return (a ? a->owner_identity() : nullptr) == (b ? b->owner_identity() : nullptr);
                    }
                    default:
                        return false;
                }
            }
        }
        return false;
    }

    static bool map_has_compound_key(const map_snapshot& snap) noexcept {
        for (const auto& [sk, _] : snap.entries) {
            if (sk.kind != snap_value::kind_t::plain) { return true; }
            const size_t k = sk.plain.raw_storage_index();
            if (k == script_value::TYPEID_OBJECT || k == script_value::TYPEID_ARRAY || k == script_value::TYPEID_MAP) {
                return true;
            }
        }
        return false;
    }

    // Restores all mutable state IN PLACE, collecting every overwritten/displaced value into
    // `displaced` / `displaced_objs` so NOTHING dies mid-restore (E1: displaced objects are then
    // destroyed under suppress_script_destructors_ after all state is consistent).
    void run_signal_undos(engine* eng, resurrection_pins& pins) noexcept {
        if (signal_undos.empty()) { return; }
        // 1. Detach every receiver added during this scope (and any popped inner scopes)
        for (size_t i = signal_undos.size(); i-- > 0;) {
            auto& u = signal_undos[i];
            if (auto st = u.state.lock(); st && u.undo) {
                u.undo(st, u.id, u.added, nullptr);
            }
        }
        // 2. Restore each (signal_state*, id) to its earliest pre-scope receiver (chronological first wins)
        std::unordered_map<const void*, std::unordered_set<std::string>> restored_ids;
        for (auto& u : signal_undos) {
            auto st = u.state.lock();
            if (!st) { continue; }
            if (!restored_ids[st.get()].insert(u.id).second) { continue; }
            if (u.replaced && u.undo) {
                u.undo(st, u.id, {}, u.replaced);
            } else if (u.replaced_fn_node && u.reconnect_script && eng) {
                auto it = closure_index.find(u.replaced_fn_node);
                if (it != closure_index.end()) {
                    if (auto fn_node = ensure_closure_alive(closures[it->second], eng, pins)) {
                        script_value fn_val = wrap_function(std::move(fn_node), u.replaced_fn_stamp);
                        u.reconnect_script(st, u.id, fn_val, u.replaced_is_source);
                    }
                }
            }
        }
        signal_undos.clear();
    }

    void restore_mutations(engine* eng,
                           std::vector<script_value>& displaced,
                           std::vector<obj_slot>& displaced_objs,
                           std::vector<strong_ptr<class_instance>>& revived_for_create) noexcept {
        resurrection_pins pins;
        std::unordered_set<const script_map*> resurrected_maps;

        // Phase 0: Resurrect all dead instances, parked arrays, parked maps, and parked closures first
        for (const auto& snap : instances) {
            if (snap.is_weak && snap.weak_holder.expired()) {
                (void)ensure_instance_alive(snap, eng, pins);
            }
        }
        for (const auto& snap : arrays) {
            if (snap.cb && park_reg && park_reg->is_parked(snap.cb)) {
                (void)ensure_array_alive(snap, eng, pins);
            }
        }
        for (const auto& snap : maps) {
            if (snap.cb && park_reg && park_reg->is_parked(snap.cb)) {
                (void)ensure_map_alive(snap, eng, pins);
                resurrected_maps.insert(snap.raw_ptr);
            }
        }
        for (auto& snap : closures) {
            if (snap.cb && park_reg && park_reg->is_parked(snap.cb)) {
                (void)ensure_closure_alive(snap, eng, pins);
            }
        }
        for (const auto& snap : ref_cells) {
            if (snap.weak_holder.expired()) {
                (void)ensure_ref_cell_alive(snap, eng, pins);
            }
        }

        // Relink revived instances back into their exact checkpoint positions in each class registry
        // (preserving reflect::instances() order, cycle-survivor teardown order, and tail watermark!)
        auto relink_revived_instances = [&]() noexcept {
            if (pins.revived_reg_indices.empty()) { return; }
            std::vector<size_t> pending;
            pending.swap(pins.revived_reg_indices);
            std::unordered_map<class_definition*, std::vector<size_t>> by_cls;
            for (size_t idx : pending) {
                const auto& snap = instances[idx];
                if (snap.cls && snap.raw_ptr && !snap.raw_ptr->is_registered()) {
                    by_cls[snap.cls].push_back(idx);
                }
            }
            for (auto& [cls, indices] : by_cls) {
                std::unordered_map<const class_instance*, size_t> revived_map;
                revived_map.reserve(indices.size());
                for (size_t idx : indices) {
                    revived_map.emplace(instances[idx].raw_ptr, idx);
                }

                // Build maximal contiguous chains of revived neighbours in original registry order
                std::vector<std::vector<size_t>> chains;
                std::unordered_set<size_t> chained;
                for (size_t idx : indices) {
                    if (chained.count(idx)) { continue; }
                    const void* prev_id = instances[idx].reg_prev_weak.owner_identity();
                    if (prev_id && revived_map.count(static_cast<const class_instance*>(prev_id))) {
                        continue; // not a chain head
                    }
                    std::vector<size_t> chain;
                    size_t cur = idx;
                    while (chained.insert(cur).second) {
                        chain.push_back(cur);
                        const void* next_id = instances[cur].reg_next_weak.owner_identity();
                        if (!next_id) { break; }
                        auto nit = revived_map.find(static_cast<const class_instance*>(next_id));
                        if (nit == revived_map.end()) { break; }
                        cur = nit->second;
                    }
                    chains.push_back(std::move(chain));
                }
                // Fallback for any disconnected cycle/fragment
                for (size_t idx : indices) {
                    if (chained.insert(idx).second) {
                        chains.push_back({idx});
                    }
                }

                auto live_anchor = [&](const weaker_ptr<script_value::object_holder>& w) -> class_instance* {
                    if (auto locked = w.lock(); locked && locked->is_instance()) {
                        class_instance* ci = locked->unchecked_instance();
                        if (ci && ci->is_registered() && ci->get_class_definition() == cls) { return ci; }
                    }
                    return nullptr;
                };

                auto find_prev_anchor = [&](size_t head_idx) -> class_instance* {
                    std::unordered_set<const void*> seen;
                    const instance_snapshot* cur = &instances[head_idx];
                    while (cur) {
                        if (class_instance* a = live_anchor(cur->reg_prev_weak)) { return a; }
                        const void* pid = cur->reg_prev_weak.owner_identity();
                        if (!pid || !seen.insert(pid).second) { break; }
                        auto it = instance_index.find(static_cast<const class_instance*>(pid));
                        if (it == instance_index.end()) { break; }
                        cur = &instances[it->second];
                    }
                    return nullptr;
                };

                auto find_next_anchor = [&](size_t tail_idx) -> class_instance* {
                    std::unordered_set<const void*> seen;
                    const instance_snapshot* cur = &instances[tail_idx];
                    while (cur) {
                        if (class_instance* a = live_anchor(cur->reg_next_weak)) { return a; }
                        const void* nid = cur->reg_next_weak.owner_identity();
                        if (!nid || !seen.insert(nid).second) { break; }
                        auto it = instance_index.find(static_cast<const class_instance*>(nid));
                        if (it == instance_index.end()) { break; }
                        cur = &instances[it->second];
                    }
                    return nullptr;
                };

                std::vector<bool> placed(chains.size(), false);
                bool progress = true;
                while (progress) {
                    progress = false;
                    for (size_t ci = 0; ci < chains.size(); ++ci) {
                        if (placed[ci]) { continue; }
                        const auto& chain = chains[ci];
                        if (class_instance* prev = find_prev_anchor(chain.front())) {
                            class_instance* cursor = prev;
                            for (size_t idx : chain) {
                                cls->register_live_instance_after(cursor, instances[idx].raw_ptr);
                                cursor = instances[idx].raw_ptr;
                            }
                            placed[ci] = true;
                            progress = true;
                        } else if (class_instance* next = find_next_anchor(chain.back())) {
                            class_instance* cursor = next;
                            for (size_t k = chain.size(); k-- > 0;) {
                                cls->register_live_instance_before(cursor, instances[chain[k]].raw_ptr);
                                cursor = instances[chain[k]].raw_ptr;
                            }
                            placed[ci] = true;
                            progress = true;
                        }
                    }
                }

                // Any remaining chains had no surviving checkpoint neighbour at all: place at head
                // in oldest-first birth order (ahead of any in-scope-born instances at the tail).
                std::vector<size_t> unplaced;
                for (size_t ci = 0; ci < chains.size(); ++ci) {
                    if (!placed[ci]) { unplaced.push_back(ci); }
                }
                std::stable_sort(unplaced.begin(), unplaced.end(), [&](size_t a, size_t b) {
                    return instances[chains[a].front()].birth_order < instances[chains[b].front()].birth_order;
                });
                class_instance* head_cursor = nullptr;
                for (size_t ci : unplaced) {
                    for (size_t idx : chains[ci]) {
                        cls->register_live_instance_after(head_cursor, instances[idx].raw_ptr);
                        head_cursor = instances[idx].raw_ptr;
                    }
                }
            }
        };
        for (const auto& [applied_ptr, saved_applied] : saved_static_local_applied) {
            if (applied_ptr) { *applied_ptr = saved_applied; }
        }

        relink_revived_instances();

        // Phase 1: Restore arrays (with Item C view invalidation!)
        for (auto& snap : arrays) {
            script_array* arr = snap.raw_ptr;
            if (!arr) { continue; }
            try {
                if (snap.was_inline) {
                    if (!arr->inline_) {
                        if (arr->live_elem_refs) { arr->release_element_views(); }
                        if (arr->kind_ == script_array::kind_t::hetero) {
                            for (auto& v : arr->values_) { displaced.push_back(std::move(v)); }
                        } else if (arr->kind_ == script_array::kind_t::obj) {
                            for (auto& s : arr->objs_) { displaced_objs.push_back(std::move(s)); }
                        }
                        arr->clear();
                        if (arr->kind_ != script_array::kind_t::obj) { arr->switch_lane(script_array::kind_t::obj); }
                        if (snap.elem_cls) { arr->make_inline(snap.elem_cls, snap.elem_tag); }
                    }
                    if (arr->inline_) {
                        const size_t cur_count = arr->class_record_->count;
                        if (cur_count > snap.inline_count) {
                            if (arr->live_elem_refs) { arr->views_removed_from(snap.inline_count); }
                            arr->inline_truncate(snap.inline_count);
                        } else if (cur_count < snap.inline_count) {
                            arr->inline_grow(snap.inline_count);
                            while (arr->values_.size() < snap.values.size()) {
                                arr->values_.emplace_back(script_value::make_invalid(eng));
                            }
                            arr->class_record_->count = snap.inline_count;
                        }
                        for (size_t i = 0; i < snap.values.size() && i < arr->values_.size(); ++i) {
                            displaced.push_back(std::move(arr->values_[i]));
                            arr->values_[i] = materialize_value(snap.values[i], eng, pins);
                        }
                        arr->inline_rebase_views();
                    }
                } else {
                    const size_t old_size = arr->size();
                    if (arr->inline_) {
                        if (arr->live_elem_refs) { arr->release_element_views(); }
                        arr->demote_inline();
                    }
                    if (arr->kind_ != snap.kind) {
                        if (arr->live_elem_refs) { arr->release_element_views(); }
                        arr->switch_lane(snap.kind);
                    }
                    size_t new_size = 0;
                    switch (snap.kind) {
                        case script_array::kind_t::hetero: new_size = snap.values.size(); break;
                        case script_array::kind_t::i64: new_size = snap.ints.size(); break;
                        case script_array::kind_t::f64: new_size = snap.floats.size(); break;
                        case script_array::kind_t::str: new_size = snap.strs.size(); break;
                        case script_array::kind_t::obj: new_size = snap.objs.size(); break;
                        default: new_size = snap.bytes.size() / (script_array::vec_stride(snap.kind) ? script_array::vec_stride(snap.kind) * 4 : 1); break;
                    }
                    if (arr->live_elem_refs && new_size < old_size) {
                        arr->views_removed_from(new_size);
                    }
                    switch (snap.kind) {
                        case script_array::kind_t::hetero: {
                            std::vector<script_value> old_vals;
                            old_vals.swap(arr->values_);
                            arr->values_.reserve(snap.values.size());
                            for (const auto& sv : snap.values) {
                                arr->values_.push_back(materialize_value(sv, eng, pins));
                            }
                            for (auto& ov : old_vals) { displaced.push_back(std::move(ov)); }
                            break;
                        }
                        case script_array::kind_t::i64: arr->ints_ = snap.ints; break;
                        case script_array::kind_t::f64: arr->floats_ = snap.floats; break;
                        case script_array::kind_t::str: arr->strs_ = snap.strs; break;
                        case script_array::kind_t::obj: {
                            std::vector<obj_slot> old_objs;
                            old_objs.swap(arr->objs_);
                            arr->objs_.reserve(snap.objs.size());
                            for (const auto& ss : snap.objs) {
                                obj_slot dst;
                                dst.tag = ss.tag;
                                if (ss.is_weak) {
                                    if (auto locked = ss.weak_holder.lock()) {
                                        dst.handle = std::move(locked);
                                    } else if (ss.is_coroutine) {
                                        auto it = coroutine_index.find(ss.raw_coroutine);
                                        if (it != coroutine_index.end()) {
                                            dst.handle = ensure_coroutine_alive(coroutines[it->second], eng, pins);
                                        }
                                    } else if (ss.is_scope) {
                                        if (script_value spent = spent_scope(ss.tag.get(), eng); spent.raw_storage_index() == script_value::TYPEID_OBJECT) {
                                            dst.handle = spent.unchecked_get_object_holder();
                                        }
                                    } else {
                                        if (const void* raw_h = ss.weak_holder.owner_identity()) {
                                            auto it = instance_index.find(static_cast<const class_instance*>(raw_h));
                                            if (it != instance_index.end()) {
                                                dst.handle = ensure_instance_alive(instances[it->second], eng, pins);
                                            }
                                        }
                                    }
                                } else {
                                    dst.handle = ss.strong_holder;
                                }
                                arr->objs_.push_back(std::move(dst));
                            }
                            for (auto& oo : old_objs) { displaced_objs.push_back(std::move(oo)); }
                            break;
                        }
                        default: arr->bytes_ = snap.bytes; break;
                    }
                }
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore array: ") + e.what());
            } catch (...) {
                record_hook_error("restore array: unknown exception");
            }
        }

        // Phase 2: Restore instances in place (BEFORE maps so every class key has all its
        // fields and nested values back before any operator< / hash() / operator== runs!)
        for (size_t snap_idx = 0; snap_idx < instances.size(); ++snap_idx) {
            auto& snap = instances[snap_idx];
            strong_ptr<script_value::object_holder> live = ensure_instance_alive(snap, eng, pins);
            class_instance* inst = (live && live->is_instance()) ? live->unchecked_instance() : nullptr;
            if (!inst) { continue; }
            try {
                class_definition* cur_cls = inst->get_class_definition();
                const auto object_of = [](const script_value* native) { return native ? native->peek_object_holder() : nullptr; };
                const bool other_object = snap.cls && snap.cls->is_script_class() && object_of(inst->native()) != object_of(snap.native ? &*snap.native : nullptr);
                if (other_object) {
                    if (auto taken = inst->take_native()) { displaced.push_back(std::move(*taken)); }
                }
                if (cur_cls != snap.cls) {
                    if (cur_cls) { cur_cls->unregister_instance(inst); }
                    if (inst->extras_) {
                        for (auto& [rid, rcell] : inst->extras_->retired_cells) {
                            if (rcell) { displaced.push_back(std::move(*rcell)); }
                        }
                        inst->extras_->retired_cells.clear();
                    }
                    inst->set_class_definition(snap.cls);
                    if (snap.was_registered && snap.cls) {
                        pins.revived_reg_indices.push_back(snap_idx);
                    }
                } else {
                    inst->set_class_definition(snap.cls);
                }
                if (other_object && snap.native) { inst->set_native(*snap.native); }
                inst->restore_sandbox_flags(snap.script_layer_retired, snap.seeded_from_plan,
                                            snap.destructor_armed, snap.late_destructor, snap.constructed_levels);
                if (!inst->flat_fields_.implicit() && inst->flat_fields_.size() != snap.flat_size) {
                    if (inst->flat_fields_.size() > snap.flat_size) {
                        for (size_t s = snap.flat_size; s < inst->flat_fields_.size(); ++s) {
                            if (script_value* fv = inst->flat_fields_.cell(s)) {
                                displaced.push_back(std::move(*fv));
                            }
                        }
                    }
                    inst->flat_fields_.resize(snap.flat_size);
                }
                for (const auto& [slot, sv] : snap.fields) {
                    if (slot < inst->flat_fields_.size()) {
                        script_value val = materialize_value(sv, eng, pins);
                        if (inst->flat_fields_.implicit()) {
                            displaced.push_back(std::move(*inst->flat_fields_.cell(slot)));
                            *inst->flat_fields_.cell(slot) = std::move(val);
                        } else if (auto& fc = inst->flat_fields_[slot]) {
                            displaced.push_back(std::move(*fc));
                            *fc = std::move(val);
                        } else {
                            fc = inst->make_cell(std::move(val));
                        }
                    }
                }
                if (snap.rule && inst->native()) {
                    if (const auto object = class_instance::extract_cpp_object_impl(*inst->native())) {
                        if (snap.state) { snap.rule->restore(object.get(), snap.state.get()); }
                        for (size_t i = 0; i < snap.cells.size(); ++i) {
                            script_value* cell = snap.rule->cell(object.get(), i);
                            script_value val = materialize_value(snap.cells[i], eng, pins);
                            displaced.push_back(std::move(*cell));
                            *cell = std::move(val);
                        }
                    }
                }
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore instance: ") + e.what());
            } catch (...) {
                record_hook_error("restore instance: unknown exception");
            }
        }

        // Phase 3: Restore utf8, vec, ref cells, and closures
        for (auto& snap : utf8s) {
            if (snap.node) {
                try {
                    snap.node->bytes = snap.bytes;
                    snap.node->changed();
                } catch (const std::exception& e) {
                    record_hook_error(std::string("restore utf8: ") + e.what());
                } catch (...) {
                    record_hook_error("restore utf8: unknown exception");
                }
            }
        }
        for (auto& snap : vecs) {
            if (snap.node) { std::memcpy(snap.node->words, snap.words, sizeof(snap.words)); }
        }
        for (auto& snap : ref_cells) {
            auto live = ensure_ref_cell_alive(snap, eng, pins);
            if (live && live->has_cell) {
                try {
                    displaced.push_back(std::move(*live->cell()));
                    *live->cell() = materialize_value(snap.value, eng, pins);
                } catch (const std::exception& e) {
                    record_hook_error(std::string("restore ref cell: ") + e.what());
                } catch (...) {
                    record_hook_error("restore ref cell: unknown exception");
                }
            }
        }
        for (auto& snap : closures) {
            auto fn_sp = snap.weak_fn.lock();
            if (!fn_sp) { continue; }
            try {
                if (snap.captures_this) {
                    displaced.push_back(std::move(fn_sp->captured_this));
                    fn_sp->captured_this = materialize_value(snap.captured_this, eng, pins);
                }
                if (snap.has_converted_captures && fn_sp->converted()) {
                    auto& dst = fn_sp->captures_storage;
                    for (size_t i = 0; i < dst.size(); ++i) { displaced.push_back(std::move(dst.at(i))); }
                    dst.clear();
                    for (const auto& sv : snap.capture_cells) {
                        dst.push_back(materialize_value(sv, eng, pins));
                    }
                }
                if (auto env = snap.weak_closure_env.lock()) {
                    const size_t n = (std::min)(snap.closure_env_ids.size(), snap.closure_env_cells.size());
                    for (size_t i = 0; i < n; ++i) {
                        if (script_value* cell = env->get_own_value_ptr(snap.closure_env_ids[i])) {
                            displaced.push_back(std::move(*cell));
                            *cell = materialize_value(snap.closure_env_cells[i], eng, pins);
                        }
                    }
                }
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore closure: ") + e.what());
            } catch (...) {
                record_hook_error("restore closure: unknown exception");
            }
        }

        // Phase 4: Restore root cells & class static fields in deterministic order
        for (const auto& entry : saved_cells) {
            if (!entry.cell) { continue; }
            try {
                displaced.push_back(std::move(*entry.cell));
                *entry.cell = materialize_value(entry.value, eng, pins);
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore root: ") + e.what());
            } catch (...) {
                record_hook_error("restore root: unknown exception");
            }
        }
        for (const auto& entry : saved_statics) {
            if (!entry.cls) { continue; }
            try {
                if (entry.existed) {
                    auto it = entry.cls->static_field_values_.find(entry.field_id);
                    if (it != entry.cls->static_field_values_.end()) {
                        displaced.push_back(std::move(it->second));
                        it->second = materialize_value(entry.value, eng, pins);
                    } else {
                        entry.cls->static_field_values_.emplace(entry.field_id, materialize_value(entry.value, eng, pins));
                    }
                } else {
                    auto it = entry.cls->static_field_values_.find(entry.field_id);
                    if (it != entry.cls->static_field_values_.end()) {
                        displaced.push_back(std::move(it->second));
                        entry.cls->static_field_values_.erase(it);
                    }
                }
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore static: ") + e.what());
            } catch (...) {
                record_hook_error("restore static: unknown exception");
            }
        }

        // Phase 5: Restore maps (AFTER instances, arrays, utf8, vecs, closures, and roots so
        // every key — including resurrected keys and nested class/map fields — has full fields
        // before operator< / hash() / operator== runs! Untouched maps are never cleared/rebuilt.)
        auto restore_one_map = [&](map_snapshot& snap) {
            script_map* m = snap.raw_ptr;
            if (!m || m->enum_values()) { return; }
            try {
                const bool was_resurrected = resurrected_maps.count(m) != 0;
                bool unchanged = !was_resurrected && (m->size() == snap.entries.size());
                if (unchanged) {
                    size_t idx = 0;
                    for (auto it = m->begin(); it != m->end(); ++it, ++idx) {
                        if (!snap_value_same_slot(it->first, snap.entries[idx].first) ||
                            !snap_value_same_slot(it->second, snap.entries[idx].second)) {
                            unchanged = false;
                            break;
                        }
                    }
                }
                if (unchanged) {
                    m->mark_enum_values(snap.enum_values);
                    return;
                }

                // Materialize ALL restored keys & values BEFORE mutating `m` so surviving keys
                // remain pinned with refcount >= 2 across clear()/erase()!
                std::vector<std::pair<script_value, script_value>> restored;
                restored.reserve(snap.entries.size());
                for (const auto& [sk, sv] : snap.entries) {
                    restored.emplace_back(materialize_value(sk, eng, pins),
                                          materialize_value(sv, eng, pins));
                }

                if (m->live_entry_refs == 0) {
                    for (auto it = m->begin(); it != m->end(); ++it) {
                        displaced.push_back(it->first);
                        displaced.push_back(std::move(it->second));
                    }
                    m->clear();
                    m->reserve(restored.size());
                    for (auto& [rk, rv] : restored) {
                        m->emplace(std::move(rk), std::move(rv));
                    }
                } else {
                    script_map keep_keys;
                    keep_keys.reserve(restored.size());
                    for (const auto& [rk, rv] : restored) {
                        keep_keys.emplace(rk, script_value::make_null(eng));
                    }
                    std::vector<script_value> to_erase;
                    for (auto it = m->begin(); it != m->end(); ++it) {
                        if (keep_keys.find(it->first) == keep_keys.end()) {
                            to_erase.push_back(it->first);
                            displaced.push_back(it->first);
                            displaced.push_back(std::move(it->second));
                        }
                    }
                    for (const auto& k : to_erase) {
                        script_value::remove_map_views(*m, &k);
                        m->erase(k);
                    }
                    for (auto& [rk, rv] : restored) {
                        auto it = m->find(rk);
                        if (it != m->end()) {
                            displaced.push_back(std::move(it->second));
                            it->second = std::move(rv);
                        } else {
                            m->emplace(std::move(rk), std::move(rv));
                        }
                    }
                }
                m->mark_enum_values(snap.enum_values);
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore map: ") + e.what());
            } catch (...) {
                record_hook_error("restore map: unknown exception");
            }
        };
        // Phase 5a: Restore scalar/string-keyed maps before coroutines and compound-keyed maps
        for (auto& snap : maps) {
            if (!map_has_compound_key(snap)) { restore_one_map(snap); }
        }

        // Phase 6: Restore coroutines (AFTER arrays/maps/instances/closures/roots so range-for
        // maps and local slots point at their already-restored containers and instances!)
        execution_backend* backend = detail::engine_access::get_execution_backend(*eng);
        for (auto& snap : coroutines) {
            if (snap.was_running) { continue; }
            std::shared_ptr<coroutine_handle> co = snap.weak_handle.lock();
            bool resurrected = false;
            if (!co) {
                auto it = pins.revived_coroutines.find(snap.raw_ptr);
                if (it == pins.revived_coroutines.end() || !it->second) { continue; }
                co = std::static_pointer_cast<coroutine_handle>(it->second->host_object());
                resurrected = true;
            }
            if (!co || co->get_status() == coroutine_handle::status::running) { continue; }
            try {
                script_value recv = materialize_value(snap.receiver, eng, pins);
                if (resurrected) {
                    std::shared_ptr<environment> cenv;
                    if (snap.closure_is_method) {
                        auto* syms = eng->get_symbolizer();
                        auto parent = resolve_parent_env(snap.closure_env_parent, snap.closure_env_parent_raw, eng, pins);
                        cenv = detail::method_coroutine_scope(std::move(parent), syms, syms->get_this_id(),
                                                              recv, snap.closure_static_cls, snap.closure_access_ctx);
                    } else if (snap.closure_is_static_method) {
                        auto parent = resolve_parent_env(snap.closure_env_parent, snap.closure_env_parent_raw, eng, pins);
                        cenv = std::make_shared<environment>(std::move(parent), eng->get_symbolizer(), snap.closure_static_cls);
                        cenv->bind_engine(eng);
                    } else if (auto existing = snap.weak_closure_env.lock()) {
                        cenv = std::move(existing);
                    } else if (snap.closure_env_raw) {
                        auto eit = pins.revived_envs.find(snap.closure_env_raw);
                        if (eit != pins.revived_envs.end()) {
                            cenv = eit->second;
                        } else {
                            auto parent = resolve_parent_env(snap.closure_env_parent, snap.closure_env_parent_raw, eng, pins);
                            cenv = std::make_shared<environment>(std::move(parent), eng->get_symbolizer());
                            cenv->bind_engine(eng);
                            for (uint64_t nid : snap.closure_env_ids) {
                                cenv->define(nid, script_value::make_null(eng));
                            }
                            pins.revived_envs.emplace(snap.closure_env_raw, cenv);
                        }
                        snap.weak_closure_env = cenv;
                    } else {
                        cenv = resolve_parent_env(snap.closure_env_parent, snap.closure_env_parent_raw, eng, pins);
                    }
                    co->set_sandbox_origin(snap.function, std::move(cenv), std::move(recv));
                } else {
                    co->set_receiver(std::move(recv));
                }

                if (!snap.closure_env_ids.empty()) {
                    if (auto env = snap.weak_closure_env.lock()) {
                        const size_t n = (std::min)(snap.closure_env_ids.size(), snap.closure_env_cells.size());
                        for (size_t i = 0; i < n; ++i) {
                            if (script_value* cell = env->get_own_value_ptr(snap.closure_env_ids[i])) {
                                displaced.push_back(std::move(*cell));
                                *cell = materialize_value(snap.closure_env_cells[i], eng, pins);
                            }
                        }
                    }
                }

                script_value rval = materialize_value(snap.result_value, eng, pins);
                if (snap.status == coroutine_handle::status::suspended && snap.has_frame && backend && snap.sites) {
                    // the paused frame may be the only holder of its locals: take them from the snapshot before dropping it
                    detail::coroutine_frame frame;
                    frame.slots.reserve(snap.frame_slots.size());
                    for (const auto& sv : snap.frame_slots) {
                        frame.slots.push_back(materialize_value(sv, eng, pins));
                    }
                    frame.loops.reserve(snap.frame_loops.size());
                    for (const auto& ls : snap.frame_loops) {
                        detail::coroutine_loop_state loop;
                        loop.range = materialize_value(ls.range, eng, pins);
                        loop.at = ls.at;
                        loop.key = materialize_value(ls.key, eng, pins);
                        frame.loops.push_back(std::move(loop));
                    }
                    frame.subjects.reserve(snap.frame_subjects.size());
                    for (const auto& sv : snap.frame_subjects) {
                        frame.subjects.push_back(materialize_value(sv, eng, pins));
                    }
                    co->set_backend_state(nullptr);
                    co->set_sandbox_fields(coroutine_handle::status::created, std::move(rval), {}, UINT32_MAX, nullptr);
                    (void)backend->pause_coroutine_at(*co, *snap.sites, snap.site_index, std::move(frame));
                } else {
                    std::vector<script_value> init_args;
                    init_args.reserve(snap.initial_args.size());
                    for (const auto& sv : snap.initial_args) {
                        init_args.push_back(materialize_value(sv, eng, pins));
                    }
                    co->set_backend_state(nullptr);
                    co->set_sandbox_fields(snap.status, std::move(rval), std::move(init_args), UINT32_MAX, nullptr);
                }
            } catch (const std::exception& e) {
                record_hook_error(std::string("restore coroutine: ") + e.what());
            } catch (...) {
                record_hook_error("restore coroutine: unknown exception");
            }
        }

        // Phase 5b: Restore compound-keyed maps LAST (after all non-compound maps, instances,
        // arrays, closures, roots, and coroutines are fully restored, in case a key's operator< /
        // hash() / operator== reads any other object or container in the program).
        for (auto& snap : maps) {
            if (map_has_compound_key(snap)) { restore_one_map(snap); }
        }

        for (const auto& [applied_ptr, saved_applied] : saved_static_local_applied) {
            if (applied_ptr) { *applied_ptr = saved_applied; }
        }

        relink_revived_instances();

        // Phase 7: Disconnect/reconnect host signal receivers AFTER closures and instances are
        // resurrected and restored (still inside destructor suppression).
        run_signal_undos(eng, pins);

        // Pin revived instances that need on_rollback_create() after restore completes
        for (class_instance* ci : pins.revived_create_hooks) {
            if (ci) {
                revived_for_create.push_back(detail::strong_from_object<class_instance>(ci));
            }
        }
    }

    // Rollback hook chain invoker (derived->base for destroy, base->derived for create/update)
    static void collect_hook_levels(const class_definition* cls, std::vector<const class_definition*>& out,
                                    std::unordered_set<const class_definition*>& seen) {
        if (!cls || !seen.insert(cls).second) { return; }
        if (auto cpp_base = cls->cpp_base_class()) {
            collect_hook_levels(cpp_base.get(), out, seen);
        }
        for (const auto& p : cls->get_parent_classes()) {
            if (p) { collect_hook_levels(p.get(), out, seen); }
        }
        out.push_back(cls);
    }

    static void invoke_rollback_hook_chain(engine* eng, const strong_ptr<class_instance>& inst,
                                           uint64_t hook_id, bool derived_first,
                                           const script_value* prev_arg, sandbox_frame& frame) noexcept {
        if (!eng || !inst) { return; }
        class_definition* cls = inst->get_class_definition();
        if (!cls) { return; }

        std::vector<const class_definition*> levels;
        std::unordered_set<const class_definition*> seen;
        collect_hook_levels(cls, levels, seen);
        if (derived_first) {
            std::reverse(levels.begin(), levels.end());
        }

        for (const class_definition* level : levels) {
            if (!level) { continue; }
            const script_value* method = level->own_method_ptr(hook_id);
            if (!method || !method->is_function()) { continue; }

            const bool wants_prev = prev_arg != nullptr && level->own_method_has_arity(hook_id, 1);
            const bool wants_zero = level->own_method_has_arity(hook_id, 0);
            if (prev_arg != nullptr && !wants_prev && !wants_zero) { continue; }

            try {
                detail::engine_access::run_pin pin(eng);
                std::vector<script_value> args;
                args.reserve(wants_prev ? 2 : 1);
                args.push_back(script_value::make_class_object(*cls, inst, eng));
                if (wants_prev) {
                    args.push_back(*prev_arg);
                }
                struct hook_call_ctx {
                    engine* eng;
                    class_instance* inst;
                    const class_definition* level;
                    const script_value* method;
                    const std::vector<script_value>* args;
                    std::string ran_error;
                };
                hook_call_ctx ctx{eng, inst.get(), level, method, &args, {}};
                auto call_fn = [](void* raw) {
                    auto& c = *static_cast<hook_call_ctx*>(raw);
                    auto invoke = [&]() { return c.method->as_function()(*c.args); };
                    if (c.level->is_script_class() && c.inst) {
                        detail::dispatch_level_scope scope(*c.inst, const_cast<class_definition*>(c.level), class_instance::cdtor_phase::none);
                        auto ran = invoke();
                        if (!ran) { c.ran_error = format_error(ran, *detail::engine_access::get_symbolizer(*c.eng)); }
                    } else {
                        auto ran = invoke();
                        if (!ran) { c.ran_error = format_error(ran, *detail::engine_access::get_symbolizer(*c.eng)); }
                    }
                };
                std::string inner_error;
                if (execution_backend* backend = detail::engine_access::get_execution_backend(*eng)) {
                    backend->run_isolated_hook(call_fn, &ctx, inner_error);
                } else {
                    call_fn(&ctx);
                }
                if (!inner_error.empty()) {
                    frame.record_hook_error(inner_error);
                } else if (!ctx.ran_error.empty()) {
                    frame.record_hook_error(ctx.ran_error);
                }
            } catch (const std::exception& e) {
                frame.record_hook_error(e.what());
            } catch (...) {
                frame.record_hook_error("unknown error in rollback hook");
            }
        }
    }
};

struct bool_flag_guard {
    bool& flag;
    bool prev;
    explicit bool_flag_guard(bool& f) noexcept : flag(f), prev(f) { flag = true; }
    ~bool_flag_guard() { flag = prev; }
    bool_flag_guard(const bool_flag_guard&) = delete;
    bool_flag_guard& operator=(const bool_flag_guard&) = delete;
};

struct state_box {
    park_registry park_reg; // declared before stack so frames unwatch before park_reg destroys
    std::vector<std::shared_ptr<sandbox_frame>> stack;
    coroutine_sites_cache_map coroutine_sites_cache;
    std::mutex held_owners_mutex;
    std::unordered_map<held_value*, uint64_t> held_owners;
    std::unordered_map<coroutine_handle*, uint64_t> coroutine_owners;
    std::unordered_map<detail::run_record*, uint64_t> run_owners;
    // the births of what a rollback un-created while an older scope that holds them stays open: that scope's rollback leaves them
    // alone. A birth is never reused, and the open scopes' watermarks rise along the stack, so a birth no longer above the oldest
    // open scope's watermark is no scope's to un-create
    std::set<uint64_t> uncreated_births;
    size_t uncreated_births_checked_at = 64;
    uint64_t next_id = 1;
    uint64_t active_sandbox_id = 0;
    bool rolling_back = false;
    bool suppress_script_destructors = false;
    engine* owner = nullptr;

    std::vector<detail::run_record*> take_runs_for(uint64_t id) noexcept {
        std::vector<detail::run_record*> out;
        for (auto it = run_owners.begin(); it != run_owners.end();) {
            if (it->second == id) {
                out.push_back(it->first);
                it = run_owners.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }

    std::vector<coroutine_handle*> take_coroutines_for(uint64_t id) noexcept {
        std::vector<coroutine_handle*> out;
        for (auto it = coroutine_owners.begin(); it != coroutine_owners.end();) {
            if (it->second == id) {
                if (it->first && it->first->get_status() != coroutine_handle::status::running) {
                    out.push_back(it->first);
                }
                it = coroutine_owners.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }

    // The last scope's close drops every held value's note: one destroyed outside every scope does not take its own back (~held_value)
    void forget_unreachable() noexcept {
        if (stack.empty()) {
            uncreated_births.clear();
            std::scoped_lock lock(held_owners_mutex);
            held_owners.clear();
            return;
        }
        uncreated_births.erase(uncreated_births.begin(), uncreated_births.upper_bound(stack.front()->birth_watermark));
    }

    // the owner of a held value a throw carries through host code: no frame takes it, and a rollback keeps what it holds
    static constexpr uint64_t k_thrown_carrier = UINT64_MAX;

    void add_thrown_carriers(std::vector<const script_value*>& out) {
        std::scoped_lock lock(held_owners_mutex);
        for (const auto& [held, owner] : held_owners) {
            if (owner == k_thrown_carrier && held) { out.push_back(held); }
        }
    }

    std::vector<held_value*> take_held_for(uint64_t id) noexcept {
        std::vector<held_value*> out;
        std::scoped_lock lock(held_owners_mutex);
        for (auto it = held_owners.begin(); it != held_owners.end();) {
            if (it->second == id) {
                out.push_back(it->first);
                it = held_owners.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }

    void reparent_owners(uint64_t old_id, uint64_t new_id) noexcept {
        for (auto it = run_owners.begin(); it != run_owners.end();) {
            if (it->second == old_id) {
                if (new_id == 0) { it = run_owners.erase(it); } else { it->second = new_id; ++it; }
            } else {
                ++it;
            }
        }
        for (auto it = coroutine_owners.begin(); it != coroutine_owners.end();) {
            if (it->second == old_id) {
                if (new_id == 0) { it = coroutine_owners.erase(it); } else { it->second = new_id; ++it; }
            } else {
                ++it;
            }
        }
        {
            std::scoped_lock lock(held_owners_mutex);
            for (auto it = held_owners.begin(); it != held_owners.end();) {
                if (it->second == old_id) {
                    if (new_id == 0) { it = held_owners.erase(it); } else { it->second = new_id; ++it; }
                } else {
                    ++it;
                }
            }
        }
    }

    ~state_box() {
        if (owner) {
            auto& lim = detail::engine_access::execution_limits(*owner);
            for (const auto& f : stack) {
                if (f) {
                    f->unwatch_all();
                    if (f->charged_bytes) {
                        lim.memory_used -= (std::min)(lim.memory_used, f->charged_bytes);
                        f->charged_bytes = 0;
                    }
                }
            }
        }
        stack.clear();
    }
};

inline state_box* peek_state(const engine* eng) noexcept {
    if (!eng) { return nullptr; }
    auto& slot = sandbox_frame::state_slot(eng);
    return slot ? static_cast<state_box*>(slot.get()) : nullptr;
}

inline state_box& get_state(const engine* eng) {
    auto& slot = sandbox_frame::state_slot(eng);
    if (!slot) {
        auto box = std::make_shared<state_box>();
        box->owner = const_cast<engine*>(eng);
        slot = std::move(box);
    }
    return *static_cast<state_box*>(slot.get());
}

} // namespace sandbox_detail

namespace detail {
void sandbox_park_dealloc_array(control_block_base* cb) noexcept {
    auto* b = static_cast<homed_block<script_array>*>(static_cast<control_block<script_array>*>(cb));
    if (engine* eng = engine_of_homed_block(b->home)) {
        if (auto* state = sandbox_detail::peek_state(eng)) {
            state->park_reg.on_park_dealloc(cb);
        }
    }
}
void sandbox_park_dealloc_map(control_block_base* cb) noexcept {
    auto* b = static_cast<homed_block<script_map>*>(static_cast<control_block<script_map>*>(cb));
    if (engine* eng = engine_of_homed_block(b->home)) {
        if (auto* state = sandbox_detail::peek_state(eng)) {
            state->park_reg.on_park_dealloc(cb);
        }
    }
}
void sandbox_park_dealloc_fn(control_block_base* cb) noexcept {
    auto* b = static_cast<homed_block<script_function_node>*>(static_cast<control_block<script_function_node>*>(cb));
    if (engine* eng = engine_of_homed_block(b->home)) {
        if (auto* state = sandbox_detail::peek_state(eng)) {
            state->park_reg.on_park_dealloc(cb);
        }
    }
}
} // namespace detail

// ============================================================================
// snapshot_scope methods
// ============================================================================

void snapshot_scope::rollback() noexcept {
    engine* eng = std::exchange(engine_, nullptr);
    const uint64_t id = std::exchange(id_, 0);
    auto life = std::move(engine_lifetime_);
    if (eng && !life.expired()) {
        eng->sandbox_rollback(id);
    }
}

void snapshot_scope::discard() noexcept {
    engine* eng = std::exchange(engine_, nullptr);
    const uint64_t id = std::exchange(id_, 0);
    auto life = std::move(engine_lifetime_);
    if (eng && !life.expired()) {
        eng->sandbox_release(id);
    }
}

snapshot_status snapshot_scope::status() const noexcept {
    if (!state_) { return snapshot_status::rolled_back; }
    auto st = static_cast<snapshot_status>(state_->status);
    if (st == snapshot_status::active) {
        if (!engine_ || engine_lifetime_.expired()) { return snapshot_status::rolled_back; }
        if (engine_->is_script_executing() && engine_->sandbox_frame_program_changed(id_)) {
            return snapshot_status::expired_program_changed;
        }
    }
    return st;
}

bool snapshot_scope::active() const noexcept {
    return status() == snapshot_status::active;
}

size_t snapshot_scope::hook_error_count() const noexcept {
    return state_ ? state_->hook_errors : 0;
}

std::string snapshot_scope::last_hook_error() const {
    return state_ ? state_->last_hook_error : std::string{};
}

// ============================================================================
// engine::sandbox(), rollback(), release(), sandbox_execute()
// ============================================================================

bool engine::rolling_back() const noexcept {
    const auto* state = sandbox_detail::peek_state(this);
    return state && state->rolling_back;
}

bool engine::suppress_script_destructors() const noexcept {
    const auto* state = sandbox_detail::peek_state(this);
    return state && state->suppress_script_destructors;
}

void engine::sandbox_note_held_created(held_value* held) noexcept {
    if (!held) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state || state->active_sandbox_id == 0 || state->rolling_back) { return; }
    try {
        std::scoped_lock lock(state->held_owners_mutex);
        state->held_owners[held] = state->active_sandbox_id;
    } catch (...) {}
}

void engine::sandbox_note_held_copied(const held_value* from, held_value* to) noexcept {
    if (!to) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state) { return; }
    try {
        std::scoped_lock lock(state->held_owners_mutex);
        auto it = from ? state->held_owners.find(const_cast<held_value*>(from)) : state->held_owners.end();
        if (it != state->held_owners.end()) {
            state->held_owners[to] = it->second;
        } else {
            state->held_owners.erase(to);
        }
    } catch (...) {}
}

void engine::sandbox_note_held_moved(held_value* from, held_value* to) noexcept {
    if (!to) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state) { return; }
    try {
        std::scoped_lock lock(state->held_owners_mutex);
        auto it = from ? state->held_owners.find(from) : state->held_owners.end();
        if (it != state->held_owners.end()) {
            const uint64_t sid = it->second;
            state->held_owners.erase(it);
            state->held_owners[to] = sid;
        } else {
            state->held_owners.erase(to);
        }
    } catch (...) {}
}

void engine::sandbox_note_held_destroyed(held_value* held) noexcept {
    if (!held) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state) { return; }
    std::scoped_lock lock(state->held_owners_mutex);
    state->held_owners.erase(held);
}

void detail::note_thrown_through_host(held_value& a_carrier) noexcept {
    engine* eng = a_carrier.get_engine();
    auto* state = eng ? sandbox_detail::peek_state(eng) : nullptr;
    if (!state || state->active_sandbox_id == 0) { return; }
    try {
        std::scoped_lock lock(state->held_owners_mutex);
        state->held_owners[&a_carrier] = sandbox_detail::state_box::k_thrown_carrier;
    } catch (...) {}
}

void engine::sandbox_note_coroutine_created(coroutine_handle* c) noexcept {
    if (!c) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state || state->active_sandbox_id == 0) { return; }
    try { state->coroutine_owners[c] = state->active_sandbox_id; } catch (...) {}
}

void engine::sandbox_note_coroutine_destroyed(coroutine_handle* c) noexcept {
    if (!c) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state) { return; }
    state->coroutine_owners.erase(c);
}

void engine::sandbox_note_run_created(detail::run_record* run) noexcept {
    if (!run) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state || state->active_sandbox_id == 0) { return; }
    try { state->run_owners[run] = state->active_sandbox_id; } catch (...) {}
}

void engine::sandbox_note_run_destroyed(detail::run_record* run) noexcept {
    if (!run) { return; }
    auto* state = sandbox_detail::peek_state(this);
    if (!state) { return; }
    state->run_owners.erase(run);
}

snapshot_scope engine::snapshot() {
    if (parallel_region_active_) {
        throw runtime_error("snapshot() cannot be called inside a parallel region");
    }
    if (rolling_back()) {
        throw runtime_error("Cannot open, discard, or roll back a snapshot inside a rollback hook");
    }

    // Meter snapshot work against the active execution/step budget (never free time!)
    detail::work_meter meter(this);
    if (meter.spend(detail::k_work_grain)) { meter.throw_spent(); }

    auto& state = sandbox_detail::get_state(this);
    state.park_reg.flush_pending_charges(this);
    auto frame = std::make_shared<sandbox_detail::sandbox_frame>();
    frame->park_reg = &state.park_reg;
    frame->coroutine_owners = &state.coroutine_owners;
    frame->id = state.next_id++;
    frame->scope_state = std::make_shared<detail::sandbox_scope_state>();
    frame->scope_state->status = static_cast<uint8_t>(snapshot_status::active);
    auto [hrm, hrr] = sandbox_hot_reload_marks();
    frame->hot_reload_field_migrations = hrm;
    frame->hot_reload_reports_size = hrr;
    frame->program_scope_births_size = sandbox_program_scope_births_size();
    frame->baseline = sandbox_capture_baseline(frame->baseline_cache_hit);

    detail::sandbox_root_lists roots = sandbox_collect_roots();
    frame->saved_static_local_applied = std::move(roots.static_local_applied);
    std::vector<const script_value*> work;
    std::deque<script_value> transient_roots;
    size_t snapshot_bytes = sizeof(sandbox_detail::sandbox_frame);

    // O(1) birth watermark for on_rollback_destroy() (8 bytes, zero per-instance work at open!)
    frame->birth_watermark = destructor_instance_births_;

    frame->saved_cells.reserve(roots.root_cells.size());
    for (script_value* cell : roots.root_cells) {
        if (!cell) { continue; }
        frame->saved_cells.push_back({cell, frame->capture_value(*cell, this, work, snapshot_bytes)});
    }
    frame->saved_statics.reserve(roots.static_roots.size());
    for (const auto& sr : roots.static_roots) {
        if (!sr.cell) { continue; }
        frame->saved_statics.push_back({sr.cls, sr.field_id, true, frame->capture_value(*sr.cell, this, work, snapshot_bytes)});
    }
    for (script_value* cell : roots.held_roots) {
        if (!cell) { continue; }
        // Host-held value root: graph-walk only (never store raw pointer to C++ held_value!)
        transient_roots.push_back(*cell);
        work.push_back(&transient_roots.back());
    }
    frame->drain_work(this, work, transient_roots, state.coroutine_sites_cache, meter, snapshot_bytes);

    // Charge retained checkpoint bytes to memory_cap (refunded on rollback/release/teardown)
    auto& limits = execution_limits();
    if (limits.memory_armed()) {
        const size_t charge = detail::rounded_charge(snapshot_bytes);
        if (!limits.memory_admits(charge)) {
            frame->unwatch_all();
            detail::throw_memory_cap(limits);
        }
        limits.memory_used += charge;
        frame->charged_bytes = charge;
    }

    state.stack.push_back(frame);
    sandbox_depth_ = static_cast<uint32_t>(state.stack.size());
    state.active_sandbox_id = frame->id;
    return snapshot_scope(this, frame->id, lifetime_, frame->scope_state);
}

void engine::sandbox_register_signal_undo(detail::sandbox_signal_undo undo) {
    if (!undo.undo || sandbox_depth_ == 0) { return; }
    auto& state = sandbox_detail::get_state(this);
    if (state.stack.empty()) { return; }
    state.stack.back()->signal_undos.push_back(std::move(undo));
}

bool engine::sandbox_extract_weak_signal_fn(const script_value& cb, detail::sandbox_signal_undo& undo) noexcept {
    if (!sandbox_detail::sandbox_frame::is_weak_trackable_closure(cb)) { return false; }
    auto node = sandbox_detail::sandbox_frame::get_function_node(cb);
    if (!node) { return false; }
    undo.replaced_fn_node = node.get();
    undo.replaced_fn_stamp = cb.stamp();
    return true;
}

bool engine::sandbox_frame_program_changed(uint64_t id) const noexcept {
    if (sandbox_depth_ == 0 || id == 0) { return false; }
    auto& slot = sandbox_state_slot();
    if (!slot) { return false; }
    const auto& state = *static_cast<const sandbox_detail::state_box*>(slot.get());
    for (size_t i = state.stack.size(); i-- > 0;) {
        if (state.stack[i]->id == id) {
            return sandbox_structural_mask(state.stack[i]->baseline) != 0;
        }
    }
    return false;
}

void engine::sandbox_rollback(uint64_t id) noexcept {
    if (sandbox_depth_ == 0 || id == 0) { return; }
    auto& slot = sandbox_state_slot();
    if (!slot) { return; }
    auto& state = *static_cast<sandbox_detail::state_box*>(slot.get());
    if (state.rolling_back) { return; }
    size_t target_idx = state.stack.size();
    for (size_t i = state.stack.size(); i-- > 0;) {
        if (state.stack[i]->id == id) { target_idx = i; break; }
    }
    if (target_idx == state.stack.size()) { return; }

    state.park_reg.flush_pending_charges(this);

    const bool script_running = is_script_executing();
    auto& limits = execution_limits();

    // Item D: if script frames are currently live and the program changed structurally since
    // target_idx opened, expire target_idx and every newer scope without deleting live code!
    if (script_running && sandbox_structural_mask(state.stack[target_idx]->baseline) != 0) {
        const uint64_t surviving_parent = target_idx > 0 ? state.stack[target_idx - 1]->id : 0;
        while (state.stack.size() > target_idx) {
            auto frame = std::move(state.stack.back());
            state.stack.pop_back();
            frame->set_status(snapshot_status::expired_program_changed);
            frame->unwatch_all();
            if (frame->charged_bytes) {
                limits.memory_used -= (std::min)(limits.memory_used, frame->charged_bytes);
                frame->charged_bytes = 0;
            }
            frame->signal_undos.clear();
            state.reparent_owners(frame->id, surviving_parent);
        }
        sandbox_depth_ = static_cast<uint32_t>(state.stack.size());
        state.active_sandbox_id = state.stack.empty() ? 0 : state.stack.back()->id;
        state.forget_unreachable();
        return;
    }

    sandbox_detail::bool_flag_guard rb_guard(state.rolling_back);

    auto retire_owned_for = [&](uint64_t frame_id, sandbox_detail::sandbox_frame* err_frame) noexcept {
        std::string run_err;
        cancel_sandbox_run_list(state.take_runs_for(frame_id), &run_err);
        if (!run_err.empty() && err_frame) { err_frame->record_hook_error(std::move(run_err)); }
        const auto doomed_cos = state.take_coroutines_for(frame_id);
        for (coroutine_handle* c : doomed_cos) {
            unregister_coroutine(c);
            c->retire();
        }
        sandbox_invalidate_held_list(state.take_held_for(frame_id));
    };

    // Pop any inner scopes strictly above target_idx first (retiring their runs/coroutines/held_values
    // and merging their signal undos onto the target frame in chronological order so signal
    // reconnection runs once after the target checkpoint's closures are resurrected).
    std::vector<std::vector<detail::sandbox_signal_undo>> popped_signal_undos;
    while (state.stack.size() > target_idx + 1) {
        auto inner = std::move(state.stack.back());
        state.stack.pop_back();
        inner->set_status(snapshot_status::rolled_back);
        if (inner->charged_bytes) {
            limits.memory_used -= (std::min)(limits.memory_used, inner->charged_bytes);
            inner->charged_bytes = 0;
        }
        if (!inner->signal_undos.empty()) {
            popped_signal_undos.push_back(std::move(inner->signal_undos));
            inner->signal_undos.clear();
        }
        {
            sandbox_detail::suppress_dtors_guard suppress(state.suppress_script_destructors, this);
            retire_owned_for(inner->id, state.stack[target_idx].get());
        }
        inner->unwatch_all();
    }

    auto frame = std::move(state.stack.back());
    state.stack.pop_back();
    for (size_t i = popped_signal_undos.size(); i-- > 0;) {
        for (auto& u : popped_signal_undos[i]) {
            frame->signal_undos.push_back(std::move(u));
        }
    }
    popped_signal_undos.clear();
    sandbox_depth_ = static_cast<uint32_t>(state.stack.size());
    state.active_sandbox_id = state.stack.empty() ? 0 : state.stack.back()->id;
    frame->set_status(snapshot_status::rolled_back);

    // Never run script rollback hooks during a terminal budget-error unwind (only C++ host dtors run).
    const bool run_hooks = !limits.terminal_error;

    // ------------------------------------------------------------------------
    // Hook Step 1: un-create what the scope made, BEFORE restore: on_rollback_destroy() where the class declares it, newest-created
    // first, derived -> base, and ~T() disarmed
    // ------------------------------------------------------------------------
    if (run_hooks) {
        try {
            const auto uncreatable = sandbox_uncreatable_classes();
            if (!uncreatable.empty()) {
                {
                    const auto destroy_id = get_symbolizer()->find("on_rollback_destroy");
                    struct destroy_candidate {
                        uint64_t birth = 0;
                        strong_ptr<class_instance> inst;
                    };
                    // a throw leaving the scope (unwinding in script, or riding through host code) takes what it holds with it:
                    // those objects are not un-created
                    std::vector<const script_value*> thrown_values;
                    if (const execution_backend* backend = detail::engine_access::get_execution_backend(*this)) {
                        if (const script_value* value = backend->unwinding_value()) { thrown_values.push_back(value); }
                    }
                    state.add_thrown_carriers(thrown_values);
                    const std::unordered_set<const class_instance*> thrown =
                        sandbox_detail::sandbox_frame::reachable_instances(std::move(thrown_values), false, frame.get());
                    std::vector<destroy_candidate> doomed;
                    for (class_definition* cls : uncreatable) {
                        for (class_instance* cur = cls->registry_tail(); cur; cur = cur->registry_prev()) {
                            const uint64_t b = cur->birth_order();
                            if (b <= frame->birth_watermark) { break; }
                            if (thrown.count(cur) || state.uncreated_births.count(b)) { continue; }
                            doomed.push_back({b, detail::strong_from_object<class_instance>(cur)});
                        }
                    }
                    std::stable_sort(doomed.begin(), doomed.end(),
                        [](const destroy_candidate& a, const destroy_candidate& b) { return a.birth > b.birth; });
                    for (const auto& d : doomed) {
                        const class_definition* cls = d.inst->get_class_definition();
                        if (destroy_id && cls && (cls->rollback_hook_mask() & class_definition::k_rollback_destroy_hook)) {
                            sandbox_detail::sandbox_frame::invoke_rollback_hook_chain(this, d.inst, *destroy_id, true, nullptr, *frame);
                        }
                        // Disarm ~T() once on_rollback_destroy() has run so a live local holding this
                        // un-created object never runs both on_rollback_destroy() and ~T()!
                        d.inst->disarm_destructor();
                        if (!state.stack.empty() && d.birth > state.stack.front()->birth_watermark) { state.uncreated_births.insert(d.birth); }
                    }
                    // a recorded object that died since is no scope's to un-create: once the records outgrow what the last walk kept
                    // and walked, walk again, so each record costs O(1) and the records stay a share of what still lives
                    if (!state.stack.empty() && state.uncreated_births.size() > state.uncreated_births_checked_at) {
                        std::set<uint64_t> alive;
                        size_t walked = 0;
                        for (class_definition* cls : uncreatable) {
                            for (class_instance* cur = cls->registry_tail(); cur; cur = cur->registry_prev(), ++walked) {
                                const uint64_t b = cur->birth_order();
                                if (b <= state.stack.front()->birth_watermark) { break; }
                                if (state.uncreated_births.count(b)) { alive.insert(b); }
                            }
                        }
                        state.uncreated_births.swap(alive);
                        state.uncreated_births_checked_at =
                            state.uncreated_births.size() + std::max<size_t>({64, state.uncreated_births.size(), walked});
                    }
                }
            }
        } catch (const std::exception& e) {
            frame->record_hook_error(std::string("rollback destroy hook: ") + e.what());
        } catch (...) {
            frame->record_hook_error("rollback destroy hook: unknown exception");
        }
    }

    // ------------------------------------------------------------------------
    // Hook Step 2: Capture pre-rollback `prev` snapshots ONLY for surviving instances whose class
    // declares 1-arg on_rollback_update(prev), queue surviving instances declaring update, and
    // detect native-backed instances dropped in-scope (pinned strongly by snapshot) for create.
    // ------------------------------------------------------------------------
    struct update_candidate {
        uint64_t birth = 0;
        strong_ptr<class_instance> inst;
        bool has_prev = false;
        script_value prev{std::monostate{}, nullptr};
    };
    std::vector<update_candidate> survivors_for_update;
    std::vector<strong_ptr<class_instance>> revived_native_for_create;
    if (run_hooks) {
        try {
            // Only scan live roots if the snapshot contains any strong (native-backed) instance with create/update hooks
            bool need_native_live_scan = false;
            for (const auto& snap : frame->instances) {
                if (!snap.is_weak && snap.cls &&
                    (snap.cls->rollback_hook_mask() &
                     (class_definition::k_rollback_create_hook |
                      class_definition::k_rollback_update0_hook |
                      class_definition::k_rollback_update1_hook)) != 0) {
                    need_native_live_scan = true;
                    break;
                }
            }
            std::unordered_set<const class_instance*> live_native_set;
            if (need_native_live_scan) {
                live_native_set = sandbox_detail::sandbox_frame::collect_live_native_instances(sandbox_collect_roots());
            }

            std::unordered_map<const void*, bool> diff_memo;
            for (const auto& snap : frame->instances) {
                if (!snap.cls) { continue; }
                const uint8_t mask = snap.cls->rollback_hook_mask();
                strong_ptr<script_value::object_holder> live =
                    snap.is_weak ? snap.weak_holder.lock() : snap.strong_holder;
                if (!live || !live->is_instance()) { continue; }
                class_instance* ci = live->unchecked_instance();
                if (!ci) { continue; }

                // Native-backed instance dropped from live roots in-scope: will be restored by rollback -> on_rollback_create
                if (!snap.is_weak && need_native_live_scan && !live_native_set.count(ci)) {
                    if (mask & class_definition::k_rollback_create_hook) {
                        revived_native_for_create.push_back(detail::strong_from_object<class_instance>(ci));
                    }
                    continue;
                }

                if ((mask & (class_definition::k_rollback_update0_hook | class_definition::k_rollback_update1_hook)) == 0) {
                    continue;
                }
                // Pure C++ host classes hold their fields in native C++ memory (no script flat_fields_),
                // so surviving pure C++ objects with on_rollback_update always fire to reconcile host state.
                const bool is_pure_cpp = !snap.cls->is_script_class();
                if (!is_pure_cpp && !frame->instance_differs(ci, snap, diff_memo)) { continue; }
                update_candidate uc;
                uc.birth = snap.birth_order;
                uc.inst = detail::strong_from_object<class_instance>(ci);
                if (mask & class_definition::k_rollback_update1_hook) {
                    if (!is_pure_cpp) {
                        uc.has_prev = true;
                        uc.prev = sandbox_detail::sandbox_frame::build_detached_prev_instance(ci, this);
                    } else if ((mask & class_definition::k_rollback_update0_hook) == 0 && snap.cls->has_copy_function()) {
                        if (auto cpp_obj = ci->get_cpp_object()) {
                            auto copied = snap.cls->copy_object(cpp_obj.get());
                            auto prev_inst = detail::make_native_instance(*snap.cls, snap.cls->get_name(), std::move(copied), this);
                            uc.has_prev = true;
                            uc.prev = script_value::make_class_object(*snap.cls, std::move(prev_inst), this);
                        }
                    }
                }
                survivors_for_update.push_back(std::move(uc));
            }
        } catch (const std::exception& e) {
            frame->record_hook_error(std::string("rollback update diff: ") + e.what());
        } catch (...) {
            frame->record_hook_error("rollback update diff: unknown exception");
        }
    }

    // Refund retained checkpoint charge
    if (frame->charged_bytes) {
        limits.memory_used -= (std::min)(limits.memory_used, frame->charged_bytes);
        frame->charged_bytes = 0;
    }

    // ------------------------------------------------------------------------
    // Step 3: State Restore (E1: suppress script ~T() during run/coroutine/held retirement,
    // restore, signal reconnection, and displaced disposal)
    // Depth 0 restores structural changes FIRST so class layouts match before any resurrection!
    // ------------------------------------------------------------------------
    std::vector<script_value> displaced;
    std::vector<obj_slot> displaced_objs;
    std::vector<strong_ptr<class_instance>> revived_for_create = std::move(revived_native_for_create);
    {
        sandbox_detail::suppress_dtors_guard suppress(state.suppress_script_destructors, this);
        // Cancel suspended runs, retire non-running coroutines, invalidate held_values created in scope
        retire_owned_for(frame->id, frame.get());
        if (!script_running && sandbox_structural_mask(frame->baseline) != 0) {
            std::string struct_err;
            sandbox_restore_structural(frame->baseline, &struct_err);
            if (!struct_err.empty()) { frame->record_hook_error(std::move(struct_err)); }
        }
        frame->restore_mutations(this, displaced, displaced_objs, revived_for_create);
        for (const uint64_t b : frame->revived_births) { state.uncreated_births.erase(b); }
        sandbox_restore_program_scope_births(frame->program_scope_births_size);
        sandbox_prune_layers(frame->baseline);

        // Dispose displaced objects in reverse order (script ~T() suppressed; C++ destructors run with rolling_back() == true!)
        while (!displaced_objs.empty()) { displaced_objs.pop_back(); }
        while (!displaced.empty()) { displaced.pop_back(); }
    }

    // Unwatch all containers/closures now that parked shells have been resurrected or released
    frame->unwatch_all();
    sandbox_restore_hot_reload_marks(frame->hot_reload_field_migrations, frame->hot_reload_reports_size);

    // ------------------------------------------------------------------------
    // Hook Step 4: on_rollback_create() AFTER restore, oldest-first, base -> derived (writes persist!)
    // ------------------------------------------------------------------------
    if (run_hooks && !revived_for_create.empty() && !limits.terminal_error) {
        try {
            if (auto create_id = get_symbolizer()->find("on_rollback_create")) {
                std::stable_sort(revived_for_create.begin(), revived_for_create.end(),
                    [](const strong_ptr<class_instance>& a, const strong_ptr<class_instance>& b) {
                        return a->birth_order() < b->birth_order();
                    });
                for (const auto& inst : revived_for_create) {
                    sandbox_detail::sandbox_frame::invoke_rollback_hook_chain(this, inst, *create_id, false, nullptr, *frame);
                }
            }
        } catch (const std::exception& e) {
            frame->record_hook_error(std::string("rollback create hook: ") + e.what());
        } catch (...) {
            frame->record_hook_error("rollback create hook: unknown exception");
        }
    }

    // ------------------------------------------------------------------------
    // Hook Step 5: on_rollback_update() AFTER create, oldest-first, base -> derived (writes persist!)
    // ------------------------------------------------------------------------
    if (run_hooks && !survivors_for_update.empty() && !limits.terminal_error) {
        try {
            if (auto update_id = get_symbolizer()->find("on_rollback_update")) {
                std::stable_sort(survivors_for_update.begin(), survivors_for_update.end(),
                    [](const update_candidate& a, const update_candidate& b) { return a.birth < b.birth; });
                for (const auto& uc : survivors_for_update) {
                    const script_value* parg = uc.has_prev ? &uc.prev : nullptr;
                    sandbox_detail::sandbox_frame::invoke_rollback_hook_chain(this, uc.inst, *update_id, false, parg, *frame);
                }
            }
        } catch (const std::exception& e) {
            frame->record_hook_error(std::string("rollback update hook: ") + e.what());
        } catch (...) {
            frame->record_hook_error("rollback update hook: unknown exception");
        }
    }

    // Dispose `prev` temporaries under destructor suppression so any shared_ptr to an un-created
    // object born in-scope never triggers a late ~T() after on_rollback_destroy() already ran!
    if (!survivors_for_update.empty()) {
        sandbox_detail::suppress_dtors_guard suppress(state.suppress_script_destructors, this);
        survivors_for_update.clear();
    }
    state.forget_unreachable();
}

void engine::sandbox_rollback_checked(uint64_t id) {
    if (parallel_region_active_) {
        throw runtime_error("snapshot_scope::rollback() cannot be called inside a parallel region");
    }
    if (rolling_back()) {
        throw runtime_error("Cannot open, discard, or roll back a snapshot inside a rollback hook");
    }
    detail::work_meter meter(this);
    if (meter.spend(detail::k_work_grain)) { meter.throw_spent(); }

    if (sandbox_depth_ == 0 || id == 0) { return; }
    if (auto& slot = sandbox_state_slot()) {
        const auto& state = *static_cast<const sandbox_detail::state_box*>(slot.get());
        for (size_t i = state.stack.size(); i-- > 0;) {
            if (state.stack[i]->id == id) {
                for (const auto& cs : state.stack[i]->coroutines) {
                    if (!cs.was_running) {
                        if (auto co = cs.weak_handle.lock(); co && co->get_status() == coroutine_handle::status::running) {
                            throw runtime_error("Cannot roll back a coroutine while it is running");
                        }
                    }
                }
                break;
            }
        }
    }
    const bool expired = is_script_executing() && sandbox_frame_program_changed(id);
    sandbox_rollback(id);
    if (expired) {
        throw runtime_error("Cannot rewind past a change to the program");
    }
}

void engine::sandbox_release(uint64_t id) noexcept {
    if (sandbox_depth_ == 0 || id == 0) { return; }
    auto& slot = sandbox_state_slot();
    if (!slot) { return; }
    auto& state = *static_cast<sandbox_detail::state_box*>(slot.get());
    if (state.rolling_back) { return; }
    size_t target_idx = state.stack.size();
    for (size_t i = state.stack.size(); i-- > 0;) {
        if (state.stack[i]->id == id) { target_idx = i; break; }
    }
    if (target_idx == state.stack.size()) { return; }

    state.park_reg.flush_pending_charges(this);

    const uint64_t parent_id = target_idx > 0 ? state.stack[target_idx - 1]->id : 0;
    auto frame = std::move(state.stack[target_idx]);
    frame->set_status(snapshot_status::discarded);

    state.stack.erase(state.stack.begin() + static_cast<std::ptrdiff_t>(target_idx));
    // Unwatch all containers/closures (frees any parked shells whose last watcher just released!)
    frame->unwatch_all();

    // Refund checkpoint memory charge
    auto& limits = execution_limits();
    if (frame->charged_bytes) {
        limits.memory_used -= (std::min)(limits.memory_used, frame->charged_bytes);
        frame->charged_bytes = 0;
    }

    // Reparent runs, coroutines, and held_values created inside this scope to parent (or 0 = permanent)
    state.reparent_owners(frame->id, parent_id);

    try {
        if (target_idx > 0 && !frame->signal_undos.empty()) {
            auto& parent = state.stack[target_idx - 1];
            parent->signal_undos.reserve(parent->signal_undos.size() + frame->signal_undos.size());
            for (auto& u : frame->signal_undos) { parent->signal_undos.push_back(std::move(u)); }
        }
    } catch (const std::exception& e) {
        frame->record_hook_error(std::string("discard signal undo: ") + e.what());
    } catch (...) {
        frame->record_hook_error("discard signal undo: unknown exception");
    }
    frame->signal_undos.clear();

    sandbox_depth_ = static_cast<uint32_t>(state.stack.size());
    state.active_sandbox_id = state.stack.empty() ? 0 : state.stack.back()->id;
    state.forget_unreachable();
}

held_value engine::snapshot_execute(const std::string& script_content) {
    auto scope = snapshot();
    std::shared_ptr<const void> baseline_pin;
    const std::unordered_set<std::string>* allowed_classes = nullptr;
    {
        auto& state = sandbox_detail::get_state(this);
        if (!state.stack.empty()) {
            baseline_pin = state.stack.back()->baseline;
            allowed_classes = sandbox_script_class_names(baseline_pin);
        }
    }

    script_value raw = execute_unheld(script_source(script_content));

    std::vector<class_instance*> deferred_instances;
    script_value copied = sandbox_detail::sandbox_frame::iterative_copy_value(
        raw, this, sandbox_detail::sandbox_frame::value_copy_opts{/*detached_prev=*/false, allowed_classes, &deferred_instances});
    raw = script_value::make_null(this);
    scope.rollback();
    for (class_instance* ci : deferred_instances) {
        if (!ci) { continue; }
        if (detail::control_block_base* cb = detail::cb_from_object(ci)) {
            if (uint64_t* b = detail::object_block::birth(cb)) {
                *b = ++destructor_instance_births_;
            }
        }
        if (class_definition* cls = ci->get_class_definition()) {
            cls->register_live_instance(ci);
        }
    }
    return hold(std::move(copied));
}

} // namespace jai
