#pragma once

// Refusal band: a call with an argument that is now and then of another kind than its parameter, from a method that goes on with its own fields
// behind the call. A caller that took a copy of the callee in asks for the receiver, then for each argument; where one is refused after others have
// passed, nothing the copy had taken may stay with the caller, least of all the receiver as `this`. The callee is a method of another object or
// of the caller's own, a static, a function, an operator or a constructor, with 1 to 3 parameters (an object, a handle, an int, a string, an
// array, a float, by value, T& or const T&) of which at least one is given an element of an array<var>. Receiver and caller hold fields of
// other kinds in an order of their own, so a field read off the wrong object is of another kind or value. A refusal is caught at the call,
// around the loop or by the caller's caller. Its own RNG stream and name prefix `yw`; the last segment of a program, so every seed's other segments
// are the ones it had. The result is a string that names every field of both objects.

#include "fuzz_harness.hpp"

#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace jai::fuzz {

	class refusal_band {
	public:
		explicit refusal_band(uint64_t seed) : rng_(mix64(seed + 0x7C15A3D94E2B8F61ULL)) {}

		bool roll() { return rng_.chance(25); }

		std::string emit() {
			const way called = pick({way::method, way::method, way::method, way::function, way::op, way::constructor, way::own, way::fixed});
			const std::string op = called == way::op ? pick({"+=", "+", "[]", "<"}) : "";
			const int64_t count = called == way::op ? 1 : rng_.range(1, 3);

			std::vector<parameter> parameters;
			for (int64_t i = 0; i < count; ++i) {
				const kind& k = kinds()[pick({0, 0, 0, 1, 2, 3, 4, 5})];
				const std::string form = pick(k.forms);
				parameters.push_back({&k, form, rng_.chance(45)});
			}
			parameters[rng_.below(static_cast<uint32_t>(count))].changes = true;

			std::string signature, body;
			for (int64_t i = 0; i < count; ++i) {
				const parameter& p = parameters[i];
				const std::string name = "k" + std::to_string(i);
				signature += (i ? ", " : "") + replaced(p.form, "@", name);
				if (rng_.chance(15)) { continue; }
				if (p.form.rfind("const", 0) != 0 && rng_.chance(40)) { body += replaced(pick(p.of->writes), "@", name) + " "; }
				body += replaced(pick(p.of->uses), "@", name) + " ";
			}
			const bool gives = op.empty() ? called != way::constructor && rng_.chance(40) : op != "+=";
			if (gives) { body += op == "<" ? "return on; " : "return $n; "; }
			const std::string field = called == way::function || called == way::fixed ? "ywg_" : "";   // a function's and a static's are the program's
			const std::string callee = std::string(!gives ? "void " : op == "<" ? "bool " : "int ") + (op.empty() ? "set" : "operator" + op) + "(" + signature + ") { " + replaced(body, "$", field) + "}\n";

			// the arrays whose elements change their kind, and the call's arguments
			std::string arrays, fills, reads, arguments;
			const uint32_t read = rng_.below(5), every = pick({5u, 7u, 8u, 11u, 13u}), at = rng_.below(every);
			const std::string from = pick({"0", "0", "12", "20"});
			for (int64_t i = 0; i < count; ++i) {
				const parameter& p = parameters[i];
				const std::string n = std::to_string(i);
				arguments += i ? ", " : "";
				if (!p.changes) {
					arguments += p.form.rfind("const", 0) != 0 && p.form.find('&') != std::string::npos ? std::string(p.of->place) : pick(p.of->held);
					continue;
				}
				arrays += " array<var> vs" + n + ";";
				const std::string pass = std::to_string((at + i * rng_.below(3)) % every), other = pick(k_others), right = pick(p.of->values);
				fills += " if (ywi >= " + from + " && ywi % " + std::to_string(every) + " == " + pass + ") { vs" + n + ".push(" + other + "); } else { vs" + n + ".push(" + right + "); }";
				if (read == 0) { arguments += "vs" + n + "[ywi]"; continue; }
				reads += std::string(read < 3 ? "var& v" : read == 3 ? "var v" : "auto& v") + n + " = vs" + n + "[ywi]; ";
				arguments += "v" + n;
			}

			const std::string to = pick({"yws", "yws", "part", "far", "ywl", "parts[ywi % 2]"});
			std::string call;
			switch (called) {
			case way::method: call = to + ".set(" + arguments + ")"; break;
			case way::own: call = pick({"", "this."}) + "set(" + arguments + ")"; break;
			case way::fixed: call = "ywS::set(" + arguments + ")"; break;
			case way::function: call = "ywset(" + arguments + ")"; break;
			case way::constructor: call = "ywS(" + arguments + ")"; break;
			case way::op: call = op == "[]" ? to + "[" + arguments + "]" : op == "+=" ? to + " += " + arguments : "(" + to + " " + op + " " + arguments + ")"; break;
			}
			std::string statement = call + ";";
			if (called == way::constructor) {
				statement = pick({"ywS made = @; ywz += made.n;", "part = @;", "far = make_shared<ywS>(#);"});
			} else if (op == "<") {
				statement = pick({"if @ { ywz += 1; }", "bool less = @; ywz += less ? 1 : 2;"});
			} else if (gives) {
				statement = pick({"ywz += @;", "ywz += @ + n;", "n = @ % 1000;", op == "+" ? "ywz += @;" : "@;"});
			}
			statement = replaced(replaced(statement, "@", call), "#", arguments);

			std::string behind;
			for (int64_t left = rng_.range(1, 4); left > 0; --left) { behind += pick(k_behind) + " "; }
			const std::string caught = pick({"call", "call", "call", "loop", "caller"}), noted = pick({"ywz += 1;", "ywz += 1;", "ywg_told += `!${e}`;"});
			std::string pass = (caught == "call" ? "try { " + statement + " } catch (e) { " + noted + " } " : statement + " ") + behind;
			const std::string locals = "ywC good(1.0); string text = \"g\"; array<int> nums = [6, 7]; shared_ptr<ywC> kept = make_shared<ywC>(5.0); array<ywC> goods = [ywC(1.0), ywC(2.0)]; ywS ywl; ";
			std::string step;
			if (called != way::own && rng_.chance(30)) {   // the call one function further down, in a method small enough to be copied itself
				step = "\tint step(ywS& yws, int ywi) { int ywz = 0; int num = ywi; " + locals + reads + pass + "return ywz; }\n";
				pass = "ywz += step(yws, ywi); ";
				reads.clear();
			}
			std::string loop = "for (int ywi = 0; ywi < " + pick({"24", "40", "40", "64"}) + "; ++ywi) { " + reads + pass + "ywz %= 100003; }";
			if (caught == "loop") { loop = "try { " + loop + " } catch (e) { " + noted + " } " + behind; }

			std::vector<std::string> own(std::begin(k_own), std::end(k_own));
			if (called == way::own) { own.insert(own.end(), {"float light = 0.0;", "ywC c = ywC(0.0);", "string s = \"strip\";", "shared_ptr<ywC> h = null;"}); }
			std::string out = std::string(k_classes) + (called == way::function ? replaced(callee, " set(", " ywset(") : "");
			out += "class ywS {\n\t" + shuffled({std::begin(k_theirs), std::end(k_theirs)}) + "\n";
			if (called == way::method || called == way::op) { out += "\t" + callee; }
			if (called == way::fixed) { out += "\tstatic " + callee; }
			if (called == way::constructor) { out += "\tywS(" + signature + ") { " + replaced(body, "$", "") + "}\n\tywS() { }\n"; }
			out += "}\nclass ywH {\n\t" + shuffled(std::move(own)) + " ywS part; shared_ptr<ywS> far = make_shared<ywS>(); array<ywS> parts = [ywS(), ywS()];" + arrays + "\n";
			out += "\tywH() { for (int ywi = 0; ywi < 64; ++ywi) {" + fills + " } }\n" + (called == way::own ? "\t" + callee : "") + step;
			out += "\tstring go(ywS& yws) {\n\t\tint ywz = 0; int num = 3; " + locals + "\n\t\t" + loop + "\n\t\treturn `${ywz} ${num} ${text} ${nums} ${good.r} ${good.g}`;\n\t}\n";
			return out + k_told;
		}

	private:
		enum class way { method, function, op, constructor, own, fixed };
		struct kind {
			std::vector<std::string> forms, uses, writes, values, held;   // the parameter, what a body does with it, a value of the kind made at a pass, what the caller has of it
			const char* place;                                            // the caller's variable a T& may write
		};
		struct parameter { const kind* of; std::string form; bool changes; };   // changes: given an element of an array<var>

		// $ stands before a field of the receiver
		static const std::vector<kind>& kinds() {
			static const std::vector<kind> all = {
				{{"ywC @", "ywC& @", "const ywC& @"}, {"$c = @;", "$light = @.r;", "$n += int(@.r);", "$any = @.g;"}, {"@.g = 1.0;", "@.r += 1.0;"},
				 {"ywC(ywi * 1.0)", "ywC(ywi * 1.0)", "ywD(ywi * 1.0)", "make_shared<ywC>(ywi * 1.0)"}, {"good", "mine", "goods[ywi % 2]"}, "good"},
				{{"shared_ptr<ywC> @", "shared_ptr<ywC>& @", "const shared_ptr<ywC>& @"}, {"$h = @;", "$light = @.r;", "$n += int(@.r);"}, {"@.g += 1.0;"},
				 {"make_shared<ywC>(ywi * 1.0)", "make_shared<ywD>(ywi * 1.0)"}, {"kept", "held"}, "kept"},
				{{"int @", "int& @", "const int& @"}, {"$n += @;", "$n = @;", "$light = @ * 0.5;"}, {"@ += 1;"}, {"ywi"}, {"ywi", "n", "num"}, "num"},
				{{"string @", "string& @", "const string& @"}, {"$s = @;", "$n += @.size();"}, {"@ += \"+\";"}, {"`s${ywi}`", "\"t\""}, {"name", "text"}, "text"},
				{{"array<int> @", "array<int>& @", "const array<int>& @"}, {"$n += @[1];", "$xs = @;"}, {"@[0] += 1;"}, {"[ywi, 1]", "[2, ywi, 3]"}, {"xs", "nums"}, "nums"},
				{{"float @", "const float& @"}, {"$light = @;", "$light += @;"}, {"@ += 1.0;"}, {"ywi * 0.5", "1.5"}, {"a", "2.5"}, "a"}};
			return all;
		}

		static constexpr const char* const k_others[] = {"ywi", "\"w\"", "null", "ywi * 0.5", "ywO()", "[ywi, 2]", "ywi % 2 == 0", "make_shared<ywO>()", "ywC(1.0)", "{\"a\": ywi}"};
		static constexpr const char* const k_theirs[] = {"float light = 0.0;", "ywC c = ywC(0.0);", "string s = \"strip\";", "int n = 77;", "shared_ptr<ywC> h = null;", "array<int> xs = [4, 5];", "var any = 9;", "bool on = false;"};
		static constexpr const char* const k_own[] = {"float a = 1.0;", "float b = 2.0;", "string name = \"city\";", "int n = 5;", "bool on = true;", "array<int> xs = [1, 2];", "ywC mine = ywC(3.0);",
			"shared_ptr<ywC> held = make_shared<ywC>(4.0);", "var any = 3;", "map<string, int> ms = {\"a\": 1};"};
		static constexpr const char* const k_behind[] = {"n += 1;", "ywz += n;", "a = a * 0.5 + 1.0;", "b += a;", "on = !on;", "if (on) { ywz += 1; }", "xs[0] += 1;", "ywz += xs[1];", "mine.r += 1.0;", "ywz += int(mine.r);",
			"if (name == \"city\") { ywz += 2; }", "name = \"town\";", "any = n;", "ms[\"a\"] += 1;", "held.r += 1.0;", "this.n += 2;", "ywz += this.xs[0];", "ywz += int(b);"};
		static constexpr const char* k_classes =
			"class ywC { float r = 0.0; float g = 0.0; ywC(float v) { r = v; } }\nclass ywD : ywC { int more = 1; ywD(float v) : ywC(v) { more = 2; } }\nclass ywO { int q = 1; }\n"
			"float ywg_light = 0.0; int ywg_n = 0; string ywg_s = \"\"; ywC ywg_c = ywC(0.0); shared_ptr<ywC> ywg_h = null; array<int> ywg_xs = [1]; var ywg_any = 0; string ywg_told = \"\";\n";
		static constexpr const char* k_told =
			"\tstring all() { return `${a} ${b} ${name} ${n} ${on} ${xs} ${mine.r} ${held.r} ${any} ${ms}`; }\n}\n"
			"string ywsee(ywS& s) { return `${s.light} ${s.c.r} ${s.s} ${s.n} ${s.h == null} ${s.xs} ${s.any} ${s.on}`; }\n"
			"string ywrun() {\n\tywH ywh; ywS yws; string out = \"\";\n"
			"\tfor (int ywt = 0; ywt < 3; ++ywt) { try { out += ywh.go(yws); } catch (e) { out += `out ${e}`; } out += ` | ${ywh.all()} | ${ywsee(yws)} | ${ywsee(ywh.part)} ${ywsee(ywh.far)}\\n`; }\n"
			"\treturn out + `${ywg_light} ${ywg_n} ${ywg_s} ${ywg_c.r} ${ywg_h == null} ${ywg_xs} ${ywg_any} ${ywg_told}`;\n}\nywrun();\n";

		template <class T>
		T pick(std::initializer_list<T> of) { return *(of.begin() + rng_.below(static_cast<uint32_t>(of.size()))); }
		std::string pick(std::initializer_list<const char*> of) { return *(of.begin() + rng_.below(static_cast<uint32_t>(of.size()))); }
		std::string pick(const std::vector<std::string>& of) { return of[rng_.below(static_cast<uint32_t>(of.size()))]; }
		template <size_t N>
		std::string pick(const char* const (&of)[N]) { return of[rng_.below(static_cast<uint32_t>(N))]; }

		std::string shuffled(std::vector<std::string> fields) {
			std::string out;
			for (size_t left = fields.size(); left > 0; --left) {
				std::swap(fields[rng_.below(static_cast<uint32_t>(left))], fields[left - 1]);
				out += (out.empty() ? "" : " ") + fields[left - 1];
			}
			return out;
		}

		static std::string replaced(std::string text, const std::string& from, const std::string& to) {
			for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) { text.replace(at, from.size(), to); }
			return text;
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
