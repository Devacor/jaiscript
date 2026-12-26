#pragma once

// Boundary-tail band: a function's typed loop ends its body with a statement the block cannot take (a kept method call, a map store under a
// text key), so the statement is a boundary the block parks for, and what the loop compiles after it runs inside or beside the boundary's
// span: a compare-headed for's update, a while's increment, a scope's kills of a class-value local, an outer loop's statements after an inner
// loop. The body's locals are written before the statement and read after it on the next iteration. Four tables make a program: the loop
// shape (k_shapes), the boundary statement (k_boundaries), whether the body holds a class-value local, and the trip counts. Its own RNG
// stream and name prefix `zt`: the main program's draws are unchanged. Under the block-shapes switch. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class boundary_tail_band {
	public:
		explicit boundary_tail_band(uint64_t seed) : rng_(mix64(seed + 0x9E3779B97F4A7C15ULL)) {}

		bool roll() { return rng_.chance(40); }

		// a loop shape around the body $B ($K the loop's variable): the update, the increment or the outer statements follow the body
		static constexpr const char* k_shapes[] = {
			"for (int ztk = 0; ztk < ztxs.size(); ++ztk) { $B }",                                                             // compare-headed: the update after the boundary
			"for (int ztk = 0; ztk < ztn; ++ztk) { $B }",                                                                     // counted
			"int ztk = 0; while (ztk < ztn) { $B ztk = ztk + 1; }",                                                           // the increment the last statement
			"int ztk = 0; while (ztk < ztn) { ztk = ztk + 1; $B }",                                                           // the increment first, the boundary last
			"int ztk = 0; while (true) { if (ztk >= ztn) { break; } $B ++ztk; }",                                             // an unconditional head
			"for (int ztr = 0; ztr < 3; ++ztr) { for (int ztk = 0; ztk < ztxs.size(); ++ztk) { $B } ztt = (ztt + ztr) % 10007; }",   // nested: the outer statement after the inner loop
			"for (int ztr = 0; ztr < 3; ++ztr) { int ztk = 0; while (ztk < ztn) { $B ztk += 1; } zts = (zts + ztk) % 1000003; }",
		};
		// the boundary statement, the body's last
		static constexpr const char* k_boundaries[] = {
			"zto.note(zta * 2 + ztk);",
			"zto.note(zts + ztb);",
			"ztm[`k${ztk % 3}`] = zta;",
			"zto.note(ztk * 3 + ztt);",
		};

		std::string emit() {
			const char* shape = k_shapes[rng_.below(static_cast<uint32_t>(std::size(k_shapes)))];
			const char* boundary = k_boundaries[rng_.below(static_cast<uint32_t>(std::size(k_boundaries)))];
			const bool object = rng_.chance(50);
			const int n = static_cast<int>(rng_.range(3, 9));
			std::string xs = "[";
			for (int i = 0, m = static_cast<int>(rng_.range(3, 7)); i < m; ++i) { if (i) xs += ", "; xs += std::to_string(rng_.range(1, 40)); }
			xs += "]";
			std::string body = "int zta = ztxs[ztk % ztxs.size()] * " + std::to_string(rng_.range(2, 7)) + " + ztk; int ztb = (zta * zta + ztt) % 97; "
			                   "zts = (zts + zta + ztb) % 1000003; ztt = (ztt * 3 + ztk) % 10007; ";
			if (object) { body += "ztE zte = ztE(); zte.v = zta + ztb; ztw = (ztw + zte.v) % 10007; "; }
			body += boundary;
			std::string loop;
			for (const char* p = shape; *p; ++p) {
				if (*p == '$' && p[1] == 'B') { loop += body; ++p; continue; }
				loop += *p;
			}
			std::string out = "function ztstop() -> int { return 0; }\n"
			                  "class ztO { int n = 0; void note(int v) { if (v == -7777) { ztstop(); } n = (n * 31 + v) % 1000003; } }\n"
			                  "class ztE { int v = 0; }\n";
			out += "function ztrun(int ztn) -> string {\n\tarray<int> ztxs = " + xs + ";\n\tztO zto = ztO();\n\tmap<string, int> ztm = {};\n"
			       "\tint zts = 0;\n\tint ztt = 1;\n\tint ztw = 0;\n\t" + loop + "\n";
			out += "\treturn `${zts},${ztt},${ztw},${zto.n},${ztm.size()}`;\n}\n";
			out += "ztrun(" + std::to_string(n) + ") + \"|\" + ztrun(" + std::to_string(n + 2) + ");\n";
			return out;
		}

	private:
		fuzz_rng rng_;
	};

} // namespace jai::fuzz
