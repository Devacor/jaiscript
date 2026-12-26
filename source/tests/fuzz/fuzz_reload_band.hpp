#pragma once

// Reload band: a program that reloads what it declared while it runs. A module the program writes (yrm.jai, file::write) holds the
// globals, classes and functions an edit changes; live instances sit at program scope. A driver reaches each edit mid-frame (a
// function's loop, a driver class's method, the reloaded class's own method on the stack, a grafted callee, a range-for over live
// instances, a lambda) or at program scope, by one of three routes: the module rewritten and imported again (the route a runner
// takes too), the new text run by zr_exec (a reentrant execute) or the module rewritten and run by zr_run_file (execute_file of an
// imported path). Every rewrite grows the file, so its stamp moves. The run's results, its log of rejections and every live
// instance (the globals epilogue) are compared three ways, and the program checks itself against the hot-reload page's rules (a
// reload its check rejects changes nothing, one refused where a declaration runs keeps the statements before it, an accepted one runs
// the new bodies, a re-run global takes its initializer, a kept field keeps its value, a retyped one converts or takes its initializer,
// an added one its initializer, a const takes no write): a broken rule
// prints the harness's violation marker, which fails a run every backend agrees on. Its own RNG stream and name prefix `yr`.
// A third of the programs go on (cycle()): functions declared again and again, a unit each, so an address a call site remembers comes back.

#include "fuzz_harness.hpp"
#include "fuzz_referent_shapes.hpp"
#include "fuzz_value_return_shapes.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace jai::fuzz {

	class reload_band {
	public:
		explicit reload_band(uint64_t seed) : rng_(mix64(seed + 0x3C6EF372FE94F82BULL)), program_enum_(seed % 4 == 1), driver_bitwise_(seed % 3 != 0),
			namespace_plan_(seed % 2 == 0), pure_mode_(static_cast<int>((seed / 3) % 6)), referent_plan_((seed / 2) % 3 == 1), value_return_plan_((seed / 6) % 3 == 1), seed_(seed) {}

		bool roll() { return rng_.chance(15); }

		std::string emit() {
			module_text m;
			const int a_init = static_cast<int>(rng_.range(1, 9));
			const bool const_writes = rng_.chance(15);   // the loop assigns the module's const each iteration
			const int g0 = static_cast<int>(rng_.range(2, 9));
			m.globals = { "int yrg0 = " + std::to_string(g0) + ";", "float yrg1 = 1.5;", "array<int> yrg2 = [1, 2, 3];",
			              "string yrg3 = \"s\";", "int yrg4;", "const int yrk = 3;" };
			m.a_fields = { {"int", "a", std::to_string(a_init)}, {"float", "b", "2.0"}, {"array<int>", "c", "[1, 2]"}, {"string", "d", "\"x\""} };
			m.a_methods = { "int get() { return cast<int>(a); }", "int calc(int k) { return cast<int>(a) * k + 1; }",
			                "int spin(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += yrstep(i); } return s; }" };
			m.yrf = "int yrf(int x) { return x + 1; }";
			m.yrsmall = "int yrsmall(int x) { return x * 2; }";
			if (program_enum_) m.enum_decl.clear();
			const int n = static_cast<int>(rng_.range(3, 6));
			const int edits = rng_.chance(35) ? 2 : 1;
			const int at1 = static_cast<int>(rng_.below(static_cast<uint32_t>(n)));
			const int at2 = at1 + 1 + static_cast<int>(rng_.below(static_cast<uint32_t>(n - at1 > 1 ? n - at1 - 1 : 1)));
			const driver d = static_cast<driver>(rng_.below(static_cast<uint32_t>(driver::count)));
			std::vector<module_text> versions = { m };
			std::vector<route> routes;
			std::vector<std::string> reloads;
			const bool running_bitwise = driver_bitwise_ && d != driver::program_scope;
			state held = initial_state(m, g0);
			for (int k = 0; k < edits; ++k) {
				edit(m);
				module_text v = m;
				if (k == 0) v.pure = pure_mode_;
				versions.push_back(v);
				routes.push_back(static_cast<route>(rng_.below(static_cast<uint32_t>(route::count))));
				const outcome o = predict(v, held, running_bitwise);
				reloads.push_back(reload_text(render(v, k + 2), routes.back(), k + 1, const_of(v), o == outcome::rejected));
				if (o == outcome::accepted) held = apply(held, v, routes.back());
				m.broken = false;
			}
			if (namespace_plan_) {
				// a later unit declares yrN::yrv at the first reload; the namespace's own file loads again at the second
				reloads[0] += " yrnsA = zr_exec(\"namespace yrN { int yrv = 7; int yrget() { return yrv; } }\\n\");";
				if (edits > 1) {
					reloads[1] += " { file::write(yr_dir + \"yrn.jai\", \"namespace yrN { int yrq() { return yrv; } }\\n// loaded again, a longer file\\n\"); "
					              "try { import(yr_dir + \"yrn.jai\"); yrnsB = \"\"; } catch (e) { yrnsB = `${e}`; } }";
				}
			}
			std::string out = "import_recheck_interval(0);\nstring yr_dir = \"@ZRDIR@\";\nstring yrlog = \"\";\nint yrs1 = -1;\nint yrs2 = -1;\nbool yrkc = true;\n";
			out += std::string("void yrbad(string kind, string rule, var got) { print(`") + k_violation_marker + " [${kind}] ${rule}: got ${got}`); }\n";
			out += "string yrnames(var o) { string s = \"\"; for (auto f : reflect::fields(o)) { s += f[\"name\"] + \",\"; } return s; }\n";
			if (program_enum_) out += std::string(k_program_enum) + "\n";
			if (namespace_plan_) {
				out += "int yrv = 1;\nstring yrnsA = \"-\";\nstring yrnsB = \"-\";\n"
				       "file::write(yr_dir + \"yrn.jai\", \"namespace yrN { int yrq() { return yrv; } }\\n\");\nimport(yr_dir + \"yrn.jai\");\n";
			}
			const std::string at = std::to_string(d == driver::range_for ? at1 % 3 : at1);
			const std::string second = edits > 1 ? "if (i == " + std::to_string(at2) + ") { " + reloads[1] + " }\n\t\t" : "";
			if (d == driver::own_method) {
				out += "int yrstep(int i) {\n\tif (i == " + at + ") { " + reloads[0] + " }\n\t" + (edits > 1 ? second : "") + "return yrf(i) + yrsmall(i);\n}\n";
			} else {
				out += "int yrstep(int i) { return i; }\n";
			}
			out += "file::write(yr_dir + \"yrm.jai\", R\"zr(" + render(versions[0], 1) + ")zr\");\nimport(yr_dir + \"yrm.jai\");\n";
			out += "yrA yra = yrA();\nyra.a = 7;\nyrB yrb = yrB();\narray<yrA> yrs = [yrA(), yrA(), yrA()];\nyrs[1].a = 4;\nshared_ptr<yrA> yrh = make_shared<yrA>();\n"
			       "yrE yrev = yrE.ec;\narray<yrE> yrea = [yrE.ea, yrE.eb];\nauto yrch = yrco(40);\nint yrc0 = yrch.next();\n"
			       "string yrenum() { return `${cast<int>(yrE.ec)}|${yrE.ea | yrE.ec}`; }\n"   // compiled before any reload
			       "yrR yrr = yrR();\nclass yrS : yrQ { int yrw() override { return super::yrw() + 20; } }\nyrS yrsx = yrS();\n";
			// a call an edit no longer fits raises here, caught, and the next iteration runs on (half the plans leave it to end the run)
			const bool guarded = rng_.chance(50);
			const std::string sum = "acc = (acc + yrf(i) + yrsmall(i) + yra.get() + yrs[i % 3].calc(i) + cast<int>(yrg0) + yrg2.size() + yrb.more() + yrh.get()) % 100003;";
			const std::string use = (guarded ? "try { " + sum + " } catch (e) { yrlog += `!${e};`; }" : sum) + "\n"
			                        "\t\tyrlog += `${yrg3}${yrg4}${yrev}" + (driver_bitwise_ ? "${yrev | yrE.ea}" : "") + "${yrch.done() ? -1 : yrch.next()}${yrco(2).next()};`;\n" +
			                        (const_writes ? "\t\ttry { yrk = i; if (yrkc) { yrbad(\"const write\", \"a const took a write\", yrk); } yrlog += `k${yrk}`; } "
			                                        "catch (e) { if (!yrkc) { yrbad(\"plain write\", \"a plain global refused a write\", e); } yrlog += \"c\"; }\n" : "");
			const std::string first_reload = "if (i == " + at + ") { " + reloads[0] + " }\n\t\t" + second;
			switch (d) {
				case driver::loop:
					out += "int yrrun(int n) {\n\tint acc = 0;\n\tfor (int i = 0; i < n; ++i) {\n\t\t" + first_reload + use + "\t}\n\treturn acc;\n}\n";
					break;
				case driver::driver_method:
					out += "class yrD { int base = 0; int run(int n) {\n\tint acc = base;\n\tfor (int i = 0; i < n; ++i) {\n\t\t" + first_reload + use +
					       "\t}\n\treturn acc;\n} }\nyrD yrd = yrD();\nint yrrun(int n) { return yrd.run(n); }\n";
					break;
				case driver::own_method:
					out += "int yrrun(int n) {\n\tint acc = yra.spin(n);\n\tfor (int i = 0; i < n; ++i) {\n\t\t" + use + "\t}\n\treturn acc;\n}\n";
					break;
				case driver::callee:
					out += "int yrcallee(int i) {\n\t" + first_reload + "return yrsmall(i) + 1;\n}\n"
					       "int yrrun(int n) {\n\tint acc = 0;\n\tfor (int i = 0; i < n; ++i) {\n\t\tacc += yrcallee(i);\n\t\t" + use + "\t}\n\treturn acc;\n}\n";
					break;
				case driver::range_for:
					out += "int yrrun(int n) {\n\tint acc = 0;\n\tint i = 0;\n\tfor (auto& x : yrs) {\n\t\t" + first_reload + "acc += x.calc(i) + x.get();\n\t\t" + use +
					       "\t\ti = i + 1;\n\t}\n\treturn acc;\n}\n";
					break;
				case driver::lambda:
					out += "int yrrun(int n) {\n\tint acc = 0;\n\tauto yrl = [&](int i) -> int {\n\t\t" + first_reload + "return yrf(i);\n\t};\n"
					       "\tfor (int i = 0; i < n; ++i) {\n\t\tacc += yrl(i);\n\t\t" + use + "\t}\n\treturn acc;\n}\n";
					break;
				default:   // program scope: the edit between statements, then the loop
					out += "int yrrun(int n) {\n\tint acc = 0;\n\tfor (int i = 0; i < n; ++i) {\n\t\t" + use + "\t}\n\treturn acc;\n}\n";
					out += "int yrpre = yrrun(2);\n";
					for (const auto& r : reloads) { out += r + "\n"; }
					break;
			}
			out += "string yrout = \"\";\ntry { yrout = `${yrrun(" + std::to_string(n) + ")}`; } catch (e) { yrout = `!${e}`; }\n";
			out += self_checks(versions, routes, g0, const_writes, running_bitwise);
			if (namespace_plan_) out += namespace_checks();
			if (referent_plan_) out += referent_section(seed_);
			if (value_return_plan_) out += value_return_section(seed_);
			out += "yrout = yrout + \"|\" + yrlog + `|${yra}|${yrb}|${yrs}|${yrh.get()}|${yrg0}|${yrg2}|${yrev}|${yrea}|${yrch.done()}`;\nyrout;\n";
			return out;
		}

		// Units that follow emit()'s: six functions declared again in forms that bind their arguments another way, each called through one site.
		// Only a unit's end frees what it replaced, so each round is a unit
		std::vector<std::string> cycle() const {
			std::vector<std::string> result;
			if ((seed_ / 4) % 3 != 1) { return result; }
			static constexpr const char* k_forms[] = { "yrY& p, int& k", "yrY p, int& k", "yrY& p, int k" };
			for (int round = 0; round < 13; ++round) {
				std::string text = round == 0 ? "class yrY { int n = 1; }\n" : "";
				std::string calls;
				for (char site = '0'; site < '6'; ++site) {
					const std::string name = std::string("yry") + site;
					text += "void " + name + "(" + k_forms[round % 3] + ") { for (int i = 0; i < 1; ++i) { p.n += k; k += " + std::to_string(round + 1) + "; } }\n";
					calls += "\t{ yrY p = yrY(); int k = 1; for (int i = 0; i < 3; ++i) { " + name + "(p, k); } o += `${p.n}:${k} `; }\n";
				}
				if (round == 0) { text += "string yrcycle() {\n\tstring o = \"\";\n" + calls + "\treturn o;\n}\n"; }
				result.push_back(text + "yrcycle();\n");
			}
			return result;
		}

	private:
		enum class driver : uint8_t { loop, driver_method, own_method, callee, range_for, lambda, program_scope, count };
		enum class route : uint8_t { import, exec, run_file, count };
		// retype_rejected: refused where yrE's declaration runs, after the module's globals, which stand
		enum class outcome : uint8_t { accepted, rejected, retype_rejected, class_rejected };
		struct field { std::string type, name, init; };
		struct module_text {
			std::vector<std::string> globals;
			std::vector<field> a_fields;
			std::vector<std::string> a_methods;
			std::string a_hook;
			std::string b_base = "yrA";
			std::string yrf, yrsmall, extra;
			std::string enum_decl = "enum yrE { ea, eb, ec }";
			std::string coro = "coroutine int yrco(int n) { for (int i = 0; i < n; ++i) { yield i * 10; } return 99; }";
			std::string file_hook;
			bool broken = false;   // this version does not load: the reload is rejected and the code stays
			// 1: yrA declares a pure method (abstract with live instances), 2: yrQ::yrw pure while yrR uses super::yrw()'s value, 3: yrQ::yrw pure
			// and yrR calls it as a statement (accepted), 4: yrQ::yrw pure and yrR drops its override (abstract with a live instance)
			int pure = 0;
		};
		// what the rules leave in yra (a = 7) and in the globals after the versions a run reached: each field's printed value ("?" where
		// the band does not predict it), yrg0, the const
		struct state {
			std::vector<std::pair<std::string, std::string>> fields;   // name, printed value
			std::map<std::string, std::string> types;
			std::string yrf, yrsmall, coro, enum_decl;
			int pure = 0;
			double yrg0 = 0;
			bool yrg0_known = true;
			bool shadowed = false;   // another unit declared yrg0 again
			std::string yrk;
			bool yrk_const = true;
			bool const_known = true;
		};

		static bool const_of(const module_text& m) { return m.globals[5].rfind("const ", 0) == 0; }

		// a version the checker refuses changes nothing; one whose added initializer throws for yra (a = 7) has its class's reload refused
		static bool flags_kind(const std::string& decl) { return decl.rfind("enum_flags ", 0) == 0; }

		// guide/11: a member a later unit declares never enters the view of code an earlier unit wrote (yrq keeps reading the program's
		// yrv), the unit's file loaded again rebuilds its view, and yrN::yrv is the one cell every unit reaches
		static std::string namespace_checks() {
			return "if (yrnsA == \"\") { yrN::yrv = 9; }\n"
			       "if (yrnsA != \"-\" && yrnsA != \"\") { yrbad(\"namespace view\", \"a later unit declares yrN::yrv\", yrnsA); }\n"
			       "if (yrnsB != \"-\" && yrnsB != \"\") { yrbad(\"namespace view\", \"yrn.jai loads again\", yrnsB); }\n"
			       "if (yrN::yrq() != (yrnsA == \"\" && yrnsB == \"\" ? 9 : 1)) { yrbad(\"namespace view\", \"yrN::yrq() reads the yrv its view holds\", yrN::yrq()); }\n"
			       "if (yrnsA == \"\" && yrN::yrget() != 9) { yrbad(\"namespace view\", \"yrN::yrv is one cell\", yrN::yrget()); }\n";
		}

		// the check rejects the version before any of it runs: a parse error, the enum made a class, a class made abstract with live
		// instances, yrA's text reading a field it does not declare (the hook alone may name one the class in force holds) or, in an
		// initializer, one it declares below
		static bool check_rejects(const module_text& v, const state& held) {
			if (v.broken || v.enum_decl.rfind("class ", 0) == 0 || v.pure == 1 || v.pure == 2 || v.pure == 4) return true;
			bool a_declared = false, h_declared = false;
			for (const auto& f : v.a_fields) {
				if (!a_declared && f.init.find("(a)") != std::string::npos) return true;
				a_declared = a_declared || f.name == "a";
				h_declared = h_declared || f.name == "h";
			}
			return !a_declared || (!v.a_hook.empty() && !h_declared && held.types.count("h") == 0);
		}

		// a kind change of yrE (enum to enum_flags or back) is refused while code on the stack at the edit applies | & ^ ~ to its values
		static outcome predict(const module_text& v, const state& held, bool running_bitwise) {
			if (check_rejects(v, held)) return outcome::rejected;
			if (running_bitwise && !v.enum_decl.empty() && flags_kind(v.enum_decl) != flags_kind(held.enum_decl)) return outcome::retype_rejected;
			for (const auto& f : v.a_fields) { if (f.name == "t") return outcome::class_rejected; }
			return outcome::accepted;
		}

		static std::string printed_init(const std::string& init) {
			if (init.size() >= 2 && init.front() == '"') return init.substr(1, init.size() - 2);
			return init;
		}

		static std::string int_text(const std::string& value) {
			try { return std::to_string(static_cast<long long>(std::stod(value))); } catch (...) { return {}; }
		}

		// a retyped field or global keeps its value converted as cast<NewType> would (a number truncates toward zero,
		// anything becomes its text); a value with no conversion takes the new initializer
		static std::string converted(const std::string& from, const std::string& value, const std::string& to, const std::string& init) {
			if (to == "var" || to == "string") return value;
			if (from == "string") return printed_init(init);
			if (from == "int" && to == "float") return value + ".0";
			if ((from == "float" || from == "var") && to == "int") {
				const std::string t = int_text(value);
				return t.empty() ? printed_init(init) : t;
			}
			if (from == "array<int>" && to == "array<float>") {
				std::string result = "[";
				size_t at = 1;
				while (at < value.size() - 1) {
					size_t end = value.find(", ", at);
					if (end == std::string::npos) end = value.size() - 1;
					result += (result.size() > 1 ? ", " : "") + value.substr(at, end - at) + ".0";
					at = end + 2;
				}
				return result + "]";
			}
			return "?";
		}

		// the module's globals, its first statements: what a version applies, and what one refused where a later declaration runs keeps
		static state apply_globals(const state& s, const module_text& v, route r) {
			state result = s;
			if (r == route::exec) { result.const_known = false; }   // another unit's declaration of a module's const: left open
			const std::string& g = v.globals[0];
			const bool initialized = g.find(" = ") != std::string::npos;
			const double initial = g.rfind("int yrg0 = ", 0) == 0 ? std::stod(g.substr(11)) : initialized ? 2.5 : 0;
			if (r == route::exec) {
				// another unit's declaration is a new cell that shadows the module's, initialized like a C++ declaration (guide/10)
				result.yrg0 = initial;
				result.yrg0_known = true;
				result.shadowed = true;
			} else if (s.shadowed) {
				result.yrg0_known = false;   // the module re-runs its own cell under another unit's
			} else if (initialized) {
				result.yrg0 = initial;
			}
			result.yrk = v.globals[5].find("= 8") != std::string::npos ? "8" : "3";
			result.yrk_const = const_of(v);
			return result;
		}

		static state apply(const state& s, const module_text& v, route r) {
			state result = apply_globals(s, v, r);
			result.yrf = v.yrf;
			result.yrsmall = v.yrsmall;
			result.coro = v.coro;
			if (!v.enum_decl.empty()) result.enum_decl = v.enum_decl;
			result.pure = v.pure;
			bool layout = v.a_fields.size() != s.fields.size();
			std::vector<std::pair<std::string, std::string>> fields;
			std::map<std::string, std::string> types;
			for (const auto& f : v.a_fields) {
				const auto old = std::find_if(s.fields.begin(), s.fields.end(), [&](const auto& o) { return o.first == f.name; });
				std::string value;
				if (old == s.fields.end()) {
					layout = true;
					if (f.name == "n2") value = "8";
					else if (f.name == "more") value = "[7]";
					else value = printed_init(f.init);
				} else if (s.types.at(f.name) == f.type) {
					value = old->second;
				} else {
					layout = true;
					value = old->second == "?" ? "?" : converted(s.types.at(f.name), old->second, f.type, f.init);
				}
				fields.emplace_back(f.name, value);
				types[f.name] = f.type;
			}
			if (layout && !v.a_hook.empty()) {
				for (auto& f : fields) { if (f.first == "h") f.second = "107"; }
			}
			result.fields = fields;
			result.types = types;
			return result;
		}

		static constexpr const char* k_program_enum = "enum yrE { ea, eb, ec }";

		// a plain enum numbers its members from 0 in declaration order and | on two of them gives an int; an enum_flags gives each member
		// one bit in declaration order and | gives the type, which prints the names it holds (reference: Flags enums, enum arithmetic ruling);
		// yrenum() was compiled before the reloads
		static std::string enum_checks(const std::string& decl) {
			const bool flags = decl.rfind("enum_flags ", 0) == 0;
			const size_t open = decl.find('{'), close = decl.find('}');
			std::vector<std::string> members;
			for (size_t at = open + 2; at < close - 1;) {
				const size_t end = std::min(decl.find(',', at), close - 1);
				members.push_back(decl.substr(at, end - at));
				at = end + 2;
			}
			const auto place = [&](const std::string& name) { return static_cast<int>(std::find(members.begin(), members.end(), name) - members.begin()); };
			const int ea = place("ea"), ec = place("ec");
			const std::string value = std::to_string(flags ? 1 << ec : ec);
			std::string either;
			if (!flags) {
				either = std::to_string(ea | ec);
			} else {
				for (const auto& m : members) { if (m == "ea" || m == "ec") either += (either.empty() ? "" : "|") + m; }
			}
			return "\tif (yrenum() != \"" + value + "|" + either + "\") { yrbad(\"enum value\", \"yrE.ec's place and yrE.ea | yrE.ec\", yrenum()); }\n";
		}

		static std::string checks_for(const state& s, bool const_writes) {
			std::string out;
			if (s.yrf == "int yrf(int x) { return x + 1; }") out += "\tif (yrf(1) != 2) { yrbad(\"function body\", \"yrf runs its body\", yrf(1)); }\n";
			if (s.yrf == "int yrf(int x) { return x * 10 + 1; }") out += "\tif (yrf(1) != 11) { yrbad(\"function body\", \"yrf runs its new body\", yrf(1)); }\n";
			if (s.yrsmall == "int yrsmall(int x) { return x * 3; }") out += "\tif (yrsmall(1) != 3) { yrbad(\"function body\", \"yrsmall runs its new body\", yrsmall(1)); }\n";
			out += std::string("\tif (yrco(2).next() != ") + (s.coro.find("500 + n") != std::string::npos ? "502" : "0") + ") { yrbad(\"coroutine body\", \"a new coroutine runs the body in force\", yrco(2).next()); }\n";
			out += enum_checks(s.enum_decl);
			// a pure yrQ::yrw: yrR's statement super:: call runs no body, and the program's yrS (a warn region) takes the result's default
			out += std::string("\tif (yrr.yrw() != ") + (s.pure == 3 ? "10" : "11") + ") { yrbad(\"pure method\", \"yrR.yrw()\", yrr.yrw()); }\n";
			out += std::string("\tif (yrsx.yrw() != ") + (s.pure == 3 ? "20" : "21") + ") { yrbad(\"pure method\", \"yrS.yrw() through super::\", yrsx.yrw()); }\n";
			if (s.yrg0_known) {
				char g0[64];
				std::snprintf(g0, sizeof(g0), "%.17g", s.yrg0);
				out += std::string("\tif (cast<float>(yrg0) != ") + g0 + ") { yrbad(\"global value\", \"yrg0 holds what its declarations give it\", yrg0); }\n";
			}
			if (s.const_known && !const_writes) out += "\tif (yrk != " + s.yrk + ") { yrbad(\"const value\", \"the const holds its initializer\", yrk); }\n";
			std::string names;
			for (const auto& f : s.fields) names += f.first + ",";
			out += "\tif (yrnames(yra) != \"" + names + "\") { yrbad(\"field names\", \"yra's fields\", yrnames(yra)); }\n";
			for (const auto& f : s.fields) {
				if (f.second == "?") continue;
				out += "\tif (`${yra." + f.first + "}` != \"" + f.second + "\") { yrbad(\"field value\", \"yra." + f.first + "\", yra." + f.first + "); }\n";
			}
			return out;
		}

		static state initial_state(const module_text& first, int g0) {
			state s;
			s.fields = { {"a", "7"}, {"b", "2.0"}, {"c", "[1, 2]"}, {"d", "x"} };
			s.types = { {"a", "int"}, {"b", "float"}, {"c", "array<int>"}, {"d", "string"} };
			s.yrf = first.yrf;
			s.yrsmall = first.yrsmall;
			s.coro = first.coro;
			s.enum_decl = first.enum_decl.empty() ? k_program_enum : first.enum_decl;
			s.yrg0 = g0;
			s.yrk = "3";
			return s;
		}

		// the run's checks: for the last reload it reached, each reload's verdict and the state the versions it reached leave
		static std::string self_checks(const std::vector<module_text>& versions, const std::vector<route>& routes, int g0, bool const_writes,
		                               bool running_bitwise) {
			state s = initial_state(versions[0], g0);
			std::vector<std::string> branches = { checks_for(s, const_writes) };
			bool unknown = false;
			std::string verdicts;
			for (size_t k = 1; k < versions.size(); ++k) {
				const outcome o = predict(versions[k], s, running_bitwise);
				const std::string var = "yrs" + std::to_string(k);
				// after a class's refused reload the enum in force is open, and with it a kind change's verdict
				const bool kind_open = unknown && !versions[k].enum_decl.empty() && flags_kind(versions[k].enum_decl) != flags_kind(s.enum_decl);
				if (!kind_open) {
					verdicts += "if (" + var + " >= 0 && " + var + " != " + (o == outcome::accepted ? "1" : "0") + ") { yrbad(\"reload verdict\", \"reload " +
					            std::to_string(k) + (o == outcome::accepted ? " is accepted" : " is refused") + "\", " + var + "); }\n";
				}
				if (o == outcome::class_rejected) unknown = true;   // what the module's other declarations do then is the page's open order
				if (o == outcome::accepted) s = apply(s, versions[k], routes[k - 1]);
				if (o == outcome::retype_rejected) s = apply_globals(s, versions[k], routes[k - 1]);
				branches.push_back(unknown ? std::string() : checks_for(s, const_writes));
			}
			std::string out = verdicts;
			if (versions.size() == 3) out += "if (yrs2 >= 0) {\n" + branches[2] + "} else if (yrs1 >= 0) {\n" + branches[1] + "} else {\n" + branches[0] + "}\n";
			else out += "if (yrs1 >= 0) {\n" + branches[1] + "} else {\n" + branches[0] + "}\n";
			return out;
		}

		// the module as text, its version padding it past every earlier one
		static std::string render(const module_text& m, int version) {
			std::string out;
			for (const auto& g : m.globals) { out += g + "\n"; }
			out += m.enum_decl + "\n" + m.coro + "\n" + m.file_hook + m.extra;
			if (m.broken) { out += "int yrbroken(int x) { return x + ; }\n"; }
			out += "class yrA {";
			for (const auto& f : m.a_fields) { out += " " + f.type + " " + f.name + (f.init.empty() ? "" : " = " + f.init) + ";"; }
			for (const auto& meth : m.a_methods) { out += " " + meth; }
			if (!m.a_hook.empty()) { out += " " + m.a_hook; }
			if (m.pure == 1) { out += " int yrz() = 0;"; }
			out += " }\nclass yrC { int a = 9; int get() { return a + 100; } }\n";
			out += std::string("class yrQ { int yrw()") + (m.pure >= 2 && m.pure <= 4 ? " = 0;" : " { return 1; }") + " }\nclass yrM : yrQ { int m = 0; }\n";
			out += m.pure == 3 ? "class yrR : yrM { int yrw() override { super::yrw(); return 10; } }\n"
			       : m.pure == 4 ? "class yrR : yrM { int other() { return 2; } }\n"
			       : "class yrR : yrM { int yrw() override { return super::yrw() + 10; } }\n";
			out += "class yrB : " + m.b_base + " { int e = 3; int more() { return e + cast<int>(a); } }\n";
			out += m.yrf + "\n" + m.yrsmall + "\n// v" + std::to_string(version) + " " + std::string(static_cast<size_t>(512 * version), '.') + "\n";
			return out;
		}

		// the reload statement records its verdict (1 taken, 0 refused) and whether the module's const is still const: the version's, unless
		// the check rejected it (a refusal where a later declaration runs keeps the globals the module declares first)
		static std::string reload_text(const std::string& text, route r, int index, bool const_after, bool check_rejected) {
			const std::string raw = "R\"zr(" + text + ")zr\"";
			const std::string verdict = "yrs" + std::to_string(index);
			const std::string constness = std::string(" yrkc = ") + (const_after ? "true" : "false") + ";";
			const std::string taken = verdict + " = 1;" + constness;
			const std::string refused = verdict + " = 0;" + (check_rejected ? "" : constness);
			if (r == route::import) {
				return "try { file::write(yr_dir + \"yrm.jai\", " + raw + "); import(yr_dir + \"yrm.jai\"); " + taken + " } catch (e) { yrlog += `!${e}`; " + refused + " }";
			}
			const std::string call = r == route::exec ? "zr_exec(" + raw + ")" : "zr_run_file(yr_dir + \"yrm.jai\")";
			const std::string write = r == route::run_file ? "file::write(yr_dir + \"yrm.jai\", " + raw + "); " : "";
			return "{ " + write + "string yre = " + call + "; yrlog += yre; if (yre == \"\") { " + taken + " } else { " + refused + " } }";
		}

		// a field the class already has stays as it is: a second declaration would refuse the reload for a reason the plan does not draw
		static void add_field(module_text& m, field f) {
			for (const auto& o : m.a_fields) { if (o.name == f.name) return; }
			m.a_fields.push_back(std::move(f));
		}

		void edit(module_text& m) {
			switch (rng_.below(20)) {
				case 0: m.yrf = "int yrf(int x) { return x * 10 + 1; }"; m.yrsmall = "int yrsmall(int x) { return x * 3; }"; break;
				case 1: m.yrf = "int yrf(int x, int y) { return x + y; }"; break;   // a caller in warn mode no longer fits: it raises at the call
				case 2: {
					static constexpr const char* const added[][3] = { {"int", "n2", "cast<int>(a) + 1"}, {"string", "tag", "\"t\""}, {"array<int>", "more", "[cast<int>(a)]"} };
					const auto& f = added[rng_.below(3)];
					add_field(m, {f[0], f[1], f[2]});
					break;
				}
				case 3: if (m.a_fields.size() > 1) { m.a_fields.erase(m.a_fields.begin() + 1 + rng_.below(static_cast<uint32_t>(m.a_fields.size() - 1))); } break;
				case 4: if (m.a_fields.size() > 1) { std::rotate(m.a_fields.begin(), m.a_fields.begin() + 1, m.a_fields.end()); } break;
				case 5: {
					static constexpr const char* const retypes[][3] = { {"float", "a", "1.5"}, {"int", "b", "2"}, {"array<float>", "c", "[1.5]"}, {"string", "c", "\"c\""},
					                                                    {"int", "d", "4"}, {"var", "b", "\"v\""} };
					const auto& to = retypes[rng_.below(6)];
					for (auto& f : m.a_fields) { if (f.name == to[1]) { f.type = to[0]; f.init = to[2]; } }
					break;
				}
				case 6: m.a_methods[0] = "int get() { return cast<int>(a) * 2; }"; break;
				case 7: m.a_methods[1] = "int calc(int k, int j) { return cast<int>(a) * k + j; }"; break;   // a caller in warn mode raises at the call
				case 8: m.b_base = m.b_base == "yrA" ? "yrC" : "yrA"; break;
				case 9:
					add_field(m, {"int", "h", "1"});
					m.a_hook = "void hot_reload_migrate() { h = cast<int>(a) + 100; }";
					break;
				case 10:   // an added field's initializer throws for the instance holding 7: the class's reload is refused
					m.extra = "int yrboom(int v) { if (v == 7) { throw \"boom7\"; } return v; }\n";
					add_field(m, {"int", "t", "yrboom(cast<int>(a))"});
					break;
				case 12: m.enum_decl = "enum yrE { ea, eb, ec, ed }"; break;
				case 13: m.enum_decl = "enum yrE { ea, ec }"; break;
				case 14: m.enum_decl = "enum yrE { ec, eb, ea }"; break;
				case 15: m.enum_decl = "enum_flags yrE { ea, eb, ec }"; break;
				case 16: m.enum_decl = "class yrE { int v = 0; }"; break;   // an enum cannot become a class: refused
				case 17: m.coro = "coroutine int yrco(int n) { yield 500 + n; return 77; }"; break;
				case 18:
					m.file_hook = "int yrhooks;\nvoid hot_reload_migrate(map<string, var> previous) { yrhooks += 1; yrlog += `h${previous.size()};`; }\n";
					break;
				case 19: m.broken = true; break;
				default: {
					static constexpr const char* const globals[][2] = { {"0", "float yrg0 = 2.5;"}, {"0", "float yrg0;"}, {"2", "array<float> yrg2 = [0.5, 1.5];"},
					                                                    {"2", "string yrg2 = \"zz\";"}, {"4", "float yrg4;"}, {"3", "int yrg3 = 3;"},
					                                                    {"5", "int yrk = 3;"}, {"5", "const int yrk = 8;"} };   // a const turned plain, a new value
					const auto& g = globals[rng_.below(8)];
					m.globals[static_cast<size_t>(g[0][0] - '0')] = g[1];
					break;
				}
			}
		}

		fuzz_rng rng_;
		bool program_enum_;   // the program declares yrE and the module first declares it in an edit (a quarter of the seeds)
		bool driver_bitwise_;   // the running driver applies | to yrE's values, so a kind change waits (two thirds); yrenum() is never on the stack
		bool namespace_plan_;   // half the seeds: yrN's view across a later unit's member and its own file loaded again
		int pure_mode_;         // the first edit's pure-method shape (module_text::pure), one seed in six each
		bool referent_plan_;    // a third of the seeds: methods called through references to array elements (fuzz_referent_shapes.hpp)
		bool value_return_plan_;   // a third of the seeds: value-class results read, declared and passed on (fuzz_value_return_shapes.hpp)
		uint64_t seed_;
	};

} // namespace jai::fuzz
