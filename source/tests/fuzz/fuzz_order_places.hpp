#pragma once

// Call places (the ordering band under --order-args): a method call's receiver and a reference parameter's argument that name a
// container element, beside a later argument whose call restructures that container (an insert, a removal, a pop, a clear, a
// shrinking resize, growth past the buffer, a reverse). The rule: the receiver or argument is taken where it is evaluated, follows
// its element while the later arguments run, and the call raises once the element or entry is gone. The band appends its sites to
// the ordering program and their output to the model's: the program as written, and the variant with each place declared a
// reference first (`auto& r = a[i];`), which is what the rule says the call does. Elements of an inline class, of a boxed one (a
// string field) and of handles, rows of an array of arrays under a builtin, map entries, a field of an element. And a built-in
// method's receiver that is a whole variable, field or static, beside an argument whose call assigns it: the call is made on what it
// holds then. Its own RNG stream and name prefix `zq`: the ordering program's draws are unchanged.

#include "fuzz_harness.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace jai::fuzz::order {

	class call_places {
	public:
		explicit call_places(uint64_t seed) : rng_(mix64(seed + 0xD1B54A32D192ED03ULL)) {}

		bool roll() { return rng_.chance(60); }

		struct block { std::string original, variant, expected; };

		block emit() {
			block out;
			out.original = out.variant = prelude();
			const int sites = static_cast<int>(rng_.range(3, 7));
			std::string calls;
			for (int s = 0; s < sites; ++s) {
				const site drawn = draw();
				const std::string name = "zqs" + std::to_string(s);
				const int rounds = static_cast<int>(rng_.range(1, 3));
				out.original += function(name, rounds, drawn.in, written(drawn));
				out.variant += function(name, rounds, drawn.in, declared(drawn));
				calls += "print(" + name + "());\n";
				const std::string line = modeled(drawn);
				for (int r = 0; r < rounds; ++r) { out.expected += line + ";"; }
				out.expected += "\n";
			}
			emit_assigned(out, calls);
			out.original += calls;
			out.variant += calls;
			return out;
		}

	private:
		enum class home : uint8_t { inline_values, boxed_values, handles, rows, entries };
		enum class use : uint8_t { take, bump, reference, const_reference, by_value, field, push };
		struct change { int op = 0; int k = 0; };
		struct site {
			home in = home::inline_values;
			use as = use::take;
			int index = 0;
			bool computed = false;
			std::vector<change> changes;
		};

		static constexpr int k_count = 5;
		fuzz_rng rng_;

		static const char* array_of(home h) {
			switch (h) {
			case home::inline_values: return "zqA";
			case home::boxed_values: return "zqB";
			case home::handles: return "zqH";
			case home::rows: return "zqR";
			default: return "zqM";
			}
		}
		static const char* changer_of(home h) {
			switch (h) {
			case home::inline_values: return "zqa";
			case home::boxed_values: return "zqb";
			case home::handles: return "zqh";
			case home::rows: return "zqr";
			default: return "zqm";
			}
		}
		static const char* values_of(home h) {
			switch (h) {
			case home::inline_values: return "zqva";
			case home::boxed_values: return "zqvb";
			case home::handles: return "zqvh";
			case home::rows: return "zqvr";
			default: return "zqvm";
			}
		}

		static std::string changers(const char* name, const char* array, const std::string& make, const std::string& grown) {
			return std::string("int ") + name + "(int op, int k) {\n"
				"\tif (op == 0) { " + make + " " + array + ".insert(k, zqn); }\n"
				"\telse if (op == 1) { " + array + ".remove(k); }\n"
				"\telse if (op == 2) { " + array + ".pop(); }\n"
				"\telse if (op == 3) { " + array + ".clear(); }\n"
				"\telse if (op == 4) { " + array + ".resize(k); }\n"
				"\telse if (op == 5) { for (int i = 0; i < 40; ++i) { " + grown + " " + array + ".push(zqn); } }\n"
				"\telse { " + array + ".reverse(); }\n"
				"\treturn 7;\n}\n";
		}

		static std::string prelude() {
			std::string out =
				"class zqP { int v = 0; int take(int x) { return v * 100 + x; } void bump(int x) { v += x; } }\n"
				"class zqQ { string n = \"q\"; int v = 0; int take(int x) { return v * 100 + x; } void bump(int x) { v += x; } }\n"
				"array<zqP> zqA = [];\narray<zqQ> zqB = [];\narray<shared_ptr<zqP>> zqH = [];\narray<array<int>> zqR = [];\nmap<string, zqP> zqM = {};\n"
				"function zqfill() {\n\tzqA = []; zqB = []; zqH = []; zqR = []; zqM = {};\n"
				"\tfor (int i = 1; i <= " + std::to_string(k_count) + "; ++i) {\n"
				"\t\tzqP p; p.v = i; zqA.push(p);\n\t\tzqQ q; q.v = i; zqB.push(q);\n\t\tshared_ptr<zqP> h = new zqP(); h.v = i; zqH.push(h);\n"
				"\t\tarray<int> row = []; for (int k = 0; k < i; ++k) { row.push(i); } zqR.push(row);\n\t\tzqM[\"k\" + to_string(i)] = p;\n\t}\n}\n";
			out += changers("zqa", "zqA", "zqP zqn; zqn.v = 90 + k;", "zqP zqn; zqn.v = 50;");
			out += changers("zqb", "zqB", "zqQ zqn; zqn.v = 90 + k;", "zqQ zqn; zqn.v = 50;");
			out += changers("zqh", "zqH", "shared_ptr<zqP> zqn = new zqP(); zqn.v = 90 + k;", "shared_ptr<zqP> zqn = new zqP(); zqn.v = 50;");
			out += changers("zqr", "zqR", "array<int> zqn = [9, 9, 9, 9, 9, 9, 9, 9, 9];", "array<int> zqn = [];");
			out +=
				"int zqm(int op, int k) {\n\tif (op == 0) { zqP p; p.v = 90 + k; zqM[\"j\" + to_string(k)] = p; }\n"
				"\telse if (op == 1) { zqM.erase(\"k\" + to_string(k)); }\n\telse { zqM.clear(); }\n\treturn 7;\n}\n"
				"int zqtwo(zqP& p, int x) { p.v += 1000; return p.v + x; }\n"
				"int zqtwoq(zqQ& p, int x) { p.v += 1000; return p.v + x; }\n"
				"int zqrd(const zqP& p, int x) { return p.v * 10 + x; }\n"
				"int zqrdq(const zqQ& p, int x) { return p.v * 10 + x; }\n"
				"int zqval(zqP p, int x) { return p.v * 10 + x; }\n"
				"int zqfld(int& f, int x) { f += 30; return f + x; }\n"
				"int zqsum(int a, int b) { return a * 10 + b; }\n"
				"function zqva() -> string { string s = \"\"; for (int i = 0; i < zqA.size() && i < 8; ++i) { s += to_string(zqA[i].v) + \" \"; } return s; }\n"
				"function zqvb() -> string { string s = \"\"; for (int i = 0; i < zqB.size() && i < 8; ++i) { s += to_string(zqB[i].v) + \" \"; } return s; }\n"
				"function zqvh() -> string { string s = \"\"; for (int i = 0; i < zqH.size() && i < 8; ++i) { s += to_string(zqH[i].v) + \" \"; } return s; }\n"
				"function zqvr() -> string { string s = \"\"; for (int i = 0; i < zqR.size() && i < 8; ++i) { s += to_string(zqR[i].size()) + \" \"; } return s; }\n"
				"function zqvm() -> string { string s = \"\"; for (int i = 1; i <= " + std::to_string(k_count) + "; ++i) { if (zqM.has(\"k\" + to_string(i))) { s += to_string(zqM[\"k\" + to_string(i)].v) + \" \"; } } return s + \"/\" + to_string(zqM.size()); }\n";
			return out;
		}

		// what an array holds after a change, and where the place taken at `at` stands (-1: its element is gone)
		static void apply(std::vector<int>& held, int& at, const change& c, int fresh, int grown) {
			const int size = static_cast<int>(held.size());
			switch (c.op) {
			case 0: held.insert(held.begin() + c.k, fresh); if (at >= c.k) { ++at; } break;
			case 1: held.erase(held.begin() + c.k); at = at == c.k ? -1 : at > c.k ? at - 1 : at; break;
			case 2: held.pop_back(); if (at == size - 1) { at = -1; } break;
			case 3: held.clear(); at = -1; break;
			case 4: held.resize(static_cast<size_t>(c.k)); if (at >= c.k) { at = -1; } break;
			case 5: held.insert(held.end(), 40, grown); break;
			default: std::reverse(held.begin(), held.end()); break;   // a reverse keeps a reference on its slot
			}
		}

		site draw() {
			site s;
			const uint32_t where = rng_.below(10);
			s.in = where < 3 ? home::inline_values : where < 5 ? home::boxed_values : where < 7 ? home::handles : where < 9 ? home::rows : home::entries;
			if (s.in == home::rows) { s.as = use::push; }
			else if (s.in == home::entries) { s.as = rng_.chance(60) ? use::take : use::reference; }
			else {
				// a handle's field is its object's, which follows the object; a by-value parameter of the boxed class has no callee here
				static constexpr use plain[] = { use::take, use::take, use::bump, use::reference, use::reference, use::const_reference, use::by_value, use::field };
				do { s.as = plain[rng_.below(8)]; } while ((s.in == home::handles && (s.as == use::by_value || s.as == use::field)) || (s.in == home::boxed_values && s.as == use::by_value));
			}
			s.index = static_cast<int>(rng_.below(k_count));
			s.computed = s.in != home::entries && rng_.chance(30);
			const int changes = rng_.chance(25) ? 2 : 1;
			int size = k_count, at = s.index;
			std::vector<int> scratch(static_cast<size_t>(k_count), 0);
			for (int c = 0; c < changes; ++c) {
				change drawn;
				if (s.in == home::entries) {
					const uint32_t pick = rng_.below(6);
					drawn.op = pick < 2 ? 0 : pick < 5 ? 1 : 2;
					drawn.k = drawn.op == 1 && rng_.chance(45) ? s.index + 1 : static_cast<int>(rng_.range(1, k_count));
				} else {
					static constexpr int weighted[] = { 0, 0, 0, 1, 1, 1, 2, 2, 3, 4, 5, 6 };
					do { drawn.op = weighted[rng_.below(12)]; } while (size == 0 && (drawn.op == 1 || drawn.op == 2 || drawn.op == 4));
					// near the place: before it, at it, after it
					if (drawn.op == 0) { drawn.k = rng_.chance(60) && at >= 0 ? std::min(size, std::max(0, at + static_cast<int>(rng_.range(-1, 1)))) : static_cast<int>(rng_.below(static_cast<uint32_t>(size + 1))); }
					else if (drawn.op == 1) { drawn.k = rng_.chance(60) && at >= 0 ? std::min(size - 1, std::max(0, at + static_cast<int>(rng_.range(-1, 1)))) : static_cast<int>(rng_.below(static_cast<uint32_t>(size))); }
					else if (drawn.op == 4) { drawn.k = static_cast<int>(rng_.below(static_cast<uint32_t>(size))); }
					apply(scratch, at, drawn, 0, 0);
					size = static_cast<int>(scratch.size());
				}
				s.changes.push_back(drawn);
			}
			return s;
		}

		static std::string place_of(const site& s) {
			if (s.in == home::entries) { return "zqM[\"k" + std::to_string(s.index + 1) + "\"]"; }
			const std::string index = s.computed ? "zqi + " + std::to_string(s.index - 1) : std::to_string(s.index);
			return std::string(array_of(s.in)) + "[" + index + "]" + (s.as == use::field ? ".v" : "");
		}
		static std::string change_of(const site& s, size_t c) {
			return std::string(changer_of(s.in)) + "(" + std::to_string(s.changes[c].op) + ", " + std::to_string(s.changes[c].k) + ")";
		}
		static std::string call_of(const site& s, const std::string& place, const std::string& argument) {
			switch (s.as) {
			case use::take: return "zqw = to_string(" + place + ".take(" + argument + "));";
			case use::bump: return place + ".bump(" + argument + "); zqw = \"ok\";";
			case use::reference: return std::string("zqw = to_string(") + (s.in == home::boxed_values ? "zqtwoq" : "zqtwo") + "(" + place + ", " + argument + "));";
			case use::const_reference: return std::string("zqw = to_string(") + (s.in == home::boxed_values ? "zqrdq" : "zqrd") + "(" + place + ", " + argument + "));";
			case use::by_value: return "zqw = to_string(zqval(" + place + ", " + argument + "));";
			case use::field: return "zqw = to_string(zqfld(" + place + ", " + argument + "));";
			default: return place + ".push(" + argument + "); zqw = \"ok\";";
			}
		}
		// the site as the program writes it: the place and the changing argument in one call
		static std::string written(const site& s) {
			const std::string argument = s.changes.size() == 2 ? "zqsum(" + change_of(s, 0) + ", " + change_of(s, 1) + ")" : change_of(s, 0);
			return "try { " + call_of(s, place_of(s), argument) + " } catch (e) { zqw = \"E:\" + e; }";
		}
		// the same with the place declared first, as the rule binds it (a by-value parameter's argument copied first), then each change
		static std::string declared(const site& s) {
			std::string out = "try { " + std::string(s.as == use::by_value ? "auto" : "auto&") + " zqt = " + place_of(s) + "; int zqx = " + change_of(s, 0) + "; ";
			if (s.changes.size() == 2) { out += "int zqy = " + change_of(s, 1) + "; "; }
			return out + call_of(s, "zqt", s.changes.size() == 2 ? "zqsum(zqx, zqy)" : "zqx") + " } catch (e) { zqw = \"E:\" + e; }";
		}
		// a site's function: each round fills the containers, runs the site and reads its result and what its container holds
		static std::string function(const std::string& name, int rounds, home in, const std::string& body) {
			return "function " + name + "() -> string {\n\tstring zqo = \"\";\n\tint zqi = 1;\n\tfor (int zqk = 0; zqk < " + std::to_string(rounds) + "; ++zqk) {\n\t\tzqfill();\n\t\tstring zqw = \"\";\n\t\t" + body +
			       "\n\t\tzqo += zqw + \"|\" + " + values_of(in) + "() + \";\";\n\t}\n\treturn zqo;\n}\n";
		}

		void emit_assigned(block& out, std::string& calls) {
			const std::string shared =
				"class zqN { int v = 0; zqN(int k) { v = k; } int hit(int d) { v -= d; return v; } int mix(int a, int d) { v -= a + d; return v; } }\nzqN zqc = zqN(0);\nvar zqe = zqN(0);\n"
				"class zqG { array<int> f = []; static array<int> s = []; zqN c = zqN(0); var e = zqN(0); static zqN sc = zqN(0); static var se = zqN(0); }\nclass zqKeeper { zqG g = zqG(); }\nzqG zqg = zqG();\nzqKeeper zqq = zqKeeper();\narray<int> zqx = [];\nvar zqd = [];\n"
				"int zqset(int n) {\n\tarray<int> v = [];\n\tfor (int i = 0; i < n; ++i) { v.push(i); }\n\tzqx = v; zqd = v; zqg.f = v; zqG::s = v;\n\tzqKeeper q = zqKeeper(); q.g.f = v; q.g.e = zqN(n * 10); zqq = q;\n"
				"\tzqc = zqN(n * 10); zqe = zqN(n * 10); zqg.c = zqN(n * 10); zqg.e = zqN(n * 10); zqG::sc = zqN(n * 10); zqG::se = zqN(n * 10);\n\treturn n;\n}\n";
			out.original += shared;
			out.variant += shared;
			const int sites = static_cast<int>(rng_.range(1, 4));
			for (int s = 0; s < sites; ++s) {
				if (rng_.below(3) == 0) {
					emit_assigned_object(out, calls, "zqo" + std::to_string(s));
					continue;
				}
				static constexpr const char* places[] = { "zqx", "zqd", "zqg.f", "zqG::s", "zqp", "zqq.g.f" };
				const std::string place = places[rng_.below(6)];
				const int n = static_cast<int>(rng_.range(1, 5)), rounds = static_cast<int>(rng_.range(1, 3));
				const std::string count = std::to_string(n);
				std::vector<int> held;
				for (int i = 0; i < n; ++i) { held.push_back(i); }
				std::string before = "zqw = to_string(", method = ".contains(", argument = "zqset(" + count + ") - 1", after = "));", result = "true";
				if (const uint32_t pick = rng_.below(5); pick < 4) {
					before.clear(); result.clear(); after = ");";
					if (pick < 2) { method = ".push("; argument = "zqset(" + count + ")"; held.push_back(n); }
					else if (pick == 2) { method = ".insert("; argument = "zqset(" + count + ") - " + count; after = ", 7);"; held.insert(held.begin(), 7); }
					else { method = ".resize("; held.pop_back(); }
				}
				const std::string name = "zqo" + std::to_string(s);
				auto body = [&](const std::string& call) {
					return "function " + name + "(array<int>& zqp) -> string {\n\tstring zqo = \"\";\n\tfor (int zqk = 0; zqk < " + std::to_string(rounds) + "; ++zqk) {\n\t\tzqset(6);\n\t\tstring zqw = \"\";\n\t\t" + call +
					       "\n\t\tzqo += zqw + `|${" + place + "};`;\n\t}\n\treturn zqo;\n}\n";
				};
				out.original += body(before + place + method + argument + after);
				out.variant += body("auto& zqt = " + place + "; int zqn = " + argument + "; " + before + "zqt" + method + "zqn" + after);
				calls += "print(" + name + "(zqx));\n";
				std::string listed;
				for (int v : held) { listed += (listed.empty() ? "" : ", ") + std::to_string(v); }
				for (int r = 0; r < rounds; ++r) { out.expected += result + "|[" + listed + "];"; }
				out.expected += "\n";
			}
		}

		// a class value's method, called on the object its place holds once the argument assigned it
		void emit_assigned_object(block& out, std::string& calls, const std::string& name) {
			static constexpr const char* places[] = { "zqc", "zqe", "zqg.c", "zqg.e", "zqG::sc", "zqG::se", "zqp", "zqq.g.e" };
			const std::string place = places[rng_.below(8)];
			const int n = static_cast<int>(rng_.range(1, 5)), rounds = static_cast<int>(rng_.range(1, 3));
			const bool mixed = rng_.below(2) == 1;
			const std::string method = mixed ? ".mix(3, " : ".hit(", argument = "zqset(" + std::to_string(n) + ")";
			auto body = [&](const std::string& call) {
				return "function " + name + "(zqN& zqp) -> string {\n\tstring zqo = \"\";\n\tfor (int zqk = 0; zqk < " + std::to_string(rounds) + "; ++zqk) {\n\t\tzqset(6);\n\t\t" + call +
				       "\n\t\tzqo += `${zqw}|${" + place + ".v};`;\n\t}\n\treturn zqo;\n}\n";
			};
			out.original += body("int zqw = " + place + method + argument + ");");
			out.variant += body("auto& zqt = " + place + "; int zqn = " + argument + "; int zqw = zqt" + method + "zqn);");
			calls += "print(" + name + (rng_.below(2) == 1 ? "(zqc));\n" : "(zqe));\n");
			const std::string left = std::to_string(n * 9 - (mixed ? 3 : 0));
			for (int r = 0; r < rounds; ++r) { out.expected += left + "|" + left + ";"; }
			out.expected += "\n";
		}

		// one round's text by the rule: the result (or the raise) and what the container holds
		static std::string modeled(const site& s) {
			const int argument = s.changes.size() == 2 ? 77 : 7;
			if (s.in == home::entries) {
				std::vector<int> held(static_cast<size_t>(k_count));
				std::vector<bool> present(static_cast<size_t>(k_count), true);
				for (int i = 0; i < k_count; ++i) { held[static_cast<size_t>(i)] = i + 1; }
				int extra = 0;
				bool gone = false;
				std::vector<int> added;
				for (const change& c : s.changes) {
					if (c.op == 0) { if (std::find(added.begin(), added.end(), c.k) == added.end()) { added.push_back(c.k); ++extra; } }
					else if (c.op == 1) { if (present[static_cast<size_t>(c.k - 1)]) { present[static_cast<size_t>(c.k - 1)] = false; if (c.k - 1 == s.index) { gone = true; } } }
					else { std::fill(present.begin(), present.end(), false); extra = 0; added.clear(); gone = true; }
				}
				std::string result;
				if (gone) { result = "E:Reference to a removed map entry"; }
				else if (s.as == use::take) { result = std::to_string(held[static_cast<size_t>(s.index)] * 100 + argument); }
				else { held[static_cast<size_t>(s.index)] += 1000; result = std::to_string(held[static_cast<size_t>(s.index)] + argument); }
				std::string state;
				int count = extra;
				for (int i = 0; i < k_count; ++i) { if (present[static_cast<size_t>(i)]) { state += std::to_string(held[static_cast<size_t>(i)]) + " "; ++count; } }
				return result + "|" + state + "/" + std::to_string(count);
			}
			std::vector<int> held(static_cast<size_t>(k_count));
			for (int i = 0; i < k_count; ++i) { held[static_cast<size_t>(i)] = i + 1; }
			const int taken = held[static_cast<size_t>(s.index)];
			int at = s.index;
			const bool rows = s.in == home::rows;
			for (const change& c : s.changes) { apply(held, at, c, rows ? 9 : 90 + c.k, rows ? 0 : 50); }
			std::string result;
			if (s.as == use::by_value) { result = std::to_string(taken * 10 + argument); }   // its value was taken where it was evaluated
			else if (at < 0) { result = "E:Reference to a removed array element"; }
			else {
				int& v = held[static_cast<size_t>(at)];
				switch (s.as) {
				case use::take: result = std::to_string(v * 100 + argument); break;
				case use::bump: v += argument; result = "ok"; break;
				case use::reference: v += 1000; result = std::to_string(v + argument); break;
				case use::const_reference: result = std::to_string(v * 10 + argument); break;
				case use::field: v += 30; result = std::to_string(v + argument); break;
				default: v += 1; result = "ok"; break;   // a row's size after the push
				}
			}
			std::string state;
			for (size_t i = 0; i < held.size() && i < 8; ++i) { state += std::to_string(held[i]) + " "; }
			return result + "|" + state;
		}
	};

} // namespace jai::fuzz::order
