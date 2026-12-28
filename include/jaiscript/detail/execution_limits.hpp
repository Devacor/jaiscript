#pragma once

#ifndef __JAISCRIPT_DETAIL_EXECUTION_LIMITS_HPP__
#define __JAISCRIPT_DETAIL_EXECUTION_LIMITS_HPP__

#include <jaiscript/jaiscript_fwd.hpp>
#include <jaiscript/core/checked_result.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/strong_ptr.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace jai::detail {

	// Execution-limit state shared VERBATIM by both backends and the shared builtin
	// methods (parity by construction). The engine owns one instance; the active
	// backend caches a pointer to it, so reentrant executes share the outer run's
	// allowance. Instance state only - never static (zero-statics/multi-engine rule).
	struct execution_limits;
	struct memory_account;
	// The cold halves of the cap's checks: the home thread first folds in what other threads gave back (memory_fold), then looks again
	bool memory_over_after_fold(execution_limits& limits) noexcept;
	bool memory_admits_after_fold(execution_limits& limits, size_t bytes) noexcept;

	struct execution_limits {
		// Per-engine configuration, not process-wide mutable state; hosts can override either.
		int interpreter_call_depth_limit = 256;
		int vm_call_depth_limit = 250000;   // a backstop: the memory cap and the execution budget bound a recursion first
		// The vm's call path compares the depth against this gate: the cap, or the next frame-storage charge below it
		int vm_depth_gate = 0;
		size_t vm_frame_bytes = 0;   // frame storage charged to memory_used this execute

		// Terminal-error latch: while set, EVERY script catch handler is skipped -
		// try/catch, catch-all, nested, catches inside coroutines/lambdas, and catches
		// in outer scripts around a failing reentrant execute(). The failure unwinds
		// to the outermost host execute()/next() boundary, which reports it normally.
		// Budget overruns latch this ALWAYS (scripts can never catch a timeout).
		// Cleared only by a non-reentrant prepare_for_execution or a host-level resume.
		bool terminal_error = false;

		// The longest NUL scan one binary::reader read runs (engine::binary_scan_limit); only the host sets it
		size_t binary_scan_limit = size_t(1) << 20;
		// The bytes one template() render may write (engine::template_output_limit) and one untrusted_template render
		// (engine::untrusted_template_output_limit); 0 = no limit
		size_t template_output_limit = size_t(10) << 20;
		size_t untrusted_template_output_limit = size_t(1) << 20;
		// The evaluation steps one untrusted_template render may take (engine::untrusted_template_step_limit); 0 = no limit
		size_t untrusted_template_step_limit = size_t(10000000);
		// The engine's clock sample: a real steady_clock reading (ticks) written where the engine reads that clock anyway -
		// every host entry (the reading the budget deadline starts from), the budget check's periodic samples (every 1024
		// ticks, budget or not) and a time:: read of the system clock; never by a host engine_time::source. The import window reads
		// it instead of the clock; clock_samples counts the writes
		int64_t sampled_now = 0;
		uint64_t clock_samples = 0;
		void note_clock_sample(std::chrono::steady_clock::time_point now) noexcept {
			sampled_now = now.time_since_epoch().count();
			++clock_samples;
		}
		// The engine-wide import check pass (engine::import_skips): open while every import reached stats its modules; no
		// new pass opens while sampled_now is before import_window_until. A top-level execute or resume closes it.
		bool import_pass_open = false;
		int64_t import_window_until = 0;

		// Script memory accounting (engine::memory_cap): the bytes the engine's counted payloads hold NOW. A string, utf8_string,
		// array, map or function node and a script instance's block are charged their measure where they are made and where they
		// grow, and a release gives back what was charged (strong_ptr.hpp's charged_last_release, the instance block's header), so
		// the count is live and lasts across executes. The vm's frame backstop is the one charge that is not a payload's: it goes
		// back when the entry ends. Payloads made while no cap is armed hold no charge until they next grow under one. The count is
		// compared with the cap where the budget is polled (back-edges, calls, a builtin's work chunks) and at each concatenation;
		// a request sized by an argument asks before it allocates (memory_admits)
		size_t memory_used = 0;
		size_t memory_limit = SIZE_MAX;     // effective limit (SIZE_MAX = unlimited)
		size_t memory_cap = 0;              // configured cap in bytes (0 = unlimited)
		memory_account* account = nullptr;  // where a counted payload's release finds this engine's count (the workers' copies name it too)
		// A parallel region's worker slot: what its bodies charge also reaches the account, which the join folds into the count, and
		// what the running body charged less what it let go (signed: a body may free what an earlier one kept)
		bool region_worker = false;
		int64_t body_net = 0;
		uint32_t memory_raises = 0;
		// Work the engine's builtins have done since the clock was last read for them, in units, below a chunk
		// (detail/work_budget.hpp)
		uint32_t work_units = 0;
		uint64_t memory_cap_symbol_id = 0;  // interned decimal cap size for error text

		// Copy all host-configured limits to a cloned engine (one site so new limits are never missed).
		void copy_config_from(const execution_limits& src) noexcept {
			interpreter_call_depth_limit = src.interpreter_call_depth_limit;
			vm_call_depth_limit = src.vm_call_depth_limit;
			binary_scan_limit = src.binary_scan_limit;
			template_output_limit = src.template_output_limit;
			untrusted_template_output_limit = src.untrusted_template_output_limit;
			untrusted_template_step_limit = src.untrusted_template_step_limit;
		}

		bool memory_armed() const noexcept { return memory_limit != SIZE_MAX; }
		// Whether `bytes` more fit under the cap: what a request sized by an argument asks before it allocates (false: the caller
		// raises and nothing is made). The charge itself is the made payload's (the resyncs below)
		JAI_FORCEINLINE bool memory_admits(size_t bytes) noexcept {
			return memory_used + bytes <= memory_limit || memory_admits_after_fold(*this, bytes);
		}
		// The check for count items of `each` bytes. A total past size_t is past any cap; with no cap the allocation itself reports it.
		bool memory_admits_items(size_t count, size_t each) noexcept {
			if (each != 0 && count > (SIZE_MAX - memory_used) / each) [[unlikely]] { return memory_limit == SIZE_MAX; }
			return memory_admits(count * each);
		}
		JAI_FORCEINLINE bool memory_tripped() noexcept { return memory_used > memory_limit && memory_over_after_fold(*this); }

		// engine::execution_step_budget: budget checks one host entry may take (0 = unlimited), counted on the engine thread
		uint64_t step_budget = 0;
		uint64_t steps_taken = 0;
		bool step_budget_spent() noexcept { return step_budget != 0 && ++steps_taken > step_budget; }
		bool step_budget_overrun() const noexcept { return step_budget != 0 && steps_taken > step_budget; }

		// engine::cleanup_budget_fraction: after a budget overrun the destructor bodies the unwind runs share one allowance, this share of
		// each armed budget (its time, its checks), armed at the overrun and polled where the budget is; spent, the bodies still to run
		// are skipped. budget_ticks is the armed execution budget in steady_clock ticks; cleanup_depth counts the bodies running on it
		double cleanup_fraction = 0.1;
		int64_t budget_ticks = 0;
		bool cleanup_armed = false;
		bool cleanup_spent = false;
		int cleanup_depth = 0;
		int64_t cleanup_until = 0;
		uint64_t cleanup_steps_until = 0;
		void arm_cleanup(std::chrono::steady_clock::time_point now) noexcept {
			if (cleanup_armed) { return; }
			cleanup_armed = true;
			cleanup_spent = cleanup_fraction <= 0.0;
			cleanup_until = now.time_since_epoch().count() + static_cast<int64_t>(cleanup_fraction * static_cast<double>(budget_ticks));
			const double share = cleanup_fraction * static_cast<double>(step_budget);
			const uint64_t whole = static_cast<uint64_t>(share);
			cleanup_steps_until = steps_taken + whole + (static_cast<double>(whole) < share ? 1 : 0);
		}
		// a poll after the overrun: the script's own code stays spent; a destructor body runs while the allowance lasts
		bool cleanup_poll_spent(std::chrono::steady_clock::time_point now, bool armed, bool step = true) noexcept {
			if (cleanup_depth == 0) { return true; }
			const bool steps_over = step_budget != 0 && (step ? ++steps_taken : steps_taken) > cleanup_steps_until;
			if (!cleanup_spent && (steps_over || (armed && now.time_since_epoch().count() >= cleanup_until))) { cleanup_spent = true; }
			if (cleanup_spent) { terminal_error = true; }
			return cleanup_spent;
		}

		// The call of a jai::exclude_execution_time binding the thread is in (detail/host_time.hpp): the coarse-clock tick it
		// began at, 0 outside one. What this entry's such calls were credited, in ticks (a parallel region's join reads its
		// workers'). And a tick count added to every coarse-clock read: a test's clock runs ahead by it.
		uint64_t host_since = 0;
		uint64_t host_ticks_credited = 0;
		uint64_t host_tick_skew = 0;

		void reset_for_execute() noexcept {
			terminal_error = false;
			steps_taken = 0;
			cleanup_armed = false;
			cleanup_spent = false;
			cleanup_depth = 0;
			work_units = 0;
			host_ticks_credited = 0;
			vm_depth_gate = 0;
			memory_used -= std::min(memory_used, vm_frame_bytes);
			vm_frame_bytes = 0;
			if (!region_worker) { memory_limit = memory_cap ? memory_cap : SIZE_MAX; }   // a worker keeps its region's slice
			memory_raises = 0;
			import_pass_open = false;
		}
	};

	// The measures engine::memory_cap charges, rounded up to whole units: a string or utf8_string's bytes and box, an array's node and
	// its room (its elements or its capacity, whichever is more, at the element's stride), a map's entries and node, a function's
	// node. A payload's elements count themselves
	constexpr size_t charge_units_of(size_t bytes) noexcept { return bytes / k_charge_unit + (bytes % k_charge_unit != 0); }
	constexpr size_t rounded_charge(size_t bytes) noexcept { return charge_units_of(bytes) * k_charge_unit; }
	constexpr size_t string_charge(size_t bytes) noexcept { return rounded_charge(sizeof(homed_block<std::string>) + bytes); }

	// Each charges a payload made or grown on this thread to its measure while a cap is armed: the box or node's record (its weak
	// word) and the count move by the difference. The resyncs that take `deny` refuse, changing nothing, a growth past the cap (the
	// caller raises); the others count it, and the next comparison raises. Out of line: only an armed cap reaches them
	void memory_charge_string(execution_limits& limits, strong_ptr<std::string>& box) noexcept;
	void memory_charge_utf8(execution_limits& limits, strong_ptr<script_utf8>& box) noexcept;
	bool memory_charge_array(execution_limits& limits, script_array& node, size_t elements, bool deny) noexcept;
	void memory_charge_map(execution_limits& limits, script_map& map, size_t entries) noexcept;
	void memory_charge_function(execution_limits& limits, strong_ptr<script_function_node>& node) noexcept;
	// A function value the engine keeps for itself (the VM's constructor dispatcher) gives its charge back: no script value holds it
	void memory_uncharge_function(execution_limits& limits, const script_value& function) noexcept;
	// The engine's account (value.cpp): opened with the engine, rehomed with its pools, told when a parallel region runs, and closed at
	// teardown, after which it lives on only while payloads a host kept still hold charges
	memory_account* memory_account_open(engine& eng, execution_limits& limits);
	void memory_account_close(memory_account* acct, execution_limits& limits) noexcept;
	void memory_account_rehome(memory_account* acct) noexcept;
	void memory_account_region(memory_account* acct, bool active) noexcept;
	// The body a worker ran ends: what it kept joins the region's kept total; true when that total passes the allowance left at the fork
	bool memory_body_kept_over(execution_limits& limits) noexcept;
	// A worker's next body starts: its count starts from nothing (whether a body trips follows from that body alone), and true when what
	// the region's bodies have kept passes the allowance (the body raises), which follows from the bodies alone at every worker count
	JAI_FORCEINLINE bool memory_body_starts(execution_limits& limits) noexcept {
		limits.memory_used = 0;
		return limits.memory_armed() && memory_body_kept_over(limits);
	}
	// The home thread folds what a parallel region's threads and other threads charged and gave back into the count (an entry, a
	// join, a raise's last look)
	void memory_fold(execution_limits& limits) noexcept;
	// A string or utf8_string value whose text changed in place: its box is charged what it holds now
	void memory_charge_text(execution_limits& limits, script_value& text) noexcept;
	JAI_FORCEINLINE void memory_note_text(execution_limits& limits, script_value& text) noexcept {
		if (limits.memory_armed()) [[unlikely]] { memory_charge_text(limits, text); }
	}
	// An array node about to take `added` more elements at once (a resize, an insert, an append of an array): false (nothing changed)
	// when that would pass the cap. A push needs none: its node is charged where its buffer grows (script_array::note_grown)
	bool memory_charge_array_growth(execution_limits& limits, script_array& node, size_t added) noexcept;
	JAI_FORCEINLINE bool memory_grow_array(execution_limits& limits, script_array& node, size_t added) noexcept {
		return !limits.memory_armed() || memory_charge_array_growth(limits, node, added);
	}

	// Number-free because backend caps and available native stacks can differ.
	// Allocation-free, including on workers whose symbolizer is frozen.
	inline error_propagator raise_call_depth() noexcept {
		return error_propagator{ make_error_code(runtime_error_code::max_recursion_depth),
			"Maximum recursion depth exceeded - possible infinite recursion" };
	}

	// The host thread's stack ran out below the call-depth cap (the interpreter recurses natively per script call, the vm on
	// host reentry and constructor phases): its own text, so the cap and the stack read apart. Allocation-free like the cap's.
	inline error_propagator raise_native_stack() noexcept {
		return error_propagator{ make_error_code(runtime_error_code::max_recursion_depth),
			"Native stack exhausted before the call-depth cap: the host thread's stack bounds this recursion" };
	}

	// Evaluation nested past the host thread's stack within one call (the source's own nesting, never a recursion of calls)
	inline error_propagator raise_nesting_depth() noexcept {
		return error_propagator{ make_error_code(runtime_error_code::max_recursion_depth), "Nesting too deep for the host thread's stack" };
	}

	// A started coroutine keeps its state (frames, environment, stack) while it is suspended: each start counts this much
	// against the memory cap on both backends (the vm's fiber stack growth past its first block counts as well)
	inline constexpr size_t k_coroutine_state_charge = 2048;

	// The vm charges its frames' storage to the memory allowance once per this many levels of depth
	inline constexpr int k_frame_charge_levels = 1000;

	// A `: this(...)` chain deeper than this is a delegation cycle (ill-formed in C++): both backends raise the recursion text
	inline constexpr size_t k_max_constructor_delegation_depth = 256;

	struct call_depth_guard {
		int& depth;
		explicit call_depth_guard(int& value) noexcept : depth(value) { ++depth; }
		~call_depth_guard() { --depth; }
		call_depth_guard(const call_depth_guard&) = delete;
		call_depth_guard& operator=(const call_depth_guard&) = delete;
	};

	// The budget that ran out names the knob that raises it: the step budget (engine::execution_step_budget) once its count is
	// spent, else the wall-clock one (engine::execution_budget). Both backends raise through this.
	// A destructor body during a budget overrun's unwind: it runs on the cleanup allowance with the terminal latch lifted (its own try
	// catches its own raise; the allowance running out latches it again), and none runs once the allowance is spent
	struct cleanup_body_scope {
		execution_limits* limits = nullptr;
		bool latched = false;
		bool skip = false;
		explicit cleanup_body_scope(execution_limits* a_limits) noexcept {
			if (!a_limits || !a_limits->cleanup_armed) { return; }
			if (a_limits->cleanup_spent) { skip = true; return; }
			limits = a_limits;
			latched = std::exchange(limits->terminal_error, false);
			++limits->cleanup_depth;
		}
		~cleanup_body_scope() {
			if (!limits) { return; }
			--limits->cleanup_depth;
			limits->terminal_error = latched || limits->terminal_error;
		}
		cleanup_body_scope(const cleanup_body_scope&) = delete;
		cleanup_body_scope& operator=(const cleanup_body_scope&) = delete;
	};

	inline error_propagator raise_execution_budget(const execution_limits& limits) noexcept {
		if (limits.cleanup_depth != 0 && limits.cleanup_spent) {   // a destructor body the cleanup allowance stopped: reported, the entry keeps its own error
			return error_propagator{ make_error_code(runtime_error_code::execution_budget_exceeded),
				std::string_view("Script cleanup budget exceeded - raise engine::cleanup_budget_fraction or keep destructors short") };
		}
		const bool steps = limits.step_budget_overrun();
		return error_propagator{ make_error_code(runtime_error_code::execution_budget_exceeded),
			steps ? std::string_view("Script execution budget exceeded - raise engine::execution_step_budget or break up the work")
			      : std::string_view("Script execution budget exceeded - raise engine::execution_budget or break up the work") };
	}

	// One read of the clock for a running entry: a clock sample, a step of the step budget, and the terminal latch (no script
	// catch takes a timeout) once the step budget or the armed deadline is spent. Each backend's periodic check and the
	// builtins' work polls (detail/work_budget.hpp) end here.
	inline bool budget_clock_spent(execution_limits& limits, bool armed, std::chrono::steady_clock::time_point deadline) noexcept {
		const auto now = std::chrono::steady_clock::now();
		limits.note_clock_sample(now);
		if (limits.cleanup_armed) [[unlikely]] { return limits.cleanup_poll_spent(now, armed); }
		if (limits.step_budget_spent() || (armed && now >= deadline)) [[unlikely]] {
			limits.terminal_error = true;
			limits.arm_cleanup(now);
			return true;
		}
		return false;
	}

	// A host entry about to hand the host a success: whether it outran its budget in work no check sampled (a host function,
	// the tail of a builtin). It takes no step: an entry that ends within its steps ends well.
	// inside: a coarser clock showed the budget cannot have passed, so the precise one is not read
	inline bool budget_overrun_at_return(execution_limits& limits, bool armed, std::chrono::steady_clock::time_point deadline, bool inside = false) noexcept {
		if (limits.cleanup_armed) [[unlikely]] { return limits.cleanup_poll_spent(std::chrono::steady_clock::now(), armed, false); }   // a return is no budget check
		if (!limits.step_budget_overrun() && (inside || !(armed && std::chrono::steady_clock::now() >= deadline))) [[likely]] { return false; }
		limits.terminal_error = true;
		limits.arm_cleanup(std::chrono::steady_clock::now());
		return true;
	}

	// Style-matched to the budget error text; {0} resolves to the interned cap size.
	inline constexpr std::string_view k_memory_cap_message =
		"Script memory cap exceeded ({0} bytes) - raise engine::memory_cap or break up the work";

	// The single raise point for memory-cap errors (identical text/semantics on both backends and in the shared builtin methods). The
	// first raise of a top-level execute lifts the allowance to one cap past the count for the rest of it, so a catch has room to
	// report and let go; the second latches terminal (ONE script catch per execute, then terminal)
	inline error_propagator raise_memory_cap(execution_limits& limits) noexcept {
		if (++limits.memory_raises >= 2) {
			limits.terminal_error = true;
		} else {
			const size_t from = std::max(limits.memory_limit, limits.memory_used);
			limits.memory_limit = from > SIZE_MAX - limits.memory_cap ? SIZE_MAX : from + limits.memory_cap;
		}
		return error_propagator{ make_error_code(runtime_error_code::memory_cap_exceeded),
			k_memory_cap_message, limits.memory_cap_symbol_id };
	}

	// The same raise for a native writer that reports by throwing (the text a script catches is the same)
	[[noreturn]] JAI_NOINLINE inline void throw_memory_cap(execution_limits& limits) {
		(void)raise_memory_cap(limits);
		std::string text(k_memory_cap_message);
		text.replace(text.find("{0}"), 3, std::to_string(limits.memory_cap));
		throw std::runtime_error(text);
	}

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_EXECUTION_LIMITS_HPP__
