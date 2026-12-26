#pragma once

// Flags band: enum_flags values through every slot kind (a typed local, a var, a global, a field, an element, a map value, a parameter
// and a result) under the closed operators | & ^ ~, their compounds, the int results of arithmetic and of a plain int beside a value,
// the five methods, switch, the walk over a value and over the type, a refused mix and cast, and display through template splices (the
// fuzz engine registers no library), at the top level and in a function's counted loop. Its own RNG stream and name prefix `zf`: the
// main program's draws are unchanged. Every draw is its own statement, so every compiler builds the same segment per seed. The result is
// the text the segment built.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class flags_band {
	public:
		explicit flags_band(uint64_t seed) : rng_(mix64(seed + 0x9E6C63D0676A9A99ULL)) {}

		bool roll() { return rng_.chance(20); }

		std::string emit() {
			flags_ = static_cast<int>(rng_.range(2, 6));
			mask_ = (1 << flags_) - 1;
			std::string out = "enum_flags zfF { ";
			for (int i = 0; i < flags_; ++i) { out += (i ? ", f" : "f") + std::to_string(i); }
			out += rng_.chance(30) ? ", }\n" : " }\n";
			out += "enum_flags zfG { g0, g1 }\n";
			out += "class zfH { zfF f; var v = zfF.f0; array<zfF> path; zfF both(zfF a) { return f | a; } }\n";
			out += "zfF zfglobal = " + term(0) + ";\n";
			out += "string zfshow(zfF d) { string s = \"\"; for (zfF x : d) { s += `${x}.`; } return s; }\n";
			out += "zfF zfstep(zfF d, int i) {\n\t" + statements() + "return d;\n}\n";
			out += "string zfloop(int n) {\n\tstring s = \"\";\n\tzfF acc = " + term(0) + ";\n\tvar held = " + term(0) + ";\n";
			out += "\tarray<zfF> row = [" + term(0) + "];\n\trow.push(" + term(0) + ");\n";
			out += "\tmap<string, zfF> named;\n\tnamed[\"k\"] = " + term(0) + ";\n\tzfH h;\n";
			out += "\tfor (int i = 0; i < n; ++i) {\n";
			const int body = static_cast<int>(rng_.range(3, 7));
			for (int k = 0; k < body; ++k) { out += "\t\t" + loop_statement() + "\n"; }
			out += "\t\ts += `${acc}/${held};`;\n\t}\n";
			out += "\ts += `${row}${named}${h.f}${h.v}${h.path}` + zfshow(acc) + `${h.both(acc)}`;\n\treturn s;\n}\n";
			out += "string zfout = zfloop(" + std::to_string(rng_.range(1, 9)) + ");\n";
			out += "zfF zftop = zfstep(" + term(1) + ", ";
			out += std::to_string(rng_.range(0, 5)) + ");\n";
			out += "zfout += `${zftop}${zfglobal}${~zftop}`;\n";
			out += "switch (zftop) { case " + term(0) + ": zfout += \"c0\"; break; case " + term(0) + " | ";
			out += term(0) + ": zfout += \"c1\"; break; default: zfout += \"d\"; }\n";
			out += "for (auto [zfname, zfflag] : zfF) { if (zftop.contains(zfflag)) { zfout += zfname; } }\n";
			out += "var zfv = zftop; zfv |= " + term(0) + "; zfout += `${zfv}`;\n";
			out += "zfv += 1; zfout += `${zfv}`;\n";
			out += "try { var zfa = zftop; var zfb = zfG.g1; var zfc = zfa | zfb; zfout += \"no\"; } catch (zfe) { zfout += \"mixed\"; }\n";
			out += "try { zfF zfbad = cast<zfF>(" + std::to_string(mask_ + 1) + "); zfout += \"no\"; } catch (zfe) { zfout += \"cast\"; }\n";
			out += "zfout += `${cast<zfF>(" + std::to_string(rng_.range(0, mask_)) + ")}`;\nzfout;\n";
			return out;
		}

	private:
		std::string flag() { return std::to_string(rng_.below(static_cast<uint64_t>(flags_))); }

		// a zfF-valued expression
		std::string term(int depth) {
			const int pick = static_cast<int>(rng_.below(depth >= 2 ? 4 : 8));
			if (pick == 0) { return "zfF.f" + flag(); }
			if (pick == 1) { return "zfF{}"; }
			if (pick == 2) { return "cast<zfF>(" + std::to_string(rng_.range(0, mask_)) + ")"; }
			if (pick == 3) { return "zfF::f" + flag(); }
			if (pick == 7) { return "~" + term(depth + 1); }
			static constexpr const char* const ops[] = { " | ", " & ", " ^ " };
			const std::string left = term(depth + 1);
			const std::string right = term(depth + 1);
			return "(" + left + ops[pick - 4] + right + ")";
		}

		// zfstep's body over its zfF parameter d and its int i
		std::string statements() {
			std::string out;
			const int count = static_cast<int>(rng_.range(1, 4));
			for (int k = 0; k < count; ++k) {
				const int pick = static_cast<int>(rng_.below(5));
				const std::string a = term(1);
				const std::string b = term(1);
				if (pick == 0) { out += "d |= " + a + ";\n\t"; }
				else if (pick == 1) { out += "d &= " + a + ";\n\t"; }
				else if (pick == 2) { out += "d ^= cast<zfF>(1 << (i % " + std::to_string(flags_) + "));\n\t"; }
				else if (pick == 3) { out += "if (d.contains_any(" + a + ", " + b + ")) { d = ~d; }\n\t"; }
				else { out += "if (!d.empty() && d.contains_none(" + a + ")) { d = d ^ " + b + "; }\n\t"; }
			}
			return out;
		}

		// one statement of zfloop's counted loop
		std::string loop_statement() {
			const int pick = static_cast<int>(rng_.below(11));
			const std::string a = term(0);
			const std::string b = term(1);
			const std::string c = term(0);
			const std::string low = std::to_string(rng_.range(0, 3));
			switch (pick) {
				case 0: return "acc |= " + a + ";";
				case 1: return "acc = (acc ^ cast<zfF>(1 << (i % " + std::to_string(flags_) + "))) & ~" + b + ";";
				case 2: return "held = held | acc;";
				case 3: return "held &= " + a + ";";
				case 4: return "row[i % 2] |= acc;";
				case 5: return "row.push(acc & " + a + ");";
				case 6: return "named[\"k\"] = named[\"k\"] ^ acc;";
				case 7: return "h.f = h.f | " + a + "; h.v = acc; h.path.push(~h.f);";
				case 8: return "if (acc.contains(" + a + ")) { s += \"+\"; } else if (acc.contains_all(" + b + ", " + c + ")) { s += \"*\"; }";
				case 9: return "int bits = acc | " + low + "; s += `${bits + acc}`;";
				default: return "acc = zfstep(acc, i);";
			}
		}

		fuzz_rng rng_;
		int flags_ = 0;
		int mask_ = 0;
	};

} // namespace jai::fuzz
