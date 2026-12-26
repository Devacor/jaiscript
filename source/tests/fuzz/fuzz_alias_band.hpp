#pragma once

// Live-alias band: a function's loop binds a reference to a table's element and runs a call while the reference is live; on drawn
// calls the callee changes the table, and the loop reads and writes through the reference after the call. Three tables make a
// program: how the reference is spelled (k_spellings), what the element is (k_kinds) and what the callee does (k_actions); a new
// spelling, element kind or action is a row. Nothing writes through a const spelling, and the parameter that takes it is const. The call is a kept function, a function a block enters raw whose own call makes the
// change, a method statement, or one that takes the reference as an argument. A touch of a reference whose element moved or went
// raises, and the caller appends the raised text. Its own RNG stream and name prefix `za`: the main program's draws are unchanged.
// Under the block-shapes switch. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class live_alias_band {
	public:
		explicit live_alias_band(uint64_t seed) : rng_(mix64(seed + 0x3C6EF372FE94F82BULL)) {}

		bool roll() { return rng_.chance(40); }

		// an element kind: the table's declared type, an element ($X a float literal, $N an int literal), the reads through the reference
		// zar, a write through it, and a reference parameter that takes it
		struct kind { const char* table; const char* element; const char* reads; const char* write; const char* parameter; };
		static constexpr kind k_kinds[] = {
			{"var", "[$X, $N.25]", "float zax0 = zar[0]; float zax1 = zar[1]; zas += zax0; zas += zax1;", "zar[1] = zar[1] + 0.5;", "var& zaheld"},                               // an array row
			{"array<zaE>", "zamk($X, $N)", "float zax = zar.x; int zan = zar.n; zas += zax; zat += zan;", "zar.n += 1;", "zaE& zaheld"},                                    // a class value
			{"array<shared_ptr<zaE>>", "make_shared<zaE>(zamk($X, $N))", "float zax = zar.x; int zan = zar.n; zas += zax; zat += zan;", "zar.n += 1;", "var& zaheld"},      // a handle
			{"array<var>", "zamk($X, $N)", "float zax = zar.x; int zan = zar.n; zas += zax; zat += zan;", "zar.n += 1;", "var& zaheld"},                                    // a class value in an untyped table
			{"array<string>", "\"s$N\"", "int zan = zar.size(); zat += zan; if (zar == \"s3\") { zat += 7; }", "zar += \"q\";", "var& zaheld"},                          // a string
			{"array<function<int(int)>>", "(int zaq) => zaq + $N", "int zan = zar(zai); zat += zan;", "zar = (int zaq) => zaq * 2;", "var& zaheld"},                             // a function, called through the reference
		};
		// a spelling: the reference's declared type, whether a range-for declares it, the kinds it is drawn for (a bit per k_kinds row) and
		// whether it is const
		struct spelling { const char* type; bool range; uint32_t kinds; bool constant; };
		static constexpr spelling k_spellings[] = {
			{"var&", false, 0b111111, false}, {"auto&", false, 0b111111, false}, {"zaE&", false, 0b01110, false}, {"array<float>&", false, 0b00001, false}, {"shared_ptr<zaE>&", false, 0b00100, false},
			{"string&", false, 0b10000, false}, {"function<int(int)>&", false, 0b100000, false}, {"auto&", true, 0b111111, false}, {"var&", true, 0b111111, false}, {"zaE&", true, 0b01010, false}, {"string&", true, 0b10000, false},
			{"const auto&", false, 0b111111, true}, {"const zaE&", false, 0b01110, true}, {"const array<float>&", false, 0b00001, true},
			{"const shared_ptr<zaE>&", false, 0b00100, true}, {"const string&", false, 0b10000, true},
			{"const auto&", true, 0b111111, true}, {"const zaE&", true, 0b01010, true}, {"const string&", true, 0b10000, true},
		};
		// what the callee does to the table zaT ($J an index, $E a new element; zaU is a second table of the kind)
		static constexpr const char* k_actions[] = {
			"zaT = zaU;",                               // the table replaced
			"zaT.erase($J);",                           // an element erased: below the reference's, its own, or above
			"zaT.insert($J, $E);",                      // an element inserted
			"zaT.clear(); zaT.push($E); zaT.push($E);", // cleared and filled again
			"zaT.clear();",
			"zaT.push($E);",
			"zaT[$J] = $E;",                            // the element stored to
			"zaT[$J] = zaU[0];",                        // a handle element pointed at another object (a copy for the other kinds)
			"zaT[$J] = zaother($X, $N);",               // the element replaced by a value of another class (a typed table refuses the store)
			"",                                         // nothing
		};

		std::string emit() {
			const uint32_t ki = rng_.below(static_cast<uint32_t>(std::size(k_kinds)));
			kind_ = &k_kinds[ki];
			const spelling* sp = &k_spellings[rng_.below(static_cast<uint32_t>(std::size(k_spellings)))];
			while (!((sp->kinds >> ki) & 1u)) { sp = &k_spellings[rng_.below(static_cast<uint32_t>(std::size(k_spellings)))]; }
			const int effect = static_cast<int>(rng_.below(4));   // 0 a kept call, 1 a raw call's own call, 2 a method statement, 3 the reference as an argument
			const int n = static_cast<int>(rng_.range(4, 7));
			std::string out = "class zaE { float x = 0.0; int n = 0; }\nfunction zamk(float x, int n) -> zaE { zaE e = zaE(); e.x = x; e.n = n; return e; }\n"
			                  "class zaF { float x = 0.0; int n = 0; }\nfunction zaother(float x, int n) -> zaF { zaF e = zaF(); e.x = x; e.n = n; return e; }\n";
			out += std::string(kind_->table) + " zaT = " + table(n) + ";\n" + kind_->table + " zaU = " + table(static_cast<int>(rng_.range(2, 6))) + ";\nint zaN = 0;\n";
			std::string cases;
			const int changes = static_cast<int>(rng_.range(1, 3));
			int at = static_cast<int>(rng_.range(2, 5));
			for (int c = 0; c < changes; ++c) {
				cases += "case " + std::to_string(at) + ": " + action(n) + " break; ";
				at += static_cast<int>(rng_.range(2, 6));
			}
			const std::string body = "zaN += 1; switch (zaN) { " + cases + "default: break; }";
			if (effect == 2) { out += "class zaC { int calls = 0; function change(int zap) { calls += 1; " + body + " } }\n"; }
			else { out += std::string("function zachange(") + (effect == 3 ? std::string(sp->constant ? "const " : "") + kind_->parameter + ", " : std::string()) + "int zap) -> int { " + body + " return zap; }\n"; }
			if (effect == 1) { out += "function zathrough(int zap) -> int { for (int zak = 0; zak < 2; ++zak) { if (zak == 1) { return zachange(zap); } } return 0; }\n"; }
			const std::string call = effect == 0 ? "int zaa = zachange(zai);" : effect == 1 ? "int zaa = zathrough(zai);" : effect == 2 ? "zac.change(zai); int zaa = zai;" : "int zaa = zachange(zar, zai);";
			std::string uses = kind_->reads;
			if (rng_.chance(40) && !sp->constant) { uses += std::string(" ") + kind_->write; }
			out += "function zawork() -> float {\n\tfloat zas = 0.0;\n\tint zat = 0;\n";
			if (effect == 2) { out += "\tzaC zac = zaC();\n"; }
			if (sp->range) {
				out += std::string("\tint zai = 0;\n\tfor (") + sp->type + " zar : zaT) {\n\t\t" + call + "\n\t\t" + uses + "\n\t\tzat += zaa;\n\t\tzai += 1;\n\t}\n";
			} else {
				const std::string index = rng_.chance(50) ? std::to_string(rng_.range(0, 2)) : "zai % " + std::to_string(rng_.range(2, 3));
				out += "\tfor (int zai = 0; zai < " + std::to_string(rng_.range(4, 8)) + "; ++zai) {\n\t\t" + sp->type + " zar = zaT[" + index + "];\n\t\t" + call + "\n\t\t" + uses + "\n\t\tzat += zaa;\n\t}\n";
			}
			out += "\treturn zas + zat;\n}\nstring zaout = \"\";\n";
			out += "for (int zark = 0; zark < " + std::to_string(rng_.range(2, 3)) + "; ++zark) { try { zaout += `${zawork()}`; } catch (zax) { zaout += `!${zax}`; } zaout += \"|\"; }\n";
			out += "zaout + `${zaT.size()}:${zaU.size()}`;\n";   // the harness's engine has no standard library: a template string, never to_string
			return out;
		}

	private:
		// a row's text with its draws: $X a float literal, $N an int literal, $J an index below n, $E an element of the kind
		std::string filled(const char* a_text, int n) {
			std::string out;
			for (const char* p = a_text; *p; ++p) {
				if (*p != '$') { out += *p; continue; }
				++p;
				if (*p == 'X') { out += std::to_string(rng_.range(1, 9)) + ".5"; }
				else if (*p == 'N') { out += std::to_string(rng_.range(1, 9)); }
				else if (*p == 'J') { out += std::to_string(rng_.range(0, n - 1)); }
				else { out += filled(kind_->element, n); }
			}
			return out;
		}

		std::string table(int count) {
			std::string out = "[";
			for (int i = 0; i < count; ++i) { if (i) out += ", "; out += filled(kind_->element, count); }
			return out + "]";
		}

		std::string action(int n) { return filled(k_actions[rng_.below(static_cast<uint32_t>(std::size(k_actions)))], n); }

		fuzz_rng rng_;
		const kind* kind_ = nullptr;
	};

} // namespace jai::fuzz
