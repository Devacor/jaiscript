#pragma once

#ifndef __JAISCRIPT_DETAIL_PROFILER_HPP__
#define __JAISCRIPT_DETAIL_PROFILER_HPP__

#include <jaiscript/core/profile_report.hpp>
#include <jaiscript/core/strong_ptr.hpp>
#include <jaiscript/core/types.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace jai { class execution_backend; }

// The script profiler's state (library-internal; the host sees core/profile_report.hpp). A backend samples into its own state while
// the engine profiles; the engine merges every state of the session into one report (profile.cpp). Nothing here is static: a state
// belongs to one backend and only the thread running that backend writes it.
namespace jai::detail {

	inline constexpr int64_t k_profile_interval_ns = 1000000;
	// A walk keeps the outermost frames and the innermost ones, with one [...] row for the frames between
	inline constexpr size_t k_profile_walk_outer = 32;
	inline constexpr size_t k_profile_walk_inner = 224;
	// Past this many call paths a sample's path ends in one [truncated] row under the deepest path that fits
	inline constexpr size_t k_profile_node_cap = 65536;
	// Distinct names a profile's functions, sections and counters may hold; past it new names share one [other] row
	inline constexpr size_t k_profile_name_cap = 4096;
	// A marker's name past this many bytes is cut there (at a character's start)
	inline constexpr size_t k_profile_marker_name_bytes = 256;

	struct profile_state;

	// A frame of a call path, by text: what a parallel region's workers root their samples under
	struct profile_frame_key {
		std::string name;
		std::string file;
		uint32_t line = 0;
		profile_kind kind = profile_kind::script;
	};

	struct profile_state {
		struct function_row {
			std::string name;
			std::string file;
			uint32_t line = 0;
			profile_kind kind = profile_kind::script;
			uint64_t calls = 0;
		};
		struct node_row {
			uint32_t parent = 0;
			uint32_t function = 0;
			uint64_t self_ns = 0;
			uint64_t late_ns = 0;
			uint64_t samples = 0;
		};
		// A row above a frame of the backend's stack that is not a frame of it: a host call in progress (the script it calls back runs
		// under it) or a running section. opener: the stack's depth when it opened; the walk places it above that frame
		struct open_row {
			uint32_t function = 0;
			size_t opener = 0;
			bool running = true;
		};

		std::vector<function_row> functions;
		std::unordered_map<std::string, uint32_t> function_index;
		std::vector<node_row> nodes{node_row{}};
		std::unordered_map<uint64_t, uint32_t> children;   // parent << 32 | function
		std::unordered_map<uint64_t, uint64_t> line_ns;    // function << 32 | line
		std::vector<open_row> open;

		// The markers (profile::scoped, profile::count): a section's entries are exact and its wall time a stopwatch's; its function is
		// the row a walk places above the opener's frame while the section runs
		struct section_row {
			std::string name;
			uint32_t function = 0;
			uint64_t entries = 0;
			uint64_t wall_ns = 0;
		};
		struct counter_row {
			std::string name;
			uint64_t count = 0;
		};
		struct text_hash {
			using is_transparent = void;
			size_t operator()(std::string_view a_text) const noexcept { return std::hash<std::string_view>()(a_text); }
		};
		std::vector<section_row> sections;
		std::vector<counter_row> counters;
		std::unordered_map<std::string, uint32_t, text_hash, std::equal_to<>> section_index;
		std::unordered_map<std::string, uint32_t, text_hash, std::equal_to<>> counter_index;
		// a literal name's row by its site, checked against the row's name (a site's address can be another site's later)
		struct marker_memo {
			const void* site = nullptr;
			uint32_t row = 0;
		};
		static constexpr size_t k_marker_memos = 64;
		marker_memo section_memos[k_marker_memos];
		marker_memo counter_memos[k_marker_memos];
		// The running sections of a sampling backend, in the order they started. A section whose last copy died on another thread stays
		// here, its node alive, until the state closes it (reap_sections, end_sections)
		std::vector<profile_section_record*> running;
		// the blocks of the state's ended records, for its next sections (the state's thread alone takes and returns them)
		static constexpr size_t k_parked_sections = 64;
		std::vector<control_block<profile_section_record>*> parked_sections;
		uint64_t epoch = 1;                             // moves when the state's sections end (end_sections): a record of an earlier one is inert
		std::thread::id thread;                         // where the state's sections open: the one thread that stops, starts and closes them
		execution_backend* owner = nullptr;             // the backend attached to the state: a section's edge is its sample point
		uint32_t root = 0;   // where this backend's paths start: a parallel worker's region roots it under the region's caller

		// The sampler. Clock values are steady_clock ticks; acc_ns is the script time since the last sample, debt_ns the time the
		// host calls were charged that the next polls' gaps still hold, script_ns every poll gap's script time so far
		int64_t interval_ns = k_profile_interval_ns;
		int64_t last_tick = 0;
		int64_t acc_ns = 0;
		int64_t debt_ns = 0;
		uint64_t script_ns = 0;
		bool every_poll = false;   // engine_access::profile_every_poll: each due poll a sample of weight 1, no jitter, its stretches read off execution_limits::host_tick_skew
		uint64_t rng = 0x9E3779B97F4A7C15ull;

		// A due sample waits k_sample_looks ticks: each of them, and each return between, looks at the stack and ends the stretch since the last
		// look, and the sample goes to one of the stretches, each as likely as it is long (vm_profile.cpp)
		static constexpr uint32_t k_sample_looks = 128;
		struct waiting_sample {
			uint32_t looks = 0;     // the ticks it still waits; 0: no sample is due
			bool late = false;
			uint32_t node = 0;      // the stack it goes to so far: the poll's own until a stretch takes it
			uint32_t function = 0;
			uint32_t line = 0;
			int64_t until_ns = 0;   // it waits no longer than acc_ns takes to this
			uint64_t since = 0;     // the stretch clock at the last look, and the stretches' sum
			uint64_t seen = 0;
		} waiting;

		uint32_t host_depth = 0;   // the host calls open on the backend: an entry inside one is a callback, which keeps the clock running
		uint32_t marker_host_depth = 0;   // the host call in progress at that depth is a marker's (its entry, a section's method): no row
		uint64_t polls = 0;
		uint64_t samples = 0;
		uint64_t sampled_ns = 0;
		uint64_t late_ns = 0;
		uint64_t late_samples = 0;
		bool exact_cadence = false;
		bool debugger_armed = false;
		bool sampler = false;   // a backend that samples (the vm); the interpreter's state holds what its markers count

		// The vm's memos: a chunk's function row, checked against its code as coverage's rows are; a host call site's row
		struct chunk_memo {
			const void* code = nullptr;
			size_t size = 0;
			uint32_t function = 0;
		};
		std::unordered_map<const void*, chunk_memo> chunk_rows;
		struct host_key {
			const void* site = nullptr;
			const void* detail = nullptr;
			uint8_t kind = 0;
			bool operator==(const host_key& a_other) const noexcept { return site == a_other.site && detail == a_other.detail && kind == a_other.kind; }
		};
		struct host_key_hash {
			size_t operator()(const host_key& a_key) const noexcept {
				return std::hash<const void*>()(a_key.site) ^ (std::hash<const void*>()(a_key.detail) * 31u) ^ a_key.kind;
			}
		};
		std::unordered_map<host_key, uint32_t, host_key_hash> host_rows;
		host_key last_host_key;
		uint32_t last_host_row = UINT32_MAX;

		profile_state() = default;
		~profile_state();
		profile_state(const profile_state&) = delete;
		profile_state& operator=(const profile_state&) = delete;

		uint32_t section_named(std::string_view a_name, const void* a_site = nullptr);
		uint32_t counter_named(std::string_view a_name, const void* a_site = nullptr);
		// profile::count: the add saturates, and a count below zero adds nothing
		void count(std::string_view a_name, int64_t a_by, const void* a_site = nullptr);
		// profile::scoped: a running section's node, entered once; self is the state
		static strong_ptr<profile_section_record> open_section(const std::shared_ptr<profile_state>& a_self, std::string_view a_name, const void* a_site = nullptr);
		// A marker reached through a host call (the entry called as written, a section's stop or start): the innermost host call in
		// progress is that call, which is no row and takes no sample
		void marker_called() {
			if (host_depth != 0) {
				marker_host_depth = host_depth;
				open.back().running = false;
			}
		}
		// the sections whose handles died on another thread close where they were dropped
		void reap_sections();
		// Every section of the state stops where it stands and goes inert: the session's end, a worker's region's, the engine's
		void end_sections();
		uint32_t intern(std::string_view a_name, std::string_view a_file, uint32_t a_line, profile_kind a_kind);
		uint32_t child(uint32_t a_parent, uint32_t a_function);
		uint32_t path(uint32_t a_from, const std::vector<profile_frame_key>& a_frames);
		void charge(uint32_t a_node, uint32_t a_line_function, uint32_t a_line, uint64_t a_ns, bool a_late);
		void charge_host(uint32_t a_node, uint32_t a_line_function, uint32_t a_line, uint64_t a_ns);
		uint64_t random() noexcept {   // xorshift
			rng ^= rng << 13;
			rng ^= rng >> 7;
			rng ^= rng << 17;
			return rng;
		}
		// the next due poll's distance changes after every sample, so a loop whose ticks divide 1024 is not sampled at one tick forever
		uint32_t phase() noexcept { return every_poll ? 0 : static_cast<uint32_t>(random() % (1023u - k_sample_looks)); }
	};

	int64_t profile_ticks_to_ns(int64_t a_ticks) noexcept;
	int64_t profile_clock_now() noexcept;
	uint64_t profile_stretch_clock() noexcept;   // the finest clock there is, in its own unit: a stretch between two looks is tens of nanoseconds

	// The report of a session's states: the engine's backend first, then its parallel workers'. now: the clock a section still running
	// is read at (0: no state is attached any more)
	profile_report build_profile_report(const std::vector<std::shared_ptr<profile_state>>& a_states, uint64_t a_wall_ns, std::string a_backend, int64_t a_now = 0);

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_PROFILER_HPP__
