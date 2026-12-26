#pragma once

// Inline-locals band: functions whose locals of a class of scalar fields the VM keeps in frame cells (the interpreter keeps them objects):
// a constructor's declaration pushed and returned, an element read stored back, a pop, a local live while reflect::instances lists the
// class or debug::locals reads its frame, a throw past a local, recursion; and the ways a body with several of them ends (a loop run out,
// left or thrown out of, in a call, a callback and a coroutine) while something else holds them; a field read beside an inlined call that
// takes the local. Each call folds into a trace string; the result ends with reflect::instances' order and the array as JSON. Its own RNG
// stream and name prefix `zl`: the main program's draws are unchanged.

#include "fuzz_harness.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class locals_band {
	public:
		explicit locals_band(uint64_t seed) : rng_(mix64(seed + 0x27D4EB2F165667C5ULL)) {}

		bool roll() { return rng_.chance(20); }

		std::string emit() {
			std::string out =
				"class zlE {\n\tint a = 0;\n\tfloat b = 0.5;\n\tzlE(int x, float y) { a = x; b = y; }\n}\n"
				"array<zlE> zla = [zlE(1, 0.5), zlE(2, 1.5), zlE(3, 2.5)];\narray<var> zlk;\nstring zlt = \"\";\n"
				"zlE zl_make(int x) { zlE e = zlE(x, x * 0.5); zla.push(e); return e; }\n"
				"int zl_top(int i) { zlE e = zla[i % zla.size()]; zla[(i + 1) % zla.size()] = e; return e.a; }\n"
				"int zl_pop() { if (zla.size() < 2) { return -1; } zlE e = zla.pop(); zla[0] = e; return e.a; }\n"
				"int zl_seen(int x) { zlE e = zlE(x, 1.0); zlk = reflect::instances(\"zlE\"); zla.push(e); return e.a + zlk.size(); }\n"
				"int zl_dbg(int x) { zlE e = zlE(x, 2.0); var m = debug::locals(); return e.a + m[\"e\"].a; }\n"
				"int zl_throw(int x) { zlE e = zlE(x, 0.0); if (x % 3 == 0) { throw `t${e.a}`; } return e.a; }\n"
				"int zl_rec(int n) { zlE e = zlE(n, 0.25); if (n <= 0) { return e.a; } int below = zl_rec(n - 1); zla.push(e); return below + e.a; }\n"
				"int zl_loop(int n) { int s = 0; for (int i = 0; i < n; ++i) { zlE e = zlE(i, 0.0); zla.push(e); s += e.a; } return s; }\n"
				"int zl_ends(int w) { zlE e = zlE(w, 0.0); zlE g = zlE(w + 20, 0.0); for (zlE q : zla) { zlE h = zlE(w + 40, 0.0); zlk = reflect::instances(\"zlE\"); if (w % 4 == 0) { return q.a; } if (w % 4 == 1) { break; } if (w % 4 == 2) { throw `e${h.a}`; } } return e.a + g.a; }\n"
				"coroutine int zl_walk(int w) { zlE e = zlE(w, 0.0); zlE g = zlE(w + 20, 0.0); for (zlE q : zla) { zlE h = zlE(w + 40, 0.0); zlk = reflect::instances(\"zlE\"); yield h.a; if (w % 4 == 0) { return q.a; } if (w % 4 == 1) { break; } } yield e.a + g.a; }\n";
			const int steps = static_cast<int>(rng_.range(4, 12));
			for (int s = 0; s < steps; ++s) { out += step(); }
			out += read_beside_an_inlined_call();
			out += "string zlout = zlt + `|${zla.size()}|`;\nfor (auto zle : zlk) { zlout += `k${zle.a}`; }\n"
				   "for (auto zle : reflect::instances(\"zlE\")) { zlout += `r${zle.a}`; }\nzlout + to_json(zla);\n";
			return out;
		}

	private:
		std::string arg() { return std::to_string(rng_.range(0, 12)); }

		std::string step() {
			switch (rng_.below(11)) {
				case 0: return "zlt += `m${zl_make(" + arg() + ").a};`;\n";
				case 1: return "zlt += `t${zl_top(" + arg() + ")};`;\n";
				case 2: return "zlt += `p${zl_pop()};`;\n";
				case 3: return "zlt += `s${zl_seen(" + arg() + ")};`;\n";
				case 4: return "zlt += `d${zl_dbg(" + arg() + ")};`;\n";
				case 5: return "try { zlt += `x${zl_throw(" + arg() + ")};`; } catch (e) { zlt += `${e};`; }\n";
				case 6: return "zlt += `c${zl_rec(" + std::to_string(rng_.range(0, 4)) + ")};`;\n";
				case 7: return "try { zlt += `n${zl_ends(" + arg() + ")};`; } catch (e) { zlt += `${e};`; }\n";
				case 8: return "try { [" + arg() + "].for_each([](int w) { zl_ends(w); zlE e = zlE(w + 60, 0.0); zlE g = zlE(w + 80, 0.0); zlk = reflect::instances(\"zlE\"); }); [" + arg() + "].for_each(zl_ends); } catch (e) { zlt += `${e};`; }\n";
				case 9: return "{ auto zlg = zl_walk(" + arg() + "); for (int i = 0; i < " + std::to_string(rng_.range(1, 6)) + " && !zlg.done(); ++i) { zlt += `w${zlg.next()};`; } }\n";
				default: return "zlt += `l${zl_loop(" + std::to_string(rng_.range(0, 5)) + ")};`;\n";
			}
		}

		// a field read in one of the places a value goes, ahead of or behind a call the VM inlines over the same local
		std::string read_beside_an_inlined_call() {
			static const std::vector<std::string> reads = {"`${e.a}`", "to_string(e.a)", "to_string([e.a, 1])", "to_json({\"k\": e.a})", "to_string([5, 6, 7][e.a % 3])",
				"to_string(e.a > 3 ? e.a : -1)", "to_string(zl_sum(e, e.a))", "to_string(math::max(e.a, 4))", "to_string(e.a * 2 + e.a)"};
			static const std::vector<std::string> calls = {"zl_sum(e, 3)", "e.a + zl_sum(e, x)", "zl_sum(zl_half(e), 1)"};
			const std::string read = "r += " + rng_.pick(reads) + ";", call = "s += " + rng_.pick(calls) + ";";
			return "int zl_sum(const zlE& e, int k) { return e.a + k; }\nzlE zl_half(const zlE& e) { return zlE(e.a / 2, e.b); }\n"
			       "string zl_read(int x) { zlE e = zlE(x, 0.5); string r = \"\"; int s = 0; " + (rng_.chance(50) ? read + " " + call : call + " " + read) + " return `${r} ${s}`; }\n"
			       "zlt += `v${zl_read(" + arg() + ")};`;\n";
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
