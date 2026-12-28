#pragma once

#ifndef __JAISCRIPT_VM_VM_BACKEND_HPP__
#define __JAISCRIPT_VM_VM_BACKEND_HPP__

#include "chunk.hpp"
#include "reg_opcode.hpp"
#include "coverage.hpp"
#include "vm_compiler.hpp"
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/detail/value_text.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/host_time.hpp>
#include <jaiscript/detail/member_scope.hpp>
#include <jaiscript/detail/return_conv.hpp>
#include <jaiscript/detail/parallel_schedule.hpp>
#include <jaiscript/detail/null_member_diagnostic.hpp>
#include <jaiscript/detail/arity_diagnostic.hpp>
#include <jaiscript/detail/slot_site.hpp>
#include <jaiscript/detail/operator_ids.hpp>
#include <jaiscript/detail/alias_slot_marks.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <memory>
#include <deque>
#include <exception>
#include <new>
#include <optional>
#include <tuple>
#include <unordered_map>
#ifdef JAISCRIPT_REG_DEPTH_CHECK
#include <set>
#endif
#include <unordered_set>
#include <vector>

namespace jai {
    class script_class_definition;
    namespace detail { struct caller_frame_view; struct const_frame; struct namespace_store_target; struct aggregate_plan; struct construction_scope; struct ref_write_callee; }
    struct script_namespace_data;
}

namespace jai::vm {

    struct reg_inline_candidate;
    struct reg_inline_site;
    struct reg_place_arg;
    struct reg_call_runtime;
    struct reg_ctor_runtime;
    struct reg_inlined_new;
    struct reg_translation;
    struct reg_observation;
    enum class reg_form : uint8_t;

    // a T& parameter of a class type: the admission asks the referent's instance, never the stamp alone
    JAI_FORCEINLINE bool class_referent(const type_info* declared) noexcept {
        return declared && declared->base_type == script_value_type::jai_object_type && !declared->type_name.empty();
    }

    // whether the last place a T& row made over a caller's local (chunk::plan_table::place_word) is the one it makes over this local: the
    // same word, and where the parameter names a class, an object of the class it took then, unchanged since
    JAI_FORCEINLINE bool row_places(const chunk::plan_table& table, size_t k, const script_value& local) noexcept {
        if (local.header_word() != table.place_word[k]) { return false; }
        if (!class_referent(table.tag[k])) { return true; }
        const auto* const h = local.raw_storage_index() == script_value::TYPEID_OBJECT ? local.unchecked_object_handle().get() : nullptr;
        const class_definition* const cd = h && h->is_instance() ? h->unchecked_instance()->get_class_definition() : nullptr;
        return cd && cd == table.place_elem_cd[k] && cd->method_epoch() == table.place_elem_epoch[k];
    }

    // Whether the object a T& row named last through a handle (chunk::plan_table::place_elem_declared, the handle's type) answers for this one: a handle of
    // the same type to an object of the same class, unchanged since
    JAI_FORCEINLINE bool row_names_object(const chunk::plan_table& table, size_t k, const type_info* handle_type, const script_value::object_holder* object) noexcept {
        if (!handle_type || handle_type != table.place_elem_declared[k] || handle_type->base_type != script_value_type::jai_shared_ptr_type || !object || !object->is_instance()) { return false; }
        const class_definition* const cd = object->unchecked_instance()->get_class_definition();
        return cd && cd == table.place_elem_cd[k] && cd->method_epoch() == table.place_elem_epoch[k];
    }

    // whether only the argument keeps what its reference reads (an element of an array the call made): the argument's end runs what that holds, which is the
    // general bind's to run
    template <class Holder>
    bool made_for_argument(const Holder& holder) noexcept {
        return (holder.container && holder.container.use_count() == 1) || (holder.container_map && holder.container_map.use_count() == 1) ||
               (holder.owner_shared && holder.owner_shared.use_count() == 1);
    }

    // an operator's T& parameter that no call of it may name the operand's variable for: it is given the operand's value, or refuses it
    inline bool operand_by_value(const type_info* referent) noexcept { return !referent || referent->base_type != script_value_type::jai_object_type; }

    // What a frame opens beside the value stack (tries, loops, parked callees, constructions): whatever may run script may push onto these too, so an entry
    // is looked up again after it
#ifdef JAISCRIPT_STACK_MOVES
    template <class T>
    struct side_list : std::vector<T> {   // a testing build moves the list at every push of its first thousand
        using std::vector<T>::vector;
        template <class... Args>
        T& emplace_back(Args&&... args) {
            if (this->size() < 1024) { this->shrink_to_fit(); }
            return std::vector<T>::emplace_back(std::forward<Args>(args)...);
        }
        void push_back(T&& value) { emplace_back(std::move(value)); }
    };
#else
    template <class T>
    using side_list = std::vector<T>;
#endif

    class vm_backend final : public execution_backend {
    public:
		checked_result<bool> language_less(const script_value& a_left, const script_value& a_right) override;
		bool native_less_available() const override;
		checked_result<script_value> array_transform(uint64_t a_member, script_value& a_self, const std::vector<script_value>& a_args) override;
		checked_result<script_value> map_transform(uint64_t a_member, script_value& a_self, const std::vector<script_value>& a_args) override;
		checked_result<script_value> untyped_transform(bool a_map, uint64_t a_member, const type_info& a_declared, script_value& a_self, const std::vector<script_value>& a_args) override;

        vm_backend(string_symbolizer* symbolizer, std::shared_ptr<environment> global_env);
        // the ratchet's form.backend_layout (jaiscript --vm-layout): the run state lies behind the compiler, so a compile-time member moves it
        std::string layout_line() const;
        std::string leaf_exit_line() const;   // how often each kind of word a copied leaf holds was left to its callee (jaiscript --regvm-stats)
        cell_counters cells_counters() const override {
            cell_counters result = cells_counters_;
            result.element_places = live_elem_places_;
            return result;
        }
        ~vm_backend() override {
#ifdef JAISCRIPT_REG_DEPTH_CHECK
            reg_census_report();
#endif
            release_site_pins(); release_retained_decls(); profile_release();
        }
        // A call site pins the callee it cached (ABA): a recursive function's own body pins the function, function -> body
        // chunk -> site -> function; the backend drops every pin as it dies so the engine's functions die with the engine
        // kept: the code a suspended run stands in, whose sites keep their pins
        void release_site_pins(const std::unordered_set<const chunk*>* kept = nullptr) noexcept;
        // Hot reload's reclamation, at the end of an outermost execute or host entry: the cached chunks nothing outside the backend's own caches
        // holds any more (their bodies' declarations gone, no frame, fiber or run on them) are dropped. The site pins go first, so
        // code that only its own call sites kept alive (recursion, mutual calls) goes too. A suspended run
        // keeps the chunks its frames stand in and the overloads its method frames name (gather_parked_run_holds); the rest goes.
        void retire_unreachable_code();
        template <class Visit> void each_compiled_chunk(const Visit& visit) const;
        bool gather_parked_run_holds(std::unordered_set<const chunk*>& chunks, std::unordered_set<const function_decl*>& decls);
        void note_cache_insert() noexcept { ++cache_inserts_total_; ++cache_inserts_since_retire_; }
        // A method frame names its overload raw: the main backend keeps every declaration it entered alive until a retire point finds
        // only itself holding it (no frame can name it then); a worker, or a declaration another backend retains, pins it on the record
        std::vector<std::shared_ptr<function_decl>> retained_decls_;
        void release_retained_decls() noexcept {
            for (auto& decl : retained_decls_) { if (decl->vm_retainer == this) { decl->vm_retainer = nullptr; } }
            retained_decls_.clear();
        }

        script_value execute(const std::vector<declaration_ptr>& declarations) override;
        script_value execute(const std::vector<declaration_ptr>& declarations, std::shared_ptr<void>& compiled_slot) override;
        script_value execute_textual(const std::vector<declaration_ptr>& declarations, std::shared_ptr<void>& compiled_slot) override;
        void prepare_for_execution() override;
        checked_result<script_value> execute_callable(const script_callable& payload, const std::vector<script_value>& args) override {
            return execute_callable_from(payload, args, 0);
        }
        checked_result<script_value> execute_callable_from(const script_callable& payload, const std::vector<script_value>& args, size_t first) override;
        checked_result<script_value> execute_method_from(const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast,
                                                         const script_value& this_obj, const std::vector<script_value>& args, size_t first) override;
        struct unwind_park;
        struct switch_park;
        checked_result<script_value> call_back(builtin_callee& callee, const callback_arguments& args) override;
        checked_result<script_value> call_from_host(const script_callable& payload, script_value* args, size_t count) override;

        script_value get_variable(const std::string& name) const override;
        void push_external_call_scope() override;
        void begin_host_call() override;
        void end_host_entry() override { if (cache_inserts_since_retire_ >= 64) [[unlikely]] { retire_unreachable_code(); } }   // retire's own threshold is never below 64
        std::vector<script_value>* exchange_owned_arguments(std::vector<script_value>* args) override {
            auto* previous = owned_args_;
            owned_args_ = args;
            return previous;
        }
        void pop_external_call_scope() override;
        checked_result<script_value> host_reference_argument(const std::vector<script_value>& args, size_t index, size_t offset,
                                                             host_slot& slot, bool written) override;
        checked_result<script_value> host_argument_place(const std::vector<script_value>& args, size_t index, size_t offset, host_slot& slot);
        checked_result<void> host_write_guard(const std::vector<script_value>& args, size_t index, const script_value* bound) override;
        checked_result<void> host_slot_store(const host_slot& slot, script_value& value) override;
        checked_result<void> bind_table_operand(const script_value& taker, std::string_view name, script_value& operand) override;
        bool has_variable(const std::string& name) const override;

        void pop_scope();
        void define_variable(const std::string& name, const script_value& value) override;
        void push_instance_scope() override;
        void pop_instance_scope() override;

        void set_execution_budget(std::chrono::nanoseconds budget) override;
        void extend_execution_deadline(std::chrono::nanoseconds by) override { if (budget_active_) { execution_deadline_ += by; inside_until_ = 0; } }
        std::chrono::steady_clock::time_point execution_deadline() const override { return budget_active_ ? execution_deadline_ : std::chrono::steady_clock::time_point{}; }
        bool budget_spent_now() override;
        bool budget_overrun_at_return() override;
        void set_has_custom_binary_ops(bool value) override {
            if (value && !has_custom_binary_ops_) { forget_class_sites(); }   // a site that calls a class's operator asked for no registered one
            has_custom_binary_ops_ = value;
        }
        void set_operator_table(const detail::engine_operator_table* table) override { operator_table_ = table; }
        void set_class_lookup_callback(std::function<std::shared_ptr<class_definition>(const std::string&)> callback) override {
            class_lookup_ = std::move(callback);
        }
        void set_engine_reference(engine* engine_ref) override;

        // run_dispatch detects statement boundaries via chunk::stmt_nodes
        // and drives the SAME controller as the interpreter. The per-op path tests one
        // plain cached pointer (debug_hook_); transport state is pulled in only at the
        // debug sync points (sync_debug_hook).
        void set_debug_controller(debug::controller* controller) override {
            debug_controller_.store(controller, std::memory_order_release);
        }

        // Innermost live environment (debugger locals fallback / globals scope).
        std::shared_ptr<environment> get_current_environment() const override { return environment_; }

        std::vector<stack_frame> debug_frames() const override;
        // Named slot locals of a parked frame, reconstructed lazily from the chunk's
        // decl/load/store operands (no name table baked into release chunks).
        std::vector<std::pair<std::string, script_value>> get_frame_locals(size_t frame) const override;
        script_value* debug_local_storage(const std::string& name, size_t frame) override;
        class_definition* debug_frame_statics(size_t frame) override;
        void begin_debug_evaluation(std::chrono::nanoseconds budget) override;
        void end_debug_evaluation() override;
        void debug_settle_statement() override;
        void debug_settle_frames() override;
        void debug_own_aliases() override;
        void mint_element_places(const script_array* a_array) noexcept override;
        void mint_entry_places(const script_map& a_map) noexcept override;
        void note_minted_elem_place(size_t pos, bool of_container) noexcept override;
        void box_placed_local(script_value& slot) override;
        void parallel_region_starts() noexcept override;
        void collect_value_locals(const class_definition* a_class, std::vector<script_value>& a_out) override;
        std::string frame_where(const std::function<bool(const block_stmt*, const frame_parameters*)>& a_picks) override;
        void retyped(uint64_t a_id, uint8_t a_origin, const type_info* a_before, const type_info* a_after) override;
        void const_changed(uint64_t a_id) override;
        void callee_rebound(uint64_t a_id) override;
        void recompile_waiting();
        bool recompile_in_place(const vm_compiler::trusting_body& a_body, const std::shared_ptr<chunk>& a_code);
        int debug_depth() const override { return frames_.empty() ? 0 : static_cast<int>(call_records_top_) + current_call_depth_; }
        // Debug sync point (prepare_for_execution, every 1024 budget ticks, a sleep, an armed
        // session's pending change, park exit via the controller): mirrors
        // debug_controller_ into the plain per-op gate and hands a session-end a fresh budget
        // deadline. Twin of interpreter::sync_debug_hook.
        void sync_debug_hook() override;

        bool is_unwinding() const override { return is_unwinding_; }
        const script_value* unwinding_value() const noexcept override { return is_unwinding_ && active_exception_value_ ? &*active_exception_value_ : nullptr; }
        void drop_unwind() noexcept override { is_unwinding_ = trace_captured_ = false; current_exception_.reset(); active_exception_value_.reset(); }
        void request_explicit_conversion() noexcept override { explicit_conversion_requested_ = true; }
        bool take_explicit_conversion_request() noexcept override { const bool asked = explicit_conversion_requested_; explicit_conversion_requested_ = false; return asked; }
        const script_exception& get_current_exception() const override { return current_exception_.value(); }
        [[noreturn]] void throw_unwind_to_host() override;
        bool resume_throw_from_host(const std::exception& e) override;
        void run_isolated_hook(void (*fn)(void*), void* ctx, std::string& inner_error) override;

        // Host-boundary discriminator (same rule as resume_coroutine's host-level
        // detection): false only when no frames are live and depth is zero
        bool is_executing() const override { return current_call_depth_ != 0 || !frames_.empty(); }
        void invalidate_sandbox_caches() override;

        void park_nested_failure() override;
        std::vector<stack_frame> last_stack_trace() const override { return captured_trace_; }
        std::string format_stack_trace() const override;
        std::string current_source_file() const override;


        checked_result<script_value> resume_coroutine(coroutine_handle& handle) override;
        bool paused_coroutine_frame(coroutine_handle& a_handle, const std::vector<detail::coroutine_site>& a_sites, uint32_t& a_site,
                                    detail::coroutine_frame_view& a_frame) override;
        bool pause_coroutine_at(coroutine_handle& a_handle, const std::vector<detail::coroutine_site>& a_sites, uint32_t a_site,
                                detail::coroutine_frame&& a_frame) override;

        std::unique_ptr<backend_run_state> make_run_state() override;
        void swap_run_state(backend_run_state& state) noexcept override;
        void reset_run_state(backend_run_state& state) override;
        void adopt_run_trace(backend_run_state& state) override;

        std::string get_backend_name() const override { return "vm"; }
        checked_result<std::string> text_of(const script_value& v) override { return value_to_string_with_method(v.deref()); }

        // === Parallel worker setup (parallel_transform v0) ===
        // Points this instance at the region's statement, bound at the barrier: root
        // environment (parent = nullptr, the hard partition), a private env-epoch sink
        // (worker env churn never bumps the shared engine epoch), the worker's own
        // limits, and an armed budget clock. cached_global_env_ goes null so the SHARED
        // per-chunk env-lookup caches never engage (no epoch reads, no cache writes into
        // chunks); lookups memoize instead in this instance's worker-private tables
        // (worker_env_caches_) against worker_root_env_ - the root every capture is
        // defined into, the statement's own for its life, whose epoch survives calls
        // (per-region capture redefines update in place, no bump). Workers never call
        // prepare_for_execution, so nothing here is ever repointed at shared state.
        void configure_parallel_worker(std::shared_ptr<environment> root_env,
                                       string_symbolizer* env_epoch_sink,
                                       detail::execution_limits* worker_limits,
                                       std::chrono::nanoseconds budget) override {
            environment_ = std::move(root_env);
            cached_global_env_ = nullptr;
            worker_root_env_ = environment_.get();
            if (env_symbolizer_ != env_epoch_sink) { scope_env_pool_.clear(); }   // pooled envs minted under another sink carry it
            env_symbolizer_ = env_epoch_sink;
            limits_ = worker_limits;
            // Slot REUSE reset (worker contexts persist across regions): clear every
            // piece of residual execution state from a prior region's chunk.
            stack_.clear();
            frames_.clear();
            top_frame_mark_ = SIZE_MAX;
            call_records_top_ = 0;
            call_gate_ = 0;
            for (auto& r : call_records_) { r->f.this_inst = nullptr; }   // no layout move reaches a worker's records
            try_records_.clear();
            iter_states_.clear();
            pending_callees_.clear();
            current_call_depth_ = 0;
            is_unwinding_ = false;
            current_exception_.reset();
            active_exception_value_.reset();
            trace_captured_ = false;
            captured_trace_.clear();
            return_value_.reset();
            has_return_value_ = false;
            implicit_result_.reset();
            yielding_ = false;
            switch_to_ = nullptr;
            pending_site_ctx_ = {};
            external_site_stack_.clear();
            execution_budget_ = budget;
            parallel_worker_ = true;
            arm_execution_deadline();   // refresh_call_slow: the worker's bit
        }

        // True on worker-configured instances only: the script-class method dispatch
        // wall (methods aren't provisioned per worker - their shared body caches and
        // arbitrary env reach are unsafe off-thread) checks this. Never set on the engine's own backend.
        bool parallel_worker_ = false;
        // What every call head and frame push would otherwise ask one by one, set while it holds (refresh_call_slow): a worker or no cached
        // program environment, a debugger session, an armed memory limit, names with versions. A head or push tests the byte once and asks
        // the conditions themselves only under its bits
        static constexpr uint8_t k_slow_worker = 1, k_slow_debug = 2, k_slow_memory = 4, k_slow_shadow = 8;
        uint8_t call_slow_ = k_slow_worker;
        void refresh_call_slow() noexcept;
        void call_gates_changed() noexcept override { refresh_call_slow(); }
        void class_became_abstract(const class_definition& cls) override;
        void super_stamps_moved() override;
        void class_declared_again(const class_definition& level) override;
        checked_result<script_value> abstract_refusal(const class_definition& cls);
        size_t structural_equality_depth_ = 0;   // memberwise ==/<=> levels nested natively (detail/structural_equality.hpp)
        // parallel_for chunk loop: the worker's element cursor (a reference value owned by the
        // worker slot) that op_parallel_advance re-points and op_parallel_element pushes
        std::vector<script_value>* parallel_cursors_ = nullptr;   // parallel_worker_slot::cursors
        void set_parallel_cursors(std::vector<script_value>* cursors, detail::parallel_schedule_cursor* schedule = nullptr,
                                  const detail::parallel_counted_sequence* counted = nullptr) noexcept {
            parallel_cursors_ = cursors;
            parallel_schedule_ = schedule;
            parallel_counted_ = counted;
        }
        const detail::parallel_counted_sequence* parallel_counted_ = nullptr;   // the counted form's range (op_parallel_element's b)
        detail::parallel_schedule_cursor* parallel_schedule_ = nullptr;   // the worker's elements (set with the cursors)
        // Barrier-provisioned method pins for the active region (worker instances only)
        const detail::parallel_method_pin_table* parallel_method_pins_ = nullptr;
        // a pointer key hashed by a number its pointee carries (a chunk's serial, a declaration's place) rather than by its address, so a
        // map's buckets, and a lookup's walk, are the program's on every run; equality stays the pointer's
        template <class T> struct stable_key {
            const T* at = nullptr;
            uint64_t stable = 0;
            bool operator==(const stable_key& other) const noexcept { return at == other.at; }
        };
        struct stable_key_hash {
            template <class T> size_t operator()(const stable_key<T>& key) const noexcept { return static_cast<size_t>(key.stable); }
        };
        static stable_key<chunk> stable_key_of(const chunk* code) noexcept { return {code, code->serial}; }
        static stable_key<function_decl> stable_key_of(const function_decl* decl) noexcept;
        // Worker-private env-lookup cache (workers may not touch the SHARED
        // chunk::env_lookup_cache): same entries and validation as the main path but
        // stored per chunk in THIS instance, resolve target = worker_root_env_. The pin
        // keeps the chunk alive as long as the record, so the raw key can never be a
        // recycled address (a false identity hit would alias another chunk's ip space).
        // Made for each body the worker compiles (compile_body), and at a frame of a body
        // compiled elsewhere, where the owning shared_ptr is in hand.
        struct worker_chunk_env_cache {
            std::shared_ptr<void> pin;
            const chunk* code = nullptr;
            std::vector<env_lookup_cache_entry> entries;
            // The worker's own copy of each string constant, minted on first use (indexed
            // like chunk::constants; the pin keeps that table alive): a literal evaluated
            // in a region shares this node instead of allocating per evaluation, and the
            // main engine's node is never touched from the worker thread
            std::vector<script_value> string_constants;
            std::vector<chunk::member_ic_entry> member_ic;   // the worker's member IC rows for this chunk (chunk::member_ic's rule)
            // per call site: the callee the worker's probe last parked (call_site::ic_*'s rule), held by the row from region to region; a hit
            // parks it as the general probe would, pinned. Written by keep_worker_callee alone
            struct call_ic { const script_function* identity = nullptr; const script_defined_function* fn = nullptr; strong_ptr<script_function_node> pin; uint32_t argc = 0; bool native = false; };
            std::vector<call_ic> call_ics;
            // per method call site: the bound method's direct lane for the receiver class (call_site::nat_*'s rule)
            struct native_row { const class_definition* cd = nullptr; uint64_t stamp = 0; uint64_t shape = 0; bool field_free = false; detail::host_method_hit hit; };
            std::vector<native_row> native_rows;
            bool rows_sized = false;   // the per-site rows above hold a row for each of the chunk's sites
        };
        void size_worker_rows(worker_chunk_env_cache& rec);
        // the element's index in the vector, SIZE_MAX when it lies in another (a caller chunk's site)
        template <class T> JAI_FORCEINLINE static size_t index_within(const T& item, const std::vector<T>& items) noexcept {
            const uintptr_t at = reinterpret_cast<uintptr_t>(&item), base = reinterpret_cast<uintptr_t>(items.data());
            return at >= base && at < base + items.size() * sizeof(T) ? (at - base) / sizeof(T) : SIZE_MAX;
        }
        std::vector<std::unique_ptr<worker_chunk_env_cache>> worker_env_caches_;   // records never move: callers keep pointers
        std::unordered_map<stable_key<chunk>, worker_chunk_env_cache*, stable_key_hash> worker_env_index_;
        worker_chunk_env_cache* worker_env_mru_ = nullptr;
        // the records last found, by chunk serial: a caller and its callees alternate, which one MRU row misses every time
        static constexpr size_t k_worker_env_recent = 16;
        worker_chunk_env_cache* worker_env_recent_[k_worker_env_recent] = {};
        static size_t worker_env_recent_row(const chunk* code) noexcept { return code->serial & (k_worker_env_recent - 1); }
        JAI_FORCEINLINE worker_chunk_env_cache* worker_chunk_record(const chunk* code) {
            if (worker_env_mru_ && worker_env_mru_->code == code) { return worker_env_mru_; }
            if (worker_chunk_env_cache* recent = worker_env_recent_[worker_env_recent_row(code)]; recent && recent->code == code) { worker_env_mru_ = recent; return recent; }
            return worker_chunk_record_slow(code);
        }
        worker_chunk_env_cache* worker_chunk_record_slow(const chunk* code);
        // the checker's proofs serve reads: off on the vm-reference backend (its null cached_global_env_), on in a worker (whose
        // cached_global_env_ is null too)
        bool proofs_on() const { return cached_global_env_ || parallel_worker_; }
        // the member IC rows a site reads and fills: the chunk's own, on a worker only of a body it translated itself, which no other thread
        // runs; any other chunk's stand in the worker's record of it. null: no rows, the probe answers each read
        std::vector<chunk::member_ic_entry>* member_ic_rows(const chunk& code) {
            if (!parallel_worker_) { return cached_global_env_ ? &code.member_ic : nullptr; }
            if (rows_own(code)) { return &code.member_ic; }
            worker_chunk_env_cache* rec = worker_chunk_record(&code);
            return rec ? &rec->member_ic : nullptr;
        }
        static JAI_FORCEINLINE void ensure_member_ic_size(const chunk& code, std::vector<chunk::member_ic_entry>& rows, size_t need) {
            if (rows.size() < need) [[unlikely]] {
                rows.resize(need);
                if (&rows == &code.member_ic) { code.member_ic_ptr = rows.data(); }
            }
        }
        // A worker's own copies of the borrowed table cells it reads, keyed by (array node,
        // index) and validated against the live bytes on every hit (a recycled node address
        // or a rebuilt table can only refresh the copy, never return stale text): the row
        // builders read the same palette cells thousands of times per region, and each read
        // allocated a string. Bounded; cleared when it grows past the cap. Open addressing: a slot keeps its key once taken, and
        // a released copy leaves an empty text that the next read of the cell refills.
        struct worker_string_slot {
            uint64_t key = 0;
            script_value text{ std::monostate{}, nullptr };
            bool used = false;
            bool handed = false;   // handed out since the last chunk end: only such a copy can have been published
        };
        std::vector<worker_string_slot> worker_borrowed_strings_;   // a power of two slots, at most half of them used
        size_t worker_borrowed_used_ = 0;
        std::vector<uint32_t> worker_strings_handed_;   // the slots handed out since the last chunk end, each once
        void grow_worker_strings();
        struct ctor_dispatch_entry {
            std::optional<script_value> method;
            const script_method_dispatch* dispatch = nullptr;   // method's target (its body cache is mutable)
            const class_definition* cls = nullptr;
            const environment* env = nullptr;
            std::weak_ptr<const function_decl> decl;
            uint64_t chunk_unit = UINT64_MAX;    // the constructor chunk its body slot holds is current for this unit and class epoch
            uint64_t chunk_epoch = UINT64_MAX;
        };
        std::unordered_map<stable_key<function_decl>, ctor_dispatch_entry, stable_key_hash> ctor_dispatch_;   // a constructor's method-door dispatcher (its constructor chunk cached on it)
        struct static_twin {
            std::weak_ptr<class_definition> cls;
            std::weak_ptr<script_defined_function> function;
        };
        std::vector<static_twin> static_twins_;   // the plain functions static_free_twin made
        // the map's entries by declaration, direct-mapped in front of its lookup: a node never moves, and retire_unreachable_code empties
        // the rows when it erases one
        struct ctor_dispatch_row {
            const function_decl* key = nullptr;
            ctor_dispatch_entry* entry = nullptr;
        };
        static constexpr size_t k_ctor_dispatch_rows = 32;
        std::array<ctor_dispatch_row, k_ctor_dispatch_rows> ctor_dispatch_rows_{};
        // A constructor's chunk: its prologue (vm_compiler::constructor_prologue) ahead of its body, rebuilt when a class is (re)defined;
        // a replaced chunk stays alive for the frames still running it, and retire_unreachable_code frees one its class no longer declares
        struct ctor_chunk_entry {
            uint64_t unit = UINT64_MAX;
            uint64_t class_epoch = UINT64_MAX;
            std::shared_ptr<chunk> code;
            std::weak_ptr<const function_decl> decl;
            std::weak_ptr<const class_definition> level;
        };
        std::unordered_map<stable_key<function_decl>, ctor_chunk_entry, stable_key_hash> ctor_chunks_;
        std::vector<std::shared_ptr<chunk>> retired_chunks_;   // no entry takes them, a running or a parked frame may stand in one (retire_unreachable_code)
        std::vector<vm_compiler::trusting_body> trusting_chunks_;   // what a retype compiles again (retyped)
        std::vector<vm_compiler::trusting_body> recompiles_waiting_;   // chunks to compile again once no frame runs them (const_changed)
        std::vector<std::shared_ptr<chunk>> rebound_contents_;   // their code before: freed at the next execute that starts idle, past the raw epoch it moved
        void recompile_trusting(const vm_compiler::trusting_body& a_body, const std::shared_ptr<chunk>& a_code);
        void take_trusting_records();
        void settle_recompiled();
        std::vector<std::shared_ptr<chunk>> retyped_contents_;     // a chunk's code before a retype compiled it again: a raw table may still name it
        bool chunk_running(const chunk* a_code) const;
        chunk* constructor_chunk(const std::shared_ptr<script_class_definition>& level, const std::shared_ptr<function_decl>& ctor);
        std::shared_ptr<chunk> compile_constructor(const std::shared_ptr<script_class_definition>& level, const std::shared_ptr<function_decl>& ctor, bool initializers_apart = false);
        const ctor_dispatch_entry& constructor_dispatch(const std::shared_ptr<script_class_definition>& level, const std::shared_ptr<function_decl>& ctor,
                                                        const std::shared_ptr<environment>& definition_env);
        // One construction in flight (innermost last): its class, whose construction order the partial-destruction marks index, its
        // instance and definition environment, and whether code ran since create_instance seeded the defaults
        struct ctor_context {
            const class_definition* cls = nullptr;
            class_instance* instance = nullptr;
            std::shared_ptr<environment> definition_env;
            bool code_ran = false;
        };
        side_list<ctor_context> ctor_contexts_;
        // a constructor frame's exit: the dispatch level it set back (ctor_exit_dispatch), the construction it owns (ctor_exit_context)
        static constexpr uint8_t ctor_exit_dispatch = 1, ctor_exit_context = 2;
        // this worker's region runs on the engine's thread alone (one context, no pool thread): no other thread reads a node it shares, so a
        // string it takes from a borrowed table is the table's own node, as the serial loop shares it
        bool parallel_alone_ = false;
        script_value worker_borrowed_string(const script_value& borrow, const script_value& index, const script_string& source);
        script_value worker_owned_string(const script_array* node, uint64_t index, const script_string& source);   // the cache by node and index
        // A worker-minted string node can be published into the parent's output by the region
        // that minted it; from then on the main thread copies it, so the worker must hold no
        // handle to it in a later region (the counts are not atomic). Called at the end of the
        // worker's chunk, on the worker thread, before the join.
        // A node only this worker's cache still holds was never published (or its holders died in the region): it stays for the next
        // region, whose hits compare the live bytes again
        static bool worker_string_private(const script_value& v) noexcept {
            return v.raw_storage_index() == script_value::TYPEID_STRING && v.unchecked_string_handle().unique();
        }
        void parallel_region_alone(bool alone) noexcept { parallel_alone_ = alone; }
        void release_region_strings() noexcept {
            assert(live_elem_places_ == 0 && places_.minted_elem_stack.empty() && "a chunk ended, and a place still counts in the array of an element another thread may run next");
            for (uint32_t at : worker_strings_handed_) {
                worker_string_slot& slot = worker_borrowed_strings_[at];
                slot.handed = false;
                if (!worker_string_private(slot.text)) { slot.text = script_value(std::monostate{}, engine_); }
            }
            worker_strings_handed_.clear();
            for (auto& rec : worker_env_caches_) {
                for (script_value& own : rec->string_constants) {
                    if (own.raw_storage_index() == script_value::TYPEID_STRING && !worker_string_private(own)) { own = script_value(std::monostate{}, engine_); }
                }
            }
        }
        environment* worker_root_env_ = nullptr;   // the running statement's root env
        // ::name's scope: the program's; a parallel worker's is the root of its own chain, which holds its copies of the program's
        // names (KEEP BYTE-PARALLEL with interpreter::program_scope)
        environment* program_scope() const noexcept { return program_scope(environment_.get()); }
        environment* program_scope(environment* from) const noexcept {   // from: a scope of the code that names it
            return parallel_worker_ ? detail::chain_root(from) : engine_->get_global_environment().get();
        }

        // Compile a per-worker function copy's body on the MAIN thread at the region
        // barrier (compilation interns; workers must only ever hit) and pin the chunk on
        // the copy's own backend_body_cache.
        void precompile_parallel_function(const script_defined_function& fn) {
            if (!code_of(fn)) {   // else a caller's leaf asked for it first
                const vm_compiler::code_scope runs_in(compiler_, fn.closure_env.get());
                if (fn.decl && fn.decl->is_static && fn.access_class) {
                    body_chunk_of(fn);
                } else {
                    const vm_compiler::written_scope written(compiler_, fn.closure_env ? fn.closure_env->get_access_context() : nullptr);
                    fn.backend_body_cache = chunk_for_body(fn.name, fn.parameters(), fn.body, fn.local_count, fn.unit);
                }
                if (fn.access_class) { stamp_access_class(code_of(fn), fn.access_class); }
                plan_worker_function_entry(fn);
            }
            if (fn.decl && !fn.decl->shortens) {
                each_shorter_call(fn.parameters(), [&](size_t argc) { if (const auto* const form = entered_function(fn, argc)) { precompile_parallel_function(*form); } });
            }
        }
        // whether a worker runs its copy of the static as a plain function, as a program does (static_free_twin)
        bool static_needs_no_scope(class_definition& cls, const function_decl& decl) const { return static_free_of_scope(cls, decl, *symbolizer_, register_vm_) != 0; }
        // the counts of arguments a call that leaves parameters out may give: no lane makes what such a call enters (entered_declaration), so the barrier does
        template<class Enter>
        static void each_shorter_call(const std::vector<parameter>& parameters, const Enter& enter) {
            for (size_t argc = parameters.size(); argc > 0 && parameters[argc - 1].default_value; --argc) { enter(argc - 1); }
        }

        // Same barrier discipline for an admitted class method: warm THIS worker
        // backend's chunk cache so the region never compiles (compilation copies AST
        // literal strong_ptrs — main-thread-only traffic).
        // scope: where its bare names stand, null for class code's own
        void precompile_parallel_method(const std::shared_ptr<function_decl>& decl, const class_definition* member_class, const class_definition* receiver, environment* scope = nullptr);
        // and an admitted constructor's chunk (its prologue ahead of its body), which a worker would otherwise compile at its first
        // construction, so how many workers compile it hung on the schedule; the plan its calls enter by, and whether they need a frame
        void precompile_parallel_constructor(const std::shared_ptr<script_class_definition>& level, const std::shared_ptr<function_decl>& ctor,
                                             const std::shared_ptr<environment>& definition_env);
        // a worker's pinned method or operator at its region's barrier: the plan of each overload a call can enter, on the pin's dispatcher
        void plan_worker_method_entry(const detail::parallel_method_pin& pin);
        // a worker's copies of functions and methods were made again at the barrier: its sites let go of those they hold
        void forget_worker_callees();
        // A construction's expression a worker evaluates outside any body (a field initializer, an initializer list's argument),
        // compiled at the barrier and found by the expression alone (the unit it would run under is the caller's)
        void precompile_parallel_expression(const expression_ptr& expr);

        void set_parallel_method_pins(const detail::parallel_method_pin_table* pins) override {
            parallel_method_pins_ = pins;
        }

    private:
        struct frame {
            chunk* code = nullptr;
            std::shared_ptr<chunk> pin;
            size_t ip = 0;
            call_frame* locals = nullptr;
            std::shared_ptr<environment> entry_env;
            size_t stack_base = 0;
            unit_stamp unit{};                         // the unit of the code this frame runs: its function's stamp, the run's at top level
            // Native-entry / fiber frames: the declared return type and its detail::return_conv
            // class, converted against at the completion door (record frames carry theirs on
            // the call_record). class 0 = no door conversion (top-level / default-arg chunks).
            type_info_ptr return_type;
            uint8_t return_conv_class = 0;
            bool top_level = false;
            // a plan frame's plain exit (vm_backend::return_plain): bit k set, a result of storage index k returns as it is (k_plain_int_to_float:
            // an int becomes the float the table's int row builds); 0, the general return. Every record push writes it but the register loop's, whose
            // frame's is written where it leaves its registers
            uint32_t plain_accept = 0;
            // Frame window: slot k lives at stack_[slots_at() + k] when window_backed
            // (record frames, native entries, fibers). window_live replicates
            // call_frame's grow-on-declare semantics: reads at/above it answer nullptr
            // ("reserved capacity only: not live yet").
            size_t window_base = 0;                    // slot 0, or register 0 once a frame of more slots than an operand names has stood in its registers
            size_t slots_at() const noexcept { return window_base - standing.far_slots; }
            // Out of its registers a frame keeps its base until it runs again: the call that took it out goes on to name registers
            void stand_on_slots() noexcept { window_base -= std::exchange(standing.far_slots, 0u); }
            uint32_t window_live = 0;
            bool window_backed = false;
            // false: a record frame that has opened no try or range-for yet, so its pop has none to truncate; its first one
            // takes the bases (note_side_push). The pending-callee base is taken at every push
            bool side_bases_saved = true;
            size_t try_base = 0;
            size_t iter_base = 0;
            size_t pending_base = 0;
            // Debugger edge state (touched only while a session is armed): the last instruction this frame dispatched
            // inside a stop span, of which chunk, under which session. A reused record enters at ip 0, which the backend
            // tells from a back edge to ip 0 by the frame it dispatched last.
            const chunk* debug_prev_code = nullptr;
            uint32_t debug_prev_ip = 0;
            uint32_t debug_epoch = 0;
            // the environment this frame stood in at its last statement under the session debug_env_epoch names: its block scopes
            // while a frame above it runs
            const environment* debug_env = nullptr;
            uint32_t debug_env_epoch = 0;
            // a worker's private lookup rows for the chunk env_table_code names (worker_env_cache_slot's), found once by the frame's first
            // lookup; any other chunk (a reused record, a frame that never looked one up) reads through worker_env_cache_slot
            const chunk* env_table_code = nullptr;
            env_lookup_cache_entry* env_table = nullptr;
            const script_defined_function::converted_captures* captures = nullptr;   // the running converted closure's (op_bind_captures)
            // a member-class body's receiver whose class lays the body's fields out at the compiled slots (bind_member_layout), under
            // the engine's layout generation this_gen; null: the body's bare names take the general reads. A layout move nulls it in
            // every frame (unbind_frame_layouts), so a frame that holds one holds it under the engine's generation
            class_instance* this_inst = nullptr;
            const class_definition* this_cd = nullptr;
            uint64_t this_gen = 0;
            const reg_chunk* reg = nullptr;            // register-form body (engine register_vm), null on stack frames
            uint32_t reg_pc = 0;                       // instruction word index into reg->code
            uint32_t operand_base = 0;                 // where its operands start, as the loop runs it: its form's, a copied leaf's own while one that holds managed values runs (r_leaf_base)
            // an inlined leaf's guarded receiver and the field cells of its two const T& arguments: a guard's word sets them, r_inlined_field reads them
            class_instance* inline_inst = nullptr;
            const script_value* inline_args[2] = {};
            struct reg_standing {                      // eight bytes, which a push clears by one store
                uint32_t far_slots = 0;                // reg_chunk::far_slots, from its first registers to its end
                uint8_t deopted = 0;                   // how it stands out of its registers (k_reg_stays and below)
                uint8_t left = 0;                      // k_reg_laid: the row in chunk::reg_forms of the form it left
                uint16_t unused = 0;
            } standing;
            // 1: a plain register call's frame (call_record::reg_call 2) that has opened no try or loop state, boxed no cell and still borrows its
            // this, under a caller in registers: its return is the loop's own, which asks nothing else. k_scoped_exit: the same for one that changed
            // to a program scope of its own (reg_switch_env). Whatever breaks one of those stores 0, and so does every other push
            uint8_t plain_exit = 0;
            // the register form's direct probes: the callee each fixed, tagged (vm_backend::k_probe_word_*), until its call takes it; 0 where
            // the probe left a pending entry. A word is read only after its probe wrote it in this activation
            uint64_t probe_words[k_reg_probe_words + 1] = {};
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
            uint64_t timed_entry = 0;                  // the clock at entry: its function's inclusive time
#endif
        };
        struct frame_guard;

        // Flat value stack with a growth CHOKEPOINT: the vm caches raw
        // script_value* into frame windows across dispatch iterations (counted-for fast
        // states — the ONE sanctioned cross-op raw-pointer cache, invariants §2b), so
        // every reallocation rebases them (rebase_window_pointers). Deliberately flat,
        // NOT segmented: operand push/pop is the hot-loop path and must stay pure index
        // arithmetic. push_back self-alias (op_dup pushing back()) is grow-safe: the
        // value detours through a temp on the grow branch only.
        // Owned raw buffer: truncation ELIDES the destructor for slots it can
        // prove effect-free — trivial-band payload (null/int/float/bool/char; string sits
        // mid-band and the mask excludes it) AND no canonical type tag. Such a dtor is a
        // no-op by construction (storage's trivial branch + null strong_ptr decref + raw
        // engine_), so eliding it is observationally identical. Tagless temps and null
        // window padding pop for free; typed locals keep their tag decref through the
        // real dtor, first->last like vector's tail erase. Relocation is memcpy —
        // script_value is trivially relocatable by design (storage relocation runs no
        // effectful ctor/dtor; refcounts ride the bytes).
        // An AddressSanitizer build keeps the slots past count poisoned: a pointer into a popped slot trips until a push takes the slot again.
#ifdef JAISCRIPT_STACK_MOVES
        // A testing build moves the buffer at every push and fill that may move it (invariants 2b), up to a depth where the copies cost more than they find
#define JAI_STACK_FULL(a_full) ((a_full) || count < 4096)
#define JAI_STACK_ROOM(a_room) ((a_room) && count >= 4096)
        struct left_frame { char function[32]; uint32_t line; const char* op; };   // what ran as the buffer left a block
#else
#define JAI_STACK_FULL(a_full) (a_full)
#define JAI_STACK_ROOM(a_room) (a_room)
#endif
        struct value_stack {
            script_value* slots = nullptr;
            size_t count = 0;
            size_t cap = 0;
            size_t minted_elem_top = 0;   // mirror of places_.minted_elem_top (0 on every hot path: only set when a bound elem place is minted); raised, every return meets the profiler (profile_return)
            vm_backend* owner = nullptr;

            value_stack() = default;
            value_stack(const value_stack&) = delete;
            value_stack& operator=(const value_stack&) = delete;
            ~value_stack();

            static constexpr uint32_t trivial_payload_mask =
                (1u << script_value::TYPEID_NULL) | (1u << script_value::TYPEID_INT) |
                (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_CHAR) |
                (1u << script_value::TYPEID_BOOL);
            // a trivial payload destroys nothing whatever its stamp: the type tag is a raw pointer wrapper and the engine a raw
            // pointer, so a typed local's int, float, bool, char or null pops as free as a tagless temp
            JAI_FORCEINLINE static bool dtor_elidable(const script_value& s) noexcept {
                return ((trivial_payload_mask >> s.raw_storage_index()) & 1u) != 0;
            }

            JAI_FORCEINLINE void push_back(const script_value& x) {
                if (JAI_STACK_FULL(count == cap)) [[unlikely]] { grow_push(script_value(x)); return; }
                JAI_ASAN_UNPOISON_LIVE(slots + count, sizeof(script_value));
                new (slots + count) script_value(x);
                ++count;
            }
            JAI_FORCEINLINE void push_back(script_value&& x) {
                if (JAI_STACK_FULL(count == cap)) [[unlikely]] { grow_push(std::move(x)); return; }
                JAI_ASAN_UNPOISON_LIVE(slots + count, sizeof(script_value));
                new (slots + count) script_value(std::move(x));
                ++count;
            }
            // a value no destructor sees (value_stack::dtor_elidable), pushed as its bits
            JAI_FORCEINLINE void push_bits(const script_value& x) {
                assert(dtor_elidable(x));
                if (JAI_STACK_FULL(count == cap)) [[unlikely]] { grow_push_bits(x); return; }
                JAI_ASAN_UNPOISON_LIVE(slots + count, sizeof(script_value));
                std::memcpy(static_cast<void*>(slots + count), &x, sizeof(script_value));
                ++count;
            }
            // doubling from a small first block: a fiber's stack starts empty, and every suspended coroutine keeps its own
#ifdef JAISCRIPT_STACK_MOVES
            size_t grown_capacity(size_t) const noexcept { return count < 128 ? 256 : count * 2; }   // a block just large enough: every push makes one
            // the blocks the buffer left, filled and held: no later block stands at an address that a pointer kept across script still names
            struct left_block { script_value* slots; size_t cap; std::array<left_frame, 3> under; };
            std::deque<left_block> left;
            size_t left_slots = 0;
            std::set<std::string> left_told;
            void leave_block();
            void release_left_block();
            // the slots a running host callee reads where they stand: the block the buffer leaves next keeps them
            size_t lent_from = SIZE_MAX, lent_to = 0;
            void lend(size_t from) noexcept { lent_from = std::min(lent_from, from); lent_to = std::max(lent_to, count); }
#else
            void lend(size_t) noexcept {}
            static constexpr size_t grown_capacity(size_t a_cap) noexcept { return a_cap < 32 ? 64 : a_cap * 2; }
#endif
            void grow_push(script_value x);   // out of line: relocate + rebase + push
            void grow_push_bits(const script_value& x);   // push_bits's growth, out of line so its caller holds no copy
            void relocate_to(size_t new_cap); // the ONE buffer move (grow_push + reserve)
            // a pointer read when the buffer stood at `from`: the same slot where the buffer stands now, any other storage as it is
            struct position { const script_value* slots; size_t count; };
            JAI_FORCEINLINE position here() const noexcept { return {slots, count}; }
            JAI_FORCEINLINE const script_value* moved(const script_value* at, const position& from) const noexcept {
                return slots != from.slots && at >= from.slots && at < from.slots + from.count ? slots + (at - from.slots) : at;
            }
            script_value& back() noexcept { assert(count); return slots[count - 1]; }
            // the top value taken whole: its bits leave the stack, which drops the slot without a destructor
            JAI_FORCEINLINE script_value take_back() noexcept {
                assert(count);
                script_value result(std::monostate{}, nullptr);
                std::memcpy(static_cast<void*>(&result), slots + count - 1, sizeof(script_value));
                --count;
                JAI_ASAN_POISON_DEAD(slots + count, sizeof(script_value));
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                if (owner && count < owner->places_.top) { owner->retire_places(count); }
#endif
                return result;
            }
            const script_value& back() const noexcept { assert(count); return slots[count - 1]; }
            // A release can run code (a script or host destructor) that pushes onto this stack and moves its buffer, so a
            // slot dies in place while count still covers it (the re-entry pushes above it, never over it) and the loop
            // re-reads the buffer by index. A handle's destructor reads its pointer once, nulls it and releases through a
            // local, so the dying slot is not touched after the release, wherever the buffer went (invariants §2c).
            JAI_FORCEINLINE void pop_back() noexcept {
                assert(count);
                script_value& s = slots[count - 1];
                if (!dtor_elidable(s)) { s.~script_value(); }
                --count;
                JAI_ASAN_POISON_DEAD(slots + count, sizeof(script_value));
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                if (owner && count < owner->places_.top) { owner->retire_places(count); }
#endif
            }
            JAI_NOINLINE static void retire_elem_place_fast(script_value::reference_place& rec) noexcept { (void)take_elem_place(rec); }
            // the place names nothing more: the array it kept, for the caller to let go of
            static strong_ptr<script_array> take_elem_place(script_value::reference_place& rec) noexcept {
                script_array* const arr = rec.elem_array;
                rec.elem_decl_code = nullptr;
                if (!arr) {
                    if (rec.entry) {
                        script_map* const map = std::exchange(rec.entry_map, nullptr);
                        rec.entry = nullptr;
                        rec.live = false;
                        --static_cast<vm_backend*>(rec.home)->live_elem_places_;
                        --map->entry_places;
                        map->live_entry_refs -= rec.elem_bound;
                        rec.elem_bound = false;
                        (void)detail::adopt_pooled(map);
                        return {};
                    }
                    if (rec.elem_minted) [[unlikely]] { rec.elem_minted.reset(); }
                    if (rec.names_object()) {
                        rec.object_weak.reset();
                        rec.live = false;
                        if (rec.root_cell) { rec.root_cell.reset(); }
                    }
                    return {};
                }
                rec.elem_array = nullptr;
                rec.elem_cells = nullptr;
                rec.live = false;
                --static_cast<vm_backend*>(rec.home)->live_elem_places_;
                if (rec.elem_bound) {
                    arr->drop_elem_ref();
                    --arr->elem_places;
                    rec.elem_bound = false;
                }
                return detail::adopt_pooled(arr);
            }
            JAI_NOINLINE void destroy_non_elidable(script_value& s, size_t pos) noexcept {
                if (s.holds_place()) {
                    auto* const rec = s.place_record();
                    if (rec->counts() && rec->elem_pos == pos) [[unlikely]] { retire_elem_place_fast(*rec); }
                    return;
                }
                const size_t kind = s.raw_storage_index();
                if ((kind == script_value::TYPEID_OBJECT || kind == script_value::TYPEID_FUNCTION) && owner && owner->frames_.size() > 1 &&
                    pos < owner->frames_.back()->slots_at()) [[unlikely]] {   // the receiver or the function, below the returning frame's window
                    owner->release_in_caller(s);
                    return;
                }
                s.~script_value();
            }
            // A plain exit's release (vm_backend::return_plain): what stands above the window first, then the window's slots that may hold a
            // counted value (counted, ascending) last first, then the territory below the window, each in place while count still covers it
            JAI_FORCEINLINE void release_frame(size_t stack_base, size_t window_base, size_t window_end, const std::vector<uint32_t>& counted) noexcept {
                assert(stack_base <= window_base && window_base <= window_end && window_end <= count);
                if (count > window_end) [[unlikely]] { truncate(window_end); }
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                assert_unlisted_slots_trivial(window_base, window_end, counted);
#endif
                for (size_t i = counted.size(); i-- > 0;) {
                    const size_t pos = window_base + counted[i];
                    if (!dtor_elidable(slots[pos])) { destroy_non_elidable(slots[pos], pos); }
                }
                for (size_t i = window_base; i > stack_base; --i) {
                    if (!dtor_elidable(slots[i - 1])) { destroy_non_elidable(slots[i - 1], i - 1); }
                }
                JAI_ASAN_POISON_DEAD(slots + stack_base, (count - stack_base) * sizeof(script_value));
                count = stack_base;
                if (count < minted_elem_top && owner) [[unlikely]] { owner->retire_minted_elem_places(count); }
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                if (owner && count < owner->places_.top) { owner->retire_places(count); }
#endif
            }
            void assert_unlisted_slots_trivial(size_t window_base, size_t window_end, const std::vector<uint32_t>& counted) const noexcept;
            void truncate(size_t new_size) noexcept { truncate_in_place(new_size); }
            // the truncation in its caller: a frame's pop
            JAI_FORCEINLINE void truncate_in_place(size_t new_size) noexcept {
                assert(new_size <= count);
                // last slot first: a frame's locals die in reverse declaration order (C++)
                for (script_value *at = slots + count, *end = slots + new_size; at != end;) {
                    if (dtor_elidable(*--at)) { continue; }
                    const size_t pos = static_cast<size_t>(at - slots);
                    destroy_non_elidable(*at, pos);
                    at = slots + pos;   // a destructor's script may have moved the buffer
                    end = slots + new_size;
                }
                JAI_ASAN_POISON_DEAD(slots + new_size, (count - new_size) * sizeof(script_value));
                count = new_size;
                if (count < minted_elem_top && owner) [[unlikely]] { owner->retire_minted_elem_places(count); }
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                if (owner && count < owner->places_.top) { owner->retire_places(count); }
#endif
            }
            // truncate for a register frame's window as its call returns: a place owns nothing except a counted element place whose
            // owning slot is here, and an object another holder keeps is a count taken here; every other value dies last slot first
            void truncate_window(size_t new_size) noexcept {
                assert(new_size <= count);
                for (size_t i = count; i > new_size; --i) {
                    script_value& s = slots[i - 1];
                    if (dtor_elidable(s)) { continue; }
                    if (s.unchecked_drop_if_shared()) { continue; }
                    destroy_non_elidable(s, i - 1);
                }
                JAI_ASAN_POISON_DEAD(slots + new_size, (count - new_size) * sizeof(script_value));
                count = new_size;
                if (count < minted_elem_top && owner) [[unlikely]] { owner->retire_minted_elem_places(count); }
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
                if (owner && count < owner->places_.top) { owner->retire_places(count); }
#endif
            }
            // Bulk window padding: one capacity check + in-place null construction
            // (the per-slot make_null ctor+move+cap-check loop was the fill half of
            // the window lifecycle tax). No-op when target <= size: a window its arguments fill calls nothing.
            JAI_FORCEINLINE void fill_null_to(size_t target, class engine* eng) { if (target > count) { fill_null_slots(target, eng); } }
            // the fill in its caller
            JAI_FORCEINLINE void fill_null_to_in_place(size_t target, class engine* eng) { if (target > count) { fill_null_in_place(target, eng); } }
            void fill_null_slots(size_t target, class engine* eng) { fill_null_in_place(target, eng); }
            // fill_zero_to for a register frame's short runs (a callee's window, a caller's positions after a return or a stack op): constant-size
            // store runs in place of a memset call. The slots past the target are dead and take zero bytes too
            JAI_FORCEINLINE void fill_zero_short_to(size_t target) {
                if (target <= count) return;
                const size_t n = target - count;
                if (n <= 16 && JAI_STACK_ROOM(count + 16 <= cap)) [[likely]] {
                    JAI_ASAN_UNPOISON_LIVE(slots + count, 16 * sizeof(script_value));
                    std::memset(static_cast<void*>(slots + count), 0, 4 * sizeof(script_value));
                    if (n > 4) {
                        std::memset(static_cast<void*>(slots + count + 4), 0, 4 * sizeof(script_value));
                        if (n > 8) { std::memset(static_cast<void*>(slots + count + 8), 0, 8 * sizeof(script_value)); }
                    }
                    JAI_ASAN_POISON_DEAD(slots + target, (16 - n) * sizeof(script_value));
                    count = target;
                    return;
                }
                fill_zero_to(target);
            }
            // nulls as zero bytes in one store run: a region's window and extension (a null is all zero, whatever made it)
            JAI_FORCEINLINE void fill_zero_to(size_t target) {
                if (target <= count) return;
                if (JAI_STACK_FULL(target > cap)) [[unlikely]] { const size_t grown = grown_capacity(cap); relocate_to(target > grown ? target : grown); }
                JAI_ASAN_UNPOISON_LIVE(slots + count, (target - count) * sizeof(script_value));
                std::memset(static_cast<void*>(slots + count), 0, (target - count) * sizeof(script_value));
                count = target;
            }
            JAI_FORCEINLINE void fill_null_in_place(size_t target, class engine* eng) {
                if (JAI_STACK_FULL(target > cap)) [[unlikely]] {
                    const size_t grown = grown_capacity(cap);
                    relocate_to(target > grown ? target : grown);
                }
                JAI_ASAN_UNPOISON_LIVE(slots + count, (target - count) * sizeof(script_value));
                // count is written once: stored in the loop, it chains each slot's write behind the last (the compiler cannot tell it from the slots)
                for (script_value* at = slots + count, *const end = slots + target; at != end; ++at) {
                    new (at) script_value(std::monostate{}, eng);
                }
                count = target;
            }
            JAI_FORCEINLINE size_t size() const noexcept { return count; }
            JAI_FORCEINLINE bool empty() const noexcept { return count == 0; }
            void clear() noexcept { truncate(0); }
            void reserve(size_t want);
            JAI_FORCEINLINE script_value* data() noexcept { return slots; }
            JAI_FORCEINLINE const script_value* data() const noexcept { return slots; }
            script_value& operator[](size_t i) noexcept { assert(i < count); return slots[i]; }
            const script_value& operator[](size_t i) const noexcept { assert(i < count); return slots[i]; }
            // Fiber stack flip: payload only — owner names the rebase target and stays put
            void swap_payload(value_stack& other) noexcept {
                std::swap(slots, other.slots);
                std::swap(count, other.count);
                std::swap(cap, other.cap);
                std::swap(minted_elem_top, other.minted_elem_top);
#ifdef JAISCRIPT_STACK_MOVES
                std::swap(lent_from, other.lent_from);
                std::swap(lent_to, other.lent_to);
#endif
            }
        };
        // Rebase every sanctioned raw pointer into the old stack buffer (counted-for
        // fast states) onto the new one; called only from value_stack::grow_push.
        void rebase_window_pointers(const script_value* old_begin, const script_value* old_end,
                                    script_value* new_begin);

        // === Slot-accessor funnel: the frame window implementation ===
        // EVERY read/write of a frame's slot-local storage in this backend goes through
        // these. Window-backed frames address stack_[window_base + slot]; frames without
        // a window forward to call_frame. Callers keep their own slot-validity/top_level
        // guards — these assume a live locals home.
        // Statement-position results: a call/store op immediately followed by op_pop
        // discards its value, so the landing drops the value and skips the pop dispatch
        // together (the compiler still emits the pop; every landing route honors it); every chunk ends in op_halt, so the next
        // instruction exists
        bool next_op_discards_result(const frame& f) const noexcept {
            return f.code->code[f.ip + 1].op == opcode::op_pop;
        }
        // An assignment expression's value is consumed unless a POP follows (a statement) or the
        // top-level implicit return does: the host's convenience result stays the right-hand side
        // (no read-back copy, no extra getter call for a statement-shaped last line)
        bool assignment_result_used(const frame& f) const noexcept {
            const opcode next = f.code->code[f.ip + 1].op;
            return next != opcode::op_pop && next != opcode::op_implicit_return;
        }
        // a store's value is consumed: not in statement position, and the next instruction reads it
        JAI_FORCEINLINE bool store_result_used(const frame& f, uint32_t store_flags) const noexcept {
            return !(store_flags & store_flag_no_result) && assignment_result_used(f);
        }
        // every chunk ends in op_halt, so a call's next instruction exists
        JAI_FORCEINLINE void land_call_result(frame& caller, script_value&& v) {
            const vm_instruction* code = caller.code->code.data();
            const size_t ip = caller.ip;
            assert(ip + 1 < caller.code->code.size());
            const opcode next = code[ip + 1].op;
            if (next == opcode::op_pop) { caller.ip += 2; return; }
            if (next == opcode::op_call_temp) { frame_slot_set(caller, code[ip + 1].a, std::move(v)); caller.ip += 2; return; }   // op_call_temp's move, the stack skipped
            stack_.push_back(std::move(v));
            ++caller.ip;
        }
        // Every frame enters through here (record, raw and session entries, method and tail-call pushes, fibers and native entries through
        // frame_guard): it joins frames_, and its function's captures bind into its slots.
        JAI_FORCEINLINE void enter_frame(frame& f, const script_defined_function* function = nullptr) {
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
            f.timed_entry = coverage_clock();
#endif
            frames_.push_back(&f);
            bind_frame_captures(f, function);
        }
        // The one place a function's captures bind into its frame: a converted closure's cells, which its body's first
        // instruction (op_bind_captures) lands in its capture slots once the window stands
        static void bind_frame_captures(frame& f, const script_defined_function* function) noexcept {
            f.captures = function ? function->captures_ptr() : nullptr;
        }
        // a frame whose code reads its slots: a call frame, or a program frame whose block-scoped declarations have them (its window)
        static bool has_slots(const frame& f) noexcept { return f.locals && (!f.top_level || f.window_backed); }
        script_value* frame_slot(frame& f, size_t slot) noexcept {
            if (f.window_backed) {
                return slot < f.window_live ? &stack_[f.slots_at() + slot] : nullptr;
            }
            return f.locals->get_local(slot);
        }
        const script_value* frame_slot(const frame& f, size_t slot) const noexcept {
            if (f.window_backed) {
                return slot < f.window_live ? &stack_[f.slots_at() + slot] : nullptr;
            }
            return static_cast<const call_frame*>(f.locals)->get_local(slot);
        }
        // the window's slot where a landing is two words, made live: it owns nothing (its null placeholder, a killed slot, a scalar)
        JAI_FORCEINLINE script_value* landing_slot(frame& f, size_t slot) noexcept {
            const size_t idx = f.slots_at() + slot;
            if (!f.window_backed || idx >= stack_.count || !value_stack::dtor_elidable(stack_.slots[idx])) { return nullptr; }
            if (slot >= f.window_live) { f.window_live = static_cast<uint32_t>(slot + 1); }
            return stack_.slots + idx;
        }
        // out of line: a head inlined into the plain return costs every return a saved register
        JAI_NOINLINE void frame_slot_set(frame& f, size_t slot, script_value&& value) {
            if (script_value* const to = landing_slot(f, slot); to && to != &value) {
                script_value::unchecked_relocate(to, &value);
                value.unchecked_land_trivial(script_value::TYPEID_NULL, value.unchecked_payload_bits(), nullptr);   // as a move leaves its source
                return;
            }
            frame_slot_assign(f, slot, std::move(value));
        }
        // a scalar's copy is its two words
        JAI_NOINLINE void frame_slot_set(frame& f, size_t slot, const script_value& value) {
            if (value.trivially_copies()) {
                if (script_value* const to = landing_slot(f, slot)) { to->assign_trivial(value); return; }
            }
            frame_slot_set(f, slot, script_value(value));
        }
        JAI_NOINLINE void frame_slot_assign(frame& f, size_t slot, script_value&& value) {
            if (f.window_backed) {
                const size_t idx = f.slots_at() + slot;
                if (idx < stack_.size()) {
                    if (stack_[idx].holds_place()) [[unlikely]] { retire_elem_place_slot(stack_[idx]); }
                    stack_[idx] = std::move(value);
                } else {
                    // Build-up writes (pooled-arg binding, defaults): fill the gap with
                    // live nulls exactly like call_frame::set_local's slot>size path
                    script_value held(std::move(value));   // the fill may move the buffer the value stands in
                    stack_.fill_null_to(idx, engine_);
                    stack_.push_back(std::move(held));
                }
                if (slot >= f.window_live) { f.window_live = static_cast<uint32_t>(slot + 1); }
                return;
            }
            f.locals->set_local(slot, std::move(value));
        }
        size_t frame_slot_count(const frame& f) const noexcept {
            return f.window_backed ? f.window_live : f.locals->local_count();
        }
        // Storage-handle twins for paths that hold a call_frame slot home directly
        // (coroutine fiber state, the caller side of ref-param binds on fiber frames).
        static script_value* frame_slot(call_frame& locals, size_t slot) noexcept {
            return locals.get_local(slot);
        }
        static void frame_slot_set(call_frame& locals, size_t slot, script_value value) {
            locals.set_local(slot, std::move(value));
        }

        // Return classification (detail/return_conv.hpp, shared with the interpreter),
        // cached per function (backend_return_conv) and stamped on the record at push.
        // unclassified routes through the full conversion (method frames); the prim_*
        // classes pass a storage-matching result through verbatim — exactly what the full
        // path's identity try_convert produces for primitives.
        using return_conv = detail::return_conv;
        static return_conv classify_return_conv(const type_info_ptr& t) { return detail::classify_return_conv(t.get()); }

        // One logical script->script activation executed inside the current native run()
        // (Squirrel EnterFrame shape). Records live behind unique_ptr in a grow-only pool
        // so &rec.f stays address-stable (frames_ entries, try_record.owner and rec.caller
        // hold raw frame*).
        struct call_record {
            // what this pooled record pinned before: a depth that alternates among a few methods or namespaces swaps the pins without counting them
            template <class T> struct pin_ring {
                std::shared_ptr<T> kept[3];
                uint8_t next = 0;
                void take(std::shared_ptr<T>& pin, const std::shared_ptr<T>& wanted) {
                    for (auto& held : kept) {
                        if (held.get() == wanted.get()) { pin.swap(held); return; }
                    }
                    pin.swap(kept[next]);
                    next = static_cast<uint8_t>((next + 1) % 3);
                    pin = wanted;
                }
            };
            frame f;                                   // frames_ gets &f; f.locals = &locals
            call_frame locals;                         // record-owned slot storage; vector capacity reused across calls
            script_value callee_pin{std::monostate{}, nullptr};   // moved-off-stack callee value: pins the callable
            strong_ptr<script_function_node> direct_pin;    // probe-called frames: pin without a callee value/slot
            type_info_ptr return_type;                 // pop drivers convert the result against this
            uint8_t return_conv_class = 0;             // return_conv stamped at push (0 = the full conversion)
            // the caller's unit is the frame below's (vm_backend::caller_frame_unit); no stamp is saved per call
            std::shared_ptr<function_decl> ast_pin;    // a worker's method frame: its resolved overload outlives a mid-call hot reload
            const function_decl* ast = nullptr;        // the method frame's overload, kept alive by ast_pin or by the backend's retained declarations
            pin_ring<function_decl> ast_pins;
            void pin_ast(const std::shared_ptr<function_decl>& ast) { ast_pins.take(ast_pin, ast); }
            bool method_result_anchor = false;         // method frames: replicate make_bound_method's keep-alive fix-up
            // the record's this holds the bits of a handle a caller's frame slot owns: no count is taken for it, and every exit
            // forgets the bits rather than releasing them (forget_borrowed_this)
            bool this_borrowed = false;
            // pushed by reg_loop's fast reg->reg call path (caller->reg_pc already past call + fused post-op): 1; 2 where the frame is a function's or
            // a method's, whose return is the loop's own (L_plain_return); every push writes it
            uint8_t reg_call = 0;
            // the call's reg_call_site::ret_land when reg_call is true: the caller's result register (k_reg_none = discard) and, above it, the
            // kind predicted of the result
            uint16_t reg_land = k_reg_none;
            // In-loop ctor-body frames (exec_new shared_ptr arm): stamp the completed
            // frame's OBJECT result with this type, replicating the native arm's
            // post-call value.set_type_info(expr->type). Raw ptr: the new_expr's type
            // is AST-pinned. Applied at both completion doors (return_with_result +
            // fall_off_script_frame), never on unwind paths.
            type_info* ctor_result_stamp = nullptr;
            bool ctor_frame = false;   // a constructor body run through the method door: every return yields the frame's `this`
            uint8_t ctor_exit = 0;     // ctor_exit_* the pop undoes
            uint8_t ctor_restore_phase = 0;
            bool ctor_relaid = false;
            class_definition* ctor_level = nullptr;     // the level the instance answered as
            class_definition* ctor_restore = nullptr;   // what it answered as before
            frame* caller = nullptr;                   // resume target: native entry frame or another record's f
            std::shared_ptr<environment> prev_env;
            bool env_lazy = false;
            bool lean = false;   // a plan's frame on an untouched environment: its exit is pop_lean_frame
            // Lazy no-closure frames never touch environment_ (nothing saved,
            // nothing restored) — the biggest per-call env cost on the fib path gone
            bool env_untouched = false;
            // nonzero: the record holds what every planned lean method frame writes alike (shape_lean_record) and the fields of the plan with this
            // serial (return type and class, name, static class, overload, unit); a planned push of another plan writes that plan's fields, a
            // push of any other kind and the general pop clear it. The register loop's pushes write no field that
            // rests: f.side_bases_saved is false between frames (pop_frame_side_state), f.captures is read where the body binds captures, the member
            // scope's floor and this once scope_state is set, f.plain_accept out of registers, where leaving them writes it. A return leaves
            // reg_call, reg_land, f.plain_exit, f.code, f.reg, f.reg_pc and f.standing as they stand: every push writes them
            uint64_t lean_shape = 0;
            std::shared_ptr<environment> own_scope;   // the program scope the record's last register call ran in (reg_switch_env); its next one takes it back
            pin_ring<environment> own_scopes;
        };
        std::vector<std::unique_ptr<call_record>> call_records_;  // grows, never shrinks mid-run
        size_t call_records_top_ = 0;                  // records [0, top) are live
        frame* switch_to_ = nullptr;                   // set by the push path, consumed by op_call's case

        // Pending call-site context armed around OPAQUE invokes (std::function values:
        // bound methods, constructors, function values) and consumed once by the next
        // call_script_function entered - ref params bind against the caller's variables
        // through it. Save/restored as a single value by nested opaque calls; shelved
        // across external (C++) invocations by the external_call_guard overrides.
        struct pending_call_site {
            const call_site* site = nullptr;
            frame* caller_frame = nullptr;
            chunk* caller_code = nullptr;
            const std::vector<script_value>* arguments = nullptr;   // as passed (a host callable's T& resolution)
            // field by field: a whole one written over it is read back wider than it was stored, which waits for the stores
            JAI_FORCEINLINE void stands(const call_site& a_site, frame& a_frame, const std::vector<script_value>& a_arguments) noexcept {
                site = &a_site;
                caller_frame = &a_frame;
                caller_code = a_frame.code;
                arguments = &a_arguments;
            }
        };
        pending_call_site pending_site_ctx_{};
        type_info* handle_construction_ = nullptr;   // the handle type a new / make_shared construction about to start yields
        std::vector<std::pair<pending_call_site, size_t>> external_site_stack_;   // and the call depth the host calls from

        string_symbolizer* symbolizer_;
        // Shadowing unit of the running code (string_symbolizer::current_unit): set at every frame
        // push from the callee's function or class, restored at pop, while a name has versions (k_slow_shadow); a worker never writes it
        void enter_unit(unit_stamp unit) noexcept { if (call_slow_ & k_slow_shadow) [[unlikely]] { symbolizer_->set_current_unit(unit); } }
        // derived: a scoped override at its depth (a class's field initializers), else the top frame's, else the ambient
        // (no frame: the run's stamp execute_parsed installed)
        unit_stamp current_unit() const noexcept override {
            if (unit_override_ && frames_.size() <= unit_override_depth_) return *unit_override_;
            if (!frames_.empty()) return frames_.back()->unit;
            return symbolizer_->current_unit();
        }
        // the frame below the top one: the caller of the frame just pushed (a by-reference argument resolves under it)
        unit_stamp caller_frame_unit() const noexcept { return frames_.size() >= 2 ? frames_[frames_.size() - 2]->unit : symbolizer_->current_unit(); }
        // the ambient re-aligned with the executing frame: a store only while a name has versions (k_slow_shadow, never a worker's)
        void sync_unit() noexcept override { frame_unit_sync(); }
        // the frame pops' sync, in line: the byte's test
        JAI_FORCEINLINE void frame_unit_sync() noexcept { if (call_slow_ & k_slow_shadow) [[unlikely]] { symbolizer_->set_current_unit(current_unit()); } }
        const unit_stamp* unit_override_ = nullptr;
        size_t unit_override_depth_ = 0;
        struct unit_override_scope {   // the override for a span of code without a frame of its own; the ambient re-aligned after
            vm_backend* vm; const unit_stamp* prev; size_t prev_depth;
            unit_override_scope(vm_backend* v, const unit_stamp* unit) : vm(v), prev(v->unit_override_), prev_depth(v->unit_override_depth_) {
                vm->unit_override_ = unit; vm->unit_override_depth_ = vm->frames_.size(); vm->enter_unit(*unit);
            }
            ~unit_override_scope() { vm->unit_override_ = prev; vm->unit_override_depth_ = prev_depth; vm->sync_unit(); }
        };
        struct unit_sync_scope { vm_backend* vm; ~unit_sync_scope() { vm->sync_unit(); } };   // the frame below's unit again when this scope ends
        // Epoch sink handed to every environment this vm constructs (== symbolizer_
        // everywhere except a parallel worker; see configure_parallel_worker)
        string_symbolizer* env_symbolizer_ = nullptr;
        std::shared_ptr<environment> environment_;
        std::vector<std::shared_ptr<environment>> instance_scope_saved_;
        std::shared_ptr<environment> pending_instance_env_;
        engine* engine_ = nullptr;
        type_info* ti_int_ = nullptr; type_info* ti_float_ = nullptr; type_info* ti_bool_ = nullptr; type_info* ti_string_ = nullptr;   // the engine's canonical stamps, cached with the engine
        uint64_t int_word_ = 0, any_int_word_ = 0;   // the headers of an int under ti_int_ and under a var's any: an int that is no enum's in one compare
        // an int, float or bool under the engine's stamp of its kind (word_of_kind_), and its payload written as store_scalar_lane writes it
        JAI_FORCEINLINE bool canonical_scalar_word(uint64_t hw) const noexcept {
            const uint8_t k = script_value::header_kind(hw);
            return (k == script_value::TYPEID_INT || k == script_value::TYPEID_FLOAT || k == script_value::TYPEID_BOOL) && hw == word_of_kind_[k];
        }
        static JAI_FORCEINLINE void store_canonical_scalar(script_value& slot, const script_value& v) noexcept {
            const uint8_t k = script_value::header_kind(v.header_word());
            if (k == script_value::TYPEID_INT) { slot.unchecked_set_int_payload(v.unchecked_as_int()); }
            else if (k == script_value::TYPEID_FLOAT) { slot.unchecked_set_float_payload(v.unchecked_as_float()); }
            else { slot.unchecked_set_bool_payload(v.unchecked_as_bool()); }
        }
        uint64_t shared_ptr_ctor_symbol_ = 0, weak_ptr_ctor_symbol_ = 0;   // type_ctor_base_symbol's two names, interned with this engine's symbolizer
        uint64_t type_ctor_base_symbol(uint64_t sym);
#ifdef JAISCRIPT_MISS_INJECTION
        uint32_t miss_every_ = 0;        // engine::cells_miss_every
        uint32_t miss_countdown_ = 0;    // the general loop's fast heads until the next injected miss; runs across entries
        uint32_t construction_miss_countdown_ = 0;   // frameless constructions until the next injected miss
        uint32_t iter_miss_countdown_ = 0;    // element bindings (the cursor row, a declaration's re-point) until the next injected miss
        uint32_t value_bind_miss_countdown_ = 0;   // value-bound range-for steps until the next injected miss
        bool element_binding_missed() noexcept {
            if (const uint32_t every = engine_ ? engine_->cells_miss_every() : 0; every && ++iter_miss_countdown_ >= every) { iter_miss_countdown_ = 0; return true; }
            return false;
        }
#else
        static constexpr bool element_binding_missed() noexcept { return false; }
#endif
#ifdef JAISCRIPT_VM_COVERAGE
    public:
        // the execution-coverage census (vm/coverage.hpp, defined in vm_coverage.cpp): this backend's tables, adopted by the engine
        // at set_engine_reference so a worker's outlive it
        std::shared_ptr<coverage_tables> coverage_ = std::make_shared<coverage_tables>();
        void coverage_general(frame& f);
    private:
        void coverage_observe(frame& f, const vm_instruction& ins, coverage_chunk& row);
        coverage_chunk& coverage_row(const chunk& c);
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
        void coverage_frame_exit(const frame& f);
        // a nested dispatch loop's instructions are its own: the running instruction's clock stops for its span
        struct coverage_timing_pause {
            coverage_tables& t; coverage_chunk* row; size_t ip;
            explicit coverage_timing_pause(coverage_tables& a_tables) : t(a_tables), row(a_tables.timed_row), ip(a_tables.timed_ip) {
                t.charge(coverage_clock());
                t.timed_row = nullptr;
            }
            ~coverage_timing_pause() {
                t.charge(coverage_clock());
                t.timed_row = row;
                t.timed_ip = ip;
                t.timed_since = coverage_clock();
            }
        };
#endif
#endif
        // Step-debugger controller (engine-owned, shared with the interpreter backend), wired by the first engine::debugger()
        // call, which runs before the script thread starts or on it; read only at the sync points, where sync_debug_hook
        // mirrors it into the plain gate below.
        std::atomic<debug::controller*> debug_controller_{nullptr};
        // Script-thread cached statement-hook gate: non-null only while a session is
        // enabled; run_dispatch tests this one plain pointer per dispatch iteration.
        debug::controller* debug_hook_ = nullptr;
        // Bumped at every arming: a frame's edge state from an earlier session is stale. The last dispatch's frame
        // tells a new frame at ip 0 from a jump back to ip 0.
        uint32_t debug_epoch_ = 1;
        // per running coroutine resume, innermost last: frames_.size() when it began, and the parked stack the frames below it keep their windows in
        struct try_record;
        struct pending_callee;
        struct fiber_activation { size_t frames_at; const value_stack* stack; const side_list<try_record>* tries; side_list<pending_callee>* pending; };
        std::vector<fiber_activation> fiber_stacks_;
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
#endif
        // An error noticed where it was raised (its trace not taken yet): an armed session's exception breakpoints see it, caught
        // when a try is running anywhere on the stack. KEEP BYTE-PARALLEL with interpreter::debug_raised
        void debug_raised(const std::string& text);
        const frame* debug_last_frame_ = nullptr;
        const chunk* debug_last_code_ = nullptr;
        size_t debug_last_depth_ = SIZE_MAX;
        environment* cached_global_env_ = nullptr;   // env_lookup_cached gate (never dereferenced)

        vm_compiler compiler_;
        // a chunk belongs to one unit: every cache of compiled bodies is keyed by the node AND the
        // unit that runs it, so a body two units share (a textual include's) compiles once per unit and its lookup caches
        // never serve another unit's bindings
        struct node_unit_key {
            const void* node = nullptr;
            uint32_t unit = 0;
            uint64_t static_names = 0;   // compiled for the static's plain function (chunk::static_body) over these, beside what its class's scope runs
            const class_definition* written_in = nullptr;   // a worker's: compiled as code of the class (precompile_parallel_function), as one text may stand in two
            bool operator==(const node_unit_key& o) const noexcept { return node == o.node && unit == o.unit && static_names == o.static_names && written_in == o.written_in; }
        };
        struct node_unit_hash {
            size_t operator()(const node_unit_key& k) const noexcept { return std::hash<const void*>{}(k.node) ^ (static_cast<size_t>(k.unit) * 0x9E3779B97F4A7C15ull); }
        };
        struct chunk_cache_entry {
            std::shared_ptr<chunk> compiled;
            std::shared_ptr<block_stmt> pin;
        };
        std::unordered_map<node_unit_key, chunk_cache_entry, node_unit_hash> chunk_cache_;

        value_stack stack_;
        // the active frames, innermost last: cap is slots.size() beside top, so a push is a compare and a store
        struct frame_stack {
            std::vector<frame*> slots;
            size_t top = 0;
            size_t cap = 0;
            JAI_FORCEINLINE void push_back(frame* f) { if (top == cap) [[unlikely]] { grow(); } slots[top++] = f; }
            void pop_back() noexcept { assert(top); --top; }
            frame* back() const noexcept { assert(top); return slots[top - 1]; }
            frame* operator[](size_t i) const noexcept { assert(i < top); return slots[i]; }
            size_t size() const noexcept { return top; }
            bool empty() const noexcept { return top == 0; }
            size_t capacity() const noexcept { return cap; }
            void clear() noexcept { top = 0; }
            void reserve(size_t n) { if (cap < n) { slots.resize(n); cap = n; } }
            void shrink_to_fit() { slots.resize(top); slots.shrink_to_fit(); cap = top; }
            auto rbegin() const noexcept { return std::make_reverse_iterator(slots.begin() + static_cast<std::ptrdiff_t>(top)); }
            auto rend() const noexcept { return slots.rend(); }
            JAI_NOINLINE void grow() { slots.resize(slots.empty() ? 64 : slots.size() * 2); cap = slots.size(); }
        };
        frame_stack frames_;
        size_t top_frame_mark_ = SIZE_MAX;   // frames_ index of the innermost top-level frame (a trace counts the frames above it)

        // Pending-callee register stack (callee-first): identifier
        // callees resolve at the pre-args observation point WITHOUT materializing on
        // the value stack. LIFO across nested arg calls; per-FIBER (run_fiber swaps it
        // with the other execution stacks - `f(yield x)` suspends between probe and
        // call); truncated on every unwind exactly like the value stack (try records,
        // record pops, native-entry cleanups).
        struct pending_callee {
            script_value value{std::monostate{}, nullptr};   // opaque/default-arg path; a sibling method's dispatcher
            const script_defined_function* value_function = nullptr;   // the script function value holds, once an argument asked (reg_argument_by_value)
            const script_defined_function* fn = nullptr;     // direct path
            strong_ptr<script_function_node> pin;
            const std::vector<uint32_t>* staged_slots = nullptr;
            const script_method_dispatch* method = nullptr;   // a bare sibling method of this frame's class: value is its dispatcher, the receiver the frame's this
            const script_function* host_fn = nullptr;   // a host callable the call's site cached at the probe, borrowed: the site's while it caches it, else retired
            const void* native_entry = nullptr;   // a bare sibling call of the frame receiver's C++ base method: value is the host method, the lane the site's mic_native. This
            // backend: a class changed while the callee waited, and a method or a static is looked up when the call is made (callee_at_call)
            // a host callable held by pin, or borrowed from its site (no fn): invoked with the arguments as they are
            bool native() const { return !fn && (pin || host_fn); }
            const script_function& native_fn() const { return pin ? *pin : *host_fn; }
        };
        side_list<pending_callee> pending_callees_;

        std::optional<script_value> return_value_;
        bool has_return_value_ = false;
        std::optional<script_value> implicit_result_;

        std::optional<script_exception> current_exception_;
        std::optional<script_value> active_exception_value_;
        bool is_unwinding_ = false;
        bool trace_captured_ = false;
        bool explicit_conversion_requested_ = false;
        std::vector<stack_frame> captured_trace_;
        const ast_node* namespace_member_ = nullptr;   // the member the running namespace block declares: its frame's statement in a trace
        std::optional<error_propagator> run_error_;   // the runtime error that ended this run's top level
        detail::nested_failure nested_failure_;
        // "Inside a catch block" marker of the rethrow protocol (the catch symbol, or the
        // unnamed catch's "" symbol) - the catch VARIABLE itself is a frame slot / scope
        // local bound at handler entry, never resolved through this. Parked per fiber
        // with the exception pair (run_fiber).
        uint64_t current_catch_var_id_ = 0;

        // One record per active try/catch region, innermost last (dual error model:
        // catches checked_result failures AND throw-flag unwinding, like the interpreter)
        struct try_record {
            frame* owner = nullptr;
            size_t handler_ip = 0;
            uint64_t catch_var = 0;
            uint32_t catch_slot = k_invalid_u32;   // frame slot of the catch variable (k_invalid_u32 = scope env)
            bool catch_env_pushed = false;         // handler entry pushed the catch variable's scope env
            const environment* catch_env = nullptr;   // that env, which an error leaving the handler pops with the scopes inside it
            std::optional<script_exception> saved_exception;
            std::optional<script_value> saved_exception_value;
            uint64_t saved_catch_var_id = 0;
            bool saved_unwinding = false;
            bool in_catch = false;
            size_t stack_size = 0;
            size_t iter_size = 0;
            size_t pending_size = 0;
            int call_depth = 0;                    // the depth at the try: the handler restores it
            std::shared_ptr<environment> entry_env;
            std::shared_ptr<caught_error_scope> caught_scope;   // the handler's bound error: its thrown value dies with the record
            const std::vector<std::string>* clause_types = nullptr;   // typed clauses only (op_try_types): what the handler takes
            size_t trace_leaves_below = SIZE_MAX;   // trace_leaves_through's sum under the owner frame, which cannot change while the record lives
        };
        side_list<try_record> try_records_;
        void release_catch_variable(frame& f, const try_record& rec);
        void release_loops(frame& f, size_t base);
        // ahead of a frame's push onto the try, iteration or counted-loop stack: its first one takes the sizes its pop truncates the three to,
        // while nothing of its own is on them
        JAI_FORCEINLINE void note_side_push(frame& f) noexcept { if (!f.side_bases_saved) [[unlikely]] { save_side_bases(f); } }
        void save_side_bases(frame& f) noexcept;
        void pop_frame_side_state(frame& f);
        // a caller's local in components a T& of `callee` binds as the vector they make, until the callee's frame ends (bind_split_local)
        struct split_binding { const frame* callee; frame* caller; size_t first_slot; script_value vector; };
        std::vector<split_binding> split_bindings_;
        JAI_NOINLINE bool bind_split_local(const expression* argument, const parameter& param, frame& callee, const chunk& body, frame* caller);
        void return_split_locals(const frame& callee);
        JAI_NOINLINE size_t end_native_window(frame& f, size_t iter_base);
        void kill_unwound_try_locals(frame& f, size_t handler_ip);
        void kill_escaped_catch_locals(frame& f, size_t handler_ip);
        void pop_scopes_through(const environment* scope);
        // C++'s category of an argument's, a capture's or a return's source expression (detail::classify_source)
        uint8_t source_class(const expression* e);
        bool argument_skips_copy(const chunk* caller_code, const call_site& site, size_t i, const script_value& arg);

        struct iter_state {
            JAI_FORCEINLINE iter_state() noexcept {}   // each loop's entry builds one: the members' own initializers, no zero fill of the whole first
            std::optional<script_value> container;
            std::shared_ptr<class_definition> pair_class;   // a plain loop variable's pair over a map
            type_info_ptr map_value_type;                    // a by-reference entry's store converts to it
            size_t index = 0;
            script_map::iterator map_it{};
            const variable_decl* key_decl = nullptr;    // a map binding's names for its value step (below), placed so the zero fill stays one run
            const variable_decl* item_decl = nullptr;
            bool is_map = false;
            bool map_started = false;  // map_it names the entry the last step bound: the next step advances past it
            bool is_string = false;    // chars by value, like s[i]
            bool is_utf8 = false;      // a utf8_string: characters by value, like u[i]
            bool char_passes = false;  // a string's slotted variable that holds no object: nothing sees a pass of it end (iter_end_pass)
            bool env_pushed = false;   // slotted loop vars skip the iteration scope env
            // a value step: a by-value variable over a typed array of a scalar or a string takes each element's copy (copy_bind_admits), and
            // a map binding's two names (key_decl, item_decl) the entry's key and value, by value as their declarations would and by reference
            // (spelled_reference) while the loop's proof holds (detail::range_for_binds_values), its views of them re-aimed where it does not;
            // bound_values: the last step bound the names (the miss lever declines one)
            bool value_binds = false;
            bool spelled_reference = false;
            bool bound_values = false;
            bool untyped_table = false;   // cursor_table is untyped: a value step asks untyped_element_lands of each element
            // a region's walk whose steps the schedule follows (note_walked_element): the general step, or by rows the armed one, which has its
            // cursor_table and value_binds from reg_iter_noted alone
            bool notes_elements = false;
            bool notes_by_rows = false;
            // A slotted by-reference loop variable: its slot is cleared when the loop ends
            // (normal exit, break, or an unwind caught in `owner`), so no element cursor
            // outlives its loop - a later parallel region over the same array must not see
            // a live reference the program can no longer name
            size_t slot = SIZE_MAX;
            const frame* owner = nullptr;
            std::shared_ptr<coroutine_handle> coroutine;   // set = coroutine-driven range-for
            // a slotted loop variable's frame and slot: the loop's interior holds that slot and the ones above it, which die before
            // the range when a return, an unwind or an abandoned coroutine leaves the loop
            const frame* body_frame = nullptr;
            uint32_t first_slot = UINT32_MAX;
            const environment* scope = nullptr;   // an environment loop variable's scope (env_pushed), which dies before the range
            // a slotted by-reference loop over an array whose steps iter_cursor_step takes: the array's node (the container pins it) and
            // the constraint the general step gives its element references, read once from the container's tag
            script_array* cursor_table = nullptr;
            type_info_ptr cursor_constraint;
            // a register frame's loop over a string's chars: the header its first char landed under, which every later one takes (zero:
            // none landed yet, or this loop's variable is not one the step lands)
            uint64_t char_word = 0;
        };
        side_list<iter_state> iter_states_;

        // Suspended-fiber state stored opaquely on a coroutine_handle (frames+ip+stack model,
        // not the interpreter's AST continuation replay). Defined in vm_backend.cpp.
        struct vm_coroutine_state;
        struct vm_run_state;   // a suspendable run's own copy of every member below that execution changes (swap_run_state)
        coroutine_handle* active_coroutine_ = nullptr;
        bool yielding_ = false;


        bool has_custom_binary_ops_ = false;
        const detail::engine_operator_table* operator_table_ = nullptr;   // engine-owned flat dispatch
        std::function<std::shared_ptr<class_definition>(const std::string&)> class_lookup_;

        std::chrono::nanoseconds execution_budget_{std::chrono::seconds(5)};
        std::chrono::steady_clock::time_point execution_deadline_{};
        uint64_t inside_until_ = 0;   // while the coarse clock reads less, the deadline has not passed (detail::host_ticks_inside)
        frame host_frame_;   // the caller of a function C++ calls while no script runs: never entered
        uint32_t budget_tick_ = 0;
        bool budget_active_ = false;
        // the run state a debugger's evaluation saved (begin_debug_evaluation), innermost last: while one runs its deadline holds
        struct debug_evaluation_save {
            std::optional<script_exception> exception;
            std::optional<script_value> exception_value;
            std::vector<stack_frame> trace;
            std::optional<error_propagator> run_error;
            detail::nested_failure nested;
            uint64_t catch_var = 0;
            bool unwinding = false;
            bool trace_captured = false;
            bool terminal = false;
            bool cleanup_armed = false;   // an overrun's cleanup state, the evaluation's own
            bool cleanup_spent = false;
            bool budget_active = false;
            std::chrono::nanoseconds budget{};
            std::chrono::steady_clock::time_point deadline{};
        };
        std::vector<debug_evaluation_save> debug_evaluations_;
        int current_call_depth_ = 0;

        // Execution-limit state (terminal-error latch). Engine-less fallback storage;
        // prepare_for_execution repoints limits_ at the engine's per-engine instance so
        // reentrant executes share it and terminal errors cross the reentrant boundary.
        detail::execution_limits local_limits_;
        detail::execution_limits* limits_ = &local_limits_;

        detail::operator_ids ops_;

        // a compound kind's operator method (compound_and -> operator&)
        uint64_t compound_kind_symbol(uint32_t kind) const noexcept {
            switch (kind & compound_kind_mask) {
                case compound_minus: return ops_.minus;
                case compound_star: return ops_.star;
                case compound_slash: return ops_.slash;
                case compound_percent: return ops_.percent;
                case compound_and: return ops_.ampersand;
                case compound_or: return ops_.pipe;
                case compound_xor: return ops_.caret;
                case compound_shl: return ops_.left_shift;
                case compound_shr: return ops_.right_shift;
                default: return ops_.plus;
            }
        }
        // a op= b, or a desugared ++/-- (the compound's kind and flags), on an object through its class's in-place operator
        // (detail::object_operator_in_place); nullopt for any other target
        std::optional<checked_result<script_value>> compound_in_place(const script_value& target, uint32_t kind, const script_value& right) {
            if (target.deref().raw_storage_index() != script_value::TYPEID_OBJECT) [[likely]] { return std::nullopt; }
            const detail::incdec_form form = !(kind & compound_flag_incdec) ? detail::incdec_form::none
                                             : (kind & compound_flag_old_result) ? detail::incdec_form::postfix : detail::incdec_form::prefix;
            return object_operator_in_place(target.deref(), compound_kind_symbol(kind), right, form);
        }
        uint64_t this_id_ = 0;
        uint64_t subscript_op_id_ = 0;
        uint64_t assign_operator_id_ = 0;
        uint64_t to_string_id_ = 0;
        uint64_t to_bool_id_ = 0;
        uint64_t eq_method_id_ = 0;
        uint64_t builtin_push_id_ = 0;   // "push" (the array-push inline fast path)
        uint64_t builtin_has_id_ = 0;    // "has" (the map-has inline)
        uint64_t coroutine_handle_type_id_ = 0;
        uint64_t next_id_ = 0;
        uint64_t handle_reset_id_ = 0;
        uint64_t done_id_ = 0;
        uint64_t advance_id_ = 0;
        uint64_t result_id_ = 0;
        uint64_t class_definition_type_id_ = 0;
        uint64_t hot_reload_migrate_id_ = 0;
        base_type_symbols base_type_ids_;   // scalar_member_message spellings, interned at init
        detail::arity_count_symbols arity_count_ids_;   // arity text count spellings, interned at init

        builtin_method_registries builtins_;

        struct expr_chunk_cache_entry {
            std::shared_ptr<chunk> compiled;
            expression_ptr pin;
        };
        std::unordered_map<node_unit_key, expr_chunk_cache_entry, node_unit_hash> expr_chunk_cache_;
        std::unordered_map<const expression*, expr_chunk_cache_entry> parallel_expr_chunks_;   // a worker's precompiled construction expressions
        struct decl_chunk_cache_entry {   // a namespace's variable declaration as a one-declaration program
            std::shared_ptr<chunk> compiled;
            declaration_ptr pin;
        };
        std::unordered_map<node_unit_key, decl_chunk_cache_entry, node_unit_hash> decl_chunk_cache_;

        void arm_execution_deadline();
        bool execution_budget_exhausted();
        // Combined limit check at loop back-edges / call entry (budget tick + the memory
        // cap's live count) and its cold raise twin. KEEP BYTE-PARALLEL with the interpreter.
        JAI_FORCEINLINE bool execution_limit_exhausted() {
            if (budget_tick_ < 1023 && !limits_->memory_tripped()) [[likely]] { ++budget_tick_; return false; }
            return execution_limit_exhausted_slow();
        }
        bool execution_limit_exhausted_slow();
        error_propagator execution_limit_failure();
        // Statement-boundary edge detection + hook fire; out of line so run_dispatch's
        // Debug frame stays flat (JAI_MAX_CALL_DEPTH path). Called only when armed.
        bool debug_statement_boundary(frame& f);   // false: a watch evaluation reached script code (op_status failed, pending_error_ set)
        void debug_stop_at(const ast_node* node);   // a statement the backend runs outside any chunk (a namespace's class)

        // the compiled body of a function object, cached per (body, unit): the unit is the function's own
        std::shared_ptr<chunk> compile_unit(const std::vector<declaration_ptr>& declarations);   // a program's top level
        std::shared_ptr<chunk> saved_unit(const std::vector<declaration_ptr>& declarations, std::shared_ptr<void>& compiled_slot);
        void unit_to_registers(chunk& unit);
        std::shared_ptr<chunk> chunk_for_body(std::string_view name,
                                              const std::vector<parameter>& params,
                                              const std::shared_ptr<block_stmt>& body,
                                              size_t local_count, unit_stamp unit);
        bool translate_body(chunk& general, std::string_view name, const std::vector<parameter>& params, bool allow_inline = false);
        void read_consts_again(chunk& body);
        reg_translation register_form(chunk& general, const std::vector<parameter>& params, bool allow_inline, reg_form form, const reg_observation* seen);
        std::shared_ptr<chunk> compile_body(std::string_view name, const std::vector<parameter>& params, const std::shared_ptr<block_stmt>& body, size_t local_count);
        // a script function's body chunk: its declaration's shared cache, which only a backend outside a parallel region fills
        // what the function cached, but code gone stale (drop_outdated_code), whose plan is gone with it: an entry by plan declines by that
        static JAI_FORCEINLINE chunk* code_of(const script_defined_function& function) noexcept {
            auto* const code = static_cast<chunk*>(function.backend_body_cache.get());
            return code && !code->outdated ? code : nullptr;
        }
        std::shared_ptr<chunk> body_chunk_of(const script_defined_function& function, const class_definition* member_class = nullptr);
        std::vector<parameter> converted_parameters(const std::vector<parameter>& declared, const std::vector<uint64_t>& ids) const;
        std::shared_ptr<chunk> converted_code(const std::vector<parameter>& declared, const std::vector<uint64_t>& ids, const std::shared_ptr<block_stmt>& body, size_t local_count, unit_stamp unit, class_definition* access_class, bool captures_this);
        std::shared_ptr<function_decl> entered_declaration(const std::shared_ptr<function_decl>& decl, size_t argc, const source_location* constructor_origin = nullptr);
        const script_defined_function* entered_function(const script_defined_function& whole, size_t argc);
        const chunk* body_chunk_compiled_here(const script_defined_function& function) const;   // a region chunk's own compile of a body, else null

        checked_result<void> run(frame& entry);
        op_status run_entry(frame& entry);
        JAI_NOINLINE bool run_caught(frame*& fp, size_t records_base, const script_exception& e);
        JAI_NOINLINE bool run_caught_native(frame*& fp, size_t records_base, const std::exception& e);
        JAI_NOINLINE void run_escaping(frame*& fp, size_t records_base);
        op_status run_dispatch(frame*& fp, const size_t records_base);
        enum class callback_from : uint8_t { start, step, throwing };
        JAI_NOINLINE op_status run_reg_callback_entry(frame& entry, size_t records_base, callback_from from, const reg_insn* left = nullptr);
        bool callback_stands(const builtin_callee& callee, const call_record& rec) const noexcept;
        // A script function called from C++, entered by its plan over the arguments: general, nothing changed and the general entry takes the
        // call; refused, pending_error_ is the call's
        enum class host_entry : uint8_t { general, entered, refused };
        host_entry enter_from_host(const script_defined_function& function, const callback_arguments& args);
        JAI_NOINLINE checked_result<script_value> call_back_afresh(builtin_callee& callee, const callback_arguments& args);
        checked_result<script_value> run_callback(call_record& rec);   // inline in reg_loop.cpp; another file runs what it entered by run_entered
        JAI_NOINLINE checked_result<script_value> run_entered();
        JAI_NOINLINE checked_result<script_value> finish_callback(call_record& rec, op_status status);
        script_value take_callback_result(call_record& rec);
        struct dispatch_ctx { frame** fp; size_t records_base; };
        template <bool Hooked> op_status run_dispatch_loop(dispatch_ctx& ctx);   // Hooked: debugger / reference / parallel worker loop
        template <bool Hooked> op_status run_reg_loop(dispatch_ctx& ctx);        // Unified 4-byte register VM loop (reg_loop.cpp)
        // frame::standing's deopted. The low bits count the times a local boxed on demand sent the frame out since a poll last found it: it asks for its
        // registers where the dispatcher next takes it, no op run since, and past the limit it stays. A kind exit and a refused attempt stay at once.
        // The next poll lets a frame that stays ask once more
        static constexpr uint8_t k_reg_box_limit = 4;
        static constexpr uint8_t k_reg_polled = 0x20;   // general ops ran since it left: it comes back where nothing waits on its operands
        static constexpr uint8_t k_reg_laid = 0x40;     // it left from its registers: the loop constants stand below its operands, and its probes' words hold
        static constexpr uint8_t k_reg_stays = 0x80;
        bool reg_slots_plain(frame& f, const reg_chunk& rc) noexcept;
        void poll_reg_frames() noexcept;
        const reg_chunk* left_form(const frame& f) const noexcept;
        void leave_form(frame& f, uint8_t how) noexcept;
        void drop_registers(frame& f, uint8_t how) noexcept;
        void drop_constants(frame& f, const reg_chunk& left);
        static bool reg_far_read(script_value& to, const script_value& from) noexcept;
        bool reg_far_settle(frame& f, const reg_insn* pc) noexcept;
        void reg_far_exit(frame& f, const reg_insn* pc);
        void attach_reg_frame(frame& f, const reg_chunk* form = nullptr);   // null: the form its calls enter, or past the body's start the general one
        void resume_reg_frame(frame& f);
        void deopt_reg_boxed_slot(const script_value& storage) noexcept;
        void vary_next_poll() noexcept;
        // A hot body, at its polls: watched for one interval in a form that notes what its values of no
        // proven kind hold, then translated again with those kinds, each behind a guard (reg_form::observed). A value of another kind leaves for
        // the stack's form at the instruction that met it, which a poll lets back into the general one; k_observed_leaves of them retire the form, and
        // after k_watches the body stays general
        static constexpr uint32_t k_observed_body_limit = 2048;   // instructions: a longer body is not translated again
        static constexpr uint8_t k_observed_leaves = 8, k_watches = 3;
        // a body is watched once its loop ran so many general words for each of its instructions: translating it twice costs some 400 cycles an
        // instruction, and a general word some 5 more than the typed one, so a wrong guess never costs more than the loop had lost already
        static constexpr uint32_t k_words_that_pay = 80;
        void range_polled(frame& f, uint32_t step_ip);
        bool observe_loop(frame& f, uint32_t pc);
        void install_form(chunk& body, const std::shared_ptr<reg_chunk>& form) noexcept;
        void observed_form_left(frame& f, const reg_chunk& form) noexcept;
        uint8_t kinds_held(const script_value& v) const noexcept;
        // The other header a number of the kind may stand under for a form's guarded reads: a var's in an observed one, else the kind's own again
        JAI_FORCEINLINE uint64_t loose_word(bool observed, size_t kind) const noexcept { return observed ? word_of_kind_[k_var_stamp] ^ kind : word_of_kind_[kind]; }
        void note_seen(const reg_chunk& rc, const reg_extended_op& x, const script_value& held) const noexcept;
        // An observed form holds a var's slot under its kind's own stamp: whatever reads the slot's header past the form's words finds a var's
#ifndef NDEBUG
        bool observed_slots_stand(const frame& f) const noexcept;
#endif
        bool holds_observed(const frame& f, const script_value& slot) const noexcept;
        uint8_t observed_storage(const frame& f, size_t slot) const noexcept;   // the kind the frame's form holds the local raw under; none: a null's
        // a map walk's names by value: the entry's halves are of the kinds the form holds them under, and once they landed they stand under those
        bool halves_stand(const frame& f, const iter_state& state, const script_map::value_type& entry) const noexcept;
        void hold_halves(frame& f, const iter_state& state) noexcept;
        void push_operand(const frame& f, uint8_t reg, bool copied);
        void observed_slot_lent(frame& f, const script_value& held) noexcept;   // to a debugger, which may write a value of any kind there
        bool leave_for_session(frame& f, uint32_t pc);
        void set_frame_form(chunk::frame_form& form, const chunk& body, uint8_t return_conv);
        struct lean_entry_plan;
        JAI_NOINLINE const lean_entry_plan* shorter_method_plan(const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& whole, size_t argc, bool settled = false);
        JAI_NOINLINE const lean_entry_plan* reg_constructor_plan(const std::shared_ptr<script_class_definition>& cls, const std::shared_ptr<function_decl>& ctor,
                                                                 const std::shared_ptr<environment>& definition_env, size_t argc);
        std::vector<std::weak_ptr<lean_entry_plan>> method_plans_;   // this backend's: refresh_frame_forms finds a body's
        void refresh_frame_forms(const chunk& body);
        static void scrub_reg_caches(reg_chunk* rc, bool leaves) noexcept;
        static void forget_site_row(reg_chunk* rc, uint32_t site) noexcept;
        static void forget_site_row(const chunk& body, uint32_t site) noexcept;   // in every register form of it
        void keep_worker_callee(const frame& f, const call_site& site, worker_chunk_env_cache::call_ic&& found);
        void keep_native_callee(const frame& f, const call_site& site, const strong_ptr<script_function_node>& callee);
        static size_t forget_outdated_callees(reg_chunk& rc, const std::vector<const chunk*>& outdated) noexcept;
        void retire_site_callee(const frame& f, const call_site& site);
        void own_waiting_callees(side_list<pending_callee>& waiting, const frame& f) noexcept;
        static void scrub_reg_caches(const chunk& body, bool leaves = true) noexcept;   // every register form of it. leaves: its leaves are calls again too
        // Every register chunk this engine's backends translated and something still holds (translate_body lists each one, a worker's
        // into the engine's own backend; one leaves when its last holder lets it go), so a class change reaches every site that can run
        // again whatever holds its chunk: a cache, a constructor's row or a retired one, a closure's form, a function object, a frame
        struct reg_chunk_list;
        std::shared_ptr<reg_chunk_list> live_reg_chunks_;
        void list_reg_chunk(const std::shared_ptr<reg_chunk>& a_code);
        // a slow path cached an answer in a site since the last class change: the next change walks the list (forget_class_sites)
        bool class_sites_warm_ = false;
        // the frame's register chunk, for a slow path to cache its answer in: no site is written through any other door
        reg_chunk& warm_sites(frame& f) noexcept {
            class_sites_warm_ = true;
            return const_cast<reg_chunk&>(*f.reg);
        }
        // what a slow path reads as it starts and compares before it caches a class's answer: a class that changed since, in script
        // the slow path itself ran, leaves the site as it is
        uint64_t layout_serial() const noexcept { return layout_gen_ ? *layout_gen_ : 0; }
        void forget_class_sites() noexcept;
        static size_t forget_class_sites(reg_chunk& rc) noexcept;
        bool class_sites_cold() const noexcept;
        bool resolve_reg_inline_candidate(const chunk& caller, uint32_t site_idx, uint32_t argc, bool is_method, reg_inline_candidate& out);
        // the method name_id of cls as every object of cls answers it: no field, static, accessor or C++ base takes the name; null: it is not so plain
        const script_method_dispatch* reg_method_of(const class_definition* cls, uint64_t name_id) const;
        // the value a method's or an operator's name has for cls's objects: the class's own, and on a worker its region's copy of it (null: not pinned)
        const script_value* method_value_of(const class_definition* cls, uint64_t name_id) const noexcept;
        // the scope class code runs in: the program's, a worker's region's own (null: the region pins no class)
        environment* class_code_scope() const noexcept;
        bool frameless_construction(uint64_t name_id, size_t argc, environment& scope, reg_inlined_new& out);
        std::shared_ptr<script_class_definition> program_constructor(uint64_t name_id, environment* scope) const;
        JAI_NOINLINE bool reg_inlined_construct(frame& f, uint16_t row_index, uint8_t at);
        bool reg_names_no_member(const class_definition* cls, uint64_t name_id, bool a_static_method = false) const;   // a_static_method: but a static method
        type_info_ptr declared_type_of(const expression* e, const class_definition* member_class) const;
        std::shared_ptr<class_definition> declared_script_class(const type_info* declared) const;
        bool reg_inline_answers(const reg_inline_site& site, const class_definition* cd);
        JAI_NOINLINE bool reg_guard_subclass(frame& f, uint16_t site_index, const class_definition* cd);
        JAI_NOINLINE const script_value* reg_inlined_name(frame& f, uint16_t row_index);
        JAI_NOINLINE bool reg_inlined_array(frame& f, const reg_insn* pc, script_value* slots, class_instance* inst);
        JAI_NOINLINE const reg_insn* reg_inlined_element(frame& f, const reg_insn* pc, script_value* slots);
        void reg_element_fault(frame& f, const reg_insn* pc, uint64_t index, size_t size);
        static size_t invalidate_reg_inline_sites(reg_chunk& rc, bool by_name, uint64_t name_id, bool class_only) noexcept;
        void invalidate_inline_sites_by_name(uint64_t name_id) noexcept;
        void invalidate_all_inline_sites() noexcept;
        static const class_definition* reg_site_receiver_class(const script_value& obj) noexcept;
        JAI_NOINLINE op_status exec_reg_stack_op(frame& f, uint32_t source_ip, uint16_t aux);
        JAI_NOINLINE op_status reg_iter_edge(frame& f, const reg_extended_op& x);
        JAI_NOINLINE op_status reg_iter_entry(frame& f, const reg_extended_op& x);
        JAI_NOINLINE op_status exec_reg_get_static(frame& f, uint8_t dst, uint32_t source_ip);
        JAI_NOINLINE op_status exec_reg_this(frame& f, uint8_t dst, uint32_t source_ip);
        JAI_NOINLINE bool reg_this_reference(frame& f, const reg_insn* pc);
        JAI_NOINLINE op_status exec_reg_bin_vv_slow(frame& f, uint32_t source_ip, uint8_t dst, uint8_t lhs, uint8_t rhs, uint32_t tok);
        JAI_NOINLINE bool reg_vector_binary(const reg_insn* pc, script_value* slots, uint32_t operand_base) const;
        JAI_NOINLINE int reg_math_compound(const reg_insn* pc, script_value& target, script_value& right, uint8_t at, uint32_t kind) const;
        JAI_NOINLINE bool reg_append_text(const frame& f, const reg_insn* pc, const strong_ptr<script_string>& text);
        JAI_NOINLINE bool reg_text_added(const script_value* text, script_value& right);
        JAI_NOINLINE int reg_join_texts(frame& f, const reg_insn* pc, uint8_t dst, uint8_t lhs, uint8_t rhs, uint32_t operand_base, uint32_t words);
        JAI_NOINLINE op_status exec_reg_cmp_vv(frame& f, uint32_t source_ip, uint8_t lhs, uint8_t rhs, uint8_t cmp_op, bool& out_res);
        JAI_NOINLINE op_status exec_reg_field_get_slow(frame& f, uint32_t source_ip, uint8_t dst, uint16_t ic_idx);
        struct reg_path_place;
        const script_value* reg_path_walk(const script_value& root, const script_value* slots, const reg_ic_site* link, reg_path_place* place, const reg_ic_site** stuck, const class_definition** stuck_class) const;
        const script_value* reg_path_entry(const script_value& container, const script_value* slots, const reg_ic_site& link, reg_path_place* place) const;
        const script_map::value_type* reg_entry(const script_map& map, const script_value& key) const;
        JAI_NOINLINE const script_map::value_type* reg_entry_any(const script_map& map, const script_value& key) const;
        bool reg_entry_compound(script_value& entry, const script_value& right, uint8_t kind);
        const script_value* reg_path_end(const script_value& root, const script_value* slots, const reg_ic_site* link, reg_path_place& place, bool elements = false) const noexcept;
        bool reg_path_root_stays(const frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& first) const noexcept;
        int reg_field_path(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        bool reg_field_path_lean(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        int reg_field_path_any(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        int reg_component_read(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        int reg_vec_words(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        int reg_vec_words_walked(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site);
        template <bool Stores> const script_value* reg_vec_near(const frame& f, const script_value* slots, const reg_ic_site& site, size_t kind) const noexcept;
        template <bool Stores> const uint8_t* reg_vec_found(const frame& f, const script_value* slots, const reg_ic_site& site, size_t kind, const script_value*& at) const noexcept;
        const uint8_t* reg_vec_walked(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site, size_t kind, const script_value*& at);
        bool reg_vec_put(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site);
        bool reg_vec_put_walked(frame& f, const reg_insn* pc, const script_value* slots, const reg_ic_site& site);
        int reg_path_land(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_value* field, int64_t bits, uint64_t hdr);
        int reg_path_land_over_root(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_value* field, int64_t bits, uint64_t hdr);
        int reg_path_lets_go(frame& f, const reg_insn* pc, const reg_ic_site& first);
        int reg_path_land_placed(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const reg_path_place& place);
        int reg_path_land_element(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& site, const script_array& node, size_t at);
        const script_value* reg_path_warmed(frame& f, const reg_insn* pc, const script_value& root, const script_value* slots, reg_path_place& place);
        bool reg_path_place_store(const reg_path_place& place, script_value& v, uint8_t how, bool popped);
        static const chunk& reg_source_of(const frame& f, const reg_insn* pc) noexcept;
        const script_value* reg_path_root(const frame& f, const script_value* slots, const reg_ic_site& first) const noexcept;
        int reg_field_path_set(frame& f, const reg_insn* pc, script_value* slots);
        bool reg_element_store(const script_array* node, size_t at, const script_value& v, uint8_t how) const noexcept;
        bool reg_this_field_widens(const frame& f, uint32_t slot, script_value& cell, const script_value& v) const noexcept;
        bool reg_component_store(const reg_path_place& place, const script_value& v, uint8_t how) const noexcept;
        bool reg_field_path_set_lean(frame& f, const reg_insn* pc, script_value* slots);
        int reg_field_path_set_any(frame& f, const reg_insn* pc, script_value* slots);
        bool reg_path_declares_float(const frame& f, const reg_insn* pc, const reg_ic_site& first) const noexcept;
        int reg_field_path_store(frame& f, const reg_insn* pc, script_value* slots, const reg_ic_site& first);
        bool reg_field_path_convert(frame& f, const reg_insn* pc, script_value& cell, const script_value& value, const reg_ic_site& first);
        bool reg_store_handle(frame& f, uint32_t source_ip, script_value& cell, const script_value& value);
        JAI_NOINLINE op_status exec_reg_field_path_slow(frame& f, uint8_t dst, uint16_t ic_idx);
        op_status reg_field_init(frame& f, uint32_t source_ip, uint8_t value);
        script_value* reg_member_compound(frame& f, uint32_t source_ip, const script_value& object, const script_value& current, const script_value& right, uint32_t kind);
        int reg_arr_compound(frame& f, const reg_insn* pc, script_value* slots, bool in_place);
        int reg_map_compound(frame& f, const reg_insn* pc, script_value* slots, const script_value& map);
        script_value* reg_member_store_cell(frame& f, uint32_t source_ip, const script_value& object, const script_value& value);
        const detail::host_member_lane* reg_host_member(const frame& f, uint32_t source_ip, const script_value& object, bool stores, void*& address);
        bool reg_host_member_read(const frame& f, uint32_t source_ip, const script_value& object, script_value& read);
        bool reg_host_member_store(const frame& f, uint32_t source_ip, const script_value& object, const script_value& value);
        std::optional<op_status> reg_call_host_method(frame& f, uint32_t call_ip, size_t op_top);
        bool reg_store_scalar(script_value& local, script_value& value);
        JAI_NOINLINE bool reg_scalar_rows(script_value* at, uint32_t form, uint32_t row);
        JAI_NOINLINE bool reg_dynamic_cast(frame& f, uint16_t node, script_value& v);
        bool reg_ref_store(frame& f, uint32_t source_ip, uint8_t at);
        bool reg_ref_store_element(const frame& f, uint32_t slot, const script_value& value) const;
        bool reg_this_store_object(frame& f, uint32_t source_ip, uint8_t at);
        bool reg_handle_returns(script_value& v, const type_info_ptr& declared);
        static bool reference_ends_nothing(const script_value& reference) noexcept;
        bool reg_receiver_named(const reg_call_site& cs, const reg_call_runtime& rt, script_value& receiver);
        bool reg_map_entry(const script_value& map, const script_value& key, uint8_t receiver_rule, const script_map::value_type*& entry) const;
        static bool reg_capture_settled(const frame& f, const vm_instruction& capture, uint8_t form, const script_value& v) noexcept;
        JAI_NOINLINE op_status exec_reg_arr_get_slow(frame& f, uint32_t source_ip, uint8_t dst, uint8_t arr_reg, uint8_t idx_reg);
        script_value* reg_row_cell(const frame& f, const reg_name_row& row) const noexcept;
        const script_value* reg_program_cell(frame& f, uint16_t row_index);
        script_value* kept_cell(const frame& f, const reg_kept_cell& kept, const environment& scope) const noexcept;
        uint64_t rested_on(uint8_t rests) const noexcept;
        void keep_cell(reg_kept_cell& kept, uint64_t name_id, script_value* cell, uint8_t rests = 0) noexcept;
        JAI_NOINLINE bool share_named_argument(const frame& caller, const call_site& site, size_t i, script_value& bound) const;
        JAI_NOINLINE const script_value* chain_root(const frame& caller, const call_site& site, size_t i, const expression* root) const;
        JAI_NOINLINE void keep_named_argument(const frame& caller, const call_site& site, size_t i, uint64_t name, const script_value* bound);
#ifndef NDEBUG
        const script_value* walked_name_cell(const reg_name_row& row, const environment& scope) const;
#endif
        const script_value* reg_name_value(const frame& f, const reg_name_row& row) const noexcept;
        JAI_NOINLINE const script_value* reg_name_container(const frame& f, uint16_t row) const noexcept;
        JAI_NOINLINE op_status reg_load(frame& f, uint32_t source_ip, uint8_t dst);
        JAI_NOINLINE void reg_clear_held(frame& f) noexcept;
        JAI_NOINLINE const script_value* reg_hold(frame& f, uint8_t h);
        JAI_NOINLINE const script_value* reg_hold(frame& f, const reg_insn* pc);
        JAI_NOINLINE static void reg_unhold(const reg_chunk& code, uint32_t pc) noexcept;
        JAI_NOINLINE void reg_hold_name(frame& f, uint16_t row_idx) noexcept;
        JAI_NOINLINE op_status exec_reg_get_name_slow(frame& f, uint32_t source_ip, uint8_t dst, uint16_t row_idx);
        script_value* reg_static_named(frame& f, uint32_t source_ip, uint16_t row_idx);
        void reg_keep_name(frame& f, uint32_t source_ip, uint16_t row_idx, script_value* named);
        script_value* reg_named_cell(frame& f, uint32_t source_ip, uint16_t row_idx);
        std::optional<script_value*> static_name_cell(class_definition& cls, uint64_t name_id, bool writes) const;
        script_value* qualified_name_cell(const frame& f, const member_expr* name, bool writes) const;
        bool reg_callee_unscoped(frame& f, const call_site& site) noexcept;
        int reg_write_variable(frame& f, uint32_t source_ip, const reg_insn* pc);
        script_value* named_cell(const frame& f, const vm_instruction& ins, script_value& named, const script_value& v, bool& element);
        JAI_NOINLINE bool reg_write_number(frame& f, const vm_instruction& ins, const script_value& named, script_value& v, bool used);
        const reg_kind_exit& reg_exit_of(const frame& f) const;
        uint8_t reg_operand_position(const frame& f, uint8_t dst) const;
        JAI_NOINLINE uint32_t reg_guard_exit(frame& f);
        JAI_NOINLINE bool reg_getter_exit(frame& f, uint32_t pc) noexcept;
        bool reg_leaves_ahead(frame& f, const script_value& slot) noexcept;
        JAI_NOINLINE bool reg_mov_same_type(frame& f, const reg_insn& word) noexcept;
        JAI_NOINLINE op_status reg_leaf_exit(dispatch_ctx& ctx, frame& leaf, bool rows);
        bool reg_leaf_learns(frame& leaf);
        frame& reg_leaf_push(dispatch_ctx& ctx, frame& caller);
        op_status reg_leaf_probes(frame& f);
        JAI_NOINLINE script_value::object_holder* reg_leaf_receiver(frame& f, script_value& recv, uint16_t site);
        JAI_NOINLINE bool reg_leaf_reference(frame& f, const reg_insn* pc);
        static JAI_FORCEINLINE void reg_own_this(frame& f, const script_value* kept) noexcept {   // where r_guard_class kept it; a layout move since then has unbound every frame
            if (f.this_inst) { f.this_inst = reinterpret_cast<class_instance*>(static_cast<uintptr_t>(kept[0].unchecked_payload_bits())); }
            f.this_cd = reinterpret_cast<const class_definition*>(static_cast<uintptr_t>(kept[1].unchecked_payload_bits()));
        }
        JAI_NOINLINE int reg_leaf_element(frame& f, const reg_insn* pc, const script_value* lent);
        JAI_NOINLINE void reg_land_guarded(frame& f, script_value& value, uint8_t dst, uint8_t want);
        JAI_NOINLINE op_status reg_guarded_load(frame& f, uint32_t source_ip, uint8_t dst, uint8_t want);
        JAI_NOINLINE op_status reg_guarded_index(frame& f, uint32_t source_ip, uint8_t dst, uint8_t arr_reg, uint8_t idx_reg, uint8_t want);
        JAI_NOINLINE void reg_leave_registers(frame& f, uint32_t resume_ip, uint16_t depth);
        JAI_NOINLINE void reg_leave_consts(frame& f, uint32_t pc);
        JAI_NOINLINE bool reg_exit_leaves(frame& f, const reg_extended_op& x);
        void reg_name_result(const frame& f, uint32_t read_ip, script_value& result);
        // a value under `header` is of the kind a site predicted: that kind's canonical word, or under k_kind_int_storage an int's storage
        bool reg_kind_holds(uint64_t header, uint8_t want) const noexcept { return (header & mask_of_kind_[want]) == word_of_kind_[want]; }
        JAI_NOINLINE bool reg_lands_named_value(const frame& f, uint32_t after, uint8_t dst, uint8_t want);
        JAI_NOINLINE bool reg_result_exit(frame& f, uint8_t dst, uint8_t want);
        JAI_NOINLINE void reg_result_landed(frame& f, uint8_t dst, uint8_t want);
        JAI_NOINLINE op_status exec_reg_ret_s(dispatch_ctx& ctx, uint32_t source_ip, uint8_t reg_idx, bool& entry_done);
        JAI_NOINLINE op_status exec_reg_ret_v(dispatch_ctx& ctx, uint32_t source_ip, uint8_t reg_idx, uint8_t mode, bool do_convert, bool& entry_done);
        JAI_NOINLINE op_status exec_reg_ret_void(dispatch_ctx& ctx, uint32_t source_ip, bool& entry_done);
        JAI_NOINLINE op_status exec_reg_halt(dispatch_ctx& ctx, uint32_t source_ip, bool& entry_done);
        JAI_NOINLINE op_status exec_reg_probe_direct_slow(frame& f, uint16_t cs_idx);
        JAI_NOINLINE op_status exec_reg_probe_member_slow(frame& f, uint16_t cs_idx, uint8_t recv_reg);
        void reg_keep_function_field(frame& f, uint16_t cs_idx, class_definition* cd);
        JAI_NOINLINE op_status exec_reg_call_direct_slow(frame& f, const reg_chunk* caller_rc, uint16_t cs_idx, uint8_t arg_base);
        JAI_NOINLINE op_status exec_reg_call_method_slow(frame& f, const reg_chunk* caller_rc, uint16_t cs_idx, uint8_t arg_base);
        void reg_keep_method(frame& f, uint16_t cs_idx, uint8_t kind, const class_definition* cd, chunk* callee_body, uint64_t classes_at);
        JAI_NOINLINE op_status exec_reg_call_builtin_slow(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg);
        JAI_NOINLINE op_status exec_reg_call_builtin_typed(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg);
        JAI_NOINLINE op_status exec_reg_call_builtin_tiers(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg);
        JAI_NOINLINE op_status reg_builtin_direct(frame& f, const reg_chunk* caller_rc, uint16_t bs_idx, uint8_t arg_reg, bool& called);
        JAI_FORCEINLINE void reg_land_returned_call(frame& f, uint32_t call_ip, uint8_t post_op, uint16_t ret_land);
        JAI_NOINLINE bool reg_self_tail_call_splices(const frame& f, size_t args_base, const script_defined_function::converted_captures* next) const;
        // reg_self_tail_call: push, the splice refuses this frame, so the call pushes one; general, the general call decides; again, the frame is the next activation
        enum class reg_tail : uint8_t { push, general, again };
        JAI_NOINLINE reg_tail reg_self_tail_call(frame& f, uint16_t cs_idx, uint8_t arg_base, bool parked, const reg_insn* pc);
        JAI_NOINLINE op_status run_reg_loop_hooked(dispatch_ctx& ctx);
        enum class reg_ctor_outcome : uint8_t { entered_reg, finished, slow, unwinding, failed, pushed };   // pushed: the push after the construction is done too
        struct lean_entry_plan;
        JAI_NOINLINE reg_ctor_outcome reg_enter_ctor_body(dispatch_ctx& ctx, frame& caller, script_class_definition& cls,
                                                          const lean_entry_plan& plan, chunk* callee_body, const reg_chunk* callee_rc,
                                                          const call_site* site, uint8_t arg_base, uint8_t argc, uint8_t ret_dst,
                                                          uint32_t call_ip, uint32_t next_reg_pc, type_info* handle, type_info* result_stamp,
                                                          bool pop_pending);
        JAI_NOINLINE const script_value* reg_receiver_ahead(const frame& f, uint32_t& reg_pc);
        JAI_NOINLINE script_value* reg_pushed_element(const frame& f, uint32_t& push_pc, uint8_t value_reg, uint8_t arg_base, size_t argc, const class_definition& cls);
        reg_ctor_outcome reg_element_pushed(frame& f, uint32_t push_pc, uint32_t next_reg_pc, size_t argc);
        JAI_NOINLINE bool reg_add_object(const script_value& array, script_value& value, bool temporary, const script_value* at);
        JAI_NOINLINE bool reg_pop_element(const frame& f, const reg_builtin_site& site, const script_value& array);
        JAI_NOINLINE reg_ctor_outcome reg_call_direct_ctor(dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
                                                           uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc);
        JAI_NOINLINE reg_ctor_outcome reg_construct_copy(frame& f, const class_definition& cls, uint8_t arg_base, uint8_t ret_dst, type_info* result_stamp, uint32_t call_ip, bool pop_pending);
        reg_ctor_outcome reg_land_constructed(frame& f, script_value& made, uint8_t ret_dst, type_info* result_stamp, uint32_t call_ip);
        JAI_NOINLINE reg_ctor_outcome reg_exec_construct(dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
                                                         uint16_t ct_idx, uint8_t arg_base, uint32_t next_reg_pc);
        static bool enters_by_plan(const script_defined_function& fn) noexcept;
        call_record& push_reg_function_frame(frame& caller, const script_defined_function& fn, chunk* body, strong_ptr<script_function_node>* pin,
                                             size_t frame_base, size_t args_base, size_t argc);
        JAI_NOINLINE reg_ctor_outcome reg_enter_script_function(dispatch_ctx& ctx, frame& caller, const reg_chunk* caller_rc,
                                                                const script_value& callee_val, size_t frame_base, size_t args_base,
                                                                size_t argc, uint16_t ret_land, uint32_t call_ip, uint32_t next_reg_pc,
                                                                const call_site& site, bool drop_shared_frame_base,
                                                                bool pop_pending_callee = false, bool tail_site = false, bool slot_keeps = false, uint32_t cs_idx = k_invalid_u32);
        JAI_NOINLINE reg_ctor_outcome reg_call_slot_fn(dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
                                                       uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc);
        JAI_NOINLINE op_status reg_exec_closure(frame& f, uint16_t proto_idx, uint8_t dst_reg, uint32_t source_ip);
        void bind_reg_captures(frame& f, const script_defined_function& fn, const reg_chunk* callee_rc,
                               size_t window_base, uint32_t capture_first, uint32_t capture_count) noexcept;
        JAI_NOINLINE reg_ctor_outcome reg_call_method_field(dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
                                                            uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc);
        JAI_NOINLINE reg_ctor_outcome reg_exec_call_val(dispatch_ctx& ctx, frame& f, const reg_chunk* caller_rc,
                                                        uint16_t cs_idx, uint8_t arg_base, uint32_t next_reg_pc);
        // a direct probe's word (frame::probe_words): the callee it fixed, a function, the class a sibling method was found at or a class's
        // constructor callable; 0 where the probe left a pending entry
        // k_probe_word_stands: the function stands in the environment the probe ran in (script_defined_function::stands_in). On a method's class,
        // and all three bits on a static's function: a class changed since the probe, and the call looks the name up again (look_up_at_call)
        static constexpr uint64_t k_probe_word_fn = 1, k_probe_word_method = 2, k_probe_word_ctor = 3, k_probe_word_stands = 4, k_probe_word_tag = 7;
        static constexpr uint64_t k_probe_word_parked = 8;   // beside a tag, never in a word: the call's own note that its probe left the pending entry
        JAI_NOINLINE bool lend_probe_word(frame& f, uint32_t site);
        size_t call_gate_ = 0;
        JAI_NOINLINE bool call_gate_refill() noexcept;
        JAI_NOINLINE bool reg_call_again(frame& f, uint32_t call_ip, bool script_callee);
        op_status reg_run_word_again(frame& f) noexcept;
        // the depth the loop's own entries stop at: the last levels under the cap enter by the general call, whose frame keeps the general form
        // where its body holds leaves (attach_reg_frame), since a leaf asks for no depth
        int register_depth_gate() const noexcept;
        JAI_NOINLINE void reg_probe_word_to_pending(const frame& f, uint32_t site, uint64_t& word);
        JAI_NOINLINE void deopted_probe_word(frame& f, uint32_t site, bool take);
        static constexpr uint8_t k_scoped_exit = 2;   // frame::plain_exit
        static constexpr uint8_t k_callback_exit = 3;   // a builtin's callback whose words run without a loop so far: its return names the word that holds the result and stops there
        static constexpr uint8_t k_pinned_exit = 5;   // a function value's frame whose record holds the function: plain where another owner keeps it to the end
        JAI_NOINLINE void reg_switch_env(call_record& rec, const std::shared_ptr<environment>& target) noexcept;
        JAI_NOINLINE void reg_leave_env(call_record& rec) noexcept;
        JAI_NOINLINE void reg_switch_fn_env(call_record& rec, const script_defined_function& fn, const chunk& body);
        static bool reg_fn_stands(const script_defined_function& fn, const environment* env) noexcept;
        script_value* reg_callee_cell(frame& f, const call_site& site, uint32_t probe_ip);
        bool reg_rows_own(const reg_chunk& code) const noexcept;
        // the same of a body: what its sites and its plan remember, a parallel worker writes only in a body it translated itself
        bool rows_own(const chunk& code) const noexcept { return !parallel_worker_ || (code.reg_body && reg_rows_own(*code.reg_body)); }
        // a call site of the body keeps the method it found for a class
        bool sites_keep_rows(const chunk& code) const noexcept { return parallel_worker_ ? !reference_mode_ && rows_own(code) : cached_global_env_ != nullptr; }
        vm_backend* engine_backend() const noexcept;   // the engine's own: a worker's plans draw their serials there, and its register chunks join its list
        // the script function a site's probe last found (null: another callee), from the chunk's site or the worker's own record of it
        struct reg_callee { const script_function* identity = nullptr; const script_defined_function* fn = nullptr; uint32_t argc = 0; };
        reg_callee reg_called(const frame& f, const call_site& site) {
            if (!parallel_worker_) { return {site.ic_identity, site.ic_fn, site.ic_argc}; }
            const worker_chunk_env_cache::call_ic* const ic = worker_call_ic(f, site);
            return ic ? reg_callee{ic->identity, ic->fn, ic->argc} : reg_callee{};
        }
        void reg_keep_callee(frame& f, uint16_t cs_idx) noexcept;
        overload_site_rows::row* overload_row_for(const call_site& site, const script_function* set, const class_definition* cls, script_value* args, size_t argc) const noexcept;
        JAI_NOINLINE static overload_site_rows::row* overload_row_by_keys(overload_site_rows& kept, const class_definition* cls, script_value* args, size_t argc) noexcept;
        overload_site_rows::row* keep_overload_row(const call_site& site, const strong_ptr<script_function_node>& set, const class_definition* cls, const script_value* args, size_t argc) const;
        static void ready_overload_row(overload_site_rows::row& row, const chunk::plan_table& table, const void* enters) noexcept;
        JAI_NOINLINE bool reg_take_overload(frame& f, uint16_t cs_idx, size_t args_base, uint64_t& probed);
        JAI_NOINLINE const lean_entry_plan* reg_take_method(const call_site& site, const class_definition* cls, size_t args_base, size_t argc, bool& binds);
        const lean_entry_plan* reg_method_plan(const call_site& site, const script_method_dispatch& dispatch, const lean_entry_plan* plan, size_t argc, bool settled);
        bool reg_ready_methods(const call_site& site, const script_method_dispatch& dispatch, const class_definition* cls, const chunk& callee_body, size_t argc, bool afresh);
        const script_value* reg_value_callee(const frame& f, const reg_call_site& cs, const reg_call_runtime& rt) const noexcept;
        bool reg_callee_stands(const frame& f, const reg_call_runtime& rt) const noexcept;
        JAI_NOINLINE void reg_keep_constructor(frame& f, uint16_t cs_idx, const environment& stood, const chunk* entered);
        JAI_NOINLINE op_status exec_reg_yield(frame& f, uint32_t source_ip, uint8_t depth);
        static void reg_sync(frame& f, const reg_insn* pc) noexcept;   // the frame stands at pc: whatever runs script or raises below it names this line
        JAI_NOINLINE void reg_clear_slot(script_value& v, frame& f, const reg_insn* pc);
        JAI_NOINLINE void reg_land_off(frame& f, const reg_insn* pc, uint8_t to, const script_value& field, uint8_t from);
        void reg_release_positions(frame& f, const reg_insn* pc, uint8_t first, uint8_t second, uint8_t third);
        enum class reg_return : uint8_t { resumed, trampoline, unwinding, declined };
        JAI_NOINLINE bool reg_frame_active(dispatch_ctx& ctx);
        JAI_NOINLINE reg_return reg_return_object(dispatch_ctx& ctx, call_record& rec, const reg_insn* pc, const vm_instruction& source);
        enum class returned : uint8_t { declined, moves, copies };
        JAI_NOINLINE returned reg_return_moves(call_record& rec, const reg_insn* pc, const vm_instruction& source);
        JAI_NOINLINE reg_return reg_pop_to_caller(dispatch_ctx& ctx, call_record& rec, script_value& ret_val, bool trivial_scalar, bool is_void, const reg_insn* pc);
        // L_plain_return's result where its words are not stored in place: the caller's register holds a value to release first, or (null) no
        // register takes a result that owns something
        JAI_NOINLINE void reg_land_words(script_value* landed, int64_t bits, uint64_t header);
        // L_plain_return's window where a slot holds what a count alone does not release: the frame names its return, then truncate_window
        JAI_NOINLINE bool reg_release_owned(const frame& f) noexcept;
        JAI_NOINLINE void reg_release_window(frame& f, const reg_insn* pc);
#if !defined(NDEBUG) || defined(JAISCRIPT_MISS_INJECTION)
        void assert_other_registers_trivial(const frame& f) const noexcept;
#endif
        JAI_NOINLINE op_status reg_call_registry(frame& f, const builtin_method& fn, const call_site& site, const reg_builtin_site& bs,
                                                uint8_t arg_reg, size_t recv_pos, uint32_t operand_base, uint32_t frame_size, uint32_t receiver_rule);
        JAI_NOINLINE void reg_clear_value(script_value& v);   // a position's value that a count alone does not release, out of the landings' line
        // a register call's arguments against the callee's plan where a header word is not the row's own: each row as plan_table_binds reads it
        bool reg_row_binds(const chunk::plan_table& table, size_t i, script_value& arg) noexcept;
        bool reg_table_binds(const chunk::plan_table& table, script_value* args, size_t argc, bool operand) noexcept;
        JAI_NOINLINE bool reg_table_binds_slow(const chunk::plan_table& table, script_value* args, size_t argc, bool operand) noexcept;
        bool land_var_scalar(const chunk::plan_table& table, size_t i, script_value& arg) noexcept;
        JAI_NOINLINE int reg_iter_step(frame& f, const reg_insn* pc, uint32_t source_ip);
        JAI_NOINLINE int reg_iter_noted(frame& f, iter_state& state, const iter_proto& proto, int done);
        op_status note_walked_element(const iter_state& state);
        JAI_NOINLINE void reg_literal(frame& f, const reg_insn* pc);
        JAI_NOINLINE bool reg_decl_as_is(frame& f, uint32_t source_ip, reg_insn word);
        static const script_value* named_container(const script_value& ref) noexcept;
        JAI_NOINLINE int reg_element_read(frame& f, const reg_insn* pc, const script_value* lent, bool rows, bool valued);
        JAI_NOINLINE int reg_element_read_general(frame& f, const reg_insn* pc, const script_value* lent, bool rows, bool valued);
        JAI_NOINLINE bool reg_map_read(frame& f, const reg_insn* pc, const script_value* lent, uint32_t flags, uint32_t use) noexcept;
        JAI_NOINLINE bool reg_entry_number(const frame& f, uint32_t word, const script_value* lent, uint64_t want) noexcept;
        JAI_NOINLINE bool reg_put_entry_scalar(frame& f, const reg_insn* pc, const script_map& map, script_value* slots);
        JAI_NOINLINE bool reg_bind_entry(frame& f, const reg_insn* pc, const script_value* lent, const script_value* cont);
        bool reg_argument_by_value(frame& f, uint32_t argument, uint8_t b, const script_value* lent) noexcept;
        JAI_NOINLINE int reg_element_argument(frame& f, const reg_insn* pc, uint32_t argument, const script_value* lent, const script_value& container, size_t index);
        bool reg_class_stands(const frame& f, const reg_ctor_runtime& rt) const noexcept;
        bool reg_receiver_object(const frame& f, uint32_t cs_idx, const script_array& array, size_t index, script_value& object);
        JAI_NOINLINE bool reg_decl_element(frame& f, const reg_insn* word, const script_array& node, size_t index);
        const script_value* reg_element_field(const reg_chunk& rc, const reg_insn* pc, const script_array& array, size_t index, const script_value* held) const noexcept;
        bool reg_declare(frame& f, uint32_t source_ip, script_value& v, bool lvalue, uint8_t to, bool text = false);
        enum class element_store_verdict : uint8_t { declined, stored, failed };
        JAI_NOINLINE element_store_verdict reg_store_element(const script_value& container, size_t index, const script_value& source);
        element_store_verdict boxed_element_assign(const strong_ptr<script_array>& node, const type_info* array_type, size_t index, const script_value& value, script_value& target);
        bool reg_store_kept_element(const script_value& container, script_array& node, size_t index, const script_value& value, bool ends = true);
        JAI_NOINLINE bool reg_put_plain(const frame& f, const reg_insn* pc, const script_value& container, uint64_t at, const script_value& given);
        JAI_NOINLINE bool reg_put_boxed(const frame& f, const reg_insn* pc, const script_value& into, uint64_t at, const script_array& source, uint64_t i);
        element_store_verdict reg_put_element(const script_value& container, uint64_t at, const script_value& given);
        const reg_insn* reg_put_entry(const frame& f, const reg_insn* pc, const reg_insn* next, const script_value& map, script_value& key, script_value& value, bool copied);
        // ARR_SET_V and ELEM_PUT: the word the loop goes on at, pc itself where the store raised, nullptr where it did nothing (ARR_SET_V's operands are at
        // their positions then). The first of each is the numbers' and ends in the other
        JAI_NOINLINE const reg_insn* reg_arr_set(frame& f, const reg_insn* pc, script_value* slots);
        JAI_NOINLINE const reg_insn* reg_arr_set_any(frame& f, const reg_insn* pc, script_value* slots);
        JAI_NOINLINE const reg_insn* reg_elem_put(frame& f, const reg_insn* pc, script_value* slots);
        JAI_NOINLINE const reg_insn* reg_elem_put_any(frame& f, const reg_insn* pc, script_value* slots);
        JAI_NOINLINE void reg_arr_set_operands(frame& f, const reg_insn* pc);
        JAI_NOINLINE void reg_kill_slots(frame& f, uint8_t base, uint8_t count, uint8_t flags);
        JAI_NOINLINE void reg_assign_slot(script_value& d, const script_value& val, frame& f, const reg_insn* pc);
        JAI_NOINLINE void reg_take_slot(script_value& d, script_value& val, frame& f, const reg_insn* pc);
        JAI_NOINLINE op_status reg_int_fault(frame& f, uint32_t source_ip, reg_insn word);
        friend struct typed_words;
        struct reg_method_target;
        bool reg_call_room() noexcept;
        // what a register call of a plain function enters: the function, its body in register form, where its frame begins and its arguments stand in the
        // caller's registers, and whether its names read the scope that stands (else the push gives it its own)
        struct reg_entered {
            const script_defined_function& fn;
            chunk* body;
            uint32_t call_ip;
            uint8_t base, arguments, argc;
            bool stands;
        };
        frame* reg_push_function(frame& f, const reg_chunk& form, const reg_entered& to, const reg_insn* pc, uint16_t land);
        bool reg_function_stands(const script_defined_function& fn) const noexcept;
        frame* reg_push_method(frame& f, const reg_chunk& form, const reg_insn* pc, const reg_method_target& to, class_instance* inst, const script_value& receiver, size_t stack_base);
        frame* reg_leave_plain(frame& f, const reg_insn* pc, int64_t bits, uint64_t header);
        JAI_NOINLINE frame* reg_leave_plain_any(frame& f, const reg_insn* pc, int64_t bits, uint64_t header);
        bool reg_class_guarded(frame& f, const reg_insn* pc, script_value* slots);
        bool reg_free_name_reads_global(const frame& f, const reg_call_runtime& rt) const noexcept;
        JAI_NOINLINE op_status reg_deref_read(frame& f, uint32_t source_ip, uint8_t dst, uint8_t src);
        // In-loop call machinery: push/pop of call_records_ without native recursion.
        // ArgsT is value_stack (zero-copy slice [args_base, args_base+argc) with the
        // callee slot at args_base-1 — args IS stack_, which conversions can relocate
        // mid-bind, so the container travels, never a raw pointer) or a pooled
        // std::vector<script_value> passed as (vec, 0, vec.size()).
        bool args_are_stack(const value_stack& a) const noexcept { return &a == &stack_; }
        static constexpr bool args_are_stack(const std::vector<script_value>&) noexcept { return false; }
        // An argument list a call owns (arg_vector_return, enter_constructor_in_loop's captured list): its prvalues bind as the stack's do
        std::vector<script_value>* owned_args_ = nullptr;
        std::vector<script_value>* owned_args(const value_stack&) const noexcept { return nullptr; }
        bool auto_parameter_is_var(const parameter& param, size_t i, size_t argc, const call_site* site, const chunk* caller_code) const;
        bool auto_argument_is_var(const std::vector<script_value>& args, size_t i) const override;
        bool host_calls_from(size_t depth) const { return !external_site_stack_.empty() && external_site_stack_.back().second == depth; }
        std::vector<script_value>* owned_args(const std::vector<script_value>& a) const noexcept { return &a == owned_args_ ? owned_args_ : nullptr; }
        template <class ArgsT>
        op_status push_script_frame(frame& caller, script_value&& callee,
                                               const script_defined_function& function,
                                               const ArgsT& args,
                                               size_t args_base, size_t argc,
                                               const call_site* site);
        // the frame-push kernels every push shares (vm_backend.cpp, beside push_plain_frame)
        op_status pass_call_limits();
        call_record& take_call_record();
        void init_call_record(call_record& rec, frame& caller, const type_info_ptr& return_type, uint8_t return_conv, std::string_view name);
        void open_record_frame(call_record& rec, chunk* body, size_t window_base, size_t window_live, size_t stack_base, unit_stamp unit,
                               const script_defined_function* function);
        template <class ArgsT>
        op_status bind_frame_parameters(call_record& rec, const std::vector<parameter>& parameters, const ArgsT& args, size_t args_base, size_t argc,
                                        frame& caller, const call_site* site, const script_defined_function* function, const statement* body);
        void finish_frame_window(call_record& rec, size_t local_count);
        void abandon_call_record(call_record& rec);
        template <class ArgsT>
        op_status open_script_frame(frame& caller, const script_defined_function& function, const ArgsT& args, size_t args_base, size_t argc,
                                    const call_site* site, script_value* callee, strong_ptr<script_function_node>* pin, size_t stack_base);
        template <class DispatchT>
        chunk* method_body_chunk(const DispatchT& dispatch, const function_decl& ast, const class_definition* member_class);
        call_record& open_method_record(frame& caller, const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast, const chunk& body,
                                        bool anchor);
        template <class TakeReceiver>
        void enter_method_env(call_record& rec, const script_method_dispatch& dispatch, const chunk& body, TakeReceiver&& take_receiver);
        // Method-call flattening: a script-class instance method enters the dispatch loop
        // directly (no bound-method mint, no arg re-copies, no native run() recursion)
        op_status enter_script_method(frame& caller, script_value&& method_val,
                                                 const script_method_dispatch& dispatch,
                                                 const std::shared_ptr<function_decl>& ast,
                                                 script_value&& receiver,
                                                 std::vector<script_value>& arguments,
                                                 const call_site& site);
        // Call-arg window twins: the receiver sits at stack_[args_base-1]
        // and the args at [args_base, args_base+argc) — they bind IN PLACE as frame
        // slots (zero per-arg moves; the receiver slot is the pin, destroyed by pop
        // truncation exactly like the plain path's callee slot). The dispatcher still
        // pins through the record; env setup COPIES the receiver (the slot must live).
        // receiver_owned: null = receiver in the stack slot at args_base-1 (the slot is
        // the pin); non-null = thunk-payload receiver (moved into the env binding).
        // frame_base = first stack index of this frame's territory (pop truncation).
        op_status enter_script_method_sliced(frame& caller, const script_value& method_val,
                                             const script_method_dispatch& dispatch,
                                             const std::shared_ptr<function_decl>& ast,
                                             script_value* receiver_owned, size_t frame_base,
                                             size_t args_base, size_t argc,
                                             const call_site& site);
        op_status push_method_frame_sliced(frame& caller, const script_value& method_val,
                                           const script_method_dispatch& dispatch,
                                           const std::shared_ptr<function_decl>& ast,
                                           script_value* receiver_owned, size_t frame_base,
                                           size_t args_base, size_t argc,
                                           const call_site* site);
        // a general method push of a declaration whose lean bind places its T& parameters (vm_lean_bind 3) binds them as that bind does
        bool lean_binds_references(const function_decl& decl);
        bool general_push_places(const function_decl& decl, const chunk& body, const script_method_dispatch& dispatch);
        op_status enter_script_method_windowed(frame& caller, const script_value& method_val, const script_method_dispatch& dispatch,
                                               const std::shared_ptr<function_decl>& ast, script_value& receiver,
                                               std::vector<script_value>& arguments, const call_site& site);
        op_status push_method_frame(frame& caller, const script_value& method_val,
                                               const script_method_dispatch& dispatch,
                                               const std::shared_ptr<function_decl>& ast,
                                               script_value&& receiver,
                                               const std::vector<script_value>& arguments,
                                               const call_site* site);
        // a script class's static method entered in-loop (the native path's static scope env, no receiver): true when callee is one
        // this engine's loop may enter (st holds the push's outcome), false for the opaque call
        bool enter_static_method(frame& caller, script_value& callee, const std::vector<script_value>& arguments, const call_site& site, op_status& st);
        op_status push_static_method_frame(frame& caller, const script_value& method_val, const script_static_method_dispatch& dispatch,
                                           const std::shared_ptr<function_decl>& ast, const std::vector<script_value>& arguments, const call_site* site);
        void anchor_method_result(script_value& result, script_value& receiver);
        void pin_method_decl(call_record& rec, const std::shared_ptr<function_decl>& ast);
        void pop_script_frame_core(call_record& rec);
        // a frame that shares cells (chunk::shares_cells, call_frame::boxed_cells)
        size_t end_shared_window(frame& f);
        void note_boxed_slot(const script_value& storage);
        void note_shared_cells(frame& f, const closure_proto& proto) noexcept;
        void kill_reference_slot(frame& f, uint32_t slot, script_value& storage);
        void kill_frame_slot(frame& f, uint32_t slot);
        void kill_frame_slot_out_of_line(frame& f, uint32_t slot);
        void take_temp_value(script_value& slot);   // op_load's take bit: the read value moves off the temp
        void kill_frame_slots(frame& f, uint32_t top, uint32_t below);   // op_kill_slot's run: top first, then the `below` slots under it
        op_status return_from_script_frame(frame*& fp, const vm_instruction& ins);
        // k_plain_typed: a return declared a scalar type; the word's second byte is its storage index and the low byte holds no storage bit
        static constexpr uint32_t k_plain_int_to_float = 1u << 31, k_plain_shared = 1u << 30, k_plain_typed = 1u << 29, k_plain_kind_shift = 8;
        static uint32_t plain_exit_accept(uint8_t return_conv, const chunk& body) noexcept;
        op_status return_typed_op_other(frame*& fp, const vm_instruction& ins);
        bool typed_scalar_takes(script_value& result, size_t kind, bool widens) noexcept;
        void return_plain(frame*& fp, script_value&& result);
        op_status return_plain_value(frame*& fp, script_value&& result);
        bool plain_shared_takes(script_value& result) const noexcept;
        // a call head's memory trip, asked only while a limit is armed (a worker's limits always ask): the flag in line, the count out of line
        JAI_FORCEINLINE bool call_memory_tripped() const noexcept { return (call_slow_ & k_slow_memory) && call_memory_over(); }
        bool call_memory_over() const noexcept;
        op_status return_plain_op(frame*& fp, const vm_instruction& ins);
        op_status return_plain_null(frame*& fp);
        void forget_plain_exits() noexcept;
        static call_record& record_of(frame& f) noexcept { return reinterpret_cast<call_record&>(f); }   // a pushed frame's: its first member
        // Shared return epilogue (classification switch + pop + result push); the
        // return superinstructions feed it a result they resolved without the stack
        // round trip. KEEP the exact order: convert while the callee frame is live.
        // mode = op_return.b: 0 plain; return_mode_converted = already converted at an
        // in-region return site (op_return_convert), landed as is
        op_status return_with_result(frame*& fp, script_value&& result, uint32_t mode = 0);
        op_status return_with_conversion(frame*& fp, script_value result, uint32_t mode);
        bool handle_return_upcasts(script_value& result, const type_info_ptr& return_type);
        // Fused `return <ident>;` / `return <a op b>;`: record-frame and
        // native-entry variants (the entry twins set return_value_ like op_return's
        // entry branch)
        static fused_operand ident_operand_at(const frame& f, const vm_instruction& ins) noexcept;
        op_status fall_off_script_frame(frame*& fp);
        // Return-site conversion (op_return_convert inside try regions) and the
        // native-entry / fiber completion door; both run convert_return_at_site
        op_status exec_return_convert(frame& f, const vm_instruction& ins);
        // A yielded value takes the coroutine's declared type (the return's table, the yield's text)
        op_status exec_yield_convert(frame& f);
        op_status entry_return_finish(frame& f, script_value&& result, uint32_t mode);
        // By-value return materialization (detail/return_conv.hpp), run by every return
        // door BEFORE the typed conversion: the callee's own slot moves out, other lvalue
        // reads and reference results copy, temporaries move. operand_class 0 = nothing
        // to do (ref return, no value, or an in-region site already ran it); the
        // top-level program's `return` is not a function return and is untouched.
        // KEEP BYTE-PARALLEL with the interpreter's visit_return_stmt. Out-of-line + noinline:
        // inlined into run_dispatch's op_return case (LTCG) the clone machinery fattens the
        // whole loop's frame, paid on every loop entry (coroutine resumes); each door tests
        // return_value_plain first so a plain result never calls.
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        void copy_reference_result(script_value& result);   // a reference result copies its target (cold)
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        void materialize_return(frame& f, script_value& result, uint32_t operand_class, uint32_t own_slot);
        static bool return_materializes(const script_value& v) noexcept;
        static bool return_materializes_out_of_line(const script_value& v) noexcept;
        bool reg_return_stands(frame& f, const script_value& v, uint32_t own_slot) noexcept;
        void convert_cpp_exception_in_frame(const script_exception& e);
        void pop_records_to(size_t records_base, frame*& fp);
        script_value run_program(std::shared_ptr<chunk> program, bool textual = false);   // textual: an include, run in the current environment
        // A deep recursion leaves the record pool, the value stack and the frame list at their high-water size; the end of a
        // top-level run gives back what a shallow program never needs
        void release_deep_call_storage();
        // The call path's one compare is against the depth gate: past it the cap raises, or the frames' storage is charged to
        // the memory allowance (its text when over) and the gate moves k_frame_charge_levels deeper
        std::optional<error_propagator> pass_depth_gate();
        // A method body entered through the opaque door: the frame's method scope comes from these, not a carrier env
        struct method_entry {
            const std::shared_ptr<environment>* parent = nullptr;
            const script_value* this_obj = nullptr;
            class_definition* access = nullptr;
        };
        checked_result<void> judge_reflected_call(const pending_call_site& site, const script_defined_function& fn,
                                                  const std::vector<script_value>& args, const method_entry* method, const chunk& body);
        checked_result<script_value> call_script_function(const script_defined_function& function,
                                                          const std::vector<script_value>& args,
                                                          const call_site* site = nullptr,
                                                          frame* caller_frame = nullptr,
                                                          chunk* caller_code = nullptr,
                                                          const method_entry* method = nullptr,
                                                          size_t first = 0);   // the arguments are args[first..]
        checked_result<script_value> namespace_call_miss(const script_defined_function& function, const std::vector<script_value>& args,
                                                         const call_site* site, frame* caller_frame, chunk* caller_code);
        // Shared between call_script_function and the in-loop call path (single source of truth)
        void setup_callee_env(const script_defined_function& function, call_frame& locals,
                              const std::shared_ptr<environment>& prev_env, const method_entry* method = nullptr);
        // The opaque door's method body as a function value, one per declaration (its body chunk cached on it)
        struct method_function_entry { std::shared_ptr<function_decl> pin; std::unique_ptr<script_defined_function> fn; };
        std::unordered_map<const function_decl*, method_function_entry> method_functions_;
        const script_defined_function& method_function_for(const std::shared_ptr<function_decl>& ast);
        template <class ArgsT>
        op_status bind_parameters(const std::vector<parameter>& parameters,
                                             const ArgsT& args,
                                             size_t args_base, size_t argc,
                                             frame& callee, chunk& body_chunk,
                                             const std::shared_ptr<environment>& caller_env,
                                             const call_site* site, frame* caller_frame,
                                             chunk* caller_code,
                                             const script_defined_function* alias_fn,
                                             unit_stamp caller_unit,   // a by-reference argument resolves under the caller's unit
                                             size_t first_param = 0, bool later_taken = false,   // a resumed bind (the arguments after a user-code conversion taken)
                                             const statement* callee_body = nullptr,   // a method's body (a function's is alias_fn's): a temporary may bind a reference parameter it never writes through
                                             bool passes_places = false);   // a record frame pushed above its caller: the caller's places pass on to it
        // A T& bound over an argument that starts from a const (call_site::const_argument): the callee's writes through it are refused
        checked_result<void> judge_const_argument(const call_site& site, size_t i, const script_value& bound, const detail::ref_write_callee& callee, const class_definition* cls,
                                                  frame* caller_frame, const chunk* caller_code, environment* caller_env);
        checked_result<void> judge_const_parameter(const std::vector<parameter>& parameters, size_t i, const script_value& bound, frame& callee, const chunk& body_chunk, const statement* body,
                                                   const script_defined_function* function, const call_site& site, frame* caller_frame, const chunk* caller_code, environment* caller_env);
        const script_value* passed_place_slot(const call_site& site, size_t i, frame* caller) const;
        // A default argument or a conversion threw while a frame's parameters were binding: nothing more binds, and the frame is entered
        // at its closing op_halt, where it leaves as a throw out of its body does with no instruction of the body run. The stack is
        // taken here, while the frame stands at its start
        JAI_NOINLINE void binding_threw(frame& callee);
        // A default argument or a conversion raised while a frame's parameters were binding: the stack is taken while the frame stands,
        // as for a throw there (KEEP BYTE-PARALLEL with the interpreter's call_function)
        JAI_NOINLINE void binding_failed(frame& callee);
        // While its parameters bind a frame stands at its entry as written (frame_statement), whatever the normal form keeps first: the
        // script a binding runs (a default, a conversion, a copy) sees it there, and a refused or thrown bind is taken there. A bind that
        // runs no script never moves it
        static constexpr size_t k_entry_ip = SIZE_MAX;
        struct entry_binding {
            frame& f;
            size_t was;
            explicit entry_binding(frame& a_frame) noexcept : f(a_frame), was(std::exchange(a_frame.ip, k_entry_ip)) {}
            ~entry_binding() { if (f.ip == k_entry_ip) { f.ip = was; } }   // a throw parked it at its halt (binding_threw)
            entry_binding(const entry_binding&) = delete;
            entry_binding& operator=(const entry_binding&) = delete;
        };
        // The steps of a bind that run script (a conversion binding_may_run_code admits, a copy, a default), the frame standing at its
        // entry: out of line, so the binder's loop holds no guard
        JAI_NOINLINE checked_result<script_value> convert_at_entry(frame& callee, const script_value& arg, const type_info_ptr& target_type,
                                                                   const detail::slot_site& site, script_value* consumable);
        JAI_NOINLINE script_value clone_at_entry(frame& callee, const script_value& value);
        JAI_NOINLINE checked_result<void> run_at_entry(frame& callee, frame& default_frame);
        // Ref-param bind against the caller's variable storage: shares an existing
        // reference holder (cells alias), or boxes the value on demand (cell) when the
        // variable predates its escape mark
        op_status reference_to_storage(script_value& storage, script_value& out, bool& bound);
        op_status function_reference_refusal(uint64_t symbol_id);   // a reference argument naming a function's cell
        // `v.x` where a reference binds: a COMPONENT reference (detail/math_component_store.hpp), else a non-reference
        checked_result<script_value> component_reference(frame* caller_frame, const expression* e, const std::shared_ptr<environment>& caller_env);
        op_status bind_place_reference(const expression* place, frame* caller_frame, const std::shared_ptr<environment>& caller_env,
                                       script_value& out, bool& bound);
        op_status bind_later_places(const std::vector<parameter>& parameters, std::vector<script_value>* held, size_t args_base, size_t from, size_t argc, const call_site* site,
                                    frame* caller_frame, chunk* caller_code, const std::shared_ptr<environment>& caller_env, unit_stamp caller_unit);
        op_status bind_site_reference(size_t i, const call_site& site, frame* caller_frame, chunk* caller_code,
                                      const std::shared_ptr<environment>& caller_env, script_value& out, bool& bound,
                                      host_slot* slot_out = nullptr);
        // Kernel caller-view over a frame: window frames hand the resolver their raw
        // window span (lawful: resolve_ref_lvalue never runs script, so the stack
        // cannot grow mid-resolve); frames without a window keep the call_frame read.
        // Defined in vm_backend.cpp (ref_lvalue.hpp stays out of this header).
        detail::caller_frame_view caller_view(frame* f, environment* env);
        // Box-in-place + share for env-variable storage (decl refs, [&] captures, ref
        // returns); boxing demotes active counted-for fast states
        script_value share_env_ref(script_value& storage);
        // a bare name's storage by reference: a field of the frame's receiver binds what `this.name` binds, other storage boxes
        script_value bare_name_reference(frame& f, environment* frame_env, uint64_t symbol_id, script_value& storage);
        void clear_this_on_frame_exit(const std::shared_ptr<environment>& entry_env);
        checked_result<script_value> convert_return_value(script_value result, const type_info_ptr& return_type,
                                                          std::string_view callee = {});
        checked_result<script_value> convert_return_at_site(script_value result, const type_info_ptr& return_type,
                                                            return_conv conv, std::string_view callee = {});

        void capture_stack_trace();
        size_t trace_leaves_through(size_t cut);
        size_t null_chain_frames_through(size_t cut, size_t first) const;
        bool null_chain_closures_ = false;   // a `?.` chain's lambda was made: a capped trace counts its frames out
        static const ast_node* frame_statement(const frame& fr);
        static const ast_node* trace_statement(const frame& fr);
        static const source_location* frame_place(const frame& fr, const ast_node* node);
        static std::string frame_function_name(const frame& fr);
        void for_each_frame(const std::function<void(const frame&)>& a_take);
        // one entry of debug_frames(): the frame that runs it
        struct debug_frame_ref { const frame* fr = nullptr; };
        std::vector<stack_frame> debug_frame_walk(std::vector<debug_frame_ref>* refs) const;
        std::vector<std::pair<std::string, script_value>> frame_slot_locals(const frame* f) const;
        const script_value* frame_capture(const frame& f, size_t k) const;
        // A slot of any live frame as a parked debugger reads it: a frame below a running coroutine keeps its window in the stack the
        // coroutine's resume parked (fiber_stacks_)
        const script_value* debug_frame_slot(const frame& f, size_t slot) const noexcept;
        // f's instruction, the first where it still binds its parameters
        static size_t debug_ip(const frame& f) noexcept;
        void debug_mark_callers(const frame& f);
        // The environment a live frame stands in: the innermost one's current, a caller's the one its callee's push saved (the
        // callee's own when the push left it untouched), else what the session saw at its last statement
        const environment* debug_frame_environment(const frame& f) const;
        void absorb_nested_trace();
        op_status raise_nested_failure(const std::exception& e);
        op_status raise_nested_failure_statement(const std::exception& e);

        script_value make_null() const;
        bool is_truthy(const script_value& value);
        bool refuse_truthiness(const script_value& value);   // a value with no bool conversion: raises, answers false
        bool object_to_bool_via_method(const script_value& value);
        checked_result<std::string> value_to_string_with_method(const script_value& val);
        checked_result<detail::own_text_verdict> object_own_text(const script_value& val, std::string& out);
        checked_result<script_string> concat_text(const script_value& left, const script_value& right);
        script_value materialize_constant(const script_value& tmpl);
        script_value materialize_constant(const chunk& code, uint32_t const_index);
        // A string literal's value: the main engine shares the AST node (string copies share
        // storage everywhere else; a write unshares); a parallel worker never touches that
        // node's count (not atomic; the main engine and the other workers hold the same
        // literal, the XTHREAD canary pins this): it shares its own per-chunk copy when the
        // chunk is pinned in its tables, else it copies the bytes
        script_value literal_string_value(const strong_ptr<script_string>& node) const {
            return parallel_worker_ && !parallel_alone_ ? script_value(*node, engine_) : script_value(node, engine_);
        }
        script_value literal_string_value(const chunk& code, uint32_t const_index, const strong_ptr<script_string>& node) {
            if (!parallel_worker_ || parallel_alone_) { return script_value(node, engine_); }
            if (worker_chunk_env_cache* rec = worker_chunk_record(&code)) {
                if (rec->string_constants.size() <= const_index) [[unlikely]] {
                    rec->string_constants.resize(code.constants.size(), script_value(std::monostate{}, engine_));
                }
                script_value& own = rec->string_constants[const_index];
                if (own.raw_storage_index() != script_value::TYPEID_STRING) [[unlikely]] {
                    own = script_value(*node, engine_);
                }
                return own;
            }
            return script_value(*node, engine_);
        }
        // the CONST instruction's push: a scalar the compiler stamped (vm_compiler::stamped_constant) or a null is its bits; a template a
        // compile without an engine left, and a string, are re-materialized with the engine
        JAI_FORCEINLINE void push_constant(const chunk& code, uint32_t index) {
            const script_value& tmpl = code.constants[index];
            const size_t kind = tmpl.raw_storage_index();
            if (((value_stack::trivial_payload_mask >> kind) & 1u) && (kind == script_value::TYPEID_NULL || (tmpl.header_word() >> 9) != 0)) [[likely]] {   // a stamp above the index bits
                stack_.push_bits(tmpl);
                return;
            }
            const auto& storage = tmpl.get_storage();
            switch (storage.index()) {
            case script_value::TYPEID_INT: stack_.push_back(script_value(storage.get<script_int>(), engine_)); break;
            case script_value::TYPEID_FLOAT: stack_.push_back(script_value(storage.get<script_float>(), engine_)); break;
            case script_value::TYPEID_STRING: stack_.push_back(literal_string_value(code, index, storage.get<strong_ptr<script_string>>())); break;
            case script_value::TYPEID_CHAR: stack_.push_back(script_value(storage.get<script_char>(), engine_)); break;
            case script_value::TYPEID_BOOL: stack_.push_back(script_value(storage.get<script_bool>(), engine_)); break;
            case script_value::TYPEID_NULL: stack_.push_back(make_null()); break;
            default: {
                script_value copy = tmpl;
                stack_.push_back(std::move(copy));
                break;
            }
            }
        }
        bool object_defines_custom_equality(const script_value& v) const;
        // user operator methods: nullopt when the operand defines none, else the method's result or the runtime error it raised
        // the class's binary operator alone: a compound hands its result to the slot it reads again
        std::optional<checked_result<script_value>> object_compound_operator_result(const script_value& target, const script_value& right, token_type op);
        std::optional<checked_result<script_value>> object_operator_in_place(const script_value& target, uint64_t base_id, const script_value& right, detail::incdec_form form);
        std::optional<checked_result<script_value>> object_unary_via_method(const script_value& operand, token_type op);   // a class's unary - + ~
        script_value call_operator_of(const script_value& callee);   // the instance's operator() bound to it, else null
        bool becomes_function(script_value& v);   // v is the function a call of it runs, itself or its call operator; false: neither
        op_status raise_method_value(const member_expr* expr, const script_value& object, bool bindable);   // obj.method without a call
        op_status profile_section_member(const member_expr* expr, script_value section, script_value& out, bool as_callee);
        op_status raise_bare_method_value(uint64_t name_id, const script_value& self);   // a bare method name without a call
        std::optional<op_status> bare_method_reference(frame& f, uint64_t name_id);   // a reference to a bare method name

        struct member_target {
            strong_ptr<class_instance> instance;
            std::shared_ptr<class_definition> engine_def;
            class_definition* class_def = nullptr;
            explicit operator bool() const { return instance != nullptr || class_def != nullptr; }
            script_value method(uint64_t id) const;
            script_value user_accessor(uint64_t id) const;   // nearest user _get_/_set_; invalid when absent
            // a plain field's slot for a store (no user accessor of the name) and its value for a read (no user getter)
            uint32_t plain_field_slot(uint64_t id, uint8_t a_accessors = class_definition::k_user_getter | class_definition::k_user_setter) const {
                return instance && instance->get_class_definition() == class_def ? instance->plain_field_slot(id, a_accessors) : class_definition::k_no_field_slot;
            }
            const script_value* plain_field(uint64_t id) const {
                const uint32_t slot = plain_field_slot(id, class_definition::k_user_getter);
                return slot != class_definition::k_no_field_slot ? instance->field_slot_value(slot) : nullptr;
            }
            bool has_field(uint64_t id) const;
            const script_value& get_field(uint64_t id) const;
            std::string_view class_name() const;
        };
        member_target resolve_member_target(const script_value& objectValue) const;
        const detail::parallel_method_pin* worker_operator_pin(const script_value& v, uint64_t id) const;
        const detail::parallel_method_pin* called_pin(const frame& f, const class_definition* cd, uint64_t id) const;
        bool worker_operators_pinned(const script_value& v, std::initializer_list<uint64_t> ids) const;
        std::string_view worker_operator_refusal(const script_value& v, std::initializer_list<uint64_t> ids) const;
        script_value operator_value(const member_target& target, uint64_t id) const;
        checked_result<script_value> operator_call(const script_value& self, const script_value& method_val, uint64_t id, std::vector<script_value>&& args);
    public:
        std::optional<checked_result<script_value>> parallel_operator_call(const script_value& self, uint64_t id, std::vector<script_value> args) override;
    private:

        // Scope-environment free list for op_scope_push/pop (mirrors the interpreter's
        // environment pool). release only recycles unshared scopes, so anything captured
        // (closure env, coroutine snapshot, reference source) keeps its identity.
        std::vector<std::shared_ptr<environment>> scope_env_pool_;
        std::vector<std::unique_ptr<script_value>> this_box_pool_;   // call_script_function frames' `this` boxes, reused
        std::shared_ptr<environment> acquire_scope_env(std::shared_ptr<environment> parent);
        std::shared_ptr<environment> acquire_method_scope_env(std::shared_ptr<environment> parent, script_value this_obj, class_definition* access_ctx = nullptr);
        std::shared_ptr<environment> acquire_static_scope_env(std::shared_ptr<environment> parent, std::shared_ptr<class_definition> class_def);
        void release_scope_env(std::shared_ptr<environment> env);
        void pop_scopes_pooled(uint32_t count);
        void leave_scopes_to(const std::shared_ptr<environment>& a_outer);

        // Argument-vector free list for script calls (mirrors the interpreter's argument_pool_)
        std::vector<std::vector<script_value>> arg_vector_pool_;
        std::vector<script_value> acquire_arg_vector(size_t reserve);
        void release_arg_vector(std::vector<script_value> vec);
        // An argument list the call owns while the scope lives (null: the owner stays as it was)
        struct owned_args_scope {
            vm_backend* vm;
            std::vector<script_value>* saved = nullptr;
            bool owns;
            owned_args_scope(vm_backend* a_vm, std::vector<script_value>* a_args) : vm(a_vm), owns(a_args != nullptr) {
                if (owns) { saved = a_vm->owned_args_; a_vm->owned_args_ = a_args; }
            }
            ~owned_args_scope() { if (owns) { vm->owned_args_ = saved; } }
        };
        // The arguments a call moved off the stack, owned for the call (a prvalue among them is its parameter, as on the stack), back
        // to the pool on every exit path
        struct arg_vector_return {
            vm_backend* vm;
            std::vector<script_value>* vec;
            owned_args_scope owned;
            arg_vector_return(vm_backend* a_vm, std::vector<script_value>* a_vec, size_t a_argc) : vm(a_vm), vec(a_vec), owned(a_vm, a_argc ? a_vec : nullptr) {}
            ~arg_vector_return() { vm->release_arg_vector(std::move(*vec)); }
        };

        // Bodies live outside run() to keep its Debug frame flat (JAI_MAX_CALL_DEPTH path)
        void exec_array(frame& f, const vm_instruction& ins);
        struct literal_operands;
        bool typed_literal_lands(const chunk::array_literal_row& row, const literal_operands& operands, size_t n, const array_literal_expr* literal);
        void exec_map(frame& f, const vm_instruction& ins);
        void exec_literal_piece(const vm_instruction& ins);

        script_value* resolve_local_or_env(frame& f, uint32_t slot, uint64_t symbol_id, size_t cache_slot = SIZE_MAX);
        script_value* variable_cell(frame& f, uint32_t slot, uint64_t symbol_id, size_t cache_slot);
        // The cell an identifier RECEIVER of a string builtin mutates: exec_load's ladder as
        // a pointer (:: door, slot, member scope, env). KEEP BYTE-PARALLEL with
        // interpreter::string_receiver_cell.
        script_value* string_receiver_cell(frame& f, const call_site& site, const identifier_expr* ident);
        // The pin a string subscript store target writes through (detail/string_element.hpp);
        // null for a temporary base. KEEP BYTE-PARALLEL with interpreter::string_element_pin.
        script_value string_element_pin(frame& f, script_value& base_raw, uint32_t site_index);
        // Env-path lookup memoized per instruction (cache_slot = 2*ip [+1 for fused right]).
        // Returns the same pointer environment::get_ref/get_value_ptr's storage prefix
        // would; nullptr = caller must run its original full lookup (fallback tails).
        script_value* env_lookup_cached(frame& f, size_t cache_slot, uint64_t symbol_id);
        // Transparency-walk bail tail: chain-agnostic storage-prefix walk from the
        // CURRENT env (real shadowing), arming the entry's fast head for env-local hits
        script_value* env_arm_fast_head(env_lookup_cache_entry* fast_entry, uint64_t symbol_id);
        // Worker-private cache row for this chunk+slot (nullptr = chunk never pinned
        // here - caller falls through to the full walk). MRU compare first.
        env_lookup_cache_entry* worker_env_cache_slot(const chunk* code, size_t cache_slot);
        // find-or-create the worker cache record for a chunk (called where the owning
        // shared_ptr is in hand; the pin makes the raw-pointer key sound forever)
        void worker_pin_env_cache(const std::shared_ptr<void>& pin, const chunk* code);
        // box_cell: escape-marked decls wrap the value into a cell (see reference_holder)
        op_status define_decl_value(frame& f, uint64_t name_id, size_t slot_index, script_value value, bool box_cell = false, const variable_decl* decl = nullptr);
        op_status define_decl_value(frame& f, const variable_decl* decl, script_value value, bool box_cell = false) {
            return define_decl_value(f, decl->name_id, decl->slot_index, std::move(value), box_cell, decl);
        }
        // `int& r = e`: the reference carries its declared type (detail::ref_declare)
        // `int& r = e`: a reference whose value reaches another binding (or that no frame slot holds) carries its declared
        // type, marked once it landed (the compiler's c = 1); a slot-resident one is decided at its stores from the chunk
        // (chunk::slot_declared_kinds)
        op_status declared_ref_landed(frame& f, const vm_instruction& ins, const variable_decl* decl, op_status landed) {
            if ((ins.c & 1) && landed == op_status{}) [[unlikely]] { declare_stored_reference(f, decl); }
            return landed;
        }
        op_status define_ref_decl_value(frame& f, const vm_instruction& ins, const variable_decl* decl, script_value value);
        bool name_in_place(frame& f, const vm_instruction& ins);
        script_value* named_variable(frame& f, const identifier_expr& name);
        void declare_stored_reference(frame& f, const variable_decl* decl);
        uint8_t slot_declared_kind(const frame& f, uint32_t slot) const noexcept {
            const auto& k = f.code->slot_declared_kinds;
            return slot < k.size() ? k[slot] : uint8_t{0};
        }
        type_info* slot_declared_ref(const frame& f, uint32_t slot) const noexcept { return slot_declared_ref(*f.code, slot); }
        static type_info* slot_declared_ref(const chunk& code, size_t slot) noexcept {
            return slot < code.slot_declared_refs.size() ? code.slot_declared_refs[slot] : nullptr;
        }

        checked_result<script_value> enforce_type_compatibility(script_value value, type_info_ptr target_type,
                                                                std::string_view var_name = {},
                                                                detail::slot_kind kind = detail::slot_kind::assignment,
                                                                std::string_view owner = {});
        // Compound-assignment store-back (x op= rhs ≡ x = T(x op rhs)); interpreter twin:
        // interpreter::compound_typed_store_back
        op_status compound_typed_store_back(script_value& target, script_value promoted, uint64_t name_sym, bool by_reference, bool var_storage);
        checked_result<script_value> converted_for_variable(const type_info_ptr& tag, script_value value, uint64_t name_sym);
        checked_result<script_value> enforce_type_compatibility(script_value value, type_info_ptr target_type, uint64_t name_sym);
        template <class NameOf> checked_result<script_value> enforce_type_compatibility_named(script_value value, type_info_ptr target_type, NameOf&& name_of,
                                                                                              detail::slot_kind kind, std::string_view owner, bool by_reference = false);
        checked_result<script_value> try_convert_for_parameter(const script_value& arg, type_info_ptr target_type,
                                                               const detail::slot_site& site = detail::slot_site{},
                                                               script_value* consumable = nullptr);
        // given: the right operand's own storage where the operation may take it (detail::operator_call_with)
        checked_result<script_value> evaluate_arithmetic(const script_value& left_in, token_type op, const script_value& right_in, int compound = -1, script_value* given = nullptr);

        checked_result<script_value> binary_general(token_type op, const script_value& left, const script_value& right, script_value* given = nullptr);
        struct binary_host;   // this backend's hooks for detail/binary_handlers.hpp
        checked_result<script_value> join_text(const script_value& left, const script_value& right);

        builtin_method_context builtin_ctx() const {
            return {engine_, symbolizer_,
                [](void* self, const script_value& a, const script_value& b) {
                    engine::run_pin pin(static_cast<vm_backend*>(self)->engine_);   // a builtin's comparison is its callback
                    return static_cast<vm_backend*>(self)->language_equal(a, b);
                },
                [](void* self) { return static_cast<vm_backend*>(self)->is_unwinding_; }, const_cast<vm_backend*>(this)};
        }
        checked_result<bool> language_equal(const script_value& a, const script_value& b) override;
        checked_result<script_value> invoke_method(const script_value& self, uint64_t name_id) override;   // the language's == (a global operator==, the value's own)

        void raise_script_exception(const std::string& message, const source_location& location);
        // the member paths' composed texts, built out of line (no string temporaries in the handlers)
        void raise_no_member(std::string_view kind, std::string_view member, const source_location& location);
        // a dot read of a plain map's key (only an enum's value table reads its keys with a dot): KEEP BYTE-PARALLEL with the interpreter
        JAI_NOINLINE op_status raise_map_dot_key(uint64_t member_id) {
            return raise_(make_error_code(runtime_error_code::member_not_found), "map has no member '{0}'; read the key as [\"{1}\"]", member_id, member_id);
        }

        // Runs a standalone expression chunk (node-keyed cache) in the given environment
        checked_result<script_value> eval_expression(const expression_ptr& expr, const std::shared_ptr<environment>& env);

        checked_result<script_value> execute_method_ast(const std::shared_ptr<function_decl>& ast,
                                                        std::shared_ptr<environment> method_env,
                                                        const std::vector<script_value>& args);

        checked_result<script_value> construct_instance(std::shared_ptr<script_class_definition> class_def,
                                                        std::shared_ptr<environment> definition_env,
                                                        const std::vector<script_value>& args, bool check_access = true);
        // detail::prepare_construction under this backend: success value = the new instance ('this'); captured_out = the arguments
        // with the T& parameters' places bound (empty: none); caller = the frame whose class a private constructor's access is
        // checked against (null: the current context); site = the call's site, where a T& parameter binds its place
        checked_result<script_value> construct_instance_pre_body(const std::shared_ptr<script_class_definition>& class_def,
                                                        const std::vector<script_value>& args,
                                                        std::shared_ptr<function_decl>& matching_ctor_out,
                                                        std::vector<script_value>& captured_out,
                                                        const frame* caller, bool check_access, const call_site* site = nullptr);
        checked_result<script_value> run_constructor_natively(const std::shared_ptr<script_class_definition>& class_def, const std::shared_ptr<function_decl>& ctor,
                                                              const std::shared_ptr<environment>& definition_env, const script_value& this_value,
                                                              const std::vector<script_value>& args);
        // What the vm lends the construction kernel (detail/construction.hpp)
        struct construction_lender;
        // Construction protocol native, ctor BODY on the dispatch loop (op_new + direct
        // ctor calls); result_stamp = the shared_ptr arm's post-call type stamp
        op_status enter_constructor_in_loop(frame& f,
                                            const std::shared_ptr<script_class_definition>& class_def,
                                            const std::shared_ptr<environment>& definition_env,
                                            const std::vector<script_value>& args,
                                            type_info* result_stamp, const call_site* site);
        // A class's one constructor whose parameters take the argc values on top where they stand: entered on a lean frame over the
        // fresh instance; false, nothing changed and the general construction runs
        bool enter_lean_constructor(frame& f, const call_site& site, const std::shared_ptr<script_class_definition>& cls,
                                    const std::shared_ptr<environment>& definition_env, size_t argc, type_info* result_stamp, op_status& st);
        bool new_lean_constructor(frame& f, const vm_instruction& ins, const new_expr& expr, size_t argc, op_status& st);
        op_status push_constructor_body_frame(frame& f, const std::shared_ptr<script_class_definition>& class_def, const std::shared_ptr<environment>& definition_env,
                                              const std::shared_ptr<function_decl>& ctor, script_value&& this_value, const std::vector<script_value>& args,
                                              type_info* result_stamp, const call_site* site);
        checked_result<script_value> construct_default_instance(const std::shared_ptr<script_class_definition>& class_def,
                                                                const std::vector<script_value>& args);
        // The script class a constructor thunk builds, cast once per call site; null for anything else
        const std::shared_ptr<script_class_definition>* site_script_class(const call_site* site, const script_callable_thunk* thunk);
        // op_new's class name resolved now: the cell, and the constructor's thunk read once per value at the site
        script_value* new_class_cell(frame& f, const vm_instruction& ins, const type_info& cls);
        const script_callable_thunk* new_constructor_thunk(const call_site& site, const script_value& ctor);
        checked_result<void> evaluate_field_initializers(strong_ptr<class_instance> instance,
                                         std::shared_ptr<script_class_definition> class_def,
                                         std::shared_ptr<environment> init_env,
                                         bool skip_parent_recursion = false,
                                         const detail::aggregate_plan* aggregate = nullptr);
        void apply_field_initializers(const strong_ptr<class_instance>& instance,
                                      const std::shared_ptr<class_definition>& class_def) override;
        // A script class whose field initializers are all constants (literals, and array and map literals of them): the values
        // its first instance stored, written into every later one with no initializer environment or evaluation. Keyed by the
        // class's method and field-shape epochs (a reload re-plans).
        struct field_init_plan {
            uint64_t epoch = 0;
            uint64_t shape = 0;
            bool checked = false;
            bool armed = false;
            std::vector<std::pair<uint64_t, script_value>> values;
        };
        std::unordered_map<const class_definition*, field_init_plan> field_init_plans_;
        // A class level's field initializers as one method body over its initializer environment (an aggregate's, a reload's), keyed by
        // the class, rebuilt when its initializers or the unit change
        struct level_initializer_body {
            uint64_t unit = UINT64_MAX;
            std::vector<const expression*> asts;
            std::unique_ptr<script_defined_function> fn;
        };
        // The construction machinery's state, boxed: the backend's own layout stays as it was for code that never constructs
        struct construction_state {
            std::unordered_map<const expression*, level_initializer_body> single_initializers;   // run_level_initializers' `only` bodies
            std::unordered_map<const class_definition*, level_initializer_body> level_initializers;
            std::exception_ptr field_init_exception;   // what a field store in a level's initializer body threw, rethrown natively
        };
        std::unique_ptr<construction_state> construction_;
        construction_state& construction() {
            if (!construction_) [[unlikely]] { construction_ = std::make_unique<construction_state>(); }
            return *construction_;
        }
        // only: that one initializer (an aggregate's field past its last initializer), else every one of the level
        checked_result<void> run_level_initializers(class_instance& instance, script_class_definition& class_def,
                                                    const std::shared_ptr<environment>& init_env,
                                                    const std::pair<uint64_t, expression_ptr>* only = nullptr);
        // A fresh layer's whole starting field state for a class whose initializers are all constants (the same keys)
        struct fresh_layer_plan {
            uint64_t epoch = 0;
            uint64_t shape = 0;
            bool checked = false;
            bool armed = false;
            std::vector<std::pair<uint32_t, script_value>> values;   // by slot
        };
        std::unordered_map<const class_definition*, fresh_layer_plan> fresh_layer_plans_;
        bool seed_fresh_layer_fields(const strong_ptr<class_instance>& instance, const std::shared_ptr<class_definition>& class_def) override;
        void note_fresh_layer_fields(const strong_ptr<class_instance>& instance, const std::shared_ptr<class_definition>& class_def) override;

        // Mirrors visit_member_expr's non-static path; unwinding cases leave out null
        // Lexical access context for member enforcement: the class whose code the frame runs, by where that code is written.
        // A frame with a scope of its own answers from its chain (environment::find_access_context). An env-untouched
        // frame (f.entry_env == nullptr) is a plain non-closure function: its environment_ is the CALLER's chain, whose
        // context must not leak into it, so its code answers (chunk::access_class: the class a lambda or a nested function
        // was written in, null for a program's function). Lazy METHOD frames answer with the receiver's class (their lazy
        // gate excludes nonpublic chains, where the declaring-vs-dynamic class distinction could matter).
        static bool env_answers_access(const frame& f) noexcept { return f.entry_env && !(f.code && f.code->statics.plain_in); }   // a static's plain function answers from its code
        const class_definition* frame_access_context(const frame& f) const {
            if (env_answers_access(f)) { return environment_->find_access_context(); }
            if (f.locals && f.locals->is_method && f.locals->this_object_ptr) {
                if (f.locals->scope_static) { return f.locals->scope_static; }   // the declaring class, as a method env's context
                if (auto inst = f.locals->get_this().get_class_instance()) {
                    return inst->get_class_definition();
                }
                return nullptr;
            }
            return f.code ? f.code->access_class : nullptr;
        }
        // The class to judge the access to a member of `cls` by: found only where the class hides one
        const class_definition* member_access_context(const frame& f, const class_definition* cls) const { return cls && cls->chain_has_nonpublic() ? frame_access_context(f) : nullptr; }
        // The class whose code is making a function's value in this frame, and its stamp on the body's chunk for the frames of
        // it that keep no scope (written once per chunk, by the first value made of the body)
        class_definition* written_in_class(const frame& f) const { return const_cast<class_definition*>(frame_access_context(f)); }
        // The class super:: names in a frame: the parent of the class whose code it runs, whatever class the receiver has (KEEP
        // BYTE-PARALLEL with the interpreter's super:: member read)
        std::shared_ptr<class_definition> super_parent(const frame& f) const {
            const class_definition* written_in = frame_access_context(f);
            return written_in ? written_in->get_parent() : nullptr;
        }
        static void stamp_access_class(chunk* body, const class_definition* cls) noexcept {
            if (body && !body->access_stamped) {
                body->access_class = cls;
                body->access_stamped = true;
                for (const auto& default_chunk : body->param_default_chunks) { if (default_chunk) { default_chunk->access_class = cls; } }
            }
        }
        // a frame without a scope answers for its access from its chunk: only a function of the class the chunk carries runs so
        static bool code_answers_access(const chunk& body, const script_defined_function& function) noexcept {
            return body.access_class == function.access_class;
        }

        // A caller frame asked while a call is being set up: environment_ may already be the callee's chain, so a frame with an
        // environment of its own answers from the caller's
        const class_definition* caller_access_context(const frame* caller_frame, const environment* caller_env) const {
            if (caller_env && (!caller_frame || env_answers_access(*caller_frame))) { return caller_env->find_access_context(); }
            return caller_frame ? frame_access_context(*caller_frame) : nullptr;
        }

        // Caller context for builtins (reflect::set/invoke enforcement): a builtin call
        // pushes no vm frame, so the innermost live frame answers for the caller
        const class_definition* current_access_context() const override {
            return frames_.empty() ? nullptr : frame_access_context(*frames_.back());
        }

        // Frame-first 'this': method frames carry the receiver on the record
        // (identical to the method env's copy by construction); the env-kind lookup
        // stays as the fallback for closure/coroutine frames whose 'this' flows
        // through the captured chain
        script_value* current_this(frame& f) {
            if (f.locals && f.locals->is_method && f.locals->this_object_ptr) {
                return &f.locals->get_this();
            }
            return environment_->get_value_ptr(this_id_);
        }

        // Member-shadowing scope (detail/member_scope.hpp): computed lazily per frame
        // from entry_env/locals - every push re-stamps scope_state = 0 (pooled
        // call_records reuse the same call_frame), so only bare identifiers that
        // reach the env walk pay the compute. frame_env = the env chain this frame
        // resolves against (environment_ for the executing frame; the saved caller
        // env when computing a CALLER's scope mid-push, e.g. ref-arg binding).
        void ensure_frame_member_scope(frame& f, environment* frame_env) {
            if (!f.locals || f.locals->scope_state != 0) { return; }
            if (f.code && f.code->statics.plain_in) {
                f.locals->scope_state = static_cast<uint8_t>(detail::member_scope_state::none);
                if (f.code->takes_static_scope()) { scope_running_static(f); }
                return;
            }
            detail::compute_member_scope(*f.locals, f.entry_env.get(), frame_env);
        }
        JAI_FORCEINLINE detail::member_scope_state frame_scope_state(const frame& f) const {
            return f.locals ? static_cast<detail::member_scope_state>(f.locals->scope_state)
                            : detail::member_scope_state::none;
        }
        // The env-resolved identifier node pinned for the executing ip (chunk::ident_nodes),
        // null when the instruction has none
        const identifier_expr* ident_node_at(const frame& f) const {
            const chunk& code = *f.code;
            if (code.ident_nodes.size() <= f.ip || code.ident_nodes[f.ip] == k_invalid_u32) { return nullptr; }
            return static_cast<const identifier_expr*>(code.nodes[code.ident_nodes[f.ip]].get());
        }
        bool frame_scope_active(const frame& f) const {
            const auto s = frame_scope_state(f);
            return s == detail::member_scope_state::instance ||
                   s == detail::member_scope_state::statics;
        }

        // The member-miss proof's subjects: the receiver's script class (instance scope) and the declaring class; false when either
        // is a class the proof does not cover (a host class or base: its properties and lanes answer outside the epochs)
        static bool member_miss_subject(const class_definition* cd) {
            return !cd || (cd->is_script_class() && !cd->find_cpp_base_class());
        }
        const class_definition* member_miss_dynamic_class(frame& f) const {
            const script_value& this_val = *f.locals->scope_this;
            if (this_val.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
            auto* oh = const_cast<script_value&>(this_val).unchecked_get_object_storage().get();
            if (!oh || !oh->is_instance()) { return nullptr; }
            const auto* instance = oh->unchecked_instance();
            return instance->get_class_definition();
        }
        // true: no member of the frame's scope can answer sym (the proof armed at this site holds)
        bool member_miss_proven(frame& f, size_t cache_slot, uint64_t sym) {
            if (cache_slot == SIZE_MAX) { return false; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows || rows->size() <= cache_slot) { return false; }
            const env_lookup_cache_entry& e = (*rows)[cache_slot];
            if (e.miss_sym != sym || e.miss_sym == 0) { return false; }
            const class_definition* st = f.locals->scope_static;
            if (st != e.miss_static || (st && st->method_epoch() != e.miss_static_epoch)) { return false; }
            const auto state = frame_scope_state(f);
            if (state == detail::member_scope_state::statics) { return e.miss_dynamic == nullptr; }
            if (state != detail::member_scope_state::instance || !f.locals->scope_this) { return false; }
            const class_definition* dyn = member_miss_dynamic_class(f);
            if (!dyn) { return false; }
            if (dyn == e.miss_dynamic) { return dyn->method_epoch() == e.miss_dynamic_epoch; }
            // a base method running on another receiver class: the site's second class row (main engine)
            if (parallel_worker_ || cache_slot >= f.code->member_miss_alt.size()) { return false; }
            const chunk::member_miss_row& alt = f.code->member_miss_alt[cache_slot];
            return alt.dyn == dyn && dyn->method_epoch() == alt.epoch;
        }
        // after a full probe missed (no field, method or static of the name)
        void member_miss_arm(frame& f, size_t cache_slot, uint64_t sym) {
            if (cache_slot == SIZE_MAX || sym == 0) { return; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows) { return; }
            if (rows->size() < f.code->code.size() * 3) [[unlikely]] { rows->resize(f.code->code.size() * 3); }
            if (rows->size() <= cache_slot) { return; }
            const class_definition* st = f.locals->scope_static;
            const class_definition* dyn = nullptr;
            const auto state = frame_scope_state(f);
            if (state == detail::member_scope_state::instance) {
                if (!f.locals->scope_this || !(dyn = member_miss_dynamic_class(f))) { return; }
            } else if (state != detail::member_scope_state::statics) {
                return;
            }
            if (!member_miss_subject(st) || !member_miss_subject(dyn)) { return; }
            env_lookup_cache_entry& e = (*rows)[cache_slot];
            if (!parallel_worker_ && dyn && e.miss_sym == sym && e.miss_static == st && e.miss_dynamic && e.miss_dynamic != dyn) {
                if (f.code->member_miss_alt.size() <= cache_slot) { f.code->member_miss_alt.resize(f.code->code.size() * 3); }
                if (cache_slot < f.code->member_miss_alt.size()) {
                    f.code->member_miss_alt[cache_slot] = chunk::member_miss_row{static_cast<const class_definition*>(e.miss_dynamic), e.miss_dynamic_epoch};
                }
            }
            e.miss_sym = sym;
            e.miss_static = st;
            e.miss_static_epoch = st ? st->method_epoch() : 0;
            e.miss_dynamic = dyn;
            e.miss_dynamic_epoch = dyn ? dyn->method_epoch() : 0;
        }

        // The non-slot rungs of the member-scope ladder for POINTER resolvers (the
        // funnel twins of the interpreter's scoped_env_lookup): own scopes below the
        // floor, then fields/statics, then (post-member-miss) the per-site cache and
        // the definition/global chain. A member METHOD answers nullptr - it shadows,
        // and only value/callee sites mint.
        script_value* member_scope_env_lookup(frame& f, uint64_t symbol_id, size_t cache_slot) {
            if (lazy_method_frame(f)) {
                if (script_value* ic_field = this_field_ic_probe(f, cache_slot, symbol_id)) { return ic_field; }
            }
            if (script_value* own = detail::own_scope_lookup(environment_.get(), f.locals->scope_floor, symbol_id)) {
                return own;
            }
            if (script_value* ic_field = this_field_ic_probe(f, cache_slot, symbol_id)) {
                return ic_field;   // the walk-miss proof covers the own scopes; a field is the probe's first rung
            }
            if (member_miss_proven(f, cache_slot, symbol_id)) {
                if (script_value* cached = env_lookup_cached(f, cache_slot, symbol_id)) {
                    return cached;
                }
                return f.locals->scope_floor ? f.locals->scope_floor->get_value_ptr(symbol_id)
                                             : environment_->get_value_ptr(symbol_id);
            }
            auto hit = detail::probe_member_scope(frame_scope_state(f), f.locals->scope_this,
                                                  f.locals->scope_static, symbol_id, /*want_methods*/ false, parallel_method_pins_);
            if (hit) {
                if (hit.class_def && hit.class_def->chain_has_nonpublic() &&
                    !detail::bare_member_access(hit, symbol_id, frame_access_context(f))) [[unlikely]] {
                    return nullptr;   // out of reach: the value site raises the access text
                }
                if (hit.what == detail::member_probe_hit::kind::field && hit.instance) {
                    this_field_ic_arm(f, cache_slot, hit.instance, symbol_id);
                }
                return hit.value_ptr;   // a C++ property answers nullptr: a shadow, minted by value sites
            }
            if (detail::member_scope_has_method(frame_scope_state(f), f.locals->scope_this,
                                                f.locals->scope_static, symbol_id)) {
                return nullptr;
            }
            member_miss_arm(f, cache_slot, symbol_id);
            if (cache_slot != SIZE_MAX) {
                if (script_value* cached = env_lookup_cached(f, cache_slot, symbol_id)) {
                    return cached;
                }
            }
            return f.locals->scope_floor ? f.locals->scope_floor->get_value_ptr(symbol_id)
                                         : environment_->get_value_ptr(symbol_id);
        }

        // Env-lazy method frames (the common all-public case) resolve with the current
        // env AS the scope floor: own_scope_lookup walks zero envs, so no env variable can
        // shadow a field regardless of the engine-wide serial - class identity + slot are
        // the whole proof. Eager frames keep the serial (their scope env sits below the
        // floor and may define). Loop scopes churning the serial (top-level loop bodies,
        // constructions) no longer starve lazy methods' field caches.
        // a method frame that runs over its definition environment (no frame env: entry_env null) has no scopes of its own, so a member
        // outranks every environment name whatever the env serial says (lazy_frame_no_own_scopes' answer, read off the frame)
        static bool lazy_method_frame(const frame& f) noexcept {
            return f.locals && f.locals->is_method && !f.entry_env && !f.top_level;
        }
        bool lazy_frame_no_own_scopes(frame& f) {
            ensure_frame_member_scope(f, environment_.get());
            return f.locals && frame_scope_state(f) == detail::member_scope_state::instance &&
                   f.locals->scope_floor == environment_.get();
        }

        // This-field IC probe (bare method-field reads, the BST/gameplay heat): the
        // site's entry carries a serial-guarded WALK-MISS PROOF — while the engine-wide
        // env serial is unchanged since a full walk missed here, no env cell anywhere
        // can shadow the symbol, so resolution jumps straight to the receiver's field
        // cell. find_field_value re-derives slot/class per access: polymorphic
        // receivers and hot reload stay correct with no identity compare. Main engine
        // only (workers keep their private machinery); method-locals frames only so
        // this-resolution is one pointer read.
        script_value* this_field_ic_probe(frame& f, size_t cache_slot, uint64_t sym) {
            if (cache_slot == SIZE_MAX) { return nullptr; }
            if (!f.locals || !f.locals->is_method || !f.locals->this_object_ptr) { return nullptr; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows) { return nullptr; }
            auto& cache = *rows;
            if (cache.size() <= cache_slot) { return nullptr; }
            const auto& entry = cache[cache_slot];
            if (entry.this_field_serial == 0 || entry.this_field_sym != sym) { return nullptr; }
            if (!lazy_method_frame(f) && entry.this_field_serial != env_symbolizer_->env_epoch() && !lazy_frame_no_own_scopes(f)) { return nullptr; }
            script_value& this_val = f.locals->get_this();
            if (!this_val.is_object() || this_val.is_null()) { return nullptr; }
            // Raw extraction (get_class_instance's exact ladder minus its handle
            // copies): the frame's this anchor pins the instance for the whole call,
            // so a raw pointer over the op is sound.
            auto* oh = this_val.unchecked_get_object_storage().get();
            if (!oh || !oh->is_instance()) { return nullptr; }
            auto* instance = oh->unchecked_instance();
            if (!instance) { return nullptr; }
            if (entry.this_field_class &&
                entry.this_field_class == static_cast<const void*>(instance->get_class_definition())) {
                // Absent/invalid cell returns null -> the caller's full ladder handles
                // defaults/errors exactly as a find_field_value miss would
                return instance->field_slot_value(entry.this_field_slot);
            }
            // another class at the site: a C++ property's placeholder is no cell (the object answers, through the member probe)
            if (const class_definition* cd = instance->get_class_definition()) {
                if (!parallel_worker_ && cache_slot < f.code->this_field_alt.size() && f.code->this_field_alt[cache_slot].cd == cd) {
                    return instance->field_slot_value(f.code->this_field_alt[cache_slot].slot);
                }
                const uint32_t slot = cd->field_slot(sym);
                if (slot != class_definition::k_no_field_slot && cd->slot_is_cpp_property(slot)) { return nullptr; }
                if (slot != class_definition::k_no_field_slot && !parallel_worker_) {
                    // the id->slot mapping is append-only for a class object's lifetime: the pair stays true
                    if (f.code->this_field_alt.size() <= cache_slot) { f.code->this_field_alt.resize(f.code->code.size() * 3); }
                    if (cache_slot < f.code->this_field_alt.size()) { f.code->this_field_alt[cache_slot] = chunk::this_field_row{cd, slot}; }
                    return instance->field_slot_value(slot);
                }
            }
            return instance->find_field_value(sym);
        }
        // Method-IC field-shadow guard: a field named like the method shadows it. The
        // class-level answer is memoized at IC arm (mic_field_free, valid under the
        // mic's method_epoch - every field-set mutation bumps it); only an instance that
        // grew user fields at runtime re-asks has_field.
        static bool mic_field_shadowed(const call_site& site, const class_instance& inst, uint64_t id) {
            if (site.mic_field_free) { return false; }
            return inst.has_field(id);
        }
        static bool probe_field_shadowed(const call_site& site, const class_instance& inst, uint64_t id) {
            if (site.probe_field_free) { return false; }
            return inst.has_field(id);
        }
        static bool native_field_shadowed(const call_site& site, const class_instance& inst, uint64_t id) {
            if (site.nat_field_free) { return false; }
            return inst.has_field(id);
        }
        // A bound method's direct lane at a method call site (detail/host_member_access.hpp host_method_fill): the receiver class's
        // own, or a script layer's C++ base's. True when the lane ran the call (out holds the status); false sends the call on.
        // The object the site's lane runs on for this receiver (site.nat_hit.entry), else null: the call goes on
        void* native_site_self(const call_site& site, class_definition& cd, class_instance& inst, uint64_t id, const void*& entry);
        // a worker's: the region pins the host method, the call's arity is neither serial nor a mutation of an object the chunk did not make
        // (the pinned call raises those), and the worker's own row holds the lane
        void* worker_native_self(const frame& f, const call_site& site, class_definition& cd, class_instance& inst, uint64_t id, size_t argc, const void*& entry);
        void worker_native_refill(worker_chunk_env_cache::native_row& row, class_definition& cd, class_instance& inst, uint64_t id, uint64_t stamp);
        void native_site_refill(const call_site& site, class_definition& cd, const script_value::object_holder& receiver, uint64_t id, uint64_t stamp);
        // A bare C++ holder at a call or member site (what a host call's T& makes) runs on the same rows and lanes. Its class is asked of the
        // engine by the type id it holds at every touch, so the row of a class since bound again never answers. Null: the general path (a
        // worker's, whose region pins the call; the reference backend's; another engine's object; a coroutine's handle)
        class_definition* bare_host_class(const script_value& receiver) const;
        std::optional<op_status> call_bare_host_method(const call_site& site, const script_value& receiver, uint64_t id, size_t args_base, size_t argc);
        // a data member read into `read`, or `stored` written to it (the other null); false: the general path
        bool touch_bare_host_member(const chunk& code, const script_value& receiver, member_expr* expr, size_t site, script_value* read, const script_value* stored);
        // the instance a host-method call's receiver holds when the site's ordinary-path memo answers it, else null
        class_instance* ordinary_site_instance(const call_site& site, const script_value& receiver) const;
        void ordinary_site_arm(const call_site& site, const script_value& receiver, uint64_t member_id);
        // A bare name read in a method that names a C++ member of the receiver: the value through the lane the slot holds for
        // the receiver's class (never fills), and the fill once the member probe answered cpp_property
        bool bare_host_read(frame& f, size_t cache_slot, script_value& out);
        bool bare_host_fill_read(frame& f, size_t cache_slot, uint64_t sym, class_instance* inst, script_value& out);
        void this_field_ic_arm(frame& f, size_t cache_slot, class_instance* instance, uint64_t sym) {
            if (cache_slot == SIZE_MAX) { return; }
            if (!f.locals || !f.locals->is_method) { return; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows) { return; }
            auto& cache = *rows;
            // env_lookup_cached sizes this vector on ITS fill path; a method body that
            // only reads fields resolves at the member probe and never gets there
            if (cache.size() < f.code->code.size() * 3) [[unlikely]] {
                cache.resize(f.code->code.size() * 3);
            }
            if (cache.size() <= cache_slot) { return; }
            auto& entry = cache[cache_slot];
            entry.this_field_serial = env_symbolizer_->env_epoch();
            class_definition* cd = instance ? instance->get_class_definition() : nullptr;
            // Re-arm after serial churn (eager frames, constructions): the class's id->slot
            // mapping is append-only, so a same-class re-arm keeps slot and store facts
            if (cd && entry.this_field_class == static_cast<const void*>(cd) && entry.this_field_sym == sym) { return; }
            entry.this_field_sym = sym;
            entry.this_field_class = nullptr;
            entry.this_field_slot = 0xFFFFFFFFu;
            entry.this_store_state = 0;
            if (cd) {
                const uint32_t slot = cd->field_slot(sym);
                if (slot != class_definition::k_no_field_slot) {
                    entry.this_field_class = cd;
                    entry.this_field_slot = slot;
                }
            }
        }
        // a store the checker resolved to a field of the method's class (no local of the name, no user accessor, not a global-tier
        // name): no environment cell can take the name, so the entry's walk-miss proof holds whatever the epoch
        bool stamped_this_field_store(const frame& f, uint64_t sym) const {
            const identifier_expr* id = ident_node_at(f);
            return id && id->binding.is(name_binding::field) && id->symbol_id == sym;
        }
        // Store-side this-field IC (bare method-field writes): the read proof plus the
        // arm-time facts of the store landing. Returns the live cell, or null for the ladder.
        script_value* this_field_store_probe(frame& f, size_t cache_slot, uint64_t sym, type_info*& declared_out) {
            if (cache_slot == SIZE_MAX) { return nullptr; }
            if (!f.locals || !f.locals->is_method || !f.locals->this_object_ptr) { return nullptr; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows) { return nullptr; }
            auto& cache = *rows;
            if (cache.size() <= cache_slot) { return nullptr; }
            const auto& entry = cache[cache_slot];
            if (entry.this_store_state != 1 || entry.this_field_sym != sym) { return nullptr; }
            if (!lazy_method_frame(f) && entry.this_field_serial != env_symbolizer_->env_epoch() && !lazy_frame_no_own_scopes(f) && !stamped_this_field_store(f, sym)) { return nullptr; }
            script_value& this_val = f.locals->get_this();
            if (!this_val.is_object() || this_val.is_null()) { return nullptr; }
            auto* oh = this_val.unchecked_get_object_storage().get();
            if (!oh || !oh->is_instance()) { return nullptr; }
            auto* instance = oh->unchecked_instance();
            if (!instance) { return nullptr; }
            class_definition* cd = instance->get_class_definition();
            if (!cd || entry.this_field_class != static_cast<const void*>(cd) ||
                entry.this_store_epoch != cd->method_epoch()) { return nullptr; }
            script_value* cell = instance->field_slot_value(entry.this_field_slot);
            if (!cell) { return nullptr; }
            declared_out = entry.this_store_type;
            return cell;
        }
        void this_field_store_arm(frame& f, size_t cache_slot, class_instance* instance, uint64_t sym) {
            this_field_ic_arm(f, cache_slot, instance, sym);
            if (cache_slot == SIZE_MAX || !f.locals || !f.locals->is_method) { return; }
            std::vector<env_lookup_cache_entry>* rows = frame_lookup_rows(f);
            if (!rows) { return; }
            auto& cache = *rows;
            if (cache.size() <= cache_slot) { return; }
            auto& entry = cache[cache_slot];
            class_definition* cd = instance ? instance->get_class_definition() : nullptr;
            if (!cd || entry.this_field_class != static_cast<const void*>(cd)) { return; }
            if (entry.this_store_state == 1 && entry.this_store_epoch == cd->method_epoch()) { return; }   // facts still valid
            if (auto cpp_base = cd->find_cpp_base_class(); cpp_base && cpp_base->get_property_setter_id(sym) != 0) { return; }
            entry.this_store_type = cd->get_field_declared_type(sym).get();
            entry.this_store_epoch = cd->method_epoch();
            entry.this_store_state = 1;
        }

        // Frame-twin of environment::get_value_ptr's method-kind fallback (receiver
        // fields, then class statics) for method-lazy frames — env-resolved eager
        // frames never miss into this. KEEP BYTE-PARALLEL with environment.cpp.
        // The bare-name ref-bind rung after the slot/env/this-member misses: a hybrid's
        // C++ property on the frame's receiver mints a CPP-MEMBER / PROPERTY reference
        // (nullopt = not a property here; the caller keeps its undefined-variable text).
        // Defined in vm_backend.cpp (needs detail/ref_lvalue.hpp).
        std::optional<checked_result<script_value>> bind_bare_cpp_property_ref(frame& f, uint64_t sym, environment* env = nullptr);
        script_value* frame_this_member_ptr(frame& f, uint64_t sym) {
            if (!f.locals || !f.locals->is_method || !f.locals->this_object_ptr) { return nullptr; }
            script_value& this_val = f.locals->get_this();
            if (!this_val.is_object() || this_val.is_null()) { return nullptr; }
            auto instance = this_val.get_class_instance();
            if (!instance) { return nullptr; }
            if (const class_definition* def = instance->get_class_definition(); def && def->chain_has_nonpublic() &&
                !detail::enforce_member_access(def, sym, frame_access_context(f))) [[unlikely]] {
                return nullptr;   // out of reach: frame_bare_member_access names the text
            }
            // A C++ property has no cell: the pointer form answers null (the ref arms mint instead)
            if (detail::cpp_property_getter_id(instance.get(), sym)) { return nullptr; }
            script_value& field_ref = instance->get_field(sym, false);
            if (!field_ref.is_invalid()) { return &field_ref; }
            return detail::bare_static_cell(frame_declaring_class(f), instance->get_class_definition(), sym, parallel_method_pins_);
        }
        // The class whose code the frame runs (a bare static's lookup origin): stamped on method
        // frames, else the lexical access context
        class_definition* frame_declaring_class(const frame& f) const {
            if (f.locals && f.locals->is_method && f.locals->scope_static) { return f.locals->scope_static; }
            return detail::lexical_access_class(environment_.get());
        }
        // A reference to a bare member out of reach names the access text, never the undefined one
        checked_result<void> frame_bare_member_access(frame& f, uint64_t sym) {
            if (!f.locals) { return {}; }
            ensure_frame_member_scope(f, environment_.get());
            if (!frame_scope_active(f)) { return {}; }
            auto hit = detail::probe_member_scope(frame_scope_state(f), f.locals->scope_this, f.locals->scope_static, sym,
                                                  /*want_methods*/ false);
            return hit ? detail::bare_member_access(hit, sym, frame_access_context(f)) : checked_result<void>{};
        }
        op_status member_access_value(frame& f, const script_value& raw_object, member_expr* expr, script_value& out,
                                      bool as_callee = false);
        op_status static_member_value(frame& f, member_expr* expr, script_value& out, size_t cache_slot = SIZE_MAX);
        // consumable: the store's own operand, which a converting constructor may take as its parameter
        op_status assign_member(frame& f, const script_value& object_value, member_expr* member, const script_value& value,
                                script_value* consumable = nullptr);
        // The field-write landing op_set_member and op_member_compound share: the proven
        // field write, then the write-side site IC (member_ic at ins_index). nullopt = the
        // general assign_member ladder runs; a value is the landed store's status.
        std::optional<op_status> member_field_write_fast(frame& f, size_t ins_index, member_expr* member,
                                                         const script_value& dereferenced, const script_value& value,
                                                         script_value* consumable = nullptr);
        op_status store_static_target(frame& f, member_expr* member, const script_value& result, script_value* stored_out = nullptr, script_value* consumable = nullptr);
        // ns::x = v / op= / ++ on a namespace variable's cell, and a namespace's variable declaration run in its scope
        // (detail/namespace_scope.hpp)
        op_status store_namespace_cell(const detail::namespace_store_target& target, member_expr* member, const script_value& value, script_value* consumable, script_value* stored_out);
        // the engine's listing sink: the compiler lists its regions while a sink is set, and every chunk this backend
        // compiles is handed to the sink disassembled, in compile order (engine::disassembly_sink)
        void note_compiled(const std::shared_ptr<chunk>& compiled);
        void note_outdatable(const std::shared_ptr<chunk>& compiled);
        void drop_outdated_code() override;
        op_status exec_namespace_variable(const declaration_ptr& member_decl, script_namespace_data& ns_data, uint64_t namespace_id);
        op_status invoke_callee(frame& f, script_value&& callee, std::vector<script_value>& arguments, const call_site& site);
        op_status invoke_native(frame& f, const script_function& func, std::vector<script_value>& arguments, const call_site& site);
        op_status invoke_native_call(frame& f, const script_function& func, std::vector<script_value>& arguments, const call_site& site);
        op_status profiled_invoke_native(frame& f, const script_function& func, std::vector<script_value>& arguments, const call_site& site);
        // Typed bound-method mint for this-fallback identifier resolutions (bare
        // sibling calls): call paths recover the payload (kind bound_method) and enter
        // the method in-loop; every other caller gets make_bound_method's exact
        // behavior from script_callable_thunk::operator().
        script_value make_bound_method_thunk(const script_value& this_val, script_value method);
        bool scope_takes_callee(const frame& f, const call_site& site, uint64_t sym);
        op_status probe_own_member(frame& f, const call_site& site, size_t argc);
        bool park_sibling_method(frame& f, const call_site& site);
        int worker_park_sibling(frame& f, const call_site& site);
        void arm_sibling_method(frame& f, const call_site& site, const script_value& resolved);
        // a method site's rows past the mono row (call_site::mic_poly, mic_more): the overflow row of cd at any epoch; the polymorphic or
        // overflow row of cd; the polymorphic row's next slot, the row it held moving into the overflow rows (the caller writes the slot);
        // an arm at the cap; a site at the cap; the overflow row of a class the mono row takes again dropped (its method value with it)
        static call_site::mic_entry* mic_overflow_row(const call_site& site, const class_definition* cd);
        static call_site::mic_entry* mic_held_row(const call_site& site, const class_definition* cd);
        static bool mic_holds(const call_site& site, const class_definition* cd);
        checked_result<const std::shared_ptr<function_decl>*> overload_of(const script_method_dispatch& md, const script_value* args, size_t argc) const;
        static call_site::mic_entry& mic_next_poly_slot(const call_site& site);
        static bool mic_capped_arm(const call_site& site, const class_definition* cd, uint64_t member_id, const script_value& method,
                                   const std::shared_ptr<function_decl>* resolved);
        static bool mic_at_cap(const call_site& site) { return site.mic_more && site.mic_more->keys.size() >= call_site::k_mic_overflow_cap; }
        static void mic_drop_overflow_row(const call_site& site, const class_definition* cd);
        static void arm_method_row(const call_site& site, const class_definition* cd, uint64_t member_id, const script_value& method,
                                   const std::shared_ptr<function_decl>* resolved);
        // ONE native boundary for the direct dispatches (builtin methods, coroutine
        // resume): routine errors travel as checked_result -> raise_from; the catch is
        // last-ditch armor for callees that physically throw C++ (host-bound methods,
        // legacy throwing accessors), converting exactly like invoke_callee's opaque
        // branch. Out-of-line + noinline so opcode bodies stay EH-free; dies once the
        // engine no-throw conversion starves it.
        template <typename Call>
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        op_status guarded_native_call(Call&& call);

        op_status exec_class_decl_node(class_decl* decl);   // null: the instances of generics an enum's declaration let go
        op_status run_class_decl(class_decl* decl);         // the same, what it throws made the statement's own unwinding
        op_status exec_namespace_decl_node(namespace_decl* decl);

        // Op failures write details here (only via raise_); returns carry op_status.
        error_propagator pending_error_{};
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        op_status raise_(std::error_code ec, std::string_view msg = {}, uint64_t sym = 0, uint64_t sym2 = 0) {
            pending_error_ = error_propagator{ec, msg, sym, sym2};
            return op_status::failed;
        }
        // not_a_function with the family-B text (name_id 0 = computed callee)
        op_status raise_not_callable(uint64_t name_id, const script_value& callee);
        op_status raise_from(const error_propagator& prop) {
            pending_error_ = prop;
            return op_status::failed;
        }
        template <typename T>
        op_status raise_from(const checked_result<T>& r) {
            pending_error_ = r.error_value();
            return op_status::failed;
        }
        op_status vm_check(op_status s) { return s; }
        template <class T>
        op_status vm_check(const checked_result<T>& r) { return r ? op_status::ok : raise_from(r); }
        // a compound assignment whose operator threw: nothing is stored, and the value a consumer would take is the unwind's to drop
        // A compound's value; one its statement drops dies in the store, ahead of the right-hand temporary the store holds (C++: temporaries die
        // in the reverse of their making; KEEP BYTE-PARALLEL with the interpreter's visit_assignment_expr_t)
        void push_compound_value(const frame& f, uint32_t flags, script_value&& value) {
            stack_.push_back((flags & compound_flag_no_result) || next_op_discards_result(f) ? make_null() : std::move(value));
        }
        op_status compound_unwound(bool no_result) { if (!no_result) { stack_.push_back(make_null()); } return op_status::ok; }
        // a store whose conversion threw (a converting constructor, to_X()): the target keeps its value, and the full store's one pushed value is the unwind's to drop
        op_status store_unwound() { stack_.push_back(make_null()); return op_status::ok; }

        op_status exec_load(frame& f, const vm_instruction& ins);
        op_status exec_load_slot(frame& f, const vm_instruction& ins);
        op_status exec_load_impl(frame& f, const vm_instruction& ins);
        op_status exec_store(frame& f, const vm_instruction& ins);
        op_status exec_compound_store(frame& f, const vm_instruction& ins);
        op_status exec_compound_store_full(frame& f, const vm_instruction& ins);
        op_status exec_compound_store_name(frame& f, const vm_instruction& ins);
        op_status compound_append_string(script_value& slot, const vm_instruction& ins);
        std::optional<op_status> index_text_append(frame& f);
        checked_result<void> bind_operand(const script_value& self, uint64_t id, script_value& operand);
        checked_result<script_value> table_operator_call(const script_value& taker, std::string_view name, const script_value& left, const script_value& operand);
        std::optional<op_status> member_text_append(frame& f, size_t ins_index, member_expr* member, const script_value& object,
                                                    script_value& current, const script_value& right);
        std::optional<op_status> host_member_text_append(frame& f, size_t ins_index, member_expr* member, const script_value& object,
                                                         script_value& current, const script_value& right);
        std::optional<op_status> static_text_append(frame& f, member_expr* member, script_value& current, const script_value& right);
        std::optional<op_status> field_cell_text_append(script_value* cell, const class_definition* cd, uint64_t field_id,
                                                        script_value& current, const script_value& right, bool charge);
        class_instance* plain_member_store_slot(frame& f, size_t ins_index, member_expr* member, const script_value& object, uint32_t& slot);
        void append_text_in_place(script_value& target, const script_value& rhs, bool replacing);
        op_status exec_incdec(frame& f, const vm_instruction& ins);
        op_status exec_decl_var(frame& f, const vm_instruction& ins);
        op_status exec_decl_var_full(frame& f, const vm_instruction& ins);
        [[nodiscard]] checked_result<script_value> compound_value(token_type op, const script_value& current, const script_value& right, bool incdec = false,
                                                                  bool text_slot = false);
        op_status bind_default_parameter(frame& f, const variable_decl* decl);   // a parameter's default as a form's declaration binds it: bind_parameters's by-value lane over the popped value
        op_status exec_decl_ref_ident(frame& f, const vm_instruction& ins);
        op_status exec_decl_ref_value(frame& f, const vm_instruction& ins);
        op_status bind_element_declaration(frame& f, const vm_instruction& decl_ins, const strong_ptr<script_array>& node, size_t index, type_info* constraint);
        op_status exec_binary(frame& f, const vm_instruction& ins);
        bool stack_numeric_rows(script_value& l, const script_value& r, token_type op);
        op_status exec_call_temp(frame& f, const vm_instruction& ins);   // a call's result into a compiler temp (op_call_temp)
        // A class operator the checker proved (op_class_operator): a method frame while the site's row holds the left operand's class, else
        // the general operation, which arms the row
        op_status exec_class_operator(frame& f, const vm_instruction& ins);
        op_status class_operator_general(frame& f, const vm_instruction& ins);
        bool operand_is_place(frame& f, const call_site& site) noexcept;
        JAI_NOINLINE op_status class_operator_by_reference(frame& f, const vm_instruction& ins, const call_site& site, size_t args_base, bool& entered);
        void arm_operator_site(const chunk& code, const call_site& site, uint64_t member_id, const script_value& receiver, const script_value* args, size_t argc);
        op_status class_compound_general(frame& f, const call_site& site);
        bool operator_answers(const chunk& code, const call_site& site, const class_definition* cd, uint64_t operator_id, const function_decl& fn) const;
        bool operator_takes(const call_site& site, const script_value& receiver, const script_value& value) const;
        static bool record_frame(const vm_backend& vm, const frame& f) noexcept {
            return vm.call_records_top_ && &vm.call_records_[vm.call_records_top_ - 1]->f == &f;
        }
        JAI_NOINLINE void value_local_slot_survives(frame& f, uint32_t slot, script_value& a_slot, bool inlined);   // inlined: an inlined callee's local, in a temp above the frame's own slots
        JAI_NOINLINE void value_locals_leave(frame& f);
        op_status exec_get_member_path(frame& f, const vm_instruction& ins);
        const script_value* path_index_value(frame& f, const fused_operand& index);
        // regex(literal pattern[, flags]): the value over the pattern compiled at load while the callee is the engine's
        // constructor, else the call with the literal texts (the interpreter's visit_call_expr_t takes the same branch)
        op_status exec_regex_constant(frame& f, const vm_instruction& ins);
        // reflect::is_instance_of(x, "T") with a literal class name: the instance test in place, else the call through the site
        const script_value* namespace_cell_value(frame& f, const fused_operand& operand, std::optional<script_value>& scratch);
        const script_value* namespace_callee_binding(frame& f, const call_site& site);
        const script_value* qualified_callee_cell(frame& f, const chunk::namespace_cell& row);
        const script_value* static_free_twin(const script_value* bound);
        // what a call by a row's name binds: the cell a qualified read reaches from a_scope, or the static of the code's class a bare callee
        // names; null where the read itself answers
        const script_value* namespace_row_cell(const chunk& code, const chunk::namespace_cell& row, environment& a_scope, const class_definition* a_accessor);
        const script_value* static_member_cell(const member_expr* expr, environment& a_scope, const class_definition* a_accessor) const;
        op_status exec_format_call(frame& f, const vm_instruction& ins);
        op_status park_callee(frame& f, const call_site& site, size_t argc, const script_value& callee_value);
        const script_value* program_callee_binding(frame& f, const call_site& site);
        // A reference a lane may read through before it knows it will land: every mode but
        // the binder-property ones (their deref runs the getter, which a host can observe,
        // and a lane that misses after reading would run it again on the general path)
        JAI_NOINLINE static bool lane_elem_place_silent(const script_value::reference_place& r) noexcept;
        inline static bool lane_deref_silent(const script_value& v) noexcept {
            if (v.holds_place()) {
                const auto* const r = v.place_record();
                return !r->is_element() || lane_elem_place_silent(*r);
            }
            const auto* const h = v.get_reference_holder();
            return h && !h->property;
        }
        // Cold helpers extracted out of run_dispatch_loop so the single dispatch loop holds zero non-trivial stack locals
        JAI_NOINLINE bool dispatch_member_store_slow(frame& f, size_t at, const vm_instruction& ci, class_instance* inst, const script_value* val, script_value* base, uint32_t from);
        JAI_NOINLINE void exec_scope_push();
        JAI_NOINLINE void exec_discard_top();
        JAI_NOINLINE op_status exec_parallel_advance(script_value& counter);
        JAI_NOINLINE op_status exec_parallel_element(size_t at, const vm_instruction& ins);
        JAI_NOINLINE void exec_to_bool();
        JAI_NOINLINE void exec_deref_top(frame& f, const vm_instruction& ins);
        script_value* kept_slot(frame& f, uint32_t slot) noexcept { return f.code->kept_on_stack ? &stack_[f.stack_base + slot] : frame_slot(f, slot); }
        size_t kept_handles(frame& f, const script_value& value) noexcept;
        JAI_NOINLINE void exec_stack_trivial(frame& f, const vm_instruction& ins);
        JAI_NOINLINE bool exec_null_guard(bool coalesce);
        JAI_NOINLINE bool exec_jump_cond_slow();
        JAI_NOINLINE void reg_condition_to_bool(frame& f, uint8_t at);
        JAI_NOINLINE op_status exec_entry_return(frame& f, const vm_instruction& ins);
        JAI_NOINLINE void exec_implicit_return();
        JAI_NOINLINE op_status exec_error_op(frame& f, const vm_instruction& ins);
        JAI_NOINLINE op_status exec_loop_back_slow();
        JAI_NOINLINE op_status exec_yield_dispatch(frame& f, const vm_instruction& ins);
        // a chunk whose cursor marks close and open again: a body's (body_chunks_) or a program's while run_program runs it
        bool lean_entry_closes(const chunk* code) const;
        std::vector<const chunk*> running_programs_;   // the programs run_program is running, the innermost last
        // a closed range-for cursor mark: its chunk, instruction and mark, and the budget poll at which it opens again
        struct lean_backoff_entry { chunk* code; uint32_t ip; uint8_t lean; uint64_t due; };
        std::vector<lean_backoff_entry> lean_backoff_;
        uint64_t lean_polls_ = 0;
        void rearm_lean_entries();
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        // a worker's row for a call site's parked callee (null: the chunk has no record on this worker,
        // or the site is another chunk's)
        JAI_FORCEINLINE worker_chunk_env_cache::call_ic* worker_call_ic(const frame& f, const call_site& site) {
            worker_chunk_env_cache* rec = worker_chunk_record(f.code);
            const size_t i = rec ? index_within(site, f.code->call_sites) : SIZE_MAX;
            if (i == SIZE_MAX) { return nullptr; }
            if (!rec->rows_sized) [[unlikely]] { size_worker_rows(*rec); }
            return &rec->call_ics[i];
        }
        // the lookup rows of the frame's chunk: the chunk's own on the main engine, a worker's own in its record of the chunk, sized once
        // so the frames' tables never move (null: the chunk has no record on this worker)
        std::vector<env_lookup_cache_entry>* frame_lookup_rows(const frame& f) {
            if (cached_global_env_) { return &f.code->env_lookup_cache; }
            if (!parallel_worker_) { return nullptr; }
            worker_chunk_env_cache* rec = worker_chunk_record(f.code);
            if (!rec) { return nullptr; }
            if (rec->entries.size() < f.code->code.size() * 3) [[unlikely]] { rec->entries.resize(f.code->code.size() * 3); }
            return &rec->entries;
        }
        // a worker frame's own lookup row for cache_slot, the frame's table found once (null: the chunk has no record on this worker)
        const env_lookup_cache_entry* worker_armed_entry(frame& f, size_t cache_slot) {
            if (f.env_table_code == f.code) { return cache_slot < f.code->code.size() * 3 ? &f.env_table[cache_slot] : nullptr; }
            env_lookup_cache_entry* e = cache_slot < f.code->code.size() * 3 ? worker_env_cache_slot(f.code, cache_slot) : nullptr;
            if (e) { f.env_table_code = f.code; f.env_table = e - cache_slot; }
            return e;
        }
        bool comparison_free(const script_value& v);
        const uint64_t* layout_gen_ = nullptr;   // engine::layout_generation
        const uint64_t* class_definition_epoch_ = nullptr;   // engine::class_definition_epoch_counter
        void bind_member_layout(frame& f, const chunk& body, class_instance* receiver = nullptr);
        void bind_member_layout_out_of_line(frame& f, const chunk& body, class_instance* receiver);
        void bind_captured_receiver(frame& f, const script_defined_function& function);
        void unbind_frame_layouts() noexcept;
        void look_up_at_call(pending_callee& waiting) noexcept;
        script_value static_callee(const script_defined_function& twin) const;
        JAI_NOINLINE op_status callee_at_call(frame& f, const call_site& site, pending_callee& pc);
        JAI_NOINLINE void scope_running_static(frame& f) noexcept;
        bool member_layout_same(const chunk& body, const class_definition* cd);
        bool member_layout_same_out_of_line(const chunk& body, const class_definition* cd);
        bool member_layout_verdict(const chunk& body, const class_definition* cd);
        bool park_frame_sibling(frame& f, const call_site& site);
        uint8_t lean_method_site(const chunk& code, const call_site& site) const;
        void arm_super_row(const frame& f, const call_site& site, uint64_t member_id, size_t args_base, size_t argc);
        // What every lean entry of one method overload decides alike, built when a call's lane first pushes a lean frame for it and kept on its
        // dispatcher for the dispatcher's life (script_method_dispatch::backend_entry_plan; a class's methods_ mints a dispatcher whenever an
        // overload of its name is declared, so a reload's body arrives on another dispatcher): the declaration and the body compiled for it,
        // both held, so neither names a recycled address; the dispatcher's class and definition environment; the return conversion; the
        // window; and the bind, a table when every parameter takes one storage as it is (a handle parameter its exact tag beside it), else
        // the lean bind's own rows
        struct lean_entry_plan {
            std::shared_ptr<function_decl> decl;
            std::shared_ptr<chunk> body;
            std::shared_ptr<environment> definition_env;
            class_definition* cls = nullptr;
            type_info* return_type = nullptr;
            std::string_view name;
            unit_stamp unit{};
            uint8_t return_conv = 0;
            bool member_class = false;
            mutable chunk::frame_form form;   // what its frames run: the engine's backend writes it, outside every region
            chunk::plan_table table;   // one kernel builds it for method and function plans (plan_parameter_table)
            uint64_t serial = 0;   // this backend's count of plans when it was built: a record's lean_shape names it, and no later plan repeats it
            // the class whose field layout the body's member slots last matched in a frame entered in registers (form's own: chunk::frame_form)
            mutable const class_definition* layout_cd = nullptr;
            mutable uint64_t layout_gen = 0;
            std::shared_ptr<const lean_entry_plan> next;   // the dispatcher's plans for its other overloads
            const vm_backend* backend = nullptr;   // the backend whose chunk the body is, the only one that enters the plan
            // a constructor's plan: the stores its body makes (vm_compiler::ctor_field_stores) when a construction makes them with no frame,
            // decided under the layout generation, the class definitions and the class's method epoch beside them; 0 undecided, 1 frameless, 2 not
            mutable std::vector<vm_compiler::ctor_field_store> ctor_stores;
            mutable uint64_t ctor_stores_layout = 0, ctor_stores_definitions = 0, ctor_stores_methods = 0;
            mutable uint8_t ctor_frameless = 0;
        };
        // what this backend compiled that a later definition may put wrong (chunk::outdatable), and the method plans over it
        // (drop_outdated_code)
        struct outdatable_state {
            std::vector<std::weak_ptr<chunk>> chunks;
            std::vector<std::weak_ptr<lean_entry_plan>> plans;
            std::vector<std::shared_ptr<const void>> kept;   // the plans of the stale chunks, which a running frame may still name, and the declarations they pinned
            bool writers = false;   // what the engine knew at the last drop
            uint64_t names = 0;     // declared_names::moves at it
        };
        std::unique_ptr<outdatable_state> outdatable_;
        static const lean_entry_plan* entry_plan_of(const script_method_dispatch& dispatch, const function_decl* decl) noexcept;
        static const std::shared_ptr<function_decl>* settled_method(const script_method_dispatch& dispatch, const call_site& site);
        static const lean_entry_plan* entry_plan_of_out_of_line(const script_method_dispatch& dispatch, const function_decl* decl) noexcept;
        bool frameless_constructor(const lean_entry_plan& plan, const script_class_definition& cls);
        bool plan_table_binds(const chunk::plan_table& table, script_value* args, size_t argc) noexcept;
        bool plan_table_binds_out_of_line(const chunk::plan_table& table, script_value* args, size_t argc) noexcept;
        bool plan_row_takes(const chunk::plan_table& table, size_t k, script_value& a) noexcept;
        // an argument's object where it stands: a value, or an array's inline element, of which the array keeps the cells alone
        struct argument_object {
            const script_value* value = nullptr;
            const script_array* cells = nullptr;
            size_t index = 0;
            explicit operator bool() const noexcept { return value || cells; }
        };
        static constexpr uintptr_t k_no_identity = ~uintptr_t{0};
        argument_object argument_read(const script_value& a, script_value& room) const noexcept;
        static uintptr_t object_identity(const argument_object& read) noexcept;
        uintptr_t argument_identity(const script_value& a) const noexcept;
        argument_object object_for_row(const chunk::plan_table& table, size_t k, const script_value& a, script_value& room) const noexcept;
        bool object_row_takes(const chunk::plan_table& table, size_t k, script_value& a) noexcept;
        bool field_argument(const type_info* object, script_value& a, const class_definition* exactly = nullptr) noexcept;
        bool argument_copy(const type_info* object, const script_value& a, script_value& taken, const class_definition* exactly = nullptr) const noexcept;
        static bool held_alone(const type_info* object, const script_value& a, const class_definition* exactly = nullptr) noexcept;
        bool frameless_fields(class_instance& inst, const script_class_definition& cls, const std::vector<vm_compiler::ctor_field_store>& stores, script_value* args);
        static bool order_frameless_stores(std::vector<vm_compiler::ctor_field_store>& stores, const script_class_definition::default_plan* defaults);
        JAI_NOINLINE bool decide_bound_aliases(const chunk::plan_table& table, const script_defined_function& function, const script_value* slots);
        const std::shared_ptr<function_decl>* overload_choice_for(const call_site& site, const class_definition* cls, const script_method_dispatch& dispatch, size_t args_base, size_t argc);
        frame* push_first_planned_frame(frame& caller, const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast, script_value& receiver,
                                        class_instance* inst, size_t frame_base, size_t args_base, size_t argc, const call_site* site);
        const lean_entry_plan* plan_lean_entry(const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast);
        const lean_entry_plan* fill_method_plan(const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast, std::shared_ptr<chunk> body,
                                                uint8_t return_conv, uint64_t serial);
        void shape_lean_record(call_record& rec);
        bool plan_rows_bind(const lean_entry_plan& plan, frame& caller, const call_site* site, size_t args_base, size_t argc);
        frame* push_planned_method_frame(frame& caller, const lean_entry_plan& plan, script_value& receiver, class_instance* inst, size_t frame_base,
                                         size_t args_base, size_t argc, const call_site* site);
        frame* push_bound_method_frame(frame& caller, const lean_entry_plan& plan, script_value& receiver, class_instance* inst, size_t frame_base,
                                       size_t args_base, size_t argc);
        void pop_lean_frame(call_record& rec);
        // What the returning frame was called on (its receiver, its function) and nothing else holds: it dies in the caller, where a
        // destructor's trace begins
        template <class Held>
        JAI_NOINLINE void release_in_caller(Held& held) noexcept {
            frame* const returning = frames_.back();
            frames_.pop_back();
            { Held dying = std::move(held); }
            frames_.push_back(returning);
        }
        JAI_FORCEINLINE void release_record_receiver(script_value& self) noexcept {
            if (!self.unchecked_drop_if_shared()) [[unlikely]] { release_in_caller(self); }
        }
        JAI_FORCEINLINE void release_record_pin(call_record& rec) noexcept {
            if (!rec.direct_pin) { return; }
            if (rec.direct_pin.unique()) [[unlikely]] { release_in_caller(rec.direct_pin); } else { rec.direct_pin = {}; }
        }
        static bool runs_where_written(const chunk& body, const script_defined_function& function) noexcept;
        // a lean frame pops through pop_lean_frame
        static bool pops_lean(const call_record& rec) noexcept {
            return rec.lean && !rec.locals.boxed_cells;
        }
        // the call instructions' lanes into a lean frame: the frame pushed, or null when the instruction's general path runs
        uint16_t unindexed_string_mutator(size_t receiver_type, member_expr& member);
        frame* enter_lean_method_call(frame& f, const vm_instruction& ins);
        void forget_borrowed_this(call_record& rec) noexcept;
        void own_borrowed_receivers();
        void note_alias_slot(frame& f, size_t slot);
        bool place_operand_admits(const frame& f, const call_site& site, const vm_instruction& o, size_t k, const chunk::plan_table& table) const noexcept;
        const script_value* probed_function_binding(frame& f, const call_site& site);
        void plan_function_entry(const script_defined_function& function, const chunk& body);
        void fill_function_plan(const script_defined_function& function, const chunk& body, uint64_t serial);
        void plan_worker_function_entry(const script_defined_function& function);
        frame* push_slot_function_frame(frame& caller, const script_defined_function& function, chunk* body, strong_ptr<script_function_node>* pin, size_t args_base,
                                        size_t argc);
        static void shape_function_record(call_record& rec) noexcept;
        JAI_NOINLINE void bind_window_captures(frame& f, const script_defined_function& function, uint32_t first, uint32_t count);
        // a member-class body's bare field at slot + 1 `s`: the receiver's cell, while the frame's layout holds (the frame is still bound,
        // the receiver still has its class); null sends the read to the general ladder. No generation is compared: a class that changes
        // methods or field shape anywhere unbinds every frame (unbind_frame_layouts)
        JAI_FORCEINLINE script_value* frame_this_field(const frame& f, uint32_t s) const noexcept {
            if (!f.this_inst || f.this_inst->get_class_definition() != f.this_cd) { return nullptr; }
            assert(f.this_gen == *layout_gen_ && "a layout move left a frame bound");
            return f.this_inst->field_slot_value(s - 1);
        }
        // the frame keeps its receiver itself, for as long as it runs: not a lambda's captured this
        bool frame_holds_receiver(const frame& f) const noexcept {
            const script_value* const receiver = f.locals ? f.locals->this_object_ptr.get() : nullptr;
            return receiver && receiver->raw_storage_index() == script_value::TYPEID_OBJECT && receiver->peek_class_instance() == f.this_inst;
        }
        // a member-class body's bare name past the members (chunk::this_global_uses) is the environment's while the frame's layout holds
        JAI_FORCEINLINE bool frame_globals_hold(const frame& f) const noexcept {
            assert((!f.this_inst || f.this_gen == *layout_gen_) && "a layout move left a frame bound");
            return f.this_inst && f.this_inst->get_class_definition() == f.this_cd;
        }
        static uint32_t this_field_slot_at(const frame& f) noexcept {
            const auto& t = f.code->this_field_slots;
            return f.ip < t.size() ? t[f.ip] : 0;
        }
        // no member scope of the frame can take a bare name (fused_cmp_operand's rule for the armed head), for a frame that has its locals;
        // a frame nobody has asked yet answers no: its first name read, the dispatcher's, computes the scope
        JAI_FORCEINLINE bool lean_plain_frame(const frame& f) const noexcept {
            return f.locals ? f.locals->scope_state == static_cast<uint8_t>(detail::member_scope_state::none) : f.top_level;
        }
        // the armed head of a site's lookup row: the cell the environment gives the site's name while the current environment and the env
        // serial stand (env_lookup_cached's own two compares, without its calls); null sends the read to the lookup
        JAI_FORCEINLINE script_value* armed_env_cell(const frame& f, size_t cache_slot) const noexcept {
            if (!cached_global_env_ || cache_slot >= f.code->env_lookup_cache.size()) { return nullptr; }
            const env_lookup_cache_entry& e = f.code->env_lookup_cache[cache_slot];
            return e.fast_env == environment_.get() && e.fast_serial == env_symbolizer_->env_epoch() ? e.fast_ptr : nullptr;
        }
        // armed_env_cell on a worker's own row. A function's read stays with the lookup, which may hand out a value of its ended scope
        script_value* worker_env_cell(frame& f, size_t cache_slot) {
            const env_lookup_cache_entry* const e = worker_armed_entry(f, cache_slot);
            const bool stands = e && e->fast_ptr && e->fast_env == environment_.get() && e->fast_serial == env_symbolizer_->env_epoch();
            return stands && e->fast_ptr->raw_storage_index() != script_value::TYPEID_FUNCTION ? e->fast_ptr : nullptr;
        }
        // the cell the environment gives the name (symbol index `symbol`) of the instruction at `ip` through the instruction's armed lookup row
        // `cache_slot`, where nothing ahead of the environment can take the name: a frame whose member scope is none, or a name past the
        // members of a member-class body while the frame's layout holds; null sends the access to the instruction's own ladder
        JAI_FORCEINLINE script_value* global_cell(const frame& f, size_t ip, size_t cache_slot, uint32_t symbol) const noexcept {
            const auto& past = f.code->this_global_ips;
            if (!lean_plain_frame(f) &&
                !(ip < past.size() && past[ip] == symbol + 1 && frame_globals_hold(f))) {
                return nullptr;
            }
            return armed_env_cell(f, cache_slot);
        }
        bool global_place_admits(const frame& f, const vm_instruction& o, const type_info* declared) const noexcept;
        bool handle_admits(const script_value& v, const type_info_ptr& declared);
        bool lean_upcasts_bind(const function_decl& decl, script_value* args, size_t argc);
        bool lean_upcast_admits(const type_info_ptr& declared, const script_value& a);
        bool lean_binds_argument(const type_info_ptr& declared, script_value& a);   // the call's lean bind of one by-value argument where it stands
        struct handle_admits_row { const class_definition* cd = nullptr; const type_info* tag = nullptr; const type_info* declared = nullptr; uint64_t epoch = 0; bool admits = false; };
        static constexpr size_t k_handle_admits_rows = 8;
        handle_admits_row handle_admits_rows_[k_handle_admits_rows];
        size_t handle_admits_next_ = 0;
        struct comparison_free_row { const class_definition* cd = nullptr; uint64_t epoch = 0; bool free = false; };
        static constexpr size_t k_comparison_free_rows = 8;
        comparison_free_row comparison_free_rows_[k_comparison_free_rows];
        size_t comparison_free_next_ = 0;
        op_status store_member(frame& f, size_t ins_index, uint32_t node, script_value&& object_value, script_value&& value, bool want_result);   // SET_MEMBER's kernel: the fast lane, the ladder, the result when asked
        op_status assign_math_component(frame& f, uint32_t node, script_value& base, member_expr* member, const script_value& value, script_value& out);   // `base.x = v` on a math value
        const uint64_t* definition_epoch_ = nullptr;   // engine::definition_epoch_counter: a host registration or define during a scalar entry moves it
        static constexpr uint32_t k_at_once_tick = 1020;   // loops::watched polls every third back edge
        int fused_cmp_handles(const script_value& lv, const script_value& rv, token_type op);
        // The value of an assignment expression is the destination's stored value
        // (`auto r = (c.n = 3.9)` is int 3). A consumed member store reads the member
        // back (through a user _get_ when one exists); a discarded one lands the rhs, which
        // nothing observes
        op_status land_member_store_result(frame& f, const script_value& object, member_expr* member, script_value&& rhs);
        // A pushed value a payload of its buffer takes as it is, landed with the kernel's memory charge; declined = run the slice kernel
        enum class push_append { appended, declined, failed };
        push_append inline_push_append(script_array& node, const script_value& pv);
        push_append typed_push_append(const script_value& objd, const script_value& pv);
        JAI_NOINLINE push_append reg_push(frame& f, const reg_chunk& rc, uint16_t bs_idx, uint8_t arg_reg);
        op_status exec_call_builtin(frame& f, const vm_instruction& ins);
        void builtin_text_row(uint32_t inline_op, const script_value& recv, size_t base, size_t argc, std::optional<script_value>& result);
        op_status call_builtin_registry(frame& f, const builtin_method& fn, const call_site& site, size_t base, size_t argc, uint32_t receiver_rule);
        op_status exec_call_map_keyed(frame& f, const vm_instruction& ins, const script_value& recv, size_t base);
        op_status concat_step(const script_value& right, uint32_t hint, const void* site, bool joins_text, script_value* given = nullptr);
        op_status append_joined_text(std::string_view text, uint32_t hint, const void* site);
        // A template splice's spec (chunk::splice_format): the built-in formatter's text joins the chain at the splice's own step
        op_status concat_format_step(const script_value& value, const splice_format& format, uint32_t hint, const void* site, bool joins_text);
        op_status format_splice_text(const script_value& value, const splice_format& format);
        op_status text_append_piece_text(const script_value& value, const splice_format* format, std::string_view& text, bool& made);
        // a formatted splice's text between its formatting and its append, which run no user code between them
        std::string splice_text_;
        // An append site's largest length seen when its string had to grow: the next string built there reserves it at
        // its first growth, so a string rebuilt every pass grows once instead of once per capacity step
        std::unordered_map<const void*, size_t> text_growth_memo_;
        JAI_NOINLINE void grow_text_for_site(std::string& out, size_t add, const void* site);
        op_status exec_concat_pending(frame& f, const vm_instruction& ins);
        op_status exec_concat_store(frame& f, const vm_instruction& ins);
        op_status exec_concat_store_member(frame& f, const vm_instruction& ins);
        op_status exec_concat_store_index(frame& f, const vm_instruction& ins);
        op_status exec_text_append(frame& f, const vm_instruction& ins);
        op_status text_append_rows(frame& f, const vm_instruction& ins);
        const script_value* text_piece(frame& f, const fused_operand& piece, std::optional<script_value>& scratch, uint32_t& env_role);
        op_status text_append_general(frame& f, const text_append_proto& p, size_t next, script_value* held, script_value acc, bool has_acc, uint32_t env_role);
        script_value* text_builder_target(frame& f, const vm_instruction& ins, const script_value& snapshot, type_info*& field_tag);
        const builtin_method* open_receiver_builtin(const call_site& site, size_t kind, uint32_t receiver_rule, const vm_instruction& ins) const;
        static bool open_receiver_inline_fits(uint32_t inline_op, size_t kind);
        std::deque<std::vector<script_value>> builtin_arg_pool_;   // op_call_builtin's argument vectors by nesting depth: a builtin may call back into the VM, and a deeper call's vector must not move this one
        size_t builtin_arg_depth_ = 0;
        // a builtin's callback (call_back)
        JAI_NOINLINE void find_callee(builtin_callee& callee, size_t argc);
        bool bind_callback_arguments(const script_defined_function& function, const chunk& body, const callback_arguments& args, size_t base);
        JAI_NOINLINE bool bind_callback_rest(const script_defined_function& function, const chunk& body, const callback_arguments& args, size_t base, uint32_t open);
        bool push_callback_value(script_value& a, bool owned);
        JAI_NOINLINE bool bind_callback_reference(const script_defined_function& function, const chunk& body, const callback_arguments& args, size_t i, size_t position);
        JAI_NOINLINE op_status run_stack_callback(frame& caller, const script_defined_function& function, chunk* body, size_t base, size_t argc);
        static void become_entry(call_record& rec) noexcept;
        void leave_entry(call_record& rec);
        template <class Identity>
        bool aliases_stand(const chunk::alias_verdicts& verdicts, uint32_t vars, Identity&& identity) const noexcept;
        JAI_NOINLINE void decide_aliases(chunk::alias_verdicts& verdicts, const script_defined_function& function, uint32_t vars, uint32_t objects,
                                         const script_value* const* args, size_t argc);
        op_status map_scalar_store(script_value& container, const script_value& key, const script_value& value, bool& handled, script_value*& stored);
        JAI_NOINLINE op_status map_entry_store(script_value& container, script_value& key, script_value& value, bool takes_key, bool takes_value, bool& handled);
        JAI_NOINLINE element_store_verdict object_element_copy_store(frame& f, const vm_instruction& ins, script_int index);
        element_store_verdict inline_element_stack_store(frame& f, const vm_instruction& ins, script_array& node, size_t index);
        op_status map_numeric_compound(frame& f, const vm_instruction& ins, const script_value& container, script_value& target, bool& handled);
        // a number, a bool, a char or a text: the keys and values the map lanes take (no key of theirs runs script)
        static bool map_lane_takes(const script_value& v) noexcept {
            constexpr uint32_t taken = 1u << script_value::TYPEID_INT | 1u << script_value::TYPEID_FLOAT | 1u << script_value::TYPEID_STRING | 1u << script_value::TYPEID_BOOL | 1u << script_value::TYPEID_CHAR;
            return ((taken >> v.raw_storage_index()) & 1u) != 0;
        }
        // a store that puts the value there as it is: over a number, a bool, a char or a text of a map that declares no other kind for it
        static bool entry_takes_as_is(const script_value& map, const script_value& current, const script_value& value) noexcept;
        static bool value_goes_as_is(const type_info* declared, const script_value& value) noexcept;
        void commit_string_scratch(script_value& recv, uint16_t bi_string, uint64_t member_id);
        // The getter-shadow/field-slot probe behind every GET_MEMBER-family site cache
        // fill (slot UINT32_MAX = negative: a member the code's class may not reach / sp-builtin name /
        // custom-getter shadow / no field slot)
        uint32_t member_read_slot_probe(const chunk& code, class_definition* cd, member_expr* expr);
        const script_value* vec_component(const script_value& v, const member_expr* expr, script_value& out);
        const script_value* site_field(const chunk& code, const script_value& objd, member_expr* expr, size_t site, script_value& host_value);
        const script_value* site_field_of_element_reference(const chunk& code, const script_value& reference, size_t site);
        push_append vec_push_append(script_array& node, const script_value& pv);
        bool unary_in_place(script_value& v, uint32_t op) const noexcept;   // a scalar unary's result in place
        bool unary_in_place_out_of_line(script_value& v, uint32_t op) const noexcept;
        // a negative member_ic row on a bound C++ class: the member's in-place lane when the ladder would reach its accessors
        void fill_host_member_hit(class_definition* cd, const class_instance* inst, uint64_t member_id, const script_value& receiver,
                                  chunk::member_ic_entry& entry);
        // op_store's exact post-pop tail
        op_status store_popped_value(frame& f, const vm_instruction& ins, script_value value);
        op_status store_popped_value_full(frame& f, const vm_instruction& ins, script_value value);
        op_status store_held_object_into_class_variable(frame& f, const vm_instruction& ins, script_value& variable, script_value value,
                                                         const type_info_ptr& target_type, uint64_t sym);
        bool store_scalar_lane(script_value& slot, script_value& value, const vm_instruction& ins);
        bool store_ref_alias_var(frame& f, const vm_instruction& ins, script_value& value);
        bool store_through_place(frame& f, const vm_instruction& ins, script_value& slot, script_value& value);
        op_status push_consumed_store_copy(const script_value& stored);
        op_status push_reference_store_result(frame& f, const vm_instruction& ins, const script_value& reference, script_value& value);
        op_status store_through_reference_taking(frame& f, const vm_instruction& ins, script_value& reference, script_value value, bool slot);
        // '=' whose store the slot's held object decides (detail::slot_value_assign): true = stored, its result pushed or the error raised
        template <typename Storage> bool held_object_store(const Storage& storage, script_value& value, bool result_used, op_status& status, bool declared_var);
        bool store_this_field_scalar(frame& f, const vm_instruction& ins, script_value& value);
        bool store_this_field_object(frame& f, const vm_instruction& ins, script_value& value);
        bool store_this_field_slot_scalar(frame& f, const vm_instruction& ins, script_value& value);
        bool plus_takes_unshared_left(script_value& left_raw, const script_value& right, op_status& st);
        script_value* env_store_cell(frame& f, size_t cache_slot, uint64_t symbol_id);
        // A reference's referent as a typed row may compute on it: an int or a float where a store of that kind converts nothing (a plain
        // cell, a field or an untyped element holding it under the canonical stamp, or an int or float buffer's element; the storage's
        // constraint and the reference's declared type name that kind too). kind 0 = the general form, which converts, runs accessors and
        // raises (a removed element, field or key included)
        struct scalar_place { size_t kind = 0; void* payload = nullptr; };
        scalar_place lane_ref_place(const frame& f, uint32_t slot, const script_value& ref) const;
        bool store_ref_raw(frame& f, uint32_t slot, const script_value& ref, size_t kind, script_int iv, script_float fv);
        bool compound_at_place(const scalar_place& place, uint32_t kind, size_t vk, int64_t vb, int64_t& before, int64_t& after) const noexcept;
        bool compound_scalar_in_place(script_value& target, const script_value& right, uint32_t kind) const noexcept;
        bool compound_scalar_in_place_out_of_line(script_value& target, const script_value& right, uint32_t kind) const noexcept;
        bool compound_math_in_place(script_value& target, script_value& right, uint32_t kind, bool takes) const;
        bool compound_math_element(script_array& node, size_t at, script_value& right, uint32_t kind, bool takes) const;
        bool compound_numeric_in_place(script_value& slot, const script_value& right, uint32_t kind) const noexcept;
        // an int no enum stamps (the engine's own stamp, a var's any, none), by its header alone: what a store through a field's declared
        // type leaves as it finds it. An int under the engine's own stamp is the first compare, its kind test too
        bool int_plain(const script_value& v) const noexcept;
        // an int a compound or a step writes where it lives in a slot or a program name: one no enum stamps. An enum's value does not stay:
        // arithmetic gives a plain int, which the slot's type takes (a var) or refuses (a declared enum)
        bool int_stays(const script_value& v) const noexcept;
        bool stamped_int_stays(const script_value& v) const noexcept;
        op_status exec_math_kernel(size_t base, size_t argc, detail::math_fn fn);
        void exec_vec_words(frame& f, const vm_instruction& ins);
        // Superinstruction: fused comparison + jump_if_false (always retargets f.ip on success)
        const script_value* fused_cmp_operand(frame& f, const fused_operand& operand, size_t cache_slot);
        op_status push_name_value(frame& f, const fused_operand& operand, size_t cache_slot);
        const script_value* fused_cmp_operand_env(frame& f, const fused_operand& operand, size_t cache_slot);
        // Counted-for ops: both always retarget f.ip (run() must `continue` after them)
        // Resolves an identifier operand exactly like exec_load (frame slot,
        // type-ctor names, env, this-field/bound-method/static) without pushing;
        // values that must be materialized land in scratch. nullptr = failed, with the
        // error already parked in pending_error_ (the hottest resolver: a bare pointer
        // return instead of a 56-byte checked_result per operand). Elements: the operand is an element base (a subscript's container, a
        // store's, a push's receiver), and a declared container reference over an untyped container stays the reference (deref_elements)
        template <bool Elements = false>
        const script_value* fused_ident_value(frame& f, const fused_operand& operand,
                                              std::optional<script_value>& scratch,
                                              size_t cache_slot, bool* observed = nullptr, bool resolving_callee = false);   // observed: the resolution ran a getter (a property reference, a bare C++ property); resolving_callee: the bare name is being called
        op_status exec_index(frame& f, const vm_instruction& ins);
        op_status exec_index_impl(frame& f, const vm_instruction& ins);
        script_value builtin_receiver(const script_value& reference, std::string_view method, const type_info** declared_at_call = nullptr);
        script_value untyped_builtin_receiver(const script_value& reference, std::string_view method, const type_info** declared_at_call);
        op_status call_untyped_bound_method(frame& f, const call_site& site, const member_expr& member, const script_value& reference, std::vector<script_value>& arguments);
        op_status index_untyped_referent(const script_value& reference, const script_value& key, bool lvalue_shape, bool lvalue_write, bool transient_read);
        bool map_read_key_refused(const type_info* map_tag, const script_value& key);
        op_status exec_index_assign(frame& f, const vm_instruction& ins);
        op_status exec_index_compound(frame& f, uint32_t compound);
        op_status exec_index_store(frame& f, const vm_instruction& ins);
        op_status exec_index_compound_fused(frame& f, const vm_instruction& ins);
        op_status exec_math(frame& f, const vm_instruction& ins);
        op_status exec_parallel_for(frame& f, const vm_instruction& ins);
        op_status exec_unary(frame& f, const vm_instruction& ins);
        op_status exec_call(frame& f, const vm_instruction& ins);
        // Callee-first probe pair (op_probe_callee / op_call_from_scratch)
        op_status exec_probe_callee(frame& f, const vm_instruction& ins, bool* observed = nullptr);
        op_status probe_callee_resolving(frame& f, const call_site& site, size_t argc, bool* observed);
#if defined(_MSC_VER)
        __declspec(noinline)
#endif
        op_status capture_arg(frame& f, const vm_instruction& ins);   // cold: the value may still share storage, or a place binds (op_capture_arg)
        op_status capture_receiver(frame& f, const vm_instruction& ins);
        op_status capture_receiver_path(frame& f, const vm_instruction& ins);
        void keep_receiver(frame& f, const vm_instruction& ins, script_value& at);
        uint8_t parked_callee_binding(const pending_callee& pc, const call_site& site, size_t k);   // how the probe's parked callee binds argument k (a detail::arg_binding)
        // capture_arg's binding (a detail::arg_binding) for a script method callee, remembered per site and position (call_site::capture_memos)
        uint8_t method_capture_binding(const call_site& site, const script_method_dispatch& d, size_t k);
        uint8_t receiver_capture_binding(const call_site& site, const script_value& receiver, uint64_t member_id, size_t k);
        op_status exec_call_from_scratch(frame& f, const vm_instruction& ins);
        op_status exec_sleep(frame& f, const vm_instruction& ins);
        // A function value running script calls: while a run is active a script callable enters without pinning it
        checked_result<script_value> call_value(const script_function& f, const std::vector<script_value>& args) {
            JAI_CENSUS(call_function_object);
            return engine_->active_run_pins() ? detail::call_function_value(f, args) : f(args);
        }
        op_status exec_call_from_scratch_general(frame& f, const vm_instruction& ins);
        const script_defined_function* overload_site_member(const call_site& site, const strong_ptr<script_function_node>& set, size_t argc, strong_ptr<script_function_node>& pin, bool keeps);
        op_status construct_at_site(frame& f, const call_site& site, const pending_callee& pc, size_t argc);
        op_status call_parked_script(frame& f, const vm_instruction& ins, const script_defined_function& fn, strong_ptr<script_function_node> pin);
        // the call paths' catch: the active exception becomes the unwinding state (out of line, no texts on the caller's
        // frame); truncate_to drops the stack first (SIZE_MAX keeps it)
        op_status call_threw(size_t truncate_to);
        bool call_host_direct(const script_function& callee, size_t argc, op_status& st);
        bool call_host_site(const call_site& site, size_t argc, op_status& st);
        bool call_host_scalar(const call_site& site, const script_value* args, size_t argc, op_status& st);   // the site's scalar entry on plain arguments of its parameters' kinds
        void fill_host_site(const call_site& site, const script_value& callee);
        void clear_host_site(const call_site& site) noexcept {
            site.ic_host_target = nullptr;
            site.ic_host_invoke = nullptr;
            site.ic_host_scalar = nullptr;
            site.ic_host_checked = false;
            if (site.ic_host_owner) { site.ic_host_owner = {}; }
        }
        uint32_t host_site_calls_ = 0;   // host callees running over arguments on the value stack: a refill retires the site's pins while one runs
        // and the blocks the value stack left meanwhile, for its arguments: growth doubles, so together they are smaller than the stack
        struct free_stack_block { void operator()(script_value* block) const noexcept { ::operator delete(block); } };
        std::vector<std::unique_ptr<script_value, free_stack_block>> lent_blocks_;
        struct host_site_call {
            vm_backend& vm;
            host_site_call(vm_backend& a_vm, size_t from) noexcept : vm(a_vm) { ++vm.host_site_calls_; vm.stack_.lend(from); }
            ~host_site_call() { --vm.host_site_calls_; }
        };
        bool push_plain_frame(frame& caller, const call_site& site, const script_defined_function& function, strong_ptr<script_function_node>& pin, size_t args_base, size_t argc);
        static uint8_t plain_frame_plan(const script_defined_function& function, const chunk& body) noexcept;
        static uint8_t plain_frame_plan_out_of_line(const script_defined_function& function, const chunk& body) noexcept;
        chunk* plain_frame_first_body(const script_defined_function& function, chunk* body) noexcept;
        enum class place_answer : uint8_t { none, stands, remembered, fresh, held };   // bind_plain_references' first loop: none declines, remembered by the row, fresh over a plain local made here, held an operand's object, bound already
        place_answer place_reference(const parameter& p, frame& caller, const call_site& site, size_t args_base, size_t i, const chunk::plan_table* table);
        template <class Declared> bool place_admits(const type_info* type, const Declared& declared, const chunk& body, script_value& bound, size_t i, const chunk::plan_table* table, place_answer how);
        JAI_NOINLINE bool bind_plain_reference(const parameter& p, const chunk& body, frame& caller, const call_site& site, size_t args_base, size_t i, const chunk::plan_table& table);
        JAI_NOINLINE void take_back_references(const std::vector<parameter>& ps, const chunk& body, size_t args_base, size_t count);
        JAI_NOINLINE bool bind_plain_references(const std::vector<parameter>& ps, const chunk& body, frame& caller, const call_site& site, size_t args_base, size_t argc,
                                   const chunk::plan_table* table = nullptr);
        bool bind_symbol_reference(frame& caller, const call_site& site, size_t i, size_t position);
        // Reference places
        bool place_binds(const type_info* type, type_info* declared, script_value& bound);
        static const class_definition* class_of_element(const script_array& array, size_t index) noexcept;
        bool local_takes_place(const frame& caller, const script_value& local, const parameter* taker = nullptr) const noexcept;
        void bind_local_place(script_value& argument, script_value& local, size_t position);
        JAI_FORCEINLINE script_value::reference_place& local_place_record(script_value& local, size_t position) {
            script_value::reference_place& record = place_record_at(position);
            if (record.counts()) [[unlikely]] { retire_elem_place_record(record); }
            record.local = &local;
            record.instance = nullptr;
            record.field_declared = nullptr;
            record.live = true;
            return record;
        }
        // the local place under the stamp the binding gives it
        JAI_FORCEINLINE void bind_local_place_as(script_value& argument, script_value& local, size_t position, type_info* stamp) {
            argument = script_value::make_place(&local_place_record(local, position), stamp);
        }
        script_value field_place_at(size_t position, class_instance* instance, const class_definition* cd, uint64_t epoch, uint64_t field_id, uint32_t slot,
                                    type_info* declared, const script_value& cell);
        bool bind_this_field_place(frame& caller, const call_site& site, size_t i, size_t position);
        bool bind_this_object(frame& caller, const call_site& site, size_t i, size_t position);
        bool bind_member_chain(frame& caller, const call_site& site, size_t i, size_t position);
        static constexpr size_t k_place_steps = 8;
        bool noted_member_steps(const expression*& root, const plain_field_note* (&steps)[k_place_steps], size_t& count) const;
        bool place_member_chain(const script_value* at, const plain_field_note* const* steps, size_t count, script_value& into);
        JAI_FORCEINLINE script_value::reference_place& place_record_at(size_t position) {
            if (position < places_.top) [[likely]] { return places_.pages[position / place_table::k_page][position % place_table::k_page]; }   // a page once made stays
            return place_record_grown(position);
        }
        script_value::reference_place& place_record_grown(size_t position);
        void retire_places(size_t from) noexcept;
        void retire_minted_elem_places(size_t from) noexcept;
        void retire_elem_place_record(script_value::reference_place& record) noexcept;
        void retire_elem_place_slot(const script_value& v) noexcept;
        void mint_places_into(const void* a_container, const uint32_t& a_left) noexcept;
        uint32_t live_elem_places_ = 0;   // the element places on this backend's stack, a map's entries' among them
        JAI_FORCEINLINE bool has_live_elem_places() const noexcept { return live_elem_places_ != 0; }
        // The place is a view of its array from now on: the one writer of both counts. Neither is atomic, and a worker comes here with an array of its own
        // only: what workers share it reads through a borrow, of whose elements it makes no place (worker_may_count)
        static JAI_FORCEINLINE void bind_elem_place(script_value::reference_place& place) noexcept {
            if (place.elem_bound) { return; }
            place.elem_bound = true;
            place.elem_array->count_elem_ref();
            ++place.elem_array->elem_places;
        }
        static JAI_FORCEINLINE void point_elem_place(script_value::reference_place& record, const script_array& array, size_t index) noexcept {
            const bool cells = array.is_inline() && index < array.inline_count();
            record.elem_index = index;
            record.elem_cells = cells ? const_cast<script_array&>(array).inline_element(index) : nullptr;
            record.elem_cd = cells ? array.inline_class() : nullptr;
            record.elem_stride = cells ? array.inline_stride() : 0;
            record.elem_version = array.elem_version;
        }
        JAI_FORCEINLINE script_value::reference_place& elem_place_record(size_t position, type_info* element_type, type_info* ref_stamp, script_value& dst) {
            script_value::reference_place& record = place_record_at(position);
            if (record.counts()) [[unlikely]] { retire_elem_place_record(record); }
            record.local = nullptr;
            record.instance = nullptr;
            record.elem_pos = position;
            record.elem_declared = element_type;
            record.elem_decl_code = nullptr;
            record.elem_bound = false;
            record.live = true;
            ++live_elem_places_;
            dst.unchecked_land_trivial(script_value::TYPEID_REFERENCE,
                static_cast<int64_t>(reinterpret_cast<uintptr_t>(&record) | 1),
                ref_stamp);
            return record;
        }
        void bind_elem_place_at(size_t position, script_array* pinned, size_t index, type_info* element_type, type_info* ref_stamp, script_value& dst, bool bound_now = false) {
            script_value::reference_place& record = elem_place_record(position, element_type, ref_stamp, dst);
            record.elem_array = pinned;
            if (bound_now) { bind_elem_place(record); }
            point_elem_place(record, *pinned, index);
        }
        // The same for an entry of a map: a view of the map once bound, as a holder is
        static JAI_FORCEINLINE void bind_entry_place(script_value::reference_place& place) noexcept {
            place.entry_map->live_entry_refs += !place.elem_bound;
            place.elem_bound = true;
        }
        script_value::reference_place& bind_entry_place_at(size_t position, strong_ptr<script_map> pinned, const script_value& entry, type_info* value_type, script_value& dst) {
            script_value::reference_place& record = elem_place_record(position, value_type, detail::engine_access::get_type_info_reference(*engine_, entry.type_info_raw()), dst);
            record.entry_map = pinned.release();
            record.entry = &entry;
            record.field_declared = nullptr;   // a store asks it of any place it writes as it stands (detail::ref_settled_place)
            ++record.entry_map->entry_places;
            return record;
        }
        // The place of a handle's object at an argument's position, over an argument that owns nothing or is the position's own place. The object has an
        // owner besides the argument, which the place never counts among
        JAI_FORCEINLINE void bind_object_place(script_value& argument, script_value::object_holder* object, type_info* object_type, size_t position, type_info* stamp) noexcept {
            script_value::reference_place& record = place_record_at(position);
            if (record.counts()) { retire_elem_place_record(record); }
            record.local = nullptr;
            record.instance = nullptr;
            record.elem_pos = position;
            record.elem_declared = object_type;
            record.object_weak = detail::weak_from_object(object);
            reinterpret_cast<script_value*>(record.object_cell)->unchecked_land_trivial(script_value::TYPEID_OBJECT, static_cast<int64_t>(reinterpret_cast<uintptr_t>(object)), object_type);
            record.live = true;
            argument.unchecked_land_trivial(script_value::TYPEID_REFERENCE, static_cast<int64_t>(reinterpret_cast<uintptr_t>(&record) | 1), stamp);
        }
        // Whether this thread may count, weakly as well, on the object an argument reaches: no count is atomic. What a worker reaches through a plain handle or a
        // reference is its own, an element's object by the barrier's proof; what workers share comes as a borrow ("Whose counts")
        JAI_FORCEINLINE bool worker_may_count(const script_value& reached_by) const noexcept { return !parallel_worker_ || reached_by.raw_storage_index() != script_value::TYPEID_PARALLEL_BORROW; }
        // whether the element a place names is of the very type its array declares
        static JAI_FORCEINLINE bool element_as_declared(const script_value::reference_place& place) noexcept {
            const script_array& array = *place.elem_array;
            return place.elem_declared && (array.is_typed() ? place.elem_index < array.size_inline() : place.elem_index < array.values().size() && array.values()[place.elem_index].type_info_raw() == place.elem_declared);
        }
        JAI_NOINLINE static void remember_local_place(const chunk::plan_table& table, size_t k, const script_value& local, const script_value& bound) noexcept;
        JAI_NOINLINE static void remember_element(const chunk::plan_table& table, size_t k, const type_info* type, const type_info* made, const script_value& bound) noexcept;
        JAI_NOINLINE static void remember_field(const chunk::plan_table& table, size_t k, const type_info* type, const type_info* made, const script_value& bound) noexcept;
        static bool row_binds_field(const chunk::plan_table& table, size_t k, script_value& bound) noexcept;
        static bool row_hands_object_on(const chunk::plan_table& table, size_t k, const script_value& bound) noexcept;
        // class_of_element of the element a place names
        static JAI_FORCEINLINE const class_definition* class_of_place(const script_value::reference_place& place) noexcept {
            return place.elem_cells && place.elem_version == place.elem_array->elem_version ? place.elem_cd : class_of_element(*place.elem_array, place.elem_index);
        }
        // A T& argument's place over an element, bound as the row's last one was (remember_element). false: nothing touched
        static JAI_FORCEINLINE bool bind_row_element(const chunk::plan_table& table, size_t k, script_value& bound) noexcept {
            if (!bound.holds_place()) { return false; }
            script_value::reference_place& place = *bound.place_record();
            script_array* const array = place.elem_array;
            if (!array || place.elem_declared != table.place_elem_declared[k]) { return false; }
            const class_definition* const cd = class_of_place(place);
            type_info* const stamp = table.place_elem_stamp[k];
            if (cd != table.place_elem_cd[k] || (cd ? cd->method_epoch() != table.place_elem_epoch[k] : bound.type_info_raw() != stamp || !element_as_declared(place))) { return false; }
            bind_elem_place(place);
            if (stamp) { bound.set_type_info(type_info_ptr{stamp}); }
            return true;
        }
        static bool bind_row_entry(const chunk::plan_table& table, size_t k, script_value& bound) noexcept { return bound.holds_place() && bound.place_record()->entry && row_binds_field(table, k, bound); }
        bool argument_names_object(const type_info* type, type_info* declared, script_value& bound, size_t i, const chunk::plan_table* table);
        // A handle, by its type and its object. None: a null object
        struct named_handle {
            const type_info* type = nullptr;
            script_value::object_holder* object = nullptr;
        };
        named_handle handle_of(const script_value& handle) const noexcept;
        named_handle handle_of_element(const script_array& array, size_t index) const noexcept;
        named_handle handle_behind(const script_value& reference) const noexcept;
        script_value::object_holder* row_object(const chunk::plan_table& table, size_t k, const script_value& argument) const noexcept;
        script_value::object_holder* row_handle_object(const chunk::plan_table& table, size_t k, const script_value& handle) const noexcept;
        script_value::object_holder* row_element_object(const chunk::plan_table& table, size_t k, const script_array& array, size_t index) const noexcept;
        void bind_row_object(const chunk::plan_table& table, size_t k, script_value& argument, script_value::object_holder* object, size_t position) noexcept {
            bind_object_place(argument, object, table.place_elem_declared[k]->element_type().get(), position, table.place_elem_stamp[k]);
        }
        JAI_NOINLINE bool reg_rename_element(const frame& f, const reg_insn* pc, const script_value* lent) noexcept;
        bool reg_rename_entry(const frame& f, const reg_insn* pc, const script_value* lent, const script_value& cont) noexcept;
        JAI_NOINLINE bool reg_bind_entry_operand(frame& f, const reg_insn* pc, const script_value* lent, const script_value& cont, uint32_t use, uint8_t flags);
        JAI_NOINLINE bool name_handle_object_in_place(script_value& slot, const vm_instruction& decl_ins, const type_info* referent, const script_value& handle);
        JAI_NOINLINE bool reg_bind_elem_decl(frame& f, const vm_instruction& decl_ins, const script_array* arr, size_t index, type_info* element_type);
        bool element_through_place(const script_value& ref, script_value& to);
        bool reg_bind_element(size_t pos, const script_array* arr, size_t index, type_info* element_type);
        bool reg_iter_array(frame& f, iter_state& state, const iter_proto& proto);
        JAI_NOINLINE bool reg_bind_elem_operand(frame& f, const reg_insn* pc, uint8_t a, uint8_t b, uint8_t c, bool lent, const script_array* arr, size_t eidx, type_info* element_type);
        bool reg_bind_place_args(const chunk::plan_table& table, const std::vector<parameter>& ps, const chunk& callee_body,
                                 frame& caller, const call_site& site, size_t args_base, size_t argc);
        JAI_NOINLINE bool reg_bind_site_args(const chunk::plan_table& table, const std::vector<parameter>& ps, const chunk& callee_body, frame& caller, const call_site& site,
                                             size_t args_base, uint16_t cs_idx);
        static bool reg_places_serve(const chunk::plan_table& table, const reg_chunk& code, const reg_call_site& cs, script_value* args) noexcept;
        bool reg_place_args(const frame& f, reg_chunk& code, uint16_t cs_idx, const chunk::plan_table& table, const chunk& callee_body, size_t args_base) noexcept;
        bool reg_place_named(reg_place_arg& row, const chunk::plan_table& table, size_t k, const script_value& slot, script_value& a) const noexcept;
        script_value::object_holder* reg_named_object(const reg_place_arg& row, const script_value& slot) const noexcept;
        bool reg_hands_on(const reg_place_arg& row, const script_value& slot) const noexcept;
        JAI_NOINLINE static void reg_shared_value(script_value& a, bool object_row = false) noexcept;
        JAI_NOINLINE void reg_placed_value(script_value& a) noexcept;
        JAI_NOINLINE void reg_named_value(script_value& a, const script_value& slot) noexcept;
        JAI_NOINLINE void reg_leaf_loaded(const frame& f) noexcept;
        JAI_NOINLINE void reg_values_ahead(const frame& f) noexcept;
        int64_t reg_argument_place(const frame& f, const reg_place_arg& row, script_value& held, size_t position);
        const script_value* reg_shared_variable(const frame& f, const reg_place_arg& row, const script_value& held) const noexcept;
        JAI_NOINLINE int64_t reg_shared_argument(const frame& f, const reg_place_arg& row, const script_value& held, size_t position) noexcept;
        JAI_NOINLINE void reg_unplace_args(const reg_chunk& code, uint16_t cs_idx, size_t window_base, size_t ran) noexcept;
        void mint_live_places() noexcept;
        void mint_argument_places(size_t args_base, size_t argc) noexcept;
        void pool_arguments(std::vector<script_value>& pooled, size_t argc);
        // Callee-first probe for member / computed callees (op_probe_member)
        op_status exec_probe_member(frame& f, const vm_instruction& ins);
        // Real TCO: a tail-flagged bare self-call reuses the live record + window in
        // place — no record push, no depth tick (no artificial depth limit)
        op_status tail_splice_frame(call_record& rec,
                                               const script_defined_function& function,
                                               strong_ptr<script_function_node> pin,
                                               size_t args_base, size_t argc,
                                               const call_site* site);
        bool record_takes_tail_splice(const call_record& rec, size_t pending, size_t args_base, const script_defined_function::converted_captures* next) const;
        JAI_NOINLINE bool level_ends_destructor(const call_record& rec, size_t args_base, const script_defined_function::converted_captures* next) const;
        bool level_ends_weakly_named(const call_record& rec, size_t args_base) const;
        op_status declare_function(frame& f, const vm_instruction& ins);
        detail::class_code declaring_class_code(frame& f, class_definition* written_in);
        op_status exec_closure(frame& f, const vm_instruction& ins);
        op_status exec_bind_captures(frame& f, const vm_instruction& ins);
        // the converted form of a closure node, made at its first creation that can use it (null: the node keeps its environment)
        const closure_proto::converted_form* converted_form_of(const closure_proto& proto, class_definition* access_class, bool captures_this);
        // every name a default capture's lambda reads resolves to the program's variable, or to nothing (a [] lambda's reads)
        bool default_capture_takes_nothing(frame& f, const closure_proto& proto);
        op_status exec_destructure(frame& f, const vm_instruction& ins);
        op_status exec_extended(frame& f, const vm_instruction& ins);
        op_status exec_decl_keep(frame& f, const vm_instruction& ins);
        op_status exec_decl_share(frame& f, const vm_instruction& ins);
        op_status exec_try_types(frame& f, const vm_instruction& ins);
        op_status exec_capture_arg(frame& f, const vm_instruction& ins);
        op_status exec_throw(frame& f, const vm_instruction& ins);
        op_status exec_try_push(frame& f, const vm_instruction& ins);
        op_status exec_try_pop(frame& f, const vm_instruction& ins);
        op_status exec_catch_end(frame& f, const vm_instruction& ins);
        op_status exec_fresh_cell(frame& f, const vm_instruction& ins);
        op_status exec_case_eq(frame& f, const vm_instruction& ins);
        void exec_switch_table(frame& f, const vm_instruction& ins);
        bool build_switch_table(frame& f, const chunk::switch_table& t);
        // the table holds for the names' environment, the program-scope consts and the definitions as they stand (the debugger and a
        // worker run the case tests instead)
        bool switch_table_ready(frame& f, const chunk::switch_table& t) {
            if (debug_hook_ || parallel_worker_ || has_custom_binary_ops_) return false;
            if (t.built && t.constant_keys) return t.usable;
            if (t.built && switch_const_epoch_ && t.env == environment_.get() && t.env_serial == env_symbolizer_->env_epoch() &&
                t.const_epoch == *switch_const_epoch_ && t.definition_epoch == *switch_definition_epoch_) return t.usable;
            return build_switch_table(f, t);
        }
        const uint64_t* switch_const_epoch_ = nullptr;        // the engine's counters (engine::const_epoch_counter), taken at the first table build
        const uint64_t* switch_definition_epoch_ = nullptr;
        JAI_FORCEINLINE static uint32_t switch_case_of(const chunk::switch_table& t, script_int v) {
            const uint64_t at = static_cast<uint64_t>(v) - static_cast<uint64_t>(t.low);
            return at < t.dense.size() ? t.dense[at] : k_invalid_u32;
        }
        op_status exec_iter_init(frame& f, const vm_instruction& ins);
        op_status iter_init_untyped(frame& f, const iter_proto& proto, script_value container, const type_info& declared);
        op_status iter_next_untyped(frame& f, const iter_proto& proto, iter_state& state);
        // verdict, when given, takes the step's answer for its branch (1 more, 0 done) in place of the bool it pushes; a step that pushed
        // its bool anyway (a coroutine's, an untyped array's, an inline array's reference) leaves it -1
        op_status exec_iter_next(frame& f, const vm_instruction& ins, int8_t* verdict = nullptr);
        JAI_FORCEINLINE op_status iter_answer(int8_t* verdict, bool more) {
            if (verdict) { *verdict = more ? 1 : 0; }
            else { stack_.push_back(script_value(more, engine_)); }
            return {};
        }
        op_status exec_iter_next_branch(frame& f, const vm_instruction& ins);   // the loop's JUMP_IF_FALSE after it taken in place: f.ip moves
        bool iter_cursor_step(frame& f, const vm_instruction& ins);
        static bool untyped_element_lands(const iter_proto& proto, const script_array& table, size_t index) noexcept;
        static bool copy_bind_admits(const iter_proto& proto, const script_value& container);
        bool iter_element_value(const iter_proto& proto, const iter_state& state, size_t index, script_value& taken);
        void close_iter_cursor_mark(frame& f);
        bool iter_cursor_first(frame& f, const iter_proto& proto, iter_state& state, const script_value* cur, size_t index);
        void arm_entry_values(frame& f, const iter_proto& proto, iter_state& state);
        bool iter_bind_element_value(frame& f, const iter_proto& proto, iter_state& state);
        bool iter_cursor_value_step(frame& f, const iter_proto& proto, iter_state& state, size_t index);
        bool iter_bind_entry_values(frame& f, iter_state& state, const script_map::value_type& entry);
        void unbind_loop_values();
        void bind_entry_names(frame& owner, const iter_state& loop);
        template <bool Untyped> op_status iter_next_map_entry(frame& f, const iter_proto& proto, iter_state& state, int8_t* verdict);
        op_status iter_next_inline_reference(frame& f, const iter_proto& proto, const script_array& table, script_value& element);
        void iter_land(frame& f, const iter_proto& proto, script_value&& element);
        bool iter_end_pass(frame& f, const iter_proto& proto);
        bool iter_end_value(frame& f, const iter_proto& proto, script_value& last);
        op_status exec_iter_entry(frame& f, const vm_instruction& ins);
        op_status exec_iter_pop(frame& f, const vm_instruction& ins);
        void release_iter_slots(frame& f, size_t from);
        void exec_yield(frame& f, const vm_instruction& ins);
        op_status exec_include(frame& f, const vm_instruction& ins);
        op_status exec_import(frame& f, const vm_instruction& ins);
        op_status exec_ref_return_bind(frame& f, const vm_instruction& ins);
        op_status exec_ref_return_lvalue(frame& f, const vm_instruction& ins);
        std::optional<script_value> named_storage_reference(frame& f, const expression* e);
        op_status exec_ref_target_store(frame& f, const vm_instruction& ins);
        op_status exec_const_guard(frame& f, const vm_instruction& ins);
        static bool holds_no_object(const script_value* cell) noexcept;
        detail::const_frame guard_frame(const frame& f);
        // scoped const folding
        struct fold_site {
            chunk* code = nullptr;
            std::shared_ptr<chunk> pin;   // a chunk the cache does not hold
            uint32_t ip = 0;
            uint32_t const_index = 0;
            vm_instruction orig{opcode::op_halt, 0, 0, 0};
            const member_expr* expr = nullptr;
            bool prefolded = false;   // folded at a region barrier (a worker's chunk): an enum name reads the program scope's
            vm_instruction read{opcode::op_halt, 0, 0, 0};   // an E.v pair's member read, a jump past itself while the LOAD before it is the constant
            uint64_t member_enum_sym = UINT64_MAX;   // a method's E.v fold: the enum's symbol id checked against member_class on reload
        };
        std::vector<fold_site> fold_sites_;
        std::unordered_set<const chunk*> body_chunks_;   // chunk_for_body's chunks: pinned by the cache for the backend's lifetime
        std::unordered_set<const chunk*> prefolded_chunks_;
        size_t cache_inserts_total_ = 0;   // every entry ever added (the prefold scan's trigger: entries also leave)
        size_t cache_inserts_since_retire_ = 0;   // chunk, expression and declaration cache entries added since retire_unreachable_code last ran
        std::vector<std::weak_ptr<chunk>> program_chunks_;   // compile_unit's programs, which their units hold: release_site_pins reaches their sites
        size_t cache_size_after_retire_ = 0;
        // suspended runs that hold frames; shared with the states, which may outlive the backend
        std::shared_ptr<size_t> parked_runs_ = std::make_shared<size_t>(0);
        uint64_t prefold_epoch_ = 0;
        size_t prefold_cached_ = 0;
    public:
        // What a parallel worker compiled for one statement and memoized over that code: the statement keeps it between its regions, the
        // worker's one backend holds it while the statement is the last that ran there. The same body compiles apart per statement
        using statement_code = std::tuple<
            decltype(chunk_cache_), decltype(expr_chunk_cache_), decltype(parallel_expr_chunks_), decltype(decl_chunk_cache_), decltype(ctor_chunks_), decltype(ctor_dispatch_),
            decltype(method_functions_), decltype(method_plans_), decltype(construction_), decltype(worker_env_caches_), decltype(worker_env_index_),
            decltype(worker_borrowed_strings_), decltype(worker_borrowed_used_), decltype(worker_strings_handed_), decltype(fold_sites_), decltype(body_chunks_), decltype(prefolded_chunks_),
            decltype(cache_inserts_total_), decltype(prefold_cached_), decltype(prefold_epoch_), decltype(outdatable_), decltype(trusting_chunks_), decltype(recompiles_waiting_),
            decltype(retired_chunks_), decltype(rebound_contents_), decltype(retyped_contents_)>;
        void swap_statement_code(statement_code& code);   // between regions, on the engine's thread
        void release_pooled_frames() noexcept { call_records_.clear(); }   // an idle worker's: code they name (frame::env_table_code) was freed
    private:
        std::optional<script_value> folded_static_value(const member_expr* expr, bool prefold = false);
        void fold_static_read(frame& f, const vm_instruction& ins, const member_expr* expr, const script_value& out);
        void fold_enum_read(frame& f, const member_expr* expr, const script_value& out);
        bool prefold_chunk(const std::shared_ptr<chunk>& code);
        uint32_t class_decls_ = 0;   // class declarations in progress
        bool static_twins_stale_ = false;   // a layout move may have given a static twin's class other names (settle_static_twins)
        void settle_static_twins();
    public:
        void note_layout_move() noexcept override;
        void note_program_binding(uint64_t id) noexcept override;
        void revalidate_folds();
        bool replaces_enum_cell(uint64_t name_id) const;
        // A worker's chunks, at the region barrier: every scoped const read (E::v, C::K, ns::x) folds before the region runs, and the
        // folds already made follow a definition that ran since (a worker cannot fold in the region: its symbols are frozen)
        void prefold_parallel_reads(uint64_t fold_epoch);
    private:
        op_status non_lvalue_target(const expression* target);
        op_status exec_cast(frame& f, const vm_instruction& ins);

        vm_coroutine_state& coroutine_fiber_state(coroutine_handle& handle);
        // The fiber a coroutine's first resume opens: its body's chunk, its entry scope and its frame over its own stack
        void open_fiber(coroutine_handle& handle, vm_coroutine_state& state, const std::shared_ptr<function_decl>& function);
        // Runs (or continues) the fiber; returns the yield value, the final return value on the
        // completing resume, or an error (handle marked failed) — never a stale prior yield.
        checked_result<script_value> run_fiber(coroutine_handle& handle, vm_coroutine_state& state);
        // Walks try records innermost-out: false = no handler in this frame, propagate
        bool unwind_to_handler(frame& f, const error_propagator* failure);
        // Both walk outward over in-loop frames down to records_base, popping as they go
        bool handle_op_error(frame*& fp, size_t records_base);
        bool unwind_op_error(frame*& fp, size_t records_base);
        op_status exec_pushed_read(frame& f, uint32_t ip);
        bool raise_late_reads_first(frame& f);
        void raise_late_receivers_first(frame& f);
        bool handle_throw_unwind(frame*& fp, size_t records_base);
        op_status exec_this(frame& f, const vm_instruction& ins);
        op_status exec_field_init(frame& f, const vm_instruction& ins);
        op_status exec_ctor_base(frame& f, const vm_instruction& ins);
        op_status exec_ctor_delegate(frame& f, const vm_instruction& ins);
        op_status copy_construct_level(const script_class_definition& level);
        op_status exec_ctor_done(frame& f, const vm_instruction& ins);
        op_status exec_ctor_again(frame& f, const vm_instruction& ins);
        op_status exec_ctor_literals(frame& f, const vm_instruction& ins);
        void leave_constructor_frame(call_record& rec);
        op_status push_constructor_frame(frame& f, const std::shared_ptr<script_class_definition>& level, const std::shared_ptr<function_decl>& ctor,
                                         size_t argc, const call_site* site, bool answer_as_level);
        op_status exec_super(frame& f, const vm_instruction& ins);
        op_status exec_from_this(frame& f, const vm_instruction& ins);
        op_status exec_get_member(frame& f, const vm_instruction& ins);
        bool push_this_field(frame& f, uint64_t field_id);
        JAI_FORCEINLINE op_status exec_get_member_at(frame& f, const vm_instruction& ins, size_t ip);   // ip: the member_ic row (a folded member temp's own)
        op_status exec_get_member_at_out_of_line(frame& f, const vm_instruction& ins, size_t ip);
        op_status exec_get_static(frame& f, const vm_instruction& ins);
        op_status exec_set_member(frame& f, const vm_instruction& ins);
        op_status exec_set_static(frame& f, const vm_instruction& ins);
        op_status exec_member_compound(frame& f, const vm_instruction& ins, size_t ins_index);   // ins_index: the member_ic row (ins may be a temporary)
        op_status exec_call_method(frame& f, const vm_instruction& ins);
        op_status exec_call_method_general(frame& f, const vm_instruction& ins);
        op_status exec_new(frame& f, const vm_instruction& ins);
        op_status exec_class_decl(frame& f, const vm_instruction& ins);
        op_status exec_namespace_decl(frame& f, const vm_instruction& ins);
        op_status exec_enum_decl(frame& f, const vm_instruction& ins);
        op_status exec_extern_decl(frame& f, const vm_instruction& ins);

        cell_counters cells_counters_{};   // entries, boundaries, resumes, misses (engine::cells_counters)
        std::vector<strong_ptr<script_function_node>> retired_callees_;   // site callees replaced while a borrowed call of theirs was live
        // engine::vm_reference_mode, read when the backend is built and on cold paths only (last, so no hot member moves): the
        // cache gate stays null (no inline cache fills), a worker pins no cache record, no scoped const folds
        bool reference_mode_ = false;
        // engine register_vm: each body compiled here is translated to register form
        detail::engine_access::loops loop_tier_ = detail::engine_access::loops::when_hot;   // engine::loop_tier_
        bool register_vm_ = false;
        bool observed_forms_ = false;   // some body has an observed form
        bool reg_trampoline_ = false;   // iterative switch between run_reg_loop and run_dispatch_loop (zero C++ recursion)
        uint32_t reg_exit_pc_ = 0;      // the exit a guarded read's general form found its value for (reg_land_guarded), until the loop takes it
#ifdef JAISCRIPT_REG_DEPTH_CHECK
        void reg_depth_check(const frame& f);
        std::set<std::pair<const chunk*, uint32_t>> reg_depth_reported_;
        uint64_t reg_depth_checked_ = 0;
        uint64_t reg_depth_skipped_ = 0;
        const chunk* reg_prev_code_ = nullptr;
        size_t reg_prev_window_ = 0;
        uint32_t reg_prev_ip_ = 0;
        int64_t reg_prev_actual_ = 0;
        bool reg_prev_ok_ = false;
        void reg_census_report();
#endif
        std::vector<uint64_t> leaf_exit_counts_;   // by the callee's word (an escape's by its source op): what the translator left, then what did not go on
        uint64_t entry_plan_serials_ = 0;   // plans this backend built (lean_entry_plan::serial); no run owns it
        // Reference places: the record of the place bound at each position of the live value stack, in pages that
        // never move; a fiber's and a parked run's go with their stacks. top: one past the highest position a record was made at since the
        // stack was last below it (the tripwire builds retire the records a pop passes)
        struct place_table {
            static constexpr size_t k_page = 64;
            std::vector<std::unique_ptr<script_value::reference_place[]>> pages;
            size_t top = 0;
            std::vector<size_t> minted_elem_stack;   // cold: stack positions whose elem_minted was populated by mint_element_place_record
            size_t minted_elem_top = 0;              // one past minted_elem_stack.back(), or 0 when empty (0 on every hot path)
            place_table() = default;
            place_table(place_table&& o) noexcept
                : pages(std::move(o.pages)), top(o.top), minted_elem_stack(std::move(o.minted_elem_stack)), minted_elem_top(o.minted_elem_top) {
                o.top = 0;
                o.minted_elem_top = 0;
            }
            place_table& operator=(place_table&& o) noexcept {
                if (this != &o) {
                    release_all_elem_places();
                    pages = std::move(o.pages);
                    top = o.top;
                    minted_elem_stack = std::move(o.minted_elem_stack);
                    minted_elem_top = o.minted_elem_top;
                    o.top = 0;
                    o.minted_elem_top = 0;
                }
                return *this;
            }
            place_table(const place_table&) = delete;
            place_table& operator=(const place_table&) = delete;
            ~place_table() noexcept { release_all_elem_places(); }
            void release_all_elem_places() noexcept;
        };
        place_table places_;
        // the frames whose slots hold their caller's object read-only (parallel_design.md 15); last, so no hot member moves
        detail::alias_slot_marks alias_marks_;

        // The profiler (detail/profiler.hpp, vm_profile.cpp): the state this backend samples into while the engine profiles, null
        // otherwise, so each test of it is a never-taken branch when off (last, so no hot member moves)
        std::shared_ptr<detail::profile_state> profile_;
        type_info* stamp_of_kind_[8] = {};   // the canonical stamps by kind byte (int, float, string, char, bool): a backed cell's header (last, so no hot member moves)
        // the header of each scalar storage under the engine's own type of it (int, float, string, char, bool), by storage index: what a
        // slot declared that type holds, the kind test and the stamp test in one compare. ~0 (no value's word) for every other index (last too)
        // k_var_stamp: a var's stamp, which a kind joins to make the header of a var that holds it
        static constexpr size_t k_var_stamp = 8;
        uint64_t word_of_kind_[9] = {0, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, script_value::TYPEID_INT, ~uint64_t{0}, ~uint64_t{0}};
        // a header word is of a predicted kind where (word & mask_of_kind_[kind]) == word_of_kind_[kind]: the whole word for a plain int, float
        // or bool, the storage byte for k_kind_int_storage, and nothing for kind 0, which every word passes (a site that predicts none)
        uint64_t mask_of_kind_[8] = {0, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, 0xFF, ~uint64_t{0}};
        // by return_conv: the header word a result returns under as it is; 0 where any result does (none), all ones where its word alone
        // decides nothing (unclassified, ref, prim_shared, check)
        uint64_t ret_word_of_conv_[16] = {~uint64_t{0}, 0, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0},
                                          ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}};
        // A host call's identity for its row: the site (or another stable address), what tells its callees apart there (a class, a
        // receiver kind), the chunk the site belongs to, and how its name is read
        enum : uint8_t { k_profile_host_function = 1, k_profile_host_method, k_profile_builtin, k_profile_constructor, k_profile_sleep };
        struct host_call_key {
            const call_site* site = nullptr;
            const void* detail = nullptr;
            const chunk* code = nullptr;
            uint8_t kind = 0;
            uint64_t member = UINT64_MAX;
        };
        // One host call while profiling: a row above the calling frame for the script it calls back, its coarse-clock time to the row
        struct profile_host_scope {
            vm_backend& vm;
            std::shared_ptr<detail::profile_state> state;
            uint64_t since_ticks = 0;
            uint64_t script_at_open = 0;
            uint64_t stretch_at_open = 0;
            uint32_t function = 0;
            size_t open_index = 0;
            bool counted = true;   // a declined direct entry ran nothing: the call it falls back to counts
            profile_host_scope(vm_backend& a_vm, const host_call_key& a_key);
            ~profile_host_scope();
            profile_host_scope(const profile_host_scope&) = delete;
            profile_host_scope& operator=(const profile_host_scope&) = delete;
        };
        // the native executors' calls while profiling, out of line: the executor's own path is one test of profile_
        checked_result<script_value> profiled_host_invoke(const call_site& a_site, const script_value* a_args, size_t a_argc);
        bool profiled_host_scalar(const call_site& a_site, const int64_t* a_words, int64_t* a_result);
        bool profiled_host_direct(const script_function& a_callee, const script_value* a_args, size_t a_argc, std::optional<checked_result<script_value>>& a_out);
        checked_result<script_value> profiled_builtin(const builtin_method& a_method, const builtin_method_context& a_ctx, script_value& a_self, const std::vector<script_value>& a_args);
        bool profiled_native_entry(const call_site& a_site, const class_definition* a_class, const class_definition::native_entry& a_entry,
                                   void* a_self, const script_value& a_receiver, script_value* a_args, size_t a_argc, script_value& a_out);
        checked_result<script_value> profiled_sleep(const script_value& a_seconds);
        bool clock_spends_budget();
        bool profiled_clock_spends_budget();
        void profile_poll_look();
        void profile_poll();
        uint64_t profile_stretch_now(const detail::profile_state& a_state) const noexcept;
        void profile_look(detail::profile_state& a_state, bool a_returns);
        void profile_return(size_t from) noexcept;
        void profile_charge_waiting();
        void profile_entry(int64_t a_now);
        void profile_sample(detail::profile_state& a_state, int64_t a_gap_ns);
        uint32_t profile_walk(detail::profile_state& a_state, uint32_t& a_leaf, uint32_t& a_line, bool a_returns = false) const;
        uint32_t profile_chunk_row(detail::profile_state& a_state, const chunk& a_code, bool a_top_level) const;
        uint32_t profile_host_row(detail::profile_state& a_state, const host_call_key& a_key) const;
        const call_site* profile_site_at(const frame& a_frame) const;
        std::string profile_builtin_name(const void* a_method) const;
        void profile_release() noexcept;
        // Register-level leaf inliner state (last, so no hot member moves)
        bool inline_free_sites_live_ = false;
        std::vector<const block_stmt*> reg_inlining_stack_;
        std::vector<const_note> const_notes_;   // detail::const_frame, by frames_.size() (last too)
        const_call_memo const_calls_;
    public:
        void profile_attach(std::shared_ptr<detail::profile_state> a_state) override;
        void profile_path(std::vector<detail::profile_frame_key>& a_out) const override;
        std::shared_ptr<detail::profile_state> profile_marks() const override { return profile_; }
        void profile_section_edge(detail::profile_section_record* a_opening) override;
    };

} // namespace jai::vm

#endif // __JAISCRIPT_VM_VM_BACKEND_HPP__
