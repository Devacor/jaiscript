#pragma once

// The zoo: one program per VM defect the fuzzer did not find (source/tests/fuzz/zoo/<id>_<name>.jai, its header naming the source and
// the fix). Every row runs three ways and must agree; a row may also carry the result every side must give (`// expect: ` lines, joined
// by newlines), which holds a defect all three backends share, and the units it imports (`// unit <name>: <text>` lines, written to a
// folder the row reads as `zoo_unit_dir`); a `// bite twin` line also runs the row from its bite and holds that run to the text's, its
// outcome and every chunk's listing. A defect still open has an entry below: the side at fault ("all" where every side is wrong, "bite"
// where the run from a bite differs, "pending" where the right answer waits on a ruling), the row's id and why; such a row passes while
// it still fails that way, and fails
// as stale once it agrees and meets its expectation, so its fix removes the entry. tools/ci/fuzz_rediscover.py measures the generator
// against the zoo on saved runners.

#include "fuzz_harness.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace jai::fuzz::zoo {

	struct row {
		std::string id;       // the file name up to its first '_'
		std::string name;     // the file name
		std::string text;
		std::string expect;   // the result every side must give ("" none)
		std::vector<std::pair<std::string, std::string>> units;   // (name, text)
		bool bite = false;    // a `// bite twin` line: the run from the row's bite must be the text's
	};

	struct open_entry {
		const char* id;
		const char* odd;   // the side at fault: "interp", "vm", "vm-ref", "vm+vm-ref" (the interpreter is the odd one out), "all" or "pending"
		const char* why;
	};

	inline const std::vector<open_entry>& open_entries() {
		static const std::vector<open_entry> list = {
		};
		return list;
	}

	inline const open_entry* open_entry_of(const std::string& id) {
		for (const auto& e : open_entries()) { if (id == e.id) return &e; }
		return nullptr;
	}

	inline std::vector<row> load(const std::string& dir) {
		std::vector<row> result;
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
			if (entry.path().extension() != ".jai") continue;
			row r;
			r.name = entry.path().filename().string();
			r.id = r.name.substr(0, r.name.find('_'));
			std::ifstream in(entry.path(), std::ios::binary);
			std::stringstream text;
			text << in.rdbuf();
			r.text = text.str();
			std::istringstream lines(r.text);
			std::string line;
			while (std::getline(lines, line)) {
				if (!line.empty() && line.back() == '\r') line.pop_back();
				if (line.rfind("// expect: ", 0) == 0) { r.expect += (r.expect.empty() ? "" : "\n") + line.substr(11); }
				if (line == "// bite twin") { r.bite = true; }
				if (const size_t colon = line.find(": "); line.rfind("// unit ", 0) == 0 && colon != std::string::npos) { r.units.emplace_back(line.substr(8, colon - 8), line.substr(colon + 2) + "\n"); }
			}
			result.push_back(std::move(r));
		}
		std::sort(result.begin(), result.end(), [](const row& a, const row& b) { return a.name < b.name; });
		return result;
	}

	struct verdict {
		bool ok = true;
		bool open = false;
		std::string what;
	};

	inline verdict check(const row& r) {
		program p;
		p.segments = { r.text };
		p.labels = { "zoo" };
		if (!r.units.empty()) {
			const std::string dir = (std::filesystem::temp_directory_path() / "jaiscript_zoo" / r.id).generic_string() + "/";
			for (const auto& [name, text] : r.units) { p.files.emplace_back(dir + name, text); }
			p.segments[0] = "string zoo_unit_dir = \"" + dir + "\";\n" + p.segments[0];
		}
		compare_result cr = compare_program(p, 0);
		if (r.bite && cr.kind == compare_result::agree) {
			const twin_result tr = check_bite(p, 0);
			if (tr.verdict == "skip") { cr.kind = compare_result::budget_skip; }
			if (tr.verdict == "differ") { cr.kind = compare_result::diverge; cr.odd = "bite"; cr.diff = tr.diff; }
		}
		const open_entry* open = open_entry_of(r.id);
		if (cr.kind == compare_result::budget_skip) { return { false, false, "budget: the row ran past its steps or its memory" }; }
		const auto meets = [&](const run_outcome& o) { return r.expect.empty() || (!o.segment_results.empty() && o.segment_results[0] == r.expect); };
		const bool expected = meets(cr.interp) && meets(cr.vm) && meets(cr.ref);
		const bool clean = cr.kind == compare_result::agree && expected;
		if (open) {
			if (clean) { return { false, true, std::string("stale open entry: ") + open->id + " agrees and meets its expectation now; its fix removes the entry" }; }
			const std::string odd = std::string(open->odd) == "vm+vm-ref" ? "interp" : open->odd;
			if (cr.kind == compare_result::diverge && odd != "all" && odd != "pending" && cr.odd != odd) {
				return { false, true, std::string("the open entry names ") + open->odd + " but the odd side is " + cr.odd + "\n" + cr.diff };
			}
			return { true, true, std::string("open (") + open->odd + "): " + open->why };
		}
		if (cr.kind == compare_result::diverge) { return { false, false, cr.diff }; }
		if (!expected) { return { false, false, "every side agrees on another result:\n  expected: " + r.expect + "\n  got:      " + cr.interp.segment_results[0] }; }
		return {};
	}

} // namespace jai::fuzz::zoo
