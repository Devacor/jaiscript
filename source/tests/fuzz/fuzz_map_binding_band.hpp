#pragma once

// Map binding band: functions iterating a map of scalars or strings by auto& [k, v], const auto& [k, v], auto [k, v] or const auto [k, v]
// (a global, a reference parameter naming it, a local, a handle's field) whose bodies read the names beside everything that can write the
// map behind them - a store by the map's name or through a parameter naming it, a helper writing the global or the handle's map, an erase,
// an insert - and beside writes through the names themselves (a store, a writing reference argument of a
// function, a method, a static, a constructor, a base's constructor, a functor, a lambda or a function variable, an alias). The VM gives a read-only
// binding the entry's values and a by-value one its copies, so a program's results must not depend on engine::local_alias or the miss
// lever. Its own RNG stream and name prefix `zm`; generate_program's default (never) keeps the programs of the gates that replay seeds.

#include "fuzz_harness.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class map_binding_band {
	public:
		explicit map_binding_band(uint64_t seed) : rng_(mix64(seed + 0x5851F42D4C957F2DULL)) {}

		bool roll() { return rng_.chance(30); }

		std::string emit() {
			std::vector<std::string> out{
				"class zmB { map<string, int> m = {\"a\": 1, \"b\": 2, \"c\": 3}; }",
				"map<string, int> zmG = {\"a\": " + lit() + ", \"b\": " + lit() + ", \"d\": " + lit() + "};",
				"map<int, string> zmN = {1: \"x\", 2: \"yy\", 5: \"zzz\"};",
				"shared_ptr<zmB> zmP = make_shared<zmB>();",
				"int zmpure(int v) { int t = v * 3; t += 1; return t; }",
				"int zmlen(const string& s) { return s.size(); }",
				"void zmbump() { zmG[\"a\"] = zmG[\"a\"] + 1; zmG[\"e\"] = 4; }",
				"void zmerase() { zmG.remove(\"b\"); }",
				"void zmref(int& r) { r = r + 5; }",
				"void zmrefm(map<string, int>& m) { m[\"a\"] = m[\"a\"] + 7; }",
				"void zmhandle() { zmP.m[\"b\"] = zmP.m[\"b\"] + 11; }",
				"void zmtext(string& s) { s += \"!\"; }",
				"class zmC { int n = 0; zmC() {} zmC(int& r) { r = r + 6; } zmC(map<string, int>& m) { m[\"a\"] = m[\"a\"] + 8; } void set(int& r) { r = r + 3; } static void put(int& r) { r = r + 4; } "
				"void operator()(int& r) { r = r + 9; } }",
				"class zmD : zmC { zmD(int& r, int by) : zmC(r) { n = by; } }",
				"class zmR { int n = 0; zmR(const int& r) { n = r; } }",
				"zmC zmO = zmC();",
				"auto zmL = [](int& r) { r = r + 7; };",
				"function<void(int&)> zmF = zmref;",
			};
			const int fns = static_cast<int>(rng_.range(2, 4));
			std::string calls;
			for (int f = 0; f < fns; ++f) {
				const std::string name = "zmf" + std::to_string(f);
				for (auto& l : function(name)) out.push_back(std::move(l));
				calls += " + " + name + "(zi, zmG)";
			}
			out.push_back("int zmt = 0;");
			out.push_back("for (int zi = 0; zi < 3; zi++) { zmt = zmt" + calls + "; }");
			out.push_back("[zmt, zmG.size(), zmG.get(\"a\", 0), zmG.get(\"b\", 0), zmP.m[\"b\"], zmN.size(), zmN.get(1, \"\")];");
			std::string text;
			for (const auto& l : out) text += l + "\n";
			return text;
		}

	private:
		fuzz_rng rng_;

		std::string lit() { return std::to_string(rng_.range(-4, 9)); }

		std::vector<std::string> function(const std::string& name) {
			static const char* const decls[] = {"auto&", "const auto&", "auto", "const auto"};
			const char* decl = decls[rng_.below(4)];
			const bool writable = decl[0] == 'a';
			const bool own = rng_.chance(35);
			std::vector<std::string> body;
			body.push_back("int " + name + "(int i, map<string, int>& pm) {");
			body.push_back("\tint acc = " + lit() + ";");
			if (own) body.push_back("\tmap<string, int> own = {\"a\": i, \"b\": " + lit() + "};");
			std::string source;
			switch (rng_.below(own ? 4 : 3)) {
				case 0: source = "zmG"; break;
				case 1: source = "pm"; break;
				case 2: source = "zmP.m"; break;
				default: source = "own"; break;
			}
			body.push_back("\ttry {");
			body.push_back(std::string("\t\tfor (") + decl + " [k, v] : " + source + ") {");
			const int stmts = static_cast<int>(rng_.range(1, 4));
			for (int s = 0; s < stmts; ++s) body.push_back("\t\t\t" + statement(writable, own));
			body.push_back("\t\t\tacc = acc + v * 2 + zmlen(k);");
			body.push_back("\t\t}");
			if (rng_.chance(35)) {
				body.push_back(std::string("\t\tfor (") + decls[rng_.below(4)] + " [k, v] : zmN) {");
				body.push_back("\t\t\t" + (rng_.chance(30) ? std::string("zmN[k] = v + \"q\";") : std::string("acc = acc + k;")));
				body.push_back("\t\t\tacc = acc + k + v.size();");
				body.push_back("\t\t}");
			}
			body.push_back("\t} catch (e) { acc = acc + 1000; }");
			body.push_back("\treturn acc;");
			body.push_back("}");
			return body;
		}

		std::string statement(bool writable, bool own) {
			if (rng_.chance(30)) {   // each kind of callee takes the name, the map's own entry or a local by reference
				static const char* const callees[] = {"zmC(@);", "zmD(@, 2);", "{ zmC made(@); }", "{ array<zmC> made = [zmC(@)]; acc = acc + made.size(); }", "make_shared<zmC>(@);",
				                                      "zmO.set(@);", "zmC::put(@);", "zmO(@);", "zmL(@);", "zmF(@);", "acc = acc + zmR(@).n;", "zmref(@);"};
				static const char* const places[] = {"v", "pm[\"a\"]", "zmG[\"a\"]", "zmP.m[\"b\"]", "acc"};
				std::string result = callees[rng_.below(12)];
				result.replace(result.find('@'), 1, places[writable ? rng_.below(5) : 1 + rng_.below(4)]);
				return result;
			}
			if (rng_.chance(5)) return rng_.chance(50) ? "zmC(pm);" : "zmC(zmG);";
			switch (rng_.below(18)) {
				case 0: return "acc = acc + v;";
				case 1: return "acc = acc + zmlen(k);";
				case 2: return "acc = acc + zmpure(v);";
				case 3: return "zmbump();";
				case 4: return "zmerase();";
				case 5: return "zmref(acc);";
				case 6: return "zmrefm(pm);";
				case 7: return "zmhandle();";
				case 8: return "pm[\"c\"] = acc;";
				case 9: return own ? "own[\"a\"] = 9;" : "acc = acc + 2;";
				case 10: return writable ? "v = v + 1;" : "acc = acc + 3;";
				case 11: return writable ? "zmref(v);" : "acc = acc + v * 3;";
				case 12: return writable ? "{ auto& r = v; r = r + 2; }" : "{ const auto& r = v; acc = acc + r; }";
				case 13: return "{ string s = k; zmtext(s); acc = acc + s.size(); }";
				case 14: return "if (v > 2) { acc = acc + 1; }";
				case 15: return "zmG[\"a\"] = zmG[\"a\"] + v;";
				case 16: return "acc = acc + zmG.get(k, 0);";
				default: return "acc = acc + v * k.size();";
			}
		}
	};

} // namespace jai::fuzz
