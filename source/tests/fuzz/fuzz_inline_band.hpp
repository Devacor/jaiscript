#pragma once

// Inline-element band: an array of a class of scalar fields (the VM keeps its elements inline, the interpreter boxed) through a random
// run of stores, copies, element and field references, a popped element given away while a reference names its field, methods that grow or
// erase their own array, closures that keep `this`, removals, reorders and the views reflect::instances and to_json read. Every step folds
// into a trace string, a removed element's reference into its catchable text. Its own RNG stream and name prefix `zi`: the main program's
// draws are unchanged. The result is a string.

#include "fuzz_harness.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class inline_band {
	public:
		explicit inline_band(uint64_t seed) : rng_(mix64(seed + 0x165667B19E3779F9ULL)) {}

		bool roll() { return rng_.chance(20); }

		std::string emit() {
			std::string out =
				"class ziE {\n\tint a = 0;\n\tfloat b = 0.5;\n\tbool c = false;\n\tziE() {}\n\tziE(int x) { a = x; b = x * 0.25; c = x % 2 == 0; }\n"
				"\tint sum() { return a + (c ? 1 : 0); }\n"
				"\tvoid grow(array<ziE>& all, int n) { for (int i = 0; i < n; ++i) { all.push(ziE(a + i)); } a += 100; }\n"
				"\tvoid leave(array<ziE>& all, int me) { all.erase(me); a += 1000; zit += `o${a};`; }\n"
				"\tfunction<int()> keep() { return [this]() { return a; }; }\n\tint& ra() { return a; }\n}\n"
				"class ziH { ziE e; ziH(ziE v) : e(v) {} }\n"
				"string zit = \"\";\nint ziv(ziE e) { return e.a; }\nziE zig(ziE e) { return e; }\n";
			const int n0 = static_cast<int>(rng_.range(2, 7));
			out += "array<ziE> zia = [";
			for (int i = 0; i < n0; ++i) { out += (i ? ", " : "") + std::string("ziE(") + std::to_string(rng_.range(0, 20)) + ")"; }
			out += "];\nauto zik = zia[0].keep();\n";
			const int steps = static_cast<int>(rng_.range(6, 16));
			for (int s = 0; s < steps; ++s) { out += step(); }
			out += "string ziout = zit + `|${zik()}|${zia.size()}|`;\nfor (auto& zie : zia) { ziout += `${zie.a},${zie.b},${zie.c};`; }\n"
				   "for (auto zie : reflect::instances(\"ziE\")) { ziout += `r${zie.a}`; }\nziout + to_json(zia);\n";
			return out;
		}

	private:
		std::string idx() { return "(" + std::to_string(rng_.range(0, 9)) + " % zia.size())"; }
		std::string guard(const std::string& body) { return "if (zia.size() > 0) { " + body + " }\n"; }

		std::string step() {
			const std::vector<std::string> takers = {
				"ziE zin = zia.pop();", "ziE zin = zig(zia.pop());", "array<ziE> zis = [zia.pop()]; ziE& zin = zis[0];",
				"array<ziE> zis = []; zis.push(zia.pop()); ziE& zin = zis[0];", "ziH zih(zia.pop()); ziE& zin = zih.e;",
				"auto zih = make_shared<ziH>(zia.pop()); ziE& zin = zih.e;", "ziH zih(ziE(1)); zih.e = zia.pop(); ziE& zin = zih.e;",
			};
			switch (rng_.below(18)) {
				case 0: return "zia.push(ziE(" + std::to_string(rng_.range(0, 50)) + "));\n";
				case 1: return guard("ziE zip = zia.pop(); zit += `p${zip.a};`;");
				case 2: return guard("zia.erase(" + idx() + ");");
				case 3: return "zia.insert(0, ziE(" + std::to_string(rng_.range(0, 50)) + "));\n";
				case 4: return guard("zia[" + idx() + "] = zia[" + idx() + "];");
				case 5: return guard("zia[" + idx() + "] = ziE(" + std::to_string(rng_.range(0, 50)) + ");");
				case 6: return guard("auto& zir = zia[" + idx() + "]; for (int i = 0; i < " + std::to_string(rng_.range(1, 12)) + "; ++i) { zia.push(ziE(i)); } "
				                     "try { zir.a += 7; zit += `r${zir.sum()};`; } catch (e) { zit += `${e};`; }");
				case 7: return guard("auto& zif = zia[" + idx() + "].a; zia.insert(" + idx() + ", ziE(3)); try { zif += 1; zit += `f${zif};`; } catch (e) { zit += `${e};`; }");
				case 8: return guard("zia[" + idx() + "].grow(zia, " + std::to_string(rng_.range(0, 9)) + ");");
				case 9: return guard("int ziw = " + idx() + "; zia[ziw].leave(zia, ziw);");
				case 10: return "for (auto& zie : zia) { zie.a += zie.sum() % 5; }\n";
				case 11: return "{ int zis = 0; for (auto zie : zia) { zie.a += 1; zis += zie.a; } zit += `s${zis};`; }\n";
				case 12: return "zit += `k${zia.remove_if(zie => zie.a % " + std::to_string(rng_.range(2, 5)) + " == 0)};`;\n";
				case 13: return rng_.chance(50) ? "zia.reverse();\n" : "zia.sort((zix, ziy) => zix.a < ziy.a);\n";
				case 14: return "{ array<ziE> zic = zia; if (zic.size() > 0) { zic[0].a = -1; } zit += `c${zic.size()};`; }\n";
				case 15: return guard("zik = zia[" + idx() + "].keep(); zit += `v${ziv(zia[" + idx() + "])};`;");
				case 16: return guard(std::string("auto& zif = zia[zia.size() - 1]") + (rng_.chance(75) ? ".ra(); " : ".a; ") + rng_.pick(takers) +
				                      " zin.a += 100; try { zit += `n${zif};`; zif += 1; } catch (e) { zit += `${e};`; } zit += `t${zin.a};`;");
				default: return guard("zia.clear();");
			}
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
