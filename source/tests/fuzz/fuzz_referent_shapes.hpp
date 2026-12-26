#pragma once

// The referent shapes: a method called in a loop through a reference to an array's element (a yfE& parameter, a reference local typed
// or auto, a range variable typed or auto) over an inline array (a class of plain int fields and no subclass), a boxed one (a string
// field, or a subclass) and an untyped one, while the loop replaces an element by its class or a subclass, another unit's execute
// redefines the method, or the array grows. The class sits in the program, so the load reads the method a reference reaches, and the
// method is one whose frame program forms, so the loop enters it raw. The reload band carries the shapes in a share of its programs;
// their own RNG stream leaves the band's draws as they were.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	inline std::string referent_section(uint64_t seed) {
		fuzz_rng rng(mix64(seed + 0x5851F42D4C957F2DULL));
		enum storage { inline_array, boxed_field, boxed_subclass, untyped_array };
		enum receiver { parameter, ref_typed, ref_auto, range_typed, range_auto };
		enum mutation { untouched, replace_same, replace_derived, redefine, grow };
		const auto st = static_cast<storage>(rng.below(4));
		const auto rc = static_cast<receiver>(rng.below(5));
		auto mu = static_cast<mutation>(rng.below(5));
		const bool derived = st == boxed_subclass || (st == untyped_array && rng.chance(50));
		if (mu == replace_derived && !derived) mu = replace_same;
		if (mu == grow && (rc == range_typed || rc == range_auto)) mu = replace_same;   // a range never runs over an array it grows
		const bool compound = rng.chance(30);   // `t += e.step(...)` lands the call in a temp; `int s = e.step(...); t += s;` in a local
		const int count = static_cast<int>(rng.range(3, 5));
		const int steps = static_cast<int>(rng.range(4, 9));
		const int at = static_cast<int>(rng.range(1, steps - 1));
		const int target = static_cast<int>(rng.below(static_cast<uint32_t>(count)));
		const int start = static_cast<int>(rng.range(0, 9));

		const std::string fields = "int x = 0; int y = 0; int vx = 3; int vy = 2; int hp = 10;";
		const std::string tag = st == boxed_field ? " string tag = \"t\";" : "";
		const auto step = [](int bound, int reach) {
			return "int step(int frame, int px, int py) { int shots = 0; int dx = px - x; int dy = py - y; int d2 = dx * dx + dy * dy; x = x + vx; "
			       "y = y + vy; if (x > " + std::to_string(bound) + " || x < 0) { vx = -vx; } if (y > " + std::to_string(bound) + " || y < 0) { vy = -vy; } "
			       "if (d2 < " + std::to_string(reach) + " && (frame + hp) % 7 == 0) { shots = 1; hp = hp - 1; } return shots + x % 5; }";
		};
		std::string out = "string yflog = \"\";\nbool yfdone = false;\nint yft = 0;\n";
		out += "class yfE { " + fields + tag + " " + step(100, 900) + " }\n";
		if (derived) out += "class yfD : yfE { int step(int frame, int px, int py) override { hp = hp + 1; return super::step(frame, px, py) + 1000; } }\n";
		out += std::string("array<") + (st == untyped_array ? "var" : "yfE") + "> yfa = [";
		for (int i = 0; i < count; ++i) out += std::string(i ? ", " : "") + "yfE()";
		out += "];\nfor (int q = 0; q < yfa.size(); ++q) { yfa[q].x = q * 9 + " + std::to_string(start) + "; yfa[q].vx = q % 3 + 1; }\n";

		std::string change;
		switch (mu) {
			case replace_same: change = "yfa[" + std::to_string(target) + "] = yfE();"; break;
			case replace_derived: change = "yfa[" + std::to_string(target) + "] = yfD();"; break;
			case redefine: change = "yflog += zr_exec(\"class yfE { " + fields + (st == boxed_field ? " string tag = \\\"t\\\";" : "") + " " +
			                        step(80, 1600) + " }\\n\");"; break;
			case grow: change = "yfa.push(yfE());"; break;
			default: break;
		}
		const auto once_at = [&](const std::string& index) {
			return change.empty() ? std::string() : "if (" + index + " == " + std::to_string(at) + " && !yfdone) { yfdone = true; " + change + " } ";
		};
		const auto call = [&](const std::string& total, const std::string& frame) {
			return compound ? total + " += e.step(" + frame + ", 40, 60); " : "int s = e.step(" + frame + ", 40, 60); " + total + " += s; ";
		};
		const std::string n = std::to_string(count), s = std::to_string(steps);
		switch (rc) {
			case parameter:
				out += "int yfdrive(yfE& e, int n) { int t = 0; for (int i = 0; i < n; ++i) { " + once_at("i") + call("t", "i") + "} return t; }\n"
				       "for (int k = 0; k < " + n + "; ++k) { yft += yfdrive(yfa[k], " + s + "); }\n";
				break;
			case ref_typed:
			case ref_auto:
				out += "int yfrun() { int t = 0; for (int k = 0; k < " + n + "; ++k) { " + (rc == ref_typed ? "yfE& e" : "auto& e") + " = yfa[k]; "
				       "for (int i = 0; i < " + s + "; ++i) { " + once_at("i") + call("t", "i") + "} } return t; }\nyft = yfrun();\n";
				break;
			default:
				out += "int yfrun() { int t = 0; int yfi = 0; for (int pass = 0; pass < 2; ++pass) { for (" + std::string(rc == range_typed ? "yfE& e" : "auto& e") +
				       " : yfa) { " + once_at("yfi") + call("t", "yfi") + "yfi = yfi + 1; } } return t; }\nyft = yfrun();\n";
				break;
		}
		out += "yrout = yrout + \"#\" + `${yft}|${yfa}|${yflog}`;\n";
		return out;
	}

} // namespace jai::fuzz
