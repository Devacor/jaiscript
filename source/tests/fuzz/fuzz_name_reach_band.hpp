#pragma once

// Name-reach band: one name declared at program scope and again in a class (a field, an inherited field or a static, and a
// method beside a function of its name), with free functions that read, write and call that name, most of them holding a try
// so their frame keeps its environment. The class's methods call them: plain, holding a try, static, a coroutine, a [this]
// lambda, and as a builtin's callback. A function reads the program's name whoever calls it; a backend that hands it the
// caller's member shows in the string. Its own RNG stream and name prefix `zn`: the main program's draws are unchanged. The
// result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class name_reach_band {
	public:
		explicit name_reach_band(uint64_t seed) : rng_(mix64(seed + 0x8CB92BA72F3D8DD7ULL)) {}

		bool roll() { return rng_.chance(25); }

		std::string emit() {
			const std::string program_value = std::to_string(rng_.range(1, 9));
			const std::string member_value = std::to_string(rng_.range(10, 90));
			const int member_kind = static_cast<int>(rng_.range(0, 2));   // a field, an inherited field, a static
			std::string out = "int znx = " + program_value + ";\n"
			                  "function znwho() -> int { return 1; }\n"
			                  "function znread() -> int { return znx; }\n"
			                  "function znread_try() -> int { try { return znx; } catch (zne) { return -1; } }\n"
			                  "function znwrite(int znk) -> int { znx = znx + znk; return znx; }\n"
			                  "function znwrite_try(int znk) -> int { try { znx += znk; return znx; } catch (zne) { return -1; } }\n"
			                  "function zncall() -> int { return znwho(); }\n"
			                  "function zncall_try() -> int { try { return znwho(); } catch (zne) { return -1; } }\n"
			                  "function znlambda() -> int { try { auto znl = []() { return znx; }; return znl(); } catch (zne) { return -1; } }\n"
			                  "function znhelper() -> int { try { return znread_try() * 10 + zncall_try(); } catch (zne) { return -1; } }\n"
			                  "function znitem(int znv) -> int { try { return znx * 100 + znv; } catch (zne) { return -1; } }\n";
			if (member_kind == 1) { out += "class znBase { int znx = " + member_value + "; }\n"; }
			out += std::string("class znC") + (member_kind == 1 ? " : znBase" : "") + " {\n";
			if (member_kind == 0) { out += "\tint znx = " + member_value + ";\n"; }
			if (member_kind == 2) { out += "\tstatic int znx = " + member_value + ";\n"; }
			const char* uses[] = {"znread()", "znread_try()", "znwrite(1)", "znwrite_try(2)", "zncall()", "zncall_try()", "znlambda()", "znhelper()", "znitem(3)"};
			auto use = [&]() { return std::string(uses[rng_.below(9)]); };
			out += "\tint znwho() { return 2; }\n";
			out += "\tint plain() { return " + use() + " * 1000 + znx; }\n";
			out += "\tint tried() { try { return " + use() + " * 1000 + znx; } catch (zne) { return -2; } }\n";
			const std::string first = use();
			out += "\tint twice() { try { int zna = " + first + "; int znb = " + use() + "; return zna * 1000 + znb; } catch (zne) { return -2; } }\n";
			out += "\tstatic int fixed() { try { return " + use() + "; } catch (zne) { return -2; } }\n";
			const std::string first_step = use();
			out += "\tcoroutine int steps() { yield " + first_step + "; yield " + use() + " * 1000 + znx; }\n";
			out += "\tint through_lambda() { try { auto znl = [this]() { return " + use() + " * 1000 + znx; }; return znl(); } catch (zne) { return -2; } }\n";
			out += "\tint mapped() { try { array<int> znin = [1, 2]; array<int> znout = array::map(znin, znitem); return znout[0] + znout[1]; } catch (zne) { return -2; } }\n}\n";
			const std::string rounds = std::to_string(rng_.range(2, 4));
			out += "string znrun(int znrounds) {\n\tstring znout = \"\";\n\tznC znc;\n\tfor (int zni = 0; zni < znrounds; ++zni) {\n"
			       "\t\tvar znco = znc.steps();\n"
			       "\t\tznout += `${znc.plain()}|${znc.tried()}|${znc.twice()}|${znC::fixed()}|${znco.next()}|${znco.next()}|${znc.through_lambda()}|${znc.mapped()}|${znx},`;\n"
			       "\t}\n\treturn znout;\n}\n";
			out += "znrun(" + rounds + ");\n";
			return out;
		}

	private:
		fuzz_rng rng_;
	};

} // namespace jai::fuzz
