#pragma once

// Enum band: plain enum values through every slot kind (a typed local, a var, a global, a field, an element, a map value, a parameter and a
// result), read by name in both spellings (E.v and E::v), under comparisons, switch, the int a declaration or arithmetic takes, casts in and
// out of range and display through template splices (the fuzz engine registers no library), at the top level and in a function's counted
// loop, whose state machine over a local declared the enum the VM runs in a block, and a counted loop over a field, an array and a local
// declared the enum with an int result, the shape a block takes. Its own RNG stream and name prefix `ze`: the main
// program's draws are unchanged. Every draw is its own statement, so every compiler builds the same segment per seed. The result is the text
// the segment built.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class enum_band {
	public:
		explicit enum_band(uint64_t seed) : rng_(mix64(seed + 0x5BD1E9955BD1E995ULL)) {}

		bool roll() { return rng_.chance(20); }

		std::string emit() {
			members_ = static_cast<int>(rng_.range(2, 6));
			std::string out = "enum zeA { ";
			for (int i = 0; i < members_; ++i) { out += (i ? ", a" : "a") + std::to_string(i); }
			out += rng_.chance(30) ? ", }\n" : " }\n";
			out += "enum zeB { b0, b1 }\n";
			out += "class zeH { zeA f = zeA.a0; var v = zeA::a1; array<zeA> path; zeA pick(zeA x) { return x == f ? " + term(1) + " : x; } }\n";
			out += "zeA zeglobal = " + term(0) + ";\n";
			out += "zeA zestep(zeA d, int i) {\n\t" + statements() + "return d;\n}\n";
			out += "string zeloop(int n) {\n\tstring s = \"\";\n\tzeA cur = " + term(0) + ";\n\tvar held = " + term(0) + ";\n";
			out += "\tarray<zeA> row = [" + term(0) + "];\n\trow.push(" + term(0) + ");\n";
			out += "\tmap<string, zeA> named;\n\tnamed[\"k\"] = " + term(0) + ";\n\tzeH h;\n";
			out += "\tfor (int i = 0; i < n; ++i) {\n";
			const int body = static_cast<int>(rng_.range(3, 7));
			for (int k = 0; k < body; ++k) { out += "\t\t" + loop_statement() + "\n"; }
			out += "\t\ts += `${cur}/${held};`;\n\t}\n";
			out += "\ts += `${row}${named}${h.f}${h.v}${h.path}${h.pick(cur)}`;\n\treturn s;\n}\n";
			out += "int zeblock(int n) {\n\tzeH h;\n\tarray<zeA> row = [zeA.a0, zeA.a1];\n\tzeA cur = " + term(0) + ";\n\tint t = 0;\n\tfor (int i = 0; i < n; ++i) {\n";
			const int block = static_cast<int>(rng_.range(2, 6));
			for (int k = 0; k < block; ++k) { out += "\t\t" + block_statement(k) + "\n"; }
			out += "\t}\n\treturn t + cur + h.f;\n}\n";
			out += "string zeout = zeloop(" + std::to_string(rng_.range(1, 12)) + ");\n";
			out += "zeout += `${zeblock(" + std::to_string(rng_.range(1, 40)) + ")}`;\n";
			out += "zeA zetop = zestep(" + term(1) + ", " + std::to_string(rng_.range(0, 5)) + ");\n";
			out += "zeout += `${zetop}${zeglobal}`;\n";
			out += "switch (zetop) { case " + term(0) + ": zeout += \"c0\"; break; case " + term(0) + ": zeout += \"c1\"; break; default: zeout += \"d\"; }\n";
			out += "for (zeA zex : zeA) { if (zex == zetop) { zeout += `${zex}`; } }\n";
			out += "var zev = zetop; zev = zev + 1; zeout += `${zev}`;\n";
			out += "int zei = zetop; zeout += `${zei + zeB.b1}`;\n";
			out += "try { zeA zebad = cast<zeA>(" + std::to_string(members_) + "); zeout += \"no\"; } catch (zee) { zeout += \"cast\"; }\n";
			out += "zeout += `${cast<zeA>(" + std::to_string(rng_.range(0, members_ - 1)) + ")}`;\nzeout;\n";
			return out;
		}

	private:
		std::string member() { return "a" + std::to_string(rng_.below(static_cast<uint64_t>(members_))); }

		// a zeA-valued expression
		std::string term(int depth) {
			const int pick = static_cast<int>(rng_.below(depth >= 2 ? 3 : 4));
			if (pick == 0) { return "zeA." + member(); }
			if (pick == 1) { return "zeA::" + member(); }
			if (pick == 2) { return "cast<zeA>(" + std::to_string(rng_.range(0, members_ - 1)) + ")"; }
			return "(" + term(depth + 1) + " == " + term(depth + 1) + " ? " + term(depth + 1) + " : " + term(depth + 1) + ")";
		}

		// zestep's body over its zeA parameter d and its int i
		std::string statements() {
			std::string out;
			const int count = static_cast<int>(rng_.range(1, 4));
			for (int k = 0; k < count; ++k) {
				const int pick = static_cast<int>(rng_.below(4));
				const std::string a = term(1);
				const std::string b = term(1);
				if (pick == 0) { out += "if (d == " + a + ") { d = " + b + "; }\n\t"; }
				else if (pick == 1) { out += "if (d != " + a + ") { d = " + b + "; } else { d = zeA." + member() + "; }\n\t"; }
				else if (pick == 2) { out += "switch (d) { case " + a + ": d = " + b + "; break; default: break; }\n\t"; }
				else { out += "d = i % 2 == 0 ? " + a + " : d;\n\t"; }
			}
			return out;
		}

		// one statement of zeloop's counted loop
		std::string loop_statement() {
			const int pick = static_cast<int>(rng_.below(10));
			const std::string a = term(0);
			const std::string b = term(0);
			switch (pick) {
				case 0: return "if (cur == " + a + ") { cur = " + b + "; } else if (cur == zeA::" + member() + ") { cur = zeA." + member() + "; }";
				case 1: return "switch (cur) { case " + a + ": cur = " + b + "; break; case zeA." + member() + ": cur = zeA::" + member() + "; break; default: break; }";
				case 2: return "held = cur;";
				case 3: return "row[i % 2] = cur;";
				case 4: return "row.push(cur == " + a + " ? " + b + " : cur);";
				case 5: return "named[\"k\"] = cur;";
				case 6: return "h.f = cur; h.v = held; h.path.push(h.f);";
				case 7: return "int ze_n = cur; s += `${ze_n + i}`;";
				case 8: return "if (cur != " + a + " && held == " + b + ") { s += \"!\"; }";
				default: return "cur = zestep(cur, i);";
			}
		}

		// one statement of zeblock's counted loop: enum fields, elements and locals with an int result only, the shape a block takes
		std::string block_statement(int k) {
			const int pick = static_cast<int>(rng_.below(8));
			const std::string n = std::to_string(k);
			const std::string a = "zeA." + member();
			const std::string b = "zeA::" + member();
			switch (pick) {
				case 0: return "if (h.f == " + a + ") { h.f = " + b + "; } else { h.f = cur; }";
				case 1: return "zeA zl" + n + " = row[i & 1]; if (zl" + n + " == " + a + ") { t += 1; }";
				case 2: return "cur = h.f;";
				case 3: return "h.f = cur;";
				case 4: return "int zn" + n + " = h.f; t += zn" + n + ";";
				case 5: return "if (cur == " + a + ") { cur = " + b + "; t += 2; }";
				case 6: return "zeA zm" + n + " = h.f; if (zm" + n + " != cur) { t += 3; }";
				default: return "row[i & 1] = cur;";
			}
		}

		fuzz_rng rng_;
		int members_ = 0;
	};

} // namespace jai::fuzz
