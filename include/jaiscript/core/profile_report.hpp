#pragma once

#ifndef __JAISCRIPT_CORE_PROFILE_REPORT_HPP__
#define __JAISCRIPT_CORE_PROFILE_REPORT_HPP__

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jai {

	namespace detail { struct profile_report_builder; }

	// What a row of a profile names: a script function (a lambda and the program's top level included), a function or method
	// the host bound (the standard library's bound functions too), a builtin method of a string, array or map, a section
	// (profile::scoped), or a place the profiler books on its own ([sleep], [parallel worker], [parallel join], [...])
	enum class profile_kind : uint8_t { script, host, builtin, section, marker };

	struct profile_function {
		std::string name;
		std::string file;
		uint32_t line = 0;    // where the function's body starts; 0 when it has none
		profile_kind kind = profile_kind::script;
		uint64_t calls = 0;   // a host function's or a builtin's calls while profiling (exact); 0 for the rest
	};

	// One call path: its parent's row (the root, row 0, has none) and the time sampled with this path as the stack
	struct profile_node {
		uint32_t parent = 0;
		uint32_t function = 0;
		uint64_t self_ns = 0;
		uint64_t late_ns = 0;   // the part that arrived in one poll gap longer than the interval
		uint64_t samples = 0;
	};

	// The time sampled with a line as the innermost: a script function's line where its poll fell, or the line that called a
	// host function or a builtin
	struct profile_line {
		uint32_t function = 0;
		uint32_t line = 0;
		uint64_t self_ns = 0;
	};

	struct profile_section {
		std::string name;
		uint64_t entries = 0;
		uint64_t wall_ns = 0;
		uint64_t sampled_ns = 0;
	};

	struct profile_counter {
		std::string name;
		uint64_t count = 0;
	};

	// engine::profile_report(): a snapshot the host keeps after the engine is gone. Times are measurements of one run on one
	// machine; counts (samples under engine_access::profile_every_poll, calls, entries, counters) are facts of the program
	class profile_report {
	public:
		bool sampled() const { return sampled_; }                 // false: the interpreter, or no sample was taken
		uint64_t sampled_ns() const { return sampled_ns_; }
		uint64_t samples() const { return samples_; }
		uint64_t late_ns() const { return late_ns_; }
		uint64_t late_samples() const { return late_samples_; }
		uint64_t wall_ns() const { return wall_ns_; }             // from profile(true) to profile(false), or to this report
		uint64_t interval_ns() const { return interval_ns_; }
		uint32_t threads() const { return threads_; }             // the backends that sampled: the engine's and its parallel workers
		bool exact_cadence() const { return exact_cadence_; }     // a step budget kept the polls' cadence: samples were charged where they fell
		bool debugger_armed() const { return debugger_armed_; }
		const std::string& backend() const { return backend_; }
		const std::vector<profile_function>& functions() const { return functions_; }
		const std::vector<profile_node>& tree() const { return tree_; }
		const std::vector<profile_line>& lines() const { return lines_; }
		const std::vector<profile_section>& sections() const { return sections_; }
		const std::vector<profile_counter>& counters() const { return counters_; }

		std::string text(size_t top = 25) const;   // the tables `jaiscript --profile` prints
		std::string speedscope() const;            // one speedscope document (https://www.speedscope.app/file-format-schema.json)

	private:
		friend struct detail::profile_report_builder;
		bool sampled_ = false;
		bool exact_cadence_ = false;
		bool debugger_armed_ = false;
		uint32_t threads_ = 0;
		uint64_t sampled_ns_ = 0;
		uint64_t samples_ = 0;
		uint64_t late_ns_ = 0;
		uint64_t late_samples_ = 0;
		uint64_t wall_ns_ = 0;
		uint64_t interval_ns_ = 0;
		std::string backend_;
		std::vector<profile_function> functions_;
		std::vector<profile_node> tree_;
		std::vector<profile_line> lines_;
		std::vector<profile_section> sections_;
		std::vector<profile_counter> counters_;
	};

} // namespace jai

#endif // __JAISCRIPT_CORE_PROFILE_REPORT_HPP__
