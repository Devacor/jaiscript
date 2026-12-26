#pragma once

// Unwind band: a class whose binary, comparison and subscript operators and whose to_string throw on some inputs, used as the
// right side, an operand, an index and a text piece of stores, declarations, compounds and conditions, each in its own try:
// the caught value and every target's value after each round are the string. A backend that stores, declares or tests on the
// value an unwinding operator left shows there. Beside them functions that return, out of a try, a handler, a loop or a switch, what
// they read from a temporary whose destructor logs and throws on some inputs. Its own RNG stream and name prefix `zu`: the main program's
// draws are unchanged.

#include "fuzz_harness.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class unwind_band {
	public:
		explicit unwind_band(uint64_t seed) : rng_(mix64(seed + 0xA0761D6478BD642FULL)) {}

		bool roll() { return rng_.chance(25); }

		std::string emit() {
			const int64_t modulus = rng_.range(2, 4);
			auto residue = [&]() { return std::to_string(rng_.range(0, modulus - 1)); };
			const std::string m = std::to_string(modulus);
			std::string out = "class zuC {\n\tint n = 1;\n\tzuC() {}\n\tzuC(int zua) { n = zua; }\n"
			                  "\tzuC operator+(int zuo) { if (zuo % " + m + " == " + residue() + ") { throw \"zu-plus\"; } return zuC(n + zuo); }\n"
			                  "\tbool operator<(int zuo) { if (zuo % " + m + " == " + residue() + ") { throw \"zu-less\"; } return n < zuo; }\n"
			                  "\tbool operator==(int zuo) { if (zuo % " + m + " == " + residue() + ") { throw \"zu-eq\"; } return n == zuo; }\n"
			                  "\tint operator[](int zui) { if (zui % " + m + " == " + residue() + ") { throw \"zu-index\"; } return n + zui; }\n"
			                  "\tstring to_string() { if (n % " + m + " == " + residue() + ") { throw \"zu-text\"; } return `<${n}>`; }\n}\n"
			                  "class zuH {\n\tzuC c = zuC(1);\n\tvar v = zuC(2);\n"
			                  "\tvoid put(int zuk) { c = c + zuk; }\n\tvoid add(int zuk) { v += zuk; }\n}\n";
			const char* uses[] = {
				"zue = zue + zuk;",
				"zuv = zuv + zuk;",
				"zuw = zue + zuk; zuw = zuw.n;",
				"zuC zud = zue + zuk; zur = zud.n;",
				"zur = zue[zuk] + 1;",
				"zuw = zuv[zuk] * 2;",
				"zub = zue < zuk;",
				"zub = zue == zuk;",
				"zuw = zue == zuk;",
				"if (zue < zuk) { zur += 1; }",
				"zus = \"c\" + zue;",
				"zus = \"c\" + zuv + \"d\";",
				"for (auto& zuel : zua) { zuel = zuel + zuk; }",
				"zua[0] = zua[1] + zuk;",
				"zui[zue[zuk] % 3] = zuk;",
				"zur = zui[zue[zuk] % 3];",
				"zuh.put(zuk);",
				"zuh.c = zue + zuk;",
				"zue += zuk;",
				"zua[1] += zuk;",
				"zuh.add(zuk);",
				"zuh.v += zuk;",
			};
			std::string body;
			for (const char* use : uses) {
				if (!rng_.chance(70)) { continue; }
				body += std::string("\t\ttry { ") + use + " } catch (zux) { zuout += `!${zux}`; }\n";
			}
			const std::string rounds = std::to_string(rng_.range(3, 6));
			out += "string zurun(int zucount) {\n\tstring zuout = \"\";\n\tzuC zue = zuC(1);\n\tvar zuv = zuC(2);\n\tint zur = 0;\n\tvar zuw = 0;\n"
			       "\tbool zub = false;\n\tstring zus = \"s\";\n\tarray<zuC> zua = [zuC(3), zuC(4)];\n\tarray<int> zui = [1, 2, 3];\n\tzuH zuh;\n"
			       "\tfor (int zuk = 0; zuk < zucount; ++zuk) {\n" + body +
			       "\t\tzuout += `${zue.n},${zuv.n},${zur},${zuw},${zub},${zus},${zua[0].n},${zua[1].n},${zui},${zuh.c.n},${zuh.v.n};`;\n\t}\n"
			       "\treturn zuout;\n}\n";
			// the same right sides over program-scope targets, which a function's frame slots do not reach
			out += "zuC zug = zuC(2);\nvar zugw = 0;\nstring zugs = \"g\";\nstring zugo = \"\";\n"
			       "for (int zugk = 0; zugk < " + rounds + "; ++zugk) {\n"
			       "\ttry { zug = zug + zugk; } catch (zux) { zugo += `!${zux}`; }\n"
			       "\ttry { zugw = zug[zugk] + 1; } catch (zux) { zugo += `!${zux}`; }\n"
			       "\ttry { zugs = \"g\" + zug; } catch (zux) { zugo += `!${zux}`; }\n"
			       "\ttry { zug += zugk; } catch (zux) { zugo += `!${zux}`; }\n"
			       "\tzugo += `${zug.n},${zugw},${zugs};`;\n}\n";
			out += leaving(modulus, rounds);
			out += "zurun(" + rounds + ") + zugo + zulog;\n";
			return out;
		}

	private:
		// C++ [class.temporary], [stmt.return]: the temporaries die where the return stands, ahead of the locals and the caught value it leaves
		std::string leaving(int64_t modulus, const std::string& rounds) {
			const std::vector<std::string> parts = {
				"zumk(zuk).n", "zumk(zuk).read()", "zuvk(zuk).n", "make_shared<zuT>(zuk).read()", "zumk(zuk).next().n", "zumk(zuk).n + zumk(zuk + 1).n",
				"zuk > 1 && zumk(zuk).n > 0 ? 7 : 8",
			};
			const std::vector<std::string> leaves = {   // @ is the part returned, # an id whose destructor does not throw
				"try { zuT zul = zuT(#); return @; } catch (zux) { zulog += `!${zux}`; return -1; }",
				"try { return @; } catch (zux) { zulog += `!${zux}`; } return -2;",
				"try { throw zuT(#); } catch (zux) { zuT zul = zuT(#); return @; }",
				"try { try { throw zuT(#); } catch (zux) { return @; } } catch (zuy) { zulog += `!${zuy}`; } return -3;",
				"for (int zui = 0; zui < 3; ++zui) { try { return @; } catch (zux) { zulog += `!${zux}`; ++zuk; } } return -4;",
				"try { switch (zuk % 2) { case 0: return @; default: zulog += \"d\"; } } catch (zux) { zulog += `!${zux}`; } return -5;",
				"zuT zul = zuT(#); return @;",
			};
			const int64_t throws = rng_.range(0, modulus - 1);
			const std::string quiet = std::to_string(modulus * 20 + (throws + 1) % modulus);
			std::string out = "string zulog = \"\";\nclass zuT {\n\tint n = 0;\n\tzuT(int zua) { n = zua; }\n"
			                  "\t~zuT() { zulog += `~${n}`; if (n % " + std::to_string(modulus) + " == " + std::to_string(throws) + ") { throw `zu-end${n}`; } }\n"
			                  "\tint read() { return n; }\n\tzuT next() { return zuT(n + 1); }\n}\n"
			                  "zuT zumk(int zua) { return zuT(zua); }\nvar zuvk = zumk;\n";
			std::string calls;
			for (int f = 0; f < 4; ++f) {
				const std::string name = "zuleave" + std::to_string(f);
				std::string body = rng_.pick(leaves);
				const std::string part = rng_.pick(parts);
				for (size_t at = body.find_first_of("@#"); at != std::string::npos; at = body.find_first_of("@#", at)) { body.replace(at, 1, body[at] == '@' ? part : quiet); }
				out += "int " + name + "(int zuk) { " + body + " }\n";
				calls += "\ttry { int zur = " + name + "(zuk); zulog += `=${zur};`; } catch (zux) { zulog += `!!${zux};`; }\n";
			}
			return out + "for (int zuk = 0; zuk < " + rounds + "; ++zuk) {\n" + calls + "}\n";
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
