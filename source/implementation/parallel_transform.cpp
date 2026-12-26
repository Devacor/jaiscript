// parallel_transform: one builtin, three phases, all charged to the call itself:
//
//   ADMISSION (amortized per body): a fail-closed static walk over fn's AST — every node
//   kind is whitelisted or the call errors ("parallel_transform: <reason> at line:col").
//   The walk also snapshots the transitive call graph (script functions + whitelisted
//   host functions) and every parse-time type the bodies reference.
//
//   BARRIER (single-threaded): the engine keeps one execution context per worker (its own backend
//   instance of the engine's configured type, private env-epoch sink, own execution_limits),
//   reset for each region: limits re-slice, budget re-arm, residual-state clear. The statement
//   binds itself to each once, and keeps the binding while its verdict and the classes stand: a root
//   environment with parent = nullptr (the hard partition: a lookup that would escape fails as
//   undefined, it cannot race), its own copies of every callable the body needs (fresh strong_ptrs
//   — invoking them bumps no shared refcount) and their compiled code. The
//   source elements pass the fork's element proof (prove_elements: all-primitive by
//   construction, object-kind by declared type, everything else by one normalizing walk)
//   and workers then read the source LIVE — the by-value binding makes each private
//   copy. Type shapes are pre-warmed and the symbolizer/type tables freeze.
//
//   REGION: blocks of consecutive elements claimed in order by whichever thread is free
//   (detail/parallel_schedule.hpp), or contiguous chunks split by the optional weight hint
//   evaluated at the barrier; pinned pool workers + the calling thread, disjoint writes
//   into the pre-sized result. engine::execution_limits() resolves to
//   the calling worker's accounting through the installed region table. First error in
//   ITERATION order wins at the join; a terminal worker failure (budget) latches the
//   engine's terminal rail.

#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/integer_ops.hpp>
#include <jaiscript/detail/const_rules.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/construction.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <jaiscript/detail/release_machine.hpp>
#include <jaiscript/detail/capture_ladder.hpp>
#include <jaiscript/detail/thread_pool_access.hpp>
#include <jaiscript/detail/ref_param_writes.hpp>
#include <jaiscript/detail/lvalue_shape.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/enum_value.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/body_walker.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/detail/ast_serializer.hpp>
#include <jaiscript/detail/return_conv.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <jaiscript/stdlib/random.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/vm/vm_backend.hpp>
#include <jaiscript/detail/profiler.hpp>

#include <algorithm>
#include <bit>
#include <cassert>
#include <functional>
#include <map>
#include <cmath>
#include <cstring>
#include <exception>
#include <optional>
#include <unordered_set>

#ifdef JAISCRIPT_VM_PROFILE
#include <intrin.h>   // __rdtsc: region phase probes (diagnostic builds only)
#include <cstdio>
#endif

namespace jai::detail {

	// Per-call worker failure record (first error in the slot's chunk)
	struct parallel_worker_error {
		size_t iteration = 0;
		std::error_code code{};
		std::string message;
		bool terminal = false;
		std::exception_ptr escaped;   // a C++ exception no backend converted: the join rethrows it
	};

	// One worker's execution context, RESET per region: parallel_engine_state::workers owns one per worker
	struct parallel_worker_slot {
		block_pool_set block_pools;            // of the pool thread that runs this slot's chunks (slot 0 runs on the engine's thread, with the
		std::thread::id block_pools_owner;     // engine's own). First, so destroyed after every value below
		std::shared_ptr<detail::profile_state> profile;   // this worker's state for the engine's profile session (engine::profile_worker)
		uint64_t profile_generation = 0;
		std::unique_ptr<string_symbolizer> env_epoch_sink;
		execution_limits limits;
		release_machine release {.depth_limit = 0, .region = &births};   // found only when this worker's native stack is low: it takes the first death over
		region_births births;   // what this worker made during the region that its class lists, listed by the join; outlives what the backend holds
		std::unique_ptr<execution_backend> backend;
		vm::vm_backend* vm = nullptr;                     // set when the engine backend is the vm
		parallel_statement_binding* bound = nullptr;      // the statement the running region binds here, else the last one: the backend holds its code
		bool code_freed = false;                          // a statement bound here went since the last region
		bool callees_replaced = false;                    // the bound statement's copy of a function was made again: its call sites let go of the old one
		// What destructors that failed on this chunk report, replayed by the join
		std::vector<deferred_report> deferred_reports;
		std::vector<deferred_output> deferred_outputs;   // what print wrote on this chunk, written out by the join
		std::vector<std::pair<const void*, weaker_ptr<class_instance>>> pending_script_layers;   // recorded by the join
		std::vector<deferred_release> deferred_releases;   // released by the join
		std::unordered_set<script_map*> keyed_maps;   // the living maps that hold a copy of this worker's as a key (script_map::holds_worker_keys)
		const std::vector<parallel_engine_state::element_shared_part>* shared_keys = nullptr;   // the region's, by element (null: none)
		std::unordered_map<const void*, script_value> key_copies;   // this worker's copy of each it met
		object_borrows borrows;   // the shared objects this worker read; the join swaps escaped borrows for handles, then clears
		cell_counters cells_folded{};   // this worker's block counters already folded into the engine's
		parallel_schedule_cursor sched;   // this worker's place among the region's elements (schedule null: the static partition)
		// What the chunk reaches its elements through, minted at the barrier and cleared at the join (a dormant slot must never pin the caller's
		// array): a walk's one array as this worker's node, a zip's arrays as element references that move, nothing for the counted form
		std::vector<script_value> cursors;
		std::optional<parallel_counted_sequence> counted;   // the counted form's range
		std::vector<script_value> call_args; // prepared at the barrier; no worker-entry allocation
		worker_view view;   // what its views of captured values are made with
		size_t begin = 0;          // the chunk's first element
		size_t count = 0;          // elements this chunk owns
		std::optional<parallel_worker_error> error;

		// this worker's copy of each host function a body calls, kept while the program scope binds the name to the same function
		// (source pins it, so the identity names one function): a registration or redefinition binds another and the copy is minted again
		struct host_copy { const void* identity = nullptr; script_value source{std::monostate{}, nullptr}; script_value copy{std::monostate{}, nullptr}; };
		std::unordered_map<uint64_t, host_copy> host_copies;
		// a copy of print or format answers a literal-format call with a row of its own: the literal entry a copy too, so no
		// handle the engine's row holds is copied on this worker
		std::unordered_map<uint64_t, engine_access::format_literal_row> format_rows;
		std::vector<detail::format_literal_alias> format_aliases;

		~parallel_worker_slot() { return_own_nodes(); }
		void bind(parallel_statement_binding* next);
		// The lane's own end: what it copied dies beside the other lanes' copies, on the thread whose pools the blocks came from. A node nothing else
		// holds goes with it (an element's arrays stand behind the array they were lent for); the others are the join's
		void drop_own_copies() noexcept {
			if (!keyed_maps.empty()) { return; }   // a key may be a view into one of the nodes: the region's end swaps it first
			std::erase_if(view.own_nodes, [](const script_value& own) {
				const strong_ptr<script_array>& held = own.unchecked_get_array_storage();
				held->drop_lent_copies();
				if (held.use_count() > 1) { return false; }
				held->return_elements();
				return true;
			});
		}
		// No lane runs: the program's arrays have their elements to themselves again. A node something else holds by now keeps a copy
		void return_own_nodes() {
			for (size_t k = 0; k < view.own_nodes.size(); ++k) {   // by index: a lent node that copies the rest of its elements lists the nodes in them
				const strong_ptr<script_array>& held = view.own_nodes[k].unchecked_get_array_storage();
				script_array& node = *held;
				assert(node.borrows_elements() && "a lane boxed or grew an array it only borrows");
				if (held.use_count() > 1) { node.own_elements(); } else { node.return_elements(); }
			}
			view.own_nodes.clear();
			view.arrays = nullptr;
		}
	};

	// One statement bound to one worker (parallel_statement::bindings), kept between its regions while the walk's verdict and the
	// class definitions its bodies trust stand: hot reload mints another body, so another statement
	struct parallel_statement_binding {
		parallel_worker_slot& worker;
		vm::vm_backend::statement_code code;   // while another statement is bound to the worker (the interpreter compiles none)
		std::shared_ptr<environment> root_env;
		// Pinned method bodies resolve here: a method's captures are its class's globals, the
		// body's captures may be the caller's locals, and one name can mean both at once
		std::shared_ptr<environment> method_env;
		bool body_apart;        // root_env holds the region's own body's names alone: the functions it calls resolve in method_env
		uint64_t class_epoch;   // the class definitions its bodies trust: a reload retypes a field for the engine's own chunks alone
		script_callable fn_payload;
		script_callable chunk_payload;   // the statement's chunk loop, over root_env: a function, or a method of the object the body stands in, which each region gives it

		parallel_statement_binding(parallel_worker_slot& a_worker, bool a_body_apart, uint64_t a_class_epoch) :
			worker(a_worker),
			root_env(std::make_shared<environment>(a_worker.env_epoch_sink.get())),
			method_env(std::make_shared<environment>(a_worker.env_epoch_sink.get())),
			body_apart(a_body_apart),
			class_epoch(a_class_epoch) {

			root_env->set_region_pins(&method_pins);
			method_env->set_region_pins(&method_pins);
		}
		parallel_statement_binding(const parallel_statement_binding&) = delete;
		parallel_statement_binding& operator=(const parallel_statement_binding&) = delete;
		~parallel_statement_binding() {
			if (worker.vm) {   // the methods its call sites keep hold the bodies those sites stand in
				worker.bind(this);
				worker.vm->release_site_pins();
			}
			if (worker.bound == this) { worker.bind(nullptr); }
			worker.code_freed = true;
			// Private callables close over these environments: break the cycle, in a partly built binding too
			for (environment* const scope : { root_env.get(), method_env.get() }) {
				scope->clear_values();
				scope->set_region_pins(nullptr);
			}
		}

		// Captured-read provisioning for THIS call: name ids defined into root_env
		// (nulled at the join - a dormant binding must hold no borrow raw pointers)
		std::vector<uint64_t> capture_name_ids;

		// Snapshot-capture reuse across regions (the transform-barrier heat: GLOOM's
		// string tables were re-detached per worker per region, 3.28M of 3.57M setup
		// cyc). The cached DETACHED COPY is itself the validity reference: a hit
		// requires the live source to content-match it under flat_snapshot_equal, and
		// a record is only stored when that predicate can prove the shape (flat
		// string/scalar tables) - store-condition == hit-condition. Cache values pin
		// only worker-owned detached nodes, never caller state (dormant-slot safe);
		// the join's define-nulling is unchanged.
		struct snapshot_capture_cache_entry {
			uint64_t name_id = 0;
			uint64_t built_serial = 0;           // region_use_counter at store (validation memo key)
			script_value value{ std::monostate{}, static_cast<engine*>(nullptr) };
			std::vector<type_info*> types;       // prewarm (value_types) contribution
		};
		std::vector<snapshot_capture_cache_entry> snapshot_cache;

		// Barrier-admitted class methods for THIS call: worker-private minted dispatcher
		// values + pre-resolved overloads (parallel-method-admission rule). Rebuilt per
		// call (element classes are a runtime fact); cleared at the join.
		detail::parallel_method_pin_table method_pins;
		// The method admission record the pins were built for (0: none): a kept binding keeps them, and the constructors and
		// function copies they define in its scopes, while the region runs under the same record
		uint64_t pins_serial = 0;
		std::vector<uint64_t> pinned_name_ids;
		std::vector<uint64_t> pinned_root_ids;   // of those, the constructors: the root's functions are the binding's own, which no pin replaces

		// Read-only parameter proofs travel from the live function to its worker copy: the
		// barrier (single-threaded) proves the source and restamps every copy per region entry,
		// so a worker never proves (interning, global lookups) and never runs stale
		std::vector<std::pair<std::shared_ptr<script_defined_function>, std::shared_ptr<script_defined_function>>> alias_stamps;
		std::vector<uint64_t> host_functions;   // the names root_env holds a host function's copy under, refreshed each region
		std::vector<std::shared_ptr<script_defined_function>> uncompiled;   // the copies pin_methods compiles, once all a body can call is there
	};

	// The backend's compiled code changes hands with the statement; null: the worker is left holding none
	void parallel_worker_slot::bind(parallel_statement_binding* next) {
		if (bound == next) { return; }
		if (vm && bound) { vm->swap_statement_code(bound->code); }
		bound = nullptr;
		if (vm && next) { vm->swap_statement_code(next->code); }
		bound = next;
	}

	parallel_statement::parallel_statement() = default;
	parallel_statement::~parallel_statement() = default;
	parallel_engine_state::parallel_engine_state() = default;
#ifdef JAISCRIPT_VM_PROFILE
	parallel_engine_state::~parallel_engine_state() {
		auto dump = [](const char* name, const region_phase_prof& p) {
			if (!p.regions) return;
			static const char* const phases[] = { "captures", "elements", "methods", "partition", "slots", "prewarm", "fan-out", "drain" };
			static_assert(std::size(phases) == static_cast<size_t>(region_phase::count));
			fprintf(stderr, "[region-profile] %s: %llu regions, per region:", name, (unsigned long long)p.regions);
			for (size_t i = 0; i < std::size(phases); ++i) { fprintf(stderr, " %s %.0f", phases[i], (double)p.phase_cyc[i] / p.regions); }
			fprintf(stderr, " cyc\n  slots: reused %llu | built %llu | pins kept %llu | pins built %llu\n", (unsigned long long)p.slot_resets,
				(unsigned long long)p.slot_provisions, (unsigned long long)p.pins_kept, (unsigned long long)p.pins_built);
			if (p.cache_hits + p.cache_misses + p.cache_unprovable) {
				fprintf(stderr, "  snapshot cache: hits %llu | misses %llu | stores %llu | unprovable %llu\n",
					(unsigned long long)p.cache_hits, (unsigned long long)p.cache_misses,
					(unsigned long long)p.cache_stores, (unsigned long long)p.cache_unprovable);
				for (const auto& [nm, cnt] : p.cache_miss_names) {
					const auto cyc_it = p.cache_miss_cyc.find(nm);
					fprintf(stderr, "    miss %-24s %8llu x %10.2f Mcyc detach\n", nm.c_str(),
						(unsigned long long)cnt,
						cyc_it != p.cache_miss_cyc.end() ? cyc_it->second / 1e6 : 0.0);
				}
			}
		};
		dump("parallel_transform", prof_transform);
		dump("parallel_for", prof_for);
	}
#else
	parallel_engine_state::~parallel_engine_state() = default;
#endif

namespace {

	// The next entry in element order over the chunks' lists, each already in element order (a chunk runs its elements in
	// increasing order); SIZE_MAX: every list is consumed
	template <typename List>
	size_t next_in_element_order(const std::vector<List*>& lists, const std::vector<size_t>& at) {
		size_t best = SIZE_MAX, best_element = SIZE_MAX;
		for (size_t i = 0; i < lists.size(); ++i) {
			if (at[i] < lists[i]->size() && (best == SIZE_MAX || (*lists[i])[at[i]].element < best_element)) { best = i; best_element = (*lists[i])[at[i]].element; }
		}
		return best;
	}
	// What the chunks made joins its class, in element order (the serial loop's) whichever chunk ran the element. One leaves its
	// chunk's list as it joins, so a retry finds those a failure left.
	template <typename Made, typename Join>
	void join_region_lists(const std::vector<parallel_worker_slot*>& slots, region_list<Made> region_births::* made, Join&& join) {
		if (std::all_of(slots.begin(), slots.end(), [&](const parallel_worker_slot* slot) { return (slot->births.*made).empty(); })) { return; }
		std::vector<region_list<Made>*> lists;
		for (auto* slot : slots) { lists.push_back(&(slot->births.*made)); }
		std::vector<size_t> at(lists.size(), 0);
		for (size_t i = next_in_element_order(lists, at); i != SIZE_MAX; i = next_in_element_order(lists, at)) {
			if (Made* const live = (*lists[i])[at[i]].made) { join(*live); }
			++at[i];
		}
		for (auto* list : lists) { list->clear(); }
	}
	// One drain for the normal join and exceptional-exit retry
	void drain_pending_instances(parallel_engine_state& state, const std::vector<parallel_worker_slot*>& slots) {
		join_region_lists(slots, &region_births::arrays, script_array::list_after_region);
		join_region_lists(slots, &region_births::instances, [&](class_instance& live) {
			state.faults.checkpoint("region.instance_register");
			live.get_class_definition()->register_instance_after_region(live, &state.faults);
			if (engine* owner = live.get_engine()) { detail::note_birth_after_region(live, *owner); }
		});
	}

	constexpr size_t k_parallel_small_n = 2;   // one element has nothing to split; from two on, the measured-cost cap below decides
	                                           // (a fixed 16 kept GLOOM's 15 wall chunks, 27% of its frame, on the calling thread)
	// A pool worker earns its keep when its chunk is worth k_parallel_chunk_overhead_ratio times
	// the fixed cost of waking and joining it - both sides measured per statement on the machine
	// at hand (no constants from one box). Chunking never changes results (iteration order wins
	// at the join), so the count is a pure cost knob. The first region of a statement has no
	// estimate: every thread, even split (the baseline).
	constexpr double k_parallel_chunk_overhead_ratio = 3.0;
	constexpr double k_parallel_min_overhead_ns = 2000.0;   // floor for a noisy first sample
	// Body control flow. Inline mode (the body grafted into the worker's counter loop): a
	// top-level `continue` reaches the loop's advance on its own and a top-level `return`
	// (any value) becomes `continue` - both mean the next element; a `return` inside a NESTED
	// loop cannot mean that in a grafted body, so such a body takes call mode instead (one
	// call per element, where a top-level `continue` becomes a bare `return`). A loop-level
	// `break` is a parse error (iterations are independent); inside a nested loop or switch
	// break/continue keep their C++ meaning.
	struct body_control_scan {
		bool nested_return = false;
	};
	void scan_parallel_body_control(const statement_ptr& slot, size_t loop_depth, body_control_scan& out) {
		if (!slot) { return; }
		switch (slot->get_type()) {
		case node_type::return_stmt:
			if (loop_depth > 0) { out.nested_return = true; }
			return;
		case node_type::block_stmt:
			for (auto& d : static_cast<block_stmt*>(slot.get())->declarations) {
				if (d && d->get_type() == node_type::statement_decl) {
					scan_parallel_body_control(static_cast<statement_decl*>(d.get())->statement, loop_depth, out);
				}
			}
			return;
		case node_type::if_stmt: {
			auto* n = static_cast<if_stmt*>(slot.get());
			scan_parallel_body_control(n->then_statement, loop_depth, out);
			scan_parallel_body_control(n->else_statement, loop_depth, out);
			return;
		}
		case node_type::while_stmt:
			scan_parallel_body_control(static_cast<while_stmt*>(slot.get())->body, loop_depth + 1, out); return;
		case node_type::for_stmt:
			scan_parallel_body_control(static_cast<for_stmt*>(slot.get())->body, loop_depth + 1, out); return;
		case node_type::range_for_stmt:
			scan_parallel_body_control(static_cast<range_for_stmt*>(slot.get())->body, loop_depth + 1, out); return;
		case node_type::try_stmt: {
			auto* n = static_cast<try_stmt*>(slot.get());
			scan_parallel_body_control(n->try_block, loop_depth, out);
			scan_parallel_body_control(n->catch_block, loop_depth, out);
			return;
		}
		case node_type::switch_stmt: {
			auto* n = static_cast<switch_stmt*>(slot.get());
			for (auto& c : n->cases) { for (auto& st : c->body) { scan_parallel_body_control(st, loop_depth, out); } }
			if (n->default_case) { for (auto& st : n->default_case->body) { scan_parallel_body_control(st, loop_depth, out); } }
			return;
		}
		default:
			return;
		}
	}
	// Top-level control rewrite (loop depth 0 only; nested loops keep theirs): inline mode
	// turns `return` into `continue`, call mode turns `continue` into a bare `return`.
	void rewrite_parallel_body_control(statement_ptr& slot, size_t loop_depth, bool inline_mode) {
		if (!slot) { return; }
		switch (slot->get_type()) {
		case node_type::return_stmt:
			if (inline_mode && loop_depth == 0) { slot = std::make_shared<continue_stmt>(slot->location); }
			return;
		case node_type::continue_stmt:
			if (!inline_mode && loop_depth == 0) { slot = std::make_shared<return_stmt>(slot->location); }
			return;
		case node_type::block_stmt:
			for (auto& d : static_cast<block_stmt*>(slot.get())->declarations) {
				if (d && d->get_type() == node_type::statement_decl) {
					rewrite_parallel_body_control(static_cast<statement_decl*>(d.get())->statement, loop_depth, inline_mode);
				}
			}
			return;
		case node_type::if_stmt: {
			auto* n = static_cast<if_stmt*>(slot.get());
			rewrite_parallel_body_control(n->then_statement, loop_depth, inline_mode);
			rewrite_parallel_body_control(n->else_statement, loop_depth, inline_mode);
			return;
		}
		case node_type::while_stmt:
			rewrite_parallel_body_control(static_cast<while_stmt*>(slot.get())->body, loop_depth + 1, inline_mode); return;
		case node_type::for_stmt:
			rewrite_parallel_body_control(static_cast<for_stmt*>(slot.get())->body, loop_depth + 1, inline_mode); return;
		case node_type::range_for_stmt:
			rewrite_parallel_body_control(static_cast<range_for_stmt*>(slot.get())->body, loop_depth + 1, inline_mode); return;
		case node_type::try_stmt: {
			auto* n = static_cast<try_stmt*>(slot.get());
			rewrite_parallel_body_control(n->try_block, loop_depth, inline_mode);
			rewrite_parallel_body_control(n->catch_block, loop_depth, inline_mode);
			return;
		}
		case node_type::switch_stmt: {
			auto* n = static_cast<switch_stmt*>(slot.get());
			for (auto& c : n->cases) { for (auto& st : c->body) { rewrite_parallel_body_control(st, loop_depth, inline_mode); } }
			if (n->default_case) { for (auto& st : n->default_case->body) { rewrite_parallel_body_control(st, loop_depth, inline_mode); } }
			return;
		}
		default:
			return;
		}
	}

	inline size_t cap_workers_by_cost(size_t worker_count, size_t n, const parallel_engine_state& state, const parallel_statement& statement) {
		if (statement.ns_per_element <= 0.0 || state.worker_overhead_ns <= 0.0) { return worker_count; }
		const double min_chunk_ns = k_parallel_chunk_overhead_ratio * std::max(state.worker_overhead_ns, k_parallel_min_overhead_ns);
		const double affordable = (static_cast<double>(n) * statement.ns_per_element) / min_chunk_ns;
		const size_t by_cost = affordable >= 1.0 ? static_cast<size_t>(affordable) : 1;
		return std::min(worker_count, by_cost);
	}

	// Main's own chunk, timed: the element cost as the worker path runs it feeds the next region
	inline void note_region_cost(parallel_statement& statement, std::chrono::steady_clock::time_point chunk_t0, size_t main_elements) {
		if (!main_elements) { return; }
		const auto chunk_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - chunk_t0).count();
		const double sample = static_cast<double>(chunk_ns) / static_cast<double>(main_elements);
		statement.ns_per_element = statement.ns_per_element > 0.0 ? (statement.ns_per_element + sample) * 0.5 : sample;   // half-life of one region: no flapping on a noisy sample
	}

	// Once per pool build: what a pool worker costs to submit, wake and join on this machine
	// (no-op tasks, three round trips, the minimum - the first trip also warms the threads).
	// Paid once by the first fan-out region, ~100 us; results never depend on it.
	inline void calibrate_pool_overhead(parallel_engine_state& state) {
		const size_t workers = state.pool->worker_count();
		if (!workers) { return; }
		std::vector<std::pair<size_t, jai::thread_pool::task_type>> tasks;
		state.faults.checkpoint("calibration.task_storage");
		tasks.reserve(workers);
		for (size_t k = 0; k < workers; ++k) {
			state.faults.checkpoint("calibration.task_build", k);
			tasks.emplace_back(k, [] {});
		}
		double best = 0.0;
		for (int round = 0; round < 3; ++round) {
			for (auto& task : tasks) { task.second = [] {}; }   // a submitted batch moves its tasks out
			const auto t0 = std::chrono::steady_clock::now();
			detail::thread_pool_access::submit_pinned_batch(*state.pool, tasks.data(), tasks.size(), &state.faults);
			state.pool->wait_idle();
			const double ns = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
			const double per_worker = ns / static_cast<double>(workers);
			best = best > 0.0 ? std::min(best, per_worker) : per_worker;
		}
		state.worker_overhead_ns = best;
	}

	// What a namespace holds under a name outside its script functions (a host entry, a constant: web::url_encode, math::pi), or null
	const script_value* namespace_value_entry(engine& eng, std::string_view space, std::string_view member) {
		auto& spaces = engine_access::script_namespaces(eng);
		const auto found = spaces.find(engine_access::symbolize(eng, space));
		if (found == spaces.end() || !found->second) { return nullptr; }
		const uint64_t member_id = engine_access::symbolize(eng, member);
		if (found->second->functions.count(member_id)) { return nullptr; }
		const auto value = found->second->variables.find(member_id);
		return value != found->second->variables.end() ? &value->second : nullptr;
	}
	// A host function a script namespace holds (time::engine_elapsed, web::url_encode), or null for anything else under that name
	const script_value* namespace_host_entry(engine& eng, std::string_view space, std::string_view member) {
		const script_value* entry = namespace_value_entry(eng, space, member);
		return entry && entry->is_function() ? entry : nullptr;
	}
	// The cells of what a script declares in a namespace; null for a path that names none
	std::shared_ptr<environment> namespace_cells(engine& eng, std::string_view space) {
		auto& spaces = engine_access::script_namespaces(eng);
		const auto found = spaces.find(engine_access::symbolize(eng, space));
		return found != spaces.end() && found->second ? found->second->scope : nullptr;
	}
	// What a function's or a class's name, or its path (a::f), holds where the code of a namespace names it: the nearest enclosing
	// namespace that has it answers, then the program. at: the namespace that did. declared: a function's own name, which only a
	// declaration changes, not a variable that holds one
	const script_value* named_from(engine& eng, std::string_view name, std::string_view space, std::string& at, bool& declared) {
		declared = true;
		const size_t split = detail::qualifier_end(name);
		const std::string path(split == std::string_view::npos ? std::string_view() : name.substr(0, split));
		const std::string_view member = split == std::string_view::npos ? name : name.substr(split + 2);
		const uint64_t id = engine_access::symbolize(eng, member);
		for (std::string level(space);; level.resize(level.rfind("::") == std::string::npos ? 0 : level.rfind("::"))) {
			at = level.empty() || path.empty() ? level + path : level + "::" + path;
			if (at.empty()) {
				const script_value* found = engine_access::get_global_environment(eng)->get_value_ptr(id);
				declared = !found || engine_access::function_cell(eng, found);
				return found;
			}
			const auto cells = namespace_cells(eng, at);
			if (const script_value* found = cells ? cells->get_own_value_ptr(id) : nullptr) {
				declared = engine_access::script_namespaces(eng).at(engine_access::symbolize(eng, at))->functions.count(id) != 0;
				return found;
			}
			if (const script_value* entry = namespace_host_entry(eng, at, member)) { return entry; }
			if (level.empty()) {
				const auto& host_classes = engine_access::get_class_registry(eng).cpp_classes_;
				const auto host = path.empty() ? host_classes.end() : host_classes.find(path);
				return host == host_classes.end() ? nullptr : host->second->find_static_method_in_chain(id);
			}
		}
	}
	// What a name written in a scope finds there (null: in the program)
	const script_value* cell_from(engine& eng, const std::shared_ptr<environment>& scope, uint64_t name_id) {
		return (scope ? scope : engine_access::get_global_environment(eng))->get_value_ptr(name_id);
	}
	// A namespace enum's pin for a worker: ns::E::v is its value, the pair (ns, E) a copy of its table that keeps the enum's mark
	std::optional<script_value> namespace_enum_pin(engine& eng, uint64_t owner_id, uint64_t name_id) {
		const string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
		const std::string owner(symbols.get_string(owner_id));
		const std::string member(symbols.get_string(name_id));
		if (const script_value* table = detail::namespace_enum_cell(eng, owner, symbols)) {
			auto value = detail::enum_scoped_value(table->deref().as_map(), owner_id, member, name_id, &eng);
			if (!value) { return std::nullopt; }
			return std::move(value.value());
		}
		if (const script_value* table = detail::namespace_enum_cell(eng, owner + "::" + member, symbols)) { return table->deref().parallel_detached_copy(&eng); }
		return std::nullopt;
	}
	// a namespace value every worker reads its own copy of: a number, a bool, a char or a string
	bool pinned_namespace_scalar(const script_value& v) {
		switch (v.deref().raw_storage_index()) {
		case script_value::TYPEID_INT: case script_value::TYPEID_FLOAT: case script_value::TYPEID_BOOL: case script_value::TYPEID_CHAR: case script_value::TYPEID_STRING:
			return true;
		default:
			return false;
		}
	}

	// The namespace a static member chain names (`jai::permissions` of `jai::permissions::is_enabled`, the path a nested namespace
	// registers under), empty for any other object
	std::string static_namespace_path(const expression* e) {
		std::vector<std::string_view> segments;
		while (e && e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static) {
			segments.push_back(static_cast<const member_expr*>(e)->member);
			e = static_cast<const member_expr*>(e)->object.get();
		}
		if (!e || e->get_type() != node_type::identifier_expr) { return {}; }
		std::string result(static_cast<const identifier_expr*>(e)->name);
		for (auto at = segments.rbegin(); at != segments.rend(); ++at) { result += "::"; result += *at; }
		return result;
	}

	// The host functions a read-only proof takes as reading only their arguments
	bool proof_pure_host_function(std::string_view name) {
		static constexpr std::string_view k_whitelist[] = {
			"abs", "sign", "min", "max", "clamp",
			"floor", "ceil", "round", "trunc",
			"sqrt", "cbrt", "pow", "exp", "exp2", "log", "log2", "log10",
			"sin", "cos", "tan", "asin", "acos", "atan", "atan2",
			"sinh", "cosh", "tanh",
			"degrees", "radians", "fmod", "hypot",
			"lerp", "mix", "unmix", "mix_in", "mix_out", "mix_in_out", "mix_out_in",
			"unmix_in", "unmix_out", "unmix_in_out", "unmix_out_in",
			"saturate", "wrap", "remap", "is_nan", "is_inf",
			"to_string",
			"web::html_escape", "web::html_unescape", "web::url_encode", "web::url_decode", "web::form_encode", "web::form_decode",
			"web::parse_query", "web::parse_query_all", "web::build_query", "web::parse_url",
			"crypto::sha256", "crypto::sha256_bytes", "crypto::sha512", "crypto::sha512_bytes", "crypto::sha1", "crypto::sha1_bytes", "crypto::md5", "crypto::md5_bytes",
			"crypto::hmac_sha256", "crypto::hmac_sha256_bytes", "crypto::hmac_sha512", "crypto::hmac_sha512_bytes", "crypto::constant_time_equals",
			"crypto::random_bytes", "crypto::random_hex", "crypto::random_int", "crypto::password_hash", "crypto::password_verify",
		};
		for (auto w : k_whitelist) {
			if (name == w) { return true; }
		}
		return false;
	}

	bool primitive_ctor_name(std::string_view name) {
		return name == "int" || name == "int64" || name == "float" || name == "double" ||
		       name == "string" || name == "char" || name == "bool";
	}

	// The builtin methods that leave an array, a map, a string or a utf8_string as it was, by name: the catalog's receiver effect
	// (observe or copy on every receiver that has the name), so a new builtin is classified where it is documented. A captured
	// receiver is a worker's private snapshot: a method outside this set could write it and diverge across worker counts, so
	// admission refuses it. find reads a string; an array's takes a callback, which its callers refuse apart (builtin_runs_script)
	bool parallel_readonly_method(std::string_view name) {
		if (name == "find") { return true; }
		const BuiltinEffect* effect = findBuiltinEffect(name);
		if (!effect || effect->effect != BuiltinReceiverEffect::reads) { return false; }
		for (uint8_t receiver = 0; receiver < 4; ++receiver) {
			if (findBuiltinArity(receiver, name)) { return true; }
		}
		return false;
	}

	const script_callable* payload_from_function_value(const script_value& v) {
		if (!v.is_function()) { return nullptr; }
		const script_function& f = v.as_function();
		if (const auto* thunk = f.target<script_callable_thunk>()) { return &thunk->payload; }
		return nullptr;
	}

	// Whether the script's namespace of that path declares the member itself: a path finds it there ahead of the host's entry and of
	// a class of the same name
	bool namespace_declares(engine& eng, uint64_t space_id, uint64_t member_id) {
		const auto& spaces = engine_access::script_namespaces(eng);
		const auto space = spaces.find(space_id);
		return space != spaces.end() && space->second && space->second->scope && space->second->scope->get_own_value_ptr(member_id);
	}

	// Class::K as a constant: the class the name means and a const static of a primitive value it holds
	std::optional<script_value> class_constant_value(engine& eng, uint64_t class_name_id, uint64_t member_id) {
		if (namespace_declares(eng, class_name_id, member_id)) { return std::nullopt; }
		const auto cls = engine_access::get_class_definition(eng, std::string(engine_access::get_symbolizer(eng)->get_string(class_name_id)));
		if (!cls || !cls->is_const_static(member_id) || !cls->static_method_in_chain(member_id).is_null()) { return std::nullopt; }
		const script_value* value = cls->find_static_field_in_chain(member_id);
		if (!value) { return std::nullopt; }
		const script_value& v = value->deref();
		const size_t idx = v.raw_storage_index();
		if (idx != script_value::TYPEID_INT && idx != script_value::TYPEID_FLOAT && idx != script_value::TYPEID_BOOL && idx != script_value::TYPEID_CHAR) { return std::nullopt; }
		return script_value(v);
	}

	// What a class's name is kept under where its code names its own static bare and a namespace of that name declares the name too,
	// which the path means (admission_builder::bare_static_space): no path spells it
	constexpr std::string_view k_bare_static = "class ";

	// A class's static field (a base's through a derived class, a namespace's class), or a namespace's script variable, by the owner
	// as written (or as bare_static_space keeps it) and the member; owner_class receives the class that declares the field (null for a
	// namespace's variable)
	const script_value* static_field_cell(engine& eng, uint64_t owner_id, uint64_t member_id, class_definition** owner_class = nullptr) {
		std::string_view owner = engine_access::get_symbolizer(eng)->get_string(owner_id);
		const bool bare = owner.starts_with(k_bare_static);
		if (bare) { owner.remove_prefix(k_bare_static.size()); }
		if (const auto cls = bare || !namespace_declares(eng, owner_id, member_id) ? engine_access::get_class_definition(eng, std::string(owner)) : nullptr) {
			if (!cls->static_method_in_chain(member_id).is_null()) { return nullptr; }
			class_definition* declaring = nullptr;
			const script_value* field = cls->find_static_field_in_chain(member_id, &declaring);
			if (owner_class) { *owner_class = declaring; }
			return field;
		}
		auto& namespaces = engine_access::script_namespaces(eng);
		const auto space = namespaces.find(owner_id);
		if (space == namespaces.end() || !space->second || !space->second->scope || space->second->functions.count(member_id) ||
		    space->second->classes.count(member_id) || space->second->enums.count(member_id)) {
			return nullptr;
		}
		return space->second->scope->get_own_value_ptr(member_id);
	}

	// The dispatcher of a script's static method, by its class (a class's code: a bare name) or one deriving from it; null for a C++ one
	const script_static_method_dispatch* static_method_of(const class_definition* cls, uint64_t name_id) {
		class_definition* owner = nullptr;
		const script_value* found = cls ? const_cast<class_definition*>(cls)->find_static_method_in_chain(name_id, &owner) : nullptr;
		const auto* dispatch = found && found->is_function() ? found->as_function().target<script_static_method_dispatch>() : nullptr;
		return dispatch && dispatch->cls.get() == owner ? dispatch : nullptr;
	}
	// The class a function is a static method of, as admission_builder::static_callee makes them: closed over their class; null for any other
	class_definition* static_class_of(const script_defined_function& fn) {
		return fn.closure_env && fn.closure_env->is_static_method_env() ? fn.closure_env->get_class_definition().get() : nullptr;
	}
	class_definition* static_class_of(const parallel_admission::called_function& callee) {
		const auto& fn = callee.set && !callee.set->members.empty() ? callee.set->members.front() : callee.fn;
		return fn ? static_class_of(*fn) : nullptr;
	}

	// Why a bare call written at `at` reaches no function of the program's or of a namespace's, nor a static method of its class; empty where it
	// does, and where nothing has the name
	std::string nearer_callee(engine& eng, const detail::name_standpoint& at, const identifier_expr& callee) {
		const detail::capture_source found = at.find(callee.symbol_id);
		const std::string name(callee.name);
		const script_callable* fn = found.global ? payload_from_function_value(*found.cell) : nullptr;
		if (found.what == detail::capture_source::kind::miss || (fn && fn->kind != script_callable::kind_type::constructor) || (found.cell && found.cell == cell_from(eng, nullptr, callee.symbol_id))) { return {}; }
		if (found.what == detail::capture_source::kind::shadow) {
			if (found.class_static && static_method_of(at.written_in, callee.symbol_id)) { return {}; }
			return found.class_static ? "static method '" + name + "' of a derived class cannot be called by its bare name in a parallel body (name its class)"
			                          : "method '" + name + "' of the enclosing class cannot be called by a lambda the body calls (call it in the body itself)";
		}
		return "call target '" + name + "' is not a function known at admission time";
	}
	// The first call of the region's own body that nearer_callee refuses, with its place; empty for none
	std::string nearer_body_callee(engine& eng, const parallel_admission& adm, const detail::name_standpoint& at) {
		for (const identifier_expr* callee : adm.body_calls) {
			if (std::string nearer = nearer_callee(eng, at, *callee); !nearer.empty()) {
				return nearer + " at " + std::to_string(callee->location.line) + ":" + std::to_string(callee->location.column);
			}
		}
		return {};
	}
	// Whether the region's own body (in_body), or else the code it calls, calls a function or constructs a class by the bare name, another
	// than what `cell` holds
	bool graph_calls(engine& eng, const parallel_admission& adm, uint64_t name_id, const script_value* cell, bool in_body) {
		const auto other = [&](const parallel_admission::called_function& callee) {
			return callee.name_id == name_id && !callee.space_id && (in_body ? callee.in_body : callee.called) &&
			       (static_class_of(callee) || cell_from(eng, callee.scopes.front(), name_id) != cell);
		};
		return std::any_of(adm.script_functions.begin(), adm.script_functions.end(), other) || std::any_of(adm.host_functions.begin(), adm.host_functions.end(), other) ||
		       (!in_body && cell != cell_from(eng, nullptr, name_id) &&
		        std::any_of(adm.constructions.begin(), adm.constructions.end(), [&](const auto& made) { return made.name_id == name_id; }));
	}
	std::string two_functions(std::string_view name) {
		return "the region calls two functions named '" + std::string(name) + "' (a worker holds one function of a bare name: call one as its namespace's, or rename it)";
	}

	// ============================== ADMISSION ==============================

	std::string place_text(const ast_node* site) { return std::to_string(site->location.line) + ":" + std::to_string(site->location.column); }
	// Where a part of a captured value is written: its last name, for ODDS[1] what it subscripts (the node of a subscript stands at its ']')
	std::string part_place(const ast_node* part) {
		while (part->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(part)->op.type == token_type::left_bracket) { part = static_cast<const binary_expr*>(part)->left.get(); }
		return place_text(part);
	}
	const ast_node* written_name(const parallel_admission::index_write& w) { return static_cast<const binary_expr*>(w.site)->left.get(); }
	// An array the body writes as out[i], touched beyond that slot: by its name or another
	std::string slot_touched_elsewhere(const parallel_admission::index_write& written, std::string_view index, std::string_view name, const ast_node* touched, bool writes) {
		const std::string array(written.name);
		return "array '" + array + "' is written at " + place_text(written_name(written)) + " and " + (writes ? "written" : "read") + (name == written.name ? "" : " as '" + std::string(name) + "'") +
		       " at " + place_text(touched) + " (a body touches only the slot it writes, " + array + "[" + std::string(index) + "])";
	}
	std::string captured_reference_refused(const char* what, std::string_view name) {
		return std::string(what) + " would alias enclosing state '" + std::string(name) +
		       "' (captured reads are read-only: a const reference reads it, and a loop that walks an array by reference writes its elements)";
	}
	std::string counted_variable_written(std::string_view name) {
		return "the body writes the counted loop's variable '" + std::string(name) + "' (the loop steps it; copy it into a local to change it)";
	}

	// What the declarations tell of the value an expression names or makes. type: every value it can name is of it or, for a class, of
	// one derived from it (null: no declaration tells); element: it is a loop variable itself; captured: a part of what an enclosing name
	// holds, whose classes are the barrier's to find
	struct declared_value {
		type_info_ptr type;
		bool element = false;
		bool captured = false;
	};
	// At namespace scope: a nested class's default member initializers are unusable in its enclosing class's default arguments
	// referent: a reference's declared target type; const_ref_use: a const T& parameter's slot in admission_builder::const_ref_uses
	// element: the declaration is an element root's own (a region's loop variable or fn parameter, a proof's root)
	// names: what a reference names a part of
	struct admission_local_info {
		type_info_ptr type;
		bool primitive = false;
		bool reference = false;
		bool param = false;
		type_info_ptr referent;
		size_t const_ref_use = SIZE_MAX;
		bool element = false;
		std::vector<parallel_admission::named_root> names;
		std::vector<const member_expr*> reads;   // the member reads a reference's place is reached through
		bool assumed = false;   // a var parameter typed by the call's argument: a store into it refuses the proof
		declared_value named;   // an auto's or a reference's initializer, where the declaration names no type
	};

	// The read-only proof over the call graph a root is passed on through (prove_readonly_parameter): each (body, parameter, root type)
	// is walked once per proof. A parameter met again while its own walk is open is assumed read-only (a cycle), and a verdict that rests
	// on such an assumption below its own frame is not settled until that frame's walk confirms it (the greatest fixpoint: the whole cycle
	// holds when no walk in it finds an escape). A refusal never rests on an assumption, so it settles at once
	struct proof_forwarding {
		struct key {
			const statement* body = nullptr;
			size_t index = 0;
			const type_info* root = nullptr;
			bool typed = false;   // the proof's own frame with its var parameters typed by the call's arguments
			bool operator==(const key& o) const noexcept { return body == o.body && index == o.index && root == o.root && typed == o.typed; }
		};
		std::vector<key> open;
		std::vector<std::pair<key, bool>> settled;
		size_t lowest_assumed = SIZE_MAX;   // the lowest open position an assumption in the current walk rests on
	};
	bool prove_readonly_parameter(engine& eng, const std::shared_ptr<script_defined_function>& fn, size_t index, type_info_ptr root, proof_forwarding* forwarding,
	                              const std::vector<type_info_ptr>* param_types = nullptr);

	struct admission_builder {
		using dispatch_root = parallel_admission::named_root;
		engine* eng;
		string_symbolizer* sym;
		parallel_admission adm;
		std::vector<std::pair<const void*, const environment*>> visited_bodies;   // called functions' (body, name_scope): two closures over one body read their own captures
		std::unordered_set<type_info*> collected_types;
		std::unordered_map<uint64_t, size_t> capture_index;   // capture_key -> adm.captures slot
		bool in_body = false;   // the walk is in the region's own body, whose names the barrier finds where the statement stands
		std::shared_ptr<environment> name_scope;   // else the scope the walked code finds its names in; null: the program's
		uint64_t capture_key(uint64_t id) const { return in_body ? id | parallel_admission::k_in_body : id; }
		// The scope the walked code finds a name in that is no local, field or method of its own
		std::shared_ptr<environment> scope_of(const identifier_expr& name) const { return name.binding.global_qualified ? nullptr : in_body ? adm.body_scope : name_scope; }
		const script_value* outer_cell(const identifier_expr& name) const { return cell_from(*eng, scope_of(name), name.symbol_id); }
		// What a script's function a call names holds, by its bare name, as its namespace's (N::f) or as its class's (C::f); null for any other callee
		const script_callable* script_callee(const call_expr* call) {
			const script_value* bound = nullptr;
			if (call->callee && call->callee->get_type() == node_type::identifier_expr) {
				const auto& name = static_cast<const identifier_expr&>(*call->callee);
				if (const script_callable* own = own_static(name)) { return own; }
				bound = outer_cell(name);
			} else if (call->callee && call->callee->get_type() == node_type::member_expr && !proof_mode) {
				const auto& m = static_cast<const member_expr&>(*call->callee);
				if (!m.is_static || !m.object) { return nullptr; }
				const std::string path = static_namespace_path(m.object.get());
				const uint64_t name_id = engine_access::symbolize(*eng, m.member);
				const auto cells = namespace_cells(*eng, path);
				bound = cells ? cells->get_own_value_ptr(name_id) : nullptr;
				if (!bound && !path.empty()) { return static_callee(engine_access::get_class_definition(*eng, path).get(), name_id); }
			}
			const script_callable* payload = bound && bound->is_function() ? payload_from_function_value(*bound) : nullptr;
			return payload && payload->kind != script_callable::kind_type::constructor ? payload : nullptr;
		}
		// A class's static method as a call reaches it: a function closed over its class, or the set of its overloads
		std::map<std::pair<const class_definition*, uint64_t>, script_callable> static_callees;
		const script_callable* static_callee(const class_definition* cls, uint64_t name_id) {
			if (!cls) { return nullptr; }
			adm.class_typed = true;
			const script_static_method_dispatch* dispatch = static_method_of(cls, name_id);
			if (!dispatch) { return nullptr; }
			const auto [at, made] = static_callees.try_emplace({ dispatch->cls.get(), name_id });
			if (!made) { return &at->second; }
			const auto closure = std::make_shared<environment>(dispatch->definition_env, sym, dispatch->cls);
			auto set = std::make_shared<function_overload_set>();
			set->name_id = dispatch->name_id;
			set->last_on_miss = true;
			for (const auto& decl : dispatch->cls->script_static_method_overloads().at(dispatch->name_id)) {
				auto fn = std::make_shared<script_defined_function>(decl->shown_name(), decl->parameters, decl->return_type, decl->body, closure, decl->local_count);
				fn->unit = decl->unit;
				fn->decl = decl;
				script_callable payload;
				payload.fn = fn;
				set->members.push_back(std::move(fn));
				set->values.push_back(decl->is_coroutine ? script_value(std::monostate{}, eng) : script_value::make_function(script_callable_thunk{ eng, std::move(payload) }, eng));
			}
			if (set->members.size() == 1 && set->values.front().is_function()) {
				at->second.fn = set->members.front();
			} else {
				at->second.kind = script_callable::kind_type::overload_set;
				at->second.more().overloads = std::move(set);
			}
			return &at->second;
		}
		// The static method a bare name in a class's code calls, ahead of what the code around the class declares
		const script_callable* own_static(const identifier_expr& name) {
			if (proof_mode || name.binding.global_qualified || is_local(&name) || self_field(&name) || (method_class && method_class->defines_method(name.symbol_id))) { return nullptr; }
			return static_callee(in_body ? adm.body_class : method_class, name.symbol_id);
		}
		// Whether every function a call with argc arguments can select returns what `returns` takes
		template <typename Returns>
		static bool every_result(const script_callable& payload, size_t argc, Returns&& returns) {
			if (payload.kind != script_callable::kind_type::overload_set) { return payload.fn && returns(payload.fn->return_type); }
			const auto& members = payload.overloads()->members;
			return std::all_of(members.begin(), members.end(), [&](const auto& member) { return !arity_accepts(member->parameters(), argc) || returns(member->return_type); });
		}
		static std::shared_ptr<environment> beyond_program(std::shared_ptr<environment> scope) { return scope && scope->parent_raw() ? std::move(scope) : nullptr; }
		static std::shared_ptr<environment> class_scope(const class_definition* cls) {
			return cls->is_script_class() ? beyond_program(static_cast<const script_class_definition*>(cls)->namespace_scope()) : nullptr;
		}
		// Where the names of a called function's body stand
		std::shared_ptr<environment> function_scope(const script_defined_function& fn) const {
			if (const class_definition* cls = static_class_of(fn)) { return class_scope(cls); }
			return beyond_program(fn.closure_env ? fn.closure_env : fn.lexical_parent(engine_access::get_global_environment(*eng)));
		}
		// A local's declared type; primitive: it can never hold a class instance (a primitive or string type, or an auto
		// slot the runtime locks to a primitive initializer), so dispatching on it runs no user code
		using local_info = admission_local_info;
		std::vector<std::unordered_map<uint64_t, local_info>> scopes;   // current function's scopes
		bool failed = false;
		// parallel_for bodies (in-place root mode): the element may bind by reference and
		// diagnostics carry the parallel_for prefix. Member access and member STORES are
		// admitted in BOTH forms when the chain roots at a LOCAL identifier - the element
		// (parallel_for's chunk-exclusive owned element, the transform's private by-value
		// copy) or a worker-private local. Enclosing-rooted member access stays rejected
		// (capture classification cannot provision objects). Applies to the whole call
		// graph: helper functions do member work on their own params.
		bool inplace_root = false;
		uint64_t element_symbol = UINT64_MAX;   // the body's first element parameter / loop variable
		std::vector<uint64_t> element_symbols;   // every element root: the zip's further loop variables too
		// By the declaration the name reaches: a callee's local of the name, or a nested block's, is its own
		bool is_element_symbol(uint64_t id) const {
			if (id != element_symbol && std::find(element_symbols.begin(), element_symbols.end(), id) == element_symbols.end()) { return false; }
			const local_info* l = local(id);
			return l && l->element;
		}
		const char* prefix = "parallel_transform";
		std::vector<type_info_ptr> loop_types;   // the declared element type of the array each element root walks, null where none tells

		// Read-only parameter proof (prove_readonly_parameters): the root is a by-value parameter
		// of a serial callee. The parallel rules already reject every enclosing write; on top,
		// any identity-observing use of the root escapes it - a bare use (comparison, argument,
		// return, alias, range source), a member/subscript chain whose static terminal is not a
		// primitive or string (objects and arrays compare by identity), a user method or
		// accessor on it, a compound assignment or ++/-- on it (user operators). Rebinding the
		// parameter itself (`p = x`) is not an escape: it replaces the slot, never the referent.
		bool proof_mode = false;
		bool root_escaped = false;
		type_info_ptr root_type;
		proof_forwarding* forwarding = nullptr;   // the call graph walk this proof's function was reached in
		// the proven function's var parameters typed by the call's arguments (null: as declared), for one written nowhere and bound by no reference
		std::vector<type_info_ptr> param_types;
		bool element_declared_types = false;   // set while a region's by-value element is judged: its chains type from its declaration

		// Read-only local proof (prove_local_aliases): the root is a by-value local declaration `T x = lvalue;` and the walk
		// covers the statements after it in its block (depth 0, the function's locals visible there pre-declared) and every
		// function they call (depth > 0). On top of the parameter rules, nothing in that range may write the source's object:
		// a write rooted at a local lands only in that local's own value tree (a by-value chain from a by-value local other
		// than the source's root) or replaces a local's slot; a write through a reference or a handle may reach the source
		// and escapes (a callee's reference parameter defers to its call sites, which judge the argument they pass)
		bool local_mode = false;
		int fn_depth = 0;
		uint64_t source_root = UINT64_MAX;   // the initializer's root local (UINT64_MAX: a global)

		// Value-bound map binding proof (range_for_binds_values), a local proof whose roots are a by-reference map binding's two names,
		// each statically a scalar or a string, whose slots hold the entry's key and value instead of references: a bare use of one reads
		// it (a value has no identity), every store, compound, increment, mutable alias or writing reference argument through one escapes,
		// and a write of the loop body itself lands where the map cannot be (write_misses_source). The walk's other rules hold callees to
		// their own locals
		bool value_roots = false;
		type_info_ptr source_type;             // the iterated map's declared type
		type_info_ptr source_element;          // its value type
		uint64_t source_global = UINT64_MAX;   // the container's root when it is program state

		// Both proofs: an instance dying while the root lives runs code the walk cannot see, so every place a value of a type
		// whose tree can hold an instance with a script destructor or a copy constructor dies escapes the root (a by-value local or parameter, a
		// replaced slot, a container's mutation, a by-value call result or cast); an untyped value may hold one
		bool type_runs_destructor(const type_info_ptr& t) {
			if (!t) { return true; }
			switch (t->base_type) {
			case script_value_type::jai_null_type:
			case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
			case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
			case script_value_type::jai_shared_ptr_type: case script_value_type::jai_weak_ptr_type: case script_value_type::jai_function_type:
			case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_ivec2_type:
			case script_value_type::jai_ivec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
			case script_value_type::jai_profile_section_type:   // its end closes a section: no script runs
				return false;
			case script_value_type::jai_array_type: return type_runs_destructor(t->element_type());
			case script_value_type::jai_map_type: return type_runs_destructor(t->key_type()) || type_runs_destructor(t->value_type());
			case script_value_type::jai_object_type: {
				if (t->type_name.empty()) { return true; }
				auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(t->type_name));
				return cls && cls->value_tree_copies_observably();   // a copy that runs a copy constructor is as observable as a death
			}
			default:
				return true;
			}
		}
		void note_death(const type_info_ptr& t) { if (proof_mode && type_runs_destructor(t)) { root_escaped = true; } }
		// A store replaces the target's value: the old one dies
		void note_replaced(const expression* target) {
			if (!proof_mode || !target) { return; }
			if (target->get_type() == node_type::identifier_expr) {
				auto* n = static_cast<const identifier_expr*>(target);
				if (is_element_symbol(n)) { note_death(root_type); return; }
				if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id)) {
					if (!l->primitive) { note_death(l->type); }
					return;
				}
				return;   // enclosing state: the walk rejects the store itself
			}
			note_death(proof_chain_type(target));
		}

		admission_builder(engine& e) : eng(&e), sym(engine_access::get_symbolizer(e)) { adm.admitted = false; }

		static bool primitive_or_string(const type_info_ptr& t) {
			if (!t) { return false; }
			switch (t->base_type) {
			case script_value_type::jai_int_type: case script_value_type::jai_float_type:
			case script_value_type::jai_bool_type: case script_value_type::jai_char_type:
			case script_value_type::jai_string_type:
				return true;
			default:
				return false;
			}
		}
		// A reference's target type (a parameter's type may carry the reference or name its target)
		static type_info_ptr referent_type(const type_info_ptr& t) {
			return t && t->is_reference() ? t->element_type() : t;
		}
		// A type that fixes what its slot holds: no var, no auto, no dynamic twin of a var slot
		static bool declared_type(const type_info_ptr& t) {
			return t && t->base_type != script_value_type::jai_any_type && t->base_type != script_value_type::jai_null_type &&
			       !t->dynamic_slot && t->type_name != "auto";
		}
		bool class_has_subclass(const std::string& name) {
			auto cls = engine_access::get_class_registry(*eng).find_script_class(name);
			return !cls || cls->class_family().size() > 1;
		}
		// Static type of a member/subscript chain rooted at the proof root, a declared local or a typed global (null =
		// unknown or a step that can run user code: a user accessor, a field no class declares). declared: the type every
		// value the chain can name has, for a conversion judged ahead of time - a reference's declared target, and a global
		// only where its stamp is fixed for its life (a container's element types; a class with no subclass)
		type_info_ptr proof_chain_type(const expression* e, bool declared = false) {
			if (!e) { return nullptr; }
			if (e->get_type() == node_type::identifier_expr) {
				auto* n = static_cast<const identifier_expr*>(e);
				if (is_element_symbol(n)) { return root_type ? root_type : element_declared_types ? referent_type(local(n->symbol_id)->type) : type_info_ptr(nullptr); }
				if (!n->binding.global_qualified) {
					if (const local_info* l = local(n->symbol_id)) {
						if (!declared) { return l->type; }
						const type_info_ptr t = l->reference ? l->referent : l->type;
						return declared_type(t) ? t : nullptr;
					}
					if (self_field(n)) { return nullptr; }
				}
				const script_value* global = outer_cell(*n);
				if (!global) { return nullptr; }
				type_info_ptr t = global->get_type_info();
				if (!t || t->base_type == script_value_type::jai_any_type || t->dynamic_slot) { return nullptr; }   // a var global holds anything next
				if (declared && (!declared_type(t) || (class_type(t) && class_has_subclass(t->type_name)))) { return nullptr; }
				return t;
			}
			if (e->get_type() == node_type::member_expr) {
				auto* m = const_cast<member_expr*>(static_cast<const member_expr*>(e));
				type_info_ptr base = proof_chain_type(m->object.get(), declared);
				if (!base || base->base_type != script_value_type::jai_object_type || base->type_name.empty()) { return nullptr; }
				auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(base->type_name));
				if (!cls) { return nullptr; }
				if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
				if (read_runs_accessor(cls.get(), m->member_id)) { return nullptr; }
				if (!cls->find_field_declaring_class(m->member_id)) { return nullptr; }
				const type_info_ptr field = cls->get_field_declared_type(m->member_id);
				return declared && !declared_type(field) ? nullptr : field;
			}
			if (e->get_type() == node_type::binary_expr) {
				auto* b = static_cast<const binary_expr*>(e);
				if (b->op.type != token_type::left_bracket) { return nullptr; }
				type_info_ptr base = proof_chain_type(b->left.get(), declared);
				if (!base) { return nullptr; }
				if (base->base_type == script_value_type::jai_array_type) { const type_info_ptr t = base->element_type(); return declared && !declared_type(t) ? nullptr : t; }
				if (base->base_type == script_value_type::jai_map_type) {
					if (!plain_data(base->key_type())) { return nullptr; }   // a lookup orders instance keys by their own operator<
					const type_info_ptr t = base->value_type();
					return declared && !declared_type(t) ? nullptr : t;
				}
				if (base->base_type == script_value_type::jai_string_type) { return base; }   // a char: no identity, stands in as its string type
				return nullptr;
			}
			return nullptr;
		}
		// Proof mode: a chain rooted at the parameter, read as a VALUE. Index expressions walk
		// under the normal rules; the terminal must be statically primitive or string
		bool proof_chain_value(const expression_ptr& e) {
			if (!walk_chain_indexes(e.get())) { return false; }
			if (!root_chain_reads_value(e.get())) { root_escaped = true; }
			return true;
		}
		bool walk_chain_indexes(const expression* e) {
			while (e) {
				if (e->get_type() == node_type::member_expr) { e = static_cast<const member_expr*>(e)->object.get(); continue; }
				if (e->get_type() == node_type::binary_expr) {
					auto* b = static_cast<const binary_expr*>(e);
					if (!walk_expr(b->right)) { return false; }
					e = b->left.get();
					continue;
				}
				break;
			}
			return true;
		}

		// A member read through a receiver declared cls runs a user getter when cls or any class derived from it
		// declares one (the instance may be a subclass)
		bool accessor_in_hierarchy(const class_definition* cls, uint64_t accessor_id) {
			const auto family = cls->class_family();
			return std::any_of(family.begin(), family.end(), [&](const class_definition* held) { return held->user_accessor(accessor_id) != nullptr; });
		}
		bool read_runs_accessor(const class_definition* cls, uint64_t member_id) {
			return accessor_in_hierarchy(cls, sym->get_getter_id_with_view(member_id).first);
		}
		// A store (and, for a compound, the read) through a member of a statically typed receiver: the receiver chain,
		// the accessors of every class the instance may be, and the field's conversion
		bool member_store_may_run_code(member_expr* m, const expression_ptr& value, bool reads) {
			type_info_ptr base = proof_chain_type(m->object.get());
			if (!class_type(base)) { return true; }
			auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(base->type_name));
			if (!cls) { return true; }
			if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
			if (reads && read_runs_accessor(cls.get(), m->member_id)) { return true; }
			if (accessor_in_hierarchy(cls.get(), sym->get_setter_id_with_view(m->member_id).first)) { return true; }
			if (!cls->find_field_declaring_class(m->member_id)) { return true; }
			return conversion_may_run_code(cls->get_field_declared_type(m->member_id), value);
		}

		// Proof mode has no worker walls, so every place user code can run on a value the walk cannot see through
		// escapes the root: an operator, a truthiness test, a conversion or a method on a value that may be a class
		// instance. maybe_object is false only where the static kind is a primitive or a string.
		type_info_ptr return_type;   // the walked function's declared return type

		static bool class_type(const type_info_ptr& t) {
			return t && t->base_type == script_value_type::jai_object_type && !t->type_name.empty();
		}
		// The class every value of e is (that class or a subclass, which a slot of the class takes without running code), or
		// empty: a name, a reference, or a member/subscript chain from any root with declared steps
		std::string_view static_class(const expression_ptr& e) {
			type_info_ptr t;
			if (e && e->get_type() == node_type::identifier_expr) {
				auto* n = static_cast<const identifier_expr*>(e.get());
				if (is_element_symbol(n)) { t = root_type; }
				else if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id)) { t = l->reference ? l->referent : l->type; }
				else { t = proof_chain_type(e.get(), true); }
			} else if (e && chain_root_is_element(e)) {
				t = proof_chain_type(e.get());
			} else if (e && (e->get_type() == node_type::member_expr ||
			                 (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e.get())->op.type == token_type::left_bracket))) {
				t = proof_chain_type(e.get(), true);
			}
			return class_type(t) && declared_type(t) ? std::string_view(t->type_name) : std::string_view();
		}
		static bool primitive_result_method(std::string_view name) {
			static constexpr std::string_view k_primitive[] = {
				"size", "empty", "length", "has", "contains", "index_of", "find", "rfind", "find_first_of", "find_last_of",
				"find_first_not_of", "find_last_not_of", "starts_with", "ends_with", "count", "to_int",
			};
			for (auto n : k_primitive) { if (name == n) { return true; } }
			return false;
		}
		// Builtins that call back into script (a predicate, a comparator, an element's operator< or to_string)
		static bool builtin_runs_script(std::string_view name, const type_info_ptr& receiver) {
			if (name == "sort" || name == "filter" || name == "remove_if" || name == "join") { return true; }
			return receiver && receiver->base_type == script_value_type::jai_array_type &&
			       (name == "map" || name == "reduce" || name == "for_each" || name == "find" || name == "find_index" || name == "some" || name == "every");
		}
		static bool builtin_container(const type_info_ptr& t) {
			return t && (t->base_type == script_value_type::jai_array_type || t->base_type == script_value_type::jai_map_type ||
			             t->base_type == script_value_type::jai_string_type);
		}
		// A type no value of which holds a class instance: a primitive, a string, or an array or map of such
		static bool plain_data(const type_info_ptr& t) {
			if (!t) { return false; }
			if (t->base_type == script_value_type::jai_array_type) { return plain_data(t->element_type()); }
			if (t->base_type == script_value_type::jai_map_type) { return plain_data(t->key_type()) && plain_data(t->value_type()); }
			return primitive_or_string(t);
		}
		// A builtin that compares or orders what its container holds runs the held instances' own operators, a held instance as
		// the operator's object (element_dispatch)
		static bool builtin_runs_operators(std::string_view name, const type_info_ptr& receiver) {
			const bool array = receiver && receiver->base_type == script_value_type::jai_array_type;
			if (!array && !(receiver && receiver->base_type == script_value_type::jai_map_type)) { return false; }
			return jai::detail::element_dispatch(name, array).count != 0 && !plain_data(array ? receiver->element_type() : receiver->key_type());
		}
		bool builtin_method_call(const call_expr* call) {
			if (!call->callee || call->callee->get_type() != node_type::member_expr) { return false; }
			auto* m = static_cast<const member_expr*>(call->callee.get());
			if (m->is_static) { return false; }
			const type_info_ptr receiver = proof_chain_type(m->object.get());
			return !builtin_runs_script(m->member, receiver) && builtin_container(receiver) && !builtin_runs_operators(m->member, receiver);
		}
		// THE rule of a root that is read where it lies (a proof's parameter or local, a region's by-value element), in two parts.
		// A chain from it read as a value ends, by its declared types, in a primitive or a string: an instance, a container or a
		// value the walk cannot type may meet code that writes it (a method, an operator, a conversion, a reference parameter) or
		// tells a copy from the original
		bool root_chain_reads_value(const expression* e) { return primitive_or_string(proof_chain_type(e)); }
		// A method on a chain from it is a read-only builtin of a receiver that is statically a string, an array or a map and runs
		// no script: a method's name says nothing about a receiver that may be an instance. A proof escapes on every use of a
		// reference a builtin hands back into the root (first, last, get); a region's walk follows none, so there an array's or
		// a map's builtin answers with a count, a flag or an index
		bool root_receiver_reads(const member_expr* m) {
			const type_info_ptr receiver = proof_chain_type(m->object.get());
			if (!builtin_container(receiver) || !parallel_readonly_method(m->member) || builtin_runs_script(m->member, receiver) ||
			    builtin_runs_operators(m->member, receiver)) {
				return false;
			}
			return proof_mode || receiver->base_type == script_value_type::jai_string_type || primitive_result_method(m->member);
		}
		bool maybe_object(const expression_ptr& e) {
			if (!e) { return false; }
			switch (e->get_type()) {
			case node_type::literal_expr:
				return false;
			case node_type::identifier_expr: {
				auto* n = static_cast<const identifier_expr*>(e.get());
				if (is_element_symbol(n)) { return !value_roots; }
				if (!n->binding.global_qualified) {
					if (const local_info* l = local(n->symbol_id)) { return !l->primitive; }
					if (self_field(n)) { return true; }
				}
				const script_value* global = outer_cell(*n);
				return !(global && primitive_or_string(global->get_type_info()));
			}
			case node_type::member_expr:
				return static_cast<const member_expr*>(e.get())->is_static || !primitive_or_string(proof_chain_type(e.get()));
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(e.get());
				if (b->op.type == token_type::left_bracket) { return !primitive_or_string(proof_chain_type(e.get())); }
				return maybe_object(b->left) || maybe_object(b->right);
			}
			case node_type::unary_expr:
				return maybe_object(static_cast<const unary_expr*>(e.get())->operand);
			case node_type::ternary_expr: {
				auto* t = static_cast<const ternary_expr*>(e.get());
				return maybe_object(t->then_expression) || maybe_object(t->else_expression);
			}
			case node_type::cast_expr:
				return static_cast<const cast_expr*>(e.get())->type_value || !primitive_or_string(static_cast<const cast_expr*>(e.get())->target);
			case node_type::assignment_expr: {
				auto* a = static_cast<const assignment_expr*>(e.get());
				if (a->target && a->target->get_type() == node_type::identifier_expr) {
					auto* n = static_cast<const identifier_expr*>(a->target.get());
					if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id); l && l->primitive) { return false; }
				}
				return maybe_object(a->target) || maybe_object(a->value);
			}
			case node_type::call_expr: {
				auto* call = static_cast<const call_expr*>(e.get());
				if (const script_callable* payload = script_callee(call)) {
					return !every_result(*payload, call->arguments.size(), [](const type_info_ptr& t) { return primitive_or_string(t); });
				}
				if (call->callee && call->callee->get_type() == node_type::member_expr) {
					auto* m = static_cast<const member_expr*>(call->callee.get());
					if (m->is_static) { return jai::detail::math_intrinsic_for_call(m) == jai::detail::math_fn::none; }
					// value roots: a builtin of a receiver that holds no instance hands back what it holds, what it makes, or an argument
					if (value_roots && builtin_method_call(call) && plain_data(proof_chain_type(m->object.get()))) {
						return std::any_of(call->arguments.begin(), call->arguments.end(), [this](const expression_ptr& a) { return maybe_object(a); });
					}
					return !(builtin_method_call(call) && primitive_result_method(m->member));
				}
				if (call->callee && call->callee->get_type() == node_type::identifier_expr) {
					auto* callee = static_cast<const identifier_expr*>(call->callee.get());
					if (primitive_ctor_name(callee->name)) { return false; }
					// value roots: a pure host function over operands that hold no instance makes a scalar, a string or a math vector
					if (const script_value* bound = value_roots && proof_pure_host_function(callee->name) ? outer_cell(*callee) : nullptr; bound && bound->is_function()) {
						return std::any_of(call->arguments.begin(), call->arguments.end(), [this](const expression_ptr& a) { return maybe_object(a); });
					}
				}
				return true;
			}
			default:
				return true;
			}
		}
		// A conversion into a slot declared t runs user code: a primitive slot takes an instance through its to_int() /
		// to_float() / to_string() / to_bool(), a class slot takes anything but its own class through a converting
		// constructor or operator=
		bool conversion_may_run_code(const type_info_ptr& t, const expression_ptr& value) {
			if (!t || t->base_type == script_value_type::jai_any_type) { return false; }
			if (primitive_or_string(t)) { return maybe_object(value); }
			if (class_type(t)) {
				if (value && value->get_type() == node_type::literal_expr && static_cast<const literal_expr*>(value.get())->value.is_null()) { return false; }
				return static_class(value) != std::string_view(t->type_name);
			}
			return false;
		}
		// A slot declared a class takes another value through its converting constructor: the construction t(value), admitted with
		// the body's others (a conversion into a slot the walk cannot type, unadmitted, is refused when it runs)
		// declared: a declaration, a return and a field's default copy the value ahead of any conversion; taken: an argument, a cast and a
		// constructor's list hand the constructor the value itself, and copy one of the slot's class; stored: so does a store, which copies
		// by note_store_conversions
		enum class slot_kind : uint8_t { declared, taken, stored };
		// possible: only where a receiver or a target the walk cannot tell is of the class that declares the slot
		void note_converting_construction(const type_info_ptr& t, const expression_ptr& value, const ast_node* site, slot_kind slot = slot_kind::taken, bool possible = false) {
			if (proof_mode || !value) { return; }
			if (slot == slot_kind::taken) { note_taken_copy(t, value); }
			else if (slot == slot_kind::declared && !(t && (t->is_reference() || primitive_or_string(t)))) { note_copied(value); }
			note_operand_dispatch(value, jai::detail::conversion_dispatch(jai::detail::const_referent(t.get())), site);   // a const string& takes a temporary
			if (!class_type(t) || !conversion_may_run_code(t, value)) { return; }
			const uint64_t name_id = sym->intern(t->type_name);
			const std::shared_ptr<class_definition> cls = constructor_class(name_id);
			if (!cls || !has_true_single_param_conversion_ctor(cls)) { return; }
			const type_info_ptr held = declared_value_of(value.get()).type;
			if (class_type(held)) {
				const class_definition* const own = object_class(held);
				adm.class_typed = true;
				if (own && own->derives_from(cls.get())) { return; }
			}
			if (!possible || std::none_of(adm.constructions.begin(), adm.constructions.end(), [&](const auto& c) { return c.name_id == name_id && c.argc == 1; })) {
				adm.constructions.push_back({ name_id, sym->get_string(name_id), 1, site });
				adm.constructions.back().possible = possible;
			}
			if (slot == slot_kind::declared || !cls->is_script_class()) { return; }
			for (const auto& ctor : std::static_pointer_cast<script_class_definition>(cls)->get_constructor_asts()) {
				if (ctor && !ctor->parameters.empty() && !ctor->parameters[0].is_reference && arity_accepts(ctor->parameters, 1)) { note_taken_copy(ctor->parameters[0].type, value); }
			}
			note_constructor_reference_arguments(cls, { value }, /*converting=*/true);
		}
		// A const T& over a value that is no T, and a loop's typed variable, take a temporary made of the value itself
		void note_lent(const type_info_ptr& t, const expression_ptr& value, const ast_node* site, bool possible = false) {
			if (proof_mode || !value) { return; }
			const type_info_ptr made = referent_type(t);
			note_converting_construction(made, value, site, slot_kind::stored, possible || (class_type(made) && !declared_value_of(value.get()).type));
		}
		// The storage a chain names as it is declared, an element's by the loop's type (the verdict then stands on the classes as they are);
		// null where no declaration tells
		type_info_ptr storage_type(expression* e) {
			adm.class_typed = true;
			type_info_ptr result = declared_value_of(e).type;
			if (!result) {
				const bool outer = std::exchange(element_declared_types, true);
				result = store_slot_type(e);
				element_declared_types = outer;
			}
			return declared_or_null(result);
		}
		bool may_be_text(expression* e) {
			if (!jai::detail::operand_may_be_text(e)) { return false; }
			const type_info_ptr held = storage_type(e);
			return jai::detail::type_may_hold_text(held.get());
		}
		// Every overload of a name that a call on a receiver declared cls may run: those its chain and its subclasses declare, or any
		// class's where the walk cannot type the receiver (an element: its class is the barrier's)
		template <typename Visit>
		void for_each_overload(const class_definition* cls, uint64_t name_id, Visit&& visit) {
			for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
				const class_definition* level = entry.second.get();
				if (!level || (cls && !related(level, cls))) { continue; }
				const auto& table = level->script_method_overloads();
				const auto found = table.find(name_id);
				if (found == table.end()) { continue; }
				for (const auto& decl : found->second) { if (decl) { visit(level, decl); } }
			}
		}
		// An argument handed to a reference parameter of these: the barrier judges the callees where it is a part of a captured value,
		// those that take it by const T& by what they run on it (its text, a comparison)
		void note_reference_argument(const expression_ptr& argument, size_t position, const std::vector<parallel_admission::captured_method_call::callee>& callees) {
			if (callees.empty()) { return; }
			const bool writes = std::any_of(callees.begin(), callees.end(), [&](const auto& c) {
				return !ref_parameter_takes_temporary(*eng, c.decl->parameters, c.decl->body.get(), position, true);
			});
			if (writes) { note_loop_variable_reference_argument(argument); }
			for (const dispatch_root& r : roots_of(argument.get())) {
				parallel_admission::captured_method_call c = captured_use(r, argument.get(), argument.get());
				c.dispatch = true;
				c.callees = callees;
				c.position = position;
				note_captured_use(r, std::move(c));
			}
		}
		// converting: no copy constructor of the class is a conversion
		void note_constructor_reference_arguments(const std::shared_ptr<class_definition>& cls, const std::vector<expression_ptr>& args, bool converting = false) {
			if (!cls->is_script_class()) { return; }
			const auto copying = converting ? jai::detail::declared_copy_constructor(*cls) : nullptr;
			for (size_t i = 0; i < args.size(); ++i) {
				std::vector<parallel_admission::captured_method_call::callee> callees;
				bool object = !converting;
				for (const auto& ctor : static_cast<const script_class_definition&>(*cls).get_constructor_asts()) {
					if (!ctor || ctor == copying || !arity_accepts(ctor->parameters, args.size())) { continue; }
					object = object && binds_object(ctor->parameters, i);
					if (binds_argument(ctor->parameters, i)) { callees.push_back({ cls.get(), ctor }); }
				}
				if (object && !callees.empty()) { object_arguments.push_back(args[i].get()); }
				note_reference_argument(args[i], i, callees);
			}
		}
		// An operator's other operand is its argument. on: the operand it runs on, any class's where the walk cannot type it
		void note_operand_argument(expression* on, std::initializer_list<std::string_view> names, const expression_ptr& argument, uint64_t compound = 0) {
			if (proof_mode || !argument) { return; }
			const bool object = maybe_object(argument);   // a number is only written: nothing runs on it
			const type_info_ptr held = storage_type(on);
			if (builtin_container(held) || primitive_or_string(held)) { return; }
			for (const std::string_view name : names) { (void)admit_host_writes(host_operator_writes(held, name, { on, argument.get() }), { argument }); }
			const class_definition* cls = class_type(held) ? engine_access::get_class_registry(*eng).find_script_class(std::string(held->type_name)).get() : nullptr;
			if (!cls && class_type(held)) { return; }
			std::vector<parallel_admission::captured_method_call::callee> callees;
			for (const std::string_view name : names) {
				const auto id = sym->find(name);
				if (!id) { continue; }
				for_each_overload(cls, *id, [&](const class_definition* level, const std::shared_ptr<function_decl>& decl) {
					if (!binds_argument(decl->parameters, 0) || !arity_accepts(decl->parameters, 1)) { return; }
					if (object || !ref_parameter_takes_temporary(*eng, decl->parameters, decl->body.get(), 0, true)) { callees.push_back({ level, decl, *id == compound ? 0 : compound }); }
				});
			}
			note_reference_argument(argument, 0, callees);
		}
		// An array's search compares its elements with the value, a map orders its keys and the key asked for: each of one class
		void note_compared(const expression_ptr& with, bool searched) {
			if (searched) { note_operand_argument(with.get(), { "==", "<=>" }, with); }
			else { note_operand_argument(with.get(), { "<", "<=>", "==" }, with); }
		}
		// A subscript's index: a map orders it with its keys, and an instance's operator[] takes it as an argument
		void note_key(const binary_expr* n) {
			if (proof_mode || class_type(storage_type(n->left.get()))) { return; }
			note_operand_dispatch(n->right, jai::detail::key_dispatch(), n->right.get());
			note_compared(n->right, false);
		}
		// What a subscript runs, alone or under a member: its container's own operator[], or the order of a map's keys
		void note_subscript(const binary_expr* n) {
			if (proof_mode) { return; }
			note_operand_dispatch(n->left, jai::detail::binary_operand_dispatch(n->op.type, true, may_be_text(n->right.get())), n, false, n->right.get());
			note_key(n);
			note_operand_argument(n->left.get(), { "[]" }, n->right);
			const type_info_ptr container = storage_type(n->left.get());
			if (!container || (container->base_type == script_value_type::jai_map_type && !plain_data(container->key_type()))) {
				note_captured_dispatch(n->left, jai::detail::key_dispatch(), n, /*held_only*/ true);
			}
		}
		// What e names a part of (for_each_named_root): captured values, and what a reference local or parameter in it names
		std::vector<dispatch_root> roots_of(const expression* e) {
			std::vector<dispatch_root> result;
			const auto add = [&](const dispatch_root& r) { if (std::find(result.begin(), result.end(), r) == result.end()) { result.push_back(r); } };
			for_each_named_root(e, /*part=*/true, [&](identifier_expr* n, const local_info* own) {
				if (own) {
					for (const dispatch_root& r : own->names) { add(r); }
					return;
				}
				dispatch_root captured;
				captured.capture = capture_key(captured_root(n)->symbol_id);
				captured.returned = !returning_bodies.empty();
				add(captured);
			});
			return result;
		}
		// Of a conditional each arm by its own chain: the barrier follows one from the captured name, which is in one of them
		void note_named(local_info& reference, const expression* e, bool elements = false) {
			if (e && e->get_type() == node_type::ternary_expr) {
				for (const expression_ptr* arm : { &static_cast<const ternary_expr*>(e)->then_expression, &static_cast<const ternary_expr*>(e)->else_expression }) {
					note_named(reference, implicit_reference_operand(*arm).get(), elements);
				}
				return;
			}
			for (dispatch_root& r : roots_of(e)) {
				r.alias_chain = r.alias ? nullptr : e;
				r.alias = true;
				r.alias_elements = elements;
				reference.names.push_back(r);
			}
		}
		// A by-value parameter, a cast or a constructor's list copies a value of the type it is declared; the barrier, which has the value,
		// tells whether this is one, or goes to a converting constructor as it is
		void note_taken_copy(const type_info_ptr& t, const expression_ptr& value) {
			if (!(t && (t->is_reference() || primitive_or_string(t)))) { note_copied(value, t); }
		}
		// A use that copies what e names: a class's T(T& from) may write it. taken_by: the use copies what is of this type alone
		void note_copied(const expression_ptr& e, const type_info_ptr& taken_by = nullptr) {
			if (proof_mode || !e || !maybe_object(e)) { return; }
			adm.class_typed = true;
			if (!copies_by_reference()) { return; }
			for (const dispatch_root& r : roots_of(e.get())) {
				parallel_admission::captured_method_call c = captured_use(r, e.get(), e.get());
				c.dispatch = c.copied = true;
				c.taken_by = taken_by;
				note_captured_use(r, std::move(c));
			}
		}
		std::optional<bool> any_copy_by_reference;
		bool copies_by_reference() {
			if (!any_copy_by_reference) {
				const auto& classes = engine_access::get_class_registry(*eng).script_classes_;
				any_copy_by_reference = std::any_of(classes.begin(), classes.end(), [](const auto& entry) {
					const auto ctor = entry.second ? jai::detail::declared_copy_constructor(*entry.second) : nullptr;
					return ctor && writes_argument(ctor->parameters, 0);
				});
			}
			return *any_copy_by_reference;
		}

		// ===== What a receiver is declared =====
		// The class of the objects a value of type t is or holds a handle to, null where the engine has none of the name
		const class_definition* object_class(const type_info_ptr& t) const {
			const type_info_ptr object = t && (t->base_type == script_value_type::jai_shared_ptr_type || t->base_type == script_value_type::jai_weak_ptr_type) ? t->element_type() : t;
			if (!class_type(object)) { return nullptr; }
			auto& registry = engine_access::get_class_registry(*eng);
			if (const auto script = registry.find_script_class(std::string(object->type_name))) { return script.get(); }
			const auto host = registry.cpp_classes_.find(std::string(object->type_name));
			return host != registry.cpp_classes_.end() ? host->second.get() : nullptr;
		}
		static type_info_ptr declared_or_null(const type_info_ptr& t) {
			const type_info_ptr held = referent_type(t);
			return declared_type(held) ? held : type_info_ptr(nullptr);
		}
		static bool related(const class_definition* a, const class_definition* b) { return a->derives_from(b) || b->derives_from(a); }
		// The declared type of a field of an object of cls or of any class derived from it, null where one declares the name again
		static type_info_ptr declared_field(const class_definition* cls, uint64_t member_id) {
			const class_definition* const owner = cls->find_field_declaring_class(member_id);
			const auto family = cls->class_family();
			const bool one = owner && std::all_of(family.begin(), family.end(), [&](const class_definition* held) { return held->find_field_declaring_class(member_id) == owner; });
			return one ? declared_or_null(cls->get_field_declared_type(member_id)) : type_info_ptr(nullptr);
		}
		// An element, or a map's value, of what `of` names
		static declared_value declared_element(const declared_value& of) {
			declared_value result;
			result.captured = of.captured;
			if (of.type && of.type->base_type == script_value_type::jai_array_type) { result.type = declared_or_null(of.type->element_type()); }
			if (of.type && of.type->base_type == script_value_type::jai_map_type) { result.type = declared_or_null(of.type->value_type()); }
			return result;
		}
		// What every overload a call of the method can select returns, on an object declared cls: null where they differ or none is a script's
		type_info_ptr method_result(const class_definition* cls, uint64_t name_id, size_t argc) {
			type_info_ptr result;
			for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
				const class_definition* level = entry.second.get();
				if (!level || !related(level, cls)) { continue; }
				const auto& table = level->script_method_overloads();
				const auto found = table.find(name_id);
				if (found == table.end()) { continue; }
				for (const auto& decl : found->second) {
					if (!decl || !arity_accepts(decl->parameters, argc)) { continue; }
					const type_info_ptr returned = decl->is_coroutine ? type_info_ptr(nullptr) : declared_or_null(decl->return_type);
					if (!returned || (result && !result->equals(*returned))) { return nullptr; }
					result = returned;
				}
			}
			return result;
		}
		type_info_ptr call_result(const call_expr* call) {
			const size_t argc = call->arguments.size();
			if (!call->callee) { return nullptr; }
			if (call->callee->get_type() == node_type::identifier_expr) {
				const auto* n = static_cast<const identifier_expr*>(call->callee.get());
				if (is_local(n)) { return nullptr; }
				if (method_class && !n->binding.global_qualified && method_class->defines_method(n->symbol_id)) { return method_result(method_class, n->symbol_id, argc); }
				if (const auto made = primitive_ctor_name(n->name) ? nullptr : constructor_class(n->symbol_id)) { return made->get_type_info(); }
			} else if (call->callee->get_type() == node_type::member_expr && !static_cast<const member_expr*>(call->callee.get())->is_static) {
				const auto* m = static_cast<const member_expr*>(call->callee.get());
				const declared_value receiver = declared_value_of(m->object.get());
				if (const class_definition* cls = object_class(receiver.type)) { return method_result(cls, sym->intern(m->member), argc); }
				return element_handing_receiver(call) && argc <= 1 ? declared_element(receiver).type : type_info_ptr(nullptr);
			} else if (const auto made = constructor_class(qualified_name(call->callee.get()))) {
				return made->get_type_info();
			}
			const script_callable* fn = script_callee(call);
			type_info_ptr result;
			const auto agrees = [&](const type_info_ptr& t) {
				const type_info_ptr returned = declared_or_null(t);
				if (!returned || (result && !result->equals(*returned))) { return false; }
				result = returned;
				return true;
			};
			return fn && every_result(*fn, argc, agrees) ? result : type_info_ptr(nullptr);
		}
		declared_value declared_value_of(const expression* e) {
			declared_value result;
			if (!e) { return result; }
			switch (e->get_type()) {
			case node_type::literal_expr:
				result.type = declared_or_null(static_cast<const literal_expr*>(e)->value.get_type_info());
				return result;
			case node_type::this_expr:
				if (method_class) { result.type = method_class->get_type_info(); }
				return result;
			case node_type::super_expr:
				if (const class_definition* base = method_class ? method_class->parent_ptr() : nullptr) { result.type = base->get_type_info(); }
				return result;
			case node_type::identifier_expr: {
				const auto* n = static_cast<const identifier_expr*>(e);
				if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id)) {
					result = l->named;
					if (const type_info_ptr own = declared_or_null(l->type ? l->type : l->referent)) { result.type = own; }
					if (l->element && !proof_mode) {
						result.element = true;
						const auto found = std::find(element_symbols.begin(), element_symbols.end(), n->symbol_id);
						const size_t position = n->symbol_id == element_symbol ? 0 : 1 + static_cast<size_t>(found - element_symbols.begin());
						if (!result.type && position < loop_types.size() && loop_types[position]) {
							result.type = loop_types[position];
							adm.loop_typed = true;
						}
					}
					return result;
				}
				if (self_field(n)) {
					result.type = declared_field(method_class, n->symbol_id);
					return result;
				}
				result.captured = true;   // the program may declare the name again with another type: the value tells
				return result;
			}
			case node_type::member_expr: {
				const auto* m = static_cast<const member_expr*>(e);
				if (m->is_static) { result.captured = true; return result; }
				const declared_value object = declared_value_of(m->object.get());
				if (m->entry_half) {
					const bool value = m->entry_half == jai::detail::entry_half_value || m->entry_half == jai::detail::entry_half_reference;
					if (value && object.type && object.type->base_type == script_value_type::jai_map_type) { return declared_element(object); }
					result.captured = object.captured;
					return result;
				}
				result.captured = object.captured;
				const class_definition* const cls = object_class(object.type);
				const uint64_t member_id = m->member_id == UINT64_MAX ? sym->intern(m->member) : m->member_id;
				if (cls && !read_runs_accessor(cls, member_id)) { result.type = declared_field(cls, member_id); }
				return result;
			}
			case node_type::binary_expr: case node_type::unary_expr: {
				const jai::detail::result_method run = jai::detail::method_of_result(e);
				if (!run.receiver) { return result; }
				const declared_value on = declared_value_of(run.receiver);
				if (const class_definition* cls = object_class(on.type)) {
					result.type = method_result(cls, sym->intern(run.name), run.arguments.size());
					return result;
				}
				return run.name == "[]" ? declared_element(on) : result;
			}
			case node_type::ternary_expr: {
				const auto* t = static_cast<const ternary_expr*>(e);
				const declared_value then_value = declared_value_of(t->then_expression.get()), else_value = declared_value_of(t->else_expression.get());
				if (then_value.type && else_value.type && then_value.type->equals(*else_value.type)) { result.type = then_value.type; }
				result.captured = then_value.captured && else_value.captured;
				return result;
			}
			case node_type::cast_expr: {
				const auto* c = static_cast<const cast_expr*>(e);
				if (c->implicit_ref) { return declared_value_of(c->operand.get()); }
				if (!c->type_value) { result.type = declared_or_null(c->target); }
				return result;
			}
			case node_type::new_expr:
				result.type = declared_or_null(static_cast<const new_expr*>(e)->type);
				return result;
			case node_type::call_expr:
				result.type = call_result(static_cast<const call_expr*>(e));
				return result;
			default:
				return result;
			}
		}
		// What a declaration without a type of its own holds by its initializer. A value (var: an unconstrained one, or a copy of what the
		// walk cannot type) may be another's next, a const one never
		declared_value held_by_declaration(const type_info_ptr& declared, bool reference, bool constant, declared_value initializer) const {
			const bool var = !reference && !constant && declared && declared->base_type == script_value_type::jai_any_type;
			initializer.element = false;
			return proof_mode || var || (!reference && !initializer.type) ? declared_value{} : initializer;
		}
		// The receiver of a method call (null: this, by a sibling's bare name), as its record holds it
		struct declared_receiver {
			parallel_admission::receiver_kind kind = parallel_admission::receiver_kind::unknown;
			const class_definition* cls = nullptr;
		};
		declared_receiver receiver_of(const expression* receiver) {
			using kind = parallel_admission::receiver_kind;
			if (!receiver || (receiver->get_type() == node_type::this_expr && method_class)) {
				return { walked_method ? kind::own : kind::declared, method_class };   // in a constructor, a destructor or an operator: of its class
			}
			const declared_value value = declared_value_of(receiver);
			if (const class_definition* const cls = object_class(value.type)) { return { value.element ? kind::element : kind::declared, cls }; }
			if (value.type) {
				const bool handle = value.type->base_type == script_value_type::jai_shared_ptr_type || value.type->base_type == script_value_type::jai_weak_ptr_type;
				const type_info_ptr held = handle ? value.type->element_type() : value.type;
				return { declared_type(held) && held->base_type != script_value_type::jai_object_type ? kind::none : kind::unknown };
			}
			if (value.element && element_symbols.empty()) { return { kind::element }; }   // with several loop variables, which one's classes no declaration tells
			return { value.captured ? kind::captured : kind::unknown };
		}
		// The declared type of a store's target: a field of the walked method's object by its bare name or this.name, else the chain's
		type_info_ptr store_slot_type(expression* target) {
			uint64_t field = UINT64_MAX;
			if (method_class && target && target->get_type() == node_type::identifier_expr) {
				auto* n = static_cast<identifier_expr*>(target);
				if (!n->binding.global_qualified && !local(n->symbol_id) && self_field(n)) { field = n->symbol_id; }
			} else if (method_class && target && target->get_type() == node_type::member_expr) {
				auto* m = static_cast<member_expr*>(target);
				if (m->object && m->object->get_type() == node_type::this_expr) {
					if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
					if (self_field(m->member_id)) { field = m->member_id; }
				}
			}
			return field != UINT64_MAX ? method_class->get_field_declared_type(field) : proof_chain_type(target);
		}
		// A plain store converts its value into the target's declared type; a member of a receiver the walk cannot type (an element's)
		// may be the field of that name of any class
		void note_store_conversions(expression* target, const expression_ptr& value, const ast_node* site) {
			if (proof_mode) { return; }
			note_operand_argument(target, { "=" }, value);
			// a store copies into a var, a container or a map's entry; an instance takes another of its class field by field
			auto* entry = target && target->get_type() == node_type::binary_expr ? static_cast<binary_expr*>(target) : nullptr;
			const type_info_ptr container = entry ? storage_type(entry->left.get()) : type_info_ptr(nullptr);
			if (!class_type(storage_type(target)) || (container && container->base_type == script_value_type::jai_map_type)) { note_copied(value); }
			if (const type_info_ptr t = store_slot_type(target)) {
				note_converting_construction(t, value, site, slot_kind::stored);
				return;
			}
			if (!target || target->get_type() != node_type::member_expr) { return; }
			auto* m = static_cast<member_expr*>(target);
			if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
			const class_definition* const cls = object_class(declared_value_of(m->object.get()).type);
			for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
				if (entry.second && entry.second->find_field_declaring_class(m->member_id) == entry.second.get() && (!cls || related(entry.second.get(), cls))) {
					note_converting_construction(entry.second->get_field_declared_type(m->member_id), value, site, slot_kind::stored, /*possible*/ !cls || !cls->derives_from(entry.second.get()));
				}
			}
		}
		// The by-value parameters of the declarations a call's argument count reaches convert its arguments
		void note_argument_conversions(const std::vector<std::shared_ptr<function_decl>>& decls, const std::vector<expression_ptr>& args, bool possible = false) {
			for (const auto& decl : decls) {
				if (!decl || !arity_accepts(decl->parameters, args.size())) { continue; }
				for (size_t i = 0; i < args.size() && i < decl->parameters.size(); ++i) {
					const parameter& p = decl->parameters[i];
					if (!p.is_reference) { note_converting_construction(p.type, args[i], args[i].get(), slot_kind::taken, possible); }
					else if (p.is_const) { note_lent(p.type, args[i], args[i].get(), possible); }
				}
			}
		}
		// The script class a receiver is declared (this: the class whose method the walk is in), null when the walk cannot type it
		const class_definition* receiver_class(const expression* receiver) {
			if (receiver && receiver->get_type() == node_type::this_expr) { return method_class; }
			if (!proof_mode) {
				adm.class_typed = true;
				if (const type_info_ptr declared = declared_value_of(receiver).type) { return object_class(declared); }
			}
			const type_info_ptr t = proof_chain_type(receiver);
			return class_type(t) ? engine_access::get_class_registry(*eng).find_script_class(std::string(t->type_name)).get() : nullptr;
		}
		void note_method_argument_conversions(const class_definition* cls, uint64_t name_id, const call_expr* call) {
			if (proof_mode || call->arguments.empty()) { return; }
			for_each_overload(cls, name_id, [&](const class_definition* level, const std::shared_ptr<function_decl>& decl) {
				note_argument_conversions({ decl }, call->arguments, /*possible*/ !cls || !cls->derives_from(level));
			});
			for (size_t i = 0; i < call->arguments.size(); ++i) {   // a T& that takes enclosing state is refused where the receiver's class is found
				if (roots_of(call->arguments[i].get()).empty()) { continue; }
				std::vector<parallel_admission::captured_method_call::callee> callees;
				bool object = true;
				for_each_registered_class([&](const class_definition* c) { object = object && !((!cls || related(c, cls)) && host_method_owner(c, name_id)); });
				for_each_overload(cls, name_id, [&](const class_definition* level, const std::shared_ptr<function_decl>& decl) {
					if (!arity_accepts(decl->parameters, call->arguments.size())) { return; }
					object = object && binds_object(decl->parameters, i);
					if (binds_argument(decl->parameters, i) && decl->parameters[i].is_const) { callees.push_back({ level, decl }); }
				});
				if (object && !callees.empty()) { object_arguments.push_back(call->arguments[i].get()); }
				note_reference_argument(call->arguments[i], i, callees);
			}
		}
		// A construction's arguments convert into the parameters of the constructors its argument count reaches
		void note_constructor_argument_conversions(uint64_t name_id, const std::vector<expression_ptr>& args) {
			if (proof_mode || args.empty()) { return; }
			const std::shared_ptr<class_definition> cls = constructor_class(name_id);
			if (!cls || !cls->is_script_class()) { return; }
			note_argument_conversions(std::static_pointer_cast<script_class_definition>(cls)->get_constructor_asts(), args);
			note_constructor_reference_arguments(cls, args);
		}
		// A plain store into a local: the slot's declared type converts, and a slot that may hold an instance runs its
		// class's operator= for anything but that class
		bool local_store_may_run_code(const local_info& l, const expression_ptr& value) {
			if (l.primitive) { return maybe_object(value); }
			if (value && value->get_type() == node_type::literal_expr && static_cast<const literal_expr*>(value.get())->value.is_null()) { return false; }
			if (class_type(l.type)) { return static_class(value) != std::string_view(l.type->type_name); }
			return true;
		}
		// A store (compound: a read, the operator, then the store) into a target
		bool store_may_run_code(const expression_ptr& target, const expression_ptr& value, bool compound) {
			if (!target) { return false; }
			if (compound && (maybe_object(target) || maybe_object(value))) { return true; }
			switch (target->get_type()) {
			case node_type::identifier_expr: {
				auto* n = static_cast<const identifier_expr*>(target.get());
				if (is_element_symbol(n)) { return !compound && local_store_may_run_code(typed_local(root_type), value); }
				if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id)) { return l->assumed || (!compound && local_store_may_run_code(*l, value)); }
				return false;   // enclosing state: the walk rejects the store
			}
			case node_type::member_expr:
				return member_store_may_run_code(static_cast<member_expr*>(target.get()), value, compound);
			case node_type::binary_expr: {
				auto* b = static_cast<const binary_expr*>(target.get());
				if (b->op.type != token_type::left_bracket || !builtin_container(proof_chain_type(b->left.get()))) { return true; }
				return maybe_object(b->right) || maybe_object(value);
			}
			default:
				return true;
			}
		}

		// What holds the place a member or a subscript names; null for any other expression
		static const expression* chain_owner(const expression* e) {
			if (e && e->get_type() == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) { return static_cast<const member_expr*>(e)->object.get(); }
			if (e && e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket) { return static_cast<const binary_expr*>(e)->left.get(); }
			return nullptr;
		}
		// The identifier a member/subscript chain roots at (null: a call result, this, a literal)
		static identifier_expr* chain_root_identifier(const expression* e) {
			while (e) {
				if (e->get_type() == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) {
					e = static_cast<const member_expr*>(e)->object.get();
				} else if (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket) {
					e = static_cast<const binary_expr*>(e)->left.get();
				} else {
					break;
				}
			}
			return e && e->get_type() == node_type::identifier_expr ? static_cast<identifier_expr*>(const_cast<expression*>(e)) : nullptr;
		}
		// A member/subscript chain rooted at program state (a name neither a local nor the walked method's field)
		bool global_rooted(const expression* e) const {
			const identifier_expr* root = chain_root_identifier(e);
			return root && (root->binding.global_qualified || (!is_local(root) && !self_field(root)));
		}
		// A storage kind whose value is its own (no handle): a store into it lands in the holder's value tree
		static bool by_value_kind(const type_info_ptr& t) {
			if (!t) { return false; }
			switch (t->base_type) {
			case script_value_type::jai_int_type: case script_value_type::jai_float_type:
			case script_value_type::jai_bool_type: case script_value_type::jai_char_type:
			case script_value_type::jai_string_type:
			case script_value_type::jai_array_type: case script_value_type::jai_map_type:
				return true;
			case script_value_type::jai_object_type:
				return !t->type_name.empty();
			default:
				return false;
			}
		}
		// Every step of a member/subscript chain from its root down to e (e itself when self) is statically by value: a write
		// there lands in the root's own value tree, never behind a handle
		bool chain_by_value(const expression* e, bool self) {
			if (self && !by_value_kind(proof_chain_type(e))) { return false; }
			while (const expression* owner = chain_owner(e)) {
				if (!by_value_kind(proof_chain_type(owner))) { return false; }
				e = owner;
			}
			return e && e->get_type() == node_type::identifier_expr;
		}
		// Local proof: a write at `target` (replace: a store that replaces a bare local's slot; otherwise the write lands in
		// the target's value tree - a member/subscript store, a mutating builtin's receiver, a writing reference argument)
		// Parameter proof: a reference of the walked function may name a part of the caller's argument (f(a, a.hp)) or what the argument is
		// a part of (f(g.trees[0], g)), so a write through one escapes the parameter where the object written can be a part of it, by
		// their types, or what is written can hold it. A write that passes a handle, or a place of no declared type, may be anywhere
		bool param_ref_aliases = false;
		bool types_meet(const type_info_ptr& a, const type_info_ptr& b) {
			if (a.get() == b.get()) { return true; }
			if (class_type(a) && class_type(b)) {
				if (a->type_name == b->type_name) { return true; }
				auto ca = engine_access::get_class_registry(*eng).find_script_class(std::string(a->type_name));
				auto cb = engine_access::get_class_registry(*eng).find_script_class(std::string(b->type_name));
				return !ca || !cb || ca->derives_from(cb.get()) || cb->derives_from(ca.get());
			}
			return a->canonical_name() == b->canonical_name();
		}
		bool type_may_hold(const type_info_ptr& tree, const type_info_ptr& t, std::vector<const class_definition*>& seen) {
			if (!t || !tree || t->base_type == script_value_type::jai_any_type) { return true; }
			if (types_meet(tree, t)) { return true; }
			switch (tree->base_type) {
			case script_value_type::jai_array_type: return type_may_hold(tree->element_type(), t, seen);
			case script_value_type::jai_map_type: return type_may_hold(tree->key_type(), t, seen) || type_may_hold(tree->value_type(), t, seen);
			case script_value_type::jai_object_type: {
				if (tree->type_name.empty()) { return true; }
				auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(tree->type_name));
				if (!cls) { return true; }
				auto fields_hold = [&](const class_definition* c) {
					if (std::find(seen.begin(), seen.end(), c) != seen.end()) { return false; }
					seen.push_back(c);
					return c->any_field_type([&](const type_info_ptr& field) { return type_may_hold(field, t, seen); });
				};
				const auto family = cls->class_family();   // a by-value slot may hold a subclass
				return std::any_of(family.begin(), family.end(), fields_hold);
			}
			case script_value_type::jai_any_type:
				return true;
			default:
				return false;   // a primitive meets only itself; a handle's pointee is shared by the copy too
			}
		}
		void check_param_write(const expression* target, bool replace) {
			identifier_expr* root = chain_root_identifier(target);
			if (!root || is_element_symbol(root)) { return; }
			const local_info* l = root->binding.global_qualified ? nullptr : local(root->symbol_id);
			if (!l) { return; }   // enclosing state: the walk rejects the write itself
			if (!l->primitive && !chain_by_value(target, !replace)) { root_escaped = true; return; }
			if (!l->reference || fn_depth != 1 || !param_ref_aliases) { return; }   // a callee's reference parameter defers to its call sites
			const type_info_ptr written = referent_type(proof_chain_type(target));
			const expression* const owner = chain_owner(target);
			std::vector<const class_definition*> in_written, in_root;
			if (type_may_hold(written, root_type, in_written) || type_may_hold(root_type, owner ? proof_chain_type(owner) : written, in_root)) { root_escaped = true; }
		}
		// deep: a writing reference argument, whose callee may write anything its referent reaches
		void check_local_write(const expression* target, bool replace, bool deep = false) {
			if (!proof_mode) { return; }
			if (!local_mode) { check_param_write(target, replace); return; }
			identifier_expr* root = chain_root_identifier(target);
			if (!root) { root_escaped = true; return; }
			const bool bare = target == root;
			if (is_element_symbol(root)) {
				if (bare) { root_escaped = true; }   // the declaration's own slot: a store may assign into the referent
				return;   // through it: the root rules (element_mutated, escapes)
			}
			const local_info* l = root->binding.global_qualified ? nullptr : local(root->symbol_id);
			if (value_roots && fn_depth == 0 && (!l || l->reference || (!l->primitive && root->symbol_id != source_root && !(bare && replace) &&
			                                                          !chain_by_value(target, !replace)))) {
				if (!write_misses_source(target, replace, deep)) { root_escaped = true; }
				return;
			}
			if (!l) { return; }   // enclosing state: the walk rejects the write itself
			if (l->reference) {
				if (fn_depth > 0 && l->param) { return; }   // a callee's reference parameter: its call sites judge what they pass
				root_escaped = true;
				return;
			}
			if (l->primitive) { return; }   // a primitive or string slot holds no shared tree
			if (fn_depth == 0 && root->symbol_id == source_root) { root_escaped = true; return; }
			if (bare && replace) { return; }
			if (!chain_by_value(target, !replace)) { root_escaped = true; }   // a replaced place may hold a handle, an in-place one may not
		}

		// Value roots, a write of the loop body itself: the node it modifies (a stored member's or element's owner, a mutating builtin's
		// receiver, a reference's referent) has a declared type that cannot be the iterated map's, nor, through a reference, its
		// value type's; a variable whose own slot is replaced is never the map's node (the loop holds the map) unless it is the map's root. A
		// writing reference argument (deep) may reach anything below its referent: only a scalar or a string's is known
		bool write_misses_source(const expression* target, bool replace, bool deep) {
			const identifier_expr* root = chain_root_identifier(target);
			if (!root || is_element_symbol(root) || !source_type || !source_element) { return false; }
			const local_info* l = root->binding.global_qualified ? nullptr : local(root->symbol_id);
			if ((l && root->symbol_id == source_root) || (!l && root->symbol_id == source_global)) { return false; }
			if (deep) { return primitive_or_string(proof_chain_type(target, true)); }
			if (target == root) {
				if (l && l->reference) {
					const type_info_ptr referent = l->referent ? l->referent : referent_type(l->type);
					return declared_type(referent) && !types_meet(referent, source_type) && !types_meet(referent, source_element);
				}
				if (replace) { return true; }
				const type_info_ptr t = proof_chain_type(target, true);
				return t && !types_meet(t, source_type);
			}
			const expression* const owner = replace ? chain_owner(target) : target;
			if (!owner) { return false; }
			const type_info_ptr t = proof_chain_type(owner, true);
			return t && !types_meet(t, source_type);
		}

		// Captured-read touch collection (the CHEAP half of the two-layer design: the
		// walk only records which enclosing names the body touches and whether every
		// touch is a subscript read; enforcement of no-writes is the write wall plus
		// the statically-free rejections below). subscript_root keeps the name eligible
		// for the borrow (raw-read) tier; any other read demotes it to snapshot.
		// A class's static field named through its class (C::s, Box<int>::s, a base's static through a derived class): program state
		// the body reads as it reads a global, captured under the name "C::s" that the chain walks root at. A const static of a
		// primitive is a pinned constant instead (adm.const_static_reads)
		std::unordered_map<const expression*, identifier_expr*> static_root_index;
		std::unordered_map<identifier_expr*, std::pair<uint64_t, uint64_t>> static_root_fields;
		// Whether a path's member is what a namespace of the script declares there; the judgment ends when one comes to
		bool declared_in_namespace(uint64_t space_id, uint64_t member_id) {
			if (namespace_declares(*eng, space_id, member_id)) { return true; }
			auto& paths = adm.undeclared_paths;
			if (std::none_of(paths.begin(), paths.end(), [&](const auto& p) { return p.class_name_id == space_id && p.name_id == member_id; })) { paths.push_back({ space_id, member_id }); }
			return false;
		}
		// The owner a class's code names its own static under, C, which a worker finds by the class
		uint64_t bare_static_space(const class_definition* cls, uint64_t name_id) {
			return declared_in_namespace(cls->interned_name_id(), name_id) ? sym->intern(std::string(k_bare_static) + cls->get_name()) : cls->interned_name_id();
		}
		// The class or namespace a static member's chain names (C, ns::C, ns): empty for any other object
		static std::string static_owner_path(const expression* e) {
			if (e->get_type() == node_type::identifier_expr) { return std::string(static_cast<const identifier_expr*>(e)->name); }
			if (e->get_type() != node_type::member_expr || !static_cast<const member_expr*>(e)->is_static) { return {}; }
			const auto* m = static_cast<const member_expr*>(e);
			const std::string head = m->object ? static_owner_path(m->object.get()) : std::string();
			return head.empty() ? head : head + "::" + std::string(m->member);
		}
		// The class a static read names, as a worker's read keys its pins (the identifier's id, else the interned ns::C); UINT64_MAX: none
		uint64_t constant_owner(const member_expr* m) {
			if (!m->is_static || !m->object) { return UINT64_MAX; }
			if (m->object->get_type() == node_type::identifier_expr) {
				const auto* root = static_cast<const identifier_expr*>(m->object.get());
				return root->symbol_id != UINT64_MAX && !is_local(root) ? root->symbol_id : UINT64_MAX;
			}
			const std::string path = static_owner_path(m->object.get());
			return path.empty() ? UINT64_MAX : sym->intern(path);
		}
		// The symbol of a namespace member's path, by which a worker's read finds its pin: an identifier's own id where one names it
		uint64_t pinned_space(member_expr* m, const std::string& space) {
			const uint64_t space_id = sym->intern(space);
			if (m->object->get_type() != node_type::identifier_expr) { return space_id; }
			auto* named = static_cast<identifier_expr*>(m->object.get());
			if (named->symbol_id == UINT64_MAX) { named->symbol_id = space_id; }
			return named->symbol_id;
		}
		// An enum's value is a constant, in either spelling: E::v and E.v read it through the enum's table, provisioned per worker
		// as a captured read; a namespace's ns::E::v is pinned at the barrier as its value, and the table ns::E.v reads as ns::E
		bool enum_value_read(member_expr* m) {
			if (!m->object) { return false; }
			if (m->object->get_type() == node_type::identifier_expr) {
				auto* root = static_cast<identifier_expr*>(m->object.get());
				if (root->symbol_id == UINT64_MAX || is_local(root) || !engine_access::is_enum_name(*eng, root->symbol_id)) { return false; }
				if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
				if (m->is_static && declared_in_namespace(root->symbol_id, m->member_id)) { return false; }
				(void)sym->get_class_var_id_with_view(root->symbol_id);   // the static read asks for a class of the name first
				m->getter_id = sym->get_getter_id_with_view(m->member_id).first;   // a dot's read probes the accessor ids first
				(void)sym->get_setter_id_with_view(m->member_id);
				touch_capture(root, false);
				return true;
			}
			if (m->object->get_type() != node_type::member_expr || !static_cast<const member_expr*>(m->object.get())->is_static) { return false; }
			auto* owner = static_cast<member_expr*>(m->object.get());
			const std::string path = static_owner_path(owner);
			if (path.empty() || !detail::namespace_enum_cell(*eng, path, *sym)) { return false; }
			if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
			if (m->is_static) {
				adm.static_calls.push_back({ sym->intern(path), m->member_id });
				return true;
			}
			const std::string space = owner->object ? static_owner_path(owner->object.get()) : std::string();
			if (space.empty()) { return false; }
			const uint64_t space_id = pinned_space(owner, space);
			if (owner->member_id == UINT64_MAX) { owner->member_id = sym->intern(owner->member); }
			m->getter_id = sym->get_getter_id_with_view(m->member_id).first;
			(void)sym->get_setter_id_with_view(m->member_id);
			adm.static_calls.push_back({ space_id, owner->member_id });
			return true;
		}
		// A member that is a value and no storage, pinned per worker at the barrier: an enum's value, a class constant (C::K, ns::C::K, a
		// const static of a primitive value) or a namespace's scalar (math::pi, jai::permissions::network)
		bool pinned_value_read(member_expr* m) {
			if (enum_value_read(m)) { return true; }
			if (const uint64_t owner = constant_owner(m); owner != UINT64_MAX) {
				if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
				if (declared_in_namespace(owner, m->member_id)) { return false; }
				if (class_constant(owner, m->member_id)) {
					(void)sym->get_class_var_id_with_view(owner);
					bool seen = false;
					for (const auto& r : adm.const_static_reads) { seen = seen || (r.class_name_id == owner && r.name_id == m->member_id); }
					if (!seen) { adm.const_static_reads.push_back({ owner, m->member_id }); }
					return true;
				}
			}
			if (m->is_static && !proof_mode && m->object && !(m->object->get_type() == node_type::identifier_expr && is_local(static_cast<identifier_expr*>(m->object.get())))) {
				const std::string space = static_namespace_path(m->object.get());
				const script_value* entry = space.empty() ? nullptr : namespace_value_entry(*eng, space, m->member);
				if (entry && pinned_namespace_scalar(*entry)) {
					const uint64_t space_id = pinned_space(m, space);
					if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
					adm.static_calls.push_back({ space_id, m->member_id });
					return true;
				}
			}
			return false;
		}
		bool binds_pinned_value(const expression_ptr& e) {
			bool result = false;
			for_each_bound_arm(e, [&](const expression_ptr& arm) {
				result = (arm->get_type() == node_type::member_expr && pinned_value_read(static_cast<member_expr*>(arm.get()))) || result;
			});
			return result;
		}
		identifier_expr* static_field_root(const expression* e) {
			if (proof_mode || !e || e->get_type() != node_type::member_expr) { return nullptr; }
			auto* m = const_cast<member_expr*>(static_cast<const member_expr*>(e));
			if (!m->is_static || !m->object) { return nullptr; }
			if (auto found = static_root_index.find(m); found != static_root_index.end()) { return found->second; }
			if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
			if (m->object->get_type() == node_type::identifier_expr) {
				auto* owner = static_cast<identifier_expr*>(m->object.get());
				if (owner->symbol_id == UINT64_MAX || is_local(owner) || (engine_access::is_enum_name(*eng, owner->symbol_id) && !namespace_declares(*eng, owner->symbol_id, m->member_id))) { return nullptr; }
			}
			const std::string owner = static_owner_path(m->object.get());
			if (owner.empty()) { return nullptr; }
			const uint64_t owner_id = sym->intern(owner);
			if (!static_field_cell(*eng, owner_id, m->member_id) || class_constant(owner_id, m->member_id)) { return nullptr; }
			(void)declared_in_namespace(owner_id, m->member_id);
			(void)sym->get_class_var_id_with_view(owner_id);   // the static read asks for a class of the name first
			const uint64_t qualified_id = sym->intern(owner + "::" + std::string(m->member));
			auto root = std::make_shared<identifier_expr>(m->location, sym->get_string(qualified_id), qualified_id);
			adm.static_roots.push_back(root);
			static_root_index.emplace(m, root.get());
			static_root_fields.emplace(root.get(), std::make_pair(owner_id, m->member_id));
			return root.get();
		}

		// A bare name in a walked method that is a static of its class chain (`made` for C::made) captures as C::made does; any other
		// name is itself
		identifier_expr* captured_root(identifier_expr* n) {
			if (!method_class || proof_mode || n->binding.global_qualified || n->symbol_id == UINT64_MAX) { return n; }
			if (auto found = static_root_index.find(n); found != static_root_index.end()) { return found->second; }
			auto* cls = const_cast<class_definition*>(method_class);
			class_definition* owner = detail::bare_static_owner(cls, cls, n->symbol_id);
			if (!owner || !cls->static_method_in_chain(n->symbol_id).is_null()) { return n; }
			const uint64_t owner_id = bare_static_space(owner, n->symbol_id);
			const uint64_t qualified_id = sym->intern(std::string(sym->get_string(owner_id)) + "::" + std::string(n->name));
			auto root = std::make_shared<identifier_expr>(n->location, sym->get_string(qualified_id), qualified_id);
			adm.static_roots.push_back(root);
			static_root_index.emplace(n, root.get());
			static_root_fields.emplace(root.get(), std::make_pair(owner_id, n->symbol_id));
			return root.get();
		}

		parallel_admission::capture_entry& capture_of(identifier_expr* n) { return adm.captures[capture_index[capture_key(captured_root(n)->symbol_id)]]; }
		void touch_capture(identifier_expr* n, bool subscript_root, const expression* index = nullptr) {
			n = captured_root(n);
			auto [it, inserted] = capture_index.try_emplace(capture_key(n->symbol_id), adm.captures.size());
			if (inserted) {
				adm.captures.push_back({ n->symbol_id, n->name, subscript_root, in_body });   // name view = symbolizer storage (permanent)
				if (auto twin = capture_index.find(capture_key(n->symbol_id) ^ parallel_admission::k_in_body); twin != capture_index.end()) {
					adm.captures.back().twin = twin->second;
					adm.captures[twin->second].twin = adm.captures.size() - 1;
				}
				if (auto field = static_root_fields.find(n); field != static_root_fields.end()) {
					adm.captures.back().static_class_id = field->second.first;
					adm.captures.back().static_member_id = field->second.second;
				}
			} else if (!subscript_root) {
				adm.captures[it->second].borrow_eligible = false;
			}
			auto& entry = capture_of(n);
			if (!n->binding.global_qualified) { entry.unqualified_use = true; } else if (!entry.qualified_use) { entry.qualified_use = n; }
			if (const auto& scope = n->binding.global_qualified ? nullptr : name_scope; !in_body && std::find(entry.scopes.begin(), entry.scopes.end(), scope) == entry.scopes.end()) {
				entry.scopes.push_back(scope);
			}
			const size_t slot = loop_variable_position(index);
			if (inserted) {
				entry.own_slot = slot;
				entry.touched = n;
			} else if (entry.own_slot != SIZE_MAX && entry.own_slot != slot) {
				entry.own_slot = SIZE_MAX;
				entry.touched = n;
			}
			capture_touches.push_back({ capture_key(n->symbol_id), slot, n });
		}
		// A use of the captured value itself: a captured handle refuses it (a worker reads its own copy of the object)
		void note_bare_capture(identifier_expr* n) {
			auto& entry = capture_of(n);
			if (!entry.bare_use) { entry.bare_use = n; }
		}
		// A method on a chain rooted at a captured name: pinned like an element's, judged at the barrier against the value
		void note_captured_receivers(const member_expr* m, size_t given = 0) {
			for (const dispatch_root& r : roots_of(m->object.get())) { note_captured_receiver(r, m, given); }
		}
		void note_captured_method_call(const member_expr* m, const call_expr* call) {
			note_captured_receivers(m, call->arguments.size());
			collect_element_method(m->member_id, m->member, m, call, m->object.get());
		}

		// Every touch of a captured name, with the loop variable that indexes it (SIZE_MAX: not indexed by one): an index-written
		// name may be touched as out[i] alone
		struct capture_touch { uint64_t key; size_t index_param; const ast_node* site; };
		std::vector<capture_touch> capture_touches;
		std::vector<uint64_t> written_loop_variables;

		// The position of the body-level loop variable an index expression names, SIZE_MAX for anything else
		size_t loop_variable_position(const expression* index) const {
			if (!index || index->get_type() != node_type::identifier_expr || !inplace_root || fn_depth != 1 || method_class) { return SIZE_MAX; }   // the body itself, not a callee or a method
			if (!is_element_symbol(static_cast<const identifier_expr*>(index))) { return SIZE_MAX; }   // a nested block's local of the name is its own
			const uint64_t id = static_cast<const identifier_expr*>(index)->symbol_id;
			if (id == element_symbol) { return 0; }
			for (size_t k = 0; k < element_symbols.size(); ++k) { if (element_symbols[k] == id) { return k + 1; } }
			return SIZE_MAX;
		}

		void note_loop_variable_write(const identifier_expr* n) {
			written_loop_variables.push_back(n->symbol_id);
			if (n->symbol_id == element_symbol && !adm.loop_variable_write) { adm.loop_variable_write = n; }
		}
		// A region reads a by-value element where it lies while the body gives its copy no reason to exist (element_reach_all,
		// element_mutated), so a chain from one is held to the root's rule a proof holds its parameter to, typed by the element's
		// declaration. The by-value element a member/subscript chain roots at, null for any other expression
		const local_info* value_element_root(const expression* e) const {
			if (proof_mode) { return nullptr; }
			const identifier_expr* root = chain_root_identifier(e);
			const local_info* l = root && is_element_symbol(root) ? local(root->symbol_id) : nullptr;
			return l && !l->reference ? l : nullptr;
		}
		const expression* chain_interior = nullptr;   // a subscript's base or a method's receiver: the step above it judges the chain
		void note_value_element_read(const expression* e) {
			if (e == chain_interior || !value_element_root(e)) { return; }
			adm.class_typed = true;
			element_declared_types = true;
			if (!root_chain_reads_value(e)) { adm.element_mutated = true; }
			element_declared_types = false;
		}
		// A method on a chain from an element: a by-value one takes the root's rule; the name judges a by-reference element's,
		// whose writes are its own (a proof's root is judged where its walk reads the receiver)
		bool element_receiver_reads(const member_expr* m) {
			if (!value_element_root(m->object.get())) { return parallel_readonly_method(m->member); }
			adm.class_typed = true;
			element_declared_types = true;
			const bool reads = root_receiver_reads(m);
			element_declared_types = false;
			return reads;
		}
		bool walk_chain_interior(const expression_ptr& e) {
			const expression* outer = chain_interior;
			chain_interior = e.get();
			const bool ok = walk_expr(e);
			chain_interior = outer;
			return ok;
		}
		// A part of a by-value element given to a method or a constructor, which may bind it to a reference it writes (a non-const
		// T& parameter, a C++ method's write-back): the receiver's class is the barrier's, so any class's method of the name
		// counts. A script function's parameter is judged where it is called; an operator takes a primitive or a string operand
		// by value, and any other part is no plain read (note_value_element_read)
		bool value_element_argument(const expression_ptr& arg) const {
			bool result = false;
			for_each_bound_arm(arg, [&](const expression_ptr& arm) { result = result || (arm && value_element_root(arm.get())); });
			return result;
		}
		static uint64_t host_written_arguments(const script_value& method) {
			if (!method.is_function()) { return 0; }
			if (const auto* writes = method.as_function().target<host_writeback_function>()) { return writes->mask; }
			uint64_t written = 0;
			if (const auto* dispatch = method.as_function().target<class_definition::cpp_method_dispatch>()) {
				for (size_t i = 0; i < 64; ++i) {
					if (dispatch->argument_binding(i, SIZE_MAX) & 4) { written |= uint64_t(1) << i; }
				}
			}
			return written;
		}
		static bool binds_argument(const std::vector<parameter>& params, size_t index) { return index < params.size() && params[index].is_reference; }
		static bool writes_argument(const std::vector<parameter>& params, size_t index) { return binds_argument(params, index) && !params[index].is_const; }
		// a class's T& or const T&: given a handle, it names the handle's object
		static bool binds_object(const std::vector<parameter>& params, size_t index) { return binds_argument(params, index) && class_type(referent_type(params[index].type)); }
		std::vector<const expression*> object_arguments;   // every method or constructor the call can reach binds it so: a captured handle there is no use of the handle
		// by_body: a T& a script's method only reads through does not count, where the body calls no static of its class bare
		bool method_writes_argument(uint64_t name_id, size_t index, bool by_body = false) {
			bool result = false;
			for_each_overload(nullptr, name_id, [&](const class_definition* level, const std::shared_ptr<function_decl>& decl) {
				result = result || (writes_argument(decl->parameters, index) && !(by_body && level->static_method_values().empty() &&
				                    ref_parameter_takes_temporary(*eng, decl->parameters, decl->body.get(), index, true)));
			});
			return result || host_method_writes_argument(name_id, index);
		}
		bool host_method_writes_argument(uint64_t name_id, size_t index) {
			bool result = false;
			for_each_registered_class([&](const class_definition* cls) {
				const class_definition* owner = result ? nullptr : host_method_owner(cls, name_id);
				if (!owner) { return; }
				result = index < 64 && ((host_written_arguments(owner->get_method(name_id, false)) >> index) & 1);
			});
			return result;
		}
		bool constructor_writes_argument(const std::shared_ptr<class_definition>& cls, size_t index) {
			if (!cls || !cls->is_script_class()) { return true; }
			for (const auto& decl : std::static_pointer_cast<script_class_definition>(cls)->get_constructor_asts()) {
				if (decl && writes_argument(decl->parameters, index)) { return true; }
			}
			return false;
		}
		template <typename Writes>
		void note_value_element_arguments(const std::vector<expression_ptr>& args, Writes&& writes) {
			for (size_t i = 0; i < args.size(); ++i) {
				if (!value_element_argument(args[i])) { continue; }
				adm.class_typed = true;
				if (writes(i)) { adm.element_mutated = true; }
			}
		}

		// A loop variable handed to a reference parameter that writes it is written, and so is the element a part of which is
		void note_loop_variable_reference_argument(const expression_ptr& arg) {
			for_each_bound_arm(arg, [&](const expression_ptr& arm) {
				if (loop_variable_position(arm.get()) != SIZE_MAX) { note_loop_variable_write(static_cast<const identifier_expr*>(arm.get())); }
				if (chain_root_is_element(arm)) { adm.element_mutated = true; }
			});
			note_written_through(arg.get(), member_expr::k_part_written);
		}

		// A C++ callee's T& stores into its argument (writes: bit i, argument i): enclosing state refuses it
		bool admit_host_writes(uint64_t writes, const std::vector<expression_ptr>& arguments) {
			for (size_t i = 0; i < arguments.size() && i < 64; ++i) {
				if (!((writes >> i) & 1)) { continue; }
				note_loop_variable_reference_argument(arguments[i]);
				if (identifier_expr* root = captured_place(arguments[i])) {
					return fail(root, "argument passes enclosing state '" + std::string(root->name) + "' by reference (captured reads are read-only)");
				}
			}
			return true;
		}
		static std::vector<expression*> places(const std::vector<expression_ptr>& arguments) {
			std::vector<expression*> result;
			for (const auto& a : arguments) { result.push_back(a.get()); }
			return result;
		}
		// The arguments are typed only where the overloads of their count may differ in what they write
		uint64_t host_writes(const std::vector<engine_access::host_written_overload>& overloads, const std::vector<expression*>& arguments) {
			std::vector<script_value_type> kinds(arguments.size(), script_value_type::jai_null_type);
			const uint64_t any = engine_access::host_written_arguments(*eng, overloads, kinds);
			if (!any || overloads.size() < 2) { return any; }
			for (size_t i = 0; i < arguments.size(); ++i) {
				const type_info_ptr held = storage_type(arguments[i]);
				if (held && (primitive_or_string(held) || builtin_container(held) || class_type(held) || is_math_type(held->base_type))) { kinds[i] = held->base_type; }
			}
			return engine_access::host_written_arguments(*eng, overloads, kinds);
		}
		// A host function's, or a host class's constructors'
		uint64_t host_function_writes(const std::string& name, const std::vector<expression*>& arguments) {
			std::vector<engine::host_overload_signature> signatures;
			const uint64_t mask = engine_access::host_function_writeback(*eng, name);
			if (!eng->host_function_signatures(name, signatures)) { return mask; }
			std::vector<engine_access::host_written_overload> overloads;
			for (const auto& s : signatures) {
				if (s.arity == arguments.size() || s.arity == SIZE_MAX) { overloads.push_back({ &s.param_types, mask }); }
			}
			return host_writes(overloads, arguments);
		}
		// A bound method's or member operator's, of the class `of` and those related to it, or of any class where the walk has none
		uint64_t host_member_writes(const class_definition* of, uint64_t name_id, const std::vector<expression*>& arguments) {
			uint64_t result = 0;
			for_each_registered_class([&](const class_definition* cls) {
				const class_definition* const owner = !of || related(cls, of) ? host_method_owner(cls, name_id) : nullptr;
				if (!owner) { return; }
				const auto named = owner->cpp_method_overload_table().find(name_id);
				if (named == owner->cpp_method_overload_table().end()) {
					result |= host_written_arguments(owner->get_method(name_id, false));
					return;
				}
				const auto taking = named->second.find(arguments.size());
				if (taking == named->second.end()) { return; }
				std::vector<engine_access::host_written_overload> overloads;
				for (const auto& o : taking->second) {
					const auto* const writes = o.func.target<host_writeback_function>();
					overloads.push_back({ &o.param_types, writes ? writes->mask : 0 });
				}
				result |= host_writes(overloads, arguments);
			});
			return result;
		}
		// A bound operator's, of its operand (bit 0): a registered one's or a member's
		uint64_t host_operator_writes(const type_info_ptr& on, std::string_view name, const std::vector<expression*>& operands) {
			const uint64_t registered = host_function_writes(std::string(name), operands) >> 1;
			const auto id = sym->find(name);
			if (!id || (on && !class_type(on))) { return registered; }
			return registered | host_member_writes(on ? constructor_class(sym->intern(on->type_name)).get() : nullptr, *id, { operands[1] });
		}

		// After the walk: an index-written name is touched as out[i] alone, with one loop variable the body never writes
		bool check_index_writes() {
			for (const auto& w : adm.index_writes) {
				const uint64_t loop_id = w.index_param == 0 ? element_symbol : element_symbols[w.index_param - 1];
				if (std::find(written_loop_variables.begin(), written_loop_variables.end(), loop_id) != written_loop_variables.end()) {
					return fail(w.site, "body writes enclosing state '" + std::string(w.name) + "' at an index the body changes");
				}
				for (const auto& t : capture_touches) {   // what the code it calls touches: the barrier's (refuse_written_reads)
					if (t.key != (w.name_id | parallel_admission::k_in_body) || t.index_param == w.index_param) { continue; }
					const bool writes = std::any_of(adm.index_writes.begin(), adm.index_writes.end(), [&](const auto& other) { return written_name(other) == t.site; });
					return fail(nullptr, slot_touched_elsewhere(w, sym->get_string(loop_id), w.name, t.site, writes));
				}
			}
			return true;
		}

		// Set while walking a script-class method body at the barrier: bare names that are
		// the class's own fields root at the ELEMENT (chunk-exclusive — reads AND writes
		// admitted, exactly as the same access spelled inline in the loop body would be).
		const class_definition* method_class = nullptr;
		const class_definition* function_class = nullptr;   // the class a walked function's value was made in
		const class_definition* code_class() const { return in_body ? adm.body_class : method_class ? method_class : function_class; }
		const function_decl* walked_method = nullptr;   // the method of it admit_class_method walks: its this is of each class admitted for it

		bool self_field(uint64_t id) const {
			return method_class && method_class->find_field_declaring_class(id) != nullptr;
		}

		// arr.resize(n) and array::resize(arr, n) build the new elements with their class's T(): a construction no call in the body
		// spells, noted where the walk types the array; a chain from an untyped element is typed at the barrier, and any other
		// untyped array asks the chunk's sandbox, which binds no constructor for it
		void note_resize_construction(const expression* receiver, const ast_node* site) {
			if (note_resized_class(resize_receiver_type(receiver), site)) { return; }
			std::vector<uint64_t> members;
			const expression* at = receiver;
			for (; at->get_type() == node_type::member_expr; at = static_cast<const member_expr*>(at)->object.get()) {
				auto* link = const_cast<member_expr*>(static_cast<const member_expr*>(at));
				if (link->member_id == UINT64_MAX) { link->member_id = sym->intern(link->member); }
				members.insert(members.begin(), link->member_id);
			}
			if (at->get_type() == node_type::identifier_expr && is_element_symbol(static_cast<const identifier_expr*>(at)) &&
			    (!members.empty() || static_cast<const identifier_expr*>(at)->symbol_id == element_symbol)) {   // the range's element: its declared type
				adm.element_resize_chains.push_back({ site, std::move(members) });
			}
		}
		type_info_ptr resize_receiver_type(const expression* e) {
			if (e->get_type() == node_type::identifier_expr) {
				auto* n = static_cast<const identifier_expr*>(e);
				if (const local_info* l = n->binding.global_qualified ? nullptr : local(n->symbol_id)) { return l->reference ? l->referent : l->type; }
				if (self_field(n)) { return method_class->get_field_declared_type(n->symbol_id); }
			} else if (e->get_type() == node_type::member_expr) {
				auto* m = const_cast<member_expr*>(static_cast<const member_expr*>(e));
				if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
				return field_type_of(resize_receiver_type(m->object.get()), m->member_id);
			}
			return proof_chain_type(e);
		}
		// a member's declared type on a script class type, or null
		type_info_ptr field_type_of(const type_info_ptr& owner, uint64_t member_id) {
			if (!owner || owner->base_type != script_value_type::jai_object_type || owner->type_name.empty()) { return nullptr; }
			auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(owner->type_name));
			return cls && cls->find_field_declaring_class(member_id) ? cls->get_field_declared_type(member_id) : nullptr;
		}
		bool note_resized_class(const type_info_ptr& array_type, const ast_node* site) {
			if (!array_type || array_type->base_type != script_value_type::jai_array_type) { return false; }
			const type_info_ptr element = array_type->element_type();
			if (!element || element->base_type != script_value_type::jai_object_type || element->type_name.empty()) { return false; }
			const uint64_t name_id = sym->intern(element->type_name);
			if (constructor_class(name_id)) { adm.constructions.push_back({ name_id, element->type_name, 0, site }); }
			return true;
		}

		void collect_element_method(uint64_t method_id, std::string_view name, const ast_node* site, const call_expr* call, const expression* receiver, const class_definition* base = nullptr) {
			if (proof_mode) { return; }   // a proof pins nothing
			const declared_receiver of = receiver_of(receiver);
			const function_decl* const within = of.kind == parallel_admission::receiver_kind::own ? walked_method : nullptr;
			const class_definition* const written_in = code_class();
			adm.class_typed = true;
			if (of.kind != parallel_admission::receiver_kind::none) { note_method_argument_conversions(base ? base : of.cls, method_id, call); }
			const uint64_t name_id = base ? sym->intern(base->get_name() + "::" + std::string(name)) : method_id;
			uint64_t enclosing = 0;
			const ast_node* enclosing_site = nullptr;
			std::vector<std::pair<size_t, size_t>> loop_variables;
			for (size_t i = 0; i < call->arguments.size() && i < 64; ++i) {
				if (identifier_expr* root = captured_place(call->arguments[i])) {
					enclosing |= uint64_t(1) << i;
					if (!enclosing_site) { enclosing_site = root; }
				}
				for_each_bound_arm(call->arguments[i], [&](const expression_ptr& arm) {
					if (const size_t position = loop_variable_position(arm.get()); position != SIZE_MAX) { loop_variables.emplace_back(i, position); }
				});
			}
			const bool on_object = enclosing && of.kind != parallel_admission::receiver_kind::none;
			const uint64_t host_written = on_object ? enclosing & host_member_writes(base ? base : of.cls, method_id, places(call->arguments)) : 0;
			const ast_node* const host_written_site = host_written ? captured_place(call->arguments[static_cast<size_t>(std::countr_zero(host_written))]) : nullptr;
			for (auto& rec : adm.element_method_calls) {
				if (rec.name_id != name_id || rec.receiver != of.kind || rec.cls != of.cls || rec.within != within || rec.written_in != written_in) { continue; }
				if (!rec.enclosing_site) { rec.enclosing_site = enclosing_site; }
				rec.enclosing_arguments |= enclosing;
				if (!rec.host_written_site) { rec.host_written_site = host_written_site; }
				rec.host_written |= host_written;
				rec.loop_variable_arguments.insert(rec.loop_variable_arguments.end(), loop_variables.begin(), loop_variables.end());
				rec.fewest_arguments = std::min(rec.fewest_arguments, call->arguments.size());
				return;
			}
			adm.element_method_calls.push_back({ name_id, name, site, of.kind, of.cls, within, written_in, enclosing, enclosing_site, host_written, host_written_site, std::move(loop_variables), call->arguments.size(), base, method_id });
		}

		// In-place mode member access (read or store position): admitted iff the chain
		// roots at a LOCAL identifier - the owned element or a worker-private local.
		// Index expressions inside the chain walk under the normal rules. Every member
		// node's interned ids (member/getter/setter) warm HERE, single-threaded: worker
		// field access probes them against the frozen symbolizer.
		void note_reached_member(uint64_t id) {
			auto& v = adm.element_reached_members;
			if (std::find(v.begin(), v.end(), id) == v.end()) { v.push_back(id); }
		}
		// A method's bare name of a property its class's C++ base binds: the worker reaches it through its accessors, as this.name
		void note_bare_property(const identifier_expr* n) {
			if (const uint32_t slot = method_class->field_slot(n->symbol_id); slot != class_definition::k_no_field_slot && method_class->slot_is_cpp_property(slot)) { note_reached_member(n->symbol_id); }
		}
		// An element used as a VALUE (not the root of a member chain): its every field is reachable
		void note_element_whole(const identifier_expr* n, bool named = true) {
			adm.element_reach_all = true;
			adm.range_reach_all = adm.range_reach_all || n->symbol_id == element_symbol;
			adm.element_named = adm.element_named || named;
		}
		bool chain_root_is_element(const expression_ptr& e) const {
			const expression* cur = e.get();
			while (cur) {
				if (cur->get_type() == node_type::member_expr) { cur = static_cast<const member_expr*>(cur)->object.get(); continue; }
				if (cur->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(cur)->op.type == token_type::left_bracket) {
					cur = static_cast<const binary_expr*>(cur)->left.get(); continue;
				}
				break;
			}
			return cur && cur->get_type() == node_type::identifier_expr && is_element_symbol(static_cast<const identifier_expr*>(cur));
		}
		// A chain terminal read as a value (copied: every handle below it) or replaced (the old
		// subtree released): its whole subtree is reachable, not just the members named below it
		void note_reached_whole(uint64_t id) {
			auto& v = adm.element_reached_whole;
			if (std::find(v.begin(), v.end(), id) == v.end()) { v.push_back(id); }
		}
		bool walk_local_member_chain(const member_expr* m, const char* what, bool aliasing = false) {
			std::vector<const expression_ptr*> indexes;
			const expression* root_index = nullptr;   // the subscript on the root itself: out[i].x
			const expression* cur = m;
			const expression_ptr* base = nullptr;   // the chain's computed root: a call's result, a conditional, a literal
			identifier_expr* root = nullptr;
			bool rooted_at_self = false;
			while (cur) {
				if (cur->get_type() == node_type::identifier_expr) {
					root = const_cast<identifier_expr*>(static_cast<const identifier_expr*>(cur));
					break;
				}
				if (cur->get_type() == node_type::this_expr) {
					rooted_at_self = true;   // method-body chain on the element itself
					break;
				}
				if (identifier_expr* field = cur != m ? static_field_root(cur) : nullptr) {
					root = field;
					break;
				}
				if (cur->get_type() == node_type::member_expr) {
					auto* node = const_cast<member_expr*>(static_cast<const member_expr*>(cur));
					if (node->member_id == UINT64_MAX) { node->member_id = sym->intern(node->member); }
					note_reached_member(node->member_id);
					if (cur == m) { note_reached_whole(node->member_id); }
					node->getter_id = sym->get_getter_id_with_view(node->member_id).first;
					(void)sym->get_setter_id_with_view(node->member_id);
					base = &node->object;
					cur = node->object.get();
					continue;
				}
				if (cur->get_type() == node_type::binary_expr) {
					auto* b = static_cast<const binary_expr*>(cur);
					if (b->op.type != token_type::left_bracket) { break; }
					if (std::string_view(what) != "member access" && !own_subscript(b, what, aliasing)) { return false; }
					note_subscript(b);
					indexes.push_back(&b->right);
					root_index = b->left->get_type() == node_type::identifier_expr ? b->right.get() : nullptr;
					base = &b->left;
					cur = b->left.get();
					continue;
				}
				break;
			}
			if (rooted_at_self && !method_class) {
				return fail(m, "'this' is not allowed in a lambda a parallel body calls");
			}
			if (!root && !rooted_at_self) {
				// a chain on a computed value reads it as the body reads any expression; a store or a reference through a
				// conditional names the storage of the arm it picks, and anything else it names is the body's own temporary
				if (!base || !*base) { return fail(m, std::string(what) + " must root at a local variable in a parallel body"); }
				if (proof_mode) { root_escaped = true; }
				const expression_ptr& named = implicit_reference_operand(*base);
				const bool store = std::string_view(what) != "member access";
				if (store && named->get_type() == node_type::ternary_expr) {
					if (!walk_target(named, what, aliasing)) { return false; }
				} else if (store && !makes_temporary(named.get())) {
					if (!walk_handed_place(named, m, what, aliasing, " must root at a local variable in a parallel body")) { return false; }
				} else if (!walk_expr(*base)) {
					return false;
				}
				for (const expression_ptr* idx : indexes) {
					if (!walk_expr(*idx)) { return false; }
				}
				return true;
			}
			if (root && !is_local(root) && !self_field(root)) {
				// a captured object reads through its fields; the barrier proves what it holds and gives each worker its own view
				if (proof_mode || std::string_view(what) != "member access") {
					return fail(m, std::string(what) + " reaches captured state '" + std::string(root->name) + "' (captured reads are read-only)");
				}
				touch_capture(root, false, root_index);
				auto& entry = capture_of(root);
				if (!entry.member_use) { entry.member_use = m; }
			}
			if (proof_mode && root && !proof_chain_type(m)) { root_escaped = true; }   // an unknown receiver or a user accessor
			if (root) { note_const_ref_whole(root->symbol_id); }
			if (root && !is_local(root) && self_field(root)) { note_bare_property(root); }
			for (const expression_ptr* idx : indexes) {
				if (!walk_expr(*idx)) { return false; }
			}
			return true;
		}

		// The enclosing identifier at the root of a bare name or a [ ]-chain
		// (nullptr when the expression roots elsewhere or at a local)
		// Each place a reference argument can bind: the expression, or each storage arm of a conditional the parser bound. A part of a
		// conditional's value, (c ? a : b).f or a method's receiver, is a part of the arm it picks, bound or not
		template<typename Visit>
		static void for_each_bound_arm(const expression_ptr& a_expr, Visit&& a_visit, bool a_part = false) {
			const expression_ptr* base = &a_expr;
			while (*base && (*base)->get_type() != node_type::ternary_expr) {
				if ((*base)->get_type() == node_type::member_expr && !static_cast<const member_expr*>(base->get())->is_static) {
					base = &static_cast<const member_expr*>(base->get())->object;
				} else if ((*base)->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(base->get())->op.type == token_type::left_bracket) {
					base = &static_cast<const binary_expr*>(base->get())->left;
				} else {
					break;
				}
			}
			if (!*base || (*base)->get_type() != node_type::ternary_expr) {
				a_visit(a_expr);
				return;
			}
			const bool part = a_part || base != &a_expr;
			auto* conditional = static_cast<const ternary_expr*>(base->get());
			for (const expression_ptr* arm : {&conditional->then_expression, &conditional->else_expression}) {
				const expression_ptr& named = implicit_reference_operand(*arm);
				if (part || &named != arm || named->get_type() == node_type::ternary_expr) { for_each_bound_arm(named, a_visit, part); }
			}
		}

		identifier_expr* enclosing_root(const expression_ptr& e) const {
			identifier_expr* result = nullptr;
			for_each_bound_arm(e, [&](const expression_ptr& arm) {
				if (!result) { result = enclosing_storage_root(arm, false); }
			});
			return result;
		}

		// Where a reference parameter binds: a member of captured state is that state's storage too (setf(cfg.f) writes cfg)
		identifier_expr* enclosing_reference_root(const expression_ptr& e) const {
			identifier_expr* result = nullptr;
			for_each_bound_arm(e, [&](const expression_ptr& arm) {
				if (!result) { result = enclosing_storage_root(arm, !proof_mode); }
			});
			return result;
		}

		identifier_expr* enclosing_storage_root(const expression_ptr& e, bool through_members) const {
			const expression* cur = e.get();
			while (cur) {
				if (cur->get_type() == node_type::identifier_expr) {
					auto* ident = static_cast<identifier_expr*>(const_cast<expression*>(cur));
					// Self fields are element-rooted, never enclosing state
					return (!ident->binding.global_qualified && (is_local(ident->symbol_id) || self_field(ident->symbol_id))) ? nullptr : ident;
				}
				if (identifier_expr* field = const_cast<admission_builder*>(this)->static_field_root(cur)) { return field; }
				if (cur->get_type() == node_type::binary_expr &&
				    static_cast<const binary_expr*>(cur)->op.type == token_type::left_bracket) {
					cur = static_cast<const binary_expr*>(cur)->left.get();
					continue;
				}
				if (through_members && cur->get_type() == node_type::member_expr && !static_cast<const member_expr*>(cur)->is_static) {
					cur = static_cast<const member_expr*>(cur)->object.get();
					continue;
				}
				return nullptr;
			}
			return nullptr;
		}

		native_stack_mark stack;
		// What the walk has no stack left to see is refused, never admitted unseen
		bool too_deep(const ast_node* node) { return stack.low() && !fail(node, std::string(k_nesting_too_deep_listing)); }
		bool fail(const ast_node* node, std::string reason) {
			if (!failed) {
				failed = true;
				adm.admitted = false;
				adm.code = make_error_code(runtime_error_code::unsupported_operation);
				adm.message = std::string(prefix) + ": " + std::move(reason) + context;
				if (node) {
					adm.message += " at " + std::to_string(node->location.line) + ":" +
					               std::to_string(node->location.column);
				}
			}
			return false;
		}

		void collect_type(type_info_ptr t) {
			if (t.get() && collected_types.insert(t.get()).second) {
				adm.referenced_types.push_back(t.get());
			}
		}

		void declare(uint64_t id, local_info info = {}) { scopes.back()[id] = std::move(info); }
		// a ::name is the program's, never a local, an own field or the element
		bool is_local(const identifier_expr* n) const { return !n->binding.global_qualified && is_local(n->symbol_id); }
		bool self_field(const identifier_expr* n) const { return !n->binding.global_qualified && self_field(n->symbol_id); }
		bool is_element_symbol(const identifier_expr* n) const { return !n->binding.global_qualified && is_element_symbol(n->symbol_id); }
		// the root passed whole to a script callee's parameter of its own type, a const T& or a by-value one, which the callee's own proof
		// finds read-only: the callee reads it as the root's rules read it, so the pass observes nothing (a copy's rules, less the copy)
		bool forwards_root(const std::shared_ptr<script_defined_function>& callee, size_t i, const expression* arg) {
			if (!proof_mode || !forwarding || !arg || arg->get_type() != node_type::identifier_expr ||
			    !is_element_symbol(static_cast<const identifier_expr*>(arg)) || !root_type || i >= callee->parameters().size()) { return false; }
			const parameter& p = callee->parameters()[i];
			const type_info* t = p.is_reference ? referent_type(p.type).get() : p.type.get();
			if ((p.is_reference && !p.is_const) || !t || !t->equals(*root_type)) { return false; }
			return prove_readonly_parameter(*eng, callee, i, root_type, forwarding);
		}
		bool is_local(uint64_t id) const {
			for (const auto& s : scopes) {
				if (s.count(id)) { return true; }
			}
			return false;
		}
		const local_info* local(uint64_t id) const {
			for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
				auto found = it->find(id);
				if (found != it->end()) { return &found->second; }
			}
			return nullptr;
		}
		static local_info typed_local(const type_info_ptr& t) { return { t, primitive_or_string(t) }; }

		// A const T& parameter of a walked function: enclosing state passed to it is a captured read, and stays a subscript read
		// (the borrow tier) when the function only subscripts the parameter, directly or through further const T& parameters
		struct const_ref_use { const void* body = nullptr; size_t index = 0; bool whole = false; };
		std::vector<const_ref_use> const_ref_uses;
		// A parameter handed on to another const T& parameter is used whole when that one is; a captured name passed to one
		// stays a subscript read unless it is. Both settle once the walk is done (recursion reaches parameters mid-walk)
		std::vector<std::pair<size_t, size_t>> const_ref_forwards;   // (caller's use, callee's use)
		std::vector<std::pair<size_t, size_t>> const_ref_touches;    // (adm.captures slot, callee's use)
		size_t const_ref_use_index(const void* body, size_t index) const {
			for (size_t k = 0; k < const_ref_uses.size(); ++k) {
				if (const_ref_uses[k].body == body && const_ref_uses[k].index == index) { return k; }
			}
			return SIZE_MAX;
		}
		void finish_const_ref_touches() {
			for (bool changed = true; changed;) {
				changed = false;
				for (const auto& [caller, callee] : const_ref_forwards) {
					if (const_ref_uses[callee].whole && !const_ref_uses[caller].whole) { const_ref_uses[caller].whole = changed = true; }
				}
			}
			for (const auto& [capture, use] : const_ref_touches) {
				if (const_ref_uses[use].whole) { adm.captures[capture].borrow_eligible = false; }
			}
			finish_dispatch_touches();
		}
		std::vector<const expression*> forwarded_arguments;   // const T& arguments whose touch walk_call recorded

		// A reference parameter of a walked function: the operators, conversions and methods its uses run on what it names. A part of
		// a captured value passed to it takes them as its own, and so does a reference handed on to another such parameter (settled
		// once the walk is done, as recursion reaches parameters mid-walk); the barrier judges them against the captured classes
		struct dispatch_use { const void* body = nullptr; size_t index = 0; std::vector<parallel_admission::captured_method_call> calls; };
		std::vector<dispatch_use> dispatch_uses;
		std::vector<std::pair<size_t, size_t>> dispatch_forwards;    // (caller's use, callee's use)
		std::vector<std::pair<uint64_t, size_t>> dispatch_touches;   // (captured name id, callee's use)
		size_t dispatch_use_index(const void* body, size_t index) const {
			for (size_t k = 0; k < dispatch_uses.size(); ++k) {
				if (dispatch_uses[k].body == body && dispatch_uses[k].index == index) { return k; }
			}
			return SIZE_MAX;
		}
		void finish_dispatch_touches() {
			for (const auto& [capture, use] : dispatch_touches) {
				std::vector<size_t> reached{ use };   // in the parameters it is handed on to as well
				for (size_t k = 0; k < reached.size(); ++k) {
					for (const auto& [caller, callee] : dispatch_forwards) {
						if (caller == reached[k] && std::find(reached.begin(), reached.end(), callee) == reached.end()) { reached.push_back(callee); }
					}
				}
				for (const size_t r : reached) {
					for (auto call : dispatch_uses[r].calls) {
						call.capture_id = capture;
						adm.captured_method_calls.push_back(std::move(call));
					}
				}
			}
			dispatch_touches.clear();
		}

		// Every script function, method and operator a call, an operator or a subscript may run that returns a T&, with the scope and the class
		// its body names things in
		template <typename Visit>
		void for_each_reference_callee(const expression* e, Visit&& visit) {
			const jai::detail::result_method run = jai::detail::method_of_result(e);
			const auto* call = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
			if (!call && !run.receiver) { return; }
			const size_t argc = call ? call->arguments.size() : run.arguments.size();
			const auto returns_reference = [&](const std::vector<parameter>& params, const type_info_ptr& t) { return t && t->is_reference() && arity_accepts(params, argc); };
			const auto* n = call && call->callee->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(call->callee.get()) : nullptr;
			const bool sibling = n && method_class && !n->binding.global_qualified && method_class->defines_method(n->symbol_id);
			if (sibling || (run.receiver && run.name != "()")) {
				adm.class_typed = true;
				const class_definition* cls = sibling ? method_class : receiver_class(run.receiver);
				if (!call && !cls && (declared_value_of(run.receiver).type || proof_chain_type(run.receiver))) { return; }   // a number's, a string's or a container's own
				const uint64_t name_id = sibling ? n->symbol_id : sym->intern(run.name);
				for_each_overload(cls, name_id, [&](const class_definition* level, const std::shared_ptr<function_decl>& decl) {
					if (decl->body && returns_reference(decl->parameters, decl->return_type)) { visit(decl->parameters, decl->body, class_scope(level), level); }
				});
				return;
			}
			const script_callable* payload = script_callee(call);
			if (!payload) { return; }
			const auto each = [&](const script_defined_function& fn) {
				if (!fn.body || !returns_reference(fn.parameters(), fn.return_type)) { return; }
				visit(fn.parameters(), fn.body, function_scope(fn), static_class_of(fn));
			};
			if (payload->kind == script_callable::kind_type::overload_set) {
				for (const auto& member : payload->overloads()->members) { each(*member); }
			} else if (payload->fn) {
				each(*payload->fn);
			}
		}
		bool declares_subscript(const class_definition* cls) {
			bool result = false;
			for_each_overload(cls, sym->intern("[]"), [&](const class_definition*, const std::shared_ptr<function_decl>&) { result = true; });
			return result;
		}
		// Runs visit where a callee's body names things, its own names by their frame slots: the walk may not have reached it
		std::vector<const statement*> returning_bodies;
		template <typename Visit>
		void in_callee(const statement* body, std::shared_ptr<environment> scope, const class_definition* cls, Visit&& visit) {
			decltype(scopes) outer_scopes(1);
			outer_scopes.swap(scopes);
			const class_definition* outer_class = std::exchange(method_class, cls);
			const function_decl* const outer_method = std::exchange(walked_method, nullptr);
			const bool outer_in_body = std::exchange(in_body, false);
			std::shared_ptr<environment> outer_scope = std::exchange(name_scope, std::move(scope));
			returning_bodies.push_back(body);
			visit();
			returning_bodies.pop_back();
			name_scope = std::move(outer_scope);
			in_body = outer_in_body;
			method_class = outer_class;
			walked_method = outer_method;
			scopes.swap(outer_scopes);
		}
		// The member reads the place e names is reached through, and those of the references among them
		std::vector<const member_expr*>* reads_met = nullptr;
		std::vector<const member_expr*> reads_to(const expression* e) {
			std::vector<const member_expr*> result;
			auto* const outer = std::exchange(reads_met, &result);
			for_each_named_root(e, /*part=*/true, [&](identifier_expr*, const local_info* own) { if (own) { result.insert(result.end(), own->reads.begin(), own->reads.end()); } });
			reads_met = outer;
			return result;
		}
		// Whether a local holds a shared object shows when the body runs, so what a write goes through is marked for the read of its field to refuse
		void note_written_through(const expression* e, uint8_t how, uint64_t part_method = UINT64_MAX) {
			if (proof_mode) { return; }
			for (const member_expr* read : reads_to(e)) {
				read->written_through |= how;
				if (part_method != UINT64_MAX && std::ranges::find(read->part_methods, part_method) == read->part_methods.end()) { read->part_methods.push_back(part_method); }
			}
		}
		template <typename Writes>
		void note_written_arguments(const std::vector<expression_ptr>& args, Writes&& writes) {
			for (size_t i = 0; i < args.size() && !proof_mode; ++i) {
				if (!reads_to(args[i].get()).empty() && writes(i)) { note_written_through(args[i].get(), member_expr::k_part_written); }
			}
		}
		// Every name an expression may hand a part of on by reference, a local of the walked code with its record: the root of its
		// members and subscripts, below the element a builtin hands back, in either arm of a conditional or of ??, and through a call or an
		// operator that returns a T&: its receiver, what its T& parameters bind and the enclosing names its returns reach (visited with
		// returning_bodies not empty). part: only a part of the value is asked for, or its elements, so an arm the parser bound as a
		// value names its storage too
		template <typename Visit>
		void for_each_named_root(const expression* e, bool part, const Visit& visit) {
			while (e) {
				if (identifier_expr* field = static_field_root(e)) {
					visit(field, nullptr);
					return;
				}
				switch (e->get_type()) {
				case node_type::identifier_expr: {
					auto* n = const_cast<identifier_expr*>(static_cast<const identifier_expr*>(e));
					if (n->symbol_id == UINT64_MAX) { return; }
					if (!n->binding.global_qualified) {
						if (const local_info* own = local(n->symbol_id)) {
							visit(n, own);
							return;
						}
						if (!returning_bodies.empty() && n->binding.slot_index != SIZE_MAX) { return; }
						if (self_field(n) || (method_class && method_class->defines_method(n->symbol_id))) { return; }
					}
					visit(n, nullptr);
					return;
				}
				case node_type::member_expr:
					if (static_cast<const member_expr*>(e)->is_static) { return; }
					if (reads_met && returning_bodies.empty()) { reads_met->push_back(static_cast<const member_expr*>(e)); }
					e = static_cast<const member_expr*>(e)->object.get();
					part = true;
					continue;
				case node_type::ternary_expr:
					for (const expression_ptr* arm : { &static_cast<const ternary_expr*>(e)->then_expression, &static_cast<const ternary_expr*>(e)->else_expression }) {
						const expression_ptr& named = implicit_reference_operand(*arm);
						if (part || &named != arm || (named && (named->get_type() == node_type::ternary_expr || named->get_type() == node_type::call_expr))) {
							for_each_named_root(named.get(), part, visit);
						}
					}
					return;
				case node_type::cast_expr:
					if (!static_cast<const cast_expr*>(e)->implicit_ref) { return; }
					e = static_cast<const cast_expr*>(e)->operand.get();
					continue;
				case node_type::binary_expr:
					if (const auto* b = static_cast<const binary_expr*>(e); b->op.type == token_type::question_question && part) {
						for_each_named_root(b->right.get(), part, visit);
						e = b->left.get();
						continue;
					}
					[[fallthrough]];
				case node_type::unary_expr: case node_type::call_expr: {
					const auto* call = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
					if (call && !call->callee) { return; }
					const jai::detail::result_method run = jai::detail::method_of_result(e);
					const std::span<const expression_ptr> arguments = call ? std::span<const expression_ptr>(call->arguments) : run.arguments;
					const bool with_fallback = call && jai::detail::hands_element_or_fallback(call);
					const expression* receiver = with_fallback || run.name == "[]" ? run.receiver : element_handing_receiver(e);
					if (const class_definition* cls = receiver ? receiver_class(receiver) : nullptr; cls && (run.name != "[]" || declares_subscript(cls))) { receiver = nullptr; }   // what the class declares tells
					if (receiver && with_fallback) {   // the map's element, or the fallback itself where the key is missing
						for_each_named_root(receiver, /*part=*/true, visit);
						for_each_named_root(arguments[1].get(), /*part=*/true, visit);
						receiver = nullptr;
					}
					if (for_each_callee_root(e, arguments, visit) && run.receiver && run.name != "()") { receiver = run.receiver; }
					e = receiver;
					part = true;
					continue;
				}
				default:
					return;
				}
			}
		}
		// ... of those, what the T& parameters of a callee bind and what its returns reach. Whether a script's returns a T&
		template <typename Visit>
		bool for_each_callee_root(const expression* e, std::span<const expression_ptr> arguments, const Visit& visit) {
			bool result = false;
			std::vector<bool> bound(arguments.size());
			for_each_reference_callee(e, [&](const std::vector<parameter>& params, const statement_ptr& body, std::shared_ptr<environment> scope, const class_definition* cls) {
				result = true;
				for (size_t i = 0; i < bound.size() && i < params.size(); ++i) { bound[i] = bound[i] || writes_argument(params, i); }
				if (std::find(returning_bodies.begin(), returning_bodies.end(), body.get()) != returning_bodies.end()) { return; }
				in_callee(body.get(), std::move(scope), cls, [&] {
					jai::detail::body_walker returns;
					returns.symbolizer = sym;
					returns.on_statement = [&](statement* s) {
						if (s->get_type() != node_type::return_stmt || !static_cast<return_stmt*>(s)->binds_reference) { return; }
						for_each_named_root(static_cast<return_stmt*>(s)->value.get(), false, visit);
					};
					returns.stmt(body);
				});
			});
			for (size_t i = 0; i < bound.size(); ++i) {
				if (bound[i]) { for_each_named_root(arguments[i].get(), false, visit); }
			}
			return result;
		}
		// The enclosing name a non-const reference made of e may name a part of (captured state is read-only), null when it names the
		// body's own. A name a callee's return reaches is reported where e stands
		identifier_expr* captured_place(const expression_ptr& e, bool part = false) {
			if (proof_mode) { return enclosing_reference_root(e); }
			return first_captured(e->location, [&](const auto& visit) { for_each_named_root(e.get(), part, visit); });
		}
		template <typename Roots>
		identifier_expr* first_captured(const source_location& at, const Roots& roots) {
			identifier_expr* result = nullptr;
			roots([&](identifier_expr* n, const local_info* own) {
				if (result || own) { return; }
				result = n;
				if (!returning_bodies.empty()) {
					adm.static_roots.push_back(std::make_shared<identifier_expr>(at, n->name, n->symbol_id));
					result = adm.static_roots.back().get();
				}
			});
			return result;
		}

		// The record of a use on a part of a captured value (a method's, or the operators a use dispatches): followed from the
		// captured name, else judged by the declared class of what the use names
		parallel_admission::captured_method_call captured_use(const dispatch_root& r, const expression* operand, const ast_node* site) {
			parallel_admission::captured_method_call c;
			c.capture_id = r.capture;
			c.returned = r.returned;
			c.site = site;
			if (!r.alias) {
				c.operand = operand;
			} else if (r.alias_chain && r.use == SIZE_MAX) {
				c.operand = operand;
				c.alias_chain = r.alias_chain;
				c.alias_elements = r.alias_elements;
			}
			type_info_ptr declared = proof_chain_type(operand, true);
			if (!declared) {   // what a method or an operator hands back
				adm.class_typed = true;
				if (const type_info_ptr handed = declared_value_of(operand).type; class_type(handed)) { declared = handed; }
			}
			if (declared && declared->is_reference()) { declared = referent_type(declared); }
			c.declared = declared;
			if (const jai::detail::result_method run = declared ? jai::detail::result_method{} : jai::detail::method_of_result(operand); run.receiver) {
				if (const class_definition* cls = receiver_class(run.receiver)) { c.declared = method_result(cls, sym->intern(run.name), run.arguments.size()); }
			}
			if (class_type(declared)) {
				c.declared_class = sym->get_string(sym->intern(declared->type_name));
				c.declared_kind = 1;
			} else if (declared && (builtin_container(declared) || primitive_or_string(declared))) {
				c.declared_kind = 2;
			}
			return c;
		}
		void note_captured_receiver(const dispatch_root& r, const member_expr* m, size_t given) {
			parallel_admission::captured_method_call c = captured_use(r, m->object.get(), m);
			c.name_id = m->member_id;
			c.name = m->member;
			c.position = given;
			note_captured_use(r, std::move(c));
		}
		void note_captured_use(const dispatch_root& r, parallel_admission::captured_method_call c) {
			if (r.use != SIZE_MAX) {
				dispatch_uses[r.use].calls.push_back(std::move(c));
			} else if (r.capture != UINT64_MAX) {
				adm.captured_method_calls.push_back(std::move(c));
			}
		}
		// An operator of an object declared of its class: what it breaks or captures refuses the statement (admit_region_extras)
		void note_operator_use(const expression* operand, uint64_t name_id, uint64_t compound = 0) {
			const declared_receiver of = receiver_of(operand);
			if (!of.cls && of.kind != parallel_admission::receiver_kind::element) { return; }
			if (compound && (!of.cls || of.cls->method_ptr(compound))) { name_id = compound; }   // o += x runs += where the class has one
			adm.class_typed = true;
			parallel_admission::element_method_call use{ name_id };
			use.receiver = of.kind;
			use.cls = of.cls;
			use.within = walked_method;
			if (std::none_of(adm.operator_uses.begin(), adm.operator_uses.end(), [&](const auto& u) { return u.name_id == name_id && u.receiver == use.receiver && u.cls == use.cls && u.within == use.within; })) {
				adm.operator_uses.push_back(std::move(use));
			}
		}
		// An operator or a conversion a use runs on what operand names: recorded when that may be a part of a captured value.
		// held_only: the names run on what the value holds, never on the value itself (a container's search compares its elements)
		void note_operand_dispatch(const expression_ptr& operand, const jai::detail::operand_dispatch& d, const ast_node* site, bool held_only = false,
		                           const expression* other = nullptr) {
			if (proof_mode || !operand || d.count == 0 || !maybe_object(operand)) { return; }
			if (!d.gated) { note_operator_use(operand.get(), sym->intern(d.names[0])); }
			note_captured_dispatch(operand, d, site, held_only, other);
			if (d.tree != 0 && d.names[0] != "to_string" && d.names[0] != "+" && d.names[0] != "<") {   // two maps compare by their keys' order
				note_captured_dispatch(operand, jai::detail::key_dispatch(), site, /*held_only*/ true);
			}
		}
		// The right operand of == answers with its own == beside a left one of another type
		void note_right_equality(const expression_ptr& right, const type_info_ptr& left, const ast_node* site, const expression* other = nullptr) {
			if (proof_mode || !maybe_object(right)) { return; }
			const type_info_ptr held = storage_type(right.get());
			if (!(left && held && left->canonical_name() == held->canonical_name())) { note_captured_dispatch(right, jai::detail::search_dispatch(true), site, false, other); }
		}
		void note_captured_dispatch(const expression_ptr& operand, const jai::detail::operand_dispatch& d, const ast_node* site, bool held_only, const expression* other = nullptr) {
			if (proof_mode || !operand || !maybe_object(operand)) { return; }
			for (const dispatch_root& r : roots_of(operand.get())) {
				parallel_admission::captured_method_call c = captured_use(r, operand.get(), site);
				c.dispatch = true;
				c.held_only = held_only;
				c.keys_only = held_only && d.names[0] == "<";
				c.tree = d.tree;
				c.gated = d.gated;
				if (other && other->get_type() == node_type::literal_expr) { c.other_literal = other; }
				for (uint8_t i = 0; i < d.count; ++i) { c.operators.push_back(sym->intern(d.names[i])); }
				note_captured_use(r, std::move(c));
			}
		}
		static bool borrow_count_call(const member_expr* m, const call_expr* call) {
			return call->arguments.empty() && jai::detail::parallel_borrow_count_method(m->member);
		}
		void note_const_ref_whole(uint64_t id) {
			if (const local_info* l = local(id); l && l->const_ref_use != SIZE_MAX) { const_ref_uses[l->const_ref_use].whole = true; }
		}
		bool const_ref_local(const expression* e) const {
			if (!e || e->get_type() != node_type::identifier_expr) { return false; }
			const local_info* l = local(static_cast<const identifier_expr*>(e)->symbol_id);
			return l && l->const_ref_use != SIZE_MAX;
		}
		// The uses of the reference parameter a dispatch_use stands for run on what e names
		void hand_to_use(const expression* e, size_t use) {
			for (const dispatch_root& r : roots_of(e)) {
				if (r.use != SIZE_MAX) { dispatch_forwards.emplace_back(r.use, use); } else { dispatch_touches.emplace_back(r.capture, use); }
			}
		}
		// The refusal of enclosing state passed to a script callee's non-const reference parameter, with the fix when the
		// callee never writes through it
		static std::string reference_argument_refusal(std::string_view root, const parameter& p, std::string_view callee, bool callee_reads_only,
		                                              bool from_default = false) {
			std::string result = from_default
				? "reference parameter '" + p.name + "' of '" + std::string(callee) + "' defaults to enclosing state '" + std::string(root) + "'"
				: "argument passes enclosing state '" + std::string(root) + "' to reference parameter '" + p.name + "' of '" + std::string(callee) + "'";
			if (callee_reads_only) {
				const type_info_ptr referent = referent_type(p.type);
				result += " (captured reads are read-only; '" + std::string(callee) + "' only reads it: declare it const " +
				          (referent ? referent->canonical_name() : std::string("var")) + "& " + p.name + ")";
			} else {
				result += ", which writes it (captured reads are read-only; pass a copy" + std::string(p.is_const ? ")" : ", or take it as const T& where it is only read)");
			}
			return result;
		}

		// A call that names fewer arguments binds the defaults past them: a reference parameter's default is held to the argument's rules,
		// its names those of the callee (a field is its receiver's). a_of: the class whose code takes it, its declaration null for a function
		bool admit_reference_defaults(const std::vector<parameter>& a_params, size_t a_given, const statement* a_body, std::string_view a_callee,
		                              const std::shared_ptr<environment>& a_scope, const parallel_admission::captured_method_call::callee& a_of) {
			bool result = true;
			for (size_t i = a_given; result && i < a_params.size(); ++i) {
				const parameter& p = a_params[i];
				if (!p.default_value || !p.is_reference || (proof_mode && p.is_const)) { continue; }
				const bool reads_only = ref_parameter_takes_temporary(*eng, a_params, a_body, i, true);
				if (proof_mode) {
					if (!reads_only && (!chain_root_identifier(p.default_value.get()) || global_rooted(p.default_value.get()))) {
						return fail(p.default_value.get(), "a reference parameter's default names state the proof does not own");
					}
					continue;
				}
				in_callee(a_body, a_scope, a_of.cls, [&] {
					if (!p.is_const) {
						if (identifier_expr* root = captured_place(p.default_value)) { result = fail(root, reference_argument_refusal(root->name, p, a_callee, reads_only, true)); }
						return;
					}
					note_lent(p.type, p.default_value, p.default_value.get());
					if (a_of.decl) { note_reference_argument(p.default_value, i, { a_of }); }
					else if (const size_t use = dispatch_use_index(a_body, i); use != SIZE_MAX) { hand_to_use(p.default_value.get(), use); }
				});
			}
			return result;
		}

		// Root-parameter contract for the region's entry body: transform requires a
		// by-value unary param; parallel_for takes either (auto& mutates in place,
		// plain auto is a side-effect-free worker copy)
		enum class root_param { none, unary_value, unary };

		// A call's function joins the graph: one bare name means one function to the body, and one to the code it calls
		bool note_callee(std::vector<parallel_admission::called_function>& into, const std::shared_ptr<script_defined_function>& fn, uint64_t name_id, uint64_t space_id,
		                 const std::shared_ptr<environment>& scope, const ast_node* call_node, const std::shared_ptr<const function_overload_set>& set = nullptr) {
			parallel_admission::called_function* known = nullptr;
			for (auto* list : { &adm.script_functions, &adm.host_functions }) {
				for (auto& held : *list) {
					if (held.name_id != name_id || held.space_id != space_id) { continue; }
					if (list == &into && held.fn == fn && held.set == set) { known = &held; continue; }
					if (space_id) { continue; }
					if (in_body ? held.in_body : held.called) { return fail(call_node, two_functions(sym->get_string(name_id))); }
					adm.functions_apart = true;
				}
			}
			if (!known) {
				known = &into.emplace_back(parallel_admission::called_function{ name_id, fn, space_id });
				known->set = set;
			}
			(in_body ? known->in_body : known->called) = true;
			if (std::find(known->scopes.begin(), known->scopes.end(), scope) == known->scopes.end()) { known->scopes.push_back(scope); }
			return true;
		}
		bool admit_function(const std::shared_ptr<script_defined_function>& fn, uint64_t name_id, root_param param_mode, const ast_node* call_node,
		                    const std::shared_ptr<environment>& scope = nullptr, uint64_t space_id = 0) {
			if (!fn || !fn->body) {
				return fail(call_node, "fn has no body known at admission time");
			}
			if (proof_mode && fn->declaring_scope_raw) { return fail(call_node, "fn reads the names of the scope that declares it"); }   // the walk reads the program's
			if (param_mode != root_param::none) {
				if (fn->parameters().empty() || (param_mode == root_param::unary_value && fn->parameters().size() != 1)) {
					return fail(fn->body.get(), "fn must take exactly one parameter");
				}
				if (param_mode == root_param::unary_value && fn->parameters()[0].is_reference) {
					return fail(fn->body.get(), "fn may not take its element by reference (elements are detached copies)");
				}
			}
			// Collect the graph entry before the visited check so recursion still records it
			return note_callee(adm.script_functions, fn, name_id, space_id, scope, call_node) && walk_function(fn, param_mode);
		}
		bool walk_function(const std::shared_ptr<script_defined_function>& fn, root_param param_mode) {
			const bool is_body = param_mode != root_param::none;   // walked again where it calls itself: a called function's names are found another way
			auto fn_scope = is_body ? nullptr : function_scope(*fn);
			if (const std::pair<const void*, const environment*> visit{ fn->body.get(), fn_scope.get() }; !is_body) {
				if (std::find(visited_bodies.begin(), visited_bodies.end(), visit) != visited_bodies.end()) { return true; }
				visited_bodies.push_back(visit);
			}

			// Fresh scope stack per function, no class's fields in scope but a static method's own
			decltype(scopes) saved;
			saved.swap(scopes);
			scopes.emplace_back();
			const class_definition* saved_class = method_class;
			method_class = static_class_of(*fn);
			const class_definition* const saved_function_class = std::exchange(function_class, fn->access_class);
			const function_decl* const saved_method = std::exchange(walked_method, nullptr);
			const bool saved_in_body = std::exchange(in_body, is_body);
			auto saved_scope = std::exchange(name_scope, std::move(fn_scope));
			const type_info_ptr saved_return = return_type;
			return_type = fn->return_type;
			++fn_depth;
			bool ok = true;
			for (const auto& p : fn->parameters()) {
				if (p.symbol_id == UINT64_MAX) { p.symbol_id = sym->intern(p.name); }   // warm (idempotent lazy fill)
				const size_t k = static_cast<size_t>(&p - fn->parameters().data());
				const bool assumed = proof_mode && !local_mode && fn_depth == 1 && k < param_types.size() && param_types[k] && p.declared_var() && !p.ref_escaping;
				local_info info = typed_local(assumed ? param_types[k] : p.type);
				info.assumed = assumed;
				info.reference = p.is_reference;
				info.param = true;
				info.element = param_mode != root_param::none || (proof_mode && !local_mode && fn_depth == 1 && p.symbol_id == element_symbol);
				if (p.is_reference) { info.referent = referent_type(p.type); }
				if (!proof_mode && p.is_reference && p.is_const) {
					info.const_ref_use = const_ref_uses.size();
					const_ref_uses.push_back({ fn->body.get(), size_t(&p - fn->parameters().data()) });
				}
				if (!proof_mode && p.is_reference && param_mode == root_param::none) {
					info.names.push_back({ UINT64_MAX, dispatch_uses.size(), /*alias=*/true });
					dispatch_uses.push_back({ fn->body.get(), size_t(&p - fn->parameters().data()) });
				}
				declare(p.symbol_id, info);
				if (!p.is_reference && !is_element_symbol(p.symbol_id)) { note_death(info.type); }   // the parameter's copy dies with the call
				if (param_mode != root_param::none) {
					if (element_symbol == UINT64_MAX) { element_symbol = p.symbol_id; } else { element_symbols.push_back(p.symbol_id); adm.element_named = true; }
				}
				collect_type(p.type);
				if (p.default_value && !walk_expr(p.default_value)) { ok = false; break; }
				if (proof_mode && p.default_value && conversion_may_run_code(p.type, p.default_value)) { root_escaped = true; }
				note_converting_construction(p.type, p.default_value, p.default_value.get());
			}
			if (ok) {
				collect_type(fn->return_type);
				for (const auto& d : fn->body->declarations) {
					if (!walk_stmt(d)) { ok = false; break; }
				}
			}
			--fn_depth;
			return_type = saved_return;
			in_body = saved_in_body;
			name_scope = std::move(saved_scope);
			method_class = saved_class;
			function_class = saved_function_class;
			walked_method = saved_method;
			scopes.swap(saved);
			return ok;
		}

		// ===== Barrier-time class-method admission (parallel-method-admission rule) =====
		// A method on the chunk-exclusive element is exactly as safe as the same accesses
		// spelled inline in the loop body — the walk proves it: self fields read/write OK,
		// captured global reads collect as ordinary captures, everything shared-mutating
		// gets a verdict naming the violation. Admitted: single-overload non-coroutine
		// methods the element's class defines or inherits (the method its dispatch answers with).
		struct admitted_method {
			const class_definition* cls = nullptr;
			uint64_t name_id = 0;
			std::string_view name;   // symbolizer storage (permanent)
			std::shared_ptr<function_decl> decl;
			const class_definition* base = nullptr;   // element_method_call::base
			uint64_t base_method_id = 0;
		};
		std::vector<admitted_method> admitted_methods;
		std::unordered_set<const function_decl*> visited_methods;

		bool admit_class_method(const class_definition* receiver, const parallel_admission::element_method_call& call) {
			const class_definition* const cls = call.base ? call.base : receiver;   // the class the call asks for the method
			const uint64_t name_id = call.base ? call.base_method_id : call.name_id;
			const std::string_view name = call.name;
			const ast_node* const site = call.site;
			if (!call.base && !member_access_allowed(cls, name_id, call.written_in)) { return true; }   // raised where the call is reached, as in a serial loop
			// A method the barrier cannot pin is a verdict
			auto unpinnable = [&](std::string reason) { return fail(site, std::move(reason)); };
			auto decl = cls->single_method_overload_ptr(name_id);
			const class_definition* declaring = cls;
			if (!decl && !cls->has_method(name_id)) {
				// an inherited method: the base class whose method the receiver's dispatch answers with
				const script_value inherited = cls->get_method(name_id, false);
				const script_method_dispatch* dispatch = inherited.is_function() ? inherited.as_function().target<script_method_dispatch>() : nullptr;
				if (dispatch && dispatch->cls && dispatch->cls.get() != cls && dispatch->cls->is_script_class()) {
					declaring = dispatch->cls.get();
					decl = declaring->single_method_overload_ptr(name_id);
				}
			}
			if (!decl) {
				return unpinnable("method '" + std::string(member_display_name(name)) + "' on class '" + cls->get_name() +
				                  "' is not admitted in a parallel body (only single-overload methods of the element's class or its bases)");
			}
			if (decl->is_coroutine) {
				return fail(site, "coroutine method '" + std::string(name) + "' is not allowed in a parallel body");
			}
			if (!decl->body) {
				return unpinnable("method '" + std::string(member_display_name(name)) + "' has no body known at admission time");
			}
			// The pinned worker dispatch bypasses the getter-precedence probe: the barrier proves it moot instead
			if (cls->find_field_declaring_class(name_id) != nullptr) {
				return unpinnable("'" + std::string(name) + "' names both a field and a method on class '" +
				                  cls->get_name() + "' — not admitted in a parallel body");
			}
			if (cls->defines_method(sym->get_getter_id_with_view(name_id).first)) {
				return unpinnable("method '" + std::string(member_display_name(name)) + "' is shadowed by a property getter on class '" +
				                  cls->get_name() + "' — not admitted in a parallel body");
			}
			// each receiver class gets its pin; a body shared by several (an inherited method) is walked once
			const bool pinned = std::any_of(admitted_methods.begin(), admitted_methods.end(),
			                                [&](const admitted_method& m) { return m.cls == receiver && m.name_id == call.name_id; });
			if (!pinned) { admitted_methods.push_back({ receiver, call.name_id, name, decl, call.base, name_id }); }
			if (!visited_methods.insert(decl.get()).second) { return true; }   // recursion / already admitted
			// Pre-mint the shared parameter storage (a mutable lazy cache on the AST
			// node): workers dispatching this method concurrently must only ever READ it
			if (!decl->shared_params_cache) {
				decl->shared_params_cache = std::make_shared<const std::vector<parameter>>(decl->parameters);
			}

			const class_definition* saved_class = method_class;
			method_class = declaring;
			const function_decl* const saved_method = std::exchange(walked_method, decl.get());
			auto saved_scope = std::exchange(name_scope, class_scope(declaring));
			const type_info_ptr saved_return = std::exchange(return_type, decl->return_type);
			decltype(scopes) saved;
			saved.swap(scopes);
			scopes.emplace_back();
			bool ok = declare_parameters(*decl);
			if (ok) {
				collect_type(decl->return_type);
				for (const auto& d : decl->body->declarations) {
					if (!walk_stmt(d)) { ok = false; break; }
				}
			}
			scopes.swap(saved);
			method_class = saved_class;
			walked_method = saved_method;
			name_scope = std::move(saved_scope);
			return_type = saved_return;
			return ok;
		}

		// Enclosing state the body passes a method was walked as a captured read: a const T& parameter reads it, a non-const one
		// would write a worker's private copy
		// What a refusal for one class's method adds where no declaration tells whether the receiver is of the class
		static std::string undeclared_receiver(const parallel_admission::element_method_call& callrec, const class_definition* cls) {
			if (callrec.receiver != parallel_admission::receiver_kind::unknown) { return {}; }
			return "; the receiver of '" + std::string(member_display_name(callrec.name)) + "' has no declared class and may be a '" + cls->get_name() + "'";
		}
		bool admit_method_reference_arguments(const class_definition* cls, const parallel_admission::element_method_call& callrec) {
			for (const auto& m : admitted_methods) {
				if (m.cls != cls || m.name_id != callrec.name_id || !m.decl) { continue; }
				const auto& params = m.decl->parameters;
				if (!admit_reference_defaults(params, callrec.fewest_arguments, m.decl->body.get(), cls->get_name() + "::" + std::string(callrec.name), class_scope(cls), { cls, m.decl })) { return false; }
				for (size_t i = 0; i < params.size() && i < 64; ++i) {
					if (!((callrec.enclosing_arguments >> i) & 1) || !params[i].is_reference || params[i].is_const) { continue; }
					const auto* root = static_cast<const identifier_expr*>(callrec.enclosing_site);
					const bool reads_only = ref_parameter_takes_temporary(*eng, params, m.decl->body.get(), i, true);
					return fail(callrec.enclosing_site, reference_argument_refusal(root->name, params[i], (callrec.base ? callrec.base : cls)->get_name() + "::" + std::string(callrec.name), reads_only) + undeclared_receiver(callrec, cls));
				}
				for (const auto& [argument, position] : callrec.loop_variable_arguments) {
					if (argument < params.size() && params[argument].is_reference && !params[argument].is_const &&
					    !ref_parameter_takes_temporary(*eng, params, m.decl->body.get(), argument, true) && !admit_loop_variable_write(position, callrec.site)) {
						return false;
					}
				}
				return true;
			}
			return true;
		}
		// A method the barrier resolves writes a loop variable through a reference parameter: the body's own walk could not see it
		const parallel_admission* region_body = nullptr;
		std::vector<const class_definition*> captured_classes;   // the classes of the instances the region's captured objects hold
		// the classes of the instances the elements hold below their top level: their operators, copies and destructors run on a
		// chunk, and so does a method whose trial passes (held_methods)
		std::vector<const class_definition*> held_classes;
		// (class, name): a method of a class no element is, admitted for the instances a chunk holds of it (an element's field or
		// container entry, a copy of one); admit_region_extras tries each as it tries an operator
		std::vector<std::pair<const class_definition*, uint64_t>> held_methods;
		type_info_ptr range_element_type;   // the range's declared element type
		std::vector<const class_definition*> object_classes;   // every class an object a chunk reaches can be (the operator pass's)
		std::string_view counted_variable;   // the counted form's variable (parallel_for_stmt::counted), empty otherwise
		bool admit_loop_variable_write(size_t position, const ast_node* site) {
			if (!region_body) { return true; }
			if (position == 0 && !counted_variable.empty()) { return fail(site, counted_variable_written(counted_variable)); }
			for (const auto& w : region_body->index_writes) {
				if (w.index_param == position) { return fail(w.site, "body writes enclosing state '" + std::string(w.name) + "' at an index the body changes"); }
			}
			return true;
		}

		std::vector<const class_definition*> captured_reach;   // the classes of every instance the region's captured values hold, the class code's included
		std::vector<const class_definition*> standing_elements;   // the elements' classes, where the loop variable holds an element throughout (element_named)

		// Whether the receiver of a call may be an object of cls: never by the method's name alone. A class declared again is its old self
		// to the objects that have it, so a declared class answers by its name
		bool may_receive(const parallel_admission::element_method_call& call, const class_definition* cls) const {
			using kind = parallel_admission::receiver_kind;
			switch (call.receiver) {
			case kind::none: return false;
			case kind::element:
				// an object keeps its class in a region (reclass_assign)
				if (cls->is_script_class() && !standing_elements.empty()) { return std::find(standing_elements.begin(), standing_elements.end(), cls) != standing_elements.end(); }
				[[fallthrough]];
			case kind::declared: return !call.cls || cls == call.cls || cls->is_subtype_of(call.cls->get_name());
			case kind::own: return std::any_of(admitted_methods.begin(), admitted_methods.end(), [&](const auto& m) { return m.cls == cls && m.decl.get() == call.within; });
			case kind::captured: return !cls->is_script_class() || std::find(captured_reach.begin(), captured_reach.end(), cls) != captured_reach.end();
			default: return true;
			}
		}
		// The classes whose method a call surely runs where the body reaches it, so one that breaks a rule refuses the statement: an
		// element's own (in place), the class a receiver is declared where the region has objects of it, and each class a method is walked
		// for at a call on its this. What another class of the receiver's answers with is tried (admit_region_extras)
		std::vector<const class_definition*> surely_receiving(const parallel_admission::element_method_call& call, const std::vector<const class_definition*>& classes,
		                                                     const std::vector<const class_definition*>& elements) const {
			using kind = parallel_admission::receiver_kind;
			std::vector<const class_definition*> result;
			if (call.receiver == kind::own) {
				for (const auto& m : admitted_methods) { if (m.decl.get() == call.within) { result.push_back(m.cls); } }
			} else if (call.base) {   // in a constructor, a destructor or an operator of the class
				result.push_back(call.cls);
			} else if (call.receiver == kind::element) {
				std::copy_if(elements.begin(), elements.end(), std::back_inserter(result), [&](const class_definition* cls) { return may_receive(call, cls); });
			} else if (call.receiver == kind::declared) {
				std::copy_if(classes.begin(), classes.end(), std::back_inserter(result), [&](const class_definition* cls) { return cls == call.cls || cls->get_name() == call.cls->get_name(); });
			}
			return result;
		}

		// Barrier entry: resolve the methods the bodies call against the classes their receivers can be of. Names no class
		// defines are builtins — ignored (runtime precedence is unchanged for them).
		bool admit_element_methods(const std::vector<const class_definition*>& classes, const std::vector<const class_definition*>& elements) {
			// Admitting a method body collects ITS calls into the same worklist and gives its this one more class, which a call met before asks for
			for (size_t settled = SIZE_MAX; settled != adm.element_method_calls.size() + admitted_methods.size();) {
				settled = adm.element_method_calls.size() + admitted_methods.size();
				for (size_t i = 0; i < adm.element_method_calls.size(); ++i) {
					const auto callrec = adm.element_method_calls[i];   // copy: push_back may reallocate
					for (const class_definition* cls : surely_receiving(callrec, classes, elements)) {
						if ((callrec.base || cls->script_chain_defines_method(callrec.name_id)) && !admit_class_method(cls, callrec)) { return false; }   // a C++ base's is a host method
					}
					for (const auto& [cls, name_id] : held_methods) {
						if (name_id == callrec.name_id && may_receive(callrec, cls) && !admit_class_method(cls, callrec)) { return false; }
					}
					for (size_t m = 0; m < admitted_methods.size(); ++m) {   // whichever call pinned it: a pin answers every call that reaches the class
						const class_definition* const cls = admitted_methods[m].cls;
						if (admitted_methods[m].name_id == callrec.name_id && may_receive(callrec, cls) && !admit_method_reference_arguments(cls, callrec)) { return false; }
					}
					if (!admit_host_methods(callrec)) { return false; }
				}
			}
			return true;
		}

		// ===== Host methods =====
		// A bound C++ method runs on any thread unless its binding refuses it (class_definition::refused_method); a non-const one only over an object the
		// calling chunk made (call_parallel_host_pin). The receiver's class is a runtime fact, so every class whose chain binds
		// the name in C++ gets a pin; a serial method's pin raises its refusal when it is called.
		struct host_pin { const class_definition* cls; uint64_t name_id; const class_definition* owner; };
		std::vector<host_pin> host_pins;
		std::unordered_set<uint64_t> pinned_host_names;

		// The C++ level of cls's chain whose binding of name_id a call runs (class_definition::method_ptr's order), unless a script
		// level answers it first: what is const, serial or overloaded is that level's to say
		static const class_definition* host_method_owner(const class_definition* cls, uint64_t name_id) {
			if (!cls || cls->script_chain_defines_method(name_id)) { return nullptr; }
			if (cls->has_method(name_id)) { return cls; }
			for (const auto& parent : cls->get_parent_classes()) {
				if (const class_definition* found = host_method_owner(parent.get(), name_id)) { return found; }
			}
			return host_method_owner(cls->get_cpp_base_class().get(), name_id);
		}
		// Every registered class with a C++ level: a host class, or a script class over one
		std::vector<const class_definition*> host_chain_classes;
		bool host_chain_classes_listed = false;
		template <typename Each>
		void for_each_registered_class(Each&& each) {
			if (!host_chain_classes_listed) {
				host_chain_classes_listed = true;
				for (const auto& entry : engine_access::get_class_registry(*eng).cpp_classes_) { if (entry.second) { host_chain_classes.push_back(entry.second.get()); } }
				for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
					if (entry.second && entry.second->find_cpp_base_class()) { host_chain_classes.push_back(entry.second.get()); }
				}
			}
			for (const class_definition* cls : host_chain_classes) { each(cls); }
		}
		const std::unordered_set<uint64_t>* host_names = nullptr;   // every name a C++ level binds (parallel_engine_state)
		bool admit_host_methods(const parallel_admission::element_method_call& callrec) {
			const uint64_t name_id = callrec.name_id;
			if (callrec.receiver == parallel_admission::receiver_kind::none || (host_names && !host_names->count(name_id))) { return true; }
			const bool pins = pinned_host_names.insert(name_id).second, passes = callrec.enclosing_arguments || !callrec.loop_variable_arguments.empty();
			if (!pins && !passes) { return true; }
			bool ok = true;
			for_each_registered_class([&](const class_definition* cls) {
				const class_definition* owner = ok ? host_method_owner(cls, name_id) : nullptr;
				if (!owner) { return; }
				if (passes && may_receive(callrec, cls)) {
					// the positions a non-const T& parameter writes back through: one callable's mask, or every overload's of a bound method
					const uint64_t written = host_written_arguments(owner->get_method(name_id, false));
					if (written & callrec.host_written) {
						const auto* root = static_cast<const identifier_expr*>(callrec.host_written_site);
						ok = fail(callrec.host_written_site, "argument passes enclosing state '" + std::string(root->name) +
						                                  "' by reference (captured reads are read-only)" + undeclared_receiver(callrec, cls));
						return;
					}
					for (const auto& [argument, position] : callrec.loop_variable_arguments) {
						if (argument < 64 && ((written >> argument) & 1) && !admit_loop_variable_write(position, callrec.site)) {
							ok = false;
							return;
						}
					}
				}
				if (pins) { host_pins.push_back({ cls, name_id, owner }); }
			});
			return ok;
		}
		// The accessors behind the members the bodies name, for every class whose chain binds them in C++
		void admit_host_accessors(const std::vector<uint64_t>& member_ids) {
			for (uint64_t member_id : member_ids) {
				for (uint64_t accessor : { sym->get_getter_id_with_view(member_id).first, sym->get_setter_id_with_view(member_id).first }) {
					if (host_names && !host_names->count(accessor)) { continue; }
					if (!pinned_host_names.insert(accessor).second) { continue; }
					for_each_registered_class([&](const class_definition* cls) {
						if (const class_definition* owner = host_method_owner(cls, accessor)) { host_pins.push_back({ cls, accessor, owner }); }
					});
				}
			}
		}

		// ===== Barrier-time construction admission =====
		// A construction runs the constructor the call reaches (every one its argument count admits), the base constructions its
		// initializer list names (a base it does not name default-constructs), each level's field initializers and, when the
		// object dies on the chunk, the destructors of its chain. Each body walks as a method of the new object's class: the
		// object is the chunk's own, so its fields are writable, and everything else follows the body's rules.
		struct constructed_class { uint64_t name_id = 0; std::shared_ptr<class_definition> cls; };
		std::vector<constructed_class> constructed_classes;
		std::vector<std::pair<const class_definition*, std::shared_ptr<function_decl>>> admitted_bodies;   // constructor, destructor and operator bodies each worker precompiles
		std::vector<std::pair<std::shared_ptr<script_class_definition>, std::shared_ptr<function_decl>>> admitted_constructors;   // each worker's constructor chunks
		std::vector<expression_ptr> admitted_expressions;   // field initializers and initializer-list arguments each worker precompiles
		std::vector<const class_definition*> destructor_levels;
		std::unordered_set<const function_decl*> visited_constructors;
		std::unordered_set<const class_definition*> visited_initializers;
		std::unordered_set<const class_definition*> visited_destructor_classes;
		std::string context;   // where construction code sits, appended to its verdict

		// The class a name constructs: a script class's constructor value in the program's scope, or a host class's constructor. To a proof
		// a variable that holds a class names none
		std::shared_ptr<class_definition> constructor_class(uint64_t name_id) const {
			std::shared_ptr<class_definition> result = constructor_class(*eng, name_id);
			return proof_mode && result && result->get_name() != sym->get_string(name_id) ? nullptr : result;
		}
		static std::shared_ptr<class_definition> constructor_class(engine& eng, uint64_t name_id) {
			auto global = engine_access::get_global_environment(eng)->get(name_id);
			if (!global || !global.value().is_function()) { return nullptr; }
			if (const script_callable* payload = payload_from_function_value(global.value())) {
				return payload->kind == script_callable::kind_type::constructor ? payload->cls() : nullptr;
			}
			const auto& host_classes = engine_access::get_class_registry(eng).cpp_classes_;
			const auto found = host_classes.find(std::string(engine_access::get_symbolizer(eng)->get_string(name_id)));
			return found != host_classes.end() ? found->second : nullptr;
		}
		bool class_constant(uint64_t name_id, uint64_t member_id) { return class_constant_value(*eng, name_id, member_id).has_value(); }

		// The parameters of a method, an operator or a constructor
		bool declare_parameters(const function_decl& decl) {
			for (const auto& p : decl.parameters) {
				if (p.symbol_id == UINT64_MAX) { p.symbol_id = sym->intern(p.name); }   // warm (idempotent lazy fill)
				declare(p.symbol_id, typed_local(p.type));
				collect_type(p.type);
				if (p.default_value && !walk_expr(p.default_value)) { return false; }
				note_converting_construction(p.type, p.default_value, p.default_value.get());
			}
			return true;
		}

		template <typename Walk>
		bool walk_as_member_of(const class_definition* cls, std::string where, Walk&& walk) {
			const class_definition* saved_class = method_class;
			std::string saved_context = std::move(context);
			method_class = cls;
			const function_decl* const saved_method = std::exchange(walked_method, nullptr);
			auto saved_scope = std::exchange(name_scope, class_scope(cls));
			const type_info_ptr saved_return = std::exchange(return_type, nullptr);   // a constructor or initializer returns no value
			context = std::move(where);
			decltype(scopes) saved;
			saved.swap(scopes);
			scopes.emplace_back();
			const bool ok = walk();
			scopes.swap(saved);
			context = std::move(saved_context);
			method_class = saved_class;
			walked_method = saved_method;
			name_scope = std::move(saved_scope);
			return_type = saved_return;
			return ok;
		}

		void note_body(const class_definition* cls, const std::shared_ptr<function_decl>& decl) {
			if (!decl->shared_params_cache) { decl->shared_params_cache = std::make_shared<const std::vector<parameter>>(decl->parameters); }
			admitted_bodies.emplace_back(cls, decl);
		}

		// only: the one constructor admitted (a copy a chunk makes runs the copy constructor, whatever else takes one argument)
		bool admit_construction(uint64_t name_id, const std::shared_ptr<class_definition>& cls, size_t argc, const ast_node* site, const function_decl* only = nullptr) {
			if (too_deep(site)) { return false; }
			if (cls->refused_level()) { return fail(site, cls->construction_refusal("constructed")); }
			if (std::none_of(constructed_classes.begin(), constructed_classes.end(), [&](const constructed_class& c) { return c.cls == cls; })) {
				constructed_classes.push_back({ name_id, cls });
			}
			if (!cls->is_script_class()) { return true; }   // a host constructor runs no script, and is taken to be safe on any thread
			auto script_cls = std::static_pointer_cast<script_class_definition>(cls);
			const auto& ctors = script_cls->get_constructor_asts();
			if (ctors.empty()) {
				if (const auto& implicit = script_cls->implicit_default_constructor()) {   // the T() a chunk enters: its memos fill at the barrier
					note_body(cls.get(), implicit);
					admitted_constructors.emplace_back(script_cls, implicit);
				}
				for (const auto& parent : script_cls->get_parent_classes()) {
					if (parent && !admit_construction(sym->intern(parent->get_name()), parent, 0, site)) { return false; }
				}
				return admit_field_initializers(script_cls);
			}
			for (const auto& ctor : ctors) {
				if (only ? ctor.get() != only : argc != SIZE_MAX && !arity_accepts(ctor->parameters, argc)) { continue; }
				if (!admit_reference_defaults(ctor->parameters, argc == SIZE_MAX ? 0 : argc, ctor->body.get(), cls->get_name(), class_scope(cls.get()), { cls.get(), ctor })) { return false; }
				if (!admit_constructor(script_cls, ctor, site)) { return false; }
			}
			return true;
		}

		// A chunk copies an instance with the copy constructor its class or a base declares, run by the chunk's own constructor value
		bool admit_copy_constructor(const class_definition* level) {
			const std::shared_ptr<function_decl> ctor = declared_copy_constructor(*level);
			return !ctor || admit_construction(sym->intern(level->get_name()), std::const_pointer_cast<class_definition>(level->shared_from_this()), 1, ctor.get(), ctor.get());
		}

		bool admit_field_initializers(const std::shared_ptr<script_class_definition>& cls) {
			if (!visited_initializers.insert(cls.get()).second) { return true; }
			return walk_as_member_of(cls.get(), " in a field initializer of '" + cls->get_name() + "'", [&] {
				for (const auto& [field_id, initializer] : cls->get_field_initializer_asts()) {
					if (!initializer) { continue; }
					if (!walk_expr(initializer)) { return false; }
					admitted_expressions.push_back(initializer);
					note_converting_construction(cls->get_field_declared_type(field_id), initializer, initializer.get(), slot_kind::declared);
				}
				return true;
			});
		}

		bool admit_constructor(const std::shared_ptr<script_class_definition>& cls, const std::shared_ptr<function_decl>& ctor, const ast_node* site) {
			if (!visited_constructors.insert(ctor.get()).second) { return true; }
			if (ctor->is_coroutine) {
				return fail(site, "coroutine constructor of class '" + cls->get_name() + "' is not allowed in a parallel body");
			}
			note_body(cls.get(), ctor);
			admitted_constructors.emplace_back(cls, ctor);
			const auto& parents = cls->get_parent_classes();
			std::vector<bool> named(parents.size(), false);
			const bool walked = walk_as_member_of(cls.get(), " in the constructor of '" + cls->get_name() + "'", [&] {
				if (!declare_parameters(*ctor)) { return false; }
				for (const auto& init : cls->effective_initializers(*ctor)) {
					if (init.value) {   // a field's member initializer
						if (!walk_expr(init.value)) { return false; }
						admitted_expressions.push_back(init.value);
						if (const auto field_id = sym->find(init.target)) { note_converting_construction(cls->get_field_declared_type(*field_id), init.value, init.value.get()); }
						continue;
					}
					for (const auto& arg : init.arguments) {
						if (!walk_expr(arg)) { return false; }
						admitted_expressions.push_back(arg);
					}
					if (init.target == "this") {
						note_constructor_argument_conversions(sym->intern(cls->get_name()), init.arguments);
						if (!admit_construction(sym->intern(cls->get_name()), cls, init.arguments.size(), ctor.get())) { return false; }
						continue;
					}
					for (size_t i = 0; i < parents.size(); ++i) {
						if (!parents[i] || (!(i == 0 && init.target == "super") && !initializer_names(init.target, parents[i]->get_name()))) { continue; }
						named[i] = true;
						note_constructor_argument_conversions(sym->intern(parents[i]->get_name()), init.arguments);
						if (!admit_host_construction(sym->intern(parents[i]->get_name()), init.arguments)) { return false; }
						if (!admit_construction(sym->intern(parents[i]->get_name()), parents[i], init.arguments.size(), ctor.get())) { return false; }
						break;
					}
				}
				for (const auto& d : ctor->body->declarations) {
					if (!walk_stmt(d)) { return false; }
				}
				return true;
			});
			if (!walked) { return false; }
			for (size_t i = 0; i < parents.size(); ++i) {
				if (parents[i] && !named[i] && !admit_construction(sym->intern(parents[i]->get_name()), parents[i], 0, ctor.get())) { return false; }
			}
			return admit_field_initializers(cls);
		}

		// Every class whose instance can die on a chunk that reaches cls: its chain's destructors, the classes its fields can
		// hold (a field of no declared type can hold any), and its subclasses (a slot of the class can hold one)
		bool admit_destructors(const class_definition* cls) {
			if (!cls || !visited_destructor_classes.insert(cls).second) { return true; }
			if (too_deep(nullptr)) { return false; }
			for (const class_definition* level : cls->construction_order()) {
				if (!level || !level->is_script_class()) { continue; }
				auto ast = static_cast<const script_class_definition*>(level)->get_destructor_ast();
				if (ast && std::find(destructor_levels.begin(), destructor_levels.end(), level) == destructor_levels.end()) {
					destructor_levels.push_back(level);
					note_body(level, ast);
					const bool walked = walk_as_member_of(level, " in the destructor of '" + level->get_name() + "'", [&] {
						for (const auto& d : ast->body->declarations) {
							if (!walk_stmt(d)) { return false; }
						}
						return true;
					});
					if (!walked) { return false; }
				}
				if (level->any_field_type([&](const type_info_ptr& field) { return !admit_destructors_of_type(field); })) { return false; }
			}
			for (const class_definition* held : cls->class_family()) {
				if (held->is_script_class() && !admit_destructors(held)) { return false; }
			}
			return true;
		}
		bool admit_destructors_of_type(const type_info_ptr& t) {
			if (!t || t->base_type == script_value_type::jai_any_type) {
				for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
					if (!admit_destructors(entry.second.get())) { return false; }
				}
				return true;
			}
			switch (t->base_type) {
			case script_value_type::jai_array_type:
			case script_value_type::jai_shared_ptr_type:
			case script_value_type::jai_weak_ptr_type:
				return admit_destructors_of_type(t->element_type());
			case script_value_type::jai_map_type:
				return admit_destructors_of_type(t->key_type()) && admit_destructors_of_type(t->value_type());
			case script_value_type::jai_object_type: {
				if (t->type_name.empty()) { return admit_destructors_of_type(nullptr); }
				auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(t->type_name));
				return !cls || admit_destructors(cls.get());
			}
			default:
				return true;
			}
		}

		// The barrier's fixed point: the body's constructions, the methods called on the chunk's objects (the element classes'
		// for an in-place statement, every constructed class's) and the destructors of every class whose instance can die on a
		// chunk, each of which can name more of the others
		bool admit_region_classes(const std::vector<const class_definition*>& element_classes, bool element_methods,
		                          const std::vector<type_info_ptr>& written_types, bool destructors) {
			std::vector<const class_definition*> classes;
			if (element_methods) { classes = element_classes; }
			if (region_body && !region_body->element_named) { standing_elements = element_classes; }
			auto note_class = [&](const class_definition* cls) {
				if (std::find(classes.begin(), classes.end(), cls) == classes.end()) { classes.push_back(cls); }
			};
			for (const class_definition* cls : captured_classes) { note_class(cls); }
			size_t levels_seen = 0;
			auto note_destructor_classes = [&] {
				for (; levels_seen < destructor_levels.size(); ++levels_seen) { note_class(destructor_levels[levels_seen]); }
			};
			if (destructors) {
				for (const class_definition* cd : element_classes) {
					if (!admit_destructors(cd)) { return false; }
				}
				for (const class_definition* cd : held_classes) {
					if (!admit_destructors(cd)) { return false; }
				}
				for (const type_info_ptr& t : written_types) {
					if (t && !admit_destructors_of_type(t)) { return false; }
				}
				note_destructor_classes();
			}
			if (region_body) {   // a resize from an untyped element, typed against each element class, or the element's against the range's type
				for (const auto& resize : region_body->element_resize_chains) {
					if (resize.members.empty()) {
						note_resized_class(range_element_type, resize.site);
						continue;
					}
					for (const class_definition* cls : element_classes) {
						type_info_ptr reached = cls->get_type_info();
						for (const uint64_t member : resize.members) { reached = field_type_of(reached, member); }
						note_resized_class(reached, resize.site);
					}
				}
			}
			size_t next = 0;
			for (;;) {
				for (; next < adm.constructions.size(); ++next) {
					const auto rec = adm.constructions[next];   // copy: admission appends
					if (rec.possible) { continue; }
					auto cls = constructor_class(rec.name_id);
					if (!cls) {
						return fail(rec.site, "call target '" + std::string(rec.name) + "' is not a function known at admission time");
					}
					adm.constructions[next].cls = cls.get();   // the record stands while the name constructs it (admission_graph_current)
					if (!admit_construction(rec.name_id, cls, rec.argc, rec.site)) { return false; }
					if (destructors && !admit_destructors(cls.get())) { return false; }
					note_class(cls.get());
					note_destructor_classes();
				}
				if (!admit_element_methods(classes, element_methods ? element_classes : std::vector<const class_definition*>{})) { return false; }
				note_destructor_classes();
				if (next == adm.constructions.size()) { break; }
			}
			return true;
		}
		// ===== Operators =====
		// Every class a region's objects can belong to (the element classes, the constructed ones, their fields' classes and their
		// subclasses, and with a C++ call in reach every registered class) gets a pin for each operator its chain binds: a script
		// operator whose overloads all pass the walk, a C++ operator as host methods are. A worker dispatches an operator only
		// through such a pin; an operator whose body the walk refuses stays unpinned, and dispatching it raises the walk's refusal.
		struct operator_request { const class_definition* cls = nullptr; uint64_t name_id = 0; const class_definition* owner = nullptr; bool script = false; };
		std::vector<operator_request> operator_pins;
		std::vector<parallel_method_pin_table::refusal> operator_refusals, method_refusals;   // a script operator or method whose trial refused, with what its use raises
		// a call of the region may not reach the method, whatever its receiver turns out to be (parallel_method_pin::asks)
		bool asks(const class_definition* cls, uint64_t name_id) const {
			return cls->chain_has_nonpublic() && std::any_of(adm.element_method_calls.begin(), adm.element_method_calls.end(), [&](const auto& call) {
				return !call.base && call.name_id == name_id && !member_access_allowed(cls, name_id, call.written_in); });
		}
		std::vector<uint64_t> refused_conversions;   // the classes a possible conversion constructs through a constructor whose walk refused
		bool tried_code = false;   // it holds what a trial admitted, which the region can do without
		std::vector<std::shared_ptr<admission_builder>> left_out;   // the trials whose walk passed and whose captured values refused them, asked again at each region
		// What a trial broke: the admission text, whose region prefix is not the worker's
		std::string violation() const {
			const size_t prefix_size = std::string_view(prefix).size() + 2;
			return adm.message.size() > prefix_size ? adm.message.substr(prefix_size) : adm.message;
		}
		// No call operator: a call of a field is judged as a method of that name, which tells nothing of what the operator does to its object
		std::vector<uint64_t> operator_names() {
			std::vector<uint64_t> ids;
			for (const char* op : { "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "==", "!=", "<", "<=", ">", ">=", "<=>", "~", "++", "--", "[]", "=",
			                        "to_string", "to_bool", "to_int", "to_float", "to_char", "hash" }) {
				const uint64_t id = sym->intern(op);
				ids.push_back(id);
				if (const uint64_t compound = engine_access::compound_operator_id(*eng, id)) { ids.push_back(compound); }
				if (const uint64_t reflected = engine_access::reflected_operator_id(*eng, id)) { ids.push_back(reflected); }
			}
			return ids;
		}
		std::vector<const class_definition*> operator_classes(const std::vector<const class_definition*>& element_classes, bool host_calls) {
			std::vector<const class_definition*> out;
			std::vector<const class_definition*> work(element_classes.begin(), element_classes.end());
			work.insert(work.end(), held_classes.begin(), held_classes.end());
			for (const auto& c : constructed_classes) { work.push_back(c.cls.get()); }
			for (const class_definition* c : destructor_levels) { work.push_back(c); }
			if (host_calls) { for_each_registered_class([&](const class_definition* cls) { work.push_back(cls); }); }
			bool every_script_class = false;
			auto note_type = [&](const type_info_ptr& t, auto&& self) -> void {
				if (!t || t->base_type == script_value_type::jai_any_type) { every_script_class = true; return; }
				switch (t->base_type) {
				case script_value_type::jai_array_type:
				case script_value_type::jai_shared_ptr_type:
				case script_value_type::jai_weak_ptr_type:
					self(t->element_type(), self);
					return;
				case script_value_type::jai_map_type:
					self(t->key_type(), self);
					self(t->value_type(), self);
					return;
				case script_value_type::jai_object_type: {
					if (t->type_name.empty()) { every_script_class = true; return; }
					if (auto cls = engine_access::get_class_registry(*eng).find_script_class(std::string(t->type_name))) { work.push_back(cls.get()); return; }
					const auto& host_classes = engine_access::get_class_registry(*eng).cpp_classes_;
					if (auto found = host_classes.find(std::string(t->type_name)); found != host_classes.end() && found->second) { work.push_back(found->second.get()); }
					return;
				}
				default:
					return;
				}
			};
			while (!work.empty()) {
				const class_definition* cls = work.back();
				work.pop_back();
				if (!cls || std::find(out.begin(), out.end(), cls) != out.end()) { continue; }
				out.push_back(cls);
				for (const class_definition* level : cls->construction_order()) {
					if (!level) { continue; }
					level->any_field_type([&](const type_info_ptr& field) { note_type(field, note_type); return false; });
				}
				for (const class_definition* held : cls->class_family()) { if (held->is_script_class()) { work.push_back(held); } }
				if (every_script_class) {
					every_script_class = false;
					for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) { if (entry.second) { work.push_back(entry.second.get()); } }
				}
			}
			return out;
		}
		// the overloads of a script operator walk as methods of the class that declares them; false: the walk refused one (a trial the
		// caller rolls back)
		bool admit_script_operator(const class_definition* declaring, uint64_t name_id) {
			const auto& table = declaring->script_method_overloads();
			const auto found = table.find(name_id);
			if (found == table.end()) { return false; }
			const std::string where = " in operator '" + std::string(sym->get_string(name_id)) + "' of '" + declaring->get_name() + "'";
			for (const auto& decl : found->second) {
				if (!decl || !decl->body || decl->is_coroutine) { return fail(decl.get(), "operator" + where + " cannot be pinned"); }
				if (!visited_methods.insert(decl.get()).second) { continue; }
				note_body(declaring, decl);
				const bool walked = walk_as_member_of(declaring, where, [&] {
					return_type = decl->return_type;
					if (!declare_parameters(*decl)) { return false; }
					collect_type(decl->return_type);
					for (const auto& d : decl->body->declarations) {
						if (!walk_stmt(d)) { return false; }
					}
					return true;
				});
				if (!walked) { return false; }
			}
			return true;
		}

		bool any_program_destructor() {
			for (const auto& entry : engine_access::get_class_registry(*eng).script_classes_) {
				const class_definition* cls = entry.second.get();
				if (cls && cls->has_method(cls->destructor_id(*eng))) { return true; }
			}
			return false;
		}

		bool walk_stmt(const statement_ptr& s) {
			if (!s) { return true; }
			if (too_deep(s.get())) { return false; }
			switch (s->get_type()) {
			case node_type::expression_stmt:
				return walk_expr(static_cast<expression_stmt*>(s.get())->expression);
			case node_type::expression_decl:
				return walk_expr(static_cast<expression_decl*>(s.get())->expression);
			case node_type::statement_decl:
				return walk_stmt(static_cast<statement_decl*>(s.get())->statement);
			case node_type::block_stmt: {
				auto* b = static_cast<block_stmt*>(s.get());
				scopes.emplace_back();
				for (const auto& d : b->declarations) {
					if (!walk_stmt(d)) { scopes.pop_back(); return false; }
				}
				scopes.pop_back();
				return true;
			}
			case node_type::if_stmt: {
				auto* n = static_cast<if_stmt*>(s.get());
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }
				note_operand_dispatch(n->condition, jai::detail::condition_dispatch(), n);
				return walk_expr(n->condition) && walk_stmt(n->then_statement) && walk_stmt(n->else_statement);
			}
			case node_type::while_stmt: {
				auto* n = static_cast<while_stmt*>(s.get());
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }
				note_operand_dispatch(n->condition, jai::detail::condition_dispatch(), n);
				return walk_expr(n->condition) && walk_stmt(n->body);
			}
			case node_type::for_stmt: {
				auto* n = static_cast<for_stmt*>(s.get());
				scopes.emplace_back();
				bool ok = walk_stmt(n->initializer);
				if (ok) { note_operand_dispatch(n->condition, jai::detail::condition_dispatch(), n); }
				ok = ok && walk_expr(n->condition) && walk_expr(n->update) && walk_stmt(n->body);
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }   // after the initializer declares the loop's locals
				scopes.pop_back();
				return ok;
			}
			case node_type::range_for_stmt: {
				auto* n = static_cast<range_for_stmt*>(s.get());
				if (n->is_reference && n->is_const && !proof_mode) {
					// const auto& over captured state reads it: each worker iterates its own copy (never a borrow, which names no storage)
					if (identifier_expr* root = enclosing_reference_root(n->container)) { touch_capture(root, false); }
				} else if (n->is_reference) {
					// By-ref iteration mutates elements in place - on captured state (a member of a captured object
					// included) that is a write, and on a worker's view it would silently diverge
					if (identifier_expr* root = proof_mode ? nullptr : captured_place(n->container, /*part=*/true)) {
						return fail(n, "cannot iterate captured state '" + std::string(root->name) +
						               "' by reference in a parallel body (captured reads are read-only)");
					}
					if (proof_mode && (global_rooted(n->container.get()) || !chain_root_identifier(n->container.get()))) {
						return fail(n, "iterating by reference reaches state the proof does not own");
					}
					// the loop variable names the element's own storage, and the walk follows no store through it: a by-value element is the copy
					if (!proof_mode && chain_root_is_element(n->container)) { adm.element_mutated = true; }
				}
				if (!walk_expr(n->container)) { return false; }
				if (!n->is_reference) { note_copied(n->container); }
				if (!proof_mode && n->element_type && !n->binds_map_entry && (!n->is_reference || n->is_const)) {
					adm.loop_elements.push_back(std::make_shared<binary_expr>(n->location, n->container, token(token_type::left_bracket, "[", n->location),
					                                                          std::make_shared<literal_expr>(n->location, script_value(script_int{ 0 }, eng))));
					note_lent(n->element_type, adm.loop_elements.back(), n);
				}
				if (n->variable_name_id == UINT64_MAX) { n->variable_name_id = sym->intern(n->variable_name); }
				collect_type(n->element_type);
				// the loop binds each element unconverted: the variable is primitive when the container's elements are
				local_info loop_var;
				if (proof_mode) {
					type_info_ptr ct = proof_chain_type(n->container.get());
					if (!builtin_container(ct)) { root_escaped = true; }   // a coroutine or an instance: iteration runs user code
					type_info_ptr et = !ct ? nullptr
					                 : ct->base_type == script_value_type::jai_array_type ? ct->element_type()
					                 : ct->base_type == script_value_type::jai_string_type ? ct : nullptr;
					loop_var = { n->element_type ? n->element_type : et, !n->is_reference && primitive_or_string(et) &&
					             (!n->element_type || primitive_or_string(n->element_type)) };
					loop_var.reference = true;   // the local proof never trusts a loop variable's storage to be its own
					if (!n->is_reference && !loop_var.primitive) { note_death(loop_var.type); }
				}
				if (!proof_mode && n->is_reference) {
					note_named(loop_var, n->container.get(), /*elements=*/true);
					loop_var.reads = reads_to(n->container.get());
				}
				if (!proof_mode) {
					const declared_value walked = declared_value_of(n->container.get());
					const bool map = walked.type && walked.type->base_type == script_value_type::jai_map_type;   // its loop names entries, whose halves the bindings read
					const type_info_ptr element = declared_or_null(n->element_type);
					loop_var.named = element ? declared_value{ element } : held_by_declaration(n->element_type, n->is_reference || n->binds_map_entry, n->is_const,
					                                                                           n->binds_map_entry ? walked : map ? declared_value{} : declared_element(walked));
				}
				scopes.emplace_back();
				declare(n->variable_name_id, loop_var);
				bool ok = walk_stmt(n->body);
				scopes.pop_back();
				return ok;
			}
			case node_type::return_stmt: {
				auto* n = static_cast<return_stmt*>(s.get());
				if (proof_mode && n->value && conversion_may_run_code(return_type, n->value)) { root_escaped = true; }
				if (value_roots && fn_depth == 0 && return_type && return_type->is_reference()) { root_escaped = true; }
				note_converting_construction(return_type, n->value, n, slot_kind::declared);
				return walk_expr(n->value);
			}
			case node_type::break_stmt:
			case node_type::continue_stmt:
			case node_type::fallthrough_stmt:
				return true;
			case node_type::switch_stmt: {
				auto* n = static_cast<switch_stmt*>(s.get());
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }
				if (!walk_expr(n->condition)) { return false; }
				for (const auto& c : n->cases) {
					if (!walk_expr(c->value)) { return false; }
					scopes.emplace_back();
					for (const auto& st : c->body) {
						if (!walk_stmt(st)) { scopes.pop_back(); return false; }
					}
					scopes.pop_back();
				}
				if (n->default_case) {
					scopes.emplace_back();
					for (const auto& st : n->default_case->body) {
						if (!walk_stmt(st)) { scopes.pop_back(); return false; }
					}
					scopes.pop_back();
				}
				return true;
			}
			case node_type::try_stmt: {
				auto* n = static_cast<try_stmt*>(s.get());
				if (!walk_stmt(n->try_block)) { return false; }
				scopes.emplace_back();
				if (!n->catch_var.empty()) { declare(sym->intern(n->catch_var)); }
				bool ok = walk_stmt(n->catch_block);
				scopes.pop_back();
				return ok;
			}
			case node_type::variable_decl: {
				auto* n = static_cast<variable_decl*>(s.get());
				// a static local is program state, which its declaration's first run writes
				if (n->is_static && n->slot_index != SIZE_MAX && !proof_mode) { return fail(n, "body writes enclosing state '" + std::string(n->name) + "'"); }
				if (n->name_id == UINT64_MAX) { n->name_id = sym->intern(n->name); }
				collect_type(n->type);
				collect_type(n->auto_literal_type);
				bool ok;
				identifier_expr* read_root = n->type.get() && n->type->is_reference() && n->is_const && !proof_mode ? enclosing_reference_root(n->initializer) : nullptr;
				// a proof's const T& writes nothing whatever it names: its declaration reads its initializer and, where the types differ,
				// holds the T a declaration of T makes, so it is walked as that declaration is
				const bool reads_as_value = proof_mode && n->is_const && n->type.get() && n->type->is_reference();
				if (read_root) {
					// const T& to captured state reads it: the worker binds its own copy (never a borrow, which names no storage)
					ok = walk_expr(n->initializer);
					touch_capture(read_root, false);
				} else if (reads_as_value) {
					ok = walk_expr(n->initializer);
					note_converting_construction(referent_type(n->type), n->initializer, n);
				} else if (n->type.get() && n->type->is_reference() && n->is_const && (!names_storage(n->initializer.get()) || binds_pinned_value(n->initializer))) {
					ok = walk_expr(n->initializer);   // const T& to a constant or to what a call or an operator hands back reads it
				} else if (n->type.get() && n->type->is_reference()) {
					// Reference declaration: the alias must root at worker-local storage
					ok = walk_target(n->initializer, "reference declaration", /*aliasing*/ true);
				} else {
					ok = walk_expr(n->initializer);
					note_converting_construction(n->type, n->initializer, n, slot_kind::declared);
				}
				if (!ok) { return false; }
				if (n->type.get() && n->type->is_reference() && n->is_const) { note_lent(n->type, n->initializer, n); }
				const type_info_ptr held = reads_as_value ? referent_type(n->type) : n->type;
				local_info info = typed_local(held);
				if (!proof_mode && n->type.get() && n->type->is_reference()) {
					note_named(info, n->initializer.get());
					info.reads = reads_to(n->initializer.get());
				}
				if (!proof_mode) { info.named = held_by_declaration(held, held && held->is_reference(), n->is_const, declared_value_of(n->initializer.get())); }
				if (proof_mode) {
					const bool reference = !reads_as_value && n->type.get() && n->type->is_reference();
					if (!reference && conversion_may_run_code(held, n->initializer)) { root_escaped = true; }
					if (reference) { info = {}; info.reference = true; info.referent = referent_type(n->type); }
					else if (!n->type && n->initializer && !maybe_object(n->initializer)) { info.primitive = true; }   // auto locks to its primitive initializer
					if (!reference && !info.primitive) { note_death(held); }   // the local, or the T a const reference may hold, dies with its block
				}
				declare(n->name_id, info);
				return true;
			}
			case node_type::destructuring_decl: {
				auto* n = static_cast<destructuring_decl*>(s.get());
				if (!walk_expr(n->initializer)) { return false; }
				note_copied(n->initializer);
				local_info binding;
				binding.reference = true;   // a structured binding may name a part of its source
				for (const auto& [name, id] : n->names) { declare(id, binding); }
				return true;
			}
			case node_type::function_decl:
				return fail(s.get(), "function declarations are not allowed in a parallel body");
			case node_type::namespace_decl:
				return fail(s.get(), "namespace declarations are not allowed in a parallel body");
			case node_type::enum_decl:
				return fail(s.get(), "enum declarations are not allowed in a parallel body");
			case node_type::include_decl:
			case node_type::import_decl:
				return fail(s.get(), "include/import is not allowed in a parallel body");
			case node_type::parallel_for_stmt:
				return fail(s.get(), "a nested parallel_for is not allowed in a parallel body (the outer loop's iterations already run in parallel: write the inner loop as for)");
			case node_type::extern_decl:
				return fail(s.get(), "extern declarations are not allowed in a parallel body");
			default:
				return fail(s.get(), "statement is not allowed in a parallel body");
			}
		}

		// A binary operator's operand. A captured handle compared with null is asked whether it names an object, which copies no handle
		bool walk_compared(const expression_ptr& e, token_type op, const expression_ptr& other) {
			const bool null_test = (op == token_type::equal_equal || op == token_type::bang_equal) && other && other->get_type() == node_type::literal_expr &&
			                       static_cast<const literal_expr*>(other.get())->value.is_null();
			identifier_expr* captured = null_test && e && e->get_type() == node_type::identifier_expr ? enclosing_root(e) : nullptr;
			if (!captured) { return walk_expr(e); }
			touch_capture(captured, false);
			return true;
		}
		bool walk_expr(const expression_ptr& e) {
			if (!e) { return true; }
			if (too_deep(e.get())) { return false; }
			switch (e->get_type()) {
			case node_type::literal_expr:
				return true;
			case node_type::identifier_expr: {
				auto* n = static_cast<identifier_expr*>(e.get());
				if (is_element_symbol(n)) { note_element_whole(n, e.get() != chain_interior); if (proof_mode && !value_roots) { root_escaped = true; } }
				if (is_local(n)) { note_const_ref_whole(n->symbol_id); return true; }
				if (self_field(n)) { note_bare_property(n); return true; }   // element-rooted field read
				if (method_class && !n->binding.global_qualified && method_class->defines_method(n->symbol_id)) {
					return fail(n, "method '" + std::string(n->name) + "' cannot be captured as a value in a parallel body");
				}
				// Captured read (whole-value use): the barrier classifies and provisions
				// it per worker; writes to it are rejected at walk_target / the wall
				touch_capture(n, false);
				if (std::find(object_arguments.begin(), object_arguments.end(), n) == object_arguments.end()) { note_bare_capture(n); }
				return true;
			}
			case node_type::binary_expr: {
				auto* n = static_cast<binary_expr*>(e.get());
				if (proof_mode) {
					if (n->op.type == token_type::left_bracket) {
						if (!builtin_container(proof_chain_type(n->left.get())) || maybe_object(n->right)) { root_escaped = true; }
					} else if (maybe_object(n->left) || maybe_object(n->right)) {
						root_escaped = true;
					}
				}
				if (n->op.type == token_type::left_bracket) {
					note_subscript(n);
				} else {
					note_operand_dispatch(n->left, jai::detail::binary_operand_dispatch(n->op.type, true, may_be_text(n->right.get())), n, false, n->right.get());
					note_operand_dispatch(n->right, jai::detail::binary_operand_dispatch(n->op.type, false, may_be_text(n->left.get())), n, false, n->left.get());
				}
				if (n->op.type == token_type::equal_equal || n->op.type == token_type::bang_equal) { note_right_equality(n->right, storage_type(n->left.get()), n, n->left.get()); }
				std::array<jai::detail::const_step, 6> steps{};
				for (size_t i = 0, count = jai::detail::const_binary_steps(n->op.type, steps); i < count; ++i) {
					if (!steps[i].beside_text) { note_operand_argument((steps[i].right ? n->right : n->left).get(), { steps[i].name }, steps[i].right ? n->left : n->right); }
				}
				if (n->op.type == token_type::left_bracket) {
					// Subscript READ rooted at an enclosing name: the borrow-eligible
					// capture shape (raw element reads through the region borrow)
					if (n->left && n->left->get_type() == node_type::identifier_expr) {
						auto* root = static_cast<identifier_expr*>(n->left.get());
						if (!is_local(root) && !self_field(root)) {
							touch_capture(root, true, n->right.get());
							return walk_expr(n->right);
						}
						if (const_ref_local(root)) { return walk_expr(n->right); }
					}
					if (identifier_expr* field = static_field_root(n->left.get())) {
						touch_capture(field, true, n->right.get());
						return walk_expr(n->right);
					}
					if (proof_mode && chain_root_is_element(e)) { return proof_chain_value(e); }
					note_value_element_read(e.get());
					return walk_chain_interior(n->left) && walk_expr(n->right);
				}
				return walk_compared(n->left, n->op.type, n->right) && walk_compared(n->right, n->op.type, n->left);
			}
			case node_type::unary_expr: {
				auto* n = static_cast<unary_expr*>(e.get());
				if (n->op.type == token_type::plus_plus || n->op.type == token_type::minus_minus) {
					if (proof_mode && chain_root_is_element(n->operand)) { root_escaped = true; }   // a user operator could run on the referent
					if (proof_mode && store_may_run_code(n->operand, nullptr, true)) { root_escaped = true; }
					check_local_write(n->operand.get(), true);
					note_replaced(n->operand.get());
					return walk_target(n->operand, "increment/decrement");
				}
				if (proof_mode && maybe_object(n->operand)) { root_escaped = true; }
				note_operand_dispatch(n->operand, jai::detail::unary_operand_dispatch(n->op.type), n);
				return walk_expr(n->operand);
			}
			case node_type::assignment_expr: {
				auto* n = static_cast<assignment_expr*>(e.get());
				if (proof_mode && n->op.type != token_type::equal && chain_root_is_element(n->target)) { root_escaped = true; }
				if (proof_mode && store_may_run_code(n->target, n->value, n->op.type != token_type::equal)) { root_escaped = true; }
				check_local_write(n->target.get(), true);
				note_replaced(n->target.get());
				if (const token_type op = jai::detail::compound_base(n->op.type); op == token_type::equal) {
					note_store_conversions(n->target.get(), n->value, n);
				} else {
					note_operand_dispatch(n->value, jai::detail::binary_operand_dispatch(op, false, may_be_text(n->target.get())), n);
					const std::string binary = jai::detail::binary_op_name(op);
					if (!proof_mode && maybe_object(n->target)) {
						const uint64_t id = sym->intern(binary);
						note_operator_use(n->target.get(), id, engine_access::compound_operator_id(*eng, id));
					}
					note_operand_argument(n->target.get(), { binary, binary + "=" }, n->value, sym->intern(binary + "="));
				}
				return walk_target(n->target, "assignment") && walk_expr(n->value);
			}
			case node_type::call_expr:
				return walk_call(static_cast<call_expr*>(e.get()));
			case node_type::member_expr: {
				if (proof_mode && chain_root_is_element(e)) { return proof_chain_value(e); }
				if (proof_mode && global_rooted(e.get()) && proof_chain_type(e.get())) { return walk_chain_indexes(e.get()); }   // a serial proof reads program state in place: no accessor, no write
				auto* m = static_cast<member_expr*>(e.get());
				if (pinned_value_read(m)) { return true; }
				if (identifier_expr* field = static_field_root(m)) {
					touch_capture(field, false);
					note_bare_capture(field);
					return true;
				}
				note_value_element_read(m);
				return walk_local_member_chain(m, "member access");
			}
			case node_type::lambda_expr:
				return fail(e.get(), "lambdas are not allowed in a parallel body");
			case node_type::new_expr: {
				// Name n(args), Name n; and new Name(args): a script class's construction, walked at the barrier
				auto* n = static_cast<new_expr*>(e.get());
				// array<T>(), map<K, V>() and weak_ptr<T>(x) run no code of a class: the value is the chunk's own, and a weak_ptr counts
				// on the object its argument holds, which the argument's own walk judges
				if (!proof_mode && n->type && (n->type->base_type == script_value_type::jai_array_type || n->type->base_type == script_value_type::jai_map_type ||
				                               n->type->base_type == script_value_type::jai_weak_ptr_type)) {
					collect_type(n->type);
					for (const auto& a : n->arguments) {
						if (!walk_expr(a)) { return false; }
						note_copied(a);
					}
					return true;
				}
				const type_info_ptr named = n->type && n->type->base_type == script_value_type::jai_shared_ptr_type ? n->type->element_type() : n->type;
				const uint64_t name_id = !proof_mode && class_type(named) ? sym->intern(named->type_name) : UINT64_MAX;
				if (name_id == UINT64_MAX || !constructor_class(name_id)) {
					return fail(e.get(), "'" + (!n->type ? std::string("var") : n->type->type_name.empty() ? n->type->to_string() : std::string(n->type->type_name)) +
					                     "' is not a type a parallel body constructs (a class, an array, a map or a weak_ptr)");
				}
				collect_type(n->type);
				collect_type(named);
				adm.constructions.push_back({ name_id, sym->get_string(name_id), n->arguments.size(), e.get() });
				note_constructor_argument_conversions(name_id, n->arguments);
				note_value_element_arguments(n->arguments, [&](size_t i) { return constructor_writes_argument(constructor_class(name_id), i); });
				if (!admit_host_construction(name_id, n->arguments)) { return false; }
				for (const auto& a : n->arguments) {
					if (!walk_expr(a)) { return false; }
				}
				return true;
			}
			case node_type::this_expr:
				if (method_class) { return true; }   // self IS the chunk-exclusive element
				return fail(e.get(), "'this' is not allowed in a lambda a parallel body calls");
			case node_type::super_expr:
				return fail(e.get(), "'super' is not allowed in a parallel body");
			case node_type::ternary_expr: {
				auto* n = static_cast<ternary_expr*>(e.get());
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }
				note_operand_dispatch(n->condition, jai::detail::condition_dispatch(), n);
				return walk_expr(n->condition) && walk_expr(n->then_expression) && walk_expr(n->else_expression);
			}
			case node_type::array_literal_expr: {
				auto* n = static_cast<array_literal_expr*>(e.get());
				for (const auto& el : n->elements) {
					if (!walk_expr(el)) { return false; }
					note_copied(el);
				}
				return true;
			}
			case node_type::map_literal_expr: {
				auto* n = static_cast<map_literal_expr*>(e.get());
				for (const auto& kv : n->entries) {
					if (!walk_expr(kv.first) || !walk_expr(kv.second)) { return false; }
					note_copied(kv.first);
					note_copied(kv.second);
				}
				return true;
			}
			case node_type::throw_expr:
				if (proof_mode && maybe_object(static_cast<throw_expr*>(e.get())->value)) { root_escaped = true; }   // the thrown copy dies where it is caught
				return walk_expr(static_cast<throw_expr*>(e.get())->value);
			case node_type::cast_expr: {
				auto* n = static_cast<cast_expr*>(e.get());
				// a conditional's arm where a reference may bind reads as a value here; a T& it binds is checked where it binds
				if ((n->binding_ref && !proof_mode) || n->type_value) { return walk_expr(n->operand); }   // a type argument reads no operand
				if (binds_this(n)) { return walk_expr(n->operand); }   // a T& method's `return this;`
				if (n->by_reference) { return fail(e.get(), "cast<T&> is not allowed in a parallel body"); }
				if (proof_mode && conversion_may_run_code(n->target, n->operand)) { root_escaped = true; }
				note_converting_construction(n->target, n->operand, n);
				note_death(n->target);   // the cast's value is a temporary
				return walk_expr(n->operand);
			}
			case node_type::yield_expr:
				return fail(e.get(), "yield is not allowed in a parallel body");
			case node_type::include_expr:
				return fail(e.get(), "include is not allowed in a parallel body");
			case node_type::import_expr:
				return fail(e.get(), "import is not allowed in a parallel body");
			default:
				return fail(e.get(), "expression is not allowed in a parallel body");
			}
		}

		// The method's own object bound by reference: `return this;` of a T& method, `T& self = this;`
		bool binds_this(const cast_expr* n) const { return n->by_reference && !proof_mode && n->operand->get_type() == node_type::this_expr; }

		// Whether an expression, or the value its members and subscripts are taken of, is a name, this or a conditional: storage the walk
		// judges by its spelling, where any other expression makes or hands back a value
		static bool names_storage(const expression* e) {
			while (e) {
				if (e->get_type() == node_type::member_expr && !static_cast<const member_expr*>(e)->is_static) {
					e = static_cast<const member_expr*>(e)->object.get();
				} else if (e->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(e)->op.type == token_type::left_bracket) {
					e = static_cast<const binary_expr*>(e)->left.get();
				} else {
					break;
				}
			}
			switch (e ? e->get_type() : node_type::identifier_expr) {
			case node_type::ternary_expr:   // a value where a side is one
				return names_storage(static_cast<const ternary_expr*>(e)->then_expression.get()) && names_storage(static_cast<const ternary_expr*>(e)->else_expression.get());
			case node_type::call_expr: case node_type::new_expr: case node_type::binary_expr: case node_type::unary_expr: case node_type::literal_expr:
				return false;
			default:
				return true;
			}
		}

		// A value the body makes and owns: a construction, a literal, or a call of a script function that returns by value (one
		// returning T& may name enclosing state)
		bool makes_temporary(const expression* e) {
			switch (e->get_type()) {
			case node_type::new_expr: case node_type::array_literal_expr: case node_type::map_literal_expr: case node_type::literal_expr:
				return true;
			case node_type::call_expr: {
				const auto* call = static_cast<const call_expr*>(e);
				if (!call->callee) { return false; }
				if (call->callee->get_type() == node_type::identifier_expr) {
					const auto* callee = static_cast<const identifier_expr*>(call->callee.get());
					if (is_local(callee) || (method_class && !callee->binding.global_qualified && method_class->defines_method(callee->symbol_id))) { return false; }
					if (primitive_ctor_name(callee->name) || constructor_class(callee->symbol_id) != nullptr) { return true; }
				} else if (constructor_class(qualified_name(call->callee.get()))) {
					return true;
				}
				const script_callable* payload = script_callee(call);
				return payload && every_result(*payload, call->arguments.size(), [](const type_info_ptr& t) { return !(t && t->is_reference()); });
			}
			default:
				return false;
			}
		}

		// The expression the parser bound as a reference (an lvalue conditional's arm, an assignment's target): what the user wrote
		static const expression_ptr& implicit_reference_operand(const expression_ptr& e) {
			const expression_ptr* result = &e;
			while (*result && (*result)->get_type() == node_type::cast_expr && static_cast<const cast_expr*>(result->get())->implicit_ref) {
				result = &static_cast<const cast_expr*>(result->get())->operand;
			}
			return *result;
		}

		// Stores and reference bindings must root at worker-local storage. These are the
		// statically-FREE write rejections (early diagnostics for the runtime write
		// wall): a store or alias rooted at an enclosing name errors here with position.
		bool walk_target(const expression_ptr& t, const char* what, bool aliasing = false) {
			if (!t) { return fail(nullptr, std::string(what) + " target missing"); }
			if (!aliasing) { note_written_through(t.get(), t->get_type() == node_type::member_expr ? member_expr::k_part_written : member_expr::k_written); }   // an object refuses its member's store itself
			switch (t->get_type()) {
			case node_type::identifier_expr: {
				auto* n = static_cast<identifier_expr*>(t.get());
				if (is_element_symbol(n)) { note_element_whole(n); if (proof_mode && aliasing) { root_escaped = true; } }   // replaced: the old element releases every handle
				if (loop_variable_position(n) != SIZE_MAX) { note_loop_variable_write(n); }   // the body's own: a callee's local of the same name is its own
				if (is_local(n)) { note_const_ref_whole(n->symbol_id); return true; }
				// a field of the object the method runs on: the element's is chunk-exclusive, a captured object's writes are the barrier's
				if (!(aliasing && proof_mode) && self_field(n)) { note_bare_property(n); return true; }
				if (value_roots && fn_depth == 0 && !aliasing) { return true; }   // the loop body's own write: check_local_write judged where it lands
				if (aliasing) { return fail(n, captured_reference_refused(what, n->name)); }
				return fail(n, "body writes enclosing state '" + std::string(n->name) + "'");
			}
			case node_type::binary_expr: {
				auto* n = static_cast<binary_expr*>(t.get());
				if (n->op.type == token_type::left_bracket) {
					if (!own_subscript(n, what, aliasing)) { return false; }
					note_key(n);
					// out[i] with out an enclosing name and i a loop variable: a disjoint index write (adm.index_writes)
					const size_t index_param = aliasing ? SIZE_MAX : loop_variable_position(n->right.get());
					if (index_param != SIZE_MAX && n->left && n->left->get_type() == node_type::identifier_expr) {
						auto* root = static_cast<identifier_expr*>(n->left.get());
						if (!is_local(root) && !is_element_symbol(root) && !self_field(root)) {
							touch_capture(root, false, n->right.get());
							adm.index_writes.push_back({ root->symbol_id, root->name, index_param, t.get() });
							return true;
						}
					}
					if (proof_mode && chain_root_is_element(t)) { adm.element_mutated = true; }
					return walk_target(n->left, what, aliasing) && walk_expr(n->right);
				}
				return walk_handed_place(t, t.get(), what, aliasing, " target is not allowed in a parallel body");
			}
			case node_type::member_expr: {
				// A member store, or a reference bound to a member, roots at the element or a worker-local value (a store into the
				// transform's private copy is legal and invisible); an enclosing-rooted chain fails inside
				if (aliasing && proof_mode) { return fail(t.get(), "a reference to a member escapes the proof"); }
				if (identifier_expr* field = static_field_root(t.get())) {
					if (aliasing) { return fail(t.get(), captured_reference_refused(what, field->name)); }
					return fail(t.get(), "body writes enclosing state '" + std::string(field->name) + "'");
				}
				if (aliasing) {
					const identifier_expr* root = chain_root_identifier(t.get());
					if (root && !is_local(root) && !self_field(root)) { return fail(root, captured_reference_refused(what, root->name)); }
				}
				if (chain_root_is_element(t)) { adm.element_mutated = true; }
				return walk_local_member_chain(static_cast<member_expr*>(t.get()), aliasing ? what : "member store", aliasing);
			}
			case node_type::ternary_expr: {
				// an lvalue conditional: the store or the reference names the storage of the arm it picks, each held to the rules
				auto* n = static_cast<ternary_expr*>(t.get());
				if (proof_mode && maybe_object(n->condition)) { root_escaped = true; }
				return walk_expr(n->condition) && walk_target(implicit_reference_operand(n->then_expression), what, aliasing) &&
				       walk_target(implicit_reference_operand(n->else_expression), what, aliasing);
			}
			case node_type::cast_expr:
				if (static_cast<cast_expr*>(t.get())->implicit_ref) { return walk_target(implicit_reference_operand(t), what, aliasing); }
				if (aliasing && binds_this(static_cast<cast_expr*>(t.get()))) { return walk_expr(static_cast<cast_expr*>(t.get())->operand); }   // named as a field of it is
				return fail(t.get(), std::string(what) + " target is not allowed in a parallel body");
			case node_type::assignment_expr:
				// (a = b) = c and ++a = c store through the assignment's own target, which its walk holds to the rules
				if (!static_cast<assignment_expr*>(t.get())->yields_reference) { return fail(t.get(), std::string(what) + " target is not allowed in a parallel body"); }
				return walk_expr(t) && (!aliasing || walk_target(implicit_reference_operand(static_cast<assignment_expr*>(t.get())->target), what, aliasing));
			case node_type::unary_expr: case node_type::call_expr:
				return walk_handed_place(t, t.get(), what, aliasing, " target is not allowed in a parallel body");
			default:
				return fail(t.get(), std::string(what) + " target is not allowed in a parallel body");
			}
		}

		// Whether the T& a call or an operator hands back is a script's or a container's element (s.at(x), s + 1, s.pixels.back()), whose
		// place its body or its receiver tells: what a C++ method hands back may be anything
		bool hands_told_place(const expression* e) {
			const auto* call = e->get_type() == node_type::call_expr ? static_cast<const call_expr*>(e) : nullptr;
			if (call && !call->callee) { return false; }
			const jai::detail::result_method run = jai::detail::method_of_result(e);
			bool script = false;
			for_each_reference_callee(e, [&](const std::vector<parameter>&, const statement_ptr&, const std::shared_ptr<environment>&, const class_definition*) { script = true; });
			if (!run.receiver || run.name == "()") { return script; }
			const type_info_ptr held = store_slot_type(const_cast<expression*>(run.receiver));
			if (builtin_container(held)) { return element_handing_receiver(e) != nullptr; }
			const class_definition* cls = class_type(held) ? engine_access::get_class_registry(*eng).find_script_class(held->type_name).get() : receiver_class(run.receiver);
			const uint64_t name_id = sym->intern(run.name);
			bool host = false;
			for_each_registered_class([&](const class_definition* level) {
				host = host || (host_method_owner(level, name_id) && (!cls || level == cls || level->derives_from(cls) || cls->derives_from(level)));
			});
			return !host && (script || element_handing_receiver(e));
		}
		bool refuse_place(const identifier_expr* root, const char* what, bool aliasing) {
			return fail(root, aliasing ? captured_reference_refused(what, root->name) : "body writes enclosing state '" + std::string(root->name) + "'");
		}
		// A store or a reference through a subscript: a class's operator[] may hand back enclosing state. The container is judged with the chain
		bool own_subscript(const binary_expr* b, const char* what, bool aliasing) {
			if (proof_mode) { return true; }
			const identifier_expr* const root = first_captured(b->location, [&](const auto& visit) { for_each_callee_root(b, { &b->right, 1 }, visit); });
			return !root || refuse_place(root, what, aliasing);
		}
		// A store or a reference through what a call or an operator hands back: the body's own unless it may name enclosing state (captured_place). site:
		// the whole target, for a call whose place nothing tells
		bool walk_handed_place(const expression_ptr& e, const expression* site, const char* what, bool aliasing, const char* refusal) {
			if (proof_mode || (e->get_type() != node_type::call_expr && !jai::detail::method_of_result(e.get()).receiver)) { return fail(site, what + std::string(refusal)); }
			element_declared_types = true;
			const identifier_expr* const root = captured_place(e);
			const bool told = root || hands_told_place(e.get());
			element_declared_types = false;
			if (root) { return refuse_place(root, what, aliasing); }
			return told ? walk_expr(e) : fail(site, what + std::string(refusal));
		}

		// The members of an overload set a call of argc arguments can select. False: no set a worker can hold (a member that is a coroutine,
		// a namespace whose miss may fall to the static method of a class of its name), nor one a proof looks into
		bool selectable_members(const script_callable& payload, size_t argc, std::vector<std::shared_ptr<script_defined_function>>& into) const {
			if (proof_mode || payload.kind != script_callable::kind_type::overload_set || !payload.overloads()) { return false; }
			const function_overload_set& set = *payload.overloads();
			if (set.home.space && engine_access::get_global_environment(*eng)->get_value_ptr(set.home.class_var)) { return false; }
			for (size_t i = 0; i < set.members.size(); ++i) {
				if (!arity_accepts(set.members[i]->parameters(), argc)) { continue; }
				const script_callable* member = payload_from_function_value(set.values[i]);
				if (!member || member->kind != script_callable::kind_type::function || !member->fn || !member->fn->body) { return false; }
				into.push_back(member->fn);
			}
			return true;
		}
		// A call of a script function: the name its worker's copy is found by, in the scope the walk found it in (space_id: called as N::f).
		// Of an overload set every member the call can select is held to the rules
		bool walk_script_call(call_expr* call, const ast_node* site, const std::string& callee_name, const script_callable& payload, uint64_t name_id,
		                      const std::shared_ptr<environment>& scope, uint64_t space_id) {
			std::vector<std::shared_ptr<script_defined_function>> members;
			if (payload.kind == script_callable::kind_type::function && payload.fn) {
				members.push_back(script_defined_function::environment_form(payload.fn, eng));
				if (!admit_function(members.front(), name_id, root_param::none, site, scope, space_id)) { return false; }
			} else {
				if (!selectable_members(payload, call->arguments.size(), members)) { return fail(site, "call target '" + callee_name + "' is not a plain function"); }
				if (!note_callee(adm.script_functions, nullptr, name_id, space_id, scope, site, payload.overloads())) { return false; }
				for (const auto& member : members) { if (!walk_function(member, root_param::none)) { return false; } }
			}
			const auto forwarded_before = static_cast<std::ptrdiff_t>(forwarded_arguments.size());
			for (const auto& member : members) { if (!hold_arguments(call, member, callee_name)) { return false; } }
			for (const auto& a : call->arguments) {
				const auto forwarded = std::count(forwarded_arguments.begin() + forwarded_before, forwarded_arguments.end(), a.get());
				if ((members.empty() || static_cast<size_t>(forwarded) < members.size()) && !walk_expr(a)) { return false; }
			}
			return true;
		}
		// The call's arguments against one function it can select; those whose touch is recorded here join forwarded_arguments
		bool hold_arguments(call_expr* call, const std::shared_ptr<script_defined_function>& callee_fn, const std::string& callee_name) {
			note_death(callee_fn->return_type);   // the call's result is a temporary
			// A non-const by-ref parameter receiving captured state is a write channel (the callee may store through it):
			// refused statically. A const T& one is a captured read, a subscript read when the callee only subscripts it
			const auto& params = callee_fn->parameters();
			if (!admit_reference_defaults(params, call->arguments.size(), callee_fn->body.get(), callee_name, function_scope(*callee_fn), { static_class_of(*callee_fn), nullptr })) { return false; }
			for (size_t i = 0; i < call->arguments.size() && i < params.size(); ++i) {
				if (proof_mode && !params[i].is_reference && conversion_may_run_code(params[i].type, call->arguments[i])) { root_escaped = true; }
				if (proof_mode && !params[i].is_reference && forwards_root(callee_fn, i, call->arguments[i].get())) { forwarded_arguments.push_back(call->arguments[i].get()); }
				if (!params[i].is_reference) {
					note_converting_construction(params[i].type, call->arguments[i], call->arguments[i].get());
					continue;
				}
				if (params[i].is_const) { note_lent(params[i].type, call->arguments[i], call->arguments[i].get()); }
				if (const size_t use = proof_mode ? SIZE_MAX : dispatch_use_index(callee_fn->body.get(), i); use != SIZE_MAX) { hand_to_use(call->arguments[i].get(), use); }
				if (proof_mode && params[i].is_const) {   // a proof's const T& parameter reads its argument: the copy's rules, less the copy
					if (conversion_may_run_code(referent_type(params[i].type), call->arguments[i])) { root_escaped = true; }
					if (forwards_root(callee_fn, i, call->arguments[i].get())) { forwarded_arguments.push_back(call->arguments[i].get()); }
					continue;
				}
				const expression* arg = call->arguments[i].get();
				const bool const_ref = !proof_mode && params[i].is_const;
				// a class's code calls its own statics by names the parameter's analysis takes for the program's
				if (!proof_mode && !params[i].is_const && (static_class_of(*callee_fn) || !ref_parameter_takes_temporary(*eng, params, callee_fn->body.get(), i, true))) {
					note_loop_variable_reference_argument(call->arguments[i]);
				}
				if (identifier_expr* root = const_ref ? enclosing_reference_root(call->arguments[i]) : captured_place(call->arguments[i])) {
					if (!const_ref) {
						const bool reads_only = !proof_mode && ref_parameter_takes_temporary(*eng, params, callee_fn->body.get(), i, true);
						return fail(root, proof_mode ? "argument passes enclosing state '" + std::string(root->name) + "' by reference (captured reads are read-only)"
						                             : reference_argument_refusal(root->name, params[i], callee_name, reads_only));
					}
					if (arg == root) {
						const size_t use = const_ref_use_index(callee_fn->body.get(), i);
						touch_capture(root, use != SIZE_MAX);
						if (!binds_object(params, i)) { note_bare_capture(root); }
						if (use != SIZE_MAX) { const_ref_touches.emplace_back(static_cast<size_t>(&capture_of(root) - adm.captures.data()), use); }
						forwarded_arguments.push_back(arg);
					}
					continue;
				}
				if (const_ref && const_ref_local(arg)) {
					if (const size_t use = const_ref_use_index(callee_fn->body.get(), i); use != SIZE_MAX) {
						const_ref_forwards.emplace_back(local(static_cast<const identifier_expr*>(arg)->symbol_id)->const_ref_use, use);
						forwarded_arguments.push_back(arg);
						continue;
					}
				}
				// A callee that writes through the parameter writes the argument's place
				if (proof_mode && !ref_parameter_takes_temporary(*eng, params, callee_fn->body.get(), i, true)) {
					const expression* arg = call->arguments[i].get();
					if (!chain_root_identifier(arg) || global_rooted(arg)) { return fail(arg, "argument passes state the proof does not own to a writing reference parameter"); }
					if (chain_root_is_element(call->arguments[i])) { adm.element_mutated = true; }
					else { check_local_write(arg, false, true); }
				}
			}
			return true;
		}
		// The path a static member names, interned (a::Color); UINT64_MAX for any other expression
		uint64_t qualified_name(const expression* e) const {
			const std::string path = e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static ? static_namespace_path(e) : std::string();
			return path.empty() ? UINT64_MAX : sym->intern(path);
		}
		bool admit_host_construction(uint64_t name_id, const std::vector<expression_ptr>& arguments) {
			const auto cls = proof_mode ? nullptr : constructor_class(name_id);
			if (cls && cls->is_script_class()) { note_written_arguments(arguments, [&](size_t i) { return constructor_writes_argument(cls, i); }); }
			return !cls || cls->is_script_class() || admit_host_writes(host_function_writes(cls->get_name(), places(arguments)), arguments);
		}
		bool walk_construction(const call_expr* call, uint64_t name_id, const ast_node* site) {
			adm.constructions.push_back({ name_id, sym->get_string(name_id), call->arguments.size(), site });
			note_constructor_argument_conversions(name_id, call->arguments);
			note_value_element_arguments(call->arguments, [&](size_t i) { return constructor_writes_argument(constructor_class(name_id), i); });
			if (!admit_host_construction(name_id, call->arguments)) { return false; }
			for (const auto& a : call->arguments) {
				if (!walk_expr(a)) { return false; }
			}
			return true;
		}
		// super::name(...) in class code runs the base's method on this object: pinned by the base, and what that method calls on its this
		// is judged for the classes the object can be of. A pure one's arguments run, and it yields its default (call_expr::pure_super)
		bool walk_super_call(call_expr* call, member_expr* m) {
			const class_definition* const base = method_class && !proof_mode ? method_class->parent_ptr() : nullptr;
			if (!base) { return walk_expr(m->object); }
			if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
			if (!call->pure_super) { collect_element_method(m->member_id, m->member, m, call, nullptr, base); }
			else if (call->pure_default && !walk_expr(call->pure_default)) { return false; }
			for (const auto& a : call->arguments) {
				if (!walk_expr(a)) { return false; }
			}
			return true;
		}
		JAI_NOINLINE bool walk_call(call_expr* call) {
			// Builtin container/string METHOD call: receiver expression walks under the
			// normal rules (so it roots at worker-local or captured values); the method
			// itself comes from the shared registry both backends use.
			if (call->callee && call->callee->get_type() == node_type::member_expr) {
				auto* m = static_cast<member_expr*>(call->callee.get());
				if (m->object && m->object->get_type() == node_type::super_expr) { return walk_super_call(call, m); }
				if (m->is_static) {
					// math:: intrinsics are value functions
					const jai::detail::math_fn fn = jai::detail::math_intrinsic_for_call(m);
					if (fn != jai::detail::math_fn::none) {
						for (const auto& a : call->arguments) {
							if (proof_mode && maybe_object(a)) { root_escaped = true; }
							if (!walk_expr(a)) { return false; }
						}
						return true;
					}
					const std::string path = proof_mode ? std::string() : static_namespace_path(m->object.get());
					const bool declared = !path.empty() && declared_in_namespace(sym->intern(path), sym->intern(m->member));
					if (!proof_mode && m->object) {
						// a host namespace entry (web::url_encode, jai::permissions::is_enabled) not marked serial: each worker calls its own
						// copy, pinned at the barrier under the namespace's path
						const std::string& space = path;
						if (!space.empty() && !declared && namespace_host_entry(*eng, space, m->member)) {
							const std::string qualified = space + "::" + std::string(m->member);
							if (const parallel_mark mark = engine_access::host_function_mark(*eng, qualified); mark != parallel_mark::parallel) {
								const bool constructs = engine_access::get_class_registry(*eng).cpp_classes_.count(qualified) != 0;
								return fail(m, constructs ? "C++ class '" + qualified + "' has a constructor " + parallel_mark_refusal(mark, "constructed")
								                          : "host function '" + qualified + "' is " + parallel_mark_refusal(mark, "called"));
							}
							const uint64_t space_id = pinned_space(m, space);
							if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
							adm.static_calls.push_back({ space_id, m->member_id });
							if (!admit_host_writes(host_function_writes(qualified, places(call->arguments)), call->arguments)) { return false; }
							if (space == "reflect") { adm.names_any_class = true; }
							if (space == "array" && m->member == "resize" && call->arguments.size() == 2) { note_resize_construction(call->arguments[0].get(), m); }
							for (const auto& a : call->arguments) {
								if (!walk_expr(a)) { return false; }
								if (space == "array" || space == "map") { note_copied(a); }
								if (space == "map" && m->member == "merge") { note_captured_dispatch(a, jai::detail::key_dispatch(), m, /*held_only*/ true); }
							}
							return true;
						}
					}
					if (!proof_mode && m->object && m->object->get_type() == node_type::identifier_expr) {
						// A host class's static method runs on any thread unless it is marked serial
						auto* class_name = static_cast<identifier_expr*>(m->object.get());
						const auto& host_classes = engine_access::get_class_registry(*eng).cpp_classes_;
						const auto host = host_classes.find(std::string(class_name->name));
						if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
						if (!declared && host != host_classes.end() && host->second->static_method_in_chain(m->member_id).is_function()) {
							if (const parallel_mark mark = host->second->static_method_mark(m->member_id); mark != parallel_mark::parallel) {
								return fail(m, "C++ static method '" + std::string(class_name->name) + "::" + std::string(m->member) + "' is " + parallel_mark_refusal(mark, "called"));
							}
							const script_value method = host->second->static_method_in_chain(m->member_id);
							const auto* writes = method.as_function().target<host_writeback_function>();
							if (!admit_host_writes(writes ? writes->mask : 0, call->arguments)) { return false; }
							if (class_name->symbol_id == UINT64_MAX) { class_name->symbol_id = sym->intern(class_name->name); }
							adm.static_calls.push_back({ class_name->symbol_id, m->member_id });
							for (const auto& a : call->arguments) {
								if (!walk_expr(a)) { return false; }
							}
							return true;
						}
					}
					if (const script_callable* payload = script_callee(call)) {
						if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
						const std::string space = static_namespace_path(m->object.get());
						return walk_script_call(call, m, space + "::" + std::string(m->member), *payload, m->member_id, namespace_cells(*eng, space), pinned_space(m, space));
					}
					const uint64_t qualified = qualified_name(m);
					if (qualified != UINT64_MAX && !proof_mode && constructor_class(qualified)) {   // a namespace's class
						if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }
						adm.static_calls.push_back({ pinned_space(m, static_namespace_path(m->object.get())), m->member_id });
						return walk_construction(call, qualified, m);
					}
					return fail(m, "call target '" + (qualified == UINT64_MAX ? std::string(m->member) : std::string(sym->get_string(qualified))) + "' is not a function known at admission time");
				}
				if (m->member_id == UINT64_MAX) { m->member_id = sym->intern(m->member); }   // warm
				// the accessor ids a method call probes on either backend (the user-accessor check
				// runs before dispatch): interned here, single-threaded, so a worker's probe never
				// misses the frozen interner
				m->getter_id = sym->get_getter_id_with_view(m->member_id).first;
				(void)sym->get_setter_id_with_view(m->member_id);
				note_value_element_arguments(call->arguments, [&](size_t i) { return method_writes_argument(m->member_id, i); });
				note_written_arguments(call->arguments, [&](size_t i) { return method_writes_argument(m->member_id, i, /*by_body=*/true); });
				const node_type receiver = m->object->get_type();   // an element, or a reference to one: it may be an object with a method of a builtin's name
				const bool part = receiver == node_type::binary_expr || receiver == node_type::call_expr || receiver == node_type::identifier_expr;
				note_written_through(m->object.get(), !jai::detail::ref_write_writing_builtin(m->member) ? 0 : part ? member_expr::k_part_written : member_expr::k_written,
				                     part ? m->member_id : UINT64_MAX);
				if (!proof_mode && !part && writes_receiver_storage(m->member)) {   // the member read itself, or each arm the parser bound as a place
					const uint8_t how = m->member == k_handle_reset_name ? member_expr::k_handle_reset : member_expr::k_text_written;
					const auto note = [how](const expression_ptr& place) { if (place->get_type() == node_type::member_expr) { static_cast<const member_expr*>(place.get())->written_through |= how; } };
					if (receiver == node_type::ternary_expr) { for_each_bound_arm(m->object, note); } else { note(m->object); }
				}
				const auto runs_on = [&](bool array) { return jai::detail::element_dispatch(m->member, array); };
				const type_info_ptr searched = !proof_mode && (runs_on(true).count != 0 || runs_on(false).count != 0) ? storage_type(m->object.get()) : type_info_ptr(nullptr);
				for (const bool array : { true, false }) {   // a receiver the walk cannot type is asked as either; index_of is an array's alone
					if (proof_mode || (searched ? array != (searched->base_type == script_value_type::jai_array_type) : !array && m->member == "index_of")) { continue; }
					const auto runs = runs_on(array);
					if (runs.count == 0 || class_type(searched)) { continue; }
					note_operand_dispatch(m->object, runs, m, /*held_only*/ true);
					if (m->member != "join" && !call->arguments.empty()) {   // the value asked for
						const expression_ptr& asked = call->arguments[0];
						note_operand_dispatch(asked, array ? jai::detail::search_dispatch(false) : jai::detail::key_dispatch(), m);
						if (array) { note_right_equality(asked, searched ? searched->element_type() : nullptr, m); }
						note_compared(asked, array);
					}
				}
				// a container keeps a copy of what it is given, and get(key, fallback) hands one back; fill stores over the elements it has
				if (!proof_mode && (m->member == "get" || (jai::detail::ref_write_writing_builtin(m->member) && m->member != "fill")) && !class_type(storage_type(m->object.get()))) {
					for (const auto& a : call->arguments) { note_copied(a); }
				}
				// proof mode: a method on anything but the root runs no user code only as a builtin of a statically known
				// container or string
				if (proof_mode && !chain_root_is_element(m->object) && !builtin_method_call(call)) { root_escaped = true; }
				// A method on captured state must be a known read-only builtin: anything
				// else may mutate the (worker-private snapshot of the) receiver, which
				// would silently diverge across worker counts
				if (identifier_expr* root = enclosing_root(m->object)) {
					// an array's find(f) calls back into script: never a captured receiver's read
					const bool callback_find = m->member == "find" &&
					    (builtin_runs_script(m->member, proof_chain_type(m->object.get())) ||
					     std::any_of(call->arguments.begin(), call->arguments.end(), [](const expression_ptr& a) { return a && a->get_type() == node_type::lambda_expr; }));
					const bool named_receiver = m->object->get_type() == node_type::identifier_expr;
					if (!proof_mode && !callback_find && !(named_receiver && parallel_readonly_method(m->member) && borrow_count_call(m, call))) {
						// a method of a captured object, of an object a captured container holds, or a container's builtin: the barrier
						// judges it against the captured value (a class's method of a builtin's name included)
						if (named_receiver) { touch_capture(root, false); } else if (!walk_expr(m->object)) { return false; }
						note_captured_method_call(m, call);
						for (const auto& a : call->arguments) {
							if (!walk_expr(a)) { return false; }
						}
						return true;
					}
					if (value_roots && fn_depth == 0 && !callback_find && !parallel_readonly_method(m->member)) {
						check_local_write(m->object.get(), false);
						note_death(proof_chain_type(m->object.get()));   // a removed element dies
					} else if (!parallel_readonly_method(m->member) || callback_find) {
						return fail(m, "method '" + std::string(member_display_name(m->member)) + "' may mutate captured state '" +
						               std::string(root->name) + "'");
					}
					if (m->object->get_type() == node_type::identifier_expr) {
						touch_capture(root, borrow_count_call(m, call));   // whole-container method receiver: the count builtins read a borrow
					} else if (!walk_expr(m->object)) {
						return false;   // subscript-chain receiver: subscript walk records the touch
					}
				} else {
					// Element / worker-local receiver: record the name for the barrier's
					// class-method admission (the receiver's class is a runtime fact; names
					// no element class defines are builtins and simply never match)
					bool element_receiver = false;
					for_each_bound_arm(m->object, [&](const expression_ptr& arm) { element_receiver = element_receiver || chain_root_is_element(arm); }, /*a_part=*/true);
					if (!proof_mode && !parallel_readonly_method(m->member) && captured_place(m->object, /*part=*/true)) {
						note_captured_method_call(m, call);   // a method of an object a captured one holds
					} else {
						// a read-only builtin's name says nothing about a receiver that may be an instance, nor a local's about what it
						// refers to: the barrier finds the receivers
						if (!proof_mode) { note_captured_receivers(m); }
						collect_element_method(m->member_id, m->member, m, call, m->object.get());
					}
					if (!proof_mode && m->member == "resize" && call->arguments.size() == 1) { note_resize_construction(m->object.get(), m); }
					if (element_receiver && !element_receiver_reads(m)) { adm.element_mutated = true; }
					if (proof_mode && !chain_root_is_element(m->object) && (!parallel_readonly_method(m->member) || builtin_runs_script(m->member, proof_chain_type(m->object.get())))) {
						if (global_rooted(m->object.get())) { return fail(m, "method '" + std::string(member_display_name(m->member)) + "' may mutate program state"); }
						check_local_write(m->object.get(), false);
						note_death(proof_chain_type(m->object.get()));   // a removed element dies
					}
					if (proof_mode && chain_root_is_element(m->object)) {
						// A read-only builtin on a receiver that is statically a container or string is a
						// read; a receiver of unknown or class type could run a user method on the referent
						if (!walk_chain_indexes(m->object.get())) { return false; }
						if (!root_receiver_reads(m)) { root_escaped = true; }
					} else if (!(const_ref_local(m->object.get()) && borrow_count_call(m, call)) && !walk_chain_interior(m->object)) {
						return false;
					}
				}
				for (const auto& a : call->arguments) {
					if (!walk_expr(a)) { return false; }
				}
				return true;
			}
			if (!call->callee || call->callee->get_type() != node_type::identifier_expr) {
				return fail(call, "call target is not statically resolvable in a parallel body");
			}
			auto* callee = static_cast<identifier_expr*>(call->callee.get());
			const std::string callee_name(callee->name);
			if (is_local(callee)) {
				return fail(callee, "call target '" + callee_name + "' is not statically resolvable in a parallel body");
			}
			const script_callable* const of_class = own_static(*callee);
			if (in_body) {
				const auto same = [&](const identifier_expr* seen) { return seen->symbol_id == callee->symbol_id; };
				if (!callee->binding.global_qualified && std::none_of(adm.body_calls.begin(), adm.body_calls.end(), same)) { adm.body_calls.push_back(callee); }
			} else if (name_scope && !of_class && !proof_mode && !callee->binding.global_qualified && !(method_class && method_class->defines_method(callee->symbol_id))) {
				if (std::string nearer = nearer_callee(*eng, detail::closure_standpoint(name_scope), *callee); !nearer.empty()) { return fail(callee, std::move(nearer)); }
			}
			// a static method of the code's own class: the region's body holds it by its name, as a function; class code finds it by its class
			if (of_class) {
				const script_defined_function& declared = of_class->fn ? *of_class->fn : *of_class->overloads()->members.front();
				const class_definition* cls = static_class_of(declared);
				return walk_script_call(call, callee, cls->get_name() + "::" + callee_name, *of_class, callee->symbol_id, scope_of(*callee), in_body ? 0 : bare_static_space(cls, callee->symbol_id));
			}
			// A bare sibling call of a script method is this.name(): the barrier pins the method for every class the receiver can
			// be, and a worker parks it through the pin. A C++ base method stays on the 'this.' spelling
			if (method_class && !callee->binding.global_qualified && method_class->defines_method(callee->symbol_id)) {
				const script_value* bound = method_class->method_ptr(callee->symbol_id);
				if (!bound || !bound->is_function() || !bound->as_function().target<script_method_dispatch>()) {
					return fail(callee, "method '" + std::string(member_display_name(callee_name)) + "' must be called as 'this." + std::string(member_display_name(callee_name)) +
					               "()' in a parallel body (a bare call of a C++ base method)");
				}
				collect_element_method(callee->symbol_id, callee->name, callee, call, nullptr);
				note_written_arguments(call->arguments, [&](size_t i) { return method_writes_argument(callee->symbol_id, i, /*by_body=*/true); });
				for (const auto& a : call->arguments) {
					if (!walk_expr(a)) { return false; }
				}
				return true;
			}
			// value roots: a script class's construction makes a fresh object, whose constructors and field initializers are walked as a
			// callee's body is; a class whose copy or death runs code, an argument a T& parameter takes or one a constructor's parameter converts is no read
			if (value_roots && !primitive_ctor_name(callee->name)) {
				if (const std::shared_ptr<class_definition> cls = constructor_class(callee->symbol_id); cls && cls->is_script_class()) {
					if (type_runs_destructor(cls->get_type_info())) { root_escaped = true; }
					for (const auto& ctor : std::static_pointer_cast<script_class_definition>(cls)->get_constructor_asts()) {
						if (!arity_accepts(ctor->parameters, call->arguments.size())) { continue; }
						for (size_t i = 0; i < call->arguments.size() && i < ctor->parameters.size(); ++i) {
							if (writes_argument(ctor->parameters, i) || conversion_may_run_code(referent_type(ctor->parameters[i].type), call->arguments[i])) { root_escaped = true; }
						}
					}
					if (!admit_construction(callee->symbol_id, cls, call->arguments.size(), callee)) { return false; }
					for (const auto& a : call->arguments) {
						if (maybe_object(a)) { root_escaped = true; }
						if (!walk_expr(a)) { return false; }
					}
					return true;
				}
			}
			// A script class's construction: the barrier walks what it runs (admit_construction)
			if (!proof_mode && !primitive_ctor_name(callee->name) && constructor_class(callee->symbol_id)) { return walk_construction(call, callee->symbol_id, callee); }
			// Resolve the callee BEFORE walking arguments so the caller sees the most
			// useful violation first (e.g. a nested parallel_transform names itself,
			// not its function-valued argument)
			bool callee_ok = false;
			// proof mode: an argument converts into its parameter (a host function formats or converts whatever it takes)
			bool converts_like_host = false;
			if (primitive_ctor_name(callee->name)) {
				callee_ok = true;   // int(x)/float(x)/... conversions - backend-resolved, pure
				converts_like_host = true;
				for (const auto& a : call->arguments) { note_operand_dispatch(a, jai::detail::conversion_dispatch_by_name(callee->name), call); }
			} else {
				const script_value* bound = outer_cell(*callee);
				// A proof looks through a call only by the function's own name, whose new definition moves the definition epoch the verdict is
				// kept for: a variable's function changes with any assignment, so what is called through one is unknown code
				if (!bound || !bound->is_function() || (proof_mode && !engine_access::function_cell(*eng, bound))) {
					return fail(callee, "call target '" + callee_name + "' is not a function known at admission time");
				}
				if (const script_callable* payload = payload_from_function_value(*bound)) {
					return walk_script_call(call, callee, callee_name, *payload, callee->symbol_id, scope_of(*callee), 0);
				}
				// a variable that took a registered name holds a callable the name's mark says nothing of
				if (engine_access::strict_parallel(*eng) && !engine_access::function_cell(*eng, bound)) {
					return fail(callee, "call target '" + callee_name + "' is not a function known at admission time");
				}
				const parallel_mark mark = proof_mode ? parallel_mark::parallel : engine_access::host_function_mark(*eng, callee_name);
				if (proof_mode ? proof_pure_host_function(callee->name) : engine_access::host_function_registered(*eng, callee_name) && mark == parallel_mark::parallel) {
					// A host function runs on any thread unless it is marked serial; a non-const T& parameter writes
					// back into its argument, which enclosing state cannot take
					if (!admit_host_writes(host_function_writes(callee_name, places(call->arguments)), call->arguments)) { return false; }
					if (!note_callee(adm.host_functions, nullptr, callee->symbol_id, 0, scope_of(*callee), callee)) { return false; }
					if (jai::detail::text_taking_builtin(callee->name)) {
						for (const auto& a : call->arguments) { note_operand_dispatch(a, jai::detail::text_dispatch(), call); }
					}
					callee_ok = true;
					converts_like_host = true;
				} else if (proof_mode || !engine_access::host_function_registered(*eng, callee_name)) {
					return fail(callee, "host function '" + callee_name + "' is not callable in a parallel body");
				} else {
					return fail(callee, "host function '" + callee_name + "' is " + parallel_mark_refusal(mark, "called"));
				}
			}
			for (const auto& a : call->arguments) {
				if (proof_mode && converts_like_host && maybe_object(a)) { root_escaped = true; }
				if (!walk_expr(a)) { return false; }
			}
			return callee_ok;
		}
	};

	// root: the parameter's type for the walk (null: its declared type; a var parameter's argument class otherwise)
	bool prove_readonly_parameter(engine& eng, const std::shared_ptr<script_defined_function>& fn, size_t index, type_info_ptr root, proof_forwarding* forwarding,
	                              const std::vector<type_info_ptr>* param_types) {
		const parameter& p = fn->parameters()[index];
		if ((p.is_reference && (!forwarding || !p.is_const)) || p.ref_escaping) { return false; }   // a const T& only as a root passed on to it
		proof_forwarding own;
		proof_forwarding& graph = forwarding ? *forwarding : own;
		const proof_forwarding::key k{fn->body.get(), index, root ? root.get() : p.type.get(), param_types != nullptr};
		for (size_t at = 0; at < graph.open.size(); ++at) {
			if (graph.open[at] == k) {   // a cycle: assumed, confirmed where its lowest open frame's walk ends
				graph.lowest_assumed = std::min(graph.lowest_assumed, at);
				return true;
			}
		}
		for (const auto& [seen, verdict] : graph.settled) { if (seen == k) { return verdict; } }
		admission_builder builder(eng);
		builder.proof_mode = true;
		builder.forwarding = &graph;
		builder.prefix = "parameter proof";
		if (p.symbol_id == UINT64_MAX) { p.symbol_id = builder.sym->intern(p.name); }
		builder.element_symbol = p.symbol_id;
		builder.root_type = root ? root : p.type;
		if (param_types) { builder.param_types = *param_types; }
		builder.param_ref_aliases = fn->has_reference_parameters;
		if (builder.type_runs_destructor(builder.root_type)) { return false; }   // the elided copy's destructor would never run
		const size_t frame = graph.open.size();
		graph.open.push_back(k);
		const size_t outer_assumed = std::exchange(graph.lowest_assumed, SIZE_MAX);
		bool walked = false;
		try { walked = builder.admit_function(fn, UINT64_MAX, admission_builder::root_param::none, nullptr); } catch (...) { graph.open.pop_back(); graph.lowest_assumed = outer_assumed; throw; }
		graph.open.pop_back();
		const bool verdict = walked && !builder.failed && !builder.adm.element_mutated && !builder.root_escaped;
		const bool rests = graph.lowest_assumed < frame;   // an assumption on a frame still open below this one
		if (!verdict || !rests) { graph.settled.emplace_back(k, verdict); }
		graph.lowest_assumed = rests ? std::min(outer_assumed, graph.lowest_assumed) : outer_assumed;
		return verdict;
	}

	bool local_alias_candidate(const variable_decl& d) {
		if (d.is_static || d.is_inline || d.default_initialized || !d.initializer || d.slot_index == SIZE_MAX || d.ref_escaping || !d.type) { return false; }
		switch (d.type->base_type) {
		case script_value_type::jai_object_type: if (d.type->type_name.empty()) { return false; } break;
		case script_value_type::jai_array_type: case script_value_type::jai_map_type: break;
		default: return false;
		}
		return admission_builder::chain_root_identifier(d.initializer.get()) != nullptr;
	}

	// A slotted by-reference map binding (both names slotted references): its proof (local_alias_prover::prove_range) may let the names hold
	// the entry's key and value
	bool range_for_value_candidate(const range_for_stmt& n) {
		if (!n.is_reference || !n.binds_map_entry || n.variable_slot_index == SIZE_MAX || !n.body || !n.container || n.body->get_type() != node_type::block_stmt) {
			return false;
		}
		const auto& decls = static_cast<const block_stmt&>(*n.body).declarations;
		if (decls.size() < 2) { return false; }
		for (size_t i = 0; i < 2; ++i) {
			if (!decls[i] || decls[i]->get_type() != node_type::variable_decl) { return false; }
			const auto& d = static_cast<const variable_decl&>(*decls[i]);
			if (d.slot_index == SIZE_MAX || !d.type || !d.type->is_reference()) { return false; }
		}
		return true;
	}

	// A map binding's value roots hold a scalar or a string of its exact type, which no read can tell from the entry's half it copies
	bool value_root_type(const type_info_ptr& t) {
		return t && !t->is_enum && !t->dynamic_slot && admission_builder::primitive_or_string(t);
	}

	// The function body's statements in order, its locals in scope: each declaration stamped with this home is proven
	// against the statements after it in its block
	struct local_alias_prover {
		engine& eng;
		const local_alias_home& home;
		string_symbolizer& sym;
		using local_info = admission_builder::local_info;
		std::vector<std::unordered_map<uint64_t, local_info>> scopes;
		native_stack_mark stack;

		local_alias_prover(engine& e, const local_alias_home& h) : eng(e), home(h), sym(*engine_access::get_symbolizer(e)) {}

		void declare(uint64_t id, local_info info) { scopes.back()[id] = std::move(info); }
		void declare_decl(variable_decl& d) {
			if (d.name_id == UINT64_MAX) { d.name_id = sym.intern(d.name); }
			local_info info = admission_builder::typed_local(d.type);
			if (d.type && d.type->is_reference()) { info = {}; info.reference = true; info.referent = admission_builder::referent_type(d.type); }
			else if (!d.type && d.initializer && d.initializer->get_type() == node_type::literal_expr &&
			         !static_cast<const literal_expr*>(d.initializer.get())->value.is_null()) { info.primitive = true; }
			declare(d.name_id, info);
		}
		void walk_list(const std::vector<declaration_ptr>& list) {
			scopes.emplace_back();
			for (size_t j = 0; j < list.size(); ++j) {
				statement* st = list[j].get();
				if (st && st->get_type() == node_type::variable_decl) {
					auto* d = static_cast<variable_decl*>(st);
					if (d->alias_home.get() == &home && d->alias_index < home.verdicts.size()) { home.verdicts[d->alias_index] = prove(*d, list, j) ? 1 : 0; }
					declare_decl(*d);
				} else {
					if (st && st->get_type() == node_type::function_decl) { declare(sym.intern(static_cast<function_decl*>(st)->name), {}); }   // the body's own, not the program's
					walk(list[j]);
				}
			}
			scopes.pop_back();
		}
		void walk(const statement_ptr& s) {
			if (!s || stack.low()) { return; }   // a declaration not reached keeps its copy
			switch (s->get_type()) {
			case node_type::block_stmt: walk_list(static_cast<block_stmt*>(s.get())->declarations); return;
			case node_type::statement_decl: walk(static_cast<statement_decl*>(s.get())->statement); return;
			case node_type::if_stmt: { auto* n = static_cast<if_stmt*>(s.get()); walk(n->then_statement); walk(n->else_statement); return; }
			case node_type::while_stmt: walk(static_cast<while_stmt*>(s.get())->body); return;
			case node_type::for_stmt: {
				auto* n = static_cast<for_stmt*>(s.get());
				scopes.emplace_back();
				if (n->initializer && n->initializer->get_type() == node_type::variable_decl) { declare_decl(*static_cast<variable_decl*>(n->initializer.get())); }
				walk(n->body);
				scopes.pop_back();
				return;
			}
			case node_type::range_for_stmt: {
				auto* n = static_cast<range_for_stmt*>(s.get());
				if (n->variable_name_id == UINT64_MAX) { n->variable_name_id = sym.intern(n->variable_name); }
				if (n->alias_home.get() == &home && n->alias_index < home.verdicts.size()) { home.verdicts[n->alias_index] = prove_range(*n) ? 1 : 0; }
				scopes.emplace_back();
				local_info loop_var;
				loop_var.reference = true;
				declare(n->variable_name_id, loop_var);
				walk(n->body);
				scopes.pop_back();
				return;
			}
			case node_type::try_stmt: {
				auto* n = static_cast<try_stmt*>(s.get());
				walk(n->try_block);
				scopes.emplace_back();
				if (!n->catch_var.empty()) { declare(sym.intern(n->catch_var), local_info{}); }
				walk(n->catch_block);
				scopes.pop_back();
				return;
			}
			default:
				return;   // a switch's cases share a scope the walk does not model: their declarations keep the copy
			}
		}
		bool prove(variable_decl& d, const std::vector<declaration_ptr>& list, size_t at) {
			if (d.name_id == UINT64_MAX) { d.name_id = sym.intern(d.name); }
			admission_builder b(eng);
			b.proof_mode = true;
			b.local_mode = true;
			b.prefix = "local proof";
			b.element_symbol = d.name_id;
			b.root_type = d.type;
			b.return_type = home.return_type;
			b.scopes = scopes;
			if (b.type_runs_destructor(d.type)) { return false; }   // the elided copy's destructor would never run
			const expression* init = d.initializer.get();
			const identifier_expr* root = admission_builder::chain_root_identifier(init);
			if (!root || root->symbol_id == UINT64_MAX || root->symbol_id == d.name_id) { return false; }
			// the source sits in a by-value tree: a by-value global or local, reached through by-value steps only
			if (!b.global_rooted(init)) {
				const local_info* l = b.local(root->symbol_id);
				if (!l || l->reference) { return false; }
				b.source_root = root->symbol_id;
			}
			if (!b.chain_by_value(init, true)) { return false; }
			const type_info_ptr source_type = b.proof_chain_type(init);
			const bool same_type = source_type.get() == d.type.get() ||
			                       (admission_builder::class_type(source_type) && admission_builder::class_type(d.type) && source_type->type_name == d.type->type_name);
			if (!same_type) { return false; }
			b.scopes.emplace_back();
			local_info root_local = admission_builder::typed_local(d.type);
			root_local.element = true;
			b.declare(d.name_id, root_local);
			for (size_t k = at + 1; k < list.size(); ++k) {
				if (!b.walk_stmt(list[k]) || b.failed || b.root_escaped || b.adm.element_mutated) { return false; }
			}
			return !b.failed && !b.root_escaped && !b.adm.element_mutated;
		}
		// What the one function the checker found for a call declares it returns, or what its T& names
		static type_info_ptr called_type(const call_expr& call) {
			for (const auto* found : { &call.proven_method_decl, &call.referent_method_decl, &call.proven_callee_decl, &call.settled_overload }) {
				if (const auto decl = found->lock()) { return admission_builder::declared_type(decl->return_type) ? admission_builder::referent_type(decl->return_type) : type_info_ptr(nullptr); }
			}
			return nullptr;
		}
		// A value-bound map binding (range_for_value_candidate): the container is a chain to a declared map whose keys and values are scalars
		// or strings, and the body, the binding's declarations aside, reads the two names only while nothing in it or in what it calls can
		// write the map
		JAI_NOINLINE bool prove_range(range_for_stmt& n) {
			admission_builder b(eng);
			b.proof_mode = true;
			b.local_mode = true;
			b.value_roots = true;
			b.prefix = "range proof";
			b.return_type = home.return_type;
			b.scopes = scopes;
			b.element_declared_types = true;
			for (auto& scope : b.scopes) {   // a reference parameter reads as its referent's declared type, which the write rule judges too
				for (auto& entry : scope) {
					local_info& info = entry.second;
					if (!info.reference || info.referent || !info.type) { continue; }
					info.type = admission_builder::referent_type(info.type);
					info.referent = info.type;
					info.primitive = admission_builder::primitive_or_string(info.type);
				}
			}
			const bool called = n.container->get_type() == node_type::call_expr;   // no name's: only its type says what may write it
			const type_info_ptr container = called ? called_type(static_cast<const call_expr&>(*n.container)) : b.proof_chain_type(n.container.get(), true);
			if (!container || container->base_type != script_value_type::jai_map_type) { return false; }
			const type_info_ptr key = container->key_type();
			const type_info_ptr element = container->value_type();
			if (!value_root_type(key) || !value_root_type(element)) { return false; }
			const identifier_expr* root = called ? nullptr : admission_builder::chain_root_identifier(n.container.get());
			if (!called) {
				if (!root || root->symbol_id == UINT64_MAX) { return false; }
				if (b.global_rooted(n.container.get())) { b.source_global = root->symbol_id; } else { b.source_root = root->symbol_id; }
			}
			b.source_type = container;
			b.source_element = element;
			b.scopes.emplace_back();
			auto declare_root = [&](uint64_t id, const type_info_ptr& t) {
				local_info info = admission_builder::typed_local(t);
				info.element = true;
				b.declare(id, info);
				b.element_symbols.push_back(id);
				if (b.element_symbol == UINT64_MAX) { b.element_symbol = id; }
			};
			local_info hidden;   // the entry variable: only the binding's declarations name it
			hidden.reference = true;
			b.declare(n.variable_name_id, hidden);
			const auto& decls = static_cast<const block_stmt&>(*n.body).declarations;
			auto& k = static_cast<variable_decl&>(*decls[0]);
			auto& v = static_cast<variable_decl&>(*decls[1]);
			if (k.name_id == UINT64_MAX) { k.name_id = sym.intern(k.name); }
			if (v.name_id == UINT64_MAX) { v.name_id = sym.intern(v.name); }
			b.scopes.emplace_back();
			declare_root(k.name_id, key);
			declare_root(v.name_id, element);
			for (size_t j = 2; j < decls.size(); ++j) {
				if (!b.walk_stmt(decls[j]) || b.failed || b.root_escaped || b.adm.element_mutated) { return false; }
			}
			return !b.failed && !b.root_escaped && !b.adm.element_mutated;
		}
		void run() {
			auto body = home.body.lock();
			if (!body || !home.params) { return; }
			scopes.emplace_back();
			for (const auto& p : *home.params) {
				if (p.symbol_id == UINT64_MAX) { p.symbol_id = sym.intern(p.name); }
				local_info info = admission_builder::typed_local(p.type);
				info.reference = p.is_reference;
				info.param = true;
				declare(p.symbol_id, info);
			}
			if (body->get_type() == node_type::block_stmt) { walk_list(static_cast<block_stmt*>(body.get())->declarations); }
			else { walk(body); }
		}
	};

	void stamp_local_aliases(const std::shared_ptr<local_alias_home>& home, const statement_ptr& s, bool declarations = true) {
		if (!s) { return; }
		auto stamp = [&](const statement_ptr& st) { stamp_local_aliases(home, st, declarations); };
		switch (s->get_type()) {
		case node_type::block_stmt: for (const auto& d : static_cast<block_stmt*>(s.get())->declarations) { stamp(d); } return;
		case node_type::statement_decl: stamp(static_cast<statement_decl*>(s.get())->statement); return;
		case node_type::if_stmt: { auto* n = static_cast<if_stmt*>(s.get()); stamp(n->then_statement); stamp(n->else_statement); return; }
		case node_type::while_stmt: stamp(static_cast<while_stmt*>(s.get())->body); return;
		case node_type::for_stmt: stamp(static_cast<for_stmt*>(s.get())->body); return;
		case node_type::range_for_stmt: {
			auto* n = static_cast<range_for_stmt*>(s.get());
			if (range_for_value_candidate(*n)) {
				n->alias_home = home;
				n->alias_index = static_cast<uint32_t>(home->verdicts.size());
				home->verdicts.push_back(0);
			}
			stamp(n->body);
			return;
		}
		case node_type::try_stmt: { auto* n = static_cast<try_stmt*>(s.get()); stamp(n->try_block); stamp(n->catch_block); return; }
		case node_type::variable_decl: {
			auto* d = static_cast<variable_decl*>(s.get());
			if (declarations && local_alias_candidate(*d)) {
				d->alias_home = home;
				d->alias_index = static_cast<uint32_t>(home->verdicts.size());
				home->verdicts.push_back(0);
			}
			return;
		}
		default:
			return;
		}
	}

	bool body_has_local_alias_candidate(const statement_ptr& s) {
		if (!s) { return false; }
		switch (s->get_type()) {
		case node_type::block_stmt:
			for (const auto& d : static_cast<block_stmt*>(s.get())->declarations) { if (body_has_local_alias_candidate(d)) { return true; } }
			return false;
		case node_type::statement_decl: return body_has_local_alias_candidate(static_cast<statement_decl*>(s.get())->statement);
		case node_type::if_stmt: { auto* n = static_cast<if_stmt*>(s.get()); return body_has_local_alias_candidate(n->then_statement) || body_has_local_alias_candidate(n->else_statement); }
		case node_type::while_stmt: return body_has_local_alias_candidate(static_cast<while_stmt*>(s.get())->body);
		case node_type::for_stmt: return body_has_local_alias_candidate(static_cast<for_stmt*>(s.get())->body);
		case node_type::range_for_stmt: return range_for_value_candidate(*static_cast<range_for_stmt*>(s.get())) || body_has_local_alias_candidate(static_cast<range_for_stmt*>(s.get())->body);
		case node_type::try_stmt: { auto* n = static_cast<try_stmt*>(s.get()); return body_has_local_alias_candidate(n->try_block) || body_has_local_alias_candidate(n->catch_block); }
		case node_type::variable_decl: return local_alias_candidate(*static_cast<variable_decl*>(s.get()));
		default: return false;
		}
	}

	// a map binding the program's top-level statement may take values for, where the stamp walks
	bool body_has_range_for_value_candidate(const statement_ptr& s) {
		if (!s) { return false; }
		switch (s->get_type()) {
		case node_type::block_stmt:
			for (const auto& d : static_cast<block_stmt*>(s.get())->declarations) { if (body_has_range_for_value_candidate(d)) { return true; } }
			return false;
		case node_type::statement_decl: return body_has_range_for_value_candidate(static_cast<statement_decl*>(s.get())->statement);
		case node_type::if_stmt: { auto* n = static_cast<if_stmt*>(s.get()); return body_has_range_for_value_candidate(n->then_statement) || body_has_range_for_value_candidate(n->else_statement); }
		case node_type::while_stmt: return body_has_range_for_value_candidate(static_cast<while_stmt*>(s.get())->body);
		case node_type::for_stmt: return body_has_range_for_value_candidate(static_cast<for_stmt*>(s.get())->body);
		case node_type::range_for_stmt: return range_for_value_candidate(*static_cast<range_for_stmt*>(s.get())) || body_has_range_for_value_candidate(static_cast<range_for_stmt*>(s.get())->body);
		case node_type::try_stmt: { auto* n = static_cast<try_stmt*>(s.get()); return body_has_range_for_value_candidate(n->try_block) || body_has_range_for_value_candidate(n->catch_block); }
		default: return false;
		}
	}

	parallel_admission build_admission(engine& eng, const std::shared_ptr<script_defined_function>& fn, std::shared_ptr<environment> body_scope,
	                                   std::vector<type_info_ptr> loop_types, const class_definition* body_class, bool inplace_root = false, const char* prefix = "parallel_for") {
		admission_builder builder(eng);
		builder.adm.body_scope = std::move(body_scope);
		builder.adm.body_class = body_class;
		builder.loop_types = std::move(loop_types);
		if (inplace_root) {
			builder.inplace_root = true;
			builder.adm.inplace_root = true;
			builder.prefix = prefix;
		} else {
			builder.adm.transform_cursor = true;
		}
		if (builder.admit_function(fn, UINT64_MAX,
		                           inplace_root ? admission_builder::root_param::unary
		                                        : admission_builder::root_param::unary_value,
		                           nullptr) && !builder.failed && builder.check_index_writes()) {
			builder.finish_const_ref_touches();
			for (auto& c : builder.adm.constructions) { c.cls = builder.constructor_class(c.name_id).get(); }
			builder.adm.admitted = true;
		}
		// a by-value binding of anything but a primitive or a string asks its class whether a copy is observable
		for (const auto& p : fn->parameters()) {
			if (!p.is_reference && !admission_builder::primitive_or_string(p.type)) { builder.adm.class_typed = true; }
		}
		builder.adm.class_epoch = engine_access::class_definition_epoch(eng);
		builder.adm.class_layout = *engine_access::layout_generation(eng);
		for (size_t k = 0; builder.adm.loop_typed && k < std::min(builder.loop_types.size(), fn->parameters().size()); ++k) {
			const parameter& p = fn->parameters()[k];
			const auto& written = builder.written_loop_variables;
			if (!builder.loop_types[k] || p.is_reference || !p.type || p.type->base_type != script_value_type::jai_any_type || std::find(written.begin(), written.end(), p.symbol_id) == written.end()) { continue; }
			std::vector<type_info_ptr> untyped = builder.loop_types;   // a var the body assigns holds anything next
			untyped[k] = nullptr;
			parallel_admission result = build_admission(eng, fn, std::move(builder.adm.body_scope), std::move(untyped), body_class, inplace_root, prefix);
			result.loop_typed = true;
			result.loop_types = std::move(builder.loop_types);
			return result;
		}
		if (builder.adm.loop_typed) { builder.adm.loop_types = std::move(builder.loop_types); }
		return std::move(builder.adm);
	}

	bool admission_graph_current(engine& eng, const parallel_admission& adm) {
		if (adm.class_typed && (adm.class_epoch != engine_access::class_definition_epoch(eng) || adm.class_layout != *engine_access::layout_generation(eng))) { return false; }
		for (const auto* list : { &adm.script_functions, &adm.host_functions }) {
			for (const auto& callee : *list) {
				if (callee.name_id == UINT64_MAX || static_class_of(callee)) { continue; }   // the root fn - caller-supplied, always current; a class's static stands while its class does (class_typed)
				for (const auto& scope : callee.scopes) {
					const script_value* cur = cell_from(eng, scope, callee.name_id);
					if (!cur || !cur->is_function()) { return false; }
					const script_callable* p = payload_from_function_value(*cur);
					if (callee.set) {
						if (!p || p->overloads() != callee.set) { return false; }   // a declaration joining, leaving or replaced makes another set
						continue;
					}
					if (!callee.fn ? p != nullptr : !p || p->kind != script_callable::kind_type::function || !p->fn || p->fn->body != callee.fn->body ||
					    (p->fn->converted() ? script_defined_function::environment_form(p->fn, &eng) : p->fn)->closure_env != callee.fn->closure_env) {
						return false;
					}
				}
			}
		}
		for (const auto& c : adm.constructions) {
			if (admission_builder::constructor_class(eng, c.name_id).get() != c.cls) { return false; }
		}
		return std::none_of(adm.undeclared_paths.begin(), adm.undeclared_paths.end(), [&eng](const auto& path) { return namespace_declares(eng, path.class_name_id, path.name_id); });
	}

	// Whether a bare call of the name, where the region's body stands, runs a method of the object the body stands in
	bool calls_own_object(const detail::name_standpoint& at, uint64_t name_id) {
		const detail::capture_source found = at.members.this_storage ? at.find(name_id) : detail::capture_source{};
		return found.what == detail::capture_source::kind::shadow && !found.class_static;
	}
	// One the code's own class has: every object the statement stands in has it, whatever class derives
	bool names_own_field(const detail::name_standpoint& at, uint64_t name_id) {
		return at.written_in && at.written_in->find_field_declaring_class(name_id) && at.find(name_id).what == detail::capture_source::kind::member;
	}
	// Whether the body's bare calls run here what they ran where the record was made: an object of a derived class may have a method of a function's name
	bool own_calls_stand(const parallel_admission& adm, const detail::name_standpoint& at) {
		return std::all_of(adm.own_calls.begin(), adm.own_calls.end(), [&at](uint64_t id) { return calls_own_object(at, id); }) &&
		       std::none_of(adm.body_calls.begin(), adm.body_calls.end(), [&at](const identifier_expr* callee) { return calls_own_object(at, callee->symbol_id); });
	}

	// The region's own function as its record keeps it: with parameters of its own, so the declaration's die with the declaration
	// (parallel_statement::declared), and none of the captures of a closure the caller made for one call
	std::shared_ptr<script_defined_function> kept_root_function(const script_defined_function& fn) {
		auto result = std::make_shared<script_defined_function>(fn.name, std::vector<parameter>(fn.parameters()), fn.return_type, fn.body,
		                                                        fn.alias_candidate ? fn.closure_env : nullptr, fn.local_count);
		result->unit = fn.unit;
		result->alias_candidate = fn.alias_candidate && !fn.declaring_scope_raw;
		return result;
	}

	statement_ptr clone_statement(engine& eng, const statement_ptr& stmt, const script_defined_function& fn, const std::unordered_map<uint64_t, size_t>* capture_slots = nullptr);

	// The region's own function, where its body uses the object it stands in (`this`, a bare call of one of its methods), over a copy of the body
	// that names the object as it names any other captured variable: 'this', and this.method(...). this.f is the bare f, where that names the same field
	std::shared_ptr<script_defined_function> over_captured_this(engine& eng, const std::shared_ptr<script_defined_function>& fn, const detail::name_standpoint& at,
	                                                            std::vector<uint64_t>& own_calls) {
		if (!at.members.this_storage) { return fn; }
		detail::body_walker walker;
		walker.symbolizer = engine_access::get_symbolizer(eng);
		const uint64_t this_id = walker.symbolizer->get_this_id();
		bool found = false, copied = false;
		std::unordered_set<uint64_t> declared;   // by the body itself
		for (const auto& p : fn->parameters()) { declared.insert(p.symbol_id); }
		walker.on_declared = [&declared](uint64_t id) { declared.insert(id); };
		const expression* called = nullptr;
		walker.on_slot = [&](expression_ptr& slot) {
			call_expr* const call = slot->get_type() == node_type::call_expr ? static_cast<call_expr*>(slot.get()) : nullptr;
			if (call) { called = call->callee.get(); }
			if (auto* const read = slot->get_type() == node_type::member_expr && slot.get() != called ? static_cast<member_expr*>(slot.get()) : nullptr;
			    read && copied && !read->is_static && read->object && read->object->get_type() == node_type::this_expr && !declared.count(read->member_id) && names_own_field(at, read->member_id)) {
				slot = std::make_shared<identifier_expr>(slot->location, walker.symbolizer->get_string(read->member_id), read->member_id);
				return;
			}
			auto* const callee = call && call->callee && call->callee->get_type() == node_type::identifier_expr ? static_cast<identifier_expr*>(call->callee.get()) : nullptr;
			const bool own_call = callee && callee->binding.slot_index == SIZE_MAX && !callee->binding.global_qualified && calls_own_object(at, callee->symbol_id);
			if (!own_call && slot->get_type() != node_type::this_expr) { return; }
			found = true;
			if (!copied) { return; }
			auto object = std::make_shared<identifier_expr>(slot->location, walker.symbolizer->get_string(this_id), this_id);
			object->binding.reference_declaration = object->binding.region_read = true;   // as the checker leaves a T& of the class
			if (at.written_in) { object->binding.declared_value = &*at.written_in->get_type_info(); }
			if (!own_call) {
				slot = std::move(object);
				return;
			}
			own_calls.push_back(callee->symbol_id);
			if (!at.written_in || !at.written_in->defines_method(callee->symbol_id)) {   // the checker read the program's function of the name
				call->proven_callee_decl.reset();
				call->settled_overload.reset();
			}
			auto method = std::make_shared<member_expr>(callee->location, std::move(object), callee->name, callee->symbol_id, /*arrow=*/false);
			method->call_result_discarded = call->result_discarded;
			call->callee = std::move(method);
		};
		walker.stmt(fn->body);
		if (!found) { return fn; }
		auto result = kept_root_function(*fn);
		result->body = std::static_pointer_cast<block_stmt>(clone_statement(eng, fn->body, *fn));
		copied = true;
		walker.stmt(result->body);
		return result;
	}

	// The records no region can use again: the program dropped the body, or the next region would walk it afresh. A record of older class
	// definitions goes too, as what its methods pin can be all that keeps the body's own class code
	void sweep_statements(engine& eng, parallel_engine_state& state) {
		std::erase_if(state.statements, [&eng](const auto& entry) {
			const parallel_statement& statement = *entry.second;
			return statement.declared.expired() || statement.adm.class_epoch != engine_access::class_definition_epoch(eng) || !admission_graph_current(eng, statement.adm);
		});
		state.statement_sweep_at = std::max<size_t>(16, state.statements.size() * 2);
	}

	// The declared element type of an array a loop walks, null where it has none
	type_info_ptr walked_element_type(const script_value& container) {
		const script_value& walked = container.is_reference() ? container.deref() : container;
		const type_info_ptr t = walked.is_array() ? walked.get_type_info() : type_info_ptr(nullptr);
		return t ? admission_builder::declared_or_null(t->element_type()) : type_info_ptr(nullptr);
	}

	// The body's record while the walk's verdict stands, else a fresh one: a chunk loop and bindings built under another verdict (it
	// binds a by-value element in place or by its copy) go with the record that held them. A refusal ends the walk before the record
	// has every function it looked through, so it stands for nothing but its own region
	std::shared_ptr<parallel_statement> admit_statement(engine& eng, parallel_engine_state& state,
	                                                    const std::shared_ptr<script_defined_function>& fn, const detail::name_standpoint& at,
	                                                    std::vector<type_info_ptr> loop_types, bool inplace_root = false, const char* prefix = "parallel_for") {
		const void* key = fn->body.get();
		auto body_scope = admission_builder::beyond_program(detail::lambda_parent_scope(at.env));
		const auto held = state.statements.find(key);
		if (held != state.statements.end() && held->second->adm.admitted && held->second->adm.inplace_root == inplace_root && held->second->adm.body_scope == body_scope && held->second->adm.body_class == at.written_in &&
		    (!held->second->adm.loop_typed || held->second->adm.loop_types == loop_types) && admission_graph_current(eng, held->second->adm) && own_calls_stand(held->second->adm, at)) {
			return held->second;
		}
		auto statement = std::make_shared<parallel_statement>();
		statement->body = fn->body;
		statement->declared = fn->shared_parameters;
		std::vector<uint64_t> own_calls;
		const std::shared_ptr<script_defined_function> judged = over_captured_this(eng, fn, at, own_calls);
		statement->adm = build_admission(eng, judged, std::move(body_scope), std::move(loop_types), at.written_in, inplace_root, prefix);
		statement->adm.own_calls = std::move(own_calls);
		statement->adm.class_typed = statement->adm.class_typed || judged != fn;
		if (!statement->adm.script_functions.empty()) { statement->adm.script_functions.front().fn = kept_root_function(*judged); }
		if (held != state.statements.end()) {
			statement->ns_per_element = held->second->ns_per_element;
			held->second = statement;
			return statement;
		}
		if (state.statements.size() >= state.statement_sweep_at) { sweep_statements(eng, state); }
		state.statements.emplace(key, statement);
		return statement;
	}

	// ============================== WORKERS ==============================

	// Re-slice the worker's memory allowance from the CURRENT outer accounting
	void slice_worker_limits(engine& eng, parallel_worker_slot& slot) {
		const auto& outer = engine_access::execution_limits(eng);
		slot.limits.interpreter_call_depth_limit = outer.interpreter_call_depth_limit;
		slot.limits.vm_call_depth_limit = outer.vm_call_depth_limit;
		slot.limits.vm_depth_gate = 0;
		slot.limits.terminal_error = false;
		slot.limits.step_budget = outer.step_budget;   // a worker counts the checks the entry has left, as it runs under what is left of its deadline
		slot.limits.steps_taken = outer.steps_taken;
		slot.limits.cleanup_fraction = outer.cleanup_fraction;   // a worker's cleanup allowance is its own, as its budget is
		slot.limits.budget_ticks = outer.budget_ticks;
		slot.limits.cleanup_armed = false;
		slot.limits.cleanup_spent = false;
		slot.limits.cleanup_depth = 0;
		slot.limits.memory_used = 0;
		slot.limits.memory_raises = 0;
		slot.limits.account = outer.account;
		slot.limits.region_worker = true;
		slot.limits.body_net = 0;
		slot.limits.host_since = 0;
		slot.limits.host_ticks_credited = 0;
		slot.limits.host_tick_skew = outer.host_tick_skew;
		slot.limits.memory_cap = outer.memory_cap;
		slot.limits.memory_cap_symbol_id = outer.memory_cap_symbol_id;
		slot.limits.memory_limit = outer.memory_limit;
		if (outer.memory_limit != SIZE_MAX) {
			const size_t already = std::min(outer.memory_used, outer.memory_limit);
			slot.limits.memory_limit = outer.memory_limit - already;
		}
	}

	// Main thread, per region entry: prove (or re-validate) each admitted function's read-only
	// parameters on the live function and copy the verdict onto the worker's private copy
	void restamp_alias_proofs(engine& eng, parallel_statement_binding& binding) {
		for (auto& [source, copy] : binding.alias_stamps) {
			if (!source->parameters().empty()) { (void)readonly_parameter_alias(eng, *source, 0, /*may_prove*/ true); }
			copy->alias_proof_epoch = source->alias_proof_epoch;
			copy->alias_proof_mask = source->alias_proof_mask;
		}
	}

	// Main thread: the slot's copy of a host function, minted when the program scope's binding of the name changed since the last one
	script_value parallel_host_copy(engine& eng, parallel_worker_slot& slot, uint64_t name_id, const std::string& name) {
		const script_value* bound = engine_access::get_global_environment(eng)->get_value_ptr(name_id);
		const void* identity = bound && bound->raw_storage_index() == script_value::TYPEID_FUNCTION ? static_cast<const void*>(&bound->unchecked_as_function()) : nullptr;
		parallel_worker_slot::host_copy& cached = slot.host_copies[name_id];
		if (identity && cached.identity == identity && !cached.copy.is_null()) { return cached.copy; }
		script_value copy = engine_access::make_parallel_host_function_copy(eng, name);
		cached.identity = identity;
		cached.source = identity ? *bound : script_value(std::monostate{}, &eng);
		cached.copy = copy;
		return copy;
	}

	// Main thread: a host function's copy defined in a worker environment; a copy of a builtin formatter gets a literal row of its
	// own, minted with the copy (format_literal_for matches by identity)
	void define_host_copy(engine& eng, parallel_worker_slot& slot, environment& env, uint64_t name_id) {
		script_value copy = parallel_host_copy(eng, slot, name_id, std::string(engine_access::get_symbolizer(eng)->get_string(name_id)));
		const parallel_worker_slot::host_copy& cached = slot.host_copies[name_id];
		const engine_access::format_literal_row* source = cached.identity ? engine_access::format_literal_for(eng, cached.identity) : nullptr;
		if (source && copy.raw_storage_index() == script_value::TYPEID_FUNCTION) {
			engine_access::format_literal_row& row = slot.format_rows[name_id];
			if (row.identity != &copy.unchecked_as_function()) {
				row.identity = &copy.unchecked_as_function();
				row.function = copy;
				row.literal = script_value::make_function(script_function(source->literal.unchecked_as_function()), &eng);
				row.invoke = source->invoke;
				row.target = source->target;
			}
		}
		if (const script_value* held = env.get_own_value_ptr(name_id); held && held->raw_storage_index() == script_value::TYPEID_FUNCTION) {
			slot.callees_replaced = slot.callees_replaced || copy.raw_storage_index() != script_value::TYPEID_FUNCTION || &held->unchecked_as_function() != &copy.unchecked_as_function();
		}
		env.define(name_id, std::move(copy));
	}

	void refresh_format_aliases(parallel_worker_slot& slot) {
		slot.format_aliases.clear();
		for (const auto& [name_id, row] : slot.format_rows) { slot.format_aliases.push_back({ row.identity, &row }); }
	}

	// The statement enters the worker's context: its code loaded, limits re-sliced, the budget clock re-armed, what a prior region
	// left cleared (it may have ended mid-chunk on an error), the host-function copies whose program-scope binding changed minted
	// again (parallel_host_copy). The binding's script-function copies stay - that is the point
	void enter_worker(engine& eng, parallel_statement_binding& binding, std::chrono::nanoseconds budget) {
		parallel_worker_slot& slot = binding.worker;
		slot.bind(&binding);
		slice_worker_limits(eng, slot);
		slot.deferred_reports.clear();
		slot.deferred_outputs.clear();
		slot.pending_script_layers.clear();
		slot.borrows.clear();
		slot.deferred_releases.clear();
		slot.backend->configure_parallel_worker(binding.root_env, slot.env_epoch_sink.get(), &slot.limits, budget);
		if (std::exchange(slot.code_freed, false) && slot.vm) { slot.vm->release_pooled_frames(); }
		slot.backend->drop_outdated_code();
		for (const uint64_t name_id : binding.host_functions) { define_host_copy(eng, slot, *binding.root_env, name_id); }
		slot.error.reset();
	}

	// The chunk loop a worker runs in-script: one host entry per region, zero calls per element
	// in inline mode. __c is the loop variable (slot 0 = the body's own parameter slot; the
	// by-ref form binds the chunk's cursor reference once and follows it, the by-value form
	// declares __c from the cursor's element per iteration), __n past which no element is left, __k the
	// counter; __jai_parallel_advance re-points the cursor and yields __k + 1 (an opcode on the
	// vm, a native on the interpreter), so a `continue` in the body reaches it through the
	// for-update. The placeholder call is replaced by the body block; __n/__k are renumbered
	// past the body's frame slots.
	// Built per arity (the zip walks m arrays with m loop variables): params `var& __c0 .. __c{m-1},
	// int __n`; a by-value loop variable that keeps its copy is declared by `auto __cj = __jai_parallel_element(j);`
	// at the top of each iteration, a local as in the serial loop: one copy, and one end with the iteration. Inline mode grafts
	// the body in place of the placeholder, call mode calls the body function per element (a `return` inside a nested loop keeps
	// its meaning).
	// A by-value binding whose copy a program can observe (a user copy constructor or a destructor in the type's tree; an untyped
	// binding may hold anything): a region binds it by the copy a serial call makes, never in place
	bool binding_copy_observable(engine& eng, const type_info_ptr& t) {
		admission_builder probe(eng);
		return probe.type_runs_destructor(t);
	}

	// A by-value element binding a worker reads where it lies: the body gives its copy no reason to exist (the walk's verdict,
	// the rule a serial proof holds its parameter to) and no program can observe the copy
	bool element_binds_in_place(engine& eng, const parallel_admission& adm, const parameter& p) {
		return !p.is_reference && !adm.element_reach_all && !adm.element_mutated && !binding_copy_observable(eng, p.type);
	}

	// The walk of one array: over each block the statement's own loop (build_chunk_wrapper gives it the statement's variable), its array the
	// worker's node over the block's elements, so an element costs what the serial loop's does
	std::string walk_skeleton_source(bool call_mode) {
		return "function __jai_parallel_chunk(int __n) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { for (auto& __c0 : __jai_parallel_element()) { " +
		       std::string(call_mode ? "__jai_parallel_body(__c0)" : "__jai_parallel_placeholder()") + "; } } }";
	}

	std::string chunk_skeleton_source(size_t arity, const std::vector<bool>& declared, bool call_mode) {
		std::string src = "function __jai_parallel_chunk(";
		for (size_t j = 0; j < arity; ++j) { src += "var& __c" + std::to_string(j) + ", "; }
		src += "int __n) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { ";
		if (call_mode) {
			src += "__jai_parallel_body(";
			for (size_t j = 0; j < arity; ++j) { src += (j ? ", __c" : "__c") + std::to_string(j); }
			src += "); ";
		} else {
			for (size_t j = 0; j < arity; ++j) {
				if (declared[j]) { src += "auto __c" + std::to_string(j) + " = __jai_parallel_element(" + std::to_string(j) + "); "; }
			}
			src += "__jai_parallel_placeholder(); ";
		}
		src += "} }";
		return src;
	}

	// The counted form's: over each block the statement's own loop, its variable the counter and its step as written (__s where that is no
	// literal), so an element costs what the serial loop's does. __e, a value of the sequence, is where the block's elements end
	std::string counted_skeleton_source(const parallel_for_stmt& stmt, bool call_mode) {
		const std::vector<expression_ptr>& range = static_cast<const call_expr*>(stmt.container.get())->arguments;   // [a, b, k, comparison, step kind]
		const auto literal = [&range](size_t at) { return range[at]->get_type() == node_type::literal_expr ? &static_cast<const literal_expr*>(range[at].get())->value : nullptr; };
		const script_int comparison = literal(3)->as_int(), kind = literal(4)->as_int();
		const std::string step = kind == 1 ? "++__c0" : kind == -1 ? "--__c0" :
			std::string(kind > 0 ? "__c0 += " : "__c0 -= ") + (literal(2) ? std::to_string(literal(2)->as_int()) : "__s");
		return "function __jai_parallel_chunk(int __c0, int __n, int __s) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { "
		       "__c0 = __jai_parallel_counted(); int __e = __jai_parallel_run_end(); for (; __c0 " + std::string(comparison <= 1 ? "<" : ">") + " __e; " + step + ") { " +
		       (call_mode ? "__jai_parallel_body(__c0)" : "__jai_parallel_placeholder()") + "; } } }";
	}

	// parallel_transform's chunk loop = the zip `o = fn(x)`: fn per element in-loop (its by-value
	// parameter binds the element in place when the admission proved it read-only, else copies as
	// it always did), the call result a temporary that moves into the output slot through the
	// second cursor - nothing else per element
	constexpr const char* k_parallel_chunk_transform =
		"function __jai_parallel_tchunk(var& __c0, var& __c1, int __n) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { __c1 = __jai_parallel_fn(__c0); } }";

	std::shared_ptr<function_decl> parse_chunk_skeleton(engine& eng, const char* source) {
		const auto templates = engine_access::get_registered_template_types(eng);
		lexer lex(source, engine_access::get_symbolizer(eng));
		auto tokens = lex.tokenize();
		parser parse(tokens, engine_access::get_symbolizer(eng), &eng, templates, "<parallel_for>");
		auto decls = parse.parse();
		if (!decls || decls.value().empty() || decls.value().front()->get_type() != node_type::function_decl) {
			throw runtime_error("parallel_for: chunk wrapper failed to parse (internal)");
		}
		auto skeleton = std::static_pointer_cast<function_decl>(decls.value().front());
		// No checker reads a skeleton: a name it declares `int` is stamped here as a checked one is, or a class's `<` anywhere may answer `__k < __n`
		std::unordered_map<std::string_view, const type_info*> ints;
		const auto declares = [&](std::string_view name, const type_info_ptr& type, bool reference) {
			if (type && !reference && type->base_type == script_value_type::jai_int_type) { ints.emplace(name, type.get()); }
		};
		for (const parameter& p : skeleton->parameters) { declares(p.name, p.type, p.is_reference); }
		detail::body_walker walker;
		walker.symbolizer = engine_access::get_symbolizer(eng);
		walker.on_variable = [&](const variable_decl& v) { declares(v.name, v.type, v.type && v.type->is_reference()); };
		walker.on_identifier = [&](identifier_expr* id) { if (const auto declared = ints.find(id->name); declared != ints.end()) { id->binding.declared_value = declared->second; } };
		walker.stmt(skeleton->body);
		return skeleton;
	}

	// Renumber the skeleton's own slots (__n, __k, and the counted form's __e and __s) past the body's frame and rename __cj to loop
	// parameter j (its permanent name and symbol; the vm resolves frame locals by declared name)
	struct chunk_names {
		std::vector<std::pair<std::string_view, uint64_t>> params;   // (name, symbol) per loop variable
		std::vector<size_t> param_slots;                             // empty: loop variable j sits in slot j
		size_t n_slot = 0, k_slot = 0, e_slot = 0, s_slot = 0;
		size_t slot_of(size_t j) const { return j < param_slots.size() ? param_slots[j] : j; }
	};
	void renumber_chunk_slot(expression_ptr& e, const chunk_names& names) {
		if (!e) { return; }
		switch (e->get_type()) {
		case node_type::identifier_expr: {
			auto* id = static_cast<identifier_expr*>(e.get());
			if (id->name == "__n") { id->binding.slot_index = names.n_slot; }
			else if (id->name == "__k") { id->binding.slot_index = names.k_slot; }
			else if (id->name == "__e") { id->binding.slot_index = names.e_slot; }
			else if (id->name == "__s") { id->binding.slot_index = names.s_slot; }
			else if (id->name.size() > 3 && id->name.substr(0, 3) == "__c") {
				const size_t j = static_cast<size_t>(std::stoul(std::string(id->name.substr(3))));
				if (j < names.params.size()) { id->name = names.params[j].first; id->symbol_id = names.params[j].second; id->binding.slot_index = names.slot_of(j); }
			}
			return;
		}
		case node_type::binary_expr: {
			auto* b = static_cast<binary_expr*>(e.get());
			renumber_chunk_slot(b->left, names); renumber_chunk_slot(b->right, names);
			return;
		}
		case node_type::unary_expr:
			renumber_chunk_slot(static_cast<unary_expr*>(e.get())->operand, names);
			return;
		case node_type::assignment_expr: {
			auto* a = static_cast<assignment_expr*>(e.get());
			renumber_chunk_slot(a->target, names); renumber_chunk_slot(a->value, names);
			return;
		}
		case node_type::call_expr: {
			auto* c = static_cast<call_expr*>(e.get());
			for (auto& arg : c->arguments) { renumber_chunk_slot(arg, names); }
			return;
		}
		default:
			return;
		}
	}

	// Builds (once per statement) the chunk wrapper: skeleton by mode, the loop parameter
	// itself as parameter 0 (the body's slot 0), __n/__k past the body's frame, the body block
	// grafted in place of the placeholder (inline modes). Captured values are its last parameters in the frame's first slots, where the plain loop's
	// frame has them, and the body is a copy with its slots behind them. method: the loop is one of the object the body stands in, whose members it
	// reaches through its frame.
	std::shared_ptr<function_decl> build_chunk_wrapper(engine& eng, const parallel_for_stmt* stmt, const parallel_admission& adm, const type_info* element, const std::vector<parameter>& captured,
	                                                   bool method) {
		const bool inline_mode = stmt->chunk_mode == 1;
		const std::vector<parameter>& loop_params = stmt->body_fn_cache->parameters();
		const size_t arity = loop_params.size();
		const bool counted = stmt->counted(), walk = stmt->walks();
		// A by-value loop variable the body only reads binds its element in place (same reads,
		// no per-element copy); one it writes or uses whole keeps the copy
		std::vector<bool> declared(arity, false);
		for (size_t j = 0; j < arity; ++j) {
			declared[j] = inline_mode && !counted && !loop_params[j].is_reference && !element_binds_in_place(eng, adm, loop_params[j]);
		}
		auto decl = parse_chunk_skeleton(eng, (counted ? counted_skeleton_source(*stmt, !inline_mode) : walk ? walk_skeleton_source(!inline_mode)
		                                       : chunk_skeleton_source(arity, declared, !inline_mode)).c_str());
		chunk_names names;
		const size_t body_end = captured.size() + stmt->local_count;
		names.n_slot = body_end; names.k_slot = body_end + 1; names.e_slot = body_end + 2; names.s_slot = body_end + 3;
		for (size_t j = 0; j < arity; ++j) {
			names.param_slots.push_back(captured.size() + j);
			parameter lp = loop_params[j];
			lp.slot_index = names.slot_of(j);
			if (lp.symbol_id == UINT64_MAX) { lp.symbol_id = engine_access::symbolize(eng, lp.name); }
			names.params.emplace_back(engine_access::get_symbolizer(eng)->get_string(lp.symbol_id), lp.symbol_id);
			if (walk) { continue; }
			if (declared[j]) {
				decl->parameters[j].slot_index = names.s_slot + 1 + j;
			} else if (inline_mode) {
				lp.is_reference = !counted;
				if (counted) { lp.type = decl->parameters[j].type; }   // an int, auto as it may be spelled
				decl->parameters[j] = lp;
			}
		}
		if (inline_mode) {
			decl->parameters[walk ? 0 : arity].slot_index = names.n_slot;
			if (counted) { decl->parameters[arity + 1].slot_index = names.s_slot; }
			statement_ptr body = adm.script_functions.front().fn->body;
			if (!captured.empty()) {
				std::unordered_map<uint64_t, size_t> slots;
				for (const parameter& value : captured) {
					slots.emplace(value.symbol_id, slots.size());
					decl->parameters.push_back(value);
					decl->parameters.back().slot_index = slots.at(value.symbol_id);
				}
				body = clone_statement(eng, body, *adm.script_functions.front().fn, &slots);
			}
			if (method) {   // this.f and this.m(...), which over_captured_this left as members of a variable
				detail::body_walker walker;
				walker.symbolizer = engine_access::get_symbolizer(eng);
				walker.on_expression = [this_id = walker.symbolizer->get_this_id()](expression* e) {
					auto* const member = e->get_type() == node_type::member_expr ? static_cast<member_expr*>(e) : nullptr;
					if (!member || !member->object || member->object->get_type() != node_type::identifier_expr) { return; }
					if (static_cast<const identifier_expr*>(member->object.get())->symbol_id == this_id) { member->object = std::make_shared<this_expr>(member->object->location); }
				};
				walker.stmt(body);
			}
			const auto graft = [&](auto& self, block_stmt& block) -> void {
				for (auto& bd : block.declarations) {
					if (bd->get_type() == node_type::statement_decl && static_cast<statement_decl*>(bd.get())->statement->get_type() == node_type::range_for_stmt) {
						auto* loop = static_cast<range_for_stmt*>(static_cast<statement_decl*>(bd.get())->statement.get());
						const parameter& variable = loop_params[0];
						const type_info* const read = variable.type ? variable.type.get() : element;
						const script_value_type kind = read && !read->is_enum ? read->base_type : script_value_type::jai_any_type;
						const bool number = kind == script_value_type::jai_int_type || kind == script_value_type::jai_float_type || kind == script_value_type::jai_bool_type || kind == script_value_type::jai_char_type;
						loop->location = stmt->location;
						loop->element_type = variable.type;
						loop->auto_spelled = !variable.type;
						std::tie(loop->variable_name, loop->variable_name_id) = names.params[0];
						loop->variable_slot_index = names.slot_of(0);
						loop->is_reference = variable.is_reference || (!declared[0] && !number);   // a number's copy costs less than its place
						loop->is_const = variable.is_const;
						loop->var_ref_escaping = variable.ref_escaping;
						loop->auto_class_value_free = number;
						self(self, static_cast<block_stmt&>(*loop->body));
						continue;
					}
					if (bd->get_type() == node_type::statement_decl) {
						auto* loop = static_cast<for_stmt*>(static_cast<statement_decl*>(bd.get())->statement.get());
						if (loop->initializer) { static_cast<variable_decl*>(loop->initializer.get())->slot_index = names.k_slot; }
						renumber_chunk_slot(loop->condition, names);
						renumber_chunk_slot(loop->update, names);
						self(self, static_cast<block_stmt&>(*loop->body));
						continue;
					}
					if (bd->get_type() == node_type::variable_decl) {   // `auto __cj = __jai_parallel_element(j)` -> the loop variable, as the statement declares it
						auto* placed = static_cast<variable_decl*>(bd.get());
						if (counted) { placed->slot_index = names.e_slot; continue; }
						const size_t j = static_cast<size_t>(std::stoul(std::string(placed->name.substr(3))));
						auto local = std::make_shared<variable_decl>(bd->location, loop_params[j].type, names.params[j].first, names.params[j].second, placed->initializer);
						local->slot_index = names.slot_of(j);
						local->ref_escaping = loop_params[j].ref_escaping;
						local->is_const = loop_params[j].is_const;
						local->auto_spelled = !loop_params[j].type;
						bd = std::move(local);
						continue;
					}
					if (bd->get_type() != node_type::expression_decl) { continue; }
					auto* ed = static_cast<expression_decl*>(bd.get());
					if (ed->expression && ed->expression->get_type() == node_type::assignment_expr) {
						renumber_chunk_slot(ed->expression, names);   // `__c0 = __jai_parallel_counted()` -> the loop variable
						continue;
					}
					if (ed->expression && ed->expression->get_type() == node_type::call_expr) {
						auto* call = static_cast<call_expr*>(ed->expression.get());
						if (call->callee->get_type() == node_type::identifier_expr &&
						    static_cast<identifier_expr*>(call->callee.get())->name == "__jai_parallel_placeholder") {
							bd = std::make_shared<statement_decl>(bd->location, body);
						}
					}
				}
			};
			graft(graft, static_cast<block_stmt&>(*decl->body));
			decl->local_count = names.s_slot + 1 + arity;
			decl->name = stmt->body_fn_cache->name;   // the loop's frame is the body's (debug::stack)
		}
		decl->shared_params_cache = std::make_shared<const std::vector<parameter>>(decl->parameters);   // the lanes enter one declaration
		return decl;
	}

	// An exact deep copy of a statement subtree with its stamps (copy_body): fn's body is
	// shared with its ordinary callers, so the graft below works on a copy. capture_slots: names that get the frame's first slots, before fn's own
	statement_ptr clone_statement(engine& eng, const statement_ptr& stmt, const script_defined_function& fn, const std::unordered_map<uint64_t, size_t>* capture_slots) {
		std::vector<declaration_ptr> decls;
		decls.push_back(std::make_shared<statement_decl>(stmt->location, stmt));
		const size_t ahead = capture_slots ? capture_slots->size() : 0;
		const ast_frame_context context{fn.local_count + ahead, fn.parameters(), 0, ahead, capture_slots};
		auto back = copy_body(decls, &eng, *engine_access::get_symbolizer(eng), context);
		if (back.size() != 1 || back[0]->get_type() != node_type::statement_decl) {
			throw runtime_error("parallel_transform: body clone failed (internal)");
		}
		return static_cast<statement_decl*>(back[0].get())->statement;
	}

	// Top-level `return e;` of the grafted fn body becomes `out = e; continue;` (`return;` just
	// continues: the output slot keeps its null) - the continue reaches the loop's advance. fn's
	// declared return type converts through cast<T>, the conversion the typed return applied.
	struct transform_return_ctx {
		engine* eng = nullptr;
		std::string_view out_name;
		uint64_t out_symbol = UINT64_MAX;
		size_t out_slot = 0;
		type_info_ptr cast_to;   // null: no conversion (auto / var / reference return)
		std::string_view cast_owner;   // the function whose return conversion and text cast_to stands for
		bool discard_value = false;   // the value is evaluated and dropped: nothing is stored
	};
	void rewrite_transform_returns(statement_ptr& slot, size_t loop_depth, transform_return_ctx& ctx) {
		if (!slot) { return; }
		switch (slot->get_type()) {
		case node_type::return_stmt: {
			if (loop_depth != 0) { return; }   // never reached: nested returns select call mode
			auto* r = static_cast<return_stmt*>(slot.get());
			const uint8_t proof = r->static_return_proof;   // a proven same-type return needs no cast, as the typed return skipped its conversion
			std::vector<declaration_ptr> decls;
			if (r->value && ctx.discard_value) {
				if (r->value->get_type() != node_type::identifier_expr) {   // `return acc;` names what the element already wrote
					decls.push_back(std::make_shared<expression_decl>(r->location, r->value));
				}
			} else if (r->value) {
				auto target = std::make_shared<identifier_expr>(r->location, ctx.out_name, ctx.out_symbol);
				target->binding.slot_index = ctx.out_slot;
				expression_ptr value = r->value;
				if (ctx.cast_to && proof != proof_same_type) {
					auto converted = std::make_shared<cast_expr>(r->location, ctx.cast_to, false, value);
					converted->return_of = ctx.cast_owner;
					value = std::move(converted);
				}
				token eq(token_type::equal, std::string_view("="), r->location);
				decls.push_back(std::make_shared<expression_decl>(r->location, std::make_shared<assignment_expr>(r->location, target, eq, value)));
			}
			decls.push_back(std::make_shared<statement_decl>(r->location, std::make_shared<continue_stmt>(r->location)));
			slot = std::make_shared<block_stmt>(r->location, std::move(decls));
			return;
		}
		case node_type::block_stmt:
			for (auto& d : static_cast<block_stmt*>(slot.get())->declarations) {
				if (d && d->get_type() == node_type::statement_decl) {
					rewrite_transform_returns(static_cast<statement_decl*>(d.get())->statement, loop_depth, ctx);
				}
			}
			return;
		case node_type::if_stmt: {
			auto* n = static_cast<if_stmt*>(slot.get());
			rewrite_transform_returns(n->then_statement, loop_depth, ctx);
			rewrite_transform_returns(n->else_statement, loop_depth, ctx);
			return;
		}
		case node_type::while_stmt:
			rewrite_transform_returns(static_cast<while_stmt*>(slot.get())->body, loop_depth + 1, ctx); return;
		case node_type::for_stmt:
			rewrite_transform_returns(static_cast<for_stmt*>(slot.get())->body, loop_depth + 1, ctx); return;
		case node_type::range_for_stmt:
			rewrite_transform_returns(static_cast<range_for_stmt*>(slot.get())->body, loop_depth + 1, ctx); return;
		case node_type::try_stmt: {
			auto* n = static_cast<try_stmt*>(slot.get());
			rewrite_transform_returns(n->try_block, loop_depth, ctx);
			rewrite_transform_returns(n->catch_block, loop_depth, ctx);
			return;
		}
		case node_type::switch_stmt: {
			auto* n = static_cast<switch_stmt*>(slot.get());
			for (auto& c : n->cases) { for (auto& st : c->body) { rewrite_transform_returns(st, loop_depth, ctx); } }
			if (n->default_case) { for (auto& st : n->default_case->body) { rewrite_transform_returns(st, loop_depth, ctx); } }
			return;
		}
		default:
			return;
		}
	}

	// The transform's chunk wrapper for fn: fn's body grafted in - its parameter bound to the input
	// cursor in place, its returns stored through the output cursor - when fn only reads its
	// parameter (no store through it, no mutating method, no whole use: the copy it would have
	// made is unobservable) and returns only from its top level; otherwise the call form, which
	// copies for a mutating fn exactly as before. Built once per fn body.
	constexpr const char* k_parallel_chunk_transform_inline =
		"function __jai_parallel_tchunk(var& __c0, var& __c1, int __n) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { __jai_parallel_placeholder(); } }";

	std::shared_ptr<function_decl> build_transform_wrapper(engine& eng, const std::shared_ptr<script_defined_function>& fn, const parallel_admission& adm) {
		body_control_scan scan;
		statement_ptr body_view = fn->body;
		scan_parallel_body_control(body_view, 0, scan);
		const bool inline_ok = !scan.nested_return && fn->parameters().size() == 1 && element_binds_in_place(eng, adm, fn->parameters()[0]);
		if (!inline_ok) { return parse_chunk_skeleton(eng, k_parallel_chunk_transform); }
		auto decl = parse_chunk_skeleton(eng, k_parallel_chunk_transform_inline);
		decl->name = fn->name;
		const size_t n_locals = fn->local_count;   // fn's frame: parameter 0 + its locals
		parameter in_param = fn->parameters()[0];
		in_param.slot_index = 0;
		in_param.is_reference = true;   // in place: the proof above makes the copy unobservable
		if (in_param.symbol_id == UINT64_MAX) { in_param.symbol_id = engine_access::symbolize(eng, in_param.name); }
		chunk_names names;
		names.params.emplace_back(engine_access::get_symbolizer(eng)->get_string(in_param.symbol_id), in_param.symbol_id);
		const uint64_t out_symbol = engine_access::symbolize(eng, "__c1");
		names.params.emplace_back(engine_access::get_symbolizer(eng)->get_string(out_symbol), out_symbol);
		names.param_slots = { 0, n_locals };
		names.n_slot = n_locals + 1; names.k_slot = n_locals + 2;
		decl->parameters[0] = in_param;
		decl->parameters[1].slot_index = n_locals;
		decl->parameters[2].slot_index = names.n_slot;
		transform_return_ctx rctx;
		rctx.eng = &eng;
		rctx.out_name = names.params[1].first;
		rctx.out_symbol = out_symbol;
		rctx.out_slot = n_locals;
		const return_conv conv = classify_return_conv(fn->return_type.get());
		if (conv != return_conv::none && conv != return_conv::ref) { rctx.cast_to = fn->return_type; rctx.cast_owner = fn->name; }
		statement_ptr grafted = clone_statement(eng, body_view, *fn);
		rewrite_transform_returns(grafted, 0, rctx);
		auto* body_block = static_cast<block_stmt*>(decl->body.get());
		for (auto& d : body_block->declarations) {
			if (d->get_type() != node_type::statement_decl) { continue; }
			auto& st = static_cast<statement_decl*>(d.get())->statement;
			if (!st || st->get_type() != node_type::for_stmt) { continue; }
			auto* loop = static_cast<for_stmt*>(st.get());
			if (loop->initializer && loop->initializer->get_type() == node_type::variable_decl) {
				static_cast<variable_decl*>(loop->initializer.get())->slot_index = names.k_slot;
			}
			renumber_chunk_slot(loop->condition, names);
			renumber_chunk_slot(loop->update, names);
			auto* inner = static_cast<block_stmt*>(loop->body.get());
			for (auto& bd : inner->declarations) {
				if (bd->get_type() != node_type::expression_decl) { continue; }
				auto* ed = static_cast<expression_decl*>(bd.get());
				if (ed->expression && ed->expression->get_type() == node_type::call_expr) {
					auto* call = static_cast<call_expr*>(ed->expression.get());
					if (call->callee->get_type() == node_type::identifier_expr &&
					    static_cast<identifier_expr*>(call->callee.get())->name == "__jai_parallel_placeholder") {
						bd = std::make_shared<statement_decl>(bd->location, grafted);
					}
				}
			}
		}
		decl->local_count = n_locals + 3;
		return decl;
	}

	std::unique_ptr<parallel_worker_slot> make_worker(engine& eng) {
		auto worker = std::make_unique<parallel_worker_slot>();
		worker->env_epoch_sink = std::make_unique<string_symbolizer>();
		const auto no_statement = std::make_shared<environment>(worker->env_epoch_sink.get());
		if (eng.get_backend_type() == backend_type::vm) {
			auto backend = std::make_unique<vm::vm_backend>(engine_access::get_symbolizer(eng), no_statement);
			worker->vm = backend.get();
			worker->backend = std::move(backend);
		} else {
			worker->backend = detail::make_interpreter_backend(engine_access::get_symbolizer(eng), no_statement);
		}
		worker->backend->set_engine_reference(&eng);
		return worker;
	}

	// The scope a worker's copy of a function closes over: `outer`, and for one written in a class's code a scope that answers for the class, as the
	// closure of the program's function does
	std::shared_ptr<environment> worker_closure_scope(std::shared_ptr<environment> outer, const parallel_worker_slot& worker, const class_definition* written_in) {
		if (!written_in) { return outer; }
		auto result = std::make_shared<environment>(std::move(outer), worker.env_epoch_sink.get());
		result->set_access_context(const_cast<class_definition*>(written_in));
		return result;
	}

	// What a called name holds in a worker: its own copy of the function, closed over the scope the function's names resolve in there, or a
	// set of such copies: of every member, since the body and class code may call the name with other argument counts. stamped: the copies
	// take the live functions' read-only parameter proofs (alias_stamps). A class's static runs over its class, whose count is the worker's own, or
	// as the plain function the vm runs a program's as (vm_backend::static_free_twin)
	script_value worker_callee(engine& eng, parallel_statement_binding& binding, const parallel_admission::called_function& callee,
	                           std::shared_ptr<environment> scope, bool stamped) {
		class_definition* const cls = static_class_of(callee);
		const bool plain_static = cls && !callee.set && binding.worker.vm && binding.worker.vm->static_needs_no_scope(*cls, *callee.fn->decl);
		if (cls && !plain_static) {
			const auto held = std::make_shared<std::shared_ptr<class_definition>>(cls->shared_from_this());
			scope = std::make_shared<environment>(std::move(scope), binding.worker.env_epoch_sink.get(), std::shared_ptr<class_definition>(held, cls));
		}
		const auto copy_of = [&](const std::shared_ptr<script_defined_function>& source) {
			class_definition* const written_in = plain_static ? cls : cls || (source->decl && source->decl->is_static) ? nullptr : source->access_class;   // a static's scope is its class's
			auto copy = std::make_shared<script_defined_function>(source->name, std::vector<parameter>(source->parameters()), source->return_type, source->body,
			                                                      plain_static ? scope : worker_closure_scope(scope, binding.worker, written_in), source->local_count);
			copy->unit = source->unit;
			copy->access_class = written_in;
			if (stamped && source->alias_candidate) {
				copy->alias_candidate = true;
				binding.alias_stamps.emplace_back(source, copy);
			}
			if (!callee.set) { copy->decl = source->decl; }   // a call that leaves parameters out enters a form of it
			if (binding.worker.vm) { binding.uncompiled.push_back(copy); }
			return copy;
		};
		const auto value_of = [&eng](std::shared_ptr<script_defined_function> fn) {
			script_callable payload;
			payload.fn = std::move(fn);
			return script_value::make_function(script_callable_thunk{ &eng, std::move(payload) }, &eng);
		};
		if (!callee.set) { return value_of(copy_of(callee.fn)); }
		auto set = std::make_shared<function_overload_set>();
		set->name_id = callee.set->name_id;
		set->home = callee.set->home;
		set->last_on_miss = callee.set->last_on_miss;
		for (const script_value& held : callee.set->values) {
			const script_callable* member = payload_from_function_value(held);
			if (!member || member->kind != script_callable::kind_type::function || !member->fn) { continue; }   // a coroutine, which no walked call can select
			set->members.push_back(copy_of(member->fn));
			set->values.push_back(value_of(set->members.back()));
		}
		script_callable payload;
		payload.kind = script_callable::kind_type::overload_set;
		payload.more().overloads = std::move(set);
		return script_value::make_function(script_callable_thunk{ &eng, std::move(payload) }, &eng);
	}

	// A new binding's functions and chunk loop, its statement entered (enter_worker)
	void provision_binding(engine& eng, const parallel_statement& statement, parallel_statement_binding& binding, bool method) {
		const parallel_admission& adm = statement.adm;
		parallel_worker_slot* const slot = &binding.worker;   // the engine keeps its workers: the natives below hold it
		const bool body_apart = binding.body_apart;
		// Per-worker copies of every callable the body needs: fresh script_defined_function
		// objects (own parameters vector, own backend_body_cache, closure_env = the worker
		// root) minted as script_callable_thunks - the backends' call paths RECOVER the
		// payload (target<script_callable_thunk>) and dispatch in-loop on the CALLING
		// worker's own backend, exactly like any script function. (The old anonymous
		// lambda was opaque: every worker call crossed the from-scratch native boundary,
		// ~8.3k cycles per element vs an in-loop frame push - 62% of worker time in the
		// particles region.) The thunk's operator() fallback would route to the ENGINE's
		// backend - unreachable from admitted bodies: only direct calls to statically-
		// known functions are admitted, and function VALUES cannot be captured or stored.
		// Deep parameter copy ON PURPOSE: parameter's mutable symbol_id/slot_index
		// lazy fills stay worker-private (the shared-storage mints are main-thread)
		const std::shared_ptr<script_defined_function>& root = adm.script_functions.front().fn;
		std::vector<parameter> params(root->parameters());
		if (adm.transform_cursor && !params.empty() && element_binds_in_place(eng, adm, params[0])) {
			params[0].is_reference = true;   // read-only by-value element: bind the chunk's element in place, no copy
		}
		const std::shared_ptr<environment> body_scope = worker_closure_scope(binding.root_env, *slot, adm.body_class);
		binding.fn_payload.fn = std::make_shared<script_defined_function>(root->name, std::move(params), root->return_type, root->body, body_scope, root->local_count);
		binding.fn_payload.fn->unit = root->unit;
		binding.fn_payload.fn->access_class = const_cast<class_definition*>(adm.body_class);
		binding.fn_payload.fn->alias_candidate = root->alias_candidate;
		if (root->alias_candidate) { binding.alias_stamps.emplace_back(root, binding.fn_payload.fn); }
		if (slot->vm) { binding.uncompiled.push_back(binding.fn_payload.fn); }
		for (size_t i = 1; i < adm.script_functions.size(); ++i) {
			const auto& callee = adm.script_functions[i];
			if (body_apart || callee.space_id) { continue; }   // pin_methods makes these
			binding.root_env->define(callee.name_id, worker_callee(eng, binding, callee, binding.root_env, /*stamped*/ true));
		}
		for (const auto& callee : adm.host_functions) {
			if (body_apart && !callee.in_body) { continue; }
			binding.host_functions.push_back(callee.name_id);
			define_host_copy(eng, *slot, *binding.root_env, callee.name_id);
		}
		const function_decl& loop = *statement.chunk_wrapper;
		binding.root_env->define(engine_access::symbolize(eng, adm.inplace_root ? "__jai_parallel_body" : "__jai_parallel_fn"),
			script_value::make_function(script_callable_thunk{ &eng, binding.fn_payload }, &eng));
		// The interpreter calls these natives; the vm compiles the names to opcodes
		binding.root_env->define(engine_access::symbolize(eng, "__jai_parallel_advance"),
			script_value::make_function([slot, eng_ptr = &eng](const std::vector<script_value>& args) -> checked_result<script_value> {
				if (detail::memory_body_starts(slot->limits)) [[unlikely]] { return checked_result<script_value>(detail::raise_memory_cap(slot->limits)); }
				if (!slot->sched.advance()) { return script_value(std::numeric_limits<script_int>::max(), eng_ptr); }
				point_parallel_cursors(slot->cursors, slot->sched);
				return script_value(args[0].deref().as_int() + 1, eng_ptr);
			}, &eng));
		binding.root_env->define(engine_access::symbolize(eng, "__jai_parallel_element"),
			script_value::make_function([slot, eng_ptr = &eng](const std::vector<script_value>& args) -> checked_result<script_value> {
				const size_t which = args.empty() ? 0 : static_cast<size_t>(args[0].deref().as_int());
				if (which >= slot->cursors.size()) { return script_value(std::monostate{}, eng_ptr); }
				return slot->cursors[which];
			}, &eng));
		binding.root_env->define(engine_access::symbolize(eng, "__jai_parallel_counted"),
			script_value::make_function([slot, eng_ptr = &eng](const std::vector<script_value>&) -> checked_result<script_value> {
				if (!slot->counted) { return script_value(std::monostate{}, eng_ptr); }
				return script_value(static_cast<script_int>(slot->counted->at(slot->sched.index)), eng_ptr);
			}, &eng));
		binding.root_env->define(engine_access::symbolize(eng, "__jai_parallel_run_end"),
			script_value::make_function([slot, eng_ptr = &eng](const std::vector<script_value>&) -> checked_result<script_value> {
				if (!slot->counted) { return script_value(std::monostate{}, eng_ptr); }
				return script_value(static_cast<script_int>(slot->counted->at(slot->sched.run_end())), eng_ptr);
			}, &eng));
		if (method) {
			binding.chunk_payload.kind = script_callable::kind_type::method;
			binding.chunk_payload.more().ast = statement.chunk_wrapper;
			binding.chunk_payload.more().cls = const_cast<class_definition*>(adm.body_class)->shared_from_this();
			binding.chunk_payload.more().definition_env = binding.root_env;
			return;
		}
		auto chunk_fn = std::make_shared<script_defined_function>(
			loop.name, std::vector<parameter>(loop.parameters), loop.return_type,
			loop.body, body_scope, loop.local_count);
		chunk_fn->access_class = binding.fn_payload.fn->access_class;   // a walked body stands in the loop itself
		if (slot->vm) { binding.uncompiled.push_back(chunk_fn); }
		binding.chunk_payload.kind = script_callable::kind_type::function;
		binding.chunk_payload.fn = chunk_fn;
	}

	// The keys the elements a lane begins share with others': the lane's copy goes into each place, which the map finds as the program's object
	// (note_worker_key), and the program's handle, its count untouched, waits for the join
	void own_shared_keys(parallel_worker_slot& ctx, size_t first, size_t end) {
		const auto at_element = [](const parallel_engine_state::element_shared_part& part, size_t element) { return part.element < element; };
		for (auto at = std::lower_bound(ctx.shared_keys->begin(), ctx.shared_keys->end(), first, at_element); at != ctx.shared_keys->end() && at->element < end; ++at) {
			script_value& copy = ctx.key_copies.try_emplace(at->object, std::monostate{}, nullptr).first->second;
			if (copy.is_null()) { copy = at->key_at->parallel_detached_copy(at->map->owner, nullptr, &ctx.view); }
			at->map->note_worker_key();
			ctx.deferred_releases.push_back({ at->element, copy });
			ctx.deferred_releases.back().value.set_type_info(at->key_at->get_type_info());
			std::swap(ctx.deferred_releases.back().value, *at->key_at);
		}
	}

	// In-place worker loop (parallel_for): by-ref bodies bind each iteration to the
	// pre-minted element reference - the body mutates the caller's element directly
	// under chunk exclusivity. Plain-auto bodies read the element through the cursor
	// (the by-value binding clones per value semantics - zero side effects). No
	// output, results discarded. Every refcount touched is element-internal
	// (normalization made elements exclusive) or worker-private: single-threaded.
	void run_worker_chunk(parallel_worker_slot& ctx, engine& eng) {
		if (ctx.count == 0) { return; }
		if (ctx.block_pools_owner != std::this_thread::get_id()) {   // the slot's first chunk, or its thread pool was rebuilt
			script_value::own_block_pools(ctx.block_pools);
			ctx.block_pools_owner = std::this_thread::get_id();
		}
#ifdef JAISCRIPT_LANE_COUNTS
		struct lane_scope {
			uint32_t outer = std::exchange(counting_lane, 0);
			~lane_scope() { counting_lane = outer; }
		} counts_as_lane;
		counting_lane = static_cast<uint32_t>(engine_access::parallel_state(eng).region_token << k_lane_bits) | (ctx.sched.worker + 1);
#endif
		// shared blocks: a thread claims its first block when it starts, so one that wakes late holds none back
		if (ctx.sched.schedule) {
			if (!ctx.sched.take(ctx.sched.schedule->next.fetch_add(1, std::memory_order_relaxed))) { return; }
			ctx.begin = ctx.sched.index;
		} else {
			ctx.sched.index = ctx.begin;
		}
		// ONE script entry per chunk: the wrapper loops in-script, calling the body per element
		// with the chunk's cursor reference and advancing it through the worker's intrinsic. The
		// failing element, when any, is the schedule's index (the advance runs after a body call).
		point_parallel_cursors(ctx.cursors, ctx.sched);
		if (ctx.vm) { ctx.vm->set_parallel_cursors(&ctx.cursors, &ctx.sched, ctx.counted ? &*ctx.counted : nullptr); }
		struct cursor_reset {
			parallel_worker_slot& c;
			~cursor_reset() {
				if (c.vm) {
					c.vm->set_parallel_cursors(nullptr);
					c.vm->release_region_strings();   // published nodes belong to the main thread from here
				}
				c.drop_own_copies();
			}
		} cursor_guard{ ctx };
		// The outer catch holds what escapes the backend, or the inner handler's own allocation: a pool
		// worker's chunk has no caller to throw to, so it fails the region in iteration order like any error
		try {
			try {
				if (ctx.shared_keys) {
					own_shared_keys(ctx, ctx.begin, ctx.sched.block_end);
					ctx.sched.lane = &ctx;
					ctx.sched.block_begins = [](void* lane, size_t first, size_t end) { own_shared_keys(*static_cast<parallel_worker_slot*>(lane), first, end); };
				}
				auto r = ctx.backend->execute_callable(ctx.bound->chunk_payload, ctx.call_args);
				if (ctx.backend->is_unwinding()) {
					ctx.error = parallel_worker_error{ ctx.sched.index,
						make_error_code(runtime_error_code::evaluation_failed),
						ctx.backend->get_current_exception().what(),
						ctx.limits.terminal_error, {} };
				} else if (!r) {
					ctx.error = parallel_worker_error{ ctx.sched.index, r.error(),
						format_error(r, *engine_access::get_symbolizer(eng)), ctx.limits.terminal_error, {} };
				}
			} catch (const std::exception& e) {
				ctx.error = parallel_worker_error{ ctx.sched.index, make_error_code(runtime_error_code::cpp_exception),
					e.what(), ctx.limits.terminal_error, {} };
			}
		} catch (...) {
			ctx.error = parallel_worker_error{ ctx.sched.index, make_error_code(runtime_error_code::cpp_exception),
				std::string(), ctx.limits.terminal_error, std::current_exception() };
		}
		ctx.backend->drop_unwind();   // a thrown value dies in its lane; an error that leaves a handler still carries the one it caught
	}

	// ============================== BARRIER HELPERS ==============================

#ifndef NDEBUG
	// Where an array's elements stand: the same for the program's array and for a worker's node that borrows or lends them (null: numbers, whose reads count nothing)
	const void* elements_of(const script_array& a_array) {
		const script_array& array = a_array.lent_from() ? *a_array.lent_from() : a_array;
		switch (array.kind()) {
		case script_array::kind_t::hetero: return array.values().data();
		case script_array::kind_t::str: return array.strs().data();
		case script_array::kind_t::obj: return array.is_inline() ? nullptr : static_cast<const void*>(array.boxed_objs().data());
		default: return nullptr;
		}
	}
	// What a value holds, as one number that any one changed word changes. A handle below the value itself counts as a handle, whatever its object holds
	// lent: with the elements a worker's node borrows, for which one worker's digest answers. Of an array the lanes write, wherever the program's own
	// elements hold it, the size alone: a lane that copies such an element withholds it. region: the one about to run, whose lanes only read what the value
	// holds of the program's own nodes, each marked so (control_block_base::lanes_only_read), but the elements of an array the loop walks: a lane counts in its own.
	// k_elements_own, over an array the loop walks: what its elements hold loses the mark, a captured array that is one's key or the element itself among it
	constexpr uint32_t k_elements_own = ~0u;
	uint64_t content_digest(const script_value& a_value, const captured_arrays& arrays, bool lent = true, uint32_t region = 0, const std::vector<const void*>* walked = nullptr) {
		uint64_t result = 14695981039346656037ull;
		const auto mix = [&result](uint64_t word) { result = (result ^ word) * 1099511628211ull; };
		const auto mix_bytes = [&mix](const void* data, size_t bytes) {
			mix(bytes);
			const auto* at = static_cast<const unsigned char*>(data);
			for (; bytes >= sizeof(uint64_t); at += sizeof(uint64_t), bytes -= sizeof(uint64_t)) {
				uint64_t word;
				std::memcpy(&word, at, sizeof(word));
				mix(word);
			}
			for (; bytes != 0; ++at, --bytes) { mix(*at); }
		};
		struct item { script_value value; bool programs; };   // programs: a node of the program's own; under k_elements_own, an element
		const bool unmarks = region == k_elements_own;
		bool top = true;
		std::vector<item> work{ { a_value, false } };
		const auto only_read = [&](const auto* node, bool programs) {
			if (!region || !node || !(programs || unmarks)) { return; }
			control_block_base* const counts = cb_from_object(const_cast<std::remove_const_t<std::remove_pointer_t<decltype(node)>>*>(node));
			if (unmarks) { counts->pass_to_another_lane(); } else { counts->lanes_only_read(region); }
		};
		const auto add_object = [&](const script_value::object_holder& object, bool programs) {
			only_read(&object, programs);
			mix(object.is_instance());
			if (object.is_instance()) { object.unchecked_instance()->for_each_field([&](uint64_t id, script_value& field) { mix(id); work.push_back({ field, programs && !unmarks }); }); }
		};
		const auto add_array = [&](const script_array& array, bool programs) {
			mix(static_cast<uint64_t>(array.kind()));
			mix(array.size());
			if (!unmarks && ((!lent && array.borrows_elements()) || arrays.writes(&array))) { return; }
			const bool walks = walked && std::find(walked->begin(), walked->end(), elements_of(array)) != walked->end();
			only_read(&array, programs && !walks);
			programs = unmarks ? top : (programs || array.borrows_elements()) && !walks;
			switch (array.kind()) {
			case script_array::kind_t::hetero: for (const script_value& element : array.values()) { work.push_back({ element, programs }); } break;
			case script_array::kind_t::i64: mix_bytes(array.ints().data(), array.ints().size() * sizeof(script_int)); break;
			case script_array::kind_t::f64: mix_bytes(array.floats().data(), array.floats().size() * sizeof(script_float)); break;
			case script_array::kind_t::str: for (const auto& text : array.strs()) { if (text) { only_read(text.get(), programs); mix_bytes(text->data(), text->size()); } } break;
			case script_array::kind_t::obj:
				if (array.is_inline()) {
					for (const script_value* cell = array.inline_element(0); cell != array.inline_element(array.size()); ++cell) { work.push_back({ *cell, programs }); }
				} else {
					for (const obj_slot& slot : (array.lent_from() ? *array.lent_from() : array).boxed_objs()) { work.push_back({ script_value(slot.handle, slot.tag, nullptr), programs }); }
				}
				break;
			default: mix_bytes(array.bytes().data(), array.bytes().size()); break;
			}
		};
		const auto workers_copy = [](const script_value& v) {
			const auto* const object = v.raw_storage_index() == script_value::TYPEID_OBJECT ? v.peek_object_holder() : nullptr;
			return v.raw_storage_index() == script_value::TYPEID_ARRAY ? v.unchecked_array_node()->worker_copy
			     : v.raw_storage_index() == script_value::TYPEID_MAP ? v.unchecked_as_map().worker_copy : object && object->is_instance() && object->unchecked_instance()->is_worker_copy();
		};
		const auto add_map = [&](const script_map& map, bool programs) {
			only_read(&map, programs);
			mix(map.size());
			map.for_each_unordered([&](const auto& entry) {   // builds no order a lane would have built
				assert(!(unmarks && workers_copy(entry.first)) && "a map in an array the lanes write keeps a worker's copy for a key past the region");
				work.push_back({ entry.first, programs });
				work.push_back({ entry.second, programs });
			});
		};
		for (; !work.empty(); top = false) {
			const bool programs = work.back().programs;
			script_value held = std::move(work.back().value);
			work.pop_back();
			if (held.withheld()) { continue; }
			script_value& v = held.deref();
			mix(v.raw_storage_index());
			switch (v.raw_storage_index()) {
			case script_value::TYPEID_INT: mix(static_cast<uint64_t>(v.unchecked_as_int())); break;
			case script_value::TYPEID_FLOAT: { const script_float number = v.unchecked_as_float(); mix_bytes(&number, sizeof(number)); break; }
			case script_value::TYPEID_CHAR: mix(static_cast<uint64_t>(v.unchecked_as_char())); break;
			case script_value::TYPEID_BOOL: mix(v.unchecked_as_bool()); break;
			case script_value::TYPEID_STRING: if (const auto& text = v.unchecked_get_string_storage()) { only_read(text.get(), programs); mix_bytes(text->data(), text->size()); } break;
			case script_value::TYPEID_UTF8_STRING: if (const auto& text = v.get_storage().get<strong_ptr<script_utf8>>()) { only_read(text.get(), programs); mix_bytes(text->bytes.data(), text->bytes.size()); } break;
			case script_value::TYPEID_VEC2: case script_value::TYPEID_IVEC2: case script_value::TYPEID_VEC3: case script_value::TYPEID_IVEC3:
			case script_value::TYPEID_VEC4: case script_value::TYPEID_COLOR:
				only_read(&v.unchecked_vec_node(), programs);
				mix_bytes(v.unchecked_vec_node().words, sizeof(v.unchecked_vec_node().words));
				break;
			case script_value::TYPEID_ARRAY: if (const script_array* array = v.unchecked_array_node()) { add_array(*array, programs); } break;
			case script_value::TYPEID_MAP: add_map(v.unchecked_as_map(), programs); break;
			case script_value::TYPEID_PARALLEL_BORROW:
				if (const script_array* array = v.parallel_borrow_array()) { add_array(*array, true); } else if (const script_map* map = v.parallel_borrow_map()) { add_map(*map, true); }
				break;
			case script_value::TYPEID_OBJECT: if (v.unchecked_object_handle() && (top || !v.is_shared_ptr_type() || (unmarks && programs))) { add_object(*v.unchecked_object_handle(), programs); } break;
			default: break;
			}
		}
		return result;
	}
#endif

	// A value that holds an object somewhere (an object has no detached copy)
	bool holds_objects(const script_value& v) {
		const script_value& value = v.deref();
		switch (value.raw_storage_index()) {
		case script_value::TYPEID_ARRAY: {
			const script_array* node = value.unchecked_array_node();
			if (node->kind() == script_array::kind_t::obj) { return true; }
			if (node->is_typed()) { return false; }
			for (const auto& element : node->values()) {
				if (holds_objects(element)) { return true; }
			}
			return false;
		}
		case script_value::TYPEID_MAP: {
			bool found = false;
			for (const auto& [key, element] : value.unchecked_as_map()) { found = found || holds_objects(key) || holds_objects(element); }
			return found;
		}
		case script_value::TYPEID_NULL: case script_value::TYPEID_INT: case script_value::TYPEID_FLOAT: case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL: case script_value::TYPEID_STRING: case script_value::TYPEID_UTF8_STRING:
		case script_value::TYPEID_VEC2: case script_value::TYPEID_IVEC2: case script_value::TYPEID_VEC3: case script_value::TYPEID_IVEC3:
		case script_value::TYPEID_VEC4: case script_value::TYPEID_COLOR:
			return false;
		default:
			return true;
		}
	}

	// A value that holds a math vector somewhere: its components are members a read may name
	bool holds_math(const script_value& v) {
		const script_value& value = v.deref();
		switch (value.raw_storage_index()) {
		case script_value::TYPEID_ARRAY: {
			const script_array* node = value.unchecked_array_node();
			if (node->is_typed()) { return script_array::is_vec_kind(node->kind()); }
			for (const auto& element : node->values()) {
				if (holds_math(element)) { return true; }
			}
			return false;
		}
		case script_value::TYPEID_MAP:
			for (const auto& [key, element] : value.unchecked_as_map()) {
				if (holds_math(key) || holds_math(element)) { return true; }
			}
			return false;
		default:
			return script_value::is_math_index(value.raw_storage_index());
		}
	}

	// The memos a construction fills, filled before the region freezes: the class's own and each script level's literal-chain
	// verdict
	void prime_construction_memos(class_definition& cls) {
		cls.prime_region_memos();
		for (const class_definition* level : cls.construction_order()) {
			if (!level || !level->is_script_class()) { continue; }
			(void)static_cast<const script_class_definition*>(level)->chain_initializers_all_literal();
			(void)static_cast<const script_class_definition*>(level)->picks_implicit_copy();
			if (engine* const eng = level->get_engine()) { (void)default_plan_of(static_cast<const script_class_definition&>(*level), *eng); }
		}
	}

	// Interns every shape a worker can mint from the seed before the tables freeze: each
	// type's T& twin and container components, and - when a type names a registered script
	// class - the class's field ladder (declared types, accessor ids) plus its registered
	// subclasses (a nested typed array's slot tag is whatever subclass sits there), so a class
	// reached only through a typed container warms exactly like the element's own. Memoized
	// per fork; a shape this misses a worker interns into the region's own tables, under their lock (engine::intern_type).
	void prewarm_region_types(engine& eng, const std::vector<type_info*>& seed) {
		auto& sym = *engine_access::get_symbolizer(eng);
		(void)sym.intern("pair");   // map range-for pair name (hit for stdlib engines)
		auto& registry = engine_access::get_class_registry(eng);
		std::vector<type_info*> pending(seed);
		pending.push_back(engine_access::get_type_info_int(eng));
		pending.push_back(engine_access::get_type_info_float(eng));
		pending.push_back(engine_access::get_type_info_string(eng));
		pending.push_back(engine_access::get_type_info_bool(eng));
		pending.push_back(engine_access::get_type_info_char(eng));
		pending.push_back(engine_access::get_type_info_void(eng));
		pending.push_back(engine_access::get_type_info_array(eng, nullptr));
		pending.push_back(engine_access::get_type_info_map(eng, nullptr, nullptr));
		engine_access::get_type_info_reference(eng, nullptr);
		std::unordered_set<type_info*> seen;
		std::vector<const class_definition*> classes;
		std::vector<const class_definition*> pending_classes;
		while (!pending.empty() || !pending_classes.empty()) {
			if (!pending_classes.empty()) {
				const class_definition* cd = pending_classes.back();
				pending_classes.pop_back();
				if (!cd || std::find(classes.begin(), classes.end(), cd) != classes.end()) { continue; }
				classes.push_back(cd);
				pending.push_back(cd->get_type_info().get());
				const uint32_t n = cd->field_slot_count();
				for (uint32_t slot = 0; slot < n; ++slot) {
					const uint64_t field_id = cd->slot_field(slot);
					(void)sym.get_getter_id_with_view(field_id);
					(void)sym.get_setter_id_with_view(field_id);
					pending.push_back(cd->get_field_declared_type(field_id).get());
				}
				const auto family = cd->class_family();
				pending_classes.insert(pending_classes.end(), family.begin() + 1, family.end());
				continue;
			}
			type_info* t = pending.back();
			pending.pop_back();
			if (!t || !seen.insert(t).second) { continue; }
			engine_access::get_type_info_reference(eng, t);
			if (declared_ref_kind(t)) { engine_access::get_type_info_declared_reference(eng, t); }   // a T& declaration or parameter marks its reference with it
			// a var declaration takes a handle's rebindable twin and a typed container's dynamic twin; auto and typed
			// declarations take the plain spelling back
			if (t->base_type == script_value_type::jai_shared_ptr_type && t->element_type()) {
				type_info* pointee = t->element_type().get();
				pending.push_back(t->dynamic_pointee ? engine_access::get_type_info_shared_ptr(eng, pointee) : engine_access::get_type_info_var(eng, t));
				pending.push_back(engine_access::get_type_info_weak_ptr(eng, pointee));   // a shared handle downgrades into a weak_ptr
			} else if (t->base_type == script_value_type::jai_weak_ptr_type && t->element_type()) {
				pending.push_back(engine_access::get_type_info_shared_ptr(eng, t->element_type().get()));   // lock()
			} else if (t->base_type == script_value_type::jai_array_type) {
				pending.push_back(t->dynamic_slot ? engine_access::get_type_info_array(eng, t->element_type().get()) : engine_access::get_type_info_var(eng, t));
			} else if (t->base_type == script_value_type::jai_map_type) {
				pending.push_back(t->dynamic_slot ? engine_access::get_type_info_map(eng, t->key_type().get(), t->value_type().get()) : engine_access::get_type_info_var(eng, t));
			}
			pending.push_back(t->element_type().get());
			pending.push_back(t->key_type().get());
			pending.push_back(t->value_type().get());
			if (t->base_type == script_value_type::jai_object_type && !t->type_name.empty()) {
				pending_classes.push_back(registry.find_script_class(std::string(t->type_name)).get());
			}
		}
	}

	// A builtin result spelling's type (BUILTIN_RESULT_TYPES): var is the untyped slot (null), a leaf the engine's type or a
	// registered class; resolved turns false for a class nobody registered
	type_info* builtin_result_type(engine& eng, std::string_view spelling, bool& resolved) {
		if (spelling == "var") { return nullptr; }
		if (const size_t open = spelling.find('<'); open != std::string_view::npos && spelling.back() == '>') {
			const std::string_view base = spelling.substr(0, open), inner = spelling.substr(open + 1, spelling.size() - open - 2);
			size_t comma = std::string_view::npos;
			for (size_t i = 0, depth = 0; i < inner.size() && comma == std::string_view::npos; ++i) {
				if (inner[i] == '<') { ++depth; } else if (inner[i] == '>') { --depth; } else if (inner[i] == ',' && depth == 0) { comma = i; }
			}
			if (comma != std::string_view::npos) {
				type_info* key = builtin_result_type(eng, inner.substr(0, comma), resolved);
				type_info* value = builtin_result_type(eng, inner.substr(comma + 1), resolved);
				if (base != "map" || !resolved) {
					resolved = false;
					return nullptr;
				}
				return engine_access::get_type_info_map(eng, key, value);
			}
			type_info* element = builtin_result_type(eng, inner, resolved);
			if (!resolved) { return nullptr; }
			if (base == "array") { return engine_access::get_type_info_array(eng, element); }
			if (base == "shared_ptr") { return engine_access::get_type_info_shared_ptr(eng, element); }
			if (base == "weak_ptr") { return engine_access::get_type_info_weak_ptr(eng, element); }
			resolved = false;
			return nullptr;
		}
		if (spelling == "string") { return engine_access::get_type_info_string(eng); }
		if (spelling == "utf8_string") { return engine_access::get_type_info_utf8_string(eng); }
		if (spelling == "uint8") { return engine_access::get_type_info_uint8(eng); }
		if (spelling == "int") { return engine_access::get_type_info_int(eng); }
		if (spelling == "float") { return engine_access::get_type_info_float(eng); }
		if (spelling == "bool") { return engine_access::get_type_info_bool(eng); }
		if (spelling == "char") { return engine_access::get_type_info_char(eng); }
		auto& registry = engine_access::get_class_registry(eng);
		const std::string name(spelling);
		if (auto cls = registry.find_script_class(name)) { return cls->get_type_info().get(); }
		if (auto found = registry.cpp_classes_.find(name); found != registry.cpp_classes_.end() && found->second) { return found->second->get_type_info().get(); }
		resolved = false;
		return nullptr;
	}

	// Every container type a worker mints from what it computes rather than from a type the body spells: each builtin's result,
	// a bound class's std::vector<T> and std::map<K, T> a host call converts, and what an auto literal's inference types
	// (infer_uniform_array_type, infer_uniform_map_type); resolved once per set of registered classes, since a result can name
	// a class a module registers
	const std::vector<type_info*>& lane_minted_types(engine& eng, parallel_engine_state& state) {
		auto& registry = engine_access::get_class_registry(eng);
		const size_t classes = registry.cpp_classes_.size() + registry.script_classes_.size();
		if (state.lane_minted_classes == classes) { return state.lane_minted_types; }
		std::vector<type_info*>& minted = state.lane_minted_types;
		minted.clear();
		for (const std::string_view spelling : BUILTIN_RESULT_TYPES) {
			bool resolved = true;
			type_info* t = builtin_result_type(eng, spelling, resolved);
			if (resolved && t) { minted.push_back(t); }
		}
		for (const auto& [name, cls] : registry.cpp_classes_) {
			(void)name;
			if (!cls) { continue; }
			minted.push_back(engine_access::get_type_info_array(eng, cls->get_type_info().get()));
			minted.push_back(engine_access::get_type_info_map(eng, nullptr, cls->get_type_info().get()));
			// a host std::vector<T> or std::map<K, T> types its elements by the C++ type's own name (type_info::make<T>)
			if (const std::type_info* native = cls->cpp_type()) {
				type_info* element = engine_access::get_type_info_object(eng, std::string(native->name()));
				minted.push_back(element);
				minted.push_back(engine_access::get_type_info_array(eng, element));
				minted.push_back(engine_access::get_type_info_map(eng, nullptr, element));
				minted.push_back(engine_access::get_type_info_map(eng, element, nullptr));
			}
		}
		type_info* const leaves[] = { engine_access::get_type_info_int(eng), engine_access::get_type_info_float(eng), engine_access::get_type_info_string(eng),
		                              engine_access::get_type_info_bool(eng), engine_access::get_type_info_char(eng), engine_access::get_type_info_any(eng) };
		for (type_info* key : leaves) {
			for (type_info* value : leaves) {
				if (key != leaves[5] || value != leaves[5]) { minted.push_back(engine_access::get_type_info_map(eng, key, value)); }
			}
			if (key != leaves[5]) { minted.push_back(engine_access::get_type_info_array(eng, key)); }
		}
		minted.push_back(engine_access::get_type_info_array(eng, engine_access::get_type_info_uint8(eng)));
		minted.push_back(engine_access::get_type_info_array(eng, engine_access::get_type_info_int8(eng)));
		for (const script_value_type kind : { script_value_type::jai_vec2_type, script_value_type::jai_ivec2_type, script_value_type::jai_vec3_type,
		                                      script_value_type::jai_ivec3_type, script_value_type::jai_vec4_type, script_value_type::jai_color_type }) {
			minted.push_back(engine_access::get_type_info_array(eng, engine_access::get_type_info_math(eng, kind)));
		}
		state.lane_minted_classes = classes;
		return minted;
	}

	// The library classes a lane makes objects of though no body names them: a map loop's pair, and what the method reader() gives
	void prime_library_classes_lanes_make(engine& eng, parallel_engine_state& state) {
		const uint64_t epoch = engine_access::definition_epoch(eng);
		if (state.lane_made_primed == epoch) { return; }
		const auto& classes = engine_access::get_class_registry(eng).cpp_classes_;
		for (const char* const name : { "pair", "binary::reader" }) {
			if (const auto found = classes.find(name); found != classes.end()) { prime_construction_memos(*found->second); }
		}
		state.lane_made_primed = epoch;
	}

	// The classes a body can reach when the barrier holds no slot tag (a trusted or untyped
	// source): every registered script class declaring a member the body names on an
	// element-rooted chain seeds the prewarm (over-approximate, warming is free).
	void seed_classes_by_member(engine& eng, const std::vector<uint64_t>& members, std::vector<type_info*>& seed) {
		if (members.empty()) { return; }
		for (const auto& [name, def] : engine_access::get_class_registry(eng).script_classes_) {
			(void)name;
			if (!def) { continue; }
			for (uint64_t id : members) {
				if (def->chain_declares_field(id)) { seed.push_back(def->get_type_info().get()); break; }
			}
		}
	}

	// STATIC all-primitive proof ("safety AND free"): a TYPED
	// container's element types are store-enforced invariants, so array<int> etc. is
	// all-primitive by construction - no O(n) content scan needed, ever. Untyped
	// containers fall back to the dynamic scan below.
	// Declared-type predicates. `with_strings` is the BORROW tier's question (a borrowed string
	// read mints the bytes, never the handle, so a string table reads raw); the element PROOF
	// asks the scalar question: a string element or key is a refcounted handle that two slots,
	// or every instance built from one literal, can share, and only the detach walk makes it
	// exclusive before workers copy it
	bool statically_primitive_shape(const script_value& v, bool with_strings) {
		const type_info_ptr t = v.get_type_info();
		if (!t) {
			return false;
		}
		auto primitive_type = [with_strings](const type_info_ptr& p) {
			if (!p) return false;
			switch (p->base_type) {
				case script_value_type::jai_int_type:
				case script_value_type::jai_float_type:
				case script_value_type::jai_bool_type:
				case script_value_type::jai_char_type:
					return true;
				case script_value_type::jai_string_type:
					return with_strings;
				default:
					return false;
			}
		};
		if (t->base_type == script_value_type::jai_array_type) {
			return primitive_type(t->element_type());
		}
		if (t->base_type == script_value_type::jai_map_type) {
			return primitive_type(t->key_type()) && primitive_type(t->value_type());
		}
		return false;
	}

	bool statically_all_primitive(const script_value& v) { return statically_primitive_shape(v, /*with_strings*/ true); }
	bool statically_all_scalar(const script_value& v) { return statically_primitive_shape(v, /*with_strings*/ false); }

	// A typed string buffer's slots must each own their string before workers copy them: a
	// handle two slots share (a[1] = a[0], a literal pushed in a loop) would take non-atomic
	// count traffic from two threads. Main thread, at the barrier.
	void detach_shared_typed_strings(script_array& node, engine& eng) {
		if (!node.is_typed() || node.kind() != script_array::kind_t::str) { return; }
		for (auto& handle : node.strs()) {
			if (!handle) { handle = script_value::acquire_string_box(&eng, script_string()); continue; }
			if (handle.use_count() > 1) { handle = script_value::acquire_string_box(&eng, script_string(*handle)); }
		}
	}

	struct element_proof {
		bool typed_obj = false;
		std::vector<type_info*> tags;                          // distinct slot tags of an object-kind source
		std::vector<const class_definition*> element_classes;  // live element classes (method admission, prewarm)
		size_t failed = SIZE_MAX;                              // first failing element; SIZE_MAX = proven
		std::string what;                                      // the walk's exception text (empty for a verdict)
	};

	struct reach_filter;
	element_proof prove_elements(engine& eng, const script_value& array_value, script_array& node,
	                             const reach_filter& reach,
	                             const char* prefix, std::vector<type_info*>* types = nullptr,
	                             std::vector<std::pair<const void*, size_t>>* handle_objects = nullptr);

	// In-place element PROOF + NORMALIZATION (parallel_for):
	// after this pass returns true, mutating the element under chunk exclusivity can
	// never touch a refcount another thread can see. Value semantics carry most of the
	// argument (script stores deep-copy, so elements cannot share structure); the one
	// value shape whose copies DO share storage - strings - is handled by DETACHING
	// here instead of banning: a string node with use_count > 1 (assigned from a
	// shared source, or aliased cross-element) is replaced in place with a fresh copy,
	// single-threaded at the barrier, semantically invisible. Steady-state this walk
	// detaches nothing (worker-minted strings from the previous region are already
	// exclusive). A container or an instance something else holds too stays where it is, since a map may
	// find it by its identity, and is noted: the barrier proves no two elements hold it. What still fails:
	// shared_ptr/weak_ptr (aliasing IS their semantics), functions, bound host values,
	// references, and instances of non-flat classes.
	// reach: what the body can reach below the element - a field no worker can name is never
	// copied by one, so its shared handles need no detach.
	// The member ids the body names on element-rooted chains (null = every field) and the
	// chain terminals it uses whole (copied or replaced - every handle in that subtree is
	// touched, so the filter opens below them); nested objects are walked with the same filter.
	struct reach_filter {
		const std::vector<uint64_t>* members = nullptr;
		const std::vector<uint64_t>* whole = nullptr;
		bool names(uint64_t id) const {
			return !members || std::find(members->begin(), members->end(), id) != members->end();
		}
		bool whole_read(uint64_t id) const {
			return !members || (whole && std::find(whole->begin(), whole->end(), id) != whole->end());
		}
		reach_filter below(uint64_t id) const { return whole_read(id) ? reach_filter{} : *this; }
	};

	// Static per-class verdict for the reference-free fast path: can a body whose element
	// reach is `reach` touch a shared string buffer or vector node through a string-reachable slot of `cd`? A named
	// slot that is itself a string (or container, or read whole) says yes;
	// a named object field asks its own class; one the body names nothing of says no.
	bool slot_reach_touches_string(const class_definition* cd, uint32_t slot, const reach_filter& reach, engine& eng, int depth = 0) {
		const uint64_t id = cd->slot_field(slot);
		if (!reach.names(id)) { return false; }
		if (reach.whole_read(id)) { return true; }
		const type_info_ptr t = cd->get_field_declared_type(id);
		if (!t || t->base_type != script_value_type::jai_object_type || t->type_name.empty()) { return true; }
		auto nested = engine_access::get_class_registry(eng).find_script_class(std::string(t->type_name));
		if (!nested) { return true; }
		for (const class_definition* held : nested->class_family()) {
			if (depth > 8 || !held->flat_value_semantics()) { return true; }
			for (const uint32_t below : held->string_reachable_slots()) {
				if (slot_reach_touches_string(held, below, reach, eng, depth + 1)) { return true; }
			}
		}
		return false;
	}

	// Exclusivity by class: true when an instance of `cd` is value-closed and no field the body
	// reaches can touch a shared string; a reached object field asks every class its object may
	// have (a field declared `Inner` holds any Inner) the same question. Holds a whole fork
	// without a walk of its elements when the array carries no live reference.
	bool class_exclusive(const class_definition* cd, const reach_filter& reach, engine& eng, std::vector<const class_definition*>& visited, int depth = 0) {
		if (!cd || depth > 8) { return false; }
		if (std::find(visited.begin(), visited.end(), cd) != visited.end()) { return true; }
		visited.push_back(cd);
		if (!cd->flat_value_semantics()) { return false; }
		const auto& string_slots = cd->string_reachable_slots();
		for (const uint32_t slot : cd->handle_bearing_slots()) {
			const uint64_t id = cd->slot_field(slot);
			if (!reach.names(id)) { continue; }
			const bool holds_string = std::find(string_slots.begin(), string_slots.end(), slot) != string_slots.end();
			if (holds_string && reach.whole_read(id)) { return false; }
			const type_info_ptr t = cd->get_field_declared_type(id);
			if (t && t->base_type == script_value_type::jai_object_type && !t->type_name.empty()) {
				auto nested = engine_access::get_class_registry(eng).find_script_class(std::string(t->type_name));
				if (!nested) { return false; }
				for (const class_definition* held : nested->class_family()) {
					if (!class_exclusive(held, reach.below(id), eng, visited, depth + 1)) { return false; }
				}
				continue;
			}
			if (holds_string) { return false; }   // a string, or a container that can hold one: the walk detaches
		}
		return true;
	}

	bool normalize_element_inplace(script_value& v, engine& eng, reach_filter reach = {}, bool unreferenced_array = false, std::vector<type_info*>* types = nullptr, const void** shared_key = nullptr);

	void note_walk_class(engine& eng, const class_definition* cd) {
		auto& met = engine_access::parallel_state(eng).element_walk_classes;
		if (cd && cd->is_script_class() && (met.empty() || met.back() != cd)) { met.push_back(cd); }
	}

	// An element backed by a C++ object (a bound class's instance, or a script class over one) whose script fields hold values
	// only: the distinctness check proves it the only element of its C++ object, which makes it the running chunk's own
	bool host_backed_element(const class_instance& inst, const class_definition& cd) {
		if (cd.is_script_class() && !cd.find_cpp_base_class()) { return false; }
		if (!inst.native()) { return false; }
		std::vector<const class_definition*> levels{ &cd };
		while (!levels.empty()) {
			const class_definition* level = levels.back();
			levels.pop_back();
			if (level->is_script_class()) {
				for (const uint32_t slot : level->handle_bearing_slots()) {
					if (level->slot_is_dropped(slot)) { continue; }
					const type_info_ptr t = level->get_field_declared_type(level->slot_field(slot));
					if (!t) { return false; }
					switch (t->base_type) {
					case script_value_type::jai_string_type: case script_value_type::jai_array_type: case script_value_type::jai_map_type:
						break;
					default:
						if (!level->slot_is_cpp_property(slot)) { return false; }
					}
				}
			}
			for (const auto& parent : level->get_parent_classes()) { if (parent) { levels.push_back(parent.get()); } }
		}
		return true;
	}
	// The identity two elements of one C++ object share: the object itself
	const void* element_object_key(const class_instance& inst) {
		const script_value* native = inst.native();
		if (native) {
			const auto holder = native->get_object_holder();
			if (holder) { return holder->holds_object() ? holder->object() : holder->bound_object(); }
		}
		return &inst;
	}

	// The slots of an instance whose declared type can reach a refcount, and its runtime-added fields
	bool normalize_instance_fields(class_instance* inst, const class_definition* cd, engine& eng, const reach_filter& reach, bool unreferenced_array, std::vector<type_info*>* types) {
		uint64_t& walking_field = engine_access::parallel_state(eng).element_part_field;
		const uint64_t enclosing_field = walking_field;
		for (const uint32_t slot : cd->handle_bearing_slots()) {
			const uint64_t id = cd->slot_field(slot);
			if (!reach.names(id)) { continue; }
			if (script_value* field = inst->field_slot_value(slot)) {
				walking_field = id;
				const bool ok = normalize_element_inplace(*field, eng, reach.below(id), unreferenced_array, types);
				walking_field = enclosing_field;
				if (!ok) { return false; }
			}
		}
		return true;
	}

	// A container of numbers holds no alias; it may be one itself, as a key found by identity or where such a key was met
	bool may_be_shared_key(const parallel_engine_state& state) { return state.element_key_map || state.element_walk_whole; }
	void note_shared_part(engine& eng, const void* object, const class_definition* cls, const script_value& v) {
		auto& pstate = engine_access::parallel_state(eng);
		script_value* const key_map = std::exchange(pstate.element_key_map, nullptr);
		const bool swaps = key_map && pstate.element_key_depth == 1;
		pstate.element_shared_parts.push_back({ object, pstate.element_part_field, cls, SIZE_MAX, v.get_type_info().get(), key_map != nullptr, key_map ? key_map->get_type_info().get() : nullptr,
		                                         swaps ? const_cast<script_value*>(&v) : nullptr, swaps ? key_map->unchecked_get_map_storage().get() : nullptr });
	}

	// types: every visited node's shape (the transform's prewarm seed - its workers clone whole elements). shared_key: asked for a
	// top-level element only, which may be a handle (a shared_ptr or a weak_ptr's live object): it receives the object, the fork
	// admits the handle when no other element names that object, and the object is walked in place, never cloned apart
	bool normalize_element_inplace(script_value& v, engine& eng, reach_filter reach, bool unreferenced_array, std::vector<type_info*>* types, const void** shared_key) {
		if (types && v.get_type_info().get()) { types->push_back(v.get_type_info().get()); }
		switch (v.raw_storage_index()) {
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
			return true;
		case script_value::TYPEID_STRING: {
			auto& handle = v.unchecked_get_string_storage();
			if (handle && handle.use_count() > 1) { handle = script_value::acquire_string_box(&eng, script_string(*handle)); }
			return true;
		}
		case script_value::TYPEID_UTF8_STRING:
			if (const auto& node = v.get_storage().get<strong_ptr<script_utf8>>(); node && node.use_count() > 1) { v = v.parallel_detached_copy(&eng); }
			return true;
		case script_value::TYPEID_VEC2:
		case script_value::TYPEID_IVEC2:
		case script_value::TYPEID_VEC3:
		case script_value::TYPEID_IVEC3:
		case script_value::TYPEID_VEC4:
		case script_value::TYPEID_COLOR:
			if (v.unchecked_vec_node_shared()) { v.unshare_vec_node(); }   // a copy shares its node, as a string shares its buffer
			return true;
		case script_value::TYPEID_ARRAY: {
			const bool scalars = statically_all_scalar(v);
			if (scalars && !may_be_shared_key(engine_access::parallel_state(eng))) { return true; }
			auto& handle = v.unchecked_get_array_storage();
			if (!handle) { return true; }
			if (another_owner_keeps(handle)) { note_shared_part(eng, handle.get(), nullptr, v); }
			if (scalars) { return true; }
			if (handle->is_typed()) {
				if (handle->kind() == script_array::kind_t::str) { detach_shared_typed_strings(*handle, eng); return true; }
				if (handle->kind() == script_array::kind_t::obj) {
					return prove_elements(eng, v, *handle, reach_filter{}, "parallel_for", types).failed == SIZE_MAX;
				}
				return true;   // scalar buffer: exclusive by construction
			}
			for (auto& elem : handle->values()) {
				if (!normalize_element_inplace(elem, eng, reach, unreferenced_array, types)) { return false; }
			}
			return true;
		}
		case script_value::TYPEID_MAP: {
			const bool scalars = statically_all_scalar(v);
			auto& pstate = engine_access::parallel_state(eng);
			if (scalars && !may_be_shared_key(pstate)) { return true; }
			auto& handle = v.unchecked_get_map_storage();
			if (!handle) { return true; }
			if (another_owner_keeps(handle)) { note_shared_part(eng, handle.get(), nullptr, v); }
			if (scalars) { return true; }
			// A shared KEY string (a literal every map built from the same source holds)
			// detaches in place: same bytes, so the key's hash, equality and order are
			// unchanged and the map's values stay where they are. A container or an object is
			// walked where it stands, the identity a map may find it by untouched.
			for (auto it = handle->begin(); it != handle->end();) {
				const size_t ki = it->first.raw_storage_index();
				if (ki == script_value::TYPEID_ARRAY || ki == script_value::TYPEID_MAP || ki == script_value::TYPEID_OBJECT) {
					pstate.element_key_map = script_map::finds_by_identity(it->first) ? &v : nullptr;
					++pstate.element_key_depth;
					const bool ok = normalize_element_inplace(handle->equal_key_storage(it), eng, reach_filter{}, false, types);
					--pstate.element_key_depth;
					pstate.element_key_map = nullptr;
					if (!ok) { return false; }
				}
				if (ki == script_value::TYPEID_STRING &&
				    const_cast<script_value&>(it->first).unchecked_get_string_storage().use_count() > 1) {
					auto& key_handle = handle->equal_key_storage(it).unchecked_get_string_storage();
					key_handle = script_value::acquire_string_box(&eng, script_string(*key_handle));
				}
				++it;
			}
			for (auto& [key, val] : *handle) {
				(void)key;
				if (!normalize_element_inplace(val, eng, reach, unreferenced_array, types)) { return false; }
			}
			return true;
		}
		case script_value::TYPEID_OBJECT: {
			auto& handle = v.unchecked_get_object_storage();
			if (!handle || !handle->is_instance()) {
				return false;   // bound host object wrapper
			}
			auto* inst = handle->unchecked_instance();
			const class_definition* cd = inst->get_class_definition();
			note_walk_class(eng, cd);
			if (cd && shared_key && host_backed_element(*inst, *cd)) {
				*shared_key = element_object_key(*inst);
				inst->region_tag(engine_access::parallel_state(eng).region_serial);
				return normalize_instance_fields(inst, cd, eng, reach, false, types);
			}
			if (cd && !shared_key && cd->is_cpp_class() && !v.is_shared_ptr_type() && inst->native()) {
				// a bound C++ value an element holds: its chunk's own once the barrier finds no other element holding the object
				note_shared_part(eng, element_object_key(*inst), cd, v);
				inst->region_tag(engine_access::parallel_state(eng).region_serial);
				return true;
			}
			if (!cd || !(cd->flat_value_semantics() || cd->flat_over_host_values())) {
				return false;
			}
			// A shared_ptr-tagged instance aliases by script-visible design: a top-level element hands its object to the
			// distinctness check; a nested one must be its object's only holder, since nothing proves its aliases apart
			const bool shared = v.is_shared_ptr_type();
			if (shared && shared_key) {
				*shared_key = handle->object();
			} else if (shared && (handle.use_count() > 1 || handle->object_use_count() > 1)) {
				return false;
			}
			// Reference-free fast path: no live field reference pins this instance, and the caller
			// proved no live element reference pins the array (unreferenced_array). Value semantics
			// then make the instance and its object/container subtree exclusive by construction;
			// the only alias left is a SHARED STRING BUFFER (a literal several instances hold) or an object of a
			// derived class that is not flat, so the walk narrows to the slots that can hold one and the body can reach.
			if (unreferenced_array && inst->live_field_refs() == 0 && cd->flat_value_semantics()) {
				for (const uint32_t slot : cd->string_reachable_slots()) {
					const uint64_t id = cd->slot_field(slot);
					if (!reach.names(id)) { continue; }
					if (script_value* field = inst->field_slot_value(slot)) {
						if (!normalize_element_inplace(*field, eng, reach.below(id), unreferenced_array, types)) { return false; }
					}
				}
				return true;
			}
			if ((!shared || engine_access::parallel_state(eng).element_walk_whole) && (handle.use_count() > 1 || handle->object_use_count() > 1)) { note_shared_part(eng, inst, cd, v); }
			// Only slots whose declared type can reach a refcount need the walk (strings detach,
			// containers and nested objects alias-check); scalar slots are exclusive by type
			const bool fields_ok = normalize_instance_fields(inst, cd, eng, reach, unreferenced_array, types);
			return fields_ok;
		}
		case script_value::TYPEID_WEAK_PTR: {
			// a top-level weak handle's body reaches the live object through lock(): that object, like a shared element's
			if (!shared_key) { return false; }
			auto locked = v.get_weak_ptr().lock();
			if (!locked) { return true; }   // expired: lock() yields null in the body
			if (!locked->is_instance()) { return false; }
			auto* inst = locked->unchecked_instance();
			const class_definition* cd = inst->get_class_definition();
			note_walk_class(eng, cd);
			if (cd && host_backed_element(*inst, *cd)) {
				*shared_key = element_object_key(*inst);
				inst->region_tag(engine_access::parallel_state(eng).region_serial);
				return normalize_instance_fields(inst, cd, eng, reach, false, types);
			}
			if (!cd || !cd->flat_value_semantics()) { return false; }
			*shared_key = locked->object();
			if (engine_access::parallel_state(eng).element_walk_whole) { note_shared_part(eng, inst, cd, v); }
			return normalize_instance_fields(inst, cd, eng, reach, false, types);
		}
		default:
			return false;
		}
	}

	// The word the transform's rejection names for the first non-value-semantic leaf below
	// v (the text parallel_detached_copy raised before objects were admitted); null when
	// every leaf is value-semantic
	const char* non_value_semantic_what(const script_value& v) {
		switch (v.raw_storage_index()) {
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
		case script_value::TYPEID_STRING:
		case script_value::TYPEID_UTF8_STRING:
		case script_value::TYPEID_VEC2:
		case script_value::TYPEID_IVEC2:
		case script_value::TYPEID_VEC3:
		case script_value::TYPEID_IVEC3:
		case script_value::TYPEID_VEC4:
		case script_value::TYPEID_COLOR:
			return nullptr;
		case script_value::TYPEID_ARRAY: {
			const script_array* node = v.unchecked_array_node();
			if (!node) { return nullptr; }
			if (node->kind() == script_array::kind_t::obj) {
				for (size_t i = 0; i < node->size(); ++i) {
					if (const char* w = non_value_semantic_what(node->get(i, node->owner))) { return w; }
				}
				return nullptr;
			}
			if (node->is_typed()) { return nullptr; }
			for (const auto& elem : node->values()) {
				if (const char* w = non_value_semantic_what(elem)) { return w; }
			}
			return nullptr;
		}
		case script_value::TYPEID_MAP:
			for (const auto& [key, val] : v.unchecked_as_map()) {
				if (const char* w = non_value_semantic_what(key)) { return w; }
				if (const char* w = non_value_semantic_what(val)) { return w; }
			}
			return nullptr;
		case script_value::TYPEID_OBJECT: {
			auto holder = v.get_object_holder();
			if (!holder || !holder->is_instance()) { return "bound host object"; }
			if (v.is_shared_ptr_type()) { return "shared_ptr"; }
			const auto* inst = holder->unchecked_instance();
			const class_definition* cd = inst->get_class_definition();
			if (!cd || !cd->flat_value_semantics()) { return "object"; }
			const char* found = nullptr;
			inst->for_each_field([&](uint64_t, const script_value& field) { if (!found) { found = non_value_semantic_what(field); } });
			return found ? found : "object";
		}
		case script_value::TYPEID_CPP_BOUND:
			return v.bound_semantic_index() != script_value::TYPEID_NULL || v.is_null() ? "bound host value" : "bound host object";
		case script_value::TYPEID_FUNCTION: return "function";
		case script_value::TYPEID_WEAK_PTR: return "weak_ptr";
		default: return "unsupported type";
		}
	}

	// What the element proof asks of a class's instances, settled once for all of them: the slots whose string or vector the body reaches
	struct flat_class_slots {
		const class_definition* cd;
		bool by_count;   // a flat class each of whose slots is declared a string or a vector: its count says whether the instance holds it alone
		std::vector<uint32_t> slots;

		flat_class_slots(const class_definition* a_cd, const reach_filter& reach, engine& eng) : cd(a_cd), by_count(a_cd->flat_value_semantics() && a_cd->is_script_class() && !a_cd->find_cpp_base_class()) {
			if (!by_count) { return; }
			for (const uint32_t slot : cd->string_reachable_slots()) {
				if (!slot_reach_touches_string(cd, slot, reach, eng)) { continue; }
				const type_info_ptr t = cd->get_field_declared_type(cd->slot_field(slot));
				by_count = by_count && t && (t->base_type == script_value_type::jai_string_type || script_array::vec_kind_of(t->base_type) != script_array::kind_t::hetero);
				slots.push_back(slot);
			}
		}
		bool held_alone(const class_instance& inst) const {
			uint32_t count = 0;
			const script_value* const cells = inst.field_cells(count);
			for (const uint32_t slot : slots) {
				if (!cells || slot >= count) { return false; }
				const size_t kind = cells[slot].raw_storage_index();
				if (kind == script_value::TYPEID_STRING ? cells[slot].unchecked_string_handle().use_count() != 1 : !script_value::is_math_index(kind) || cells[slot].unchecked_vec_node_shared()) { return false; }
			}
			return true;
		}
	};

	// The elements the general walk would find nothing to do for, as almost every one is: an instance nothing refers into that holds what the body
	// reaches alone. Its class is asked once, its counts one by one
	struct elements_settled_by_count {
		engine& eng;
		const reach_filter& reach;
		element_proof& proof;
		std::vector<std::pair<const void*, size_t>>* handle_objects;
		std::vector<flat_class_slots> met;

		static std::pair<const script_value::object_holder*, const type_info*> held_by(const obj_slot& slot) { return { slot.handle.get(), slot.tag.get() }; }
		static std::pair<const script_value::object_holder*, const type_info*> held_by(const script_value& element) {
			return { element.raw_storage_index() == script_value::TYPEID_OBJECT ? element.unchecked_object_handle().get() : nullptr, element.type_info_raw() };
		}
		void note_boxed_class(const class_definition* cd) {
			if (!proof.typed_obj && std::find(proof.element_classes.begin(), proof.element_classes.end(), cd) == proof.element_classes.end()) { proof.element_classes.push_back(cd); }
		}
		const flat_class_slots* slots_of(const class_definition* cd) {
			const auto known = std::find_if(met.begin(), met.end(), [cd](const flat_class_slots& at) { return at.cd == cd; });
			if (known != met.end()) { return &*known; }
			note_walk_class(eng, cd);
			note_boxed_class(cd);
			return &met.emplace_back(cd, reach, eng);
		}
		// the first element from `at` on that they do not settle
		template <typename Element>
		size_t skip(const std::vector<Element>& elements, size_t at) {
			const flat_class_slots* known = nullptr;
			const Element* const first = elements.data();
			for (const size_t n = elements.size(); at < n; ++at) {
				const auto [holder, tag] = held_by(first[at]);
				if (!holder || !holder->is_instance()) { break; }
				const class_instance& inst = *holder->unchecked_instance();
				const class_definition* const cd = inst.get_class_definition();
				if (!known || known->cd != cd) {
					if (!cd) { break; }
					known = slots_of(cd);
				}
				if (!known->by_count || inst.live_field_refs() != 0 || !known->held_alone(inst)) { break; }
				if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) {
					if (!handle_objects) { break; }
					handle_objects->emplace_back(holder->object(), at);
				}
			}
			return at;
		}
	};

	// The fork's element proof, shared by both forms: after it returns without a failing
	// index, an element can be handed to its chunk's worker without touching a refcount
	// another thread can see - parallel_for mutates it in place through a reference, the
	// transform's by-value binding clones it (so the transform reaches every element WHOLE
	// and passes an open reach). An object-kind source takes its classes' verdict first (one scan
	// of the 16-byte slots: the stamp's class where no other class can stand under that stamp, else
	// each object's own) and walks per element only when it fails; every
	// other source that is not statically all-primitive walks (normalize_element_inplace).
	// elements: the boxed view walked for a non-object kind (the node's own vector, or the
	// caller's materialized copy of a typed primitive/string buffer)
	element_proof prove_elements(engine& eng, const script_value& array_value, script_array& node,
	                             const reach_filter& reach,
	                             const char* prefix, std::vector<type_info*>* types,
	                             std::vector<std::pair<const void*, size_t>>* handle_objects) {
		element_proof proof;
		proof.typed_obj = node.is_typed() && node.kind() == script_array::kind_t::obj;
		if (node.is_inline()) {   // cells of numbers, which no two elements share: a worker walks them through its own node, and they stay inline
			if (node.size() == 0) { return proof; }
			proof.tags.push_back(const_cast<type_info*>(node.inline_tag()));
			proof.element_classes.push_back(node.inline_class());
			note_walk_class(eng, node.inline_class());
			return proof;
		}
		if (node.live_elem_refs) { node.release_element_views(); }   // what a reference of the program's holds of an element is no second owner
		std::vector<script_value> no_elements;
		std::vector<obj_slot> no_slots;
		std::vector<script_value>& elements = node.is_typed() ? no_elements : node.values();
		std::vector<obj_slot>& slots = proof.typed_obj ? node.objs() : no_slots;
		const size_t n = proof.typed_obj ? node.size() : elements.size();
		bool declared_exclusive = false;
		if (proof.typed_obj) {
			type_info* last = nullptr;
			for (const obj_slot& slot : slots) {
				type_info* tag = slot.tag.get();
				if (tag == last) { continue; }
				last = tag;
				if (std::find(proof.tags.begin(), proof.tags.end(), tag) == proof.tags.end()) { proof.tags.push_back(tag); }
			}
		}
		if (proof.typed_obj && n > 0) {
			declared_exclusive = node.live_elem_refs == 0;
			const auto note_class = [&](const class_definition* cd) {
				if (std::find(proof.element_classes.begin(), proof.element_classes.end(), cd) == proof.element_classes.end()) { proof.element_classes.push_back(cd); }
			};
			for (type_info* tag : proof.tags) {
				const class_definition* cd = (tag && tag->base_type == script_value_type::jai_object_type)
					? engine_access::get_class_registry(eng).find_script_class(std::string(tag->type_name)).get() : nullptr;
				if (!cd) { declared_exclusive = false; continue; }   // shared_ptr-tagged or host slots: the walk decides
				if (cd->class_family().size() == 1) { note_class(cd); continue; }
				for (const obj_slot& slot : slots) {   // the stamp names a base: the object names its class
					if (slot.tag.get() != tag) { continue; }
					if (!slot.handle || !slot.handle->is_instance()) { declared_exclusive = false; continue; }
					note_class(slot.handle->unchecked_instance()->get_class_definition());
				}
			}
			std::vector<const class_definition*> visited;
			for (const class_definition* cd : proof.element_classes) {
				note_walk_class(eng, cd);
				if (!class_exclusive(cd, reach, eng, visited)) { declared_exclusive = false; }
			}
		}
		(void)prefix;
		auto& pstate = engine_access::parallel_state(eng);
		if ((declared_exclusive && !pstate.element_walk_whole) || statically_all_scalar(array_value)) {
			return proof;
		}
		const bool unreferenced = node.live_elem_refs == 0 && !pstate.element_walk_whole;
		// An object slot lends its handle to a boxed value for the walk (the count stays 1, so
		// the alias check sees the truth) and takes back whatever the walk left - the same
		// handle or a detached clone
		struct slot_box {
			obj_slot& slot;
			script_value v;
			slot_box(obj_slot& s, engine* e) : slot(s), v(std::move(s.handle), s.tag, e) {}
			~slot_box() { slot.handle = std::move(v.unchecked_get_object_storage()); slot.tag = v.get_type_info(); }
		};
		elements_settled_by_count settled{ eng, reach, proof, handle_objects, {} };
		auto& shared_parts = pstate.element_shared_parts;
		for (size_t i = 0; i < n; ++i) {
			if (unreferenced && !types) {
				i = proof.typed_obj ? settled.skip(slots, i) : settled.skip(elements, i);
				if (i >= n) { break; }
			}
			bool ok = false;
			const void* object = nullptr;
			const void** key = handle_objects ? &object : nullptr;   // handles are admitted at the top level only, for the distinctness check
			const size_t parts_mark = shared_parts.size();
			try {
				if (proof.typed_obj) {
					slot_box box(slots[i], &eng);
					ok = normalize_element_inplace(box.v, eng, reach, unreferenced, types, key);
				} else {
					ok = normalize_element_inplace(elements[i], eng, reach, unreferenced, types, key);
				}
				if (object) { handle_objects->emplace_back(object, i); }
				if (handle_objects) {
					for (size_t k = parts_mark; k < shared_parts.size(); ++k) { shared_parts[k].element = i; }
				}
			} catch (const std::exception& e) {
				proof.failed = i;
				proof.what = e.what();
				return proof;
			}
			if (!ok) {
				proof.failed = i;
				return proof;
			}
			if (!proof.typed_obj && elements[i].is_object()) {
				if (const auto holder = elements[i].get_object_holder(); holder && holder->is_instance() && holder->unchecked_instance()->get_class_definition()) {
					settled.note_boxed_class(holder->unchecked_instance()->get_class_definition());
				}
			}
		}
		return proof;
	}

	// The field that keeps an object from holding values only: its class's by declaration, else one of an object a field holds
	std::pair<std::string, std::string> non_flat_part(class_instance& inst, engine& eng) {
		auto result = inst.get_class_definition()->non_flat_field();
		if (!result.first.empty()) { return result; }
		inst.for_each_field([&](uint64_t id, script_value& field) {
			const script_value& v = field.deref();
			if (!result.first.empty() || v.raw_storage_index() != script_value::TYPEID_OBJECT || v.is_shared_ptr_type() || !v.unchecked_object_handle() || !v.unchecked_object_handle()->is_instance()) { return; }
			auto part = non_flat_part(*v.unchecked_object_handle()->unchecked_instance(), eng);
			if (!part.first.empty()) { result = { std::string(engine_access::get_symbolizer(eng)->get_string(id)) + "." + part.first, std::move(part.second) }; }
		});
		return result;
	}

	// What an unproven element is, after its index: the class of the object it holds and the field that keeps it from
	// holding values only, else the element's type
	JAI_NOINLINE std::string unproven_element_text(const script_array& array, size_t index, engine& eng) {
		const script_value element = array.is_typed() && array.kind() == script_array::kind_t::obj ? array.get(index, &eng) : array.values()[index];
		const script_value& v = element.deref();
		class_instance* inst = nullptr;
		if (v.raw_storage_index() == script_value::TYPEID_OBJECT) {
			const auto& holder = v.unchecked_object_handle();
			if (holder && holder->is_instance()) { inst = holder->unchecked_instance(); }
		} else if (v.raw_storage_index() == script_value::TYPEID_WEAK_PTR) {
			if (auto locked = v.get_weak_ptr().lock(); locked && locked->is_instance()) { inst = locked->unchecked_instance(); }
		}
		if (!inst || !inst->get_class_definition()) {
			const type_info_ptr t = v.get_type_info();
			return " (" + (t ? t->spelling() : std::string("var")) + ") cannot be proven exclusive";
		}
		std::string result = " (" + inst->get_class_definition()->get_name() + ") cannot be proven exclusive";
		if (auto [field, shape] = non_flat_part(*inst, eng); !field.empty()) { result += ": field '" + field + "' holds " + shape; }
		return result;
	}

	using shared_part = parallel_engine_state::element_shared_part;

	// Where an element holds a shared part, after the text that names the part
	JAI_NOINLINE std::string shared_part_place(engine& eng, const shared_part& part) {
		std::string result = part.key ? ", a key of the " + (part.key_map ? std::string(part.key_map->spelling()) : std::string("map")) : std::string();
		if (part.field != UINT64_MAX) { result += " in field '" + std::string(engine_access::get_symbolizer(eng)->get_string(part.field)) + "'"; }
		return result;
	}
	// first and the part behind it: one object at two elements; a map's hold on it, where one of parts has it, says why they share it
	JAI_NOINLINE std::string shared_element_part_text(engine& eng, const std::vector<shared_part>& parts, const shared_part* first) {
		const auto as_key = std::find_if(parts.begin(), parts.end(), [first](const shared_part& part) { return part.object == first->object && part.key; });
		const bool key = as_key != parts.end();
		const shared_part& named = key ? *as_key : *first;
		return "elements " + std::to_string(first[0].element) + " and " + std::to_string(first[1].element) + " share one '" +
			(named.cls ? named.cls->get_name() : named.type ? std::string(named.type->spelling()) : std::string("var")) + "'" + shared_part_place(eng, named) + (key ? " (a map finds such a key by its identity, so it holds the object itself: key by a text, or by a class with operator< or with hash() and operator==)"
			: " (an element owns the C++ values it holds: give each element its own, or capture one from outside the loop)");
	}

	// Where an object stands in repeated_handle_object's table, or would
	size_t handle_object_place(const std::vector<std::pair<const void*, size_t>>& handle_objects, const std::vector<size_t>& table, const void* object) {
		const size_t mask = table.size() - 1;
		size_t at = static_cast<size_t>((static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) * 0x9E3779B97F4A7C15ull) >> (64 - std::bit_width(mask)));
		while (table[at] && handle_objects[table[at] - 1].first != object) { at = (at + 1) & mask; }
		return at;
	}

	// Distinctness of the handle elements a fork admitted (range and zipped arrays, by element): one worker touches each object, so
	// an object named at two elements fails; the repeat met first in element order is returned with the element it repeats. The
	// same object at one element in several zipped arrays is that element's worker alone. table: an open hash of places in handle_objects, plus one,
	// an object's place holding its first element
	std::pair<size_t, size_t> repeated_handle_object(std::vector<std::pair<const void*, size_t>>& handle_objects, std::vector<size_t>& table) {
		std::pair<size_t, size_t> result{SIZE_MAX, SIZE_MAX};
		table.assign(size_t(2) << std::bit_width(handle_objects.size()), 0);   // at most half full
		for (size_t k = 0; k < handle_objects.size(); ++k) {
			const auto [object, element] = handle_objects[k];
			const size_t at = handle_object_place(handle_objects, table, object);
			if (!table[at]) { table[at] = k + 1; continue; }
			size_t& first = handle_objects[table[at] - 1].second;
			if (element == first) { continue; }
			const auto [original, repeat] = std::minmax({ element, first });
			first = original;
			if (repeat < result.first) { result = {repeat, original}; }
		}
		return result;
	}

	// Borrow admission (content half): TRUE when every element of the container is a plain
	// primitive or a string - element reads through the borrow are then raw const reads
	// minting worker-local values (a string read copies the BYTES, never the handle), safe
	// against the non-atomic strong counts by construction. Const walk, no handle copies.
	// Content walk twin of statically_primitive_shape (untyped containers): with_strings is
	// the borrow tier's question, the scalar form is the element proof's
	bool parallel_content_primitive_shape(const script_value& v, bool with_strings) {
		switch (v.raw_storage_index()) {
		case script_value::TYPEID_ARRAY: {
			if (const script_array* node = v.unchecked_array_node(); node->is_typed()) {
				if (node->kind() == script_array::kind_t::obj) { return false; }   // handles never borrow raw
				return with_strings || node->kind() != script_array::kind_t::str;
			}
			for (const auto& elem : v.unchecked_as_array()) {
				switch (elem.raw_storage_index()) {
				case script_value::TYPEID_NULL:
				case script_value::TYPEID_INT:
				case script_value::TYPEID_FLOAT:
				case script_value::TYPEID_CHAR:
				case script_value::TYPEID_BOOL:
					break;
				case script_value::TYPEID_STRING:
					if (!with_strings) { return false; }
					break;
				default:
					return false;
				}
			}
			return true;
		}
		case script_value::TYPEID_MAP: {
			for (const auto& [key, val] : v.unchecked_as_map()) {
				const size_t ki = key.raw_storage_index();
				const size_t vi = val.raw_storage_index();
				auto primitive = [with_strings](size_t idx) {
					return idx == script_value::TYPEID_NULL || idx == script_value::TYPEID_INT ||
					       idx == script_value::TYPEID_FLOAT || idx == script_value::TYPEID_CHAR ||
					       idx == script_value::TYPEID_BOOL || (with_strings && idx == script_value::TYPEID_STRING);
				};
				if (!primitive(ki) || !primitive(vi)) { return false; }
			}
			return true;
		}
		default:
			return false;
		}
	}

	bool parallel_content_all_primitive(const script_value& v) { return parallel_content_primitive_shape(v, /*with_strings*/ true); }
	bool parallel_content_all_scalar(const script_value& v) { return parallel_content_primitive_shape(v, /*with_strings*/ false); }

	// Who reads a captured name, how, and which scopes of a worker hold its value
	struct capture_use {
		bool in_body = false;                // the region's own body
		bool called = false;                 // the code it calls
		bool root_scope = false;             // held in the worker's root_env
		bool method_scope = false;           // in its method_env (class code's; every called function's where the body stands apart)
		bool borrow_eligible = true;
		const ast_node* bare_use = nullptr;
		const ast_node* member_use = nullptr;

		capture_use(const parallel_admission::capture_entry& entry, bool in_method_scope)
			: in_body(entry.in_body), called(!entry.in_body), root_scope(!in_method_scope), method_scope(in_method_scope),
			  borrow_eligible(entry.borrow_eligible), bare_use(entry.bare_use), member_use(entry.member_use) {}
		void join(const capture_use& other) {
			in_body |= other.in_body;
			called |= other.called;
			root_scope |= other.root_scope;
			method_scope |= other.method_scope;
			borrow_eligible &= other.borrow_eligible;
			if (!bare_use) { bare_use = other.bare_use; }
			if (!member_use) { member_use = other.member_use; }
		}
	};

	// What a captured name's value stands in: the array, map or object whose element, entry or field a reference names (or a component or a character of one),
	// or the value itself where another name holds it too (a loop variable may hold its element so). Nothing for a value the variable alone holds
	struct captured_owner {
		const void* identity = nullptr;
		const class_definition* cls = nullptr;   // an object's; null: a container
		size_t index = SIZE_MAX;                 // an array's: which element
	};
	captured_owner owned_by(const class_instance* object) { return object ? captured_owner{ element_object_key(*object), object->get_class_definition() } : captured_owner{}; }
	captured_owner owner_of(const script_value& cell);
	template <typename Holder>
	captured_owner held_owner(const Holder& holder) {
		if (holder.component_base) { return held_owner(*holder.component_base); }
		if (holder.string_base) { return held_owner(*holder.string_base); }
		if (holder.container) { return { holder.container.get(), nullptr, holder.container_index }; }
		if (holder.container_map) { return { holder.container_map.get() }; }
		if (holder.property) { return owned_by(holder.property->receiver && holder.property->receiver->is_instance() ? holder.property->receiver->unchecked_instance() : nullptr); }
		return holder.plain_cell() ? owner_of(*holder.cell()) : owned_by(holder.live_owner());
	}
	captured_owner owner_of(const script_value& cell) {
		switch (cell.raw_storage_index()) {
		case script_value::TYPEID_ARRAY:
			if (const auto& array = cell.unchecked_get_array_storage(); array.use_count() > 1) { return { array.get() }; }
			return {};
		case script_value::TYPEID_MAP:
			if (const auto& map = cell.unchecked_get_map_storage(); map.use_count() > 1) { return { map.get() }; }
			return {};
		case script_value::TYPEID_OBJECT: {
			const auto& object = cell.unchecked_object_handle();
			const bool elsewhere = object && !cell.is_shared_ptr_type() && object->is_instance() && (object.use_count() > 1 || object->object_use_count() > 1);
			return owned_by(elsewhere ? object->unchecked_instance() : nullptr);
		}
		case script_value::TYPEID_REFERENCE:
			break;
		default:
			return {};
		}
		if (cell.holds_place()) {   // asked as it stands: a holder made of it would box the caller's variable
			const auto& place = *cell.place_record();
			if (place.local) { return owner_of(*place.local); }
			if (place.entry_map) { return { place.entry_map }; }
			return place.elem_array ? captured_owner{ place.elem_array, nullptr, place.elem_index } : owned_by(place.object_gone() ? nullptr : place.instance);
		}
		return held_owner(*cell.get_reference_holder());
	}
	// Whether a value of a declared type can hold an object of cls, itself or in any part of it; no cls: an array or a map
	bool type_may_hold(const type_info* type, const class_definition* cls, engine& eng, std::vector<const class_definition*>& asked) {
		if (!type) { return true; }
		switch (type->base_type) {
		case script_value_type::jai_any_type:
			return true;
		case script_value_type::jai_array_type:
			return !cls || type_may_hold(type->element_type().get(), cls, eng, asked);
		case script_value_type::jai_map_type:
			return !cls || type_may_hold(type->value_type().get(), cls, eng, asked);
		case script_value_type::jai_shared_ptr_type:
		case script_value_type::jai_weak_ptr_type:
			return type_may_hold(type->element_type().get(), cls, eng, asked);
		case script_value_type::jai_object_type: {
			const auto declared = engine_access::get_class_registry(eng).find_script_class(std::string(type->type_name));
			if (!declared) { return true; }
			for (const class_definition* held : declared->class_family()) {
				if (held == cls) { return true; }
				if (std::find(asked.begin(), asked.end(), held) != asked.end()) { continue; }
				asked.push_back(held);
				for (const uint32_t slot : held->handle_bearing_slots()) {
					if (!held->slot_is_dropped(slot) && type_may_hold(held->get_field_declared_type(held->slot_field(slot)).get(), cls, eng, asked)) { return true; }
				}
			}
			return false;
		}
		default:
			return false;
		}
	}

	// One captured name, resolved at the barrier from the LIVE global value
	struct resolved_capture : capture_use {
		explicit resolved_capture(const capture_use& use) : capture_use(use) {}
		const parallel_admission::capture_entry* entry = nullptr;
		const script_value* cell = nullptr;  // the variable (null: a C++ property's value)
		// the snapshot cache's key: symbol ids are interner indices, so the top bit is free
		uint64_t cache_key() const { return entry->name_id | (method_scope ? (uint64_t(1) << 63) : 0); }
		std::optional<script_value> source;  // deref'd live value; for a borrow this handle
		                                     // IS the region anchor (held until the join)
		parallel_capture_kind kind = parallel_capture_kind::scalar;
		bool slots_hold_objects = false;     // written: a body may call their methods
		captured_owner owner;                // what the variable is a part of
		uint64_t slots_of = UINT64_MAX;      // another name of an index-written array, touched at the lane's own slot alone: a worker reaches it under both
		bool judged = false;                 // refuse_written_reads has met it
		bool sliced = false;                 // in_place: the plan's sliced input, each element one worker's alone (proven below)
		bool host = false;                   // object: a C++ class's instance (each worker's view shares its C++ object)
		size_t place = SIZE_MAX;             // the chunk loop's parameter that holds it (settle_chunk_loop); none: the body reads it by name
		const void* object = nullptr;        // object: its identity, which no element may have (what it holds by value no handle names)
		std::vector<const class_definition*> classes;   // object: the classes of the instances it holds
		std::vector<const class_definition*> contained_classes;   // and of those in the containers its objects hold, whose methods are pinned as a field's are
		// stream: each worker's copy and the cursors it follows, seeded together once the region is sure to run
		std::vector<std::pair<script_value, const parallel_schedule_cursor*>> stream_copies;
	};

	// A captured class instance, or a handle to one, a body reads through a worker's own view: a script class whose value
	// tree is flat (fields of values only, no script destructor), or a C++ class's instance held directly. Lists the
	// classes of the instances it holds; null when admitted, else what the value holds that keeps it out
	struct captured_object_shape {
		captured_arrays& arrays;
		bool withheld = false;   // it holds one the region's lanes write
		bool withholds(const script_value& value) const { return value.raw_storage_index() == script_value::TYPEID_ARRAY && arrays.writes(value.unchecked_array_node()); }
		bool host = false;
		std::vector<const class_definition*> classes, contained_classes;
		std::vector<const class_definition*> told;   // those whose objects need no look: declared_parts listed all they hold
	};
	// The classes of all an object of cls holds, as its fields declare them (own: with cls, contained: those in its containers). false: its values are to be
	// asked, as a field's class has subclasses or runs a destructor, or are copied before any lane runs, as a map of its own runs script to place a key
	bool declared_parts(const class_definition& cls, std::vector<const class_definition*>& own, std::vector<const class_definition*>& contained) {
		if (!cls.flat_value_semantics() || cls.value_tree_runs_destructor()) { return false; }
		if (std::find(own.begin(), own.end(), &cls) == own.end()) { own.push_back(&cls); }
		for (const uint32_t slot : cls.handle_bearing_slots()) {
			const type_info* t = cls.get_field_declared_type(cls.slot_field(slot)).get();
			bool in_container = false;
			for (; t && (t->base_type == script_value_type::jai_array_type || t->base_type == script_value_type::jai_map_type); in_container = true) {
				const bool map = t->base_type == script_value_type::jai_map_type;
				if (const type_info* const key = map ? t->key_type().get() : nullptr; key && !key->is_enum &&
				    (key->base_type == script_value_type::jai_object_type || key->base_type == script_value_type::jai_array_type || key->base_type == script_value_type::jai_map_type)) { return false; }
				t = (map ? t->value_type() : t->element_type()).get();
			}
			if (!t || t->base_type != script_value_type::jai_object_type || t->is_enum) { continue; }
			const auto held = engine_access::get_class_registry(*cls.get_engine()).find_script_class(std::string(t->type_name));
			if (!held || held->class_family().size() != 1 || !declared_parts(*held, in_container ? contained : own, contained)) { return false; }
		}
		return true;
	}
	const char* captured_container_refusal(const script_value& container, captured_object_shape& shape);
	const char* captured_object_refusal(const script_value& v, captured_object_shape& shape, bool top) {
		const auto& holder = v.unchecked_object_handle();
		if (!holder || !holder->is_instance()) { return "a bound host object"; }
		const auto* inst = holder->unchecked_instance();
		const class_definition* cd = inst->get_class_definition();
		if (!cd) { return "an object of no class"; }
		if (cd->is_cpp_class()) {
			const script_value* native = inst->native();
			const auto native_holder = native ? native->get_object_holder() : nullptr;
			if (!top) { return "a C++ object inside a script object"; }
			if (!native_holder || !native_holder->holds_object()) { return "a C++ object the script does not own"; }
			shape.host = true;
			shape.classes.push_back(cd);
			return nullptr;
		}
		if (std::find(shape.told.begin(), shape.told.end(), cd) != shape.told.end()) { return nullptr; }
		if (declared_parts(*cd, shape.classes, shape.contained_classes)) {
			shape.told.push_back(cd);
			return nullptr;
		}
		if (cd->find_cpp_base_class()) { return "a script class over a C++ class"; }
		if (!cd->flat_value_semantics()) { return "an object holding a handle, a function, a var field or a C++ object"; }
		if (cd->value_tree_runs_destructor()) { return "an object whose class runs a destructor"; }
		if (std::find(shape.classes.begin(), shape.classes.end(), cd) == shape.classes.end()) { shape.classes.push_back(cd); }
		const char* result = nullptr;
		const_cast<class_instance*>(inst)->for_each_field([&](uint64_t, script_value& field) {
			const script_value& value = field.deref();
			if (result || shape.withholds(value)) { return; }
			if (value.raw_storage_index() == script_value::TYPEID_OBJECT) { result = captured_object_refusal(value, shape, false); }
			captured_object_shape parts{ shape.arrays };   // a container's objects are its own: only their classes and what keeps one out count
			if (value.is_array() || value.is_map()) { result = captured_container_refusal(value, parts); }
			for (const auto* found : { &parts.classes, &parts.contained_classes }) {
				for (const class_definition* held : *found) {
					if (std::find(shape.contained_classes.begin(), shape.contained_classes.end(), held) == shape.contained_classes.end()) { shape.contained_classes.push_back(held); }
				}
			}
		});
		return result;
	}
	const class_definition* instance_class(const script_value& v) {
		const bool instance = v.raw_storage_index() == script_value::TYPEID_OBJECT && v.unchecked_object_handle() && v.unchecked_object_handle()->is_instance();
		return instance ? v.unchecked_object_handle()->unchecked_instance()->get_class_definition() : nullptr;
	}
	const char* captured_container_object_refusal(const script_value& v, captured_object_shape& shape) {
		const auto& holder = v.unchecked_object_handle();
		if (!holder) { return nullptr; }
		if (v.is_shared_ptr_type()) { return "a shared_ptr in a container"; }
		if (holder->is_instance() && holder->unchecked_instance()->get_class_definition() &&
		    holder->unchecked_instance()->get_class_definition()->is_cpp_class()) {
			return "a C++ object in a container";
		}
		return captured_object_refusal(v, shape, false);
	}
	// A captured array or map's objects: flat value-class instances a worker's detached copy owns; a C++ object or a handle in a
	// container is shared state no copy can part
	const char* captured_container_refusal(const script_value& container, captured_object_shape& shape) {
		std::vector<const script_value*> work{ &container.deref() };
		while (!work.empty()) {
			const script_value& v = *work.back();
			work.pop_back();
			if (&v != &container.deref() && shape.withholds(v)) {
				shape.withheld = true;
				continue;
			}
			switch (v.raw_storage_index()) {
			case script_value::TYPEID_ARRAY: {
				const script_array& a = *v.unchecked_array_node();
				if (a.kind() == script_array::kind_t::obj) {
					const size_t n = a.is_inline() ? std::min<size_t>(a.size(), 1) : a.size();   // inline elements are of one class, which holds numbers
					const class_definition* const of = a.is_inline() || !a.element_record() ? nullptr : a.element_record()->cls;
					for (size_t i = 0; i < n; ++i) {
						const script_value element = a.get(i, v.payload_engine());
						if (const char* refusal = captured_container_object_refusal(element, shape)) { return refusal; }
						const class_definition* const cd = of ? instance_class(element) : nullptr;
						if (!cd) { continue; }
						if (std::find(shape.told.begin(), shape.told.end(), cd) == shape.told.end()) {
							if (!shape.arrays.copies_whole(of)) { shape.arrays.whole.push_back(of); }
						} else if (of->class_family().size() == 1) { break; }   // no other class stands in the array
					}
				} else if (!a.is_typed()) {
					for (const auto& element : a.values()) { work.push_back(&element.deref()); }
				}
				break;
			}
			case script_value::TYPEID_MAP:
				for (const auto& [key, value] : v.unchecked_as_map()) {
					if (script_map::finds_by_identity(key)) { shape.arrays.keys.emplace_back(key.key_identity(), instance_class(key)); }
					work.push_back(&key);
					work.push_back(&value.deref());
				}
				break;
			case script_value::TYPEID_OBJECT:
				if (const char* refusal = captured_container_object_refusal(v, shape)) { return refusal; }
				break;
			case script_value::TYPEID_WEAK_PTR:
				return "a weak_ptr in a container";
			default:
				break;
			}
		}
		return nullptr;
	}
	// The class chain's script overloads of a method, nearest first (the override hides its base's)
	bool script_method_in_chain(const class_definition* cls, uint64_t name_id) {
		std::vector<const class_definition*> stack{ cls };
		while (!stack.empty()) {
			const class_definition* c = stack.back();
			stack.pop_back();
			auto it = c->script_method_overloads().find(name_id);
			if (it != c->script_method_overloads().end() && !it->second.empty()) { return true; }
			for (const auto& parent : c->get_parent_classes()) { if (parent) { stack.push_back(parent.get()); } }
		}
		return false;
	}
	// A null, or a handle that holds no object
	bool names_nothing(const script_value& v) {
		return v.raw_storage_index() == script_value::TYPEID_NULL || (v.raw_storage_index() == script_value::TYPEID_OBJECT && !v.unchecked_object_handle());
	}
	// The elements a subscript of a captured container, or a loop over it, can name. One primitive, string or character stands for all
	// of its container: none has a class. False where v holds no elements
	bool captured_element_values(const script_value& v, engine& eng, std::vector<script_value>& out) {
		if (v.raw_storage_index() == script_value::TYPEID_ARRAY) {
			const script_array* node = v.unchecked_array_node();
			const size_t count = !node ? 0 : node->is_inline() || (node->is_typed() && node->kind() != script_array::kind_t::obj) ? std::min<size_t>(node->size(), 1) : node->size();
			for (size_t i = 0; i < count; ++i) { out.push_back(node->get(i, &eng).deref()); }
		} else if (v.raw_storage_index() == script_value::TYPEID_MAP) {
			for (const auto& [key, value] : v.unchecked_as_map()) { out.push_back(value.deref()); }
		} else if (v.raw_storage_index() == script_value::TYPEID_STRING) {
			out.push_back(v);
		} else {
			return names_nothing(v);
		}
		return true;
	}
	// Whether no member can be read of anything a captured value holds, as it holds nothing: a null handle, an empty container, a
	// container of those
	bool holds_nothing(const script_value& held, engine& eng) {
		std::vector<script_value> work{ held.deref() };
		while (!work.empty()) {
			const script_value v = std::move(work.back());
			work.pop_back();
			if (v.is_array() || v.is_map()) {
				captured_element_values(v, eng, work);
			} else if (!names_nothing(v)) {
				return false;
			}
		}
		return true;
	}
	// The values a chain from a captured name can name in the captured value: a field step takes the field, a subscript and the
	// element a builtin hands back (first, last, get) every element (the index is each iteration's own). A null on the way names
	// nothing. False where a step is none of these
	bool captured_chain_values(const expression* chain, const script_value& root, engine& eng, std::vector<script_value>& out) {
		if (chain->get_type() == node_type::identifier_expr || (chain->get_type() == node_type::member_expr && static_cast<const member_expr*>(chain)->is_static)) {
			out.push_back(root.deref());
			return true;
		}
		std::vector<script_value> below;
		if (chain->get_type() == node_type::member_expr) {
			const auto* m = static_cast<const member_expr*>(chain);
			if (!captured_chain_values(m->object.get(), root, eng, below)) { return false; }
			for (const script_value& v : below) {
				if (names_nothing(v)) { continue; }
				if (v.raw_storage_index() != script_value::TYPEID_OBJECT || !v.unchecked_object_handle()->is_instance()) { return false; }
				const script_value* field = v.unchecked_object_handle()->unchecked_instance()->find_field_value(m->member_id);
				if (!field) { return false; }
				out.push_back(field->deref());
			}
			return true;
		}
		const expression* container = detail::element_handing_receiver(chain);
		if (!container && chain->get_type() == node_type::binary_expr && static_cast<const binary_expr*>(chain)->op.type == token_type::left_bracket) {
			container = static_cast<const binary_expr*>(chain)->left.get();
		}
		if (!container || !captured_chain_values(container, root, eng, below)) { return false; }
		return std::all_of(below.begin(), below.end(), [&](const script_value& v) { return captured_element_values(v, eng, out); });
	}
	// The objects, arrays and maps an element's value is or reaches (through the fields the body can: reach) that are among `objects` (sorted), in the walk's order. alone: how many hold a
	// handle that no other keeps (0: an element's own is not asked)
	void objects_reached(const script_value& v_in, const std::vector<const void*>& objects, engine& eng, const reach_filter& reach, std::vector<const void*>& met, size_t alone = 0) {
		const script_value& v = v_in.deref();
		const auto one = [&](const void* object) { return std::binary_search(objects.begin(), objects.end(), object); };
		switch (v.raw_storage_index()) {
		case script_value::TYPEID_OBJECT: {
			const auto& holder = v.unchecked_object_handle();
			if (!holder || !holder->is_instance()) { return; }
			auto* inst = holder->unchecked_instance();
			const void* key = element_object_key(*inst);
			if (one(key) || one(inst)) { met.push_back(one(key) ? key : inst); }
			if (alone && v.is_shared_ptr_type() && holder.use_count() > alone) { return; }   // it may lead back here; the element proof refuses it
			inst->for_each_field([&](uint64_t id, script_value& field) { if (reach.names(id)) { objects_reached(field, objects, eng, reach.below(id), met, 1); } });
			break;
		}
		case script_value::TYPEID_ARRAY: {
			const script_array* node = v.unchecked_array_node();
			if (node && one(node)) { met.push_back(node); }
			if (!node || (node->is_typed() && node->kind() != script_array::kind_t::obj)) { return; }
			for (size_t i = 0; i < node->size(); ++i) { objects_reached(node->get(i, &eng), objects, eng, reach, met, 2); }
			break;
		}
		case script_value::TYPEID_MAP: {
			if (const void* const map = &v.unchecked_as_map(); one(map)) { met.push_back(map); }
			for (const auto& entry : v.unchecked_as_map()) { objects_reached(entry.second, objects, eng, reach, met, 1); }
			break;
		}
		case script_value::TYPEID_WEAK_PTR:   // an element itself, whose lane reaches the object through lock(); a held one the element proof refuses
			if (auto locked = alone ? nullptr : v.get_weak_ptr().lock()) { objects_reached(script_value(std::move(locked), v.get_type_info(), &eng), objects, eng, reach, met); }
			break;
		default:
			break;
		}
	}

	std::vector<size_t> partition_flat(size_t n, size_t chunks) {
		std::vector<size_t> bounds(chunks + 1);
		for (size_t k = 0; k <= chunks; ++k) {
			bounds[k] = n * k / chunks;
		}
		return bounds;
	}

	std::vector<size_t> partition_weighted(const std::vector<double>& weights, size_t chunks) {
		double total = 0.0;
		for (double w : weights) { total += w; }
		if (!(total > 0.0)) { return partition_flat(weights.size(), chunks); }
		std::vector<size_t> bounds(chunks + 1);
		bounds[0] = 0;
		bounds[chunks] = weights.size();
		double prefix = 0.0;
		size_t k = 1;
		for (size_t i = 0; i < weights.size() && k < chunks; ++i) {
			if (prefix >= total * static_cast<double>(k) / static_cast<double>(chunks)) {
				bounds[k++] = i;
			}
			prefix += weights[i];
		}
		while (k < chunks) { bounds[k++] = weights.size(); }
		return bounds;
	}

	// The storage index names the kind, so equal indices share a component count; bitwise, as floats compare below
	bool vec_words_equal(const script_value& a, const script_value& b) {
		const script_vec_node& an = a.unchecked_vec_node();
		return std::memcmp(an.words, b.unchecked_vec_node().words, an.count * sizeof(uint32_t)) == 0;
	}

	// Flat-table content equality for the snapshot-capture cache: top-level string or math
	// vector, or a hetero array (same type stamp) whose elements are strings / vectors / raw
	// scalars / null. Live elements compare through deref; detached copies hold no references.
	// Any deeper shape returns false - the caller re-detaches rather than risks.
	bool flat_snapshot_equal(const script_value& live_in, const script_value& cached) {
		const script_value& live = live_in.deref();
		const size_t li = live.raw_storage_index();
		if (li != cached.raw_storage_index()) { return false; }
		if (li == script_value::TYPEID_STRING) {
			return *live.get_storage().get<strong_ptr<script_string>>() ==
			       *cached.get_storage().get<strong_ptr<script_string>>();
		}
		if (li == script_value::TYPEID_UTF8_STRING) {
			const auto& a = live.get_storage().get<strong_ptr<script_utf8>>();
			const auto& b = cached.get_storage().get<strong_ptr<script_utf8>>();
			return a && b && a->bytes == b->bytes;
		}
		if (script_value::is_math_index(li)) { return vec_words_equal(live, cached); }
		if (li != script_value::TYPEID_ARRAY) { return false; }
		const script_array* ln = live.unchecked_array_node();
		const script_array* cn = cached.unchecked_array_node();
		if (ln->is_typed() || cn->is_typed()) { return false; }
		if (live.get_type_info().get() != cached.get_type_info().get() || cached.key_identity() != ln) { return false; }
		const auto& lv = ln->values();
		const auto& cv = cn->values();
		if (lv.size() != cv.size()) { return false; }
		for (size_t i = 0; i < lv.size(); ++i) {
			const script_value& a = lv[i].deref();
			const script_value& b = cv[i];
			const size_t ai = a.raw_storage_index();
			if (ai != b.raw_storage_index()) { return false; }
			switch (ai) {
			case script_value::TYPEID_STRING:
				if (*a.get_storage().get<strong_ptr<script_string>>() !=
				    *b.get_storage().get<strong_ptr<script_string>>()) { return false; }
				break;
			case script_value::TYPEID_INT:
				if (a.unchecked_as_int() != b.unchecked_as_int()) { return false; }
				break;
			case script_value::TYPEID_FLOAT: {
				// Bitwise: NaN-stable (== would force a re-detach every region)
				const script_float af = a.unchecked_as_float();
				const script_float bf = b.unchecked_as_float();
				if (std::memcmp(&af, &bf, sizeof(af)) != 0) { return false; }
				break;
			}
			case script_value::TYPEID_BOOL:
				if (a.unchecked_as_bool() != b.unchecked_as_bool()) { return false; }
				break;
			case script_value::TYPEID_CHAR:
				if (a.unchecked_as_char() != b.unchecked_as_char()) { return false; }
				break;
			case script_value::TYPEID_NULL:
				break;
			default:
				if (!script_value::is_math_index(ai) || !vec_words_equal(a, b)) { return false; }
				break;
			}
		}
		return true;
	}

	// One snapshot/string capture, cache-aware: a content-matched cached copy is reused
	// outright (types re-registered); a miss detaches as before and (re)stores the record only when
	// flat_snapshot_equal can prove the shape. `validated` memoizes ONE content proof
	// per region per name: the first slot compares against the live source, and
	// siblings whose record carries the same store serial hold identical content by
	// construction (stored single-threaded at one barrier from one source), so they
	// skip the compare. Throws propagate to the caller's existing per-capture handler.
	void provision_snapshot_capture(parallel_statement_binding& binding, uint64_t name_id,
	                                const script_value& source, engine& eng,
	                                std::vector<type_info*>& value_types,
	                                script_value& provisioned,
	                                uint64_t region_serial,
	                                std::unordered_map<uint64_t, uint64_t>& validated
#ifdef JAISCRIPT_VM_PROFILE
	                                , parallel_engine_state::region_phase_prof* prof
	                                , std::string_view prof_name
#endif
	                                ) {
		parallel_statement_binding::snapshot_capture_cache_entry* cached = nullptr;
		for (auto& e : binding.snapshot_cache) {
			if (e.name_id == name_id) { cached = &e; break; }
		}
		if (cached) {
			const auto memo = validated.find(name_id);
			const bool proven = memo != validated.end() && memo->second == cached->built_serial;
			if (proven || flat_snapshot_equal(source, cached->value)) {
				if (!proven) { validated[name_id] = cached->built_serial; }
#ifdef JAISCRIPT_VM_PROFILE
				if (prof) { ++prof->cache_hits; }
#endif
				value_types.insert(value_types.end(), cached->types.begin(), cached->types.end());
				provisioned = cached->value;
				return;
			}
		}
#ifdef JAISCRIPT_VM_PROFILE
		if (prof) { ++prof->cache_misses; ++prof->cache_miss_names[std::string(prof_name)]; }
		const uint64_t prof_detach0 = __rdtsc();
#endif
		std::vector<type_info*> fresh_types;
		provisioned = source.parallel_detached_copy(&eng, &fresh_types);
#ifdef JAISCRIPT_VM_PROFILE
		if (prof) { prof->cache_miss_cyc[std::string(prof_name)] += __rdtsc() - prof_detach0; }
#endif
		value_types.insert(value_types.end(), fresh_types.begin(), fresh_types.end());
		if (flat_snapshot_equal(source, provisioned)) {
#ifdef JAISCRIPT_VM_PROFILE
			if (prof) { ++prof->cache_stores; }
#endif
			parallel_statement_binding::snapshot_capture_cache_entry rec;
			rec.name_id = name_id;
			rec.built_serial = region_serial;
			rec.value = provisioned;
			rec.types = std::move(fresh_types);
			if (cached) { *cached = std::move(rec); }
			else { binding.snapshot_cache.push_back(std::move(rec)); }
		} else {
#ifdef JAISCRIPT_VM_PROFILE
			if (prof) { ++prof->cache_unprovable; }
#endif
			if (cached) {
				// Shape stopped being provable: the record can never hit again - drop its pins
				cached->name_id = 0;
				cached->built_serial = 0;
				cached->value = script_value(std::monostate{}, &eng);
				cached->types.clear();
			}
		}
	}

} // namespace

// ============================== THE REGION (one fork for both forms) ==============================
script_value parallel_bound_pin(const parallel_method_pin& pin, const script_value& receiver, uint64_t name_id, engine* eng) {
	return script_value::make_function([pin_ptr = &pin, receiver, name_id, eng](const std::vector<script_value>& args) {
		return call_parallel_host_pin(*pin_ptr, receiver, name_id, args, eng);
	}, eng);
}

script_value* parallel_script_field(class_instance& inst, uint64_t member_id, uint8_t accessor) {
	if (const class_definition* cls = inst.get_class_definition()) {
		const class_definition* owner = cls->find_field_declaring_class(member_id);
		if (owner && !owner->is_script_class()) { return nullptr; }
		if (const uint32_t slot = cls->field_slot(member_id); slot != class_definition::k_no_field_slot && !cls->slot_is_plain_field(slot, accessor)) { return nullptr; }
	}
	return inst.find_field_value(member_id);
}

JAI_NOINLINE checked_result<void> parallel_method_not_admitted(const parallel_method_pin_table* pins, const class_definition* cls, uint64_t name_id, const class_definition* written_in,
                                                               const string_symbolizer* symbols) {
	if (cls) {
		if (auto access = enforce_member_access(cls, name_id, written_in); !access) { return access; }
	}
	if (pins && cls) {
		for (const auto& refused : pins->refused_methods) {
			if (refused.cls == cls && refused.name_id == name_id) { return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation), std::string_view(refused.text)); }
		}
	}
	return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation),
		"method '{0}' was not admitted in this parallel body (admitted: single-overload methods of the element's class, of a "
		"class whose instance it holds or the body made, or of their bases, touching only that object, local, or captured-read state)",
		symbols ? listed_member_id(*symbols, name_id) : name_id);
}

std::optional<script_value> parallel_chunk_binding(engine& eng, uint64_t name_id, bool converts) {
	const parallel_region_table* region = engine_access::parallel_region_active(eng) ? engine_access::parallel_state(eng).active_region : nullptr;
	const parallel_region_table::entry* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
	if (!chunk || !chunk->definition_env || !*chunk->definition_env) { return std::nullopt; }
	if (converts && region->refused_conversions && std::find(region->refused_conversions->begin(), region->refused_conversions->end(), name_id) != region->refused_conversions->end()) {
		return script_value(std::monostate{}, &eng);
	}
	auto bound = (*chunk->definition_env)->get(name_id);
	return bound ? std::move(bound.value()) : script_value(std::monostate{}, &eng);
}

JAI_NOINLINE checked_result<void> parallel_conversion_not_admitted(uint64_t class_name_id) {
	return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation),
		"converting constructor of '{0}' was not admitted in this parallel body (the statement admits a conversion into a slot it can "
		"type)", class_name_id);
}

JAI_NOINLINE checked_result<void> parallel_copy_not_admitted(uint64_t class_name_id) {
	return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation),
		"copy constructor of '{0}' was not admitted in this parallel body (a body copies an instance whose copy constructor follows "
		"the body rules)", class_name_id);
}

JAI_NOINLINE checked_result<void> parallel_default_construction_not_admitted(uint64_t class_name_id) {
	return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation),
		"default constructor of '{0}' was not admitted in this parallel body (a resize builds its new elements with it where the "
		"statement can type the array)", class_name_id);
}

// === Shared objects: what a worker reaches through a host call is read through a borrow, never through its handle ===

script_value parallel_object_borrow(const class_instance& source, type_info_ptr tag, engine& eng) {
	parallel_engine_state& state = engine_access::parallel_state(eng);
	const parallel_region_table* const region = state.active_region;
	const size_t handle = region && region->handle_table ? (*region->handle_table)[handle_object_place(*region->handle_objects, *region->handle_table, &source)] : 0;
	if ((handle && handle <= region->walked_handles) || (source.region_tag() != 0 && source.region_tag() == engine_access::parallel_region_serial(eng))) {
		throw shared_read_refused("a host call in a parallel body returned an object one of its iterations owns (an element, or an object a chunk made)");
	}
	const parallel_region_table::entry* entry = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
	if (!entry || !entry->borrows) { throw runtime_error("a shared object was reached outside a parallel chunk"); }
	object_borrows& borrows = *entry->borrows;
	auto [known, fresh] = borrows.by_source.try_emplace(&source, nullptr);
	if (fresh) {
		auto record = std::make_unique<object_borrow_record>();
		record->source = &source;
		record->eng = &eng;
		record->lane = &borrows;
		class_definition* cd = source.get_class_definition();
		const script_value* native = source.native();
		const auto* native_holder = native ? native->peek_object_holder() : nullptr;
		if (cd && native_holder && (native_holder->holds_object() || native_holder->bound_object())) {
			// the worker's own instance and holders over the same C++ object: host members run on it, never on the shared handle
			auto instance = class_instance::make(cd->interned_name_id(), &eng);
			instance->set_class_definition(cd);
			instance->set_native_view(native_holder->holds_object()
				? script_value::make_cpp_object(native_holder->type_name(), native_holder->type_id(), native_holder->host_object(), &eng)
				: script_value::make_cpp_reference(native_holder->type_name(), native_holder->type_id(), native_holder->bound_object(), native_holder->lock_weak_data(), &eng));
			record->view = script_value::make_class_object(*cd, std::move(instance), &eng);
		}
		known->second = record.get();
		borrows.records.push_back(std::move(record));
	}
	return script_value::make_object_borrow(known->second, std::move(tag), &eng);
}

constexpr uint32_t k_shared_view = UINT32_MAX;   // the region_tag of a worker's holder over a C++ object the program holds: no region's serial

script_value parallel_shared_object(const script_value::object_holder* holder, const type_info_ptr& tag, engine& eng) {
	if (!holder) { return script_value(std::monostate{}, &eng); }
	if (holder->is_instance()) { return parallel_object_borrow(*holder->unchecked_instance(), tag, eng); }
	if (holder->holds_object()) {
		script_value view = script_value::make_cpp_object(holder->type_name(), holder->type_id(), holder->host_object(), &eng);
		view.set_type_info(tag);
		view.unchecked_object_handle()->host().region_tag = k_shared_view;
		return view;
	}
	throw runtime_error("value is not value-semantic (object)");
}

bool parallel_lanes_write(engine& eng, const void* container) noexcept {
	const parallel_region_table* region = engine_access::parallel_state(eng).active_region;
	const captured_arrays* const arrays = region ? region->arrays : nullptr;
	return arrays && (arrays->writes(static_cast<const script_array*>(container)) || std::binary_search(arrays->swapped.begin(), arrays->swapped.end(), container));
}

namespace {
// The script class whose values an array of this element type may hold as cells (null: none)
const class_definition* cell_class(const type_info* element, engine& eng) {
	const auto cls = element && element->base_type == script_value_type::jai_object_type && !element->is_enum ? engine_access::get_class_registry(eng).find_script_class(element->type_name) : nullptr;
	return cls && cls->assigned_in_place() ? cls.get() : nullptr;
}
}

script_value parallel_shared_value(const script_value& value, const object_borrow_record& from) {
	const script_value& v = value.deref();
	switch (v.raw_storage_index()) {
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
		case script_value::TYPEID_PARALLEL_BORROW:
			return v;
		case script_value::TYPEID_ARRAY:
		case script_value::TYPEID_MAP: {
			const void* const node = v.key_identity();
			if (const auto kept = from.lane->containers.find(node); node && kept != from.lane->containers.end()) { return kept->second; }
			std::vector<type_info*> types;   // asked for, each copy stands for the program's
			script_value copy = v.parallel_detached_copy(from.eng, &types);
			if (!node) { return copy; }
			std::unordered_set<const type_info*> arrays;
			for (const type_info* held : types) {
				if (held->base_type != script_value_type::jai_array_type || !arrays.insert(held).second) { continue; }
				if (const class_definition* const cls = cell_class(held->element_type().get(), *from.eng)) { from.lane->cells.emplace(node, cls); }
			}
			return from.lane->containers.emplace(node, std::move(copy)).first->second;
		}
		default:
			return v.parallel_detached_copy(from.eng);
	}
}

namespace {
template <typename Stand_in>
void replace_borrows(script_value& root, engine& eng, std::unordered_set<const void*>* seen, const Stand_in& stand_in);

// Every field of a shared object in a worker's own instance of its class, as a worker reads it: an object one of them holds is a borrow, which the
// field's declared type admits for the object it names and a checked store would refuse. own: copies that stand for nothing, as an object's copy holds
void take_shared_fields(class_instance& copy, const object_borrow_record& from, bool own) {
	from.source->for_each_field([&](uint64_t id, const script_value& field) {
		script_value read = parallel_shared_value(field, from);
		copy.set_field_unchecked(id, own ? read.clone() : std::move(read));
	});
}

// One instance of its own of what a borrow names
script_value own_instance_of(const script_value& borrow) {
	const object_borrow_record& record = *borrow.parallel_object_borrow();
	engine& eng = *record.eng;
	const class_instance& source = *record.source;
	class_definition* cd = source.get_class_definition();
	if (!cd) { throw runtime_error("a shared object in a parallel body has no class to copy it by"); }
	auto copy = cd->allocate_instance();
	copy->set_class_definition(cd);
	take_shared_fields(*copy, record, /*own=*/true);
	if (const script_value* native = source.native()) {
		const auto* native_holder = native->peek_object_holder();
		if (!native_holder || !native_holder->holds_object() || !cd->has_copy_function()) {
			throw runtime_error("a shared object in a parallel body cannot be copied by value: its C++ object has no copy function");
		}
		auto copied = cd->copy_object(native_holder->host_object().get());
		if (!copied) { throw runtime_error("Failed to copy C++ object of type '" + std::string(source.get_class_name()) + "'. The registered copy function returned null."); }
		copy->set_native(script_value::make_cpp_object(source.get_class_name(), cd->get_type_id(), copied, &eng));
		copy->region_tag(engine_access::parallel_region_serial(eng));
	}
	cd->register_live_instance(copy.get());
	script_value result = script_value::make_class_object(*cd, std::move(copy), &eng);
	result.set_type_info(borrow.get_type_info());
	return result;
}
}

script_value parallel_object_copy(const script_value& borrow, const object_borrow_record& record) {
	if (borrow.is_shared_ptr_type()) { return borrow; }
	script_value result = own_instance_of(borrow);
	replace_borrows(result, *record.eng, nullptr, [](const script_value& held) {
		return held.is_shared_ptr_type() ? held : held.parallel_object_borrow() ? own_instance_of(held) : held.clone();
	});
	return result;
}

script_value parallel_by_value(const script_value& value) {
	const object_borrow_record* record = value.parallel_object_borrow();
	if (!record) { return value; }
	engine& eng = *record->eng;
	class_definition* cd = record->source->get_class_definition();
	if (!cd) { throw runtime_error("a shared object in a parallel body has no class to copy it by"); }
	auto copy = class_instance::make(cd->interned_name_id(), &eng);   // inert: its death runs no destructor the serial loop does not run
	copy->set_class_definition(cd);
	take_shared_fields(*copy, *record, /*own=*/false);
	if (const auto* view = record->view.peek_object_holder(); view && view->is_instance()) {
		if (const script_value* native = view->unchecked_instance()->native()) { copy->set_native_view(*native); }   // the one C++ object, read only
	}
	script_value result = script_value::make_class_object(*cd, std::move(copy), &eng);
	result.set_type_info(value.get_type_info());
	return result;
}

namespace {
checked_result<void> shared_method_refusal(uint64_t name_id) {
	return checked_result<void>(make_error_code(runtime_error_code::unsupported_operation),
		"method '{0}' cannot run on a shared object in a parallel body (an object reached through a host call takes only its "
		"C++ class's const methods)", name_id);
}

// What the body writes into a container or a text it reads out of a shared object would reach the worker's copy alone. Objects among its elements
// answer for themselves, but for values of a script's class, which an array may hold as cells
checked_result<void> shared_use_refusal(const script_value& held, const member_expr& read, engine& eng) {
	const type_info* const t = held.type_info_raw();
	const type_info* const element = !t ? nullptr : t->base_type == script_value_type::jai_array_type ? t->element_type().get() : t->base_type == script_value_type::jai_map_type ? t->value_type().get() : nullptr;
	const bool objects = element && !cell_class(element, eng) &&
	                     ((element->base_type == script_value_type::jai_object_type && !element->is_enum) || element->base_type == script_value_type::jai_shared_ptr_type);
	const size_t kind = held.raw_storage_index();
	if ((kind == script_value::TYPEID_ARRAY || kind == script_value::TYPEID_MAP || kind == script_value::TYPEID_STRING || kind == script_value::TYPEID_UTF8_STRING) &&
	    (read.written_through & (objects ? member_expr::k_written : member_expr::k_written | member_expr::k_part_written))) {
		return parallel_shared_store_refusal(read.member_id).error_value();
	}
	return {};
}
}

std::optional<checked_result<script_value>> parallel_borrow_field(const script_value& borrow, const member_expr& read, const class_definition* written_in) {
	const object_borrow_record* record = borrow.parallel_object_borrow();
	const uint64_t member_id = read.member_id;
	const class_definition* const cls = record->source->get_class_definition();
	if (cls) {
		if (auto access = enforce_member_access(cls, member_id, written_in); !access) { return access.error_value(); }
	}
	const script_value* field = parallel_script_field(const_cast<class_instance&>(*record->source), member_id, class_definition::k_user_getter);
	if (!field) {
		if (cls && cls->chain_has_nonpublic()) {
			if (auto access = enforce_accessor_access(cls, member_id, engine_access::get_symbolizer(*record->eng)->get_getter_id_with_view(member_id).first, written_in); !access) { return access.error_value(); }
		}
		return std::nullopt;
	}
	if (read.written_through) {
		if (auto refused = shared_use_refusal(field->deref(), read, *record->eng); !refused) { return refused.error_value(); }
	}
	try {
		script_value held = parallel_shared_value(*field, *record);
		const auto [first, last] = record->lane->cells.equal_range(read.part_methods.empty() ? nullptr : field->deref().key_identity());
		for (const uint64_t method : read.part_methods) {   // it would run on the copy's cell
			if (std::any_of(first, last, [&](const auto& cell) { return cell.second->script_chain_defines_method(method); })) {
				return shared_method_refusal(listed_member_id(*engine_access::get_symbolizer(*record->eng), method)).error_value();
			}
		}
		return checked_result<script_value>(std::move(held));
	} catch (const shared_read_refused& refused) {
		return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), refused.literal);
	} catch (const runtime_error&) {
		return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
			"member '{0}' of a shared object cannot be read in a parallel body (it holds a function or a weak_ptr)", member_id);
	}
}

checked_result<void> parallel_borrow_call(const script_value& borrow, uint64_t name_id, const parallel_method_pin_table* pins, const class_definition* written_in) {
	const class_definition* cd = borrow.parallel_object_borrow()->source->get_class_definition();
	const parallel_method_pin* pin = pins && cd && member_access_allowed(cd, name_id, written_in) ? pins->find(cd, name_id) : nullptr;
	const auto listed = [&] { return cd && cd->get_engine() ? listed_member_id(*engine_access::get_symbolizer(*cd->get_engine()), name_id) : name_id; };
	if (!pin) { return parallel_method_not_admitted(pins, cd, name_id, written_in, cd && cd->get_engine() ? engine_access::get_symbolizer(*cd->get_engine()) : nullptr); }
	if (pin->resolved || !parallel_borrow_view(borrow)) {
		return shared_method_refusal(listed());
	}
	return {};
}

const script_value* parallel_borrow_view(const script_value& borrow) noexcept {
	const object_borrow_record* record = borrow.parallel_object_borrow();
	return record && !record->view.is_null() ? &record->view : nullptr;
}

script_value parallel_property_place(const member_expr& read, const script_value& receiver, const class_definition& cls, script_value held,
                                     const parallel_method_pin_table& pins, engine& eng) {
	const bool text = held.is_string() || held.is_utf8_string();
	if (!(read.written_through & (text ? member_expr::k_text_written : member_expr::k_handle_reset)) || !(text || is_resettable_handle(held))) { return held; }
	script_value place = script_value::make_property_reference(receiver, read.member_id, &eng);
	auto* const holder = place.get_reference_holder();
	holder->property->worker_pins = &pins;
	new (holder->cell_storage) script_value(std::move(held));
	holder->property->has_scratch = true;
	return place;
}

checked_result<script_value> parallel_shared_store_refusal(uint64_t member_id) {
	return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
		"member '{0}' is stored on a shared object in a parallel body (a body writes its element, out[i] and the objects it made)", member_id);
}

checked_result<script_value> parallel_shared_host_refusal(uint64_t name_id) {
	return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
		"C++ call '{0}' takes a shared object that holds no C++ object in a parallel body", name_id);
}

namespace {
script_value borrow_handle(const script_value& borrow, engine& eng) {
	const object_borrow_record* record = borrow.parallel_object_borrow();
	auto* source = const_cast<class_instance*>(record->source);
	class_definition* cd = source->get_class_definition();
	script_value handle = script_value::make_class_object(*cd, source->strong_from_this(), &eng);
	handle.set_type_info(borrow.get_type_info());
	return handle;
}

// An array of a class's objects read out of a shared object holds borrows, which no object slot takes; with objects in their place it is
// such an array's node again
bool left_object_slots(const script_value& array, const script_array& node) {
	const type_info* const element = node.is_typed() || !array.type_info_raw() ? nullptr : array.type_info_raw()->element_type().get();
	return element && element->base_type == script_value_type::jai_object_type && !element->is_enum;
}
void return_to_object_slots(const script_value& array, script_array& node, engine& eng) {
	auto& values = node.values();
	if (!std::all_of(values.begin(), values.end(), [](const script_value& v) { return v.raw_storage_index() == script_value::TYPEID_OBJECT && v.peek_object_holder(); })) { return; }
	script_value slots = script_value::make_array(array.type_info_raw()->element_type(), &eng);
	script_array& objects = *slots.unchecked_get_array_storage();
	objects.reserve(values.size());
	for (script_value& v : values) { objects.push(std::move(v)); }
	node = std::move(objects);
	node.note_grown();
}

// Each borrow under root gives way, where it stands, to what stand_in makes of it. seen: the nodes looked through, which two values may share, and
// the stand-ins, which hold no borrow; without it all under root is one value's own, and a stand-in is looked through as well. A holder over the
// shared object's own C++ object (k_shared_view) gives way too where it is held by value
template <typename Stand_in>
void replace_borrows(script_value& root, engine& eng, std::unordered_set<const void*>* seen, const Stand_in& stand_in) {
	std::vector<script_value*> work{ &root };
	const auto first_visit = [&](const void* node) { return !seen || seen->insert(node).second; };
	const auto gives_way = [&](const script_value& v) {
		if (v.raw_storage_index() != script_value::TYPEID_OBJECT) { return v.parallel_object_borrow() != nullptr; }
		const auto* holder = v.is_shared_ptr_type() ? nullptr : v.peek_object_holder();
		return holder && !holder->is_instance() && holder->host().region_tag == k_shared_view;
	};
	const auto replace = [&](script_value& v) {
		v = stand_in(v);
		if (const auto* holder = seen ? v.peek_object_holder() : nullptr; holder && holder->is_instance()) { seen->insert(holder->unchecked_instance()); }
	};
	auto visit_instance = [&](const script_value::object_holder* holder) {
		if (!holder || !holder->is_instance()) { return; }
		class_instance* inst = holder->unchecked_instance();
		if (!first_visit(inst)) { return; }
		inst->for_each_field([&](uint64_t, script_value& field) { work.push_back(&field); });
	};
	while (!work.empty()) {
		script_value* v = work.back();
		work.pop_back();
		if (gives_way(*v)) { replace(*v); }
		switch (v->raw_storage_index()) {
			case script_value::TYPEID_ARRAY: {
				script_array* node = const_cast<script_array*>(v->unchecked_array_node());
				if (!node || !first_visit(node)) { break; }
				if (left_object_slots(*v, *node)) {
					for (auto& element : node->values()) { if (gives_way(element)) { replace(element); } }
					return_to_object_slots(*v, *node, eng);
				}
				if (node->is_inline()) { break; }   // its cells are scalars: no borrow to swap
				if (node->kind() == script_array::kind_t::obj) {
					for (auto& slot : node->objs()) { visit_instance(slot.handle.get()); }
				} else if (!node->is_typed()) {
					for (auto& element : node->values()) { work.push_back(&element); }
				}
				break;
			}
			case script_value::TYPEID_MAP: {
				script_map& map = const_cast<script_map&>(v->unchecked_as_map());
				if (!first_visit(&map)) { break; }
				bool borrowed_key = false;
				for (const auto& [key, value] : map) {
					(void)value;
					if (key.parallel_object_borrow()) { borrowed_key = true; }
				}
				if (borrowed_key) {
					script_map rebuilt(&eng);
					for (const auto& [key, value] : map) {
						script_value own = key;
						if (seen && key.parallel_object_borrow()) { own = borrow_handle(key, eng); } else { replace_borrows(own, eng, seen, stand_in); }   // at the join a key is the object itself
						rebuilt.emplace(std::move(own), value);
					}
					rebuilt.mark_enum_values(map.enum_values());
					map = std::move(rebuilt);
				}
				for (auto& [key, value] : map) {
					(void)key;
					work.push_back(&value);
				}
				break;
			}
			case script_value::TYPEID_OBJECT:
				visit_instance(v->peek_object_holder());
				break;
			default:
				break;
		}
	}
}
}

void parallel_swap_borrows(script_value& root, engine& eng, std::unordered_set<const void*>& seen, std::string& uncopied) {
	replace_borrows(root, eng, &seen, [&](const script_value& held) {
		script_value whole = held.parallel_object_borrow() ? borrow_handle(held, eng) : held;
		if (whole.is_shared_ptr_type()) { return whole; }
		try {
			return whole.clone();
		} catch (const std::exception& refused) {   // the walk goes on: no borrow outlives its record
			if (uncopied.empty()) { uncopied = refused.what(); }
			return whole;
		}
	});
}

class_definition* parallel_bare_host_class(const script_value& value) {
	const script_value& self = value.deref();
	if (self.raw_storage_index() != script_value::TYPEID_OBJECT) { return nullptr; }
	const auto* holder = self.peek_object_holder();
	if (!holder || holder->is_instance() || holder->is_coroutine_handle() || !holder->owner() || holder->type_id() == UINT64_MAX) { return nullptr; }
	return engine_access::get_class_definition(*holder->owner(), holder->type_id()).get();
}

bool parallel_host_arguments(std::vector<script_value>& args) {
	for (auto& arg : args) {
		if (arg.deref().parallel_object_borrow()) {
			const script_value* view = parallel_borrow_view(arg.deref());
			if (!view) { return false; }
			arg = *view;
		}
	}
	return true;
}

std::string parallel_mark_refusal(parallel_mark mark, std::string_view what) {
	const bool serial = mark == parallel_mark::serial;
	return std::string(serial ? "marked jai::serial" : "not marked jai::parallel") + " and cannot be " + std::string(what) + " in a parallel body" + (serial ? "" : " of a strict_parallel engine");
}

checked_result<script_value> call_parallel_host_pin(const parallel_method_pin& pin, const script_value& receiver, uint64_t name_id,
                                                    std::vector<script_value> args, engine* eng, bool property) {
	if (!parallel_host_arguments(args)) { return parallel_shared_host_refusal(name_id); }
	const script_value& self = receiver.deref();
	const auto* holder = self.raw_storage_index() == script_value::TYPEID_OBJECT ? self.peek_object_holder() : nullptr;
	const class_definition* cls = nullptr;
	uint32_t made_by = 0;
	if (holder && holder->is_instance()) {
		cls = holder->unchecked_instance()->get_class_definition();
		made_by = holder->unchecked_instance()->region_tag();
	} else if (holder) {
		cls = parallel_bare_host_class(self);
		made_by = holder->host().region_tag;
	}
	const uint64_t type_id = cls ? cls->get_type_id() : 0;
	const uint64_t arity_bit = uint64_t(1) << std::min<size_t>(args.size(), 63);
	if (pin.serial_arities & arity_bit) {
		const bool unmarked = (pin.unmarked_arities & arity_bit) != 0;
		return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
			property ? (unmarked ? "C++ property '{0}' of '{1}' is not marked jai::parallel and cannot be used in a parallel body of a strict_parallel engine"
			                     : "C++ property '{0}' of '{1}' is marked jai::serial and cannot be used in a parallel body")
			         : (unmarked ? "C++ method '{0}' of '{1}' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine"
			                     : "C++ method '{0}' of '{1}' is marked jai::serial and cannot be called in a parallel body"), name_id, type_id);
	}
	if ((pin.mutating_arities & arity_bit) && !(made_by != 0 && made_by == engine_access::parallel_region_serial(*eng))) {
		if (property) {
			return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
				"C++ property '{0}' of '{1}' is stored on an object this parallel body did not make (only an object it made takes stores)", name_id, type_id);
		}
		return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
			"C++ method '{0}' of '{1}' changes an object this parallel body did not make (only its const methods may run on it)", name_id, type_id);
	}
	args.insert(args.begin(), receiver);
	return pin.method_value.as_function()(args);
}
checked_result<script_value> call_worker_accessor(const parallel_method_pin_table& pins, const script_value& receiver,
                                                  uint64_t accessor_id, uint64_t sym, const script_value* stored) {
	const class_definition* const cls = worker_operand_class(receiver);
	const parallel_method_pin* pin = cls ? pins.find(cls, accessor_id) : nullptr;
	if (!pin) {
		return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation), stored
			? "only direct field stores on class instances are allowed in a parallel body" : "only direct field access on class instances is allowed in a parallel body");
	}
	return call_parallel_host_pin(*pin, receiver, sym, stored ? std::vector<script_value>{ *stored } : std::vector<script_value>{}, cls->get_engine(), true);
}
checked_result<script_value> worker_property_place(const parallel_method_pin_table& pins, const script_value& receiver, uint64_t getter_id, uint64_t sym, engine* eng) {
	JAISCRIPT_TRY_ASSIGN(const script_value held, call_worker_accessor(pins, receiver, getter_id, sym));
	const bool stored_whole = held.is_null() || held.is_int() || held.is_float() || held.is_bool() || held.is_char() || held.is_string() || held.is_utf8_string() || math::is_kind(held.raw_storage_index()) || is_resettable_handle(held);
	if (!stored_whole || !receiver.peek_object_holder()) { return ref_non_lvalue_error(); }   // a view of a captured object has no holder to keep
	script_value place = script_value::make_property_reference(receiver, sym, eng);
	place.get_reference_holder()->property->worker_pins = &pins;
	return place;
}
plain_field_note* region_field_note(const parallel_method_pin_table& region, const member_expr* step) {
	plain_field_note& note = region.field_notes[step];
	assert((!note.cls || step->member_id == UINT64_MAX || note.member == step->member_id) && "a note outlived the code that holds its step");
	return &note;
}
script_value* region_static(const parallel_method_pin_table& region, const class_definition* owner, uint64_t sym) {
	for (const auto& kept : region.statics) {
		if (kept.owner == owner && kept.name_id == sym) { return &kept.value; }
	}
	return nullptr;
}
checked_result<script_value> call_parallel_operator_pin(execution_backend& backend, const parallel_method_pin& pin, uint64_t name_id,
                                                        const script_value& self, std::vector<script_value> args, engine* eng) {
	if (const auto* dispatch = pin.method_value.is_function() ? pin.method_value.as_function().target<script_method_dispatch>() : nullptr) {
		auto resolved = dispatch->cls->resolve_method_overload_shared(dispatch->name_id, args.data(), args.size());
		if (!resolved) { return resolved.error_value(); }
		return backend.execute_method_from(*dispatch, *resolved.value(), self, args, 0);
	}
	return call_parallel_host_pin(pin, self, name_id, std::move(args), eng);
}
void release_deferred_in_order(const std::vector<std::vector<deferred_release>*>& lists) {
	std::vector<deferred_release> ordered;
	for (auto* list : lists) {
		for (auto& released : *list) { ordered.push_back(std::move(released)); }
		list->clear();
	}
	std::stable_sort(ordered.begin(), ordered.end(), [](const deferred_release& a, const deferred_release& b) { return a.element < b.element; });
	for (auto& released : ordered) {
		released.value = script_value(std::monostate{}, nullptr);
	}
}

#ifndef NDEBUG
bool region_runs(const engine* owner) noexcept { return owner && engine_access::parallel_region_active(*owner); }
#endif

region_links<class_instance> region_links_of(class_instance& made) noexcept { return { made.registry_prev_, made.registry_next_ }; }

void leave_region_births(class_instance& instance) noexcept {
	if (instance.registered_.load(std::memory_order_relaxed) || instance.is_worker_copy()) { return; }
	region_list<class_instance>::leave(instance, instance.get_engine());
}

void recover_pending_registrations(parallel_engine_state& state) {
	if (!state.pending_registration_retry || state.active_region) { return; }
	// Before the next region clears the workers' lists, or a class reload could omit pending copies from a migration snapshot
	std::vector<parallel_worker_slot*> slots;
	for (auto& worker : state.workers) { if (worker) { slots.push_back(worker.get()); } }
	drain_pending_instances(state, slots);
	state.pending_registration_retry = false;
}

// parallel_for and parallel_transform run the SAME region: containers[0] is the range (the
// transform's input), further containers are the zip's arrays (the transform's output is one),
// every chunk gets one cursor per array, and each worker enters script once to run its chunk
// loop. The plan carries the only differences: the prefix of every text, the environment
// captured reads resolve through, which arrays the body may write (the transform never writes
// its input, so borrowing it is legal and its typed primitive form is boxed once instead of
// demoted in place), the chunk partition (the transform's weight hint), and whether element
// methods are admitted (the in-place statement). parallel_transform therefore costs exactly what
// the equivalent zip statement costs plus the output array it hands back.
namespace {

// The out-of-range indices an index write's barrier interns for the serial loop's text (past them a worker raises the text without them)
constexpr size_t k_index_write_texts = 256;

// An entry's region flag, held while it admits and runs (a nested region is refused while it holds)
struct region_running_guard {
	parallel_engine_state& s;
	explicit region_running_guard(parallel_engine_state& a_state) : s(a_state) { s.region_running = true; }
	~region_running_guard() { s.region_running = false; }
};

// An entry's error doors: raise holds the text in the engine state the result views, usage raises an unsupported operation
// under the entry's prefix (none: the text names its entry)
template <class Result>
auto region_error_doors(parallel_engine_state& a_state, std::string_view a_prefix = {}) {
	auto raise = [&a_state](std::error_code code, std::string message) {
		a_state.error_text = std::move(message);
		return Result(code, std::string_view(a_state.error_text));
	};
	auto usage = [raise, a_prefix](std::string message) {
		return raise(make_error_code(runtime_error_code::unsupported_operation), a_prefix.empty() ? std::move(message) : std::string(a_prefix) + ": " + std::move(message));
	};
	return std::pair{raise, usage};
}

struct region_plan {
	const char* prefix = "parallel_for";
	std::string_view counted_variable;   // the counted form's variable: a method writing it through a reference is refused
	std::vector<script_value>* containers = nullptr;                 // [0] = the range, then the zip's arrays
	parallel_statement* statement = nullptr;                         // held by the entry
	const detail::name_standpoint* at = nullptr;                     // where the body stands: what its own names are found from
	bool inplace = false;                                            // parallel_for: the range is written, element methods admitted
	const std::vector<parameter>* loop_variables = nullptr;          // in place: one a container
	const parallel_for_stmt* loop = nullptr;                         // the statement whose variables they are
	bool range_copied = false;                                       // a worker copies each range element whole (a by-value binding that keeps its copy)
	std::vector<size_t> bounds;                                      // empty: the flat partition
	const parallel_admission* extra_seed_adm = nullptr;              // weight fn types (transform)
	bool zip_arrays_fresh = false;                                   // the zip's arrays were allocated by the caller this call (the transform's output): exclusive by construction
	bool judge_trials = false;                                       // the region starts over: what refused it may be a trial's, each judged by what it captures now
	std::vector<const class_definition*> captured_reach;             // of the record that made room for the next one (region_run::rebuild)
	const parallel_counted_sequence* counted = nullptr;              // the counted form: the range is this sequence, containers[0] its cursor's anchor
	uint64_t sliced_input = UINT64_MAX;                              // a captured array each element of which one worker alone reads (the reduce's input)
#ifdef JAISCRIPT_VM_PROFILE
	parallel_engine_state::region_phase_prof* prof = nullptr;
#endif
};

	// A statement's method admission over one class shape: the key it was admitted under and the builder holding what it pinned
	struct method_admission_record {
		uint64_t serial = 0;   // names this record to the bindings that keep its pins
		std::vector<const class_definition*> element_classes;
		std::vector<type_info*> written_types;
		uint64_t registry_key = 0, definition_epoch = 0;
		bool ok = true;
		std::error_code code;
		std::string message;
		std::unique_ptr<admission_builder> builder;
	};
	struct method_admission_cache {
		static constexpr size_t k_records = 16;   // the class shapes one statement runs over in turn; the oldest leaves first
		std::vector<std::unique_ptr<method_admission_record>> records;
		void drop(const method_admission_record* gone) { std::erase_if(records, [gone](const auto& held) { return held.get() == gone; }); }
		method_admission_record* find(const std::vector<const class_definition*>& classes, const std::vector<type_info*>& written, uint64_t registry_key, uint64_t definition_epoch) {
			for (auto& r : records) {
				if (r->registry_key == registry_key && r->definition_epoch == definition_epoch && r->element_classes == classes && r->written_types == written) { return r.get(); }
			}
			return nullptr;
		}
		method_admission_record& make(const std::vector<const class_definition*>& classes, const std::vector<type_info*>& written, uint64_t registry_key, uint64_t definition_epoch, engine& eng) {
			auto r = std::make_unique<method_admission_record>();
			r->element_classes = classes;
			r->written_types = written;
			r->registry_key = registry_key;
			r->definition_epoch = definition_epoch;
			r->builder = std::make_unique<admission_builder>(eng);
			r->builder->adm.class_epoch = engine_access::class_definition_epoch(eng);   // what a class_typed walk of its methods stands on
			r->builder->adm.class_layout = *engine_access::layout_generation(eng);
			r->serial = ++engine_access::parallel_state(eng).records_built;
			std::erase_if(records, [&](const auto& held) { return held->registry_key != registry_key || held->definition_epoch != definition_epoch; });   // never found again
			if (records.size() >= k_records) { records.erase(records.begin()); }
			records.push_back(std::move(r));
			return *records.back();
		}
	};

	// The accessors, and the operators of every class the region's objects can belong to: a script operator's walk is a trial,
	// rolled back whole when it refuses (the operator stays unpinned). So is each method the bodies call that such a class
	// defines, where the call's receiver may be of it: an instance a chunk holds of it (what an element holds, a by-value element, a
	// copy) is the chunk's as a parallel_for's element is, a captured one is judged by check_captured_calls and a shared one takes no
	// script method (parallel_borrow_call). A by-value element a region reads in place meets none of them: the body's walk keeps its
	// copy wherever a method could. And so is a conversion only a receiver or a target the walk cannot tell asks for.
	// judge: what keeps the region from running with what a trial captures (region_run::refused_captures), asked once something has
	void admit_region_extras(admission_builder& method_adm, const parallel_admission& body, const std::vector<const class_definition*>& element_classes,
	                         const std::vector<const class_definition*>& object_classes, bool element_methods, const std::vector<type_info_ptr>& written_types, bool program_destructors,
	                         const std::function<std::string(const admission_builder&)>& judge) {
		std::vector<std::shared_ptr<admission_builder>> left_out;
		const auto passes = [&](admission_builder& trial, bool sure = false) {
			if (!trial.admit_region_classes(element_classes, element_methods, written_types, program_destructors)) { return false; }
			trial.tried_code = true;
			if (!judge || sure) { return true; }
			auto settled = std::make_shared<admission_builder>(trial);
			settled->finish_const_ref_touches();
			trial.adm.message = judge(*settled);
			if (trial.adm.message.empty()) { return true; }
			left_out.push_back(std::move(settled));
			return false;
		};
		method_adm.admit_host_accessors(body.element_reached_members);
		method_adm.admit_host_accessors(method_adm.adm.element_reached_members);
		const bool host_calls = !body.host_functions.empty() || !method_adm.adm.host_functions.empty() || !method_adm.host_pins.empty() ||
		                        !body.static_calls.empty() || !method_adm.adm.static_calls.empty();
		const std::vector<uint64_t> names = method_adm.operator_names();
		// the operators the statement runs without a trial, on objects of its elements' classes and of those it constructs, as it calls
		// their methods: what one captures refuses the statement
		std::vector<std::pair<const class_definition*, uint64_t>> sure;
		std::vector<const class_definition*> own_classes = element_classes;
		for (const auto& made : method_adm.constructed_classes) { own_classes.push_back(made.cls.get()); }
		for (const auto& use : method_adm.adm.operator_uses) {
			for (const class_definition* cls : method_adm.surely_receiving(use, own_classes, element_methods ? element_classes : std::vector<const class_definition*>{})) { sure.emplace_back(cls, use.name_id); }
		}
		std::unordered_set<const class_definition*> tried;   // the classes whose operators have been
		std::vector<const class_definition*> copy_tried;
		std::vector<std::pair<const class_definition*, uint64_t>> methods_tried;
		// a fixed point: an operator body can construct objects of more classes, whose operators are candidates in turn
		for (bool grew = true; grew;) {
			grew = false;
			for (const class_definition* cls : method_adm.operator_classes(object_classes, host_calls)) {
				for (size_t call = 0; cls->is_script_class() && call < method_adm.adm.element_method_calls.size(); ++call) {
					const uint64_t id = method_adm.adm.element_method_calls[call].name_id;
					if ((!method_adm.adm.element_method_calls[call].base && !script_method_in_chain(cls, id)) || std::find(methods_tried.begin(), methods_tried.end(), std::make_pair(cls, id)) != methods_tried.end() ||
					    !method_adm.may_receive(method_adm.adm.element_method_calls[call], cls)) { continue; }
					methods_tried.emplace_back(cls, id);
					if (std::any_of(method_adm.admitted_methods.begin(), method_adm.admitted_methods.end(), [&](const auto& m) { return m.cls == cls && m.name_id == id; })) { continue; }
					// the method, the sibling calls, constructions and destructors it reaches: all admitted, or none
					admission_builder trial(method_adm);
					trial.held_methods.emplace_back(cls, id);
					if (passes(trial)) {
						method_adm = std::move(trial);
						grew = true;
					} else {
						method_adm.method_refusals.push_back({ cls, id, "method '" + std::string(member_display_name(method_adm.adm.element_method_calls[call].name)) +
						                                                 "' was not admitted in this parallel body (" + trial.violation() + ")" });
					}
				}
				// a copy of an instance on a chunk runs its copy constructor: a trial as an operator's walk is (refused: parallel_copy_not_admitted)
				if (const class_definition* level = cls->copy_constructor_level(); level && std::find(copy_tried.begin(), copy_tried.end(), level) == copy_tried.end()) {
					copy_tried.push_back(level);
					admission_builder trial(method_adm);
					if (trial.admit_copy_constructor(level) && passes(trial)) {
						method_adm = std::move(trial);
						grew = true;
					}
				}
				if (!tried.insert(cls).second) { continue; }
				for (const uint64_t id : names) {
					const script_value* bound = cls->method_ptr(id);
					if (!bound || !bound->is_function()) { continue; }
					if (const std::string_view name = method_adm.sym->get_string(id); cls->chain_hides_operator() && const_symbol_name(name)) { (void)method_adm.sym->intern(const_method_display(name)); }   // what a worker's refused use shows
					if (const auto* dispatch = bound->as_function().target<script_method_dispatch>()) {
						if (!dispatch->cls) { continue; }
						// the operator's overloads, the constructions and methods they reach: all admitted, or none
						admission_builder trial(method_adm);
						if (!trial.admit_script_operator(dispatch->cls.get(), id) || !passes(trial, std::find(sure.begin(), sure.end(), std::make_pair(cls, id)) != sure.end())) {
							method_adm.operator_refusals.push_back({ cls, id, trial.violation() });
							continue;
						}
						method_adm = std::move(trial);
						method_adm.operator_pins.push_back({ cls, id, dispatch->cls.get(), true });
						grew = true;
					} else {
						method_adm.operator_pins.push_back({ cls, id, admission_builder::host_method_owner(cls, id), false });
					}
				}
			}
			for (size_t i = 0; i < method_adm.adm.constructions.size(); ++i) {
				if (!method_adm.adm.constructions[i].possible) { continue; }
				method_adm.adm.constructions[i].possible = false;
				admission_builder trial(method_adm);
				if (passes(trial)) {
					method_adm = std::move(trial);
					grew = true;
				} else {
					method_adm.refused_conversions.push_back(method_adm.adm.constructions[i].name_id);
					method_adm.adm.constructions.erase(method_adm.adm.constructions.begin() + i--);
				}
			}
		}
		method_adm.admit_host_accessors(method_adm.adm.element_reached_members);   // and those the bodies admitted since name
		method_adm.object_classes = method_adm.operator_classes(object_classes, host_calls);
		method_adm.left_out = std::move(left_out);
	}

// One owner for activation, the thread table, join obligations and borrowed storage.
// A failed setup discards the statement's partial bindings; a completed setup keeps their caches.
constexpr uint64_t k_ticket_running = 1, k_ticket_done = 2, k_ticket_revoked = 3;   // a worker ticket's low bits; pending is the bare token

// A pool worker's task in a region: it runs its chunk only if it starts before the join revoked it, and reads nothing else of the region
void run_ticketed_chunk(std::atomic<uint64_t>& ticket, uint64_t token, std::atomic<bool>& joiner_waiting, parallel_worker_slot& ctx, engine& eng) {
	uint64_t expected = token;
	if (!ticket.compare_exchange_strong(expected, token | k_ticket_running, std::memory_order_acquire, std::memory_order_relaxed)) { return; }
	struct finish {
		std::atomic<uint64_t>& ticket;
		uint64_t done;
		std::atomic<bool>& joiner_waiting;
		~finish() {
			ticket.store(done, std::memory_order_seq_cst);
			if (joiner_waiting.load(std::memory_order_seq_cst)) { ticket.notify_one(); }
		}
	} finished{ ticket, token | k_ticket_done, joiner_waiting };
	run_worker_chunk(ctx, eng);
}

struct region_guard_t {
	engine& eng;
	parallel_engine_state& state;
	parallel_statement& statement;
	size_t count;
	parallel_region_table table;
	parallel_region_table* previous_region;
	bool previous_frozen;
	jai::thread_pool* pending_pool = nullptr;
	size_t tickets_out = 0;   // the pool workers this region submitted to (state.worker_tickets[0, tickets_out))
	uint64_t token = 0;
	int64_t join_spin_ns = 0;
	bool shared_blocks = false;   // the calling thread claims whatever no worker took: a worker that never started can be revoked
	bool active = false;
	bool prepared = false;

	region_guard_t(engine& e, parallel_engine_state& s, parallel_statement& a_statement, size_t n)
		: eng(e), state(s), statement(a_statement), count(n),
		  previous_region(s.active_region), previous_frozen(engine_access::get_symbolizer(e)->frozen()) {}
	region_guard_t(const region_guard_t&) = delete;
	region_guard_t& operator=(const region_guard_t&) = delete;

	void activate() noexcept {
		// Accepted work can create live copies even if a later submit throws.
		// Only a complete post-join drain clears this obligation.
		state.pending_registration_retry = true;
		engine_access::get_symbolizer(eng)->set_frozen(true);
		state.active_region = &table;
		engine_access::note_parallel_region(eng, true);
		active = true;
	}
	// complete: the region ends normally, so a worker holding a static share of it runs it however late it starts; otherwise (an
	// exceptional exit, or shared blocks) a worker that never started is revoked
	void join(bool complete = false) {
		if (pending_pool) {
			pending_pool->wait_idle();
			pending_pool = nullptr;
		}
		const bool revoke = !complete || shared_blocks;
		const uint64_t done = token | k_ticket_done;
		for (size_t k = 0; k < tickets_out; ++k) {
			std::atomic<uint64_t>& ticket = state.worker_tickets[k];
			uint64_t expected = token;
			if (revoke && ticket.compare_exchange_strong(expected, token | k_ticket_revoked, std::memory_order_acq_rel)) { continue; }
			if (ticket.load(std::memory_order_acquire) == done) { continue; }
			if (join_spin_ns > 0) {
				const auto t0 = std::chrono::steady_clock::now();
				uint32_t spins = 0;
				for (size_t checks = 1; ticket.load(std::memory_order_acquire) != done; ++checks) {
					if (checks % 64 == 0 && std::chrono::steady_clock::now() - t0 > std::chrono::nanoseconds(join_spin_ns)) { break; }
					detail::thread_pool_access::spin_pause(spins);
				}
			}
			state.joiner_waiting.store(true, std::memory_order_seq_cst);
			for (uint64_t v = ticket.load(std::memory_order_seq_cst); v != done; v = ticket.load(std::memory_order_seq_cst)) { ticket.wait(v, std::memory_order_acquire); }
			state.joiner_waiting.store(false, std::memory_order_relaxed);
		}
		tickets_out = 0;
	}
	void restore() noexcept {
		if (active) {
			for (size_t k = 0; k < count; ++k) {
				parallel_worker_slot* const slot = state.workers[k].get();
				if (!slot) { continue; }
				for (script_map* const map : slot->keyed_maps) { map->return_worker_keys(); }
				slot->keyed_maps.clear();
				slot->key_copies.clear();
			}
			state.active_region = previous_region;
			engine_access::note_parallel_region(eng, previous_region != nullptr);
			engine_access::get_symbolizer(eng)->set_frozen(previous_frozen);
			active = false;
		}
	}
	~region_guard_t() {
		join();                 // accepted work must finish before table/cursor destruction
		restore();
		let_go();
	}
	// The cursors, the values the captured names were bound to and, last, the program's elements: the workers hold none of them
	void let_go() {
		for (size_t k = 0; k < count; ++k) {
			parallel_worker_slot* const slot = state.workers[k].get();
			if (!slot) { continue; }
			slot->cursors.clear();
			slot->call_args.clear();
			slot->backend->set_parallel_method_pins(nullptr);
			std::unique_ptr<parallel_statement_binding>& bound = statement.bindings[k];
			if (!prepared) { bound.reset(); }   // includes an environment whose publication only partly succeeded
			if (bound) {
				for (uint64_t id : bound->capture_name_ids) {
					for (environment* const scope : { bound->root_env.get(), bound->method_env.get() }) {
						if (script_value* value = scope->get_own_value_ptr(id)) { *value = script_value(std::monostate{}, &eng); }   // existing storage, no allocation
					}
				}
				bound->capture_name_ids.clear();
				if (bound->chunk_payload.this_obj()) { bound->chunk_payload.more().this_obj.reset(); }
				for (auto& pinned : bound->method_pins.statics) {
					if (pinned.captured) { pinned.value = script_value(std::monostate{}, &eng); }
				}
			}
			const size_t dropped_by_lane = std::exchange(slot->view.objects_copied, 0);
			slot->return_own_nodes();
			state.last_objects_left += slot->view.objects_copied;
			state.last_objects_copied += dropped_by_lane + std::exchange(slot->view.objects_copied, 0);
		}
	}
};

#ifdef JAISCRIPT_VM_PROFILE
// One phase's cycles, added to the region profile when the phase ends
struct region_phase_timer {
	uint64_t* cycles;
	uint64_t start = __rdtsc();
	~region_phase_timer() { if (cycles) { *cycles += __rdtsc() - start; } }
};
#define JAI_REGION_PHASE(phase) region_phase_timer phase_timer{ plan.prof ? &plan.prof->phase_cyc[static_cast<size_t>(parallel_engine_state::region_phase::phase)] : nullptr }
#else
#define JAI_REGION_PHASE(phase)
#endif

// A region's working vectors, kept by the engine between regions so a statement that runs every frame allocates none of them
// (regions never nest, so one set serves every region of an engine)
struct region_scratch {
	std::vector<resolved_capture> captures;
	std::vector<type_info*> value_types;
	std::vector<std::pair<const void*, size_t>> handle_objects;
	std::vector<size_t> handle_table;
	std::vector<size_t> bounds, chunk_begin, chunk_count;
	std::vector<uint32_t> owner;
	std::vector<parallel_worker_slot*> contexts;
};

// One region, phase by phase: each phase reads what the earlier ones settled, and a refusal returns its text
struct region_run {
	engine& eng;
	region_plan& plan;
	parallel_engine_state& state;
	parallel_statement& statement;
	std::vector<script_value>& containers;
	const parallel_admission* adm;
	const script_value& array_value;
	const script_array* source_node;

	std::vector<resolved_capture> captures;
	captured_arrays arrays;
	std::vector<shared_part> shared_keys;   // the keys the walked elements' maps share, by element
	bool body_apart = false;   // the body names a variable of its own that the code it calls names another by: the two resolve apart

	script_value boxed_range;
	script_array* node = nullptr;
	size_t n = 0;
	std::vector<type_info*> value_types;
	std::vector<std::pair<const void*, size_t>> handle_objects;   // (object, element) of every handle element, range and zips; then of a sliced input
	std::vector<size_t> handle_table;                             // repeated_handle_object's
	size_t walked_handles = 0;                                    // of handle_objects: not those a store out[i] = p replaces
	element_proof proof;
	std::vector<script_array*> zip_nodes;
	std::vector<type_info*> zip_tags;

	std::vector<const class_definition*> captured_classes;
	std::optional<detail::receiver_write_analysis> captured_writes;   // writes_captured_object's, for judged_capture
	const resolved_capture* judged_capture = nullptr;
	bool captured_callees_declared = true;   // no callee the judgment met is a variable's function
	bool judging = false;
	std::vector<const class_definition*> held_classes;   // the classes of instances held below the elements' top level
	method_admission_record* record = nullptr;
	bool again = false;   // nothing ran yet, and the region is to start over (admit_methods)

	size_t worker_count = 1;
	std::chrono::nanoseconds budget{};
	std::vector<size_t> bounds;
	std::vector<size_t> chunk_begin, chunk_count;
	parallel_block_schedule schedule;
	std::vector<parallel_worker_slot*> contexts;
	type_info_ptr element_type;
	const parallel_worker_error* winner = nullptr;
	std::string uncopied;                          // why the join could not copy a shared object an element holds by value
	region_scratch* kept = nullptr;
	std::optional<region_guard_t> guard;   // last: it joins and restores before anything above it dies

	region_run(engine& a_engine, region_plan& a_plan) :
		eng(a_engine),
		plan(a_plan),
		state(engine_access::parallel_state(a_engine)),
		statement(*a_plan.statement),
		containers(*a_plan.containers),
		adm(&a_plan.statement->adm),
		array_value(containers.front().is_reference() ? containers.front().deref() : containers.front()),
		source_node(array_value.unchecked_array_node()),
		boxed_range(std::monostate{}, &a_engine) {
		if (!state.region_scratch) { state.region_scratch = std::make_shared<region_scratch>(); }
		kept = static_cast<region_scratch*>(state.region_scratch.get());
		captures.swap(kept->captures);
		value_types.swap(kept->value_types);
		handle_objects.swap(kept->handle_objects);
		handle_table.swap(kept->handle_table);
		bounds.swap(kept->bounds);
		chunk_begin.swap(kept->chunk_begin);
		chunk_count.swap(kept->chunk_count);
		schedule.owner.swap(kept->owner);
		contexts.swap(kept->contexts);
	}
	region_run(const region_run&) = delete;
	region_run& operator=(const region_run&) = delete;
	~region_run() {
		guard.reset();   // joins and restores before the captures it anchors go, as its place among the members has it do
		const auto keep = [](auto& mine, auto& storage) {
			mine.clear();
			mine.swap(storage);
		};
		keep(captures, kept->captures);
		keep(value_types, kept->value_types);
		keep(handle_objects, kept->handle_objects);
		keep(handle_table, kept->handle_table);
		keep(bounds, kept->bounds);
		keep(chunk_begin, kept->chunk_begin);
		keep(chunk_count, kept->chunk_count);
		keep(schedule.owner, kept->owner);
		keep(contexts, kept->contexts);
	}

	checked_result<void> raise(std::error_code code, std::string message) {
		state.error_text = std::move(message);
		return checked_result<void>(code, std::string_view(state.error_text));
	}
	checked_result<void> usage(std::string message) {
		return raise(make_error_code(runtime_error_code::unsupported_operation), std::string(plan.prefix) + ": " + std::move(message));
	}
	admission_builder& method_adm() { return *record->builder; }

	checked_result<void> run() {
		recover_pending_registrations(state);
		if (++state.region_serial == k_shared_view) { state.region_serial = 1; }   // what this region's elements and chunks own carries it
#ifdef JAISCRIPT_VM_PROFILE
		if (plan.prof) { ++plan.prof->regions; }
#endif
		if (auto resolved = resolve_captures(); !resolved) { return resolved; }
		if (auto proven = prove_range_and_zip(); !proven) { return proven; }
		if (auto disjoint = prove_index_writes(); !disjoint) { return disjoint; }
		if (n == 0) { return {}; }
		if (auto admitted = admit_methods(); !admitted || again) { return admitted; }
		partition();
		settle_chunk_loop();
		if (auto provisioned = provision_slots(); !provisioned) { return provisioned; }
		prewarm();
		fan_out_and_join();
		return drain();
	}

	// CAPTURED READS resolve through the statement's environment chain (its walk reaches the
	// global env; slot-resident function locals are not env-visible and correctly error as
	// undefined) or, for the builtin, the global env.
	const void* static_field_owner(const parallel_admission::capture_entry& entry) {
		class_definition* owner = nullptr;
		(void)static_field_cell(eng, entry.static_class_id, entry.static_member_id, &owner);
		return owner;
	}
	const script_value* program_cell(uint64_t name_id) const { return engine_access::get_global_environment(eng)->get_value_ptr(name_id); }
	std::string_view symbol_text(uint64_t id) const { return engine_access::get_symbolizer(eng)->get_string(id); }
	checked_result<void> one_variable(std::string_view name) {
		return usage("the code the body calls reads two variables named '" + std::string(name) + "' (a worker holds one variable of a name: rename one)");
	}
	checked_result<void> nearer_and_program(std::string_view name) {
		return usage("'::" + std::string(name) + "' names the program's '" + std::string(name) + "' and the body also reads a nearer '" + std::string(name) +
		             "' (a worker holds one variable of a name: rename one)");
	}
	checked_result<void> function_captured(std::string_view name) {
		return usage("captured name '" + std::string(name) + "' is a function value (only direct calls to statically-known functions are allowed in a parallel body)");
	}
	// The variable a captured name is, or a C++ property's value (which has no cell)
	struct found_name {
		const script_value* cell = nullptr;
		std::optional<script_value> value;
		captured_owner owner;   // a field a method reads by its bare name: its object
	};
	checked_result<found_name> find_from(const detail::name_standpoint& at, const parallel_admission::capture_entry& entry) {
		if (entry.name_id == engine_access::get_symbolizer(eng)->get_this_id()) { return found_name{ at.members.this_storage, std::nullopt }; }
		const detail::capture_source found = at.find(entry.name_id);
		switch (found.what) {
		case detail::capture_source::kind::denied: return *found.access_error;
		case detail::capture_source::kind::shadow: return function_captured(entry.name).error_value();
		case detail::capture_source::kind::cpp_property: {
			JAISCRIPT_TRY_ASSIGN(script_value read, detail::read_bare_cpp_property(*at.members.this_storage, found.property.instance, found.property.getter_id, entry.name_id, nullptr, found.property.getter));
			return found_name{ nullptr, std::move(read) };
		}
		case detail::capture_source::kind::member:
			if (!found.class_static && instance_class(at.members.this_storage->deref())) {
				return found_name{ found.cell, std::nullopt, owned_by(at.members.this_storage->deref().unchecked_object_handle()->unchecked_instance()) };
			}
			[[fallthrough]];
		default: return found_name{ found.cell, std::nullopt };
		}
	}
	checked_result<found_name> find_captured(const parallel_admission::capture_entry& entry) {
		found_name result;
		if (entry.static_class_id) {
			result.cell = static_field_cell(eng, entry.static_class_id, entry.static_member_id);
		} else if (entry.in_body) {
			if (entry.unqualified_use) { JAISCRIPT_TRY_ASSIGN(result, find_from(*plan.at, entry)); }
			if (entry.qualified_use) {
				const script_value* const program = program_cell(entry.name_id);
				if (entry.unqualified_use && (result.cell || result.value) && result.cell != program) {
					return nearer_and_program(entry.name).error_value();
				}
				result = found_name{ program, std::nullopt };
			}
		} else {
			for (size_t i = 0; i < entry.scopes.size(); ++i) {
				found_name there{ entry.scopes[i] ? nullptr : program_cell(entry.name_id), std::nullopt };
				if (entry.scopes[i]) { JAISCRIPT_TRY_ASSIGN(there, find_from(detail::closure_standpoint(entry.scopes[i]), entry)); }
				if (i > 0 && (there.value || there.cell != result.cell)) { return one_variable(entry.name).error_value(); }
				result = std::move(there);
			}
		}
		if (!result.cell && (!result.value || adm->index_written(entry.name_id))) { return usage("captured name '" + std::string(entry.name) + "' is not defined at the region barrier").error_value(); }
		return result;
	}
	checked_result<void> classify_and_add(const parallel_admission::capture_entry& entry, const found_name& found, const capture_use& use) {
		resolved_capture cap(use);
		cap.entry = &entry;
		cap.cell = found.cell;
		cap.owner = found.owner.identity || !found.cell ? found.owner : owner_of(*found.cell);
		cap.source = found.cell ? found.cell->deref() : found.value->deref();
		// an index-written array: each worker writes its elements' slots where they are
		const size_t kind_index = cap.in_body && adm->index_written(entry.name_id) ? size_t(-1) : cap.source->raw_storage_index();
		if (kind_index == size_t(-1)) {
			if (cap.source->raw_storage_index() != script_value::TYPEID_ARRAY) {
				return usage("captured name '" + std::string(entry.name) + "' is written at an index but is not an array");
			}
			cap.kind = parallel_capture_kind::written;
			cap.slots_hold_objects = holds_objects(*cap.source);
		}
		switch (kind_index) {
		case size_t(-1):
			break;
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
			cap.kind = parallel_capture_kind::scalar;
			break;
		case script_value::TYPEID_PROFILE_SECTION:
			// a worker sees the inert section (no count to share): a section acts only on the thread that opened it
			cap.source = engine_access::profile_inert_section(eng);
			cap.kind = parallel_capture_kind::scalar;
			break;
		case script_value::TYPEID_CPP_BOUND: {
			const size_t sem = cap.source->bound_semantic_index();
			if (sem == script_value::TYPEID_NULL && !cap.source->is_null()) {
				return usage("captured name '" + std::string(entry.name) + "' is not value-semantic (bound host object)");
			}
			cap.source = cap.source->clone();
			cap.kind = sem == script_value::TYPEID_STRING
				? parallel_capture_kind::string : parallel_capture_kind::scalar;
			break;
		}
		case script_value::TYPEID_STRING:
		case script_value::TYPEID_UTF8_STRING:
		case script_value::TYPEID_VEC2:
		case script_value::TYPEID_IVEC2:
		case script_value::TYPEID_VEC3:
		case script_value::TYPEID_IVEC3:
		case script_value::TYPEID_VEC4:
		case script_value::TYPEID_COLOR:
			cap.kind = parallel_capture_kind::string;
			break;
		case script_value::TYPEID_ARRAY:
		case script_value::TYPEID_MAP: {
			if (cap.in_body && entry.name_id == plan.sliced_input && kind_index == script_value::TYPEID_ARRAY) {
				cap.kind = parallel_capture_kind::in_place;
				cap.sliced = true;
				break;
			}
			const bool borrowable = use.borrow_eligible && (statically_all_primitive(*cap.source) || parallel_content_all_primitive(*cap.source));
			cap.kind = borrowable ? parallel_capture_kind::borrow : parallel_capture_kind::snapshot;
			if (!borrowable) {
				// a container of value-class objects: each worker reads a detached copy, as of a captured object
				captured_object_shape shape{ arrays };
				if (const char* refusal = captured_container_refusal(*cap.source, shape)) {
					return usage("captured name '" + std::string(entry.name) + "' is not value-semantic (" + refusal + ")");
				}
				if (!shape.classes.empty() || shape.withheld) {
					cap.kind = parallel_capture_kind::object;
					cap.classes = std::move(shape.classes);
					cap.contained_classes = std::move(shape.contained_classes);
				}
			}
			break;
		}
		case script_value::TYPEID_FUNCTION:
			return function_captured(entry.name);
		case script_value::TYPEID_OBJECT: {
			if (stdlib::random_detail::is_random(*cap.source)) {
				cap.kind = parallel_capture_kind::stream;
				break;
			}
			if (!cap.source->unchecked_object_handle()) {   // a null handle copies no count
				cap.kind = parallel_capture_kind::scalar;
				break;
			}
			captured_object_shape shape{ arrays };
			if (const char* refusal = captured_object_refusal(*cap.source, shape, true)) {
				return usage("captured name '" + std::string(entry.name) + "' is not value-semantic (" + refusal + ")");
			}
			if (cap.source->is_shared_ptr_type() && use.bare_use) {
				return usage("captured handle '" + std::string(entry.name) + "' is read through its members and methods only (a worker reads its own view of the object) at " +
				             std::to_string(use.bare_use->location.line) + ":" + std::to_string(use.bare_use->location.column));
			}
			cap.kind = parallel_capture_kind::object;
			cap.host = shape.host;
			cap.classes = std::move(shape.classes);
			cap.contained_classes = std::move(shape.contained_classes);
			cap.object = element_object_key(*cap.source->unchecked_object_handle()->unchecked_instance());
			break;
		}
		default:
			return usage("captured name '" + std::string(entry.name) + "' is not value-semantic (object/shared_ptr/weak_ptr)");
		}
		if (use.member_use && cap.kind != parallel_capture_kind::object && cap.kind != parallel_capture_kind::stream && !cap.slots_hold_objects && !holds_math(*cap.source) &&
		    !holds_nothing(*cap.source, eng) && cap.source->raw_storage_index() != script_value::TYPEID_PROFILE_SECTION) {
			return usage("member access reaches captured state '" + std::string(entry.name) + "' (captured reads are read-only, and only a captured object has members) at " +
			             std::to_string(use.member_use->location.line) + ":" + std::to_string(use.member_use->location.column));
		}
		state.faults.checkpoint("region.capture_metadata", captures.size());
		bool listed = false;
		for (const auto& seen : state.last_captures) { if (seen.first == entry.name_id) { listed = true; break; } }
		if (!listed) { state.last_captures.emplace_back(entry.name_id, cap.kind); }
		state.faults.checkpoint("region.capture_collect", captures.size());
		captures.push_back(std::move(cap));
		return {};
	}
	const parallel_admission::index_write& index_write_of(uint64_t name_id) const {
		return *std::find_if(adm->index_writes.begin(), adm->index_writes.end(), [name_id](const auto& w) { return w.name_id == name_id; });
	}
	std::string_view loop_variable_name(size_t position) const { return (*plan.loop_variables)[position].name; }
	// The array whose elements loop variable j takes: a reduction's x those of its input, though the region walks the chunk ids
	const script_value& walked_array(size_t j) const {
		for (const auto& cap : captures) { if (cap.sliced && j == 1) { return *cap.source; } }
		return containers[j].is_reference() ? containers[j].deref() : containers[j];
	}

	// An array the region's lanes write, or walk and only read. A lane's own element is all of a written one a body may touch
	struct lane_array {
		const script_value* source = nullptr;
		const resolved_capture* capture = nullptr;   // written as out[i]; null: walked
		size_t lane = 0;                             // the loop variable that walks it, or indexes it
		bool written = true;                         // false: the loop variable that walks it writes no element (a value, or a const T&)
	};
	std::vector<lane_array> lane_arrays() const {
		std::vector<lane_array> result;
		for (size_t j = plan.counted ? 1 : 0; j < containers.size(); ++j) {
			const parameter* const variable = plan.loop_variables ? &(*plan.loop_variables)[j] : nullptr;   // null: a transform's, whose element is a value and whose output nothing names
			if (walked_array(j).is_array()) { result.push_back({ &walked_array(j), nullptr, j, variable && variable->is_reference && (!variable->is_const || variable->declared_var()) }); }
		}
		for (const auto& cap : captures) {
			if (cap.kind == parallel_capture_kind::written) { result.push_back({ &*cap.source, &cap, cap.entry->own_slot }); }
		}
		return result;
	}
#ifndef NDEBUG
	// What the lanes only read, by its content: each worker's own view of every captured value, and the arrays the loop walks and does not write; of an array they
	// write, its size. Unequal at the fork and at the join, a write got past the admission
	std::vector<uint64_t> read_at_fork;
	std::vector<uint64_t> read_contents(uint32_t region = 0) const {
		std::vector<uint64_t> result;
		std::vector<const void*> walked;
		for (size_t j = 0; j < containers.size(); ++j) {   // a transform's and a reduction's too, which have no loop variable
			if (const void* const elements = walked_array(j).is_array() ? elements_of(*walked_array(j).unchecked_array_node()) : nullptr) { walked.push_back(elements); }
		}
		for (const resolved_capture& cap : captures) {
			if (cap.kind == parallel_capture_kind::stream || cap.slots_of != UINT64_MAX) { continue; }
			const bool elements_written = cap.kind == parallel_capture_kind::written || cap.sliced;
			for (size_t k = 0; k < contexts.size(); ++k) {
				const parallel_statement_binding& bound = *statement.bindings[k];
				const script_value* value = nullptr;
				if (cap.entry->static_class_id) {
					for (const auto& pinned : bound.method_pins.statics) {
						if (pinned.class_name_id == cap.entry->static_class_id && pinned.name_id == cap.entry->static_member_id) { value = &pinned.value; }
					}
				} else {
					value = (cap.root_scope ? bound.root_env : bound.method_env)->get_own_value_ptr(cap.entry->name_id);
				}
				if (value) { result.push_back(elements_written ? value->deref().unchecked_array_node()->size() : content_digest(*value, arrays, k == 0, region, &walked)); }
				if (cap.kind == parallel_capture_kind::borrow || cap.kind == parallel_capture_kind::in_place) { break; }   // the one array, whichever worker reads it
			}
		}
		for (size_t j = 0; region && j < containers.size(); ++j) {
			if (walked_array(j).is_array() && elements_of(*walked_array(j).unchecked_array_node())) { content_digest(walked_array(j), arrays, true, k_elements_own); }
		}
		for (const lane_array& lanes : lane_arrays()) {   // but the one the region fills: a transform's output, a reduction's accumulators (step takes its own by value)
			const bool filled = plan.sliced_input != UINT64_MAX ? lanes.lane == 0 : !plan.loop_variables && lanes.lane == 1;
			if (!lanes.written && !filled) { result.push_back(content_digest(*lanes.source, arrays)); }
		}
		return result;
	}
#endif
	std::string touched_elsewhere(const lane_array& lanes, const resolved_capture& cap) const {
		const bool writes = cap.kind == parallel_capture_kind::written;
		const ast_node* const touched = writes ? written_name(index_write_of(cap.entry->name_id)) : cap.entry->touched;
		if (lanes.capture) { return slot_touched_elsewhere(index_write_of(lanes.capture->entry->name_id), loop_variable_name(lanes.lane), cap.entry->name, touched, writes); }
		const std::string variable = "' is walked by '" + std::string(loop_variable_name(lanes.lane));
		return "array '" + std::string(cap.entry->name) + variable + (writes ? "' and written at " : "', which may write it, and read at ") + place_text(touched) +
		       (writes ? " (a body writes an array it walks through its loop variable alone)" : " (a body reads only its own element of an array it writes: walk it by const T& where it writes none)");
	}
	// The first element of the array, of those a lane writes, that `refused` names a text for
	template <typename Refused>
	std::string written_element_refused(const lane_array& lanes, const Refused& refused) const {
		if (lanes.capture && !walked_array(lanes.lane).is_array()) { return {}; }   // prove_range_and_zip refuses it
		const script_array& array = *lanes.source->unchecked_array_node();
		const script_array* const indexes = lanes.capture ? walked_array(lanes.lane).unchecked_array_node() : nullptr;
		const bool counted = lanes.capture && plan.counted && lanes.lane == 0;
		std::string result;
		for (size_t p = 0, count = counted ? plan.counted->n : indexes ? indexes->size() : array.size(); p < count && result.empty(); ++p) {
			size_t element = p;
			if (counted) {
				element = static_cast<size_t>(plan.counted->at(p));
			} else if (indexes) {
				const script_value index = indexes->get(p, &eng).deref();
				element = index.is_int() ? static_cast<size_t>(index.unchecked_as_int()) : SIZE_MAX;
			}
			if (element < array.size()) { result = refused(element); }
		}
		return result;
	}
	// Whether an array may stand in another value: a walked one whose range is more than the name of a variable of its own, a written one its name refers into
	bool may_be_a_part(const lane_array& lanes) const {
		if (lanes.capture) { return lanes.capture->owner.identity != nullptr; }
		if (!plan.loop) { return false; }   // a reduce's own arrays
		const expression* const range = (lanes.lane == 0 ? plan.loop->container : plan.loop->extra_containers[lanes.lane - 1]).get();
		if (range->get_type() != node_type::identifier_expr) { return true; }
		const detail::capture_source variable = plan.at->find(static_cast<const identifier_expr*>(range)->symbol_id);
		return !variable.is_variable() || variable.cell->is_reference();
	}
	std::string named_array(const lane_array& lanes) const {
		return lanes.capture ? "array '" + std::string(lanes.capture->entry->name) + "'" : "the array '" + std::string(loop_variable_name(lanes.lane)) + "' walks";
	}
	// Two arrays of one loop stand apart where its lanes write either: an element that holds the other array is one lane's, and that array every lane's
	checked_result<void> refuse_written_parts() {
		const std::vector<lane_array> arrays = lane_arrays();
		if (arrays.size() < 2) { return {}; }
		for (const lane_array& part : arrays) {
			if (!may_be_a_part(part)) { continue; }
			const class_definition* const holder = part.capture ? part.capture->owner.cls : containers[part.lane].is_reference() ? owner_of(containers[part.lane]).cls : nullptr;
			for (const lane_array& whole : arrays) {
				const script_array& array = *whole.source->unchecked_array_node();
				if (&whole == &part || !(whole.written || part.written) || (array.is_typed() && array.kind() != script_array::kind_t::obj)) { continue; }
				std::vector<const class_definition*> asked;
				if (!type_may_hold(whole.source->get_type_info() ? whole.source->get_type_info()->element_type().get() : nullptr, holder, eng, asked)) { continue; }
				std::vector<const void*> met;
				std::string refused = written_element_refused(whole, [&](size_t i) -> std::string {
					objects_reached(array.get(i, &eng), { part.source->unchecked_array_node() }, eng, reach_filter{}, met);
					if (met.empty()) { return {}; }
					return "element " + std::to_string(i) + " of " + named_array(whole) + " holds " + named_array(part) + " (where a loop writes one of its arrays, no other may be a part of it)";
				});
				if (!refused.empty()) { return usage(std::move(refused)); }
			}
		}
		return {};
	}
	// Each array a lane writes is, to a body and to all it calls, the lane's own element of it: no captured name may reach another part, be it a second name of the
	// array, a reference to an element or into one, or an object an element holds; of a captured map's key an element holds too, the map finds it and no body reads
	// it (written_keys). Ahead of the element proof too, which would part an aliased element from its object; again once the methods' captures are known
	checked_result<void> refuse_written_reads() {
		if (std::all_of(captures.begin(), captures.end(), [](const resolved_capture& cap) { return cap.judged; })) { return {}; }
		const std::vector<lane_array> arrays = lane_arrays();
		std::vector<const void*>& written_keys = this->arrays.written_keys;
		bool shares = false;
		for (auto& cap : captures) {
			if (cap.judged || cap.sliced || cap.source->raw_storage_index() != script_value::TYPEID_ARRAY) { continue; }
			for (const lane_array& lanes : arrays) {
				if (lanes.capture == &cap || lanes.source->unchecked_array_node() != cap.source->unchecked_array_node()) { continue; }
				const bool writes = cap.kind == parallel_capture_kind::written;
				if (!lanes.written && !writes) { continue; }
				if (!lanes.capture || cap.entry->own_slot != lanes.lane) { return usage(touched_elsewhere(lanes, cap)); }
				if (writes && &cap < lanes.capture) { continue; }   // the later of two written names takes the earlier one's node
				cap.slots_of = lanes.capture->entry->name_id;
				shares = true;
			}
		}
		for (const lane_array& lanes : arrays) {
			const script_array& array = *lanes.source->unchecked_array_node();
			const bool holds = !array.is_typed() || array.kind() == script_array::kind_t::obj;   // else numbers or strings, which only a reference to one names
			const type_info_ptr element = lanes.source->get_type_info() ? lanes.source->get_type_info()->element_type() : type_info_ptr(nullptr);
			const bool handles = holds && (!element || element->base_type == script_value_type::jai_any_type || element->base_type == script_value_type::jai_shared_ptr_type ||
			                               element->base_type == script_value_type::jai_weak_ptr_type);
			if (!lanes.written && !handles) { continue; }   // an object behind a handle is written through any of them
			std::vector<const void*> parts;
			std::vector<const resolved_capture*> owned;
			std::vector<std::pair<const class_definition*, bool>> asked;
			const auto may_hold = [&](const class_definition* cls) {
				auto told = std::find_if(asked.begin(), asked.end(), [cls](const auto& known) { return known.first == cls; });
				std::vector<const class_definition*> met;
				if (told == asked.end()) { told = asked.insert(asked.end(), { cls, holds && type_may_hold(element.get(), cls, eng, met) }); }
				return told->second;
			};
			for (const auto& cap : captures) {
				if (handles && !cap.judged && cap.object) { parts.push_back(cap.object); }
				if (cap.judged || cap.slots_of != UINT64_MAX || !cap.owner.identity) { continue; }
				if (cap.owner.identity == &array) {
					if (cap.owner.index == SIZE_MAX) { continue; }   // the array itself, which the loop above judged
				} else if (!may_hold(cap.owner.cls)) { continue; }
				owned.push_back(&cap);
				parts.push_back(cap.owner.identity);
			}
			for (const auto& [key, cls] : this->arrays.keys) { if (may_hold(cls)) { parts.push_back(key); } }
			if (parts.empty()) { continue; }
			std::sort(parts.begin(), parts.end());
			const reach_filter reach = lanes.capture || lanes.lane > 0 || plan.range_copied || adm->range_reach_all ? reach_filter{}
				: reach_filter{ &adm->element_reached_members, &adm->element_reached_whole };
			std::string refused = written_element_refused(lanes, [&](size_t i) -> std::string {
				const script_value held = holds ? array.get(i, &eng) : script_value(std::monostate{}, &eng);
				const bool handle = held.is_shared_ptr_type() || held.deref().raw_storage_index() == script_value::TYPEID_WEAK_PTR;
				if (!lanes.written && !handle) { return {}; }   // the lane's copy
				std::vector<const void*> met;
				if (!lanes.capture || !handle) { objects_reached(held, parts, eng, reach, met); }   // out[i] = p replaces a handle and leaves its object
				written_keys.insert(written_keys.end(), met.begin(), met.end());
				const auto named_by = std::find_if(met.begin(), met.end(), [&](const void* object) { return std::any_of(captures.begin(), captures.end(), [&](const auto& cap) { return cap.object == object || cap.owner.identity == object; }); });
				const void* const hit = named_by == met.end() ? nullptr : *named_by;
				const auto part = std::find_if(owned.begin(), owned.end(), [&](const auto* cap) { return hit ? cap->owner.identity == hit : cap->owner.identity == &array && cap->owner.index == i; });
				if (!hit && part == owned.end()) { return {}; }
				const std::string which = (lanes.capture ? "array '" + std::string(lanes.capture->entry->name) + "' is written at " + place_text(written_name(index_write_of(lanes.capture->entry->name_id))) + " and its "
				                           : lanes.lane == 0 ? std::string() : plan.sliced_input != UINT64_MAX ? "input " : "zipped array " + std::to_string(lanes.lane + 1) + " ") + "element " + std::to_string(i);
				const auto object = std::find_if(captures.begin(), captures.end(), [&](const auto& cap) { return cap.object == hit; });
				const parallel_admission::capture_entry& named = part != owned.end() ? *(*part)->entry : *object->entry;
				if (part != owned.end() && !(*part)->source->is_object()) {
					return which + " holds what '" + std::string(named.name) + "' names at " + place_text(named.touched) + " (an element's lane may write it)";
				}
				return which + " reaches the object captured as '" + std::string(named.name) + "' (a captured object is read-only, and an element's lane may write it)";
			});
			if (!refused.empty()) { return usage(std::move(refused)); }
		}
		std::sort(written_keys.begin(), written_keys.end());
		for (auto& cap : captures) { cap.judged = true; }
		if (shares) { std::stable_partition(captures.begin(), captures.end(), [](const resolved_capture& cap) { return cap.kind == parallel_capture_kind::written; }); }
		return {};
	}
	checked_result<void> resolve_captures() {
		JAI_REGION_PHASE(captures);
		state.last_captures.clear();
		state.last_objects_copied = state.last_objects_left = 0;
		state.faults.checkpoint("region.capture_storage");
		captures.reserve(adm->captures.size());
		std::vector<found_name> found;
		found.reserve(adm->captures.size());
		for (const auto& entry : adm->captures) {
			JAISCRIPT_TRY_ASSIGN(found_name variable, find_captured(entry));
			found.push_back(std::move(variable));
		}
		for (const lane_array& lanes : lane_arrays()) { if (lanes.written) { arrays.written.push_back(lanes.source->unchecked_array_node()); } }
		for (size_t i = 0; i < found.size(); ++i) {
			if (!adm->captures[i].in_body || !adm->index_written(adm->captures[i].name_id) || !found[i].cell) { continue; }
			if (const script_value& target = found[i].cell->deref(); target.is_array()) { arrays.written.push_back(target.unchecked_array_node()); }
		}
		body_apart = adm->functions_apart;
		for (size_t i = 0; i < found.size(); ++i) {
			const auto& entry = adm->captures[i];
			const auto called = [&](bool by_body) { return !entry.static_class_id && graph_calls(eng, *adm, entry.name_id, found[i].cell, by_body); };
			if (called(entry.in_body)) { return entry.in_body ? nearer_and_program(entry.name) : one_variable(entry.name); }
			if (entry.in_body && entry.twin != SIZE_MAX && adm->index_written(entry.name_id) && found[i].cell == found[entry.twin].cell) {
				return usage(slot_touched_elsewhere(index_write_of(entry.name_id), loop_variable_name(entry.own_slot), entry.name, adm->captures[entry.twin].touched, false));
			}
			body_apart = body_apart || called(!entry.in_body) || (entry.in_body && entry.twin != SIZE_MAX && (found[i].value || found[entry.twin].cell != found[i].cell));
		}
		for (size_t i = 0; i < found.size(); ++i) {
			const auto& entry = adm->captures[i];
			capture_use use(entry, body_apart && !entry.in_body);
			if (entry.twin != SIZE_MAX && found[i].cell && found[i].cell == found[entry.twin].cell) {
				if (!entry.in_body) { continue; }   // the body's entry carries it
				use.join(capture_use(adm->captures[entry.twin], body_apart));
			}
			auto classified = classify_and_add(entry, found[i], use);
			if (!classified) { return classified; }
		}
		if (auto apart = refuse_written_parts(); !apart) { return apart; }
		return refuse_written_reads();
	}

	// an array's elements proven exclusive, their classes joining the region's; a refusal is the text naming the element
	std::optional<std::string> prove_exclusive(const script_value& source, script_array& array, std::vector<type_info*>* types,
	                                           std::vector<std::pair<const void*, size_t>>* objects, std::vector<type_info*>* tags) {
		element_proof proven = prove_elements(eng, source, array, reach_filter{}, plan.prefix, types, objects);
		if (proven.failed != SIZE_MAX) {
			return "element " + std::to_string(proven.failed) + (proven.what.empty() ? unproven_element_text(array, proven.failed, eng) : ": " + proven.what);
		}
		if (tags) { tags->insert(tags->end(), proven.tags.begin(), proven.tags.end()); }
		for (const class_definition* cd : proven.element_classes) {
			if (std::find(proof.element_classes.begin(), proof.element_classes.end(), cd) == proof.element_classes.end()) { proof.element_classes.push_back(cd); }
		}
		return std::nullopt;
	}
	bool walks() const noexcept { return plan.loop && plan.loop->walks(); }
	// The text naming one object two proven elements hold. A key met may also be a part the proofs had no need to visit (another
	// element's numbers), so prove_again visits every part; a bound C++ value two elements share is refused where the body binds them in place
	template <class ProveAgain>
	std::optional<std::string> refuse_shared_parts(ProveAgain&& prove_again) {
		auto& parts = state.element_shared_parts;
		if (std::any_of(parts.begin(), parts.end(), [](const shared_part& part) { return part.key; })) {
			parts.clear();
			state.element_walk_whole = true;
			prove_again();
			state.element_walk_whole = false;
			for (const lane_array& lanes : lane_arrays()) {
				const auto held = std::find_if(parts.begin(), parts.end(), [&lanes](const shared_part& part) { return part.key && part.object == lanes.source->unchecked_array_node(); });
				if (!lanes.written || held == parts.end()) { continue; }
				return "element " + std::to_string(held->element) + " holds " + named_array(lanes) + shared_part_place(eng, *held) +
				       ", and the loop writes it (a map finds such a key by its identity, so it holds the array itself: key by a value of the element, or write to an array that is no key)";
			}
		}
		if (!plan.inplace) { std::erase_if(parts, [](const shared_part& part) { return part.cls && part.cls->is_cpp_class(); }); }
		// Two elements holding one object: the first such pair in element order is refused, unless each holds it as a key alone, one a worker can copy
		std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.object < b.object || (a.object == b.object && a.element < b.element); });
		const shared_part* shared = nullptr;
		for (auto first = parts.begin(), end = first; first != parts.end(); first = end) {
			end = std::find_if(first, parts.end(), [first](const shared_part& part) { return part.object != first->object; });
			const auto pair = std::adjacent_find(first, end, [](const auto& a, const auto& b) { return a.element != b.element; });
			if (pair == end) { continue; }
			captured_object_shape shape{ arrays };
			if (std::all_of(first, end, [](const shared_part& part) { return part.key_at != nullptr; }) && !captured_container_refusal(*first->key_at, shape)) {
				shared_keys.insert(shared_keys.end(), first, end);
			} else if (!shared || std::pair(pair[1].element, pair[1].field) < std::pair(shared[1].element, shared[1].field)) { shared = &*pair; }
		}
		std::stable_sort(shared_keys.begin(), shared_keys.end(), [](const auto& a, const auto& b) { return a.element < b.element; });
		for (const shared_part& part : shared_keys) { arrays.swapped.push_back(part.map); }
		std::sort(arrays.swapped.begin(), arrays.swapped.end());
		const std::vector<lane_array> walked = lane_arrays();
		arrays.all_whole = !shared_keys.empty() && (!plan.loop_variables || std::any_of(walked.begin(), walked.end(), [](const lane_array& lanes) { return !lanes.written && !statically_all_scalar(*lanes.source); }));
		return shared ? std::optional(shared_element_part_text(eng, parts, shared)) : std::nullopt;
	}
	// THE RANGE. A walk's worker reads and writes a primitive-kind typed range as it stands, through its
	// own node over it. Zipped, one the body may write demotes IN PLACE at the
	// barrier (node identity preserved) so the hetero kernel
	// below, which has no raw typed worker reads or writes, stays correct;
	// one the body only reads (the transform's input) is boxed ONCE into a private node the
	// cursor can address instead. An OBJECT-kind range keeps its slots: element references
	// materialize the slot's handle per touch and the declared class carries the exclusivity
	// proof (the declared type of a typed array is a proven fact about every element).
	// ELEMENT PROOF + NORMALIZATION (prove_elements): every element must end this pass
	// exclusively-mutable - shared strings detach in place, the declared class of an
	// object-kind source proves it without one element read (the body's element reach
	// narrows both). A body that binds its element in place (in-place statement, or a
	// read-only by-value parameter) reaches only the members it names; a body that copies the
	// element (a mutating by-value parameter clones every field) reaches it whole. The
	// builtin's all-primitive input is exclusive by construction (typed proof, zero scans;
	// untyped pay ONE content scan). The counted form's range is its sequence of ints.
	checked_result<void> prove_range_and_zip() {
		JAI_REGION_PHASE(elements);
		const bool typed_obj = source_node->is_typed() && source_node->kind() == script_array::kind_t::obj;
		state.faults.checkpoint("region.input_storage");
		if (source_node->is_typed() && !typed_obj) {
			if (walks()) {
				detach_shared_typed_strings(*const_cast<script_array*>(source_node), eng);
			} else if (plan.inplace) {
				const_cast<script_array*>(source_node)->demote_to_hetero(&eng);
			} else {
				boxed_range = script_value::make_array(nullptr, &eng);
				boxed_range.unchecked_get_array_storage()->values() = const_cast<script_array*>(source_node)->materialize_values(&eng);
			}
		}
		node = boxed_range.is_array() ? boxed_range.unchecked_get_array_storage().get() : const_cast<script_array*>(source_node);
		n = plan.counted ? plan.counted->n : node->size();

		// a copy reaches every field: a string the body never names is shared with the source until the walk detaches it
		const reach_filter reach = plan.range_copied
			? reach_filter{}
			: reach_filter{ adm->range_reach_all ? nullptr : &adm->element_reached_members, &adm->element_reached_whole };
		state.element_shared_parts.clear();
		state.element_part_field = UINT64_MAX;
		state.element_walk_whole = false;
		state.element_key_depth = 0;
		state.element_walk_classes.clear();
		const bool skip_proof = plan.counted || (!plan.inplace && (statically_all_scalar(array_value) || parallel_content_all_scalar(array_value)));
		if (!skip_proof) {
			state.faults.checkpoint("region.element_proof");
			proof = prove_elements(eng, array_value, *node, reach, plan.prefix, plan.inplace ? nullptr : &value_types, &handle_objects);
			if (proof.failed != SIZE_MAX) {
				if (!proof.what.empty()) {
					return usage("element " + std::to_string(proof.failed) + ": " + proof.what);
				}
				if (plan.inplace) {
					return usage("element " + std::to_string(proof.failed) + unproven_element_text(*node, proof.failed, eng) +
					             " (only value-semantic shapes are: primitives, strings, math vectors,"
					             " value containers, flat value-class instances and distinct handles to them)");
				}
				const script_value failed_element = typed_obj ? node->get(proof.failed, &eng) : node->values()[proof.failed];
				const char* what = non_value_semantic_what(failed_element);
				return usage("element " + std::to_string(proof.failed) +
				             ": value is not value-semantic (" + (what ? what : "object") + ")");
			}
		}

		// THE ZIP'S ARRAYS: arrays of the range's length, each proven exclusive like the range
		// (whole reach: the body may write anything through their loop variables; a typed primitive
		// kind demoted like the range, an object kind addressed in place)
		for (size_t j = 1; j < containers.size(); ++j) {
			const script_value& zv = containers[j].is_reference() ? containers[j].deref() : containers[j];
			if (!zv.is_array()) {
				return usage("zipped array " + std::to_string(j + 1) + " is not an array");
			}
			state.faults.checkpoint("region.zip_storage", j);
			script_array* znode = const_cast<script_array*>(zv.unchecked_array_node());
			if (znode->size() != n) {
				return usage("zipped array " + std::to_string(j + 1) + " has " + std::to_string(znode->size()) +
				             " elements, the range has " + std::to_string(n) + " (zipped arrays must have the same length)");
			}
			if (znode == source_node || znode == node) {
				return usage("zipped array " + std::to_string(j + 1) + " is the range itself");
			}
			if (znode->is_typed() && znode->kind() != script_array::kind_t::obj) { znode->demote_to_hetero(&eng); }
			if (!plan.zip_arrays_fresh) {
				if (auto refused = prove_exclusive(zv, *znode, nullptr, &handle_objects, &zip_tags)) { return usage("zipped array " + std::to_string(j + 1) + " " + *refused); }
			}
			zip_nodes.push_back(znode);
		}
		walked_handles = handle_objects.size();
		// An index-written array's slots are proven exclusive like a zipped array's: their objects distinct, shared strings detached
		state.element_key_depth = 1;
		for (const auto& cap : captures) {
			if (cap.kind != parallel_capture_kind::written || cap.slots_of != UINT64_MAX) { continue; }
			script_array* wnode = const_cast<script_array*>(cap.source->unchecked_array_node());
			detach_shared_typed_strings(*wnode, eng);
			if (auto refused = prove_exclusive(*cap.source, *wnode, nullptr, &handle_objects, nullptr)) { return usage("captured name '" + std::string(cap.entry->name) + "' " + *refused); }
		}
		if (const auto [repeat, original] = repeated_handle_object(handle_objects, handle_table); repeat != SIZE_MAX) {
			return usage("elements " + std::to_string(original) + " and " + std::to_string(repeat) +
			             " hold the same object (an object a body reaches through a handle element belongs to one element)");
		}
		const auto prove_again = [&]() {
			state.element_key_depth = 0;
			if (!skip_proof) { prove_elements(eng, array_value, *node, reach, plan.prefix, nullptr, &handle_objects); }
			for (size_t j = 0; j < zip_nodes.size() && !plan.zip_arrays_fresh; ++j) { prove_exclusive(containers[j + 1].deref(), *zip_nodes[j], nullptr, &handle_objects, nullptr); }
			state.element_key_depth = 1;
			for (const auto& cap : captures) {
				if (cap.kind == parallel_capture_kind::written && cap.slots_of == UINT64_MAX) { prove_exclusive(*cap.source, *const_cast<script_array*>(cap.source->unchecked_array_node()), nullptr, &handle_objects, nullptr); }
			}
		};
		if (auto refused = refuse_shared_parts(prove_again)) { return usage(*refused); }
		// The sliced input: every element read whole by the one worker its chunk runs on, so each must be exclusive like a zipped array's
		for (const auto& cap : captures) {
			if (!cap.sliced) { continue; }
			script_array* inode = const_cast<script_array*>(cap.source->unchecked_array_node());
			detach_shared_typed_strings(*inode, eng);
			if (inode->is_typed() && inode->kind() != script_array::kind_t::obj) { continue; }
			handle_objects.clear();
			state.element_shared_parts.clear();
			if (auto refused = prove_exclusive(*cap.source, *inode, &value_types, &handle_objects, nullptr)) { return usage("input " + *refused); }   // the step copies each element
			if (const auto [repeat, original] = repeated_handle_object(handle_objects, handle_table); repeat != SIZE_MAX) {
				return usage("input elements " + std::to_string(original) + " and " + std::to_string(repeat) +
				             " hold the same object (an object the step reaches through a handle element belongs to one element)");
			}
			walked_handles = handle_objects.size();
			if (auto refused = refuse_shared_parts([&]() { prove_exclusive(*cap.source, *inode, nullptr, &handle_objects, nullptr); })) { return usage("input " + *refused); }
		}
		for (const class_definition* cd : state.element_walk_classes) {
			if (std::find(proof.element_classes.begin(), proof.element_classes.end(), cd) == proof.element_classes.end() &&
			    std::find(held_classes.begin(), held_classes.end(), cd) == held_classes.end()) {
				held_classes.push_back(cd);
			}
		}
		return {};
	}

	// Disjoint index writes: the loop variable indexing an enclosing array takes distinct values, so no two elements write one slot
	// (a value that is no int in range raises in its own iteration, as the serial loop's store does). The counted form's values
	// are distinct by construction
	const script_array* index_node_of(size_t index_param) const {
		if (index_param == 0) { return node; }
		return index_param < containers.size() ? walked_array(index_param).unchecked_array_node() : nullptr;
	}
	const resolved_capture* written_capture(uint64_t name_id) const {
		for (const auto& cap : captures) {
			if (cap.kind == parallel_capture_kind::written && cap.entry->name_id == name_id) { return &cap; }
		}
		return nullptr;
	}
	checked_result<void> prove_index_writes() {
		JAI_REGION_PHASE(elements);
		for (size_t w = 0; w < adm->index_writes.size(); ++w) {
			const auto& iw = adm->index_writes[w];
			bool repeated = false;
			for (size_t v = 0; v < w; ++v) { repeated = repeated || adm->index_writes[v].name_id == iw.name_id; }
			const script_array* index_node = index_node_of(iw.index_param);
			const resolved_capture* target = written_capture(iw.name_id);
			if (repeated || !index_node || !target) { continue; }
			if (iw.index_param == 0 && plan.sliced_input != UINT64_MAX) {   // each chunk's accumulator starts as init
				return usage("body writes enclosing state '" + std::string(iw.name) + "' at an index the body changes at " + place_text(written_name(iw)));
			}
			const size_t slot_count = target->source->unchecked_array_node()->size();
			auto intern_out_of_range = [&](script_int index) {   // the serial loop's out-of-bounds text names the index and the size: a worker raises it with these
				(void)engine_access::get_symbolizer(eng)->intern(std::to_string(index));
				(void)engine_access::get_symbolizer(eng)->intern(std::to_string(slot_count));
			};
			if (plan.counted && iw.index_param == 0) {
				// a monotonic sequence leaves the slots at its start, its end or both: the first texts in element order, jumping the run inside
				const parallel_counted_sequence& seq = *plan.counted;
				const auto in_range = [&](size_t p) { const script_int v = seq.at(p); return v >= 0 && static_cast<uint64_t>(v) < slot_count; };
				size_t interned = 0;
				for (size_t p = 0; p < n && interned < k_index_write_texts;) {
					if (!in_range(p)) {
						intern_out_of_range(seq.at(p));
						++interned;
						++p;
						continue;
					}
					// the first element past the slots: the value moving up crosses slot_count, moving down crosses 0
					const uint64_t from = static_cast<uint64_t>(seq.at(p));
					const uint64_t room = seq.up ? slot_count - 1 - from : from;
					const uint64_t steps = room / seq.size + 1;
					p = steps > n - p ? n : p + static_cast<size_t>(steps);
				}
				continue;
			}
			std::vector<size_t> writer(slot_count, SIZE_MAX);
			size_t out_of_range = 0;
			for (size_t p = 0; p < index_node->size(); ++p) {
				const script_value at = index_node->get(p, &eng);
				const script_value& index = at.deref();
				if (index.is_int() && (index.unchecked_as_int() < 0 || static_cast<size_t>(index.unchecked_as_int()) >= slot_count)) {
					if (out_of_range++ < k_index_write_texts) { intern_out_of_range(index.unchecked_as_int()); }
					continue;
				}
				if (!index.is_int()) { continue; }
				const size_t slot = static_cast<size_t>(index.unchecked_as_int());
				if (writer[slot] != SIZE_MAX) {
					return usage("elements " + std::to_string(writer[slot]) + " and " + std::to_string(p) + " write '" + std::string(iw.name) +
					             "' at the same index " + std::to_string(slot));
				}
				writer[slot] = p;
			}
		}
		return {};
	}

	// The classes of the instances a value holds, at any depth (an explicit stack: data nests as deep as memory allows), but nothing an
	// instance holds that answers for it. keys_only: of those that are a map's key, or that one holds
	template <typename Answers>
	void collect_held_classes(const script_value& value, bool keys_only, Answers&& answers, std::vector<const class_definition*>& out) {
		std::vector<std::pair<script_value, bool>> work;   // a value, and whether it is under a key
		const auto each_held = [&](const script_value& v, bool under_key) {
			switch (v.raw_storage_index()) {
			case script_value::TYPEID_OBJECT:
				if (v.unchecked_object_handle() && v.unchecked_object_handle()->is_instance()) {
					v.unchecked_object_handle()->unchecked_instance()->for_each_field([&](uint64_t, script_value& field) { work.push_back({ field.deref(), under_key }); });
				}
				break;
			case script_value::TYPEID_ARRAY: {
				const script_array* node = v.unchecked_array_node();
				if (!node || (node->is_typed() && node->kind() != script_array::kind_t::obj)) { break; }
				const size_t n = node->is_inline() ? std::min<size_t>(node->size(), 1) : node->size();   // inline elements are of one class, which holds numbers
				for (size_t i = 0; i < n; ++i) { work.push_back({ node->get(i, &eng).deref(), under_key }); }
				break;
			}
			case script_value::TYPEID_MAP:
				for (const auto& [key, held] : v.unchecked_as_map()) {
					work.push_back({ key.deref(), true });
					work.push_back({ held.deref(), under_key });
				}
				break;
			default:
				break;
			}
		};
		each_held(value.deref(), false);
		while (!work.empty()) {
			const auto [v, under_key] = std::move(work.back());
			work.pop_back();
			if (const class_definition* cd = instance_class(v); cd && (under_key || !keys_only)) {
				if (std::find(out.begin(), out.end(), cd) == out.end()) { out.push_back(cd); }
				if (answers(cd)) { continue; }
			}
			each_held(v, under_key);
		}
	}
	// The values of the part a use on a captured value names: the chain from the captured name, or from a reference to the part
	// its alias chain names (each element of it, for a reference loop's variable)
	bool captured_part_values(const parallel_admission::captured_method_call& call, const expression* chain, const script_value& root, std::vector<script_value>& out) {
		if (!call.alias_chain) { return captured_chain_values(chain, root, eng, out); }
		std::vector<script_value> named;
		if (!captured_chain_values(static_cast<const expression*>(call.alias_chain), root, eng, named)) { return false; }
		if (call.alias_elements) {
			std::vector<script_value> elements;
			for (const script_value& v : named) {
				if (v.is_map() || !captured_element_values(v, eng, elements)) { return false; }   // a map's loop names its entries
			}
			named = std::move(elements);
		}
		for (const script_value& v : named) {
			if (!captured_chain_values(chain, v, eng, out)) { return false; }
		}
		return true;
	}
	// The classes of every instance a captured value reaches
	static std::vector<const class_definition*> reached_classes(const resolved_capture& cap) {
		std::vector<const class_definition*> result = cap.classes;
		std::copy_if(cap.contained_classes.begin(), cap.contained_classes.end(), std::back_inserter(result),
		             [&](const class_definition* cd) { return std::find(cap.classes.begin(), cap.classes.end(), cd) == cap.classes.end(); });
		return result;
	}
	// The captured classes a use may name, by its type alone: those of its declared class (and the classes deriving from it),
	// none when the use names a container or a string, every one when the walk could not type it
	std::vector<const class_definition*> captured_classes_declared(const parallel_admission::captured_method_call& call, const resolved_capture& cap) {
		if (call.declared_kind == 2) { return {}; }
		std::vector<const class_definition*> result = reached_classes(cap);
		if (call.declared_kind != 1) { return result; }
		const auto declared = engine_access::get_class_registry(eng).find_script_class(std::string(call.declared_class));
		if (!declared) { return {}; }
		const auto family = declared->class_family();
		std::erase_if(result, [&](const class_definition* cd) { return std::find(family.begin(), family.end(), cd) == family.end(); });
		return result;
	}
	// The script functions a callee's name stands for in the code of a namespace
	bool named_functions(const identifier_expr& callee, std::string_view space, std::vector<detail::ref_write_callee>& out) {
		std::string at;
		bool declared = false;
		const script_value* cell = named_from(eng, callee.name, callee.binding.global_qualified ? std::string_view() : space, at, declared);
		const script_callable* payload = cell && cell->deref().is_function() ? payload_from_function_value(cell->deref()) : nullptr;
		const auto add = [&](const script_defined_function& f) { out.push_back({ &f.parameters(), f.body.get(), f.name, f.return_type.get(), false, at }); };
		if (payload && payload->kind == script_callable::kind_type::overload_set && payload->overloads()) {
			for (const auto& f : payload->overloads()->members) { add(*f); }
			captured_callees_declared = captured_callees_declared && declared;
			return true;
		}
		if (!payload || payload->kind != script_callable::kind_type::function || !payload->fn || payload->fn->name == "<lambda>") { return false; }
		add(*payload->fn);
		captured_callees_declared = captured_callees_declared && declared;
		return true;
	}
	// Whether a callee no script declaration tells may write argument i through a C++ T&: what the name holds, or for a method any
	// class that has it (no body calls a stored function)
	bool unseen_callee_writes(std::string_view callee, bool method, std::string_view space, size_t i, size_t argc) {
		if (method) {
			const uint64_t name_id = engine_access::symbolize(eng, callee);
			bool writes = false;
			admission_builder(eng).for_each_overload(nullptr, name_id, [&](const class_definition* cls, const std::shared_ptr<function_decl>& f) {
				writes = writes || (arity_accepts(f->parameters, argc) && captured_writes->analyze_argument(detail::callee_of(*f), cls->get_name(), i, {}, /*on_part=*/false).writes);
			});
			return writes || admission_builder(eng).host_method_writes_argument(name_id, i);
		}
		std::string at;
		bool declared = false;
		const script_value* cell = named_from(eng, callee, space, at, declared);
		captured_callees_declared = captured_callees_declared && declared;
		return !cell || !cell->deref().is_function() ||
		       (static_cast<uint8_t>(detail::callee_binding(cell->deref(), i, false, argc)) & static_cast<uint8_t>(detail::arg_binding::reference));
	}
	// The class whose copy constructor copies an instance of cd and writes it, T(T& from); null when none does
	const class_definition* writing_copy(const resolved_capture& cap, const class_definition* cd) {
		const class_definition* level = cd->copy_constructor_level();
		const auto ctor = level ? detail::declared_copy_constructor(*level) : nullptr;
		return ctor && admission_builder::writes_argument(ctor->parameters, 0) && writes_captured_argument(cap, level, *ctor, 0) ? level : nullptr;
	}
	// Whether copying an object of cd of the judged capture writes one: its own copy constructor, which copies the members itself, or
	// with none a base's or that of a member's class
	std::vector<const class_definition*> copied_trees;
	bool copying_writes(const class_definition* cd) {
		if (cd->copy_constructor_level() == cd) { return writing_copy(*judged_capture, cd) != nullptr; }
		if (std::find(copied_trees.begin(), copied_trees.end(), cd) != copied_trees.end()) { return false; }
		copied_trees.push_back(cd);
		const auto& bases = cd->get_parent_classes();
		bool result = std::any_of(bases.begin(), bases.end(), [this](const auto& base) { return base && copying_writes(base.get()); });
		for (uint32_t slot = 0; !result && slot < cd->field_slot_count(); ++slot) {
			const uint64_t field = cd->slot_field(slot);
			result = cd->find_field_declaring_class(field) == cd && captured_writes->copies_write(cd->get_field_declared_type(field).get());
		}
		copied_trees.pop_back();
		return result;
	}
	// Whether a method of an object a captured value holds writes that object: a field it calls on may hold an instance of any class
	// the value holds that derives from the field's
	bool writes_captured_object(const resolved_capture& cap, const class_definition* cd, std::string_view name, size_t given = 0) {
		return captured_verdict(cap, cd, name, nullptr, given, [&] { return captured_writes->any_overload_writes(cd->get_name(), name, given); });
	}
	// Whether a method or a constructor of cd writes the part of a captured value its parameter i takes by T&. part: the part's own type,
	// which an untyped parameter's uses are judged by
	bool writes_captured_argument(const resolved_capture& cap, const class_definition* cd, const function_decl& f, size_t i, const type_info* part = nullptr) {
		const type_info* const declared = detail::const_referent(f.parameters[i].type.get());
		using storage = detail::receiver_write_analysis::storage;
		const bool typed = declared && declared->base_type != script_value_type::jai_any_type;
		const storage held = !typed ? storage::of(part) : declared->base_type == script_value_type::jai_object_type ? storage::of(declared) : storage{};   // a handle's object is judged as unknown
		return captured_verdict(cap, cd, f.name, &f, i, [&] { return captured_writes->analyze_argument(detail::callee_of(f), cd->get_name(), i, held, /*on_part=*/false).writes; },
		                        !typed && part ? part->canonical_name() : std::string());
	}
	template <typename Judge>
	bool captured_verdict(const resolved_capture& cap, const class_definition* cd, std::string_view name, const function_decl* argument_of, size_t position, Judge&& judge, std::string part = {}) {
		const std::array<uint64_t, 3> epochs{ engine_access::definition_epoch(eng), engine_access::class_definition_epoch(eng), *engine_access::const_epoch_counter(eng) };
		if (state.captured_write_epochs != epochs) {
			state.captured_write_verdicts.clear();
			state.captured_write_epochs = epochs;
		}
		std::vector<const class_definition*> reached = reached_classes(cap);
		for (const auto& judged : state.captured_write_verdicts) {
			if (judged.cls == cd && judged.argument_of == argument_of && judged.position == position && judged.method == name && judged.part == part && judged.reached == reached) { return judged.writes; }
		}
		judged_capture = &cap;
		const bool nested = std::exchange(judging, true), outer_callees_declared = std::exchange(captured_callees_declared, true);
		if (!captured_writes) {
			detail::receiver_view view = detail::runtime_receiver_view(&eng, engine_access::get_symbolizer(eng));
			view.functions = [this](const identifier_expr& callee, std::string_view space, std::vector<detail::ref_write_callee>& out) {
				return named_functions(callee, space, out);
			};
			view.unseen_writes = [this](std::string_view callee, bool method, std::string_view space, size_t i, size_t argc) {
				return unseen_callee_writes(callee, method, space, i, argc);
			};
			view.copy_writes = [this](std::string_view cls) {
				const auto held = reached_classes(*judged_capture);
				const auto declared = cls.empty() ? nullptr : engine_access::get_class_registry(eng).find_script_class(std::string(cls));
				return std::any_of(held.begin(), held.end(), [&](const class_definition* cd) { return (!declared || cd->is_subtype_of(declared->get_name())) && copying_writes(cd); });
			};
			view.may_be = [this](std::string_view cls, std::string_view other) {
				const std::string of(cls), as(other);
				auto& registry = engine_access::get_class_registry(eng);
				if (!registry.find_script_class(of) || !registry.find_script_class(as)) { return true; }
				const auto held = reached_classes(*judged_capture);
				return std::any_of(held.begin(), held.end(), [&](const class_definition* cd) { return cd->is_subtype_of(of) && cd->is_subtype_of(as); });
			};
			view.field_types = [this](std::string_view cls, std::vector<const type_info*>& out) {
				const auto declared = engine_access::get_class_registry(eng).find_script_class(std::string(cls));
				if (declared) { declared->any_field_type([&](const type_info_ptr& field) { out.push_back(field.get()); return false; }); }
			};
			view.derived = [this](std::string_view cls, std::vector<std::string>& out) {
				const std::string declared(cls);
				for (const class_definition* held : reached_classes(*judged_capture)) {
					if (declared.empty() || (held->get_name() != declared && held->is_subtype_of(declared))) { out.push_back(held->get_name()); }
				}
			};
			captured_writes.emplace(std::move(view), /*dispatch*/ true);
		}
		const bool writes = judge();
		judging = nested;
		// one within another stops where that one stands: it is no verdict to keep
		if (captured_callees_declared && !nested) { state.captured_write_verdicts.push_back({ cd, std::string(name), argument_of, position, std::move(part), std::move(reached), writes }); }
		captured_callees_declared = captured_callees_declared && outer_callees_declared;
		return writes;
	}
	// An operator, a conversion or the text a body's use runs on a captured object, as its refusal names it
	std::string dispatched_display(const class_definition* cd, uint64_t name_id) {
		const std::string_view name = engine_access::get_symbolizer(eng)->get_string(name_id);
		std::vector<const class_definition*> chain{ cd };
		while (!chain.empty()) {
			const class_definition* level = chain.back();
			chain.pop_back();
			const auto& table = level->script_method_overloads();
			if (const auto found = table.find(name_id); found != table.end() && !found->second.empty() && found->second.front()) {
				const function_decl& decl = *found->second.front();
				if (decl.conversion_spelling != detail::conversion_none) { return "conversion '" + std::string(decl.shown_name()) + "'"; }
				break;
			}
			for (const auto& parent : level->get_parent_classes()) { if (parent) { chain.push_back(parent.get()); } }
		}
		const char first = name.empty() ? ' ' : name.front();
		const bool symbol = !((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || first == '_');
		return (symbol ? "operator '" : "method '") + std::string(member_display_name(name)) + "'";
	}
	// Whether a slot declared `to` takes a value of class cd (null: no instance) as it is
	static bool slot_takes(const type_info* to, const class_definition* cd, const script_value* v) {
		if (!to || to->base_type == script_value_type::jai_any_type) { return true; }
		if (to->base_type == script_value_type::jai_object_type) { return cd && cd->is_subtype_of(to->type_name); }
		return !cd && (!v || (v->get_type_info() && v->get_type_info()->base_type == to->base_type));
	}
	// The same of what a use may name by its type alone, one of these classes: a container or a string where there is none, and
	// either where the walk could not type the use
	static bool slot_takes(const type_info* to, const parallel_admission::captured_method_call& call, const std::vector<const class_definition*>& declared) {
		return ((declared.empty() || call.declared_kind == 0) && slot_takes(to, nullptr, nullptr)) ||
		       std::any_of(declared.begin(), declared.end(), [to](const class_definition* cd) { return slot_takes(to, cd, nullptr); });
	}
	// A part of a captured value handed to a reference parameter of a method, an operator or a constructor: one that writes it is refused as a
	// function's is
	checked_result<void> check_captured_argument(const parallel_admission::captured_method_call& call, const resolved_capture& cap) {
		if (!cap.source) { return {}; }
		std::vector<script_value> values;
		const bool followed = call.operand && captured_part_values(call, static_cast<const expression*>(call.operand), *cap.source, values);
		const std::vector<const class_definition*> declared = followed ? std::vector<const class_definition*>{} : captured_classes_declared(call, cap);
		for (const auto& callee : call.callees) {
			const parameter& p = callee.decl->parameters[call.position];
			if (p.is_const && cap.kind != parallel_capture_kind::object) { continue; }   // no class's code runs on what it holds
			const type_info* to = detail::const_referent(p.type.get());
			const bool taken = followed ? std::any_of(values.begin(), values.end(), [&](const script_value& v) { return slot_takes(to, instance_class(v), &v); })
			                            : slot_takes(to, call, declared);
			const auto writes = [&](const type_info* part) { return writes_captured_argument(cap, callee.cls, *callee.decl, call.position, part); };
			const bool untyped = !to || to->base_type == script_value_type::jai_any_type;
			if (!taken || !(followed && untyped ? std::any_of(values.begin(), values.end(), [&](const script_value& v) { return writes(v.get_type_info().get()); }) : writes(call.declared.get()))) { continue; }
			const std::string shown = (detail::const_symbol_name(callee.decl->name) ? "operator" : "") + std::string(callee.decl->shown_name());
			const std::string& made = callee.cls->get_name();
			const bool constructs = made == shown || made.ends_with("::" + shown);
			const auto& reached = method_adm().object_classes;   // an operator runs on an object a chunk can hold
			const auto runs = [&](const class_definition* cd) {
				const bool own = callee.compound && followed && !values.empty() &&
				                 std::all_of(values.begin(), values.end(), [&](const script_value& v) { return binary_operator_accepts(cd, callee.compound, v); });
				return cd->derives_from(callee.cls) && !own;
			};
			if (!constructs && !reached.empty() && std::none_of(reached.begin(), reached.end(), runs)) { continue; }
			return usage(admission_builder::reference_argument_refusal(cap.entry->name, p, constructs ? made : made + "::" + shown, false) +
			             " at " + part_place(call.site));
		}
		return {};
	}
	// The operators and conversions a use runs on a part of a captured object: one that writes its object (a worker's view) is
	// refused as a writing method is. The part's classes come from following its chain in the captured value, else from its
	// declared class; a tree name runs on what the part holds where its own class does not answer
	checked_result<void> check_captured_dispatch(const parallel_admission::captured_method_call& call, const resolved_capture& cap) {
		if (cap.kind != parallel_capture_kind::object || !cap.source) { return {}; }
		const std::vector<const class_definition*> reached = reached_classes(cap);
		const auto declares = [&](const class_definition* cd, uint32_t names) {   // a bit for each of call.operators
			for (size_t i = 0; i < call.operators.size(); ++i) {
				if (((names >> i) & 1u) && script_method_in_chain(cd, call.operators[i])) { return true; }
			}
			return false;
		};
		const auto answers = [&](const class_definition* cd) { return !call.copied && declares(cd, call.tree); };
		if (!call.copied && std::none_of(reached.begin(), reached.end(), [&](const class_definition* cd) { return declares(cd, UINT32_MAX); })) { return {}; }
		std::vector<const class_definition*> own, held;
		std::vector<script_value> values;
		if (call.operand && captured_part_values(call, static_cast<const expression*>(call.operand), *cap.source, values)) {
			for (const script_value& v : values) {
				if (!slot_takes(call.taken_by.get(), instance_class(v), &v)) { continue; }
				const class_definition* const cd = instance_class(v);
				if (cd && !call.held_only && std::find(own.begin(), own.end(), cd) == own.end()) { own.push_back(cd); }
				if (!(cd && answers(cd))) { collect_held_classes(v, call.keys_only, answers, held); }
			}
		} else {
			const std::vector<const class_definition*> declared = captured_classes_declared(call, cap);
			if (!slot_takes(call.taken_by.get(), call, declared)) { return {}; }
			if (!call.held_only) { own = declared; }
			if (call.declared_kind != 1 || !std::all_of(declared.begin(), declared.end(), answers)) { held = reached; }
		}
		if (call.copied) {
			for (const auto* judged : { &own, &held }) {
				for (const class_definition* cd : *judged) {
					if (const class_definition* level = writing_copy(cap, cd)) {
						return usage("the copy constructor of '" + level->get_name() + "' writes what it copies, and captured '" + std::string(cap.entry->name) +
						             "' is read-only (name it by const " + level->get_name() + "&, which copies nothing) at " + part_place(call.site));
					}
				}
			}
			return {};
		}
		for (size_t i = 0; i < call.operators.size(); ++i) {
			const uint64_t id = call.operators[i];
			const bool tree = (call.tree >> i) & 1u;
			for (const auto* judged : { &own, &held }) {
				if (judged == &held && !tree) { continue; }
				for (const class_definition* cd : *judged) {
					if (admission_builder::host_method_owner(cd, id) || !script_method_in_chain(cd, id)) { continue; }
					if (((call.gated >> i) & 1u) && !script_method_in_chain(cd, call.operators.front())) { continue; }
					const std::string_view name = engine_access::get_symbolizer(eng)->get_string(id);
					// an operator symbol takes the other operand: a literal no overload takes never reaches it
					const bool takes_operand = !name.empty() && !((name.front() >= 'a' && name.front() <= 'z') || name.front() == '_');
					if (call.other_literal && takes_operand && !binary_operator_accepts(cd, id, static_cast<const literal_expr*>(call.other_literal)->value)) { continue; }
					if (writes_captured_object(cap, cd, name)) {
						return usage(dispatched_display(cd, id) + " of '" + cd->get_name() + "' writes its object, and captured '" + std::string(cap.entry->name) +
						             "' is read-only (write a local copy, or the element) at " + part_place(call.site));
					}
				}
			}
		}
		return {};
	}
	// A method called on a captured object reads it: one that writes its object (a worker's view of it) is refused, and so is a
	// container's mutating builtin; so are the operators and conversions a use runs on one (check_captured_dispatch). The values the
	// receiver names as the statement begins decide: in an empty container or a null handle no method runs, and none is refused
	checked_result<void> check_captured_calls(const std::vector<parallel_admission::captured_method_call>& calls, bool class_code) {
		const bool objects = std::any_of(captures.begin(), captures.end(), [](const resolved_capture& c) { return c.kind == parallel_capture_kind::object; });
		for (const auto& call : calls) {
			if (call.dispatch && !objects && call.callees.empty()) { continue; }
			const resolved_capture* cap = nullptr;
			const bool of_body = (call.capture_id & parallel_admission::k_in_body) != 0;
			for (const auto& c : captures) {
				if (c.entry->name_id != (call.capture_id & ~parallel_admission::k_in_body)) { continue; }
				if (of_body ? c.in_body : c.called && (call.returned || (class_code || body_apart ? c.method_scope : c.root_scope))) { cap = &c; break; }
			}
			if (!cap) { continue; }
			auto at = [&call]() { return " at " + std::to_string(call.site->location.line) + ":" + std::to_string(call.site->location.column); };
			if (call.dispatch) {
				if (auto judged = call.callees.empty() ? check_captured_dispatch(call, *cap) : check_captured_argument(call, *cap); !judged) { return judged; }
				continue;
			}
			if (cap->kind == parallel_capture_kind::stream) {
				if (call.name == "seed") {
					return usage("random::seed cannot be called on captured '" + std::string(cap->entry->name) +
					             "' in a parallel body (seed before the loop: each element draws its own stream from it)" + at());
				}
				continue;   // a draw: each element's stream is the worker copy's
			}
			// a captured section is the inert one on a worker, whose stop and start do nothing
			if (cap->source && cap->source->raw_storage_index() == script_value::TYPEID_PROFILE_SECTION && (call.name == "stop" || call.name == "start")) { continue; }
			const class_definition* writer = nullptr;
			const auto answers = [&](const class_definition* cd) {
				if (!cd || (cap->kind != parallel_capture_kind::object && !cap->slots_hold_objects)) { return false; }
				if (admission_builder::host_method_owner(cd, call.name_id)) { return true; }
				if (!script_method_in_chain(cd, call.name_id)) { return false; }
				if (!writer && writes_captured_object(*cap, cd, call.name, call.position)) { writer = cd; }
				return true;
			};
			const bool read_only = parallel_readonly_method(call.name), builtin = detail::findBuiltinEffect(call.name) != nullptr;
			bool answered = false;
			for (const class_definition* cd : reached_classes(*cap)) { answered = answers(cd) || answered; }
			if (!writer && (read_only || (answered && !builtin))) { continue; }
			// some class the value holds writes under the name, or a container may have it: the values the receiver names tell
			const auto* receiver = static_cast<const member_expr*>(call.site)->object.get();
			std::vector<script_value> named;
			bool mutates = false;
			writer = nullptr;
			if (call.operand && captured_part_values(call, receiver, *cap->source, named)) {
				std::vector<const class_definition*> classes;   // null: a value of no class
				for (const script_value& v : named) {
					if (names_nothing(v) || (script_value::is_math_index(v.raw_storage_index()) && detail::mathMethodReads(call.name))) { continue; }
					const class_definition* cd = instance_class(v);
					if (std::find(classes.begin(), classes.end(), cd) == classes.end()) { classes.push_back(cd); }
				}
				mutates = named.empty() && call.declared_kind == 2;
				for (const class_definition* cd : classes) { mutates = !answers(cd) || mutates; }
			} else {
				for (const class_definition* cd : captured_classes_declared(call, *cap)) { answers(cd); }
				// a reference to captured state is const: a run refuses what a container's builtin would write through its name or a member
				const expression* base = receiver;
				while (base->get_type() == node_type::member_expr) { base = static_cast<const member_expr*>(base)->object.get(); }
				const bool through_const_name = (!call.operand || call.alias_chain) && base->get_type() == node_type::identifier_expr;
				mutates = (builtin && call.declared_kind != 1 && !through_const_name) || (cap->host && !answered);
			}
			if (writer) {
				return usage("method '" + std::string(member_display_name(call.name)) + "' of '" + writer->get_name() + "' writes its object, and captured '" +
				             std::string(cap->entry->name) + "' is read-only (write a local copy, or the element)" + at());
			}
			if (mutates && !read_only) {
				return usage("method '" + std::string(member_display_name(call.name)) + "' may mutate captured state '" + std::string(cap->entry->name) + "'" + at());
			}
		}
		return {};
	}
	// The methods' captures are their own set: the same name is the body's capture in the region's enclosing scope and a method's in
	// its class's scope
	checked_result<void> classify_class_code(const admission_builder& code) {
		for (const auto& entry : code.adm.captures) {
			JAISCRIPT_TRY_ASSIGN(const found_name found, find_captured(entry));
			capture_use use(entry, /*in_method_scope*/ true);
			const auto capture_where = [&](const auto& holds) { return std::find_if(captures.begin(), captures.end(), [&](const auto& c) { return c.entry->name_id == entry.name_id && holds(c); }); };
			auto held = capture_where([](const auto& c) { return c.method_scope; });
			if (held != captures.end() && (!found.cell || held->cell != found.cell)) { return one_variable(entry.name); }
			// a generator the body draws from too is one on a worker: the statement takes one draw from it
			if (held == captures.end() && found.cell) { held = capture_where([&](const auto& c) { return c.kind == parallel_capture_kind::stream && c.cell == found.cell; }); }
			if (held != captures.end()) {
				use.join(*held);
				captures.erase(held);
			}
			auto classified = classify_and_add(entry, found, use);
			if (!classified) { return classified; }
		}
		// method_env holds what class code names, and what every called function does where the body stands apart
		const parallel_admission& class_code = code.adm;
		const auto called = [&](uint64_t id, const script_value* cell) { return graph_calls(eng, class_code, id, cell, false) || (body_apart && graph_calls(eng, *adm, id, cell, false)); };
		for (const auto& cap : captures) {
			if (cap.method_scope && !cap.entry->static_class_id && called(cap.entry->name_id, cap.cell)) { return one_variable(cap.entry->name); }
		}
		for (const auto* list : { &class_code.script_functions, &class_code.host_functions }) {
			for (const auto& callee : *list) {
				if (!callee.space_id && called(callee.name_id, cell_from(eng, callee.scopes.front(), callee.name_id))) { return usage(two_functions(symbol_text(callee.name_id))); }
			}
		}
		for (const auto& made : code.constructed_classes) {
			const script_value* const cell = program_cell(made.name_id);
			if (called(made.name_id, cell) || graph_calls(eng, *adm, made.name_id, cell, true) || graph_calls(eng, *adm, made.name_id, cell, false)) { return usage(two_functions(symbol_text(made.name_id))); }
		}
		return {};
	}
	// What refuses the region if it runs with what a trial admitted, as the captured values stand now (empty: nothing); the captures
	// stay the body's
	std::string refused_captures(const admission_builder& settled) {
		std::vector<resolved_capture> body_captures = captures;
		auto listed = state.last_captures;
		state.error_text.clear();
		auto judged = classify_class_code(settled);
		if (judged) { judged = check_captured_calls(settled.adm.captured_method_calls, true); }
		if (judged) { judged = refuse_written_reads(); }
		captures = std::move(body_captures);
		state.last_captures = std::move(listed);
		judged_capture = nullptr;
		if (judged) { return {}; }
		return state.error_text.empty() ? std::string(plan.prefix) + ": a captured name is out of reach" : state.error_text;
	}
	// The record makes room for one of every class it was to judge, so values that change classes in turn settle on one. The list is the
	// record's: a captured object of another class has a record of its own, which copies nothing for this one's code
	void rebuild(method_admission_cache& admissions) {
		plan.captured_reach = std::move(method_adm().captured_reach);
		admissions.drop(record);
		record = nullptr;
	}
	// The region starts again, the record built afresh
	checked_result<void> start_over(method_admission_cache& admissions) {
		rebuild(admissions);
		again = true;
		return {};
	}
	// ELEMENT METHODS (in-place statement): admitted at the barrier against the element
	// classes the proof found; their captures classify like the body's
	checked_result<void> admit_methods() {
		JAI_REGION_PHASE(methods);
		const std::vector<const class_definition*>& element_classes = proof.element_classes;
		auto& registry = engine_access::get_class_registry(eng);
		const uint64_t registry_key = engine_access::class_definition_epoch(eng) * 1000003u + registry.cpp_classes_.size() * 131u + registry.script_classes_.size();
		if (state.host_method_names_key != registry_key) {
			admission_builder lister(eng);
			state.host_method_names.clear();
			state.host_method_names_key = registry_key;
			lister.for_each_registered_class([&](const class_definition* cls) {
				std::vector<const class_definition*> chain{ cls };
				while (!chain.empty()) {
					const class_definition* level = chain.back();
					chain.pop_back();
					if (!level->is_script_class()) {
						for (const auto& [id, value] : level->method_values()) { state.host_method_names.insert(id); }
					}
					for (const auto& parent : level->get_parent_classes()) { if (parent) { chain.push_back(parent.get()); } }
				}
			});
		}
		state.faults.checkpoint("region.method_admission");
		const bool element_methods = plan.inplace && !element_classes.empty();
		// an index-written array's objects die on the worker that writes their slot: the declared element type, or each held value's
		std::vector<type_info_ptr> written_types;
		if (state.program_destructors_key != registry_key) {
			state.program_destructors = admission_builder(eng).any_program_destructor();
			state.program_destructors_key = registry_key;
		}
		const bool program_destructors = state.program_destructors;
		for (const auto& cap : captures) {
			if (!program_destructors || cap.kind != parallel_capture_kind::written) { continue; }
			const type_info_ptr declared = cap.source->get_type_info() ? cap.source->get_type_info()->element_type() : type_info_ptr(nullptr);
			if (declared && declared->base_type != script_value_type::jai_any_type) {
				written_types.push_back(declared);
				continue;
			}
			const script_array* held = cap.source->unchecked_array_node();
			for (size_t j = 0; j < held->size(); ++j) {
				const type_info_ptr t = held->get(j, &eng).deref().get_type_info();
				if (t && std::find(written_types.begin(), written_types.end(), t) == written_types.end()) { written_types.push_back(t); }
			}
		}
		// the statement's method admission of this class shape, kept while nothing it read changed: the element classes, the written
		// types, the class registry and the program's definitions
		if (!statement.method_admissions) { statement.method_admissions = std::make_shared<method_admission_cache>(); }
		auto* const admissions = static_cast<method_admission_cache*>(statement.method_admissions.get());
		std::vector<type_info*> written_raw;
		for (const auto& t : written_types) { written_raw.push_back(t.get()); }
		// a captured object's classes: their methods are pinned like a constructed object's (the record keys them after a null)
		for (const auto& cap : captures) {
			for (const class_definition* cd : cap.classes) {
				if (std::find(captured_classes.begin(), captured_classes.end(), cd) == captured_classes.end()) { captured_classes.push_back(cd); }
			}
		}
		std::vector<const class_definition*> record_classes = element_classes;
		if (!captured_classes.empty() || !held_classes.empty()) {
			record_classes.push_back(nullptr);
			record_classes.insert(record_classes.end(), captured_classes.begin(), captured_classes.end());
		}
		if (!held_classes.empty()) {
			record_classes.push_back(nullptr);
			record_classes.insert(record_classes.end(), held_classes.begin(), held_classes.end());
		}
		// whether a captured value holds an object of a class the record was not built for, which joins its list
		const auto reaches_more = [&] {
			auto& reach = method_adm().captured_reach;
			const size_t before = reach.size();
			for (const auto& cap : captures) {
				for (const auto* classes : { &cap.classes, &cap.contained_classes }) {
					for (const class_definition* cd : *classes) {
						if (std::find(reach.begin(), reach.end(), cd) == reach.end()) { reach.push_back(cd); }
					}
				}
			}
			return reach.size() != before;
		};
		record = admissions->find(record_classes, written_raw, registry_key, engine_access::definition_epoch(eng));
		if (record && (!admission_graph_current(eng, record->builder->adm) || reaches_more())) { rebuild(*admissions); }
		// what a trial captured kept it out, and may now stand
		if (record && std::any_of(method_adm().left_out.begin(), method_adm().left_out.end(), [this](const auto& trial) { return refused_captures(*trial).empty(); })) {
			rebuild(*admissions);
			plan.judge_trials = true;
		}
		const bool admitted_before = record != nullptr;
		if (!record) {
			record = &admissions->make(record_classes, written_raw, registry_key, engine_access::definition_epoch(eng), eng);
			record->builder->inplace_root = true;
			record->builder->prefix = plan.prefix;
			record->builder->host_names = &state.host_method_names;
			record->builder->captured_reach = std::move(plan.captured_reach);
			(void)reaches_more();
		}
		if (admitted_before && !record->ok) {
			return raise(record->code, record->message);
		}
		// a host call that can return an object hands the body a shared one, whose conversions and operators need their pins
		const bool host_objects = !adm->static_calls.empty() || std::any_of(adm->host_functions.begin(), adm->host_functions.end(), [&](const auto& f) {
			script_value_type scalar;
			return !engine_access::host_function_result(eng, std::string(engine_access::get_symbolizer(eng)->get_string(f.name_id)), scalar);
		});
		if (element_methods || !adm->constructions.empty() || !element_classes.empty() || !written_types.empty() ||
		    !adm->element_method_calls.empty() || !adm->element_reached_members.empty() || !captured_classes.empty() || !held_classes.empty() || host_objects) {
			if (!admitted_before) {
				admission_builder& builder = method_adm();
				builder.adm.element_method_calls = adm->element_method_calls;
				builder.adm.operator_uses = adm->operator_uses;
				builder.adm.constructions = adm->constructions;
				builder.captured_classes = captured_classes;
				builder.held_classes = held_classes;
				// an array proven as the range is (an index-written one, the sliced input) lists no classes of its own: its elements' joined the region's
				if (std::any_of(captures.begin(), captures.end(), [](const resolved_capture& cap) { return cap.slots_hold_objects || cap.sliced; })) {
					for (const class_definition* cd : builder.operator_classes(element_classes, /*host_calls*/ false)) {
						if (std::find(builder.captured_reach.begin(), builder.captured_reach.end(), cd) == builder.captured_reach.end()) { builder.captured_reach.push_back(cd); }
					}
				}
				builder.range_element_type = array_value.get_type_info() ? array_value.get_type_info()->element_type() : type_info_ptr(nullptr);
				builder.region_body = adm;
				builder.counted_variable = plan.counted_variable;
				// the methods' captures are their own set: the same name is the body's capture in the
				// region's enclosing scope and a method's in its class's scope
				const bool classes_admitted = builder.admit_region_classes(element_classes, element_methods, written_types, program_destructors);
				if (!classes_admitted) {
					record->ok = false;
					record->code = builder.adm.code;
					record->message = builder.adm.message;
					return raise(builder.adm.code, builder.adm.message);
				}
				std::vector<const class_definition*> object_classes = element_classes;
				object_classes.insert(object_classes.end(), builder.captured_reach.begin(), builder.captured_reach.end());
				std::function<std::string(const admission_builder&)> judge;
				if (plan.judge_trials) {
					judge = [this](const admission_builder& settled) { return refused_captures(settled); };
					admission_builder sure(builder);   // what the statement runs without a trial
					sure.finish_const_ref_touches();
					if (std::string refusal = judge(sure); !refusal.empty()) {
						admissions->drop(record);
						return raise(make_error_code(runtime_error_code::unsupported_operation), std::move(refusal));
					}
				}
				admit_region_extras(builder, *adm, element_classes, object_classes, element_methods, written_types, program_destructors, judge);
				builder.region_body = nullptr;
				builder.finish_const_ref_touches();
				record->ok = true;
			}
			if (auto classified = classify_class_code(method_adm()); !classified) { return refused_by_class_code(classified, *admissions); }
			if (reaches_more()) { return start_over(*admissions); }   // what the class code names holds objects of classes whose methods the record has not judged
		}
		if (auto checked = check_captured_calls(adm->captured_method_calls, false); !checked) { return checked; }
		if (auto checked = check_captured_calls(method_adm().adm.captured_method_calls, true); !checked) { return refused_by_class_code(checked, *admissions); }
		if (auto read = refuse_written_reads(); !read) { return refused_by_class_code(read, *admissions); }
		return {};
	}
	// What the class code captures refused the region: where part of that code is there by a trial, the region starts again and judges each
	checked_result<void> refused_by_class_code(checked_result<void> refusal, method_admission_cache& admissions) {
		if (plan.judge_trials || !method_adm().tried_code) { return refusal; }
		plan.judge_trials = true;
		return start_over(admissions);
	}

	// THREAD COUNT: the engine's count (the host's, else min(performance cores, hardware_concurrency - 1)), one context below
	// k_parallel_small_n, then the measured-cost cap.
	// THE PARTITION (results never depend on it): without a weight hint the elements go out in blocks of max(1, n / 8W)
	// consecutive elements, each block to whichever thread asks first (a thread claims its first block when it starts), so a
	// cost that varies along the range (a wall-heavy band of screen rows) or a busy core spreads over every worker instead of
	// holding the region on one; large n means blocks of hundreds, so no two workers write neighbouring scalars. A weight hint
	// keeps its contiguous cumulative split. `bounds` publishes the cumulative element counts per chunk (the elements each
	// worker ran, read at the join)
	void partition() {
		JAI_REGION_PHASE(partition);
		worker_count = eng.parallel_thread_count();
		if (worker_count < 1) { worker_count = 1; }
		if (worker_count > n) { worker_count = n; }
		if (n < k_parallel_small_n) { worker_count = 1; }
		budget = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(eng.execution_budget()));
		// The region runs inside the caller's entry: its workers arm what is left of that entry's budget, so the region ends with it
		if (const execution_backend* caller = engine_access::get_execution_backend(eng)) {
			const auto deadline = caller->execution_deadline();
			const auto now = std::chrono::steady_clock::now();
			if (deadline > now) { budget = std::min(budget, std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now)); }
		}
		++state.region_use_counter;
		worker_count = cap_workers_by_cost(worker_count, n, state, statement);
		state.faults.checkpoint("region.bounds");
		if (!plan.bounds.empty() && plan.bounds.size() >= 2 && worker_count > 1) {
			bounds = plan.bounds;                       // the caller's weighted partition
			worker_count = bounds.size() - 1;
			for (size_t k = 0; k < worker_count; ++k) { chunk_begin.push_back(bounds[k]); chunk_count.push_back(bounds[k + 1] - bounds[k]); }
		} else if (worker_count > 1) {
			schedule.block = std::max<size_t>(1, n / (8 * worker_count));
			schedule.n = n;
			schedule.blocks = (n + schedule.block - 1) / schedule.block;
			schedule.owner.assign(schedule.blocks, 0);
			schedule.next.store(0, std::memory_order_relaxed);
			bounds.assign(worker_count + 1, 0);
			for (size_t k = 0; k < worker_count; ++k) {
				chunk_begin.push_back(0);   // the first block it claims re-points the cursors
				chunk_count.push_back(k < schedule.blocks ? n : 0);   // the chunk loop's bound: the schedule ends it
			}
		} else {
			bounds = partition_flat(n, worker_count);
			chunk_begin.push_back(0); chunk_count.push_back(n);
		}
		state.faults.checkpoint("region.bounds_metadata");
		state.last_chunk_bounds = bounds;
		if (statement.bindings.size() < worker_count) {
			state.faults.checkpoint("region.worker_storage");
			state.workers.resize(std::max(state.workers.size(), worker_count));
			statement.bindings.resize(worker_count);
		}
		state.faults.checkpoint("region.context_storage");
		contexts.reserve(worker_count);
		guard.emplace(eng, state, statement, worker_count);
	}

	static void note_refused_arities(detail::parallel_method_pin& pin, const class_definition::refused_arities* refused) {
		if (!refused) { return; }
		pin.serial_arities = refused->serial | refused->unmarked;
		pin.unmarked_arities = refused->unmarked & ~refused->serial;
	}

	// Method pins: each worker gets a dispatcher copy per admitted element method, operator, host method, static, construction
	// and function the class code calls, all in its method sandbox
	checked_result<void> pin_methods(parallel_statement_binding& bound, size_t k) {
		admission_builder& builder = method_adm();
		parallel_worker_slot& slot = bound.worker;
		slot.callees_replaced = slot.callees_replaced || bound.pins_serial != 0;
		const auto body_reads = [this](uint64_t id) { return std::any_of(captures.begin(), captures.end(), [id](const auto& cap) { return cap.root_scope && cap.entry->name_id == id; }); };
		for (uint64_t id : bound.pinned_name_ids) { if (script_value* value = bound.method_env->get_own_value_ptr(id)) { *value = script_value(std::monostate{}, &eng); } }
		for (uint64_t id : bound.pinned_root_ids) { if (script_value* value = body_reads(id) ? nullptr : bound.root_env->get_own_value_ptr(id)) { *value = script_value(std::monostate{}, &eng); } }
		bound.pinned_name_ids.clear();
		bound.pinned_root_ids.clear();
		bound.pins_serial = 0;
		bound.method_pins.definition_env = bound.method_env;
		bound.method_pins.entries.clear();
		bound.method_pins.base_methods.clear();
		for (const auto& am : builder.admitted_methods) {
			state.faults.checkpoint("region.method_pin", k);
			if (am.base && bound.method_pins.find_base(am.base, am.base_method_id)) { continue; }   // for another class of the object
			const script_value shared_method = am.base ? am.base->get_method(am.base_method_id, false) : am.cls->get_method(am.name_id, false);
			const script_method_dispatch* src = shared_method.is_function()
				? shared_method.as_function().target<script_method_dispatch>() : nullptr;
			if (!src) {
				return usage("method '" + std::string(member_display_name(am.name)) + "' has no script dispatcher (internal)");
			}
			script_method_dispatch wd;
			wd.eng = src->eng;
			wd.cls = src->cls;
			wd.name_id = src->name_id;
			// The worker's method sandbox, not the class's defining scope: a method body's captured
			// reads resolve to this worker's provisioned copies (a borrowed string table read through
			// the live global copied the shared literal's handle across threads; safe mode too), and
			// not to the body's captures, which may be the caller's locals under the same names
			wd.definition_env = bound.method_env;
			detail::parallel_method_pin pin;
			pin.method_value = script_value::make_function(std::move(wd), &eng);
			pin.resolved = am.decl;
			pin.asks = !am.base && builder.asks(am.cls, am.name_id);
			if (am.base) { bound.method_pins.base_methods.push_back({ am.base, am.base_method_id, std::move(pin) }); }
			else { bound.method_pins.entries.push_back({ am.cls, am.name_id, std::move(pin) }); }
		}
		// Operators: a script operator's dispatcher in the worker's method sandbox (its overloads precompiled with the admitted
		// bodies), a C++ operator's worker copy with its arities
		bound.method_pins.operators.clear();
		bound.method_pins.refused_operators = builder.operator_refusals;
		bound.method_pins.refused_methods = builder.method_refusals;
		for (const auto& op : builder.operator_pins) {
			const script_value* shared_method = op.cls->method_ptr(op.name_id);
			if (!shared_method || !shared_method->is_function()) { continue; }
			detail::parallel_method_pin pin;
			if (op.script) {
				const script_method_dispatch* src = shared_method->as_function().target<script_method_dispatch>();
				if (!src) { continue; }
				script_method_dispatch wd;
				wd.eng = src->eng;
				wd.cls = src->cls;
				wd.name_id = src->name_id;
				wd.definition_env = bound.method_env;
				pin.method_value = script_value::make_function(std::move(wd), &eng);
			} else {
				pin.method_value = script_value::make_function(script_function(shared_method->as_function()), &eng);
				const class_definition* owner = op.owner ? op.owner : op.cls;
				if (const auto* overloads = owner->host_overloads(op.name_id)) {
					for (const auto& overload : *overloads) {
						if (!overload.is_const) { pin.mutating_arities |= overload.arity_bits(); }
					}
				}
				note_refused_arities(pin, owner->refused_method(op.name_id));
			}
			bound.method_pins.operators.push_back({ op.cls, op.name_id, std::move(pin) });
		}
		// Host methods and accessors: worker copies of the bound method values (a copy shares only the binding's own state)
		for (const auto& host : builder.host_pins) {
			state.faults.checkpoint("region.host_method_pin", k);
			const script_value shared_method = host.cls->get_method(host.name_id, false);
			if (!shared_method.is_function()) { continue; }
			detail::parallel_method_pin pin;
			pin.method_value = script_value::make_function(script_function(shared_method.as_function()), &eng);
			if (const auto* overloads = host.owner->host_overloads(host.name_id)) {
				for (const auto& overload : *overloads) {
					if (!overload.is_const) { pin.mutating_arities |= overload.arity_bits(); }
				}
			}
			note_refused_arities(pin, host.owner->refused_method(host.name_id));
			bound.method_pins.entries.push_back({ host.cls, host.name_id, std::move(pin) });
		}
		// a class's constructor value resolves to a worker-private one whose code reads the worker's method sandbox; a host class's to a copy
		const auto constructor_of = [&](const std::shared_ptr<class_definition>& cls) {
			if (!cls->is_script_class()) { return engine_access::make_parallel_host_function_copy(eng, cls->get_name()); }
			script_callable payload;
			payload.kind = script_callable::kind_type::constructor;
			payload.more().cls = cls;
			if (!std::static_pointer_cast<script_class_definition>(cls)->get_constructor_asts().empty()) { payload.more().definition_env = bound.method_env; }
			return script_value::make_function(script_callable_thunk{ &eng, std::move(payload) }, &eng);
		};
		bound.method_pins.statics.clear();
		for (const parallel_admission* source : std::initializer_list<const parallel_admission*>{ adm, &builder.adm }) {
			for (const auto& call : source->static_calls) {
				if (bound.method_pins.find_static(call.class_name_id, call.name_id)) { continue; }
				if (std::optional<script_value> pinned = namespace_enum_pin(eng, call.class_name_id, call.name_id)) {
					bound.method_pins.statics.push_back({ call.class_name_id, call.name_id, std::move(*pinned) });
					continue;
				}
				const auto& host_classes = engine_access::get_class_registry(eng).cpp_classes_;
				const auto host = host_classes.find(std::string(engine_access::get_symbolizer(eng)->get_string(call.class_name_id)));
				const script_value* entry = host == host_classes.end()
					? namespace_value_entry(eng, engine_access::get_symbolizer(eng)->get_string(call.class_name_id), engine_access::get_symbolizer(eng)->get_string(call.name_id)) : nullptr;
				if (host == host_classes.end() && !entry) {
					const std::string path = std::string(engine_access::get_symbolizer(eng)->get_string(call.class_name_id)) + "::" + std::string(engine_access::get_symbolizer(eng)->get_string(call.name_id));
					if (const auto made = admission_builder::constructor_class(eng, engine_access::symbolize(eng, path))) {
						bound.method_pins.statics.push_back({ call.class_name_id, call.name_id, constructor_of(made) });
					}
					continue;
				}
				if (entry && !entry->is_function()) {
					if (pinned_namespace_scalar(*entry)) { bound.method_pins.statics.push_back({ call.class_name_id, call.name_id, entry->deref().parallel_detached_copy(&eng) }); }
					continue;
				}
				const script_value shared_method = entry ? *entry : host->second->static_method_in_chain(call.name_id);
				if (!shared_method.is_function()) { continue; }
				// a namespace's overload set (a host class's constructors) hands each call one of its overloads' values: the worker
				// takes a copy whose overloads are its own, as a construction's pin does. An entry a library defined over the qualified
				// name (spider::response, the function beside the class) is no such set: its copy is the entry's
				script_value pinned(std::monostate{}, &eng);
				if (entry) {
					const std::string qualified = std::string(engine_access::get_symbolizer(eng)->get_string(call.class_name_id)) + "::" +
					                              std::string(engine_access::get_symbolizer(eng)->get_string(call.name_id));
					const script_value* registered = engine_access::get_global_environment(eng)->get_env_var_ptr(engine_access::symbolize(eng, qualified));
					if (registered && registered->deref().is_function() && &registered->deref().unchecked_as_function() == &entry->unchecked_as_function()) {
						pinned = engine_access::make_parallel_host_function_copy(eng, qualified);
					}
				}
				if (!pinned.is_function()) { pinned = script_value::make_function(script_function(shared_method.as_function()), &eng); }
				bound.method_pins.statics.push_back({ call.class_name_id, call.name_id, std::move(pinned) });
			}
			for (const auto& read : source->const_static_reads) {
				if (bound.method_pins.find_static(read.class_name_id, read.name_id)) { continue; }
				std::optional<script_value> constant = class_constant_value(eng, read.class_name_id, read.name_id);
				if (!constant) { continue; }   // declared again as no constant: read as any static is (stale_constants)
				bound.method_pins.statics.push_back({ read.class_name_id, read.name_id, std::move(*constant) });
			}
		}
		// Constructions: each class's own constructor value, its constructor and destructor bodies compiled below
		for (const auto& made : builder.constructed_classes) {
			state.faults.checkpoint("region.constructor_pin", k);
			bound.pinned_name_ids.push_back(made.name_id);
			bound.pinned_root_ids.push_back(made.name_id);
			script_value ctor = constructor_of(made.cls);
			if (!body_reads(made.name_id)) { bound.root_env->define(made.name_id, ctor); }
			bound.method_env->define(made.name_id, std::move(ctor));
		}
		// The functions and host functions class code calls, worker-private copies in the method sandbox; where the region's body stands
		// apart, the ones it reaches too, those it names itself in its own scope as well. One called as N::f is a static of its namespace
		for (const parallel_admission* calls : { static_cast<const parallel_admission*>(&builder.adm), adm }) {
			const bool of_region = calls == adm;
			for (const auto& callee : calls->script_functions) {
				const uint64_t name_id = callee.name_id;
				if (name_id == UINT64_MAX || (callee.space_id ? bound.method_pins.find_static(callee.space_id, name_id) != nullptr : of_region && !bound.body_apart)) { continue; }
				state.faults.checkpoint("region.method_function", k);
				script_value pinned = worker_callee(eng, bound, callee, of_region && !bound.body_apart ? bound.root_env : bound.method_env, /*stamped*/ false);
				if (callee.space_id) {
					bound.method_pins.statics.push_back({ callee.space_id, name_id, std::move(pinned), false, static_class_of(callee) });
					continue;
				}
				if (callee.in_body) { bound.root_env->define(name_id, pinned); }
				if (!callee.called) { continue; }
				bound.pinned_name_ids.push_back(name_id);
				bound.method_env->define(name_id, std::move(pinned));
			}
			for (const auto& callee : calls->host_functions) {
				if (!callee.called || (of_region && !bound.body_apart)) { continue; }
				bound.pinned_name_ids.push_back(callee.name_id);
				define_host_copy(eng, slot, *bound.method_env, callee.name_id);
			}
		}
		if (stands_in) {   // the loop is class code: a static its body calls by its bare name is found by the class
			for (const auto& callee : adm->script_functions) {
				class_definition* const cls = callee.in_body && !callee.space_id ? static_class_of(callee) : nullptr;
				const script_value* const pinned = cls && !detail::region_static(bound.method_pins, cls, callee.name_id) ? bound.root_env->get_own_value_ptr(callee.name_id) : nullptr;
				if (pinned) { bound.method_pins.statics.push_back({ builder.bare_static_space(cls, callee.name_id), callee.name_id, *pinned, false, cls }); }
			}
		}
		if (slot.vm) {   // a body's calls take in what they reach: every name and pin stands before the first one compiles
			for (const auto& copy : std::exchange(bound.uncompiled, {})) { slot.vm->precompile_parallel_function(*copy); }
			if (stands_in) {
				slot.vm->precompile_parallel_method(statement.chunk_wrapper, adm->body_class, detail::worker_operand_class(*bound.chunk_payload.this_obj()), bound.root_env.get());
			}
			for (const auto& am : builder.admitted_methods) {
				const detail::parallel_method_pin& pin = am.base ? *bound.method_pins.find_base(am.base, am.base_method_id) : *bound.method_pins.find(am.cls, am.name_id);
				slot.vm->precompile_parallel_method(am.decl, pin.method_value.as_function().target<script_method_dispatch>()->cls.get(), am.cls);
				slot.vm->plan_worker_method_entry(pin);
			}
			for (const auto& [cls, body] : builder.admitted_bodies) { slot.vm->precompile_parallel_method(body, cls, cls); }
			for (const auto& op : bound.method_pins.operators) { slot.vm->plan_worker_method_entry(op.pin); }
			for (const auto& [level, ctor] : builder.admitted_constructors) { slot.vm->precompile_parallel_constructor(level, ctor, bound.method_env); }
			for (const auto& expr : builder.admitted_expressions) { slot.vm->precompile_parallel_expression(expr); }
			slot.vm->prefold_parallel_reads(engine_access::fold_epoch(eng));
		}
		bound.pins_serial = record->serial;
		return {};
	}
	// A class constant the statement was admitted reading that its class, declared again, no longer holds as one: the body reads it as
	// it reads any static, each worker a copy as of the statement
	checked_result<void> stale_constant_reads(admission_builder& builder, std::vector<parallel_method_pin_table::static_entry>& out) {
		for (const parallel_admission* source : std::initializer_list<const parallel_admission*>{ adm, &builder.adm }) {
			for (const auto& read : source->const_static_reads) {
				if (class_constant_value(eng, read.class_name_id, read.name_id)) [[likely]] { continue; }
				const std::string name = std::string(engine_access::get_symbolizer(eng)->get_string(read.class_name_id)) + "::" +
				                         std::string(engine_access::get_symbolizer(eng)->get_string(read.name_id));
				const auto cls = engine_access::get_class_definition(eng, std::string(engine_access::get_symbolizer(eng)->get_string(read.class_name_id)));
				class_definition* owner = nullptr;
				const script_value* field = cls ? cls->find_static_field_in_chain(read.name_id, &owner) : nullptr;
				if (!field) { return usage("captured name '" + name + "' is not defined at the region barrier"); }
				try {
					out.push_back({ read.class_name_id, read.name_id, field->deref().parallel_detached_copy(&eng), true, owner });
				} catch (const std::exception& e) {
					return usage("captured name '" + name + "': " + e.what());
				}
			}
		}
		return {};
	}
	const resolved_capture* stands_in = nullptr;   // the object the region's body stands in, where the chunk loop runs as a method of it
	// The arguments of the chunk loop's own: the loop variables, or the counted form's, or none for a walk, the chunk's size and the counted form's step
	size_t loop_arguments() const { return plan.counted ? 3 : walks() ? 1 : containers.size() + 1; }
	// The loop a worker's chunk runs. What the region's own body reads by name comes to a vm worker's as one of its last parameters, which the body finds in its
	// frame, as the plain loop's does: a number and a math value as itself, unless the body binds a reference to it, anything else by reference. A name whose type
	// is not what an earlier region's was is a var& from then on. A body in a class's code that uses its object runs as a method of it
	void settle_chunk_loop() {
		stands_in = nullptr;
		if (!plan.loop) { return; }   // a transform's and a reduction's was made with the statement
		const size_t own = loop_arguments();
		const bool by_slot = plan.loop->chunk_mode == 1 && eng.get_backend_type() == backend_type::vm;
		const std::vector<parameter>* const made = statement.chunk_wrapper ? &statement.chunk_wrapper->parameters : nullptr;
		const auto made_for = [&](const resolved_capture& cap) {
			return made && cap.place < made->size() && (*made)[cap.place].symbol_id == cap.entry->name_id ? &(*made)[cap.place] : nullptr;
		};
		const auto fits = [](const parameter* value, const resolved_capture& cap) { return value && (value->declared_var() || value->type.get() == cap.source->get_type_info().get()); };
		size_t places = own;
		bool stands = made != nullptr;
		for (resolved_capture& cap : captures) {
			if (!by_slot || !cap.in_body || !cap.root_scope || cap.entry->static_class_id || !cap.entry->unqualified_use) { continue; }
			if (cap.source->is_map() && cap.source->as_map().enum_values()) { continue; }   // an enum is walked by its own name (detail::range_name), which no local is
			cap.place = places++;
			stands = stands && fits(made_for(cap), cap);
			if (adm->body_class && cap.entry->name_id == engine_access::get_symbolizer(eng)->get_this_id()) { stands_in = &cap; }
		}
		if (stands && made->size() == places) { return; }
		std::unordered_set<uint64_t> referenced;   // names the body binds a reference to
		detail::body_walker walker;
		walker.symbolizer = engine_access::get_symbolizer(eng);
		walker.on_variable = [&referenced](const variable_decl& decl) {
			if (decl.type && decl.type->is_reference() && decl.initializer && decl.initializer->get_type() == node_type::identifier_expr) {
				referenced.insert(static_cast<const identifier_expr*>(decl.initializer.get())->symbol_id);
			}
		};
		walker.stmt(adm->script_functions.front().fn->body);
		std::vector<parameter> captured;
		for (const resolved_capture& cap : captures) {
			if (cap.place == SIZE_MAX) { continue; }
			const parameter* const before = made_for(cap);
			if (fits(before, cap)) {
				captured.push_back(*before);
				continue;
			}
			const type_info_ptr held = cap.source->get_type_info();
			parameter& value = captured.emplace_back(before || !held || var_slot(held.get()) ? type_info_ptr(engine_access::get_type_info_any(eng)) : held, "\x01" + std::string(cap.entry->name), /*reference*/ true);   // unspellable_name: debug::locals would copy what other workers write
			value.symbol_id = cap.entry->name_id;
			const script_value_type kind = value.type->is_enum ? script_value_type::jai_any_type : value.type->base_type;
			const bool number = kind == script_value_type::jai_int_type || kind == script_value_type::jai_float_type || kind == script_value_type::jai_bool_type || kind == script_value_type::jai_char_type;
			value.is_reference = !(number || detail::math::is_vec_type(kind)) || referenced.count(value.symbol_id);
		}
		for (auto& bound : statement.bindings) { bound.reset(); }
		statement.chunk_wrapper = build_chunk_wrapper(eng, plan.loop, *adm, walked_element_type(containers.front()).get(), captured, stands_in != nullptr);
	}
	// A captured value as the chunk loop's parameter takes it: a reference parameter a reference, or the object a host call hands it
	script_value chunk_argument(const parameter& taken, const script_value& value) {
		if (!taken.is_reference || value.is_reference() || value.raw_storage_index() == script_value::TYPEID_OBJECT) { return value; }
		return script_value::make_cell_reference(script_value(value), &eng);
	}
	checked_result<void> provision_slots() {
		JAI_REGION_PHASE(slots);
		std::unordered_map<uint64_t, uint64_t>& snapshot_validated = state.snapshot_validated;
		snapshot_validated.clear();
		script_value& range = boxed_range.is_array() ? boxed_range : const_cast<script_value&>(array_value);
		element_type = array_value.get_type_info().get() ? array_value.get_type_info()->element_type() : type_info_ptr(nullptr);
		if (type_info* t = array_value.get_type_info().get()) { value_types.push_back(t); }
		state.faults.checkpoint("region.type_metadata");
		value_types.insert(value_types.end(), proof.tags.begin(), proof.tags.end());   // subclass slots carry their own tags
		value_types.insert(value_types.end(), zip_tags.begin(), zip_tags.end());
		for (size_t j = 1; j < containers.size(); ++j) {
			const script_value& zv = containers[j].is_reference() ? containers[j].deref() : containers[j];
			if (type_info* t = zv.get_type_info().get()) { value_types.push_back(t); }
		}
		admission_builder& builder = method_adm();
		// a random's stream is its element's, and what stood under a shared key leaves with its element
		const bool by_element = !shared_keys.empty() || std::any_of(captures.begin(), captures.end(), [](const resolved_capture& cap) { return cap.kind == parallel_capture_kind::stream; });
		std::vector<parallel_method_pin_table::static_entry> stale_constants;
		if (auto stale = stale_constant_reads(builder, stale_constants); !stale) { return stale; }
		for (size_t k = 0; k < worker_count; ++k) {
			std::unique_ptr<parallel_worker_slot>& slot = state.workers[k];
			std::unique_ptr<parallel_statement_binding>& bound = statement.bindings[k];
			state.faults.checkpoint("region.worker_slot", k);
			if (!slot) { slot = make_worker(eng); }
			const uint64_t class_epoch = engine_access::class_definition_epoch(eng);
			const bool kept_binding = bound && bound->body_apart == body_apart && bound->class_epoch == class_epoch;
			if (!kept_binding) {
				bound = std::make_unique<parallel_statement_binding>(*slot, body_apart, class_epoch);
				++state.bindings_built;
			}
			enter_worker(eng, *bound, budget);
			if (!kept_binding) { provision_binding(eng, statement, *bound, stands_in != nullptr); }
#ifdef JAISCRIPT_VM_PROFILE
			if (plan.prof) { ++(kept_binding ? plan.prof->slot_resets : plan.prof->slot_provisions); }
#endif
			restamp_alias_proofs(eng, *bound);
			if (slot->vm) { slot->vm->parallel_region_alone(worker_count == 1); }
			slot->begin = chunk_begin[k];
			slot->count = chunk_count[k];
			const bool elements_told = by_element || slot->limits.memory_armed(), steps_tell = slot->vm && walks();
			slot->sched = parallel_schedule_cursor{ .schedule = schedule.blocks ? &schedule : nullptr, .worker = static_cast<uint32_t>(k), .block_end = slot->begin + slot->count,
			                                        .one_element = elements_told && !steps_tell, .noted = elements_told && steps_tell };
			slot->shared_keys = shared_keys.empty() ? nullptr : &shared_keys;
			slot->view.arrays = &arrays;
			slot->cursors.clear();
			// ONE cursor reference per zipped array per chunk, minted here (the array's counts are
			// main-thread facts: range_cursor) and re-pointed per element by the worker's
			// chunk loop: a by-ref loop variable binds it, a by-value one copies through it exactly
			// as it would the element (normalization made every element exclusive, so those copies
			// touch no cross-thread counts). An admitted body cannot retain it past its iteration
			// (no lambdas, no 'new', stores deref, captured state is read-only, the result is discarded).
			state.faults.checkpoint("region.cursor_storage", k);
			slot->counted.reset();
			if (plan.counted) { slot->counted = *plan.counted; }
			const auto walks_const = [this](size_t j) { return plan.at && j < plan.at->const_loops.size() && plan.at->const_loops[j]; };
			// a worker reaches elements an array keeps inline through its own node over them: the views of them it makes are its own
			const auto cursor_over = [&](script_value& array, const type_info_ptr& type) {
				script_value reached = array.unchecked_array_node()->is_inline() ? array.worker_node(slot->view, &eng) : array;
				script_value& cursor = slot->cursors.emplace_back(script_value::make_element_reference(reached.unchecked_get_array_storage(), slot->begin, &eng, type));
				cursor.get_reference_holder()->range_cursor = true;
				cursor.get_reference_holder()->const_view = walks_const(slot->cursors.size() - 1);
			};
			if (slot->count > 0 && walks()) {
				slot->cursors.push_back(range.worker_node(slot->view, &eng));
				slot->cursors.back().unchecked_get_array_storage()->const_walk = walks_const(0);
			} else if (slot->count > 0 && !plan.counted) {
				cursor_over(range, element_type);
				for (size_t j = 0; j < zip_nodes.size(); ++j) {
					script_value& zc = containers[j + 1].is_reference() ? containers[j + 1].deref() : containers[j + 1];
					cursor_over(zc, zc.get_type_info().get() ? zc.get_type_info()->element_type() : type_info_ptr(nullptr));
				}
			}
			// Argument storage also belongs to the region guard. Build it before fan-out so an
			// allocation failure cannot escape the worker's entry and be swallowed by the pool.
			slot->call_args.clear();
			state.faults.checkpoint("region.worker_arguments", k);
			slot->call_args.reserve(statement.chunk_wrapper->parameters.size());
			if (plan.counted) { slot->call_args.emplace_back(static_cast<script_int>(0), &eng); }   // the chunk's by-value variable
			else if (!walks()) { slot->call_args.assign(slot->cursors.begin(), slot->cursors.end()); }
			slot->call_args.emplace_back(static_cast<script_int>(slot->count), &eng);
			if (plan.counted) { slot->call_args.emplace_back(static_cast<script_int>(plan.counted->step), &eng); }
			if (plan.loop) { slot->call_args.resize(statement.chunk_wrapper->parameters.size(), script_value(std::monostate{}, &eng)); }   // the captured values, as they are made

			// Provision the captured reads into THIS worker's root env (single-threaded, charged
			// to the enclosing execute): scalars copy, strings/snapshots detach OR reuse the slot's
			// cross-region cache (content-proven against the live source), borrows mint the
			// zero-copy view. Defines are per call and nulled at the join.
			bound->capture_name_ids.clear();
			std::vector<parallel_method_pin_table::static_entry> static_captures;
			for (auto& cap : captures) {
				state.faults.checkpoint("region.capture_value", k);
				script_value provisioned(std::monostate{}, &eng);
				try {
					if (cap.slots_of != UINT64_MAX) { provisioned = *bound->root_env->get_own_value_ptr(cap.slots_of); }   // the array's first name stands ahead (refuse_written_reads)
					else switch (cap.kind == parallel_capture_kind::snapshot && !arrays.written_keys.empty() ? parallel_capture_kind::object : cap.kind) {   // a view withholds them
					case parallel_capture_kind::scalar:
						provisioned = *cap.source;
						break;
					case parallel_capture_kind::string:
					case parallel_capture_kind::snapshot:
						provision_snapshot_capture(*bound, cap.cache_key(), *cap.source, eng,
						                           value_types, provisioned,
						                           state.region_use_counter, snapshot_validated
#ifdef JAISCRIPT_VM_PROFILE
						                           , plan.prof, cap.entry->name
#endif
						                           );
						break;
					case parallel_capture_kind::borrow:
						if (type_info* t = cap.source->get_type_info().get()) { value_types.push_back(t); }
						provisioned = script_value::make_parallel_borrow(*cap.source, &eng);
						break;
					case parallel_capture_kind::object:
						provisioned = cap.host ? cap.source->parallel_host_view() : cap.source->parallel_detached_copy(&eng, &value_types, &slot->view);
						break;
					case parallel_capture_kind::stream: {
						provisioned = stdlib::random_detail::region_copy(*cap.source, &eng, &slot->sched, 0).parallel_host_view();
						class_instance* const view = provisioned.get_object_holder()->unchecked_instance();
						const auto program = cap.source->get_object_holder();
						view->stand_for(program->is_instance() ? program->unchecked_instance()->program_instance() : view);   // as a map's key it is the program's
						view->region_tag(state.region_serial);   // the worker's own copy takes its draws
						cap.stream_copies.emplace_back(provisioned, &slot->sched);
						break;
					}
					case parallel_capture_kind::written:
					case parallel_capture_kind::in_place:
						if (type_info* t = cap.source->get_type_info().get()) { value_types.push_back(t); }
						provisioned = cap.source->worker_node(slot->view, &eng);
						break;
					}
				} catch (const std::exception& e) {
					return usage("captured name '" + std::string(cap.entry->name) + "': " + e.what());
				}
				if (&cap == stands_in) { bound->chunk_payload.more().this_obj = provisioned; }
				if (cap.place != SIZE_MAX) { slot->call_args[cap.place] = chunk_argument(statement.chunk_wrapper->parameters[cap.place], provisioned); }
				if (cap.entry->static_class_id) {   // read through the class: the worker's static reads find it among the pins
					static_captures.push_back({ cap.entry->static_class_id, cap.entry->static_member_id, std::move(provisioned), true, static_field_owner(*cap.entry) });
					continue;
				}
				state.faults.checkpoint("region.capture_track", k);
				bound->capture_name_ids.push_back(cap.entry->name_id);
				state.faults.checkpoint("region.capture_publish", k);
				if (cap.root_scope) { bound->root_env->define(cap.entry->name_id, provisioned); }
				if (cap.method_scope) { bound->method_env->define(cap.entry->name_id, std::move(provisioned)); }
			}
			slot->backend->set_parallel_method_pins(&bound->method_pins);
			// A kept binding keeps the pins of the record it last ran under (a capture of one of their names provisions over them: rebuild)
			bool keep_pins = bound->pins_serial == record->serial;
			for (uint64_t id : bound->capture_name_ids) {
				keep_pins = keep_pins && std::find(bound->pinned_name_ids.begin(), bound->pinned_name_ids.end(), id) == bound->pinned_name_ids.end();
			}
#ifdef JAISCRIPT_VM_PROFILE
			if (plan.prof) { ++(keep_pins ? plan.prof->pins_kept : plan.prof->pins_built); }
#endif
			if (keep_pins) {
				if (slot->vm) { slot->vm->prefold_parallel_reads(engine_access::fold_epoch(eng)); }
			} else if (auto pinned = pin_methods(*bound, k); !pinned) {
				return pinned;
			}
			if (std::exchange(slot->callees_replaced, false)) {
				bound->method_pins.field_notes.clear();   // a step of code that goes may leave its address to another
				if (slot->vm) { slot->vm->forget_worker_callees(); }
			}
			for (const auto& stale : stale_constants) {
				static_captures.push_back({ stale.class_name_id, stale.name_id, stale.value.parallel_detached_copy(&eng), true, stale.owner });
			}
			auto& statics = bound->method_pins.statics;
			bool cells_moved = !keep_pins;
			for (auto& field : static_captures) {
				auto kept = std::find_if(statics.begin(), statics.end(), [&field](const auto& s) { return s.class_name_id == field.class_name_id && s.name_id == field.name_id; });
				if (kept != statics.end()) {
					kept->value = std::move(field.value);
					kept->owner = field.owner;
				} else {
					statics.push_back(std::move(field));
					cells_moved = true;
				}
			}
			if (cells_moved) { slot->env_epoch_sink->program_scope_changed(slot->env_epoch_sink->next_env_serial()); }   // what the worker's code keeps of C::n and ns::f
			for (auto& pinned_static : statics) {   // a pinned static of a class with non-public members: the worker's read checks access
				const auto cls = engine_access::get_class_definition(eng, std::string(engine_access::get_symbolizer(eng)->get_string(pinned_static.class_name_id)));
				pinned_static.access_class = cls && cls->chain_has_nonpublic() ? cls.get() : nullptr;
			}
			const bool pinned = !bound->method_pins.entries.empty() || !bound->method_pins.statics.empty() || !bound->method_pins.operators.empty() ||
			                    !bound->method_pins.refused_operators.empty() || !bound->method_pins.refused_methods.empty() || !builder.constructed_classes.empty() ||
			                    !builder.destructor_levels.empty();
			slot->backend->set_parallel_method_pins(pinned ? &bound->method_pins : nullptr);
			contexts.push_back(slot.get());
		}
		return {};
	}

	// PRE-WARM: every type shape a worker can mint, interned before the tables freeze; STREAMS: one draw from each captured random
	// seeds every worker's copy of it, so a region's draws, and the generator after it, are the same at every worker count
	void prewarm() {
		JAI_REGION_PHASE(prewarm);
		state.faults.checkpoint("region.prewarm");
		admission_builder& builder = method_adm();
		std::vector<type_info*>& seed = statement.seed_scratch;
		seed.assign(adm->referenced_types.begin(), adm->referenced_types.end());
		if (plan.extra_seed_adm) { seed.insert(seed.end(), plan.extra_seed_adm->referenced_types.begin(), plan.extra_seed_adm->referenced_types.end()); }
		seed.insert(seed.end(), value_types.begin(), value_types.end());
		seed.push_back(array_value.get_type_info().get());
		seed.push_back(element_type.get());
		for (const class_definition* cd : proof.element_classes) { seed.push_back(cd->get_type_info().get()); }
		std::vector<class_definition*>& made = statement.made_scratch;   // every class a chunk can construct, copy or destroy
		made.clear();
		for (const auto& c : builder.constructed_classes) { made.push_back(c.cls.get()); }
		for (const class_definition* cd : builder.destructor_levels) { made.push_back(const_cast<class_definition*>(cd)); }
		for (const class_definition* cd : proof.element_classes) { made.push_back(const_cast<class_definition*>(cd)); }
		for (const class_definition* cd : captured_classes) { made.push_back(const_cast<class_definition*>(cd)); }
		for (const class_definition* cd : builder.object_classes) { made.push_back(const_cast<class_definition*>(cd)); }
		// a C++ call can hand a chunk an object of any bound class (a result, a method's receiver)
		if (!adm->host_functions.empty() || !builder.adm.host_functions.empty() || !builder.host_pins.empty() ||
		    !adm->static_calls.empty() || !builder.adm.static_calls.empty()) {
			builder.for_each_registered_class([&](const class_definition* cd) { made.push_back(const_cast<class_definition*>(cd)); });
		}
		if (adm->names_any_class || builder.adm.names_any_class) {
			for (const auto& entry : engine_access::get_class_registry(eng).script_classes_) { if (entry.second) { made.push_back(entry.second.get()); } }
		}
		for (class_definition* cd : made) {
			prime_construction_memos(*cd);
			engine_access::prewarm_handle_type(eng, *cd);   // a host call hands a chunk the object as a handle of its class
			seed.push_back(cd->get_type_info().get());
		}
		prime_library_classes_lanes_make(eng, state);
		// a builtin, a host call or a literal mints its container's type where it runs: every one it can mint, whatever the body says
		const std::vector<type_info*>& minted = lane_minted_types(eng, state);
		seed.insert(seed.end(), minted.begin(), minted.end());
		const uint64_t class_epoch = engine_access::class_definition_epoch(eng), layout = *engine_access::layout_generation(eng);
		const size_t class_count = engine_access::get_class_registry(eng).script_classes_.size();
		if (statement.member_seed_epoch != class_epoch || statement.member_seed_layout != layout || statement.member_seed_classes != class_count || statement.member_seed_members != adm->element_reached_members ||
		    statement.member_seed_method_members != builder.adm.element_reached_members) {
			assert(!engine_access::parallel_region_active(eng) && "a lane writes a statement's member seed");
			statement.member_seed.clear();
			seed_classes_by_member(eng, adm->element_reached_members, statement.member_seed);
			seed_classes_by_member(eng, builder.adm.element_reached_members, statement.member_seed);
			statement.member_seed_members = adm->element_reached_members;
			statement.member_seed_method_members = builder.adm.element_reached_members;
			statement.member_seed_epoch = class_epoch; statement.member_seed_layout = layout; statement.member_seed_classes = class_count;
		}
		seed.insert(seed.end(), statement.member_seed.begin(), statement.member_seed.end());
		// the same seed over the same interner, symbols and classes interns nothing new: the last region's prewarm stands
		const size_t types = engine_access::interned_type_count(eng), symbols = engine_access::get_symbolizer(eng)->size(), classes = engine_access::get_class_registry(eng).script_classes_.size();
		if (seed != statement.prewarm_seed || types != statement.prewarm_types || symbols != statement.prewarm_symbols || classes != statement.prewarm_classes) {
			prewarm_region_types(eng, seed);
			statement.prewarm_seed.swap(seed);
			statement.prewarm_types = engine_access::interned_type_count(eng);
			statement.prewarm_symbols = engine_access::get_symbolizer(eng)->size();
			statement.prewarm_classes = engine_access::get_class_registry(eng).script_classes_.size();
		}
		for (resolved_capture& cap : captures) {
			if (cap.kind != parallel_capture_kind::stream) { continue; }
			const uint64_t stream_seed = stdlib::random_detail::draw_region_seed(*cap.source);
			for (auto& [copy, place] : cap.stream_copies) { stdlib::random_detail::begin_region(copy, place, stream_seed); }
			cap.stream_copies.clear();
		}
	}

	// REGION: pinned pool workers for chunks 1..W-1 (submit_to fixes each chunk's thread so
	// the limits table can be built before fan-out), the calling thread runs chunk 0. The pool
	// is built once per engine at the engine's worker count (calibrated then).
	void fan_out_and_join() {
		JAI_REGION_PHASE(fan_out);
		// the profiler: each worker samples under the region's calling path while the engine profiles, and lets go of its state once not
		const bool profiling = eng.profile();
		bool profile_touch = profiling;
		const uint64_t profile_generation = engine_access::profile_generation(eng);
		for (size_t k = 0; k < worker_count && !profile_touch; ++k) { profile_touch = contexts[k]->profile_generation != profile_generation; }
		std::vector<detail::profile_frame_key> profile_path;
		int64_t profile_region_t0 = 0;
		if (profile_touch) [[unlikely]] {
			if (profiling) {
				if (execution_backend* calling = engine_access::calling_backend(eng)) { calling->profile_path(profile_path); }
				profile_region_t0 = detail::profile_clock_now();
			}
			for (size_t k = 0; k < worker_count; ++k) {
				engine_access::profile_worker(eng, *contexts[k]->backend, contexts[k]->profile, contexts[k]->profile_generation, profile_path);
			}
		}
		auto& table = guard->table;
		table.refused_conversions = &method_adm().refused_conversions;
		table.arrays = &arrays;
		table.handle_objects = &handle_objects;
		table.handle_table = &handle_table;
		table.walked_handles = walked_handles;
		state.faults.checkpoint("region.table_entry", 0);
		table.entries.push_back({ std::this_thread::get_id(), &contexts[0]->limits, &contexts[0]->births, contexts[0]->backend.get(), &contexts[0]->bound->method_env,
		                          &contexts[0]->deferred_reports, &contexts[0]->pending_script_layers, &contexts[0]->deferred_releases, &contexts[0]->sched,
		                          &contexts[0]->borrows });
		refresh_format_aliases(*contexts[0]);
		table.entries.back().format_aliases = &contexts[0]->format_aliases;
		table.entries.back().deferred_outputs = &contexts[0]->deferred_outputs;
		table.entries.back().block_pools = &engine_access::block_pools(eng);
		table.entries.back().release = &contexts[0]->release;
		table.entries.back().keyed_maps = &contexts[0]->keyed_maps;
		if (worker_count > 1) {
			const size_t pool_workers_needed = worker_count - 1;
			if (!state.pool || state.pool->worker_count() < pool_workers_needed) {
				const auto build_start = std::chrono::steady_clock::now();
				state.faults.checkpoint("region.pool_create");
				state.pool = detail::thread_pool_access::make(
					std::max(pool_workers_needed, eng.parallel_thread_count() > 1 ? eng.parallel_thread_count() - 1 : size_t(1)), &state.faults,
					thread_pool::fast_threads);
				state.pool->spin_budget_ns(static_cast<int64_t>(state.spindown_us) * 1000);
				guard->pending_pool = state.pool.get();
				calibrate_pool_overhead(state);
				guard->pending_pool = nullptr;   // calibration joined each completed batch
				// Starting threads is the engine's cost, not the script's: an oversubscribed host can take seconds, so the
				// execution budget (the caller's deadline and the workers' armed ones) does not count it
				const auto built_in = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - build_start);
				eng.time().extend_execution_deadline(built_in);
				for (size_t k = 0; k < worker_count; ++k) { contexts[k]->backend->extend_execution_deadline(built_in); }
			}
			if (state.worker_ticket_count < state.pool->worker_count()) {   // after a rebuild: the old pool's threads are joined
				state.faults.checkpoint("region.ticket_storage");
				state.worker_tickets = std::make_unique<std::atomic<uint64_t>[]>(state.pool->worker_count());
				state.worker_ticket_count = state.pool->worker_count();
			}
			for (size_t k = 1; k < worker_count; ++k) {
				state.faults.checkpoint("region.table_entry", k);
				table.entries.push_back({ detail::thread_pool_access::worker_thread_id(*state.pool, k - 1), &contexts[k]->limits, &contexts[k]->births,
				                          contexts[k]->backend.get(), &contexts[k]->bound->method_env, &contexts[k]->deferred_reports,
				                          &contexts[k]->pending_script_layers, &contexts[k]->deferred_releases, &contexts[k]->sched, &contexts[k]->borrows });
				refresh_format_aliases(*contexts[k]);
				table.entries.back().format_aliases = &contexts[k]->format_aliases;
				table.entries.back().deferred_outputs = &contexts[k]->deferred_outputs;
				table.entries.back().block_pools = &contexts[k]->block_pools;
				table.entries.back().release = &contexts[k]->release;
				table.entries.back().keyed_maps = &contexts[k]->keyed_maps;
			}
		}
		guard->prepared = true;
#ifndef NDEBUG
		read_at_fork = read_contents(worker_count > 1 ? static_cast<uint32_t>(state.region_token + 1) : 0);   // a lane alone may count anywhere
#endif
		// The interner freezes: it is not thread-safe (a miss asserts in Debug, the tripwire)
		guard->activate();
		auto& region_tasks = state.region_tasks;
		region_tasks.clear();
		state.faults.checkpoint("region.tasks_reserve");
		region_tasks.reserve(worker_count > 1 ? worker_count - 1 : 0);
		const uint64_t token = ++state.region_token << 2;
		for (size_t k = 1; k < worker_count; ++k) {
			parallel_worker_slot* ctx = contexts[k];
			engine* eng_ptr = &eng;
			std::atomic<uint64_t>* ticket = &state.worker_tickets[k - 1];
			std::atomic<bool>* joiner_waiting = &state.joiner_waiting;
			state.faults.checkpoint("region.task_build", k);
			ticket->store(token, std::memory_order_relaxed);
			region_tasks.emplace_back(k - 1, [ticket, token, joiner_waiting, ctx, eng_ptr] { run_ticketed_chunk(*ticket, token, *joiner_waiting, *ctx, *eng_ptr); });
		}
		if (!region_tasks.empty()) {
			guard->token = token;
			guard->shared_blocks = schedule.blocks != 0;
			guard->tickets_out = region_tasks.size();   // BEFORE a possibly partial submission: the join revokes what never started
			detail::thread_pool_access::submit_pinned_batch(*state.pool, region_tasks.data(), region_tasks.size(), &state.faults);
			guard->join_spin_ns = detail::thread_pool_access::join_spin_ns(*state.pool);
		}
		const auto main_chunk_t0 = std::chrono::steady_clock::now();
		run_worker_chunk(*contexts[0], eng);
		note_region_cost(statement, main_chunk_t0, schedule.blocks ? contexts[0]->sched.ran : bounds[1] - bounds[0]);
		const int64_t profile_join_t0 = profiling ? detail::profile_clock_now() : 0;
		guard->join(true);
		if (profiling) [[unlikely]] {
			const int64_t now = detail::profile_clock_now();
			engine_access::profile_region_done(eng, detail::profile_ticks_to_ns(now - profile_region_t0), detail::profile_ticks_to_ns(now - profile_join_t0), profile_path);
		}
		if (schedule.blocks) {
			for (size_t k = 0; k < worker_count; ++k) { bounds[k + 1] = bounds[k] + (k < contexts.size() ? contexts[k]->sched.ran : 0); }
			state.last_chunk_bounds = bounds;
		}
	}

	// JOIN: what the chunks deferred runs on the calling thread in element order, memory rolls up, and iteration order picks the
	// error a region reports
	checked_result<void> drain() {
		JAI_REGION_PHASE(drain);
		guard->restore();   // registration below can allocate or throw
		drain_pending_instances(state, contexts);   // chunk-created instances join the class registries now, unlocked, in element order
		assert(read_contents() == read_at_fork && "a lane wrote a captured value or an array the loop only reads, or changed the size of one it writes");
#ifndef NDEBUG
		for (const lane_array& lanes : lane_arrays()) {   // asserts that no map in one keeps a worker's copy for a key
			if (lanes.written && elements_of(*lanes.source->unchecked_array_node())) { content_digest(*lanes.source, arrays, true, k_elements_own); }
		}
#endif
		guard->let_go();   // ahead of the script a deferred destructor or handler runs, which may change any array
		// A shared object a worker stored where the caller sees it (an element, out[i], an output) leaves the region as its handle, held by value as a copy
		if (std::any_of(contexts.begin(), contexts.end(), [](const parallel_worker_slot* ctx) { return !ctx->borrows.records.empty(); })) {
			std::unordered_set<const void*> seen;
			for (auto& container : *plan.containers) { parallel_swap_borrows(const_cast<script_value&>(container.deref()), eng, seen, uncopied); }
			for (const auto& iw : adm->index_writes) {
				if (const resolved_capture* target = written_capture(iw.name_id)) { parallel_swap_borrows(const_cast<script_value&>(target->source->deref()), eng, seen, uncopied); }
			}
		}
		if (std::any_of(contexts.begin(), contexts.end(), [](const parallel_worker_slot* ctx) { return !ctx->deferred_releases.empty(); })) {
			std::vector<std::vector<deferred_release>*> deferred;
			for (auto* ctx : contexts) { deferred.push_back(&ctx->deferred_releases); }
			release_deferred_in_order(deferred);
		}
		for (auto* ctx : contexts) {
			for (const auto& [object, owner] : ctx->pending_script_layers) {
				const class_instance* instance = owner.peek();
				if (!instance) { continue; }
				const bool moved_on = instance->get_class_definition()->is_script_class() && instance->cpp_object_pointer() != object;   // an assignment gave it another
				if (moved_on) { engine_access::forget_script_layer(eng, object, owner); } else { engine_access::note_script_layer(eng, object, owner); }
			}
			ctx->pending_script_layers.clear();
			const cell_counters now = ctx->backend->cells_counters();
			state.worker_cells.function_plans += now.function_plans - ctx->cells_folded.function_plans;
			state.worker_cells.planned_entries += now.planned_entries - ctx->cells_folded.planned_entries;
			state.worker_cells.plain_exits += now.plain_exits - ctx->cells_folded.plain_exits;
			state.worker_cells.kind_exits += now.kind_exits - ctx->cells_folded.kind_exits;
			state.worker_cells.general_named_calls += now.general_named_calls - ctx->cells_folded.general_named_calls;
			state.worker_cells.observed_leaves += now.observed_leaves - ctx->cells_folded.observed_leaves;
			state.worker_cells.leaf_exits += now.leaf_exits - ctx->cells_folded.leaf_exits;
			state.worker_cells.leaves_given_back += now.leaves_given_back - ctx->cells_folded.leaves_given_back;
			ctx->cells_folded = now;
		}
		if (std::any_of(contexts.begin(), contexts.end(), [](const parallel_worker_slot* ctx) { return !ctx->deferred_reports.empty(); })) {
			std::vector<std::vector<deferred_report>*> reports;
			for (auto* ctx : contexts) { reports.push_back(&ctx->deferred_reports); }
			std::vector<size_t> at(reports.size(), 0);
			for (size_t i = next_in_element_order(reports, at); i != SIZE_MAX; i = next_in_element_order(reports, at)) {
				const deferred_report& r = (*reports[i])[at[i]++];
				engine_access::report_script_error(eng, r.message, r.code);
			}
			for (auto* list : reports) { list->clear(); }
		}
		state.pending_registration_retry = false;
		// The region's wall time is the caller's; what every worker spent in calls the budget does not count is not. The least
		// any worker was credited is credited to the caller, so its entry still counts the longest any worker ran the rest; a thread
		// that took no shared block (it started late, or never) ran nothing the region waited on
		uint64_t host_ticks = UINT64_MAX;
		for (const auto& ctx : contexts) {
			if (ctx->sched.schedule && ctx->sched.ran == 0) { continue; }
			host_ticks = std::min(host_ticks, ctx->limits.host_ticks_credited);
		}
		if (host_ticks == UINT64_MAX) { host_ticks = 0; }
		if (host_ticks) {
			if (execution_backend* caller = engine_access::get_execution_backend(eng)) { detail::credit_host_ticks(*caller, engine_access::execution_limits(eng), host_ticks); }
		}
		for (const auto& ctx : contexts) {
			if (ctx->error && (!winner || ctx->error->iteration < winner->iteration)) {
				winner = &*ctx->error;
			}
		}
		write_deferred_output();
		for (auto* ctx : contexts) { ctx->borrows.clear(); }
		if (winner) {
			if (winner->escaped) {
				std::exception_ptr escaped = winner->escaped;
				for (auto* ctx : contexts) { ctx->error.reset(); }
				std::rethrow_exception(escaped);
			}
			if (winner->terminal) {
				engine_access::execution_limits(eng).terminal_error = true;
			}
			std::error_code code = winner->code ? winner->code
				: make_error_code(runtime_error_code::unsupported_operation);
			if (code == make_error_code(runtime_error_code::memory_cap_exceeded)) {
				// a worker's cap raise is the entry's own: one catch per execute, with room past what the region left
				detail::execution_limits& outer = engine_access::execution_limits(eng);
				detail::memory_fold(outer);
				(void)detail::raise_memory_cap(outer);
			}
			return raise(code, winner->message.empty() ? std::string(plan.prefix) + ": worker failed" : winner->message);
		}
		if (!uncopied.empty()) { return raise(make_error_code(runtime_error_code::evaluation_failed), uncopied); }
		return {};
	}
	// What print wrote on the chunks, in element order up to the failing element (the serial loop's lines before its error)
	void write_deferred_output() {
		if (std::all_of(contexts.begin(), contexts.end(), [](const parallel_worker_slot* ctx) { return ctx->deferred_outputs.empty(); })) { return; }
		std::vector<std::vector<deferred_output>*> lists;
		for (auto* ctx : contexts) { lists.push_back(&ctx->deferred_outputs); }
		std::vector<size_t> at(lists.size(), 0);
		const size_t last = winner ? winner->iteration : SIZE_MAX;
		std::ostream& out = engine_access::get_output_stream(eng);
		for (size_t i = next_in_element_order(lists, at); i != SIZE_MAX; i = next_in_element_order(lists, at)) {
			const deferred_output& line = (*lists[i])[at[i]++];
			if (line.element <= last) { out << line.text; }
		}
		out.flush();
		for (auto* list : lists) { list->clear(); }
	}
};

// Where the body of a function handed to a region stands: its closure's environment, else the scope that declares it
detail::name_standpoint function_standpoint(engine& eng, const script_defined_function& fn) {
	detail::name_standpoint result = detail::closure_standpoint(fn.closure_env ? fn.closure_env : fn.lexical_parent(engine_access::get_global_environment(eng)));
	if (fn.access_class) { result.written_in = fn.access_class; }
	return result;
}

checked_result<void> run_region(engine& eng, region_plan& plan) {
	for (;;) {
		region_run run(eng, plan);
		auto result = run.run();
		if (!run.again) { return result; }
	}
}
#undef JAI_REGION_PHASE

} // namespace

// parallel_transform(arr, fn[, weight_fn]) IS the zip `parallel_for (auto x, auto& o : arr, out)
// { o = fn(x); }` with the output array allocated here: fn's by-value parameter binds the
// element in place when the admission walk proved it read-only, the call result is a
// temporary that moves into the output slot (the return-site rule guarantees it aliases
// nothing fn could name), and nothing else runs per element.
checked_result<script_value> run_parallel_transform(engine& eng, const std::vector<script_value>& args) {
	parallel_engine_state& state = engine_access::parallel_state(eng);
	auto [raise, usage] = region_error_doors<checked_result<script_value>>(state);
	if (state.region_running) {
		return usage("parallel_transform: nested parallel regions are not supported");
	}
	if (args.size() < 2 || args.size() > 3) {
		return usage("parallel_transform: expected (array, fn) or (array, fn, weight_fn)");
	}
	const script_value& array_value = args[0].is_reference() ? args[0].deref() : args[0];
	if (!array_value.is_array()) {
		return usage("parallel_transform: first argument must be an array");
	}
	const script_callable* fn_payload = payload_from_function_value(args[1]);
	if (!fn_payload || fn_payload->kind != script_callable::kind_type::function || !fn_payload->fn || !fn_payload->fn->body) {
		return usage("parallel_transform: fn must be a script-defined function");
	}
	const script_callable* weight_payload = nullptr;
	if (args.size() == 3) {
		weight_payload = payload_from_function_value(args[2]);
		if (!weight_payload || weight_payload->kind != script_callable::kind_type::function ||
		    !weight_payload->fn || !weight_payload->fn->body) {
			return usage("parallel_transform: weight_fn must be a script-defined function");
		}
	}
	region_running_guard guard(state);

	const std::shared_ptr<script_defined_function> root_fn = script_defined_function::environment_form(fn_payload->fn, &eng);
	const detail::name_standpoint at = function_standpoint(eng, *root_fn);
	const std::vector<type_info_ptr> loop_types{ walked_element_type(array_value) };
	const std::shared_ptr<parallel_statement> statement = admit_statement(eng, state, root_fn, at, loop_types);
	const parallel_admission* const adm = &statement->adm;
	if (std::string nearer = nearer_body_callee(eng, *adm, at); !nearer.empty()) { return usage("parallel_transform: " + nearer); }
	if (!adm->admitted) {
		return raise(adm->code, adm->message);
	}
	if (!statement->chunk_wrapper) { statement->chunk_wrapper = build_transform_wrapper(eng, adm->script_functions.front().fn, *adm); }
	std::shared_ptr<parallel_statement> weight;
	if (weight_payload) {
		if (weight_payload->fn->parameters().size() != 1 || weight_payload->fn->parameters()[0].is_reference) {
			return usage("parallel_transform: weight_fn must take exactly one parameter by value");
		}
		const auto weight_fn = script_defined_function::environment_form(weight_payload->fn, &eng);
		weight = admit_statement(eng, state, weight_fn, function_standpoint(eng, *weight_fn), loop_types);
		if (!weight->adm.admitted) {
			return raise(weight->adm.code, weight->adm.message);
		}
	}

	const script_array* input_node = array_value.unchecked_array_node();
	const size_t n = input_node->size();
	// The output: the zip's second array, one null per element, handed back as the result
	script_value out = script_value::make_array(nullptr, &eng);
	out.unchecked_get_array_storage()->values().assign(n, script_value(std::monostate{}, &eng));

	// Optional weight hint: evaluated per element at the barrier, single-threaded, on the engine's own backend, at every worker
	// count (its errors never depend on it). Chunk boundaries equalize cumulative weight.
	region_plan plan;
	if (weight_payload) {
		std::vector<double> weights(n, 0.0);
		execution_backend* backend = engine_access::get_execution_backend(eng);
		engine::external_call_guard call_guard(&eng);
		std::vector<script_value> weight_args;
		weight_args.emplace_back(std::monostate{}, &eng);
		for (size_t i = 0; i < n; ++i) {
			weight_args[0] = input_node->is_typed() ? input_node->get(i, &eng) : input_node->values()[i];
			auto r = backend->execute_callable(*weight_payload, weight_args);
			if (!r) {
				return raise(r.error(), "parallel_transform: weight_fn failed for element " +
					std::to_string(i) + ": " + format_error(r, *engine_access::get_symbolizer(eng)));
			}
			if (backend->is_unwinding()) {
				return r;   // the weight's own throw, which the backend carries on
			}
			double w;
			const script_value& wv = r.value().is_reference() ? r.value().deref() : r.value();
			if (wv.is_int()) { w = static_cast<double>(wv.unchecked_as_int()); }
			else if (wv.is_float()) { w = wv.unchecked_as_float(); }
			else {
				return usage("parallel_transform: weight_fn must return a number (element " + std::to_string(i) + ")");
			}
			if (!std::isfinite(w) || w < 0.0) {
				return usage("parallel_transform: weight_fn must return a finite non-negative number (element " + std::to_string(i) + ")");
			}
			weights[i] = w;
		}
		size_t worker_count = std::min(std::max<size_t>(eng.parallel_thread_count(), 1), n);
		if (n >= k_parallel_small_n && worker_count > 1) { plan.bounds = partition_weighted(weights, worker_count); }
	}

	std::vector<script_value> containers;
	containers.reserve(2);
	containers.push_back(array_value);
	containers.push_back(out);
	plan.prefix = "parallel_transform";
	plan.containers = &containers;
	plan.at = &at;
	plan.statement = statement.get();
	plan.inplace = false;
	plan.range_copied = !element_binds_in_place(eng, *adm, root_fn->parameters()[0]);
	plan.zip_arrays_fresh = true;
	plan.extra_seed_adm = weight ? &weight->adm : nullptr;
#ifdef JAISCRIPT_VM_PROFILE
	plan.prof = &state.prof_transform;
#endif
	auto ran = run_region(eng, plan);
	if (!ran) {
		return checked_result<script_value>(ran.error(), std::string_view(state.error_text));
	}
	return out;
}

// parallel_reduce(xs, init, step, combine): xs splits into chunks whose size depends on xs.size() alone; a region over the chunks'
// accumulators (each init's copy) folds every chunk's elements in order with step, its body grafted into the chunk loop (a
// `T& acc` step mutates the accumulator in place, a by-value step's returns store into it), and the chunk results combine left
// to right, so the result is the same on every machine. step is the region's body: lambdas and their captures follow
// parallel_for's capture rules, writes to enclosing state are refused
namespace {
	inline constexpr size_t k_reduce_chunks = 64;      // at most this many chunks
	inline constexpr size_t k_reduce_min_chunk = 16;   // elements per chunk at least

	size_t reduce_chunk_size(size_t n) { return std::max(k_reduce_min_chunk, (n + k_reduce_chunks - 1) / k_reduce_chunks); }

	// The chunk loop per mode: __c0 the chunk's accumulator, __c1 its chunk number; the graft forms declare step's own
	// parameters per element (__a, by value only, and __x) in front of the placeholder, the call forms call the step
	constexpr const char* k_reduce_chunk_head =
		"function __jai_reduce_chunk(var& __c0, var& __c1, int __n) { for (int __k = 0; __k < __n; __k = __jai_parallel_advance(__k)) { "
		"int __lo = __c1 * __jai_reduce_s; int __hi = __lo + __jai_reduce_s; if (__hi > __jai_reduce_n) { __hi = __jai_reduce_n; } "
		"for (int __i = __lo; __i < __hi; __i++) { ";
	constexpr const char* k_reduce_chunk_tail = " } } }";

	// Every identifier and declaration of the skeleton (the graft not yet in): slots move past step's frame, __c0 / __a / __x
	// become step's own parameters where the mode binds them
	struct reduce_slot_map {
		size_t base = 0;
		bool in_place = false;
		const parameter* acc = nullptr;
		const parameter* element = nullptr;
		std::string_view acc_name;       // the symbolizer's copies: an AST name outlives the parameters it was mapped from
		std::string_view element_name;
	};
	void map_reduce_expr(expression_ptr& e, const reduce_slot_map& m);
	void map_reduce_decl(declaration_ptr& d, const reduce_slot_map& m);
	void map_reduce_var(variable_decl* v, const reduce_slot_map& m) {
		map_reduce_expr(v->initializer, m);
		const parameter* as = v->name == "__a" ? m.acc : v->name == "__x" ? m.element : nullptr;
		if (as) {
			v->name = as == m.acc ? m.acc_name : m.element_name;
			v->name_id = as->symbol_id;
			v->slot_index = as == m.acc ? 0 : 1;
			v->type = as->type;
			v->decl_fast_flags = variable_decl::classify_decl_fast(v->type);
		} else if (v->slot_index != SIZE_MAX) {
			v->slot_index += m.base;
		}
	}
	void map_reduce_stmt(statement_ptr& s, const reduce_slot_map& m) {
		if (!s) { return; }
		switch (s->get_type()) {
		case node_type::block_stmt:
			for (auto& d : static_cast<block_stmt*>(s.get())->declarations) { map_reduce_decl(d, m); }
			return;
		case node_type::for_stmt: {
			auto* n = static_cast<for_stmt*>(s.get());
			map_reduce_decl(n->initializer, m); map_reduce_expr(n->condition, m); map_reduce_expr(n->update, m); map_reduce_stmt(n->body, m);
			return;
		}
		case node_type::if_stmt: {
			auto* n = static_cast<if_stmt*>(s.get());
			map_reduce_expr(n->condition, m); map_reduce_stmt(n->then_statement, m); map_reduce_stmt(n->else_statement, m);
			return;
		}
		case node_type::variable_decl:
			map_reduce_var(static_cast<variable_decl*>(s.get()), m);
			return;
		case node_type::expression_stmt:
			map_reduce_expr(static_cast<expression_stmt*>(s.get())->expression, m);
			return;
		default:
			return;
		}
	}
	void map_reduce_decl(declaration_ptr& d, const reduce_slot_map& m) {
		if (!d) { return; }
		if (d->get_type() == node_type::statement_decl) { map_reduce_stmt(static_cast<statement_decl*>(d.get())->statement, m); return; }
		if (d->get_type() == node_type::expression_decl) { map_reduce_expr(static_cast<expression_decl*>(d.get())->expression, m); return; }
		if (d->get_type() == node_type::variable_decl) { map_reduce_var(static_cast<variable_decl*>(d.get()), m); }
	}
	void map_reduce_expr(expression_ptr& e, const reduce_slot_map& m) {
		if (!e) { return; }
		switch (e->get_type()) {
		case node_type::identifier_expr: {
			auto* id = static_cast<identifier_expr*>(e.get());
			if (id->name == "__c0" && m.in_place) {
				id->name = m.acc_name;
				id->symbol_id = m.acc->symbol_id;
				id->binding.slot_index = 0;
			} else if (id->binding.slot_index != SIZE_MAX) {
				id->binding.slot_index += m.base;
			}
			return;
		}
		case node_type::binary_expr: { auto* b = static_cast<binary_expr*>(e.get()); map_reduce_expr(b->left, m); map_reduce_expr(b->right, m); return; }
		case node_type::unary_expr: map_reduce_expr(static_cast<unary_expr*>(e.get())->operand, m); return;
		case node_type::assignment_expr: { auto* a = static_cast<assignment_expr*>(e.get()); map_reduce_expr(a->target, m); map_reduce_expr(a->value, m); return; }
		case node_type::call_expr: {
			auto* c = static_cast<call_expr*>(e.get());
			map_reduce_expr(c->callee, m);
			for (auto& arg : c->arguments) { map_reduce_expr(arg, m); }
			return;
		}
		default:
			return;
		}
	}

	// The chunk loop for step, built once per step body: step's body grafted when it returns only from its top level, else the
	// call form (a return inside a nested loop keeps its meaning)
	std::shared_ptr<function_decl> build_reduce_wrapper(engine& eng, const std::shared_ptr<script_defined_function>& step) {
		const auto& params = step->parameters();
		const bool in_place = params[0].is_reference;
		body_control_scan scan;
		statement_ptr body_view = step->body;
		scan_parallel_body_control(body_view, 0, scan);
		const bool graft = !scan.nested_return;
		std::string source = k_reduce_chunk_head;
		if (!graft) {
			source += in_place ? "__jai_parallel_body(__c0, __jai_reduce_xs[__i]);" : "__c0 = __jai_parallel_body(__c0, __jai_reduce_xs[__i]);";
		} else {
			source += in_place ? "var __x = __jai_reduce_xs[__i]; __jai_parallel_placeholder();" : "var __a = __c0; var __x = __jai_reduce_xs[__i]; __jai_parallel_placeholder();";
		}
		source += k_reduce_chunk_tail;
		auto decl = parse_chunk_skeleton(eng, source.c_str());
		if (!graft) { return decl; }
		parameter acc = params[0];
		parameter element = params[1];
		if (acc.symbol_id == UINT64_MAX) { acc.symbol_id = engine_access::symbolize(eng, acc.name); }
		if (element.symbol_id == UINT64_MAX) { element.symbol_id = engine_access::symbolize(eng, element.name); }
		reduce_slot_map map;
		map.base = step->local_count;   // step's frame: its two parameters and its locals
		map.in_place = in_place;
		map.acc = &acc;
		map.element = &element;
		map.acc_name = engine_access::get_symbolizer(eng)->get_string(acc.symbol_id);
		map.element_name = engine_access::get_symbolizer(eng)->get_string(element.symbol_id);
		const size_t skeleton_slots = decl->local_count;
		for (size_t j = 0; j < decl->parameters.size(); ++j) { decl->parameters[j].slot_index += map.base; }
		if (in_place) {   // the chunk's accumulator IS step's acc
			parameter bound = acc;
			bound.slot_index = 0;
			bound.is_reference = true;
			decl->parameters[0] = bound;
		}
		statement_ptr skeleton_body = decl->body;
		map_reduce_stmt(skeleton_body, map);
		transform_return_ctx rctx;
		rctx.eng = &eng;
		if (in_place) {
			rctx.discard_value = true;   // the accumulator is already written: a return only ends the element
		} else {
			rctx.out_name = std::string_view("__c0");
			rctx.out_symbol = engine_access::symbolize(eng, "__c0");
			rctx.out_slot = map.base;
			const return_conv conv = classify_return_conv(step->return_type.get());
			if (conv != return_conv::none && conv != return_conv::ref) { rctx.cast_to = step->return_type; rctx.cast_owner = step->name; }
		}
		statement_ptr grafted = clone_statement(eng, body_view, *step);
		rewrite_transform_returns(grafted, 0, rctx);
		// the placeholder sits in the innermost loop: replace it wherever the walk finds it
		std::function<void(statement_ptr&)> place = [&](statement_ptr& s) {
			if (!s) { return; }
			if (s->get_type() == node_type::for_stmt) { place(static_cast<for_stmt*>(s.get())->body); return; }
			if (s->get_type() != node_type::block_stmt) { return; }
			for (auto& bd : static_cast<block_stmt*>(s.get())->declarations) {
				if (bd->get_type() == node_type::statement_decl) { place(static_cast<statement_decl*>(bd.get())->statement); continue; }
				if (bd->get_type() != node_type::expression_decl) { continue; }
				auto* ed = static_cast<expression_decl*>(bd.get());
				if (ed->expression && ed->expression->get_type() == node_type::call_expr) {
					auto* call = static_cast<call_expr*>(ed->expression.get());
					if (call->callee->get_type() == node_type::identifier_expr &&
					    static_cast<identifier_expr*>(call->callee.get())->name == "__jai_parallel_placeholder") {
						bd = std::make_shared<statement_decl>(bd->location, grafted);
					}
				}
			}
		};
		place(skeleton_body);
		decl->name = step->name;
		decl->local_count = map.base + skeleton_slots;
		return decl;
	}
}

checked_result<script_value> run_parallel_reduce(engine& eng, const std::vector<script_value>& args) {
	parallel_engine_state& state = engine_access::parallel_state(eng);
	auto [raise, usage] = region_error_doors<checked_result<script_value>>(state);
	if (state.region_running) {
		return usage("parallel_reduce: nested parallel regions are not supported");
	}
	if (args.size() != 4) {
		return usage("parallel_reduce: expected (array, init, step, combine)");
	}
	const script_value& xs = args[0].is_reference() ? args[0].deref() : args[0];
	if (!xs.is_array()) {
		return usage("parallel_reduce: first argument must be an array");
	}
	const script_value& init = args[1].is_reference() ? args[1].deref() : args[1];
	const script_callable* callbacks[2] = { payload_from_function_value(args[2]), payload_from_function_value(args[3]) };
	const char* const roles[2] = { "step", "combine" };
	const char* const shapes[2] = { "(acc, x)", "(a, b)" };
	for (size_t k = 0; k < 2; ++k) {
		const script_callable* cb = callbacks[k];
		if (!cb || cb->kind != script_callable::kind_type::function || !cb->fn || !cb->fn->body) {
			return usage(std::string("parallel_reduce: ") + roles[k] + " must be a script function or lambda");
		}
		if (cb->fn->parameters().size() != 2) {
			return usage(std::string("parallel_reduce: ") + roles[k] + " must take two parameters " + shapes[k]);
		}
	}
	const std::shared_ptr<script_defined_function> step = script_defined_function::environment_form(callbacks[0]->fn, &eng);
	if (step->parameters()[1].is_reference) {
		return usage("parallel_reduce: step takes its element by value (the elements are the input's, never written)");
	}
	execution_backend* backend = engine_access::get_execution_backend(eng);
	const size_t n = xs.unchecked_array_node()->size();
	const uint64_t xs_id = engine_access::symbolize(eng, "__jai_reduce_xs"), s_id = engine_access::symbolize(eng, "__jai_reduce_s"), n_id = engine_access::symbolize(eng, "__jai_reduce_n");
	std::shared_ptr<parallel_statement> statement;
	{
		region_running_guard guard(state);
		const detail::name_standpoint step_at = function_standpoint(eng, *step);
		statement = admit_statement(eng, state, step, step_at, { nullptr, walked_element_type(xs) }, /*inplace_root*/ true, "parallel_reduce");
		parallel_admission& adm = statement->adm;
		if (std::string nearer = nearer_body_callee(eng, adm, step_at); !nearer.empty()) { return usage("parallel_reduce: " + nearer); }
		if (!adm.admitted) {
			return raise(adm.code, adm.message);
		}
		if (!statement->chunk_wrapper) {
			for (const auto& capture : adm.captures) {
				if (capture.name_id == xs_id) { return usage("parallel_reduce: step names '__jai_reduce_xs', the reduction's own input"); }
			}
			std::shared_ptr<function_decl> wrapper = build_reduce_wrapper(eng, adm.script_functions.front().fn);
			// the graft declares step's parameters and stores its results in the chunk loop: their shapes warm with the region's
			for (const auto& p : step->parameters()) {
				if (p.type) { adm.referenced_types.push_back(p.type.get()); }
				if (const type_info* declared = parameter_declared_ref(p)) { engine_access::get_type_info_declared_reference(eng, const_cast<type_info*>(declared)); }   // an escaping T& parameter's bind marks its reference with it
			}
			if (step->return_type) { adm.referenced_types.push_back(step->return_type.get()); }
			// the chunk loop's own reads ride the captures: the input (a borrow when it holds primitives), the chunk size and the count
			auto* sym = engine_access::get_symbolizer(eng);
			adm.captures.reserve(adm.captures.size() + 3);
			for (const uint64_t id : { xs_id, s_id, n_id }) {
				adm.captures.push_back({ id, sym->get_string(id), true, /*in_body*/ true });
				adm.captures.back().unqualified_use = true;
			}
			statement->chunk_wrapper = std::move(wrapper);
		}
	}
	if (n == 0) {
		return clone_for_assignment(init);
	}
	const size_t chunk = reduce_chunk_size(n);
	const size_t chunks = (n + chunk - 1) / chunk;
	script_value accs = script_value::make_array(nullptr, &eng);
	script_value ids = script_value::make_array(nullptr, &eng);
	{
		auto& acc_values = accs.unchecked_get_array_storage()->values();
		auto& id_values = ids.unchecked_get_array_storage()->values();
		acc_values.reserve(chunks);
		id_values.reserve(chunks);
		for (size_t c = 0; c < chunks; ++c) {
			acc_values.push_back(clone_for_assignment(init));   // each chunk's own copy of init
			id_values.emplace_back(static_cast<script_int>(c), &eng);
		}
	}
	// the chunk loop's reads resolve beside step's closure, so a lambda's captures provision as parallel_for's do
	detail::name_standpoint at = function_standpoint(eng, *step);
	auto capture_env = std::make_shared<environment>(at.env, engine_access::get_symbolizer(eng));
	capture_env->define(xs_id, xs);
	capture_env->define(s_id, script_value(static_cast<script_int>(chunk), &eng));
	capture_env->define(n_id, script_value(static_cast<script_int>(n), &eng));
	at.env = capture_env;

	std::vector<script_value> containers;
	containers.reserve(2);
	containers.push_back(accs);
	containers.push_back(ids);
	{
		region_running_guard guard(state);
		region_plan plan;
		plan.prefix = "parallel_reduce";
		plan.containers = &containers;
		plan.statement = statement.get();
		plan.at = &at;
		plan.inplace = true;
		plan.loop_variables = &step->parameters();
		plan.range_copied = !step->parameters()[0].is_reference;   // a by-value accumulator is copied into the step and stored back
		plan.zip_arrays_fresh = true;   // the chunk ids, made above
		plan.sliced_input = xs_id;
		auto ran = run_region(eng, plan);
		if (!ran) {
			return checked_result<script_value>(ran.error(), std::string_view(state.error_text));
		}
	}
	// left to right in chunk order: the one combine order on every machine
	engine::external_call_guard call_guard(&eng);
	const script_array* chunk_results = accs.unchecked_array_node();
	script_value result = chunk_results->get(0, &eng);
	std::vector<script_value> combine_args(2, script_value(std::monostate{}, &eng));
	for (size_t c = 1; c < chunks; ++c) {
		combine_args[0] = std::move(result);
		combine_args[1] = chunk_results->get(c, &eng);
		auto combined = backend->execute_callable(*callbacks[1], combine_args);
		if (!combined || backend->is_unwinding()) {
			return combined;
		}
		result = combined.value().is_reference() ? script_value(combined.value().deref()) : std::move(combined.value());
	}
	return result;
}

// parallel_for (see parallel_transform.hpp): the in-place fork-join statement over one array
// or the zip of several, the body run in place on every thread's segment.
checked_result<void> run_parallel_for(engine& eng, parallel_for_stmt* stmt,
                                      std::vector<script_value>& containers,
                                      const name_standpoint& at) {
	parallel_engine_state& state = engine_access::parallel_state(eng);
	auto [raise, usage] = region_error_doors<checked_result<void>>(state);
	if (state.region_running) {
		return usage("parallel_for: nested parallel regions are not supported");
	}
	const script_value& array_value = containers.front().is_reference() ? containers.front().deref() : containers.front();
	if (!array_value.is_array()) {
		return usage("parallel_for: can only iterate an array");
	}

	// The shared body function (admission + the statement's key + per-worker provisioning source). Hot
	// reload reparses into a fresh statement node, so this cache cannot go stale. Built once
	// per statement together with the body's control-flow mode.
	if (!stmt->body_fn_cache) {
		body_control_scan scan;
		scan_parallel_body_control(stmt->body, 0, scan);
		stmt->chunk_mode = scan.nested_return ? 2 : 1;
		rewrite_parallel_body_control(stmt->body, 0, stmt->chunk_mode == 1);
		auto body_block = std::dynamic_pointer_cast<block_stmt>(stmt->body);
		if (!body_block) {
			return usage("parallel_for: body is not a block (internal)");
		}
		std::vector<parameter> loop_params{ stmt->loop_param };
		for (const auto& extra : stmt->extra_params) { loop_params.push_back(extra); }
		for (parameter& p : loop_params) {
			if (std::exchange(p.follows_argument, false)) { p.type = engine_access::get_type_info_any(eng); }
		}
		stmt->body_fn_cache = std::make_shared<script_defined_function>(
			std::string_view("<parallel_for>"), std::move(loop_params),
			type_info_ptr(nullptr), std::move(body_block), nullptr, stmt->local_count);
		stmt->body_fn_cache->unit = engine_access::current_unit(eng);
	}
	const std::shared_ptr<script_defined_function>& body_fn = stmt->body_fn_cache;

	region_running_guard guard(state);

	std::vector<type_info_ptr> loop_types;
	for (const script_value& container : containers) { loop_types.push_back(walked_element_type(container)); }
	const std::shared_ptr<parallel_statement> statement = admit_statement(eng, state, body_fn, at, std::move(loop_types), /*inplace_root*/ true);
	const parallel_admission* const adm = &statement->adm;
	if (std::string nearer = nearer_body_callee(eng, *adm, at); !nearer.empty()) { return usage("parallel_for: " + nearer); }
	if (!adm->admitted) {
		return raise(adm->code, adm->message);
	}
	if (stmt->counted() && adm->loop_variable_write) {
		return usage("parallel_for: " + counted_variable_written(stmt->loop_param.name) + " at " + std::to_string(adm->loop_variable_write->location.line) + ":" +
		             std::to_string(adm->loop_variable_write->location.column));
	}

	region_plan plan;
	plan.prefix = "parallel_for";
	parallel_counted_sequence counted;
	if (stmt->counted()) {
		plan.counted_variable = stmt->loop_param.name;
		const script_array* described = array_value.unchecked_array_node();   // parallel_counted_range's [start, up, size, n, step]
		counted.start = described->get(0, &eng).as_int();
		counted.up = described->get(1, &eng).as_int() != 0;
		counted.size = static_cast<uint64_t>(described->get(2, &eng).as_int());
		counted.n = static_cast<size_t>(described->get(3, &eng).as_int());
		counted.step = described->get(4, &eng).as_int();
		plan.counted = &counted;
		script_value anchor = script_value::make_array(nullptr, &eng);
		anchor.unchecked_get_array_storage()->values().emplace_back(static_cast<script_int>(0), &eng);
		containers.front() = std::move(anchor);
	}
	plan.containers = &containers;
	plan.statement = statement.get();
	plan.at = &at;
	plan.inplace = true;
	plan.loop_variables = &body_fn->parameters();
	plan.loop = stmt;
	plan.range_copied = !stmt->loop_param.is_reference && !element_binds_in_place(eng, *adm, stmt->loop_param);
#ifdef JAISCRIPT_VM_PROFILE
	plan.prof = &state.prof_for;
#endif
	return run_region(eng, plan);
}

// Tier-1 raw read through a region borrow (see parallel_transform.hpp). Runs on worker
// threads: every message below is a static literal (checked_result never allocates) and
// NOTHING here interns against the frozen symbolizer or copies a shared handle -
// primitive elements mint plain values, anything heavier rides the silent deep clone.
bool parameter_alias_allows(const script_value& derefed) {
	switch (derefed.raw_storage_index()) {
	case script_value::TYPEID_ARRAY:
	case script_value::TYPEID_MAP:
		return true;
	case script_value::TYPEID_OBJECT: {
		const auto& holder = derefed.unchecked_object_handle();
		if (!holder || !holder->is_instance()) { return false; }
		const auto* inst = holder->unchecked_instance();
		const class_definition* cls = inst->get_class_definition();
		return cls && cls->is_script_class() && !cls->nocopy();
	}
	default:
		return false;
	}
}

// nothing the function or anything it calls writes reaches past its own frame, by the local proof's rules (the admission walk in proof and
// local mode, no root: a write lands in a local's own value tree or replaces its slot; one through a handle or a reference escapes), its
// reference parameters never written through, no disjoint element write: a caller's state stands after the call as it stood before
bool proves_frame_writes_only(engine& eng, const script_defined_function& fn) {
	if (!fn.body) { return false; }
	for (size_t i = 0; i < fn.parameters().size(); ++i) {
		if (fn.parameters()[i].is_reference && !ref_parameter_takes_temporary(eng, fn.parameters(), fn.body.get(), i, true)) { return false; }   // the caller's storage
	}
	std::shared_ptr<script_defined_function> view(std::shared_ptr<void>{}, const_cast<script_defined_function*>(&fn));
	try {
		admission_builder builder(eng);
		builder.proof_mode = true;
		builder.local_mode = true;
		builder.prefix = "landing proof";
		return builder.admit_function(view, UINT64_MAX, admission_builder::root_param::none, nullptr) && !builder.failed && !builder.adm.element_mutated &&
		       !builder.root_escaped && builder.adm.index_writes.empty();
	} catch (...) {
		return false;   // an unresolvable callee or a frozen symbolizer means no proof, never an error
	}
}

uint32_t prove_readonly_parameters(engine& eng, const script_defined_function& fn) {
	if (!fn.body) { return 0; }
	// Non-owning view: the builder pins call targets for its own lifetime only
	std::shared_ptr<script_defined_function> view(std::shared_ptr<void>{}, const_cast<script_defined_function*>(&fn));
	uint32_t mask = 0;
	const size_t n = std::min<size_t>(fn.parameters().size(), 32);
	for (size_t i = 0; i < n; ++i) {
		try {
			if (prove_readonly_parameter(eng, view, i, nullptr, nullptr)) { mask |= (1u << i); }
		} catch (...) {
			// an unresolvable callee or a frozen symbolizer means no proof, never an error
		}
	}
	return mask;
}

// the type a var parameter's proof assumes for its argument: an instance's class, a scalar's or a string's kind (null: unknown)
static const type_info* alias_argument_type(engine& eng, const script_value* argument) {
	if (!argument) { return nullptr; }
	const script_value& v = argument->deref();
	switch (v.raw_storage_index()) {
	case script_value::TYPEID_INT: return engine_access::get_type_info_int(eng);
	case script_value::TYPEID_FLOAT: return engine_access::get_type_info_float(eng);
	case script_value::TYPEID_BOOL: return engine_access::get_type_info_bool(eng);
	case script_value::TYPEID_CHAR: return engine_access::get_type_info_char(eng);
	case script_value::TYPEID_STRING: return engine_access::get_type_info_string(eng);
	case script_value::TYPEID_OBJECT: {
		const auto& holder = v.unchecked_object_handle();
		const class_definition* cls = holder && holder->is_instance() ? holder->unchecked_instance()->get_class_definition() : nullptr;
		return cls ? cls->get_type_info().get() : nullptr;
	}
	default: return nullptr;
	}
}

bool readonly_class_parameter_alias(engine& eng, const script_defined_function& fn, size_t i, const script_value* const* arguments, size_t count) {
	if (!fn.alias_candidate || !fn.body || i >= 32 || i >= fn.parameters().size() || i >= count || !arguments[i] || !fn.parameters()[i].declared_var() ||
	    !eng.parameter_alias() || arguments[i]->deref().raw_storage_index() != script_value::TYPEID_OBJECT || engine_access::parallel_region_active(eng)) { return false; }
	const size_t n = std::min<size_t>(fn.parameters().size(), 32);
	std::vector<const type_info*> key(n, nullptr);
	for (size_t j = 0; j < n && j < count; ++j) {
		if (fn.parameters()[j].declared_var()) { key[j] = alias_argument_type(eng, arguments[j]); }
	}
	if (!key[i]) { return false; }
	const uint64_t epoch = engine_access::definition_epoch(eng);
	if (fn.alias_class_epoch != epoch) {
		fn.alias_class_proofs.clear();
		fn.alias_class_epoch = epoch;
	}
	for (const auto& [seen, mask] : fn.alias_class_proofs) {
		if (seen == key) { return ((mask >> i) & 1u) != 0; }
	}
	constexpr size_t k_alias_classes = 4;   // a site meeting more argument types copies the rest rather than walking the body again
	if (fn.alias_class_proofs.size() >= k_alias_classes) { return false; }
	std::shared_ptr<script_defined_function> view(std::shared_ptr<void>{}, const_cast<script_defined_function*>(&fn));
	std::vector<type_info_ptr> param_types;
	for (const type_info* t : key) { param_types.emplace_back(const_cast<type_info*>(t)); }
	uint32_t mask = 0;
	for (size_t j = 0; j < n; ++j) {
		if (!key[j] || arguments[j]->deref().raw_storage_index() != script_value::TYPEID_OBJECT) { continue; }
		try {
			if (prove_readonly_parameter(eng, view, j, param_types[j], nullptr, &param_types)) { mask |= (1u << j); }
		} catch (...) {
			// an unresolvable callee or a frozen symbolizer means no proof, never an error
		}
	}
	fn.alias_class_proofs.emplace_back(std::move(key), mask);
	return ((mask >> i) & 1u) != 0;
}

void prove_local_aliases(engine& eng, const local_alias_home& home) {
	std::fill(home.verdicts.begin(), home.verdicts.end(), uint8_t{0});   // a verdict a raising walk never reaches keeps the copy
	local_alias_prover prover(eng, home);
	try {
		prover.run();
	} catch (...) {
		// an unresolvable callee or a frozen symbolizer means no proof, never an error (a verdict not reached stays false)
	}
}

void stamp_local_alias_homes(const script_defined_function& fn, bool scoped) {
	if (!fn.body || !fn.shared_parameters) { return; }
	const statement_ptr body = fn.body;
	if (!body_has_local_alias_candidate(body)) { return; }
	auto home = std::make_shared<local_alias_home>();
	home->params = fn.shared_parameters;
	home->return_type = fn.return_type;
	if (!scoped) { home->body = fn.body; }
	stamp_local_aliases(home, body);
}

void stamp_program_alias_home(const statement_ptr& s) {
	if (!body_has_range_for_value_candidate(s)) { return; }
	auto home = std::make_shared<local_alias_home>();
	home->params = std::make_shared<const std::vector<parameter>>();
	home->body = s;
	stamp_local_aliases(home, s, false);
}

std::shared_ptr<const void> function_code(const script_value& v) {
	const script_callable* payload = payload_from_function_value(v);
	if (!payload) { return nullptr; }
	if (payload->kind == script_callable::kind_type::overload_set) { return payload->overloads(); }
	return payload->fn ? payload->fn->body : nullptr;
}

bool resolve_global_ref_write_callee(engine& eng, const identifier_expr& id, std::string_view space, std::vector<ref_write_callee>& out, function_reads* read) {
	string_symbolizer* symbols = engine_access::get_symbolizer(eng);
	const auto& namespaces = engine_access::script_namespaces(eng);
	const script_value* value = nullptr;
	bool declared = false;   // a function's own name, not a variable that holds one
	std::string level(id.binding.global_qualified ? std::string_view() : space);   // the nearest enclosing namespace that declares the name first
	if (const size_t cut = qualifier_end(id.name); cut != std::string_view::npos) {   // space::f
		const std::optional<uint64_t> member = symbols->find(id.name.substr(cut + 2));
		for (const std::string path(id.name.substr(0, cut)); member; level.resize(level.rfind("::") == std::string::npos ? 0 : level.rfind("::"))) {
			const auto ns = namespaces.find(symbols->find(level.empty() ? path : level + "::" + path).value_or(UINT64_MAX));
			if (ns != namespaces.end() && ns->second->scope && (value = ns->second->scope->get_own_value_ptr(*member))) {
				declared = ns->second->functions.count(*member) != 0;
				level = level.empty() ? path : level + "::" + path;
				break;
			}
			if (level.empty()) { break; }
		}
	} else {
		const uint64_t symbol = id.symbol_id != UINT64_MAX ? id.symbol_id : symbols->intern(std::string(id.name));
		for (; !level.empty(); level.resize(level.rfind("::") == std::string::npos ? 0 : level.rfind("::"))) {
			const auto ns = namespaces.find(symbols->find(level).value_or(UINT64_MAX));
			if (ns != namespaces.end() && ns->second->scope && (value = ns->second->scope->get_own_value_ptr(symbol))) { declared = ns->second->functions.count(symbol) != 0; break; }
		}
		if (!value) {
			value = engine_access::get_global_environment(eng)->get_value_ptr(symbol);
			declared = engine_access::function_cell(eng, value);
		}
	}
	if (read && value && !declared) { read->emplace_back(value, function_code(value->deref())); }
	if (!value || !value->deref().is_function()) { return false; }
	const script_callable* payload = payload_from_function_value(value->deref());
	if (!payload) { return false; }
	const auto listed = [&](const script_defined_function& f) { out.push_back(ref_write_callee{&f.parameters(), f.body.get(), f.name, f.return_type.get(), false, level}); };
	if (payload->kind == script_callable::kind_type::overload_set && payload->overloads()) {
		for (const auto& member : payload->overloads()->members) { listed(*member); }
		return false;
	}
	if (payload->kind != script_callable::kind_type::function || !payload->fn || (!read && payload->fn->name == "<lambda>")) { return false; }
	listed(*payload->fn);
	return true;
}

bool ref_parameter_takes_temporary(engine& eng, const std::vector<parameter>& params, const statement* body, size_t i, bool may_prove) {
	if (i < params.size() && params[i].is_reference && params[i].is_const) { return true; }   // const T&
	if (i >= params.size() || !params[i].is_reference || !body) { return false; }
	const parameter& p = params[i];
	const uint64_t epoch = engine_access::definition_epoch(eng);
	if (p.temporary_epoch != epoch) {
		if (!may_prove) { return false; }
		ref_write_analysis analysis(operand_writes(eng, [&eng](const identifier_expr& id, std::string_view space, std::vector<ref_write_callee>& out) {
			return resolve_global_ref_write_callee(eng, id, space, out);
		}));
		p.takes_temporary = !analysis.analyze(ref_write_callee{&params, body, {}}, i).writes;
		p.temporary_epoch = epoch;
	}
	return p.takes_temporary;
}

const script_string* parallel_borrow_string_source(const script_value& borrow, const script_value& index_raw) noexcept {
	const script_value& index = index_raw.deref();
	const auto* arr = borrow.parallel_borrow_array();
	if (!arr || !index.is_int()) { return nullptr; }
	const script_int i = index.unchecked_as_int();
	if (i < 0 || i >= static_cast<script_int>(arr->size())) { return nullptr; }
	if (arr->is_typed()) {
		if (arr->kind() != script_array::kind_t::str) { return nullptr; }
		return arr->strs()[static_cast<size_t>(i)].get();
	}
	const script_value& elem = arr->values()[static_cast<size_t>(i)];
	if (elem.raw_storage_index() != script_value::TYPEID_STRING) { return nullptr; }
	return elem.unchecked_string_handle().get();
}

void point_parallel_cursors(std::vector<script_value>& cursors, parallel_schedule_cursor& at) {
	const size_t first = at.index;
	for (auto& cursor : cursors) {
		if (cursor.raw_storage_index() == script_value::TYPEID_ARRAY) { cursor.unchecked_get_array_storage()->borrow_range(first, at.run_end() - first); }
		else { cursor.element_cursor_set(first); }
	}
}

checked_result<script_value> parallel_counted_range(engine& eng, const std::vector<script_value>& args) {
	parallel_engine_state& state = engine_access::parallel_state(eng);
	auto refuse = [&state](std::error_code code, std::string text) {
		state.error_text = std::move(text);
		return checked_result<script_value>(code, std::string_view(state.error_text));
	};
	if (args.size() != 5) { return refuse(make_error_code(runtime_error_code::argument_count_mismatch), "parallel_for: counted range takes five arguments (internal)"); }
	static const char* const roles[] = { "start", "bound", "step" };
	script_int v[3] = {};
	for (size_t slot = 0; slot < 3; ++slot) {
		const script_value& arg = args[slot].deref();
		if (!arg.is_int()) {
			return refuse(make_error_code(runtime_error_code::type_mismatch), std::string("parallel_for: a counted loop's ") + roles[slot] + " is " +
			              slot_source_type_name(arg, &eng) + ", not int");
		}
		v[slot] = arg.unchecked_as_int();
	}
	const script_int a = v[0], b = v[1], k = v[2];
	const script_int comparison = args[3].deref().as_int();
	const script_int step_op = args[4].deref().as_int();   // 1 ++, -1 --, 2 +=, -2 -=
	script_value result = script_value::make_array(type_info_ptr(engine_access::get_type_info_int(eng)), &eng);
	auto& described = result.unchecked_get_array_storage()->ints();
	described.assign(5, 0);   // [start, up, size, n, step]: zero elements until the bound holds
	described[0] = a;
	const bool holds = comparison == 0 ? a < b : comparison == 1 ? a <= b : comparison == 2 ? a > b : a >= b;
	if (!holds) { return result; }   // the serial loop runs zero times
	const bool up = step_op > 0 ? k > 0 : k < 0;
	auto never_ends = [&]() {
		return refuse(make_error_code(runtime_error_code::unsupported_operation), "parallel_for: a counted loop's step of " + std::to_string(k) +
		              " never reaches its bound (the serial loop would not end)");
	};
	if (k == 0 || up != (comparison <= 1)) { return never_ends(); }
	// in uint64: the distance to the bound, the step's size and the serial loop's whole travel (a .. its value after the last step)
	const uint64_t distance = up ? static_cast<uint64_t>(b) - static_cast<uint64_t>(a) : static_cast<uint64_t>(a) - static_cast<uint64_t>(b);
	const uint64_t size = k > 0 ? static_cast<uint64_t>(k) : static_cast<uint64_t>(-(k + 1)) + 1;
	const bool inclusive = comparison == 1 || comparison == 3;
	const uint64_t whole = distance / size;
	const bool overflows_count = inclusive && whole == UINT64_MAX;
	const uint64_t n = inclusive ? whole + 1 : whole + (distance % size != 0);
	const uint64_t room = up ? static_cast<uint64_t>(std::numeric_limits<script_int>::max()) - static_cast<uint64_t>(a)
	                         : static_cast<uint64_t>(a) - static_cast<uint64_t>(std::numeric_limits<script_int>::min());
	if (overflows_count || n > room / size) {
		if (!kCheckedOverflow) { return never_ends(); }   // the serial loop wraps past its bound
		static const char* const overflow[] = { "Integer overflow in '-='", "Integer overflow in '--'", "", "Integer overflow in '++'", "Integer overflow in '+='" };
		return refuse(make_error_code(runtime_error_code::invalid_numeric_operand), overflow[step_op + 2]);
	}
	described[1] = up ? 1 : 0;
	described[2] = static_cast<script_int>(size);
	described[3] = static_cast<script_int>(n);
	described[4] = k;
	return result;
}

bool parallel_borrow_count_method(std::string_view name) noexcept {
	return name == "size" || name == "length" || name == "empty";
}

std::optional<script_value> parallel_borrow_count(const script_value& borrow, std::string_view name, size_t argc, engine* eng) {
	if (argc != 0 || !parallel_borrow_count_method(name)) { return std::nullopt; }
	size_t count = 0;
	if (const auto* arr = borrow.parallel_borrow_array()) { count = arr->size(); }
	else if (const auto* map = borrow.parallel_borrow_map()) { count = map->size(); }
	else { return std::nullopt; }
	return name == "empty" ? script_value(count == 0, eng) : script_value(static_cast<script_int>(count), eng);
}

JAI_NOINLINE checked_result<script_value> parallel_borrow_method_refusal() {
	return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
		"parallel borrow method other than size, length or empty (internal)");
}

checked_result<script_value> parallel_borrow_subscript_read(const script_value& borrow,
                                                            const script_value& index_raw,
                                                            engine* eng,
                                                            bool lvalue_write) {
	if (lvalue_write) {
		// The runtime write wall: admission catches the visible shapes with positions;
		// this is the chokepoint that makes the borrow sound regardless
		return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
			"cannot write enclosing state in a parallel body (captured containers are read-only)");
	}
	const script_value& index = index_raw.deref();
	if (const auto* arr = borrow.parallel_borrow_array()) {
		if (!index.is_int()) {
			return checked_result<script_value>(make_error_code(runtime_error_code::invalid_index_type),
				"Array index must be an integer");
		}
		const script_int i = index.unchecked_as_int();
		if (i < 0 || i >= static_cast<script_int>(arr->size())) {
			// Static text (no interned numbers): worker threads may not intern, and the
			// twins' numeric form would - the captured-array read names the condition
			return checked_result<script_value>(make_error_code(runtime_error_code::index_out_of_bounds),
				"Array index out of bounds reading a captured array in a parallel body");
		}
		if (arr->is_typed()) {
			if (arr->kind() == script_array::kind_t::str) {
				// the bytes, never the handle: the live string's count belongs to the main thread
				const auto& str = arr->strs()[static_cast<size_t>(i)];
				return str ? script_value(script_string(*str), eng) : script_value(script_string(), eng);
			}
			// raw buffer read -> worker-local mint, no script_value even exists to copy
			return arr->get(static_cast<size_t>(i), eng);
		}
		const script_value& elem = arr->values()[static_cast<size_t>(i)];
		switch (elem.raw_storage_index()) {
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
			return script_value(elem);   // raw const read -> worker-local mint, zero refcount traffic
		case script_value::TYPEID_STRING:
			return script_value(script_string(*elem.unchecked_string_handle()), eng);   // bytes, not the handle
		default:
			return elem.parallel_detached_copy(eng);   // tier 3 (defensive: borrows are primitives and strings)
		}
	}
	if (const auto* map = borrow.parallel_borrow_map()) {
		auto it = map->find(index);
		if (it == map->end()) { return map_key_missing_error(engine_access::get_symbolizer(*eng), nullptr, index); }
		const script_value& elem = it->second;
		switch (elem.raw_storage_index()) {
		case script_value::TYPEID_NULL:
		case script_value::TYPEID_INT:
		case script_value::TYPEID_FLOAT:
		case script_value::TYPEID_CHAR:
		case script_value::TYPEID_BOOL:
			return script_value(elem);
		case script_value::TYPEID_STRING:
			return script_value(script_string(*elem.unchecked_string_handle()), eng);   // bytes, not the handle
		default:
			return elem.parallel_detached_copy(eng);
		}
	}
	return checked_result<script_value>(make_error_code(runtime_error_code::unsupported_operation),
		"parallel borrow subscript on a non-container value (internal)");
}

static std::unordered_set<script_map*>& keyed_maps_here(engine& eng) {
	const parallel_region_table* const region = engine_access::parallel_state(eng).active_region;
	assert(region && "a worker's copy outlived its region, or a map that holds one as a key did");
	return *region->find_entry(std::this_thread::get_id())->keyed_maps;
}

} // namespace jai::detail

namespace jai {

void script_map::note_worker_key() {
	if (std::exchange(holds_worker_keys, true) || worker_copy) { return; }
	detail::keyed_maps_here(*owner).insert(this);
}

void script_map::forget_worker_keys() noexcept {
	if (!worker_copy) { detail::keyed_maps_here(*owner).erase(this); }
}

void script_map::return_worker_keys() {
	holds_worker_keys = false;
	for_each_unordered([](const value_type& entry) { const_cast<script_value&>(entry.first).hold_program_object(); });
}

} // namespace jai
