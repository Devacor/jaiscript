#pragma once

// Operand band: a loop gives one operand to a class's operators and to a method and a function of the same T& parameter, and on drawn turns
// what the callee runs stores another value where the operand lives. The callee reads the parameter before and after: a T& names the variable,
// the field or the element, whoever takes it, so it reads the new value, and the old one's destructor runs at the store. Five tables make a
// program: where the operand lives (k_holders), what it is (k_kinds), who takes it (k_uses), how the parameter is spelled and what stores
// (k_ways); a new one is a row. A var may take a value of another kind, whose read then raises. Its own RNG stream and name prefix `zop`:
// the main program's draws are unchanged. Under the call-arguments band's switch. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class operand_band {
	public:
		explicit operand_band(uint64_t seed) : rng_(mix64(seed + 0x60BEE2BEE120FC15ULL)) {}

		bool roll() { return rng_.chance(35); }

		// a holder: its declaration at program scope or in the function ($T its declared type, $V a value) and the operand's name
		struct holder { const char* program; const char* local; const char* name; };
		static constexpr holder k_holders[] = {
			{"", "$T zopb = $V;", "zopb"},
			{"$T zopb = $V;", "", "zopb"},
			{"class zopF { $T b = $V; } zopF zopf;", "", "zopf.b"},
			{"array<$T> zopf = [$V, $V];", "", "zopf[1]"},
			{"map<string, $T> zopf = {\"k\": $V};", "", "zopf[\"k\"]"},
		};
		// a kind: its type and a value of it ($N its number)
		struct kind { const char* type; const char* value; };
		static constexpr kind k_kinds[] = { {"zopR", "zopR($N)"}, {"shared_ptr<zopR>", "make_shared<zopR>($N)"} };
		// who takes the operand $O
		static constexpr const char* k_uses[] = {
			"zopn += zopa + $O;", "if (zopa < $O) { zopn += 1; }", "if (zopa == $O) { zopn += 1; }", "zopn += zopa[$O];", "zopa += $O;",
			"zopn += zopa.plus($O);", "zopn += zopplus(zopa, $O);",
		};
		// what the callee runs for the store $S: a closure's, a method's of the receiver, a nested call's, the callee's own
		struct way { const char* change; const char* call; };
		static constexpr way k_ways[] = { {"if (g) { g(x); }", "$Achange(x);"}, {"$S", "$Achange(x);"}, {"zopagain(x, 2);", "$Achange(x);"}, {"", "$S"} };

		std::string emit() {
			const holder& at = k_holders[rng_.below(static_cast<uint32_t>(std::size(k_holders)))];
			const kind& of = k_kinds[rng_.chance(70) ? 0 : 1];
			const bool typed = rng_.chance(25), local = *at.local != 0, constant = rng_.chance(60);
			const uint32_t how = local ? 0 : rng_.below(static_cast<uint32_t>(std::size(k_ways)));
			const std::string name = at.name, parameter = constant ? "const zopR& o" : "zopR& o", every = std::to_string(rng_.range(1, 3));
			const std::string other = !typed && rng_.chance(20) ? "zopT % 2 == 0 ? 5 : " : "";
			const std::string store = "zopT += 1; if (zopT % " + every + " == 0) { " + name + " = " + other + filled(of.value, "x + 1") + "; }";
			const auto body = [&](const char* receiver, const char* result) {
				std::string call = k_ways[how].call;
				if (const size_t to = call.find("$A"); to != std::string::npos) { call.replace(to, 2, receiver); }
				return " { int x = o.v; " + (call == "$S" ? store : call) + " zopL += `(${x}:${o.v})`; " + (constant ? "" : "o.v += 10; ") + result + "}\n";
			};
			const std::string number = body("", "return x; "), truth = body("", "return x > 0; ");
			std::string out = "string zopL = \"\"; int zopT = 0;\nclass zopR { int v = 0; function<void(int)> g; zopR(int i) { v = i; } zopR(const zopR& o) { v = o.v; zopL += \"c\"; } ~zopR() { zopL += `~${v}`; }\n";
			out += "\tvoid change(int x) { " + (how == 1 ? store : std::string(k_ways[how].change)) + " }\n";
			out += "\tint operator+(" + parameter + ")" + number + "\tint operator[](" + parameter + ")" + number + "\tint plus(" + parameter + ")" + number;
			out += "\tbool operator<(" + parameter + ")" + truth + "\tbool operator==(" + parameter + ")" + truth + "\tvoid operator+=(" + parameter + ")" + body("", "") + "}\n";
			out += "int zopplus(zopR& zopa, " + parameter + ")" + body("zopa.", "return x; ");
			out += declared(at.program, of, typed) + "\n";
			if (how == 2) { out += "void zopagain(int x, int deep) { if (deep > 0) { zopagain(x, deep - 1); return; } " + store + " }\n"; }
			std::string turns = "for (int zopi = 0; zopi < " + std::to_string(rng_.range(4, 9)) + "; ++zopi) { ";
			if (!other.empty()) { turns += "if (zopi % 2 == 0) { " + name + " = " + filled(of.value, "zopi + 20") + "; } "; }
			for (int k = static_cast<int>(rng_.range(1, 2)); k > 0; --k) {
				std::string use = k_uses[rng_.below(static_cast<uint32_t>(std::size(k_uses)))];
				use.replace(use.find("$O"), 2, name);
				turns += "try { " + use + " } catch (zope) { zopL += `!${zope}`; } ";
			}
			turns += "zopL += \".\"; }";
			if (local && rng_.chance(40)) { turns = "auto zopgo = [&]() { " + turns + " }; zopgo();"; }   // the operand and the receiver captured
			out += "function zopwork() -> string {\n\tzopR zopa = zopR(0); int zopn = 0; " + declared(at.local, of, typed) + (how == 0 ? " zopa.g = [&](int x) { " + store + " };" : std::string());
			out += "\n\t" + turns + "\n\treturn zopL + `${zopn}`;\n}\nzopwork();\n";
			return out;
		}

	private:
		static std::string filled(std::string a_value, const std::string& a_number) { return a_value.replace(a_value.find("$N"), 2, a_number); }

		std::string declared(const char* a_text, const kind& a_kind, bool a_typed) {
			std::string out;
			for (const char* p = a_text; *p; ++p) {
				if (*p != '$') { out += *p; }
				else if (*++p == 'T') { out += a_typed ? a_kind.type : "var"; }
				else { out += filled(a_kind.value, std::to_string(rng_.range(1, 9))); }
			}
			return out;
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
