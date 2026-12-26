#pragma once

// Busy band: what runs unasked (a copy constructor, a destructor, a class's operator) first runs loops over an array and a map, and a try, none of
// which anything observes. The step that copies, drops or compares keeps no address of the vm's stacks across that, or its answer changes. Its own
// RNG stream and name prefix `zbz`: the main program's draws are unchanged.

#include "fuzz_harness.hpp"

#include <regex>
#include <string>

namespace jai::fuzz {

	class busy_band {
	public:
		explicit busy_band(uint64_t seed) : rng_(mix64(seed + 0x3C6EF372FE94F82BULL)) {}

		bool roll() { return rng_.chance(25); }

		void apply(program& p) {
			for (std::string& segment : p.segments) { segment = busy(segment); }
			for (auto& [name, text] : p.twins) { text = busy(text); }
		}

	private:
		static std::string busy(const std::string& text) {
			static const std::regex unasked(R"((~z\w+\(\)|\b(z\w+)\((?:const )?\2& \w+\)|\boperator[^\s(]+\((?:const )?z\w+& \w+\)) \{)");
			return std::regex_replace(text, unasked, "$1 { for (int zbzn : [1, 2]) { for (auto [zbzk, zbzv] : {\"a\": zbzn}) { try { if (zbzv > 5) { throw zbzk; } } catch (zbze) {} } }");
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
