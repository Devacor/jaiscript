#pragma once

// Error census: how many of each band's segments end in an error, and with which texts. A segment that ends in an error compares only
// that error's text, not what its band was written to run, so a band that mostly ends in one is a coverage hole (a library the fuzz
// engine lacked, a generator's own mistake). The interpreter's run of each program; a budget or memory-cap stop is counted apart.

#include "fuzz_harness.hpp"

#include <cctype>
#include <map>
#include <string>

namespace jai::fuzz::error_census {

	struct band_errors {
		uint64_t segments = 0, errors = 0, stopped = 0;
		std::map<std::string, uint64_t> texts;
		std::map<std::string, uint64_t> first_seed;   // a seed that shows each text
	};

	// the error's first line, its numbers and quoted names folded, so one mistake is one row
	inline std::string normalized(const std::string& a_result) {
		std::string line = a_result.substr(0, a_result.find('\n'));
		if (line.rfind("ERROR ", 0) == 0) { line = line.substr(6); }
		std::string result;
		bool digits = false;
		for (const char c : line) {
			if (std::isdigit(static_cast<unsigned char>(c))) {
				if (!digits) { result += 'N'; }
				digits = true;
			} else {
				result += c;
				digits = false;
			}
		}
		if (result.size() > 100) { result.resize(100); }
		return result;
	}

	inline void tally(const program& p, const run_outcome& r, std::map<std::string, band_errors>& a_bands) {
		for (size_t i = 0; i < r.segment_results.size(); ++i) {
			band_errors& b = a_bands[i < p.labels.size() ? p.labels[i] : "segment " + std::to_string(i)];
			++b.segments;
			const std::string& text = r.segment_results[i];
			if (text.rfind("ERROR ", 0) != 0) { continue; }
			if (contains_ci(text, "budget exceeded") || contains_ci(text, "memory cap exceeded")) { ++b.stopped; continue; }
			++b.errors;
			const std::string key = normalized(text);
			if (++b.texts[key] == 1) { b.first_seed[key] = p.seed; }
		}
	}

	inline run_outcome interpreter_run(const program& p, double a_budget_seconds) {
		run_config cfg;
		cfg.budget_seconds = a_budget_seconds;
		return run_program(p, cfg);
	}

	inline double share(const band_errors& b) { return b.segments ? static_cast<double>(b.errors) / static_cast<double>(b.segments) : 0.0; }

} // namespace jai::fuzz::error_census
