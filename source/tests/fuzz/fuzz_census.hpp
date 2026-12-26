#pragma once

// The register census of generated programs: per segment (a band, the main program, the reload), the bodies the vm translated into
// register form and the ones it refused, read from the listing sink in every build. A census build (JAISCRIPT_VM_COVERAGE) adds the
// operations the stack loop executed. A band whose bodies stay on the stack is blind to every bug that fires only in registers.

#include "fuzz_generator.hpp"
#include "fuzz_harness.hpp"
#include "fuzz_order_band.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace jai::fuzz::census {

	struct segment_facts {
		std::string label;
		uint64_t bodies = 0;                          // register bodies made while the segment ran
		std::vector<std::string> refused;             // per body the translator refused: why
		bool census = false;
		vm_coverage_totals totals;                    // a census build: the segment's executed operations
		std::array<uint64_t, sizeof(cell_counters) / sizeof(unsigned long long)> counters{};   // every cell counter's growth while the segment ran
		std::map<std::string, uint64_t> opcodes;      // a census build: per opcode, the stack loop's executions
	};

	static_assert(sizeof(cell_counters) % sizeof(unsigned long long) == 0, "cell_counters is a row of counters");
	inline std::array<uint64_t, sizeof(cell_counters) / sizeof(unsigned long long)> counter_words(const cell_counters& c) {
		std::array<uint64_t, sizeof(cell_counters) / sizeof(unsigned long long)> out{};
		std::memcpy(out.data(), &c, sizeof c);
		return out;
	}

	// a count as the coverage report prints it ("123", "12.34M")
	inline uint64_t report_number(const std::string& t) {
		if (t.empty()) return 0;
		if (t.back() == 'M') return static_cast<uint64_t>(std::stod(t.substr(0, t.size() - 1)) * 1e6);
		return std::stoull(t);
	}

	// the coverage report's "instructions by opcode" section
	inline void read_coverage_report(const std::string& report, segment_facts& f) {
		std::istringstream in(report);
		std::string line;
		bool in_opcodes = false;
		while (std::getline(in, line)) {
			if (line.rfind("-- ", 0) == 0) { in_opcodes = line.rfind("-- instructions by opcode", 0) == 0; continue; }
			if (line.empty()) { in_opcodes = false; continue; }
			std::istringstream words(line);
			std::string name, count;
			if (in_opcodes && words >> name >> count) { f.opcodes[name] += report_number(count); }
		}
	}

	inline std::string segment_label(const program& p, size_t i) { return i < p.labels.size() ? p.labels[i] : "segment " + std::to_string(i); }

	// "== reg <name> (<n> words from ..." and "== reg <name> refused at <ip>: <why> ==" (disassembler.cpp, vm_backend.cpp)
	inline void read_listing(const std::string& listing, segment_facts& f) {
		std::istringstream in(listing);
		std::string line;
		while (std::getline(in, line)) {
			if (line.rfind("== reg ", 0) != 0) continue;
			const size_t at = line.find(" refused at ");
			if (at == std::string::npos) { ++f.bodies; continue; }
			const size_t why = line.find(": ", at);
			f.refused.push_back(why == std::string::npos ? "?" : line.substr(why + 2, line.rfind(" ==") - why - 2));
		}
	}

	// runs the program on the vm alone, its bodies in registers, the facts per segment
	inline std::vector<segment_facts> measure(const program& p, double budget_seconds, bool proofs = true, bool* budget_hit = nullptr) {
		std::vector<segment_facts> out;
		segment_facts current;
		cell_counters before{};
		const bool census = engine::vm_coverage_available();
		run_config cfg;
		cfg.use_vm = true;
		cfg.budget_seconds = budget_seconds;
		cfg.proofs = proofs;
		cfg.on_engine = [&](engine& e) {
			detail::engine_access::register_vm(e, true);
			e.disassembly_sink([&current](const std::string& listing, const std::string&) { read_listing(listing, current); });
			if (census) e.vm_coverage_reset();
		};
		cfg.after_segment = [&](size_t i, engine& e) {
			const cell_counters now = detail::engine_access::cells_counters(e);
			current.label = segment_label(p, i);
			{
				const auto a = counter_words(now), b = counter_words(before);
				for (size_t k = 0; k < a.size(); ++k) current.counters[k] = a[k] - b[k];
			}
			before = now;
			if (census) { current.census = true; current.totals = e.vm_coverage_summary(); read_coverage_report(e.vm_coverage_report(100000), current); e.vm_coverage_reset(); }
			out.push_back(std::move(current));
			current = segment_facts{};
		};
		const run_outcome r = run_program(p, cfg);
		if (budget_hit) *budget_hit = r.budget_hit;
		return out;
	}

	struct band_stats {
		uint64_t segments = 0, in_registers = 0, bodies = 0, budget = 0;
		uint64_t ops = 0;                                            // a census build: the stack loop's operations
		std::map<std::string, uint64_t> refused_bodies, refused_segments;   // a refusal: bodies it refused, segments it refused one in
		std::map<std::string, uint64_t> family_ops;                  // a census build: the stack loop's operations by instruction family
		std::array<uint64_t, sizeof(cell_counters) / sizeof(unsigned long long)> counters{}, counter_segments{};
		std::map<std::string, std::pair<uint64_t, uint64_t>> opcodes;   // executions, segments

		void add(const segment_facts& f, bool budget_hit) {
			++segments;
			for (size_t k = 0; k < counters.size(); ++k) { counters[k] += f.counters[k]; counter_segments[k] += f.counters[k] ? 1 : 0; }
			for (const auto& [name, n] : f.opcodes) { auto& e = opcodes[name]; e.first += n; e.second += n ? 1 : 0; }
			budget += budget_hit ? 1 : 0;
			in_registers += f.bodies ? 1 : 0;
			bodies += f.bodies;
			std::map<std::string, bool> seen;
			for (const auto& o : f.refused) { ++refused_bodies[o]; if (!seen[o]) { seen[o] = true; ++refused_segments[o]; } }
			if (!f.census) return;
			ops += f.totals.operations;
			for (const auto& [k, n] : f.totals.families) family_ops[k] += n;
		}
		double pct(uint64_t part) const { return segments ? 100.0 * static_cast<double>(part) / static_cast<double>(segments) : 0.0; }
	};

	inline std::string percent(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f%%", v); return b; }

	inline std::string ranked(const std::map<std::string, uint64_t>& m, size_t top, uint64_t whole, const char* unit) {
		std::vector<std::pair<uint64_t, std::string>> v;
		for (const auto& [k, n] : m) v.emplace_back(n, k);
		std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
		std::string s;
		for (size_t i = 0; i < v.size() && i < top; ++i) {
			s += "      " + std::to_string(v[i].first) + " " + unit;
			if (whole) s += " (" + percent(100.0 * static_cast<double>(v[i].first) / static_cast<double>(whole)) + ")";
			s += "  " + v[i].second + "\n";
		}
		return s;
	}

	inline std::string report(const std::vector<std::pair<std::string, band_stats>>& bands, size_t top = 6) {
		std::ostringstream o;
		const bool census = engine::vm_coverage_available();
		o << "band        segments  >=1 register body  bodies  refused" << (census ? "  stack operations" : "") << "\n";
		for (const auto& [name, b] : bands) {
			uint64_t refused = 0;
			for (const auto& [why, n] : b.refused_bodies) refused += n;
			char line[256];
			std::snprintf(line, sizeof line, "%-11s %8llu  %18s  %6llu  %7llu", name.c_str(), static_cast<unsigned long long>(b.segments), percent(b.pct(b.in_registers)).c_str(),
			              static_cast<unsigned long long>(b.bodies), static_cast<unsigned long long>(refused));
			o << line;
			if (census) o << "  " << b.ops;
			if (b.budget) o << "  (" << b.budget << " budget-hit)";
			o << "\n";
		}
		for (const auto& [name, b] : bands) {
			if (!b.refused_bodies.empty()) o << "\n[" << name << "] refused bodies by reason (segments with one):\n" << ranked(b.refused_segments, top, b.segments, "segments");
			if (census) o << "\n[" << name << "] the stack loop's operations by instruction family:\n" << ranked(b.family_ops, top, b.ops, "ops");
		}
		return o.str();
	}

	// the census as rows for a tool: counters by index (jaiscript_fwd.hpp's cell_counters order), opcodes, refusals, instruction families
	inline void dump(const std::vector<std::pair<std::string, band_stats>>& bands, const std::string& path) {
		std::ofstream o(path);
		for (const auto& [name, b] : bands) {
			o << name << "\tsegments\t" << b.segments << "\t" << b.in_registers << "\t" << b.bodies << "\n";
			for (size_t k = 0; k < b.counters.size(); ++k) o << name << "\tcounter\t" << k << "\t" << b.counters[k] << "\t" << b.counter_segments[k] << "\n";
			for (const auto& [op, e] : b.opcodes) o << name << "\top\t" << op << "\t" << e.first << "\t" << e.second << "\n";
			for (const auto& [k, n] : b.refused_bodies) o << name << "\trefused\t" << k << "\t" << n << "\t" << b.refused_segments.at(k) << "\n";
			for (const auto& [k, n] : b.family_ops) o << name << "\tfamily\t" << k << "\t" << n << "\n";
		}
	}

	// a part's segments over a range of seeds (the smoke test's measure): how many made a register body, and the bodies refused
	inline band_stats part_stats(const std::string& label, uint64_t first_seed, uint64_t count, band_mode element, band_mode math, band_mode call_args,
	                             band_mode blocks, double budget_seconds, int max_depth = 3) {
		band_stats b;
		for (uint64_t seed = first_seed; seed < first_seed + count; ++seed) {
			const program p = generate_program(seed, max_depth, element, math, call_args, blocks);
			bool budget_hit = false;
			for (const auto& f : measure(p, budget_seconds, true, &budget_hit)) if (f.label == label) b.add(f, budget_hit);
		}
		return b;
	}
	inline band_stats order_stats(uint64_t first_seed, uint64_t count, bool argument_hazards, double budget_seconds) {
		band_stats b;
		for (uint64_t seed = first_seed; seed < first_seed + count; ++seed) {
			bool budget_hit = false;
			for (const auto& f : measure(order::generate(seed, argument_hazards).original, budget_seconds, true, &budget_hit)) b.add(f, budget_hit);
		}
		return b;
	}

} // namespace jai::fuzz::census
