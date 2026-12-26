#pragma once

// Leaf band: a small function called from a loop of 3 to 200 passes in another function, so that a caller that took a copy of it in meets
// what the copy cannot do where it runs. Half the programs are the rare way: a function that returns early on most passes and on one in 2
// to 8 gives a local, a parameter, a field, an element or a program's name to a T& parameter, stores to one, throws, grows a container,
// calls an object, makes a lambda or holds a T& to an element, as a free function, a method or a static, one level or two deep. The others are one of: receivers
// whose class changes as the loop goes (a base, classes derived from it, one with a field of the method's name), T& results subscripted,
// walked, passed on and held, values whose copies and ends a log counts, coroutines that hold a reference or a handle across yields,
// loops over containers their names let go of, calls no caller takes in as arguments of a local lambda, a T& handed on through three
// functions of which one has 20 to 130 locals, vars that change their kind on their way through small functions, and small functions called
// by one as small. The answer names every variable the loop touched, so a lost write shows. Its own RNG stream and name prefix `zy`;
// behind every segment but the refusal band's, so every seed's other segments are the ones it had. The result is a string.
//
// The texts are a grammar: $[a$|b$] one of its alternatives; $T, $I a pass in 2 to 8 of zyk's or zyi's; $X which of three a pass meets;
// $L the loop that keeps a helper a call; $1 1 to 5; $f a new name, $g that name again; $i $q $p $o $h $a $s $m $u $e a name in scope (an
// int's, an int local's by its bare name, an object's or handle's, $x a float's, an object's, a handle's, an array's, a string's, a map's, a var's, an
// enum's), $r the last $q again.

#include "fuzz_harness.hpp"

#include <cstring>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace jai::fuzz {

	class leaf_band {
	public:
		explicit leaf_band(uint64_t seed) : rng_(mix64(seed + 0xB5297A4D3F84D5B5ULL)) {}

		bool roll() { return rng_.chance(40); }

		std::string emit() {
			loop_ = rng_.chance(75) ? "for (int zyj = 0; zyj < 1; ++zyj) " : "";
			if (rng_.chance(50)) { return rare_way(); }
			switch (rng_.below(10)) {
			case 0: return receivers();
			case 1: return places();
			case 2: return copies();
			case 3: return coroutines();
			case 4: return held();
			case 5: return kept_arguments();
			case 6: return hops();
			case 7: return vars();
			default: return two_deep();
			}
		}

	private:
		// ---- the grammar ----
		std::string number(int64_t lo, int64_t hi) { return std::to_string(rng_.range(lo, hi)); }

		std::string one_pass(const std::string& k) {
			const std::string every = number(2, 8);
			std::string out = k + " % " + every + " == " + number(0, std::stoi(every) - 1);
			if (rng_.chance(25)) { out = "(" + k + " > " + number(8, 40) + " && " + out + ")"; }
			return out;
		}

		const std::string& name_of(char kind) {
			static const std::string none;
			const std::vector<std::string>* pool = nullptr;
			switch (kind) {
			case 'i': pool = &ints_; break;
			case 'x': pool = &floats_; break;
			case 'q': pool = &plain_; break;
			case 'p': pool = rng_.chance(50) && !objects_.empty() ? &objects_ : &handles_; break;
			case 'o': pool = &objects_; break;
			case 'h': pool = &handles_; break;
			case 'a': pool = &arrays_; break;
			case 's': pool = &strings_; break;
			case 'm': pool = &maps_; break;
			case 'u': pool = &vars_; break;
			default: pool = &enums_; break;
			}
			if (pool->empty() && made_) {
				if (kind == 'p') { kind = 'o'; }
				const bool number = kind == 'i' || kind == 'x';
				made_->push_back({kind == 'o' ? 'p' : kind, "zyn" + std::to_string(++names_), number && rng_.chance(90)});
				add(made_->back().kind, made_->back().name);
				return made_->back().name;
			}
			if (pool->empty()) { missing_ = true; return none; }
			return rng_.pick(*pool);
		}

		std::string filled(const char* text) { return filled(text, text + std::strlen(text)); }
		std::string filled(const char* p, const char* end) {
			std::string out;
			for (; p < end; ++p) {
				if (*p != '$' || p[1] == '{') { out += *p; continue; }
				switch (*++p) {
				case '[': {
					std::vector<std::pair<const char*, const char*>> ways{{p + 1, nullptr}};
					int depth = 1;
					while (depth > 0) {
						++p;
						if (*p != '$') { continue; }
						++p;
						if (*p == '[') { ++depth; }
						else if (*p == ']') { --depth; }
						if ((*p == '|' && depth == 1) || depth == 0) {
							ways.back().second = p - 1;
							if (depth > 0) { ways.emplace_back(p + 1, nullptr); }
						}
					}
					const auto way = rng_.pick(ways);
					out += filled(way.first, way.second);
					break;
				}
				case 'T': out += one_pass("zyk"); break;
				case 'I': out += one_pass("zyi"); break;
				case 'X': {
					const std::string at = number(6, 40);
					switch (rng_.below(4)) {
					case 0: out += "(zyi < " + at + " ? 0 : zyi % 3)"; break;
					case 1: out += "(zyi % " + number(3, 8) + " == 1 ? 2 : 0)"; break;
					case 2: out += "zyi % 3"; break;
					default: out += "(zyi < " + at + " ? 0 : 2)"; break;
					}
					break;
				}
				case 'L': out += loop_; break;
				case '1': out += number(1, 5); break;
				case 'f': fresh_ = "zyn" + std::to_string(++names_); out += fresh_; break;
				case 'g': out += fresh_; break;
				case 'q': plain_drawn_ = name_of('q'); out += plain_drawn_; break;
				case 'r': out += plain_drawn_; break;
				default: out += name_of(*p); break;
				}
			}
			return out;
		}

		// a row whose names the scope has, filled
		template <size_t N>
		std::string row(const char* const (&rows)[N]) {
			for (;;) {
				missing_ = false;
				std::string out = filled(rows[rng_.below(static_cast<uint32_t>(N))]);
				if (!missing_) { return out; }
			}
		}
		// lo to hi rows, each a statement of its own scope
		template <size_t N>
		std::string statements(const char* const (&rows)[N], int64_t lo, int64_t hi, const char* before = "\t\t{ ", const char* after = " }\n") {
			std::string out;
			for (int64_t left = rng_.range(lo, hi); left > 0; --left) { out += before; out += row(rows); out += after; }
			return out;
		}

		// zyrun called three times: few passes, many, some; `last` is what else the answer names
		std::string runs(const std::string& last = "") {
			std::string out = "string zytry(int zyz) { try { return zyrun(zyz); } catch (zyx) { return `!${zyx}`; } }\nstring zyout = zytry(" + number(3, 20);
			out += filled(") + \"|\" + zytry($[16$|17$|24$|33$|64$|100$|200$]) + \"|\" + zytry(");
			out += number(16, 60);
			return out + ");\nzyout" + last + ";\n";
		}

		// ---- the rare way ----
		void clear_scope() {
			for (auto* pool : {&ints_, &floats_, &plain_, &objects_, &handles_, &arrays_, &strings_, &maps_, &vars_, &enums_}) { pool->clear(); }
		}
		void add(char kind, const std::string& name) {
			switch (kind) {
			case 'i': ints_.push_back(name); break;
			case 'x': floats_.push_back(name); break;
			case 'p': objects_.push_back(name); ints_.push_back(name + ".v"); ints_.push_back(name + ".xs[1]"); arrays_.push_back(name + ".xs"); break;
			case 'h': handles_.push_back(name); ints_.push_back(name + ".v"); ints_.push_back(name + ".xs[2]"); arrays_.push_back(name + ".xs"); break;
			case 'a': arrays_.push_back(name); ints_.push_back(name + "[0]"); ints_.push_back(name + "[1]"); break;
			case 's': strings_.push_back(name); break;
			case 'm': maps_.push_back(name); ints_.push_back(name + "[\"a\"]"); break;
			case 'u': vars_.push_back(name); break;
			default: enums_.push_back(name); break;
			}
		}
		void add_fields() { add('i', "f"); add('p', "own"); add('h', "hs"); add('a', "xs"); add('s', "str"); }
		void add_program_names() { add('i', "zyg"); add('p', "zygp"); add('h', "zygh"); add('a', "zyga"); add('s', "zygs"); }

		static const char* type_of(char kind) {
			switch (kind) {
			case 'i': return "int";
			case 'x': return "float";
			case 'p': return "zyP";
			case 'h': return "shared_ptr<zyP>";
			case 'a': return "array<int>";
			case 's': return "string";
			case 'm': return "map<string, int>";
			case 'u': return "var";
			default: return "zyE";
			}
		}
		// a value of the kind over k, an int
		std::string value_of(char kind, const std::string& k) {
			const char* text = nullptr;
			switch (kind) {
			case 'i': text = "$[@$|@ * 2 + 1$|5$]"; break;
			case 'x': text = "$[@ * 0.5$|1.5$]"; break;
			case 'p': text = "$[zyP(@)$|zyP(4)$]"; break;
			case 'h': text = "$[make_shared<zyP>(@)$|make_shared<zyD>(@)$|zygh$]"; break;
			case 'a': text = "$[[@, 1]$|[3, 2, 1]$|zyga$]"; break;
			case 's': text = "$[\"a\"$|`${@}`$]"; break;
			case 'm': text = "$[{\"a\": @}$|zygm$]"; break;
			case 'u': text = "$[@$|@ * 0.5$|\"u\"$|@ % 2 == 0$]"; break;
			default: text = "$[zyE::B$|@ % 2 == 0 ? zyE::A : zyE::C$]"; break;
			}
			return replaced(filled(text), "@", k);
		}
		// an int that tells what a variable holds
		static std::string told(char kind, const std::string& n) {
			switch (kind) {
			case 'i': return n;
			case 'x': return "int(" + n + ")";
			case 'p': return "(" + n + ".v + " + n + ".xs[1])";
			case 'h': return "(" + n + ".v * 2)";
			case 'a': return "(" + n + "[0] + " + n + "[1] + " + n + ".size())";
			case 's': return n + ".size()";
			case 'm': return "(" + n + "[\"a\"] + " + n + ".size())";
			case 'u': return "zyof(" + n + ")";
			default: return "int(" + n + ")";
			}
		}
		static std::string replaced(std::string text, const std::string& from, const std::string& to) {
			for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) { text.replace(at, from.size(), to); }
			return text;
		}

		struct variable { char kind; std::string name; bool own; };   // own: a local or a by-value parameter
		struct function { std::string name; std::string parameters; bool dynamic; bool method; };   // parameters: a kind each, upper case one taken by reference

		// what a small function does on its rare way
		std::string rare(bool dynamic) {
			static constexpr const char* const k_rare[] = {
				"zybump($i, $1);", "zybump($i, zyk);", "zybump($i, $i);", "zybump($q, $1);", "zybump($q, zyk);", "int $f = zyinc($i); $i += $g;", "zyboth($i, $i);", "zytoss($i, zyk);",
				"auto $f = [&$q](int zyd) { $r += zyd; }; $g($1);", "zyraise($p, $1);", "$p.add($[$1$|zyk$]);", "$p.up($i, $1);", "zynew($o, zyk);", "zyput($h, zyk);", "zygrow($a, zyk);",
				"$a.push(zyk);", "zyset($a, zyk);", "zytext($s);", "zyentry($m, zyk);", "zyany($u, zyk);", "zyturn($e);", "throw `r${zyk}`;", "$i = zytake($i);", "return zyinc($i);",
				"int& $f = $a[1]; $g += $1;", "auto& $f = $a[0]; zybump($g, zyk);", "auto& $f = $a[1]; if ($g > 2) { throw `h${$g}`; }", "int& $f = $a[0]; $i += $g;"};
			for (;;) {
				std::string out = row(k_rare);
				if (!dynamic || out.rfind("return", 0) != 0) { return out; }
			}
		}
		std::string cheap() {
			static constexpr const char* const k_cheap[] = {"$i += $1;", "++$i;", "$i = zyk;", "$u = zyk;", "$s += \"c\";", ""};
			return row(k_cheap);
		}

		// the arguments of a call of f over the names in scope; "" where the scope has none for a T& parameter
		std::string arguments(const function& f, const std::string& k) {
			std::string out = k;
			for (const char p : f.parameters) {
				const char kind = static_cast<char>(p | 0x20);
				missing_ = false;
				const std::string named = kind == 'p' ? name_of('o') : name_of(kind);
				const bool none = missing_;
				missing_ = false;
				if (p != kind && none) { return ""; }
				out += ", ";
				out += p == kind && (none || rng_.chance(30)) ? value_of(kind, k) : named;
			}
			return out;
		}

		std::string small_function(const std::string& name, bool method, bool is_static, std::vector<function>& functions) {
			static constexpr char k_kinds[] = "iiiphasmuue";
			clear_scope();
			std::vector<variable> held;
			std::string signature = "int zyk", body, parameters;
			const bool lean = rng_.chance(40);
			for (uint32_t left = lean ? 0 : rng_.below(3); left > 0; --left) {
				const char kind = k_kinds[rng_.below(11)];
				const bool by_reference = rng_.chance(65);
				held.push_back({kind, "zyn" + std::to_string(++names_), !by_reference});
				signature += std::string(", ") + type_of(kind) + (by_reference ? "& " : " ") + held.back().name;
				parameters += by_reference ? static_cast<char>(kind & ~0x20) : kind;
			}
			std::string locals;
			for (int64_t left = lean ? 1 : rng_.range(1, 2); left > 0; --left) { locals += lean && rng_.chance(50) ? 'i' : k_kinds[rng_.below(11)]; }
			if ((parameters + locals).find_first_of("iIpPhHaAmM") == std::string::npos) { locals += 'i'; }
			for (const char kind : locals) {
				held.push_back({kind, "zyn" + std::to_string(++names_), true});
				const bool as_auto = kind != 'u' && kind != 'e' && kind != 'h' && rng_.chance(40);
				body += std::string(as_auto ? "auto" : type_of(kind)) + " " + held.back().name + " = " + value_of(kind, "zyk") + "; ";
			}
			bool any_var = false;
			for (const variable& v : held) {
				add(v.kind, v.name);
				if (v.kind == 'i') { plain_.push_back(v.name); }
				any_var = any_var || v.kind == 'u';
			}
			if (rng_.chance(40)) { add_program_names(); }
			if (method) { add_fields(); }
			const bool dynamic = any_var && rng_.chance(60);

			// the result behind the statements `ran`: everything of its own they touched, or one or two of what it holds
			const auto result = [&](const std::string& ran) {
				std::string out;
				for (const variable& v : held) {
					const size_t at = ran.find(v.name);
					const bool named = at != std::string::npos && (ran + " ").find_first_of("0123456789", at + v.name.size()) != at + v.name.size();
					if (v.own && (named || ran.find(v.name + " ") != std::string::npos)) { out += (out.empty() ? "" : " + ") + told(v.kind, v.name); }
				}
				if (!out.empty() && (!dynamic || rng_.chance(50))) { return out; }
				if (dynamic) { for (const variable& v : held) { if (v.kind == 'u') { return out.empty() ? v.name : "`${" + v.name + "}:${" + out + "}`"; } } }
				const variable& one = rng_.pick(held);
				out = told(one.kind, one.name);
				if (method && rng_.chance(40)) { out += filled(" + $[f$|own.v$|xs[1]$|str.size()$]"); }
				return out;
			};

			const int64_t every = rng_.range(2, 8);
			const int64_t at = rng_.chance(50) ? static_cast<int64_t>(rng_.below(static_cast<uint32_t>(every))) : 0;
			std::string test = "zyk % " + std::to_string(every) + " == " + std::to_string(at);
			if (rng_.chance(15)) { test = "(zyk > " + number(10, 40) + " && " + test + ")"; }
			std::string way = rare(dynamic);
			if (way.rfind("return", 0) != 0 && way.rfind("throw", 0) != 0 && rng_.chance(50)) { way += " "; way += rare(dynamic); }
			if (!functions.empty() && rng_.chance(50)) {   // two levels deep
				const function& inner = rng_.pick(functions);
				const std::string given = !inner.method || method ? arguments(inner, "zyk") : "";
				if (!given.empty()) {
					const std::string call = std::string(inner.dynamic ? "var" : "int") + " zyn" + std::to_string(++names_) + " = " + inner.name + "(" + given + "); ";
					if (rng_.chance(60)) { way = call + way; } else { body += call; }
				}
			}
			const std::string light = rng_.chance(40) ? cheap() : "";
			const std::string after = rng_.chance(30) ? cheap() : "";
			const std::string last = result(way + " " + light + " " + after);
			switch (rng_.below(5)) {
			case 0:
			case 1: { const std::string early = result(body + light); body += "if (!(" + test + ")) { " + light + " return " + early + "; } " + way + " " + after + " return " + last + ";"; break; }
			case 2: body += "if (" + test + ") { " + way + " } " + light + " " + after + " return " + last + ";"; break;
			case 3: { const std::string there = result(way); body += "if (" + test + ") { " + way + " return " + there + "; } " + light + " " + after + " return " + last + ";"; break; }
			default: body += "switch (zyk % " + std::to_string(every) + ") { case " + std::to_string(at) + ": { " + way + " break; } case " + std::to_string((at + 1) % every) + ": { " + light + " break; } default: break; } " + after + " return " + last + ";"; break;
			}
			functions.push_back({is_static ? "zyQ::" + name : name, parameters, dynamic, method});
			return std::string(is_static ? "static " : "") + (dynamic ? "var " : "int ") + name + "(" + signature + ") { " + body + " }\n";
		}

		// the classes, the program's names and what small functions call
		std::string prelude() {
			return filled(
				"enum zyE { A, B, C }\n"
				"class zyP { int v = 3; var any = 1; array<int> xs = [1, 2, 3];\n\tzyP(int zya) { v = zya; }\n\tvoid add(int zyb) { $L{ v += zyb; } }\n\tvoid up(int& zyn, int zyb) { $L{ zyn += zyb; v += 1; } }\n"
				"\tfloat w = 0.5; string name = \"\"; zyP operator+(int zyb) { return zyP(v + zyb); } void operator+=(int zyb) { v += zyb; } int operator[](int zyb) { return xs[zyb % 3]; }\n"
				"\tbool operator==(const zyP& zyo) { return v == zyo.v; } bool operator<(const zyP& zyo) { return v < zyo.v; }\n}\n"
				"class zyD : zyP { int more = 1; zyD(int zya) : zyP(zya) { more = zya; } void add(int zyb) override { $L{ more += zyb; v += more % 3; } } }\n"
				"int zyg = 1; array<int> zyga = [4, 5, 6]; map<string, int> zygm = {\"a\": 1, \"b\": 2}; zyP zygp = zyP(7); shared_ptr<zyP> zygh = make_shared<zyP>(8); string zygs = \"\";\n"
				"array<float> zygr = [0.5, 1.5]; array<string> zygt = [\"a\", \"b\"]; namespace zyN { array<int> xs = [7, 8, 9]; }\n"
				"void zyeach(array<int>& zya, int zyb) { for (int& zye : zya) { zye += zyb; } }\nvoid zysum(array<int>& zya, int& zyn) { for (int zye : zya) { zyn += zye; } }\n"
				"void zyentries(map<string, int>& zym) { for (auto& [zyn, zyv] : zym) { zyv += 1; } }\n"
				"void zybump(int& zyn, int zyb) { $L{ zyn += zyb; } }\nint zyinc(int& zyn) { $L{ zyn += 1; } return zyn; }\nint zytake(int zyn) { $L{ zyn += 1; } return zyn; }\n"
				"void zyboth(int& zyn, int& zym) { $L{ zyn += 1; zym += 10; } }\nvoid zytoss(int& zyn, int zyk) { $L{ zyn += 1; if (zyk % 3 == 0) { throw `t${zyk}`; } } }\n"
				"void zyraise(zyP& zyp, int zyb) { $L{ zyp.v += zyb; } }\nvoid zynew(zyP& zyp, int zyb) { $L{ zyp = zyP(zyb); } }\n"
				"void zyput(shared_ptr<zyP>& zyh, int zyb) { $L{ if (zyb % 2 == 0) { zyh = make_shared<zyP>(zyb); } else { zyh = make_shared<zyD>(zyb); } } }\n"
				"void zygrow(array<int>& zyt, int zyb) { $L{ zyt.push(zyb); } }\nvoid zyset(array<int>& zyt, int zyb) { $L{ zyt = [zyb, zyb + 1, zyb + 2]; } }\n"
				"void zytext(string& zys) { $L{ zys += \"x\"; } }\nvoid zyentry(map<string, int>& zym, int zyk) { $L{ zym[`k${zyk % 7}`] = zyk; } }\n"
				"void zyany(var& zyu, int zyk) { $L{ if (zyk % 5 == 0) { zyu = `s${zyk}`; } else if (zyk % 3 == 0) { zyu = zyk * 0.5; } else { zyu = zyk; } } }\n"
				"int zyof(var zyu) { string zys = `${zyu}`; return zys.size(); }\nvoid zyturn(zyE& zye) { $L{ zye = zye == zyE::A ? zyE::B : zye == zyE::B ? zyE::C : zyE::A; } }\n");
		}

		std::string rare_way() {
			std::string out = prelude();
			std::vector<function> functions;
			std::string members;
			for (int64_t i = 0, count = rng_.range(1, 3); i < count; ++i) {
				const uint32_t host = rng_.below(4);   // 0 a method, 1 a static, else a free function
				const std::string text = small_function("zyf" + std::to_string(i), host == 0, host == 1, functions);
				(host < 2 ? members : out) += text;
			}
			if (const function inner = rng_.pick(functions); !inner.method && rng_.chance(50)) {   // a function that only calls another: a copy inside a copy
				std::string signature = "int zyk", given = "zyk";
				for (const char p : inner.parameters) {
					const std::string name = "zyn" + std::to_string(++names_);
					signature += std::string(", ") + type_of(static_cast<char>(p | 0x20)) + ((p & 0x20) ? " " : "& ") + name;
					given += ", " + name;
				}
				out += std::string(inner.dynamic ? "var" : "int") + " zyhop(" + signature + ") { return " + inner.name + "(" + given + "); }\n";
				functions.push_back({"zyhop", inner.parameters, inner.dynamic, false});
			}
			return called(out, members, functions);
		}

		// the class whose methods `members` are, and a loop that calls the functions; the answer names all they reach
		std::string called(std::string out, const std::string& members, const std::vector<function>& functions) {
			out += "class zyQ { int f = 0; zyP own = zyP(1); shared_ptr<zyP> hs = make_shared<zyP>(2); array<int> xs = [0, 0, 0]; string str = \"\";\n\tfloat r = 0.5; shared_ptr<zyP> link = null; array<float> rs = [0.5, 1.5]; map<string, int> ms = {\"a\": 1}; var any = 0; zyE e = zyE::A;\n" + members + "}\n";

			clear_scope();
			add('i', "zyr"); add('p', "zyo"); add('h', "zyh"); add('a', "zyt"); add('s', "zys"); add('m', "zym"); add('u', "zyu"); add('e', "zye"); add('x', "zyd");
			if (rng_.chance(30)) { add_program_names(); }
			const uint32_t caught = rng_.below(3);   // around each call, around the loop, or in the caller alone
			std::string calls;
			for (int64_t left = rng_.range(1, 3); left > 0; --left) {
				const function& f = rng_.pick(functions);
				const std::string k = filled("$[zyi$|zyi$|zyi + 1$|zyi * 2$]");
				const std::string call = (f.method ? "zyq." : "") + f.name + "(" + arguments(f, k) + ")";
				const std::string statement = replaced(filled(f.dynamic ? "$[zyw += `${@},`;$|var $f = @; zyw += `${$g},`;$]"
					: "$[zyc = (zyc * 3 + @) % 100003;$|zyc += @;$|int $f = @; zyc += $g;$|if (@ % 2 == 0) { ++zyc; }$|@;$]"), "@", call);
				calls += "\t\t" + (caught == 0 ? "try { " + statement + " } catch (zyx) { zyw += `!${zyx}`; }" : statement) + "\n";
				if (rng_.chance(20)) { calls += "\t\t" + replaced(cheap(), "zyk", "zyi") + "\n"; }
			}
			out += "string zyrun(int zyz) {\n\tint zyc = 0; string zyw = \"\"; int zyr = 0; zyP zyo = zyP(1); shared_ptr<zyP> zyh = make_shared<zyP>(2); array<int> zyt = [7, 8, 9]; string zys = \"s\"; map<string, int> zym = {\"a\": 1}; var zyu = 0; zyE zye = zyE::A; zyQ zyq = zyQ(); float zyd = 0.5;\n\t";
			if (caught == 1) { out += "try { "; }
			out += filled("$[for (int zyi = 0; zyi < zyz; ++zyi)$|int zyi = -1; while (++zyi < zyz)$] {\n") + calls + "\t}" + (caught == 1 ? " } catch (zyx) { zyw += `!${zyx}`; }\n" : "\n");
			out += "\treturn `${zyc} ${zyw} ${zyr} ${zyo.v}${zyo.xs} ${zyh.v}${zyh.xs} ${zyt} ${zys} ${zym} ${zyu} ${zye} ${zyq.f} ${zyq.own.v}${zyq.own.xs} ${zyq.hs.v}${zyq.hs.xs} ${zyq.xs} ${zyq.str}"
			       " ${zyd} ${zyo.w}${zyo.name} ${zyh.w}${zyh.name} ${zyq.r} ${zyq.rs} ${zyq.ms} ${zyq.any} ${zyq.e} ${zyq.link == null}`;\n}\n";
			return out + runs(" + ` ${zyg} ${zyga} ${zygm} ${zygr} ${zygp.v}${zygp.xs} ${zygh.v}${zygh.xs} ${zygs}`");
		}

		// ---- a small function whose caller is as small: a copy inside a copy ----
		// Its two statements are of any two of the groups below. A copy holds the first groups' rows where every pass runs them; a T& local, a call and
		// an operator it leaves to the function's own code, so those stand behind a test. No body with a loop is ever copied: the loops are in what it calls
		std::string two_deep() {
			static constexpr const char* const k_managed[] = {
				"this.hs = $h;", "if ($T) { $h = this.hs; }", "this.str = $s;", "if ($T) { $s += this.str; }", "this.xs = $a;", "this.any = $u;", "if ($T) { $u = this.any; }", "this.own = $o;", "hs = $h; $i += hs.v;", "this.any = $h;"};
			static constexpr const char* const k_fields[] = {
				"f = $i;", "own.v = zyk;", "hs.v = zyk;", "r = $x;", "hs.w += 0.5;", "this.f += zyk;", "if (link == null) { link = $h; } else { $i += link.v; }", "rs[zyk % 2] += $x;", "$x += rs[zyk % 2];"};
			static constexpr const char* const k_stores[] = {
				"$p.v = zyk;", "zyg = zyk;", "$p.w = 1.5;", "$p.v += $1;", "$p.any = zyk;", "$p.name = \"n\";", "if ($T) { $p.name += \"n\"; }"};
			static constexpr const char* const k_names[] = {
				"$i += zyga[zyk % 3];", "zyga[zyk % 3] += $1;", "zyga[zyk % 3] = $i;", "$i += zygm[\"a\"];", "zygm[\"b\"] += 1;", "$x += zygr[zyk % 2];", "zygr[zyk % 2] += 0.5;", "$i += zyN::xs[zyk % 3];", "if ($T) { $s += zygt[zyk % 2]; }",
				"$i += $a[zyk % 2];", "$a[zyk % 2] += $1;"};
			static constexpr const char* const k_tests[] = {
				"if ($h == null) { $i += 1; }", "if ($h != null) { $i += $h.v; }", "if ($u == null) { $u = zyk; }", "if ($s == $s) { $i += 1; }", "if ($h == $h) { ++$i; }", "if ($u == $u) { $i += 2; }", "if ($i < $i) { ++$i; }",
				"if ($e == zyE::A) { $i += 3; }", "if ($u != $i) { $i += 1; }"};
			static constexpr const char* const k_floats[] = {
				"$x = $x * 0.5 + $1;", "if ($x > $x) { $x = 0.5; }", "$x += $x * zyk;", "$i += int($x);", "if ($x < 2.0) { $x += 1.0; }", "$x = $x * $x - 1.0;", "$x += zyk / 2.0;"};
			static constexpr const char* const k_refs[] = {
				"int& $f = $i; $g += $1;", "auto& $f = $p.v; $g += zyk;", "auto& $f = $a[1]; $g += 1;", "zyP& $f = $o; $g.v += 1;", "string& $f = $s; $g += \"y\";", "float& $f = $x; $g += 0.5;", "var& $f = $u; if ($g != null) { $g = zyk; }",
				"auto& $f = $m; $g[\"a\"] += 1;"};
			static constexpr const char* const k_calls[] = {
				"zybump($i, $1);", "zyraise($o, zyk);", "zytext($s);", "zyany($u, zyk);", "$i = zytake($i);", "$p.add(zyk);", "$p.up($i, 1);", "zyturn($e);", "zyeach($a, zyk);", "zysum($a, $i);", "zyentries($m);"};
			static constexpr const char* const k_operators[] = {
				"$o += zyk;", "$o = $o + $1;", "$i += $o[zyk];", "if ($o == $o) { ++$i; }", "if ($o < $o) { ++$i; }"};
			struct group { const char* const* rows; size_t count; };
			static constexpr group k_groups[] = {{k_managed, std::size(k_managed)}, {k_fields, std::size(k_fields)}, {k_stores, std::size(k_stores)}, {k_names, std::size(k_names)}, {k_tests, std::size(k_tests)}, {k_floats, std::size(k_floats)},
				{k_refs, std::size(k_refs)}, {k_calls, std::size(k_calls)}, {k_operators, std::size(k_operators)}};
			constexpr uint32_t k_all = static_cast<uint32_t>(std::size(k_groups)), k_methods = 2, k_behind_a_test = k_all - 3;   // the first k_methods name fields

			const bool method = rng_.chance(70);
			clear_scope();
			if (method && rng_.chance(70)) { add_fields(); add('x', "r"); add('m', "ms"); add('u', "any"); add('e', "e"); }
			std::vector<variable> made;
			made_ = &made;
			std::string body;
			for (int left = 2; left > 0; --left) {
				const uint32_t at = method ? rng_.below(k_all) : k_methods + rng_.below(k_all - k_methods);
				const std::string text = filled(k_groups[at].rows[rng_.below(static_cast<uint32_t>(k_groups[at].count))]);
				body += at >= k_behind_a_test || rng_.chance(20) ? "if (" + one_pass("zyk") + ") { " + text + " } " : text + " ";
			}
			made_ = nullptr;
			std::string signature = "int zyk", given = "zyk", parameters, locals, result;
			for (const variable& v : made) {
				if (v.own) { result += (result.empty() ? "" : " + ") + told(v.kind, v.name); }
				if (v.own && rng_.chance(50)) { locals += std::string(type_of(v.kind)) + " " + v.name + " = " + value_of(v.kind, "zyk") + "; "; continue; }
				signature += std::string(", ") + type_of(v.kind) + (v.own ? " " : "& ") + v.name;
				given += ", " + v.name;
				parameters += v.own ? v.kind : static_cast<char>(v.kind & ~0x20);
			}
			const char* const middle = result.empty() ? "$[@;$|@; zyg += 1;$|if ($T) { @; }$] return zyk;" : "$[return @;$|return @ + zyk;$|int zym = @; return zym + zyk;$|if ($T) { return @; } return zyk;$]";
			const std::string call = (method ? filled("$[$|$|this.$]") : "") + "zylow(" + given + ")";
			const std::string both = (result.empty() ? "void" : "int") + (" zylow(" + signature) + ") { " + locals + body + (result.empty() ? "" : "return " + result + "; ") + "}\n" +
			                         "int zytop(" + signature + ") { " + replaced(filled(middle), "@", call) + " }\n";
			return called(prelude() + (method ? "" : both), method ? both : "", {{"zytop", parameters, false, method}});
		}

		// ---- a receiver whose class changes as the loop goes ----
		std::string receivers() {
			std::string out = filled(
				"void zyup(int& zyn, int zyb) { $L{ zyn += zyb; } }\n"
				"class zyB { int v = 1; array<int> xs = [1, 2]; zyB(int zya) { v = zya; }\n\tint way(int zyk) { $[return v;$|return v + zyk;$|if ($T) { $L{ v += zyk; } } return v;$|if ($T) { zyup(v, 2); } return v;$|v += 1; return zyk;$|return xs[zyk % 2];$|if ($T) { return get() * 5; } return zyk;"
				"$|int zyn = zyk; zyup(zyn, v % 3); return zyn;$] }\n\tint get() { return v; }\n\tint kept(int zyk) { $[return way(zyk) + v;$|return this.way(zyk);$|return way(zyk) + get();$] }\n\tint& cell() { return v; }\n}\n"
				"class zyD : zyB { int more = 2; zyD(int zya) : zyB(zya) { more = zya + 1; }\n\tint way(int zyk) override { $[return more;$|more += 1; return more + v;$|if ($T) { zyup(more, zyk); } return more - v;$|return more * zyk;$|xs[1] = more; return v;$] }\n}\n"
				"class zyE : zyB { string name = \"e\"; zyE(int zya) : zyB(zya) {} }\n"
				"class zyG : zyD { zyG(int zya) : zyD(zya) {}\n\tint get() override { $[return v * 3 + more;$|return more;$] }\n$[$|\tint& cell() override { return more; }\n$]}\n"
				"class zyC { var way = [](int zyk) { return zyk * 2; }; int v = 5; int get() { return v; } int kept(int zyk) { return way(zyk) + 1; } }\n"
				"class zyU { float v = 0.5; int get() { return 3; } int way(int& zyn) { $L{ zyn += 1; } return zyn; } float kept(int zyk) { v += 0.5; return v; } }\n"
				"int zycall(zyB& zyo, int zyk) { return zyo.way(zyk); }\nint zyheld(shared_ptr<zyB> zyo, int zyk) { return zyo.way(zyk) + zyo.v; }\nvar zyany(var& zyo, int zyk) { return zyo.way(zyk); }\n");
			static constexpr const char* const k_dynamic[] = {
				"zyw += `${zyo.way(zyi)},`;", "zyw += `${zyo.v},`;", "zyw += `${zyo.get()},`;", "zyw += `${zyo.kept(zyi)},`;", "zyo.v += 1;", "int zyn = zyi; zyw += `${zyo.way(zyn)}:${zyn},`;", "++zyo.v;", "var zyy = zyo.way(zyi); zyw += `${zyy},`;", "zyw += `${zyany(zyo, zyi)},`;"};
			static constexpr const char* const k_typed[] = {
				"zyc += zyo.way(zyi);", "zyc += zyo.get() + zyo.v;", "zyo.cell() += 1;", "zyup(zyo.cell(), zyi);", "int& zyr = zyo.cell(); zyr += 2; zyc += zyr;", "zyc += zycall(zyo, zyi);", "if (zyo.way(zyi) > zyo.v) { ++zyc; }", "zyw += `${zyo.kept(zyi)},`;", "zyo.v += 1;", "zyc += zyheld(zyo, zyi);"};
			const uint32_t form = rng_.below(3);   // 0 handles, 1 class values, 2 vars
			std::string table, loop;
			if (form == 2) {
				table = filled("array<var> zys = [zyB(2), $[zyC()$|zyU()$|make_shared<zyC>()$], $[zyD(4)$|make_shared<zyG>(4)$|zyU()$|zyE(4)$]];");
				loop = filled("$[auto& zyo = zys[$X];$|var& zyo = zys[$X];$|auto zyo = zys[$X];$|if ($I) { zyo = zys[$X]; }$]");
			} else if (form == 1) {
				table = filled("array<zyB> zys = [$[zyB$|zyE$](2), $[zyD$|zyE$](3), $[zyG$|zyD$|zyB$](4)];");
				loop = filled("$[auto& zyo = zys[$X];$|zyB& zyo = zys[$X];$|auto zyo = zys[$X];$|if ($I) { zyo = zys[$X]; }$]");
			} else {
				table = filled("array<shared_ptr<zyB>> zys = [make_shared<$[zyB$|zyE$]>(2), make_shared<$[zyD$|zyE$]>(3), make_shared<$[zyG$|zyD$|zyB$]>(4)];");
				loop = filled("$[auto& zyo = zys[$X];$|shared_ptr<zyB> zyo = zys[$X];$|auto zyo = zys[$X];$|if ($I) { zyo = zys[$X]; }$]");
			}
			if (loop.rfind("if", 0) == 0) { table += form == 2 ? " var zyo = zys[0];" : form == 1 ? " zyB zyo = zys[0];" : " shared_ptr<zyB> zyo = zys[0];"; }
			std::string body = form == 2 ? statements(k_dynamic, 2, 4) : statements(k_typed, 2, 4);
			if (form == 1) { body = replaced(body, "zyheld", "zycall"); }
			out += "string zyrun(int zyz) {\n\tstring zyw = \"\"; int zyc = 0; " + table + "\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n\t\t" + loop + "\n" + body + "\t}\n\tfor (auto& zyo : zys) { zyw += `;${zyo.v} ${zyo.get()}`; }\n\treturn zyw + `${zyc}`;\n}\n";
			return out + runs();
		}

		// ---- what a function hands back by reference ----
		std::string places() {
			static constexpr const char* const k_acts[] = {
				"", "", "xs.push(zyk);", "zymore(xs, zyk);", "xs = [zyk, 1, 2, 3];", "if (xs.size() > 5) { xs.erase(0); }", "xs.insert(0, zyk);", "zyup(xs[1], 1);", "n += 1;", "zyup(n, zyk);", "ps.push(zyP(zyk));", "throw `t${zyk}`;", "swap();"};
			static constexpr const char* const k_ops[] = {
				"zyo.items(zyi)[1] += 1;", "zyc += zyo.items(zyi)[zyi % 4];", "zyo.items(zyi)[2] = zyi;", "for (int& zye : zyo.items(zyi)) { zye += 1; }", "for (auto zye : zyo.items(zyi)) { zyc += zye; }", "for (auto& [zyk, zyv] : zyo.table(zyi)) { zyv += 1; }",
				"for (auto [zyk, zyv] : zyo.table(zyi)) { zyc += zyv; }", "zyo.table(zyi)[\"a\"] += 2;", "zyo.table(zyi)[`k${zyi % 5}`] = zyi;", "zyo.at(zyi) = zyi;", "zyo.at(zyi) += 3;", "++zyo.at(zyi);", "int& zyr = zyo.at(zyi); zyr += 1; zyc += zyr;",
				"int zyr = zyo.at(zyi); zyr += 1; zyc += zyr;", "zyo.inner(zyi).v += 1;", "zyup(zyo.at(zyi), 2);", "zyup(zyo.inner(zyi).v, 2);", "zyo.inner(zyi).ref() += 1;", "zyup(zyo.inner(zyi).ref(), 1);", "zyo.inner(zyi).xs[1] = zyi;", "zyo.slot(\"b\") += 1;",
				"zyo.nth(zyi).v += 1;", "zyP& zyr = zyo.nth(zyi); zyr.v += 1; zyr.xs[0] = zyi;", "zyP zyr = zyo.nth(zyi); zyr.v += 100; zyc += zyr.v;", "zyo.held(zyi).v += 1;", "zyo.held(zyi) = make_shared<zyP>(zyi);", "zyo.held(zyi).ref() = 4;", "zyo.way(zyi) += 1;",
				"zyup(zyo.way(zyi), 1);", "zypick(zyl, zyo.n, zyi) += 1;", "zyup(zypick(zyl, zya[1], zyi), 2);", "zysame(zya)[1] += 1;", "zysame(zysame(zya)).push(zyi);", "if (zysame(zya).size() > 9) { zysame(zya).clear(); zya.push(1); zya.push(2); }", "zyof(zyo, zyi) += 1;",
				"auto& zyr = zyo.items(zyi); zyr[0] += 1; zyr.push(7);", "array<int> zyr = zyo.items(zyi); zyr[0] = 99; zyc += zyr[0] + zyr.size();", "zyo.items(zyi).push(zyo.at(zyi));", "zyl = zyo.at(zyi) = zyi;", "zyc += zyo.way(zyi) + zyo.inner(zyi).v;", "zyc += zyo.items(zyi).back();"};
			std::string out = filled(
				"void zyup(int& zyn, int zyb) { $L{ zyn += zyb; } }\nvoid zymore(array<int>& zya, int zyb) { $L{ zya.push(zyb); } }\n"
				"class zyP { int v = 2; array<int> xs = [3, 4]; zyP(int zya) { v = zya; } int& ref() { return v; } }\n"
				"class zyI { array<int> xs = [1, 2, 3, 4]; array<int> ys = [9, 8, 7, 6, 5]; map<string, int> ms = {\"a\": 1, \"b\": 2}; zyP own = zyP(3); array<zyP> ps = [zyP(1), zyP(2)]; array<shared_ptr<zyP>> hs = [make_shared<zyP>(5), make_shared<zyP>(6)]; int n = 0;\n"
				"\tvoid swap() { array<int> zyt = xs; xs = ys; ys = zyt; }\n\tint& slot(string zys) { return ms[zys]; }\n\tint& way(int zyk) { if ($T) { return n; } return own.v; }\n");
			for (const char* method : {"array<int>& items(int zyk) { @return xs; }", "map<string, int>& table(int zyk) { @return ms; }", "zyP& inner(int zyk) { @return own; }", "int& at(int zyk) { @return xs[zyk % 4]; }", "zyP& nth(int zyk) { @return ps[zyk % 2]; }", "shared_ptr<zyP>& held(int zyk) { @return hs[zyk % 2]; }"}) {
				const std::string act = row(k_acts);
				const std::string test = one_pass("zyk");
				out += "\t" + replaced(method, "@", act.empty() ? "" : "if (" + test + ") { " + act + " } ") + "\n";
			}
			out += filled("}\nint& zypick(int& zya, int& zyb, int zyk) { if ($T) { return zya; } return zyb; }\narray<int>& zysame(array<int>& zya) { return zya; }\nint& zyof(zyI& zyo, int zyk) { return zyo.at(zyk); }\n");
			const bool caught = rng_.chance(35);
			const std::string body = caught ? statements(k_ops, 2, 5, "\t\ttry { ", " } catch (zyx) { zyw += `!${zyx}`; }\n") : statements(k_ops, 2, 5);
			out += filled("string zyrun(int zyz) {\n\tstring zyw = \"\"; int zyc = 0; int zyl = 1; array<int> zya = [1, 2, 3]; $[zyI zyo = zyI();$|shared_ptr<zyI> zyq = make_shared<zyI>(); zyI& zyo = zyq;$]\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n") + body;
			out += "\t\tif (zyo.xs.size() > 40) { zyo.xs = [1, 2, 3, 4]; }\n\t\tzyc = zyc % 100003;\n\t}\n"
			       "\treturn zyw + `${zyc} ${zyl} ${zya} ${zyo.xs} ${zyo.ys} ${zyo.ms} ${zyo.own.v}${zyo.own.xs} ${zyo.ps[0].v} ${zyo.ps[1].v} ${zyo.ps[0].xs} ${zyo.hs[0].v} ${zyo.hs[1].v} ${zyo.n}`;\n}\n";
			return out + runs();
		}

		// ---- values whose copies and ends a log counts ----
		std::string copies() {
			static constexpr const char* const k_ops[] = {
				"zyV zyb = zyval(zyo, zyi); zyc += zyb.n;", "zyc += zyval(zyV(zyi), zyi).id;", "zyo = zyval(zyo, zyi);", "zyV zyb = zyref(zyo, zyi); zyb.n += 1; zyc += zyb.n;", "zyc += zyread(zyo, zyi);", "zyc += zyread(zyV(zyi), zyi);", "zyc += zylocal(zyi);",
				"zys[zyi % 2] = zyval(zys[0], zyi);", "zyc += zyval(zys[1], zyi).n;", "zykeep(zys, zyo); if (zys.size() > 4) { zys.erase(1); }", "zyh = zyhand(zyi, zyh); zyc += zyh.id;", "shared_ptr<zyV> zyb = zyhand(zyi, zyh); zyb.n += 1;", "zyc += zyo.use(zyo);",
				"zyc += zyo.self().use(zys[0]);", "zyval(zyo, zyi);", "const zyV& zyb = zyval(zyo, zyi); zyc += zyb.id;", "zytouch(zys[1], zyi);", "for (zyV zyb : zys) { if (zyb.id % 2 == 0) { break; } zyc += zyb.n; }", "zyc += zyhand(zyi, make_shared<zyV>(zyi + 300)).id;"};
			static constexpr const char k_end[] = "$[return zyo;$|zytouch(zyo, 1); return zyo;$|zynew(zyo, zyk); return zyo;$|zyV zyn = zyo; zytouch(zyn, 2); return zyn;$|return zyV(zyk + 50);$|zyV zyn = zyV(zyk); return zyn;";
			const std::string end = std::string(k_end) + "$]", thrown = std::string(k_end) + "$|throw `t${zyk}`;$]";
			std::string out = filled(
				"string zylog = \"\";\nclass zyV { int id = 0; int n = 0; zyV(int zya) { id = zya; zylog += `+${id}`; } zyV(const zyV& zyo) { id = zyo.id + 1000; n = zyo.n; zylog += `*${id}`; } "
				"$[$|zyV& operator=(const zyV& zyo) { id = zyo.id + 5000; n = zyo.n; zylog += `=${id}`; return this; } $]~zyV() { zylog += `~${id}`; }\n\tzyV self() { return this; }\n\tint use(zyV zyb) { zyb.n += 1; return zyb.id + zyb.n; }\n}\n"
				"void zytouch(zyV& zyo, int zyb) { $L{ zyo.n += zyb; } }\nvoid zynew(zyV& zyo, int zyb) { $L{ zyo = zyV(zyb); } }\nvoid zykeep(array<zyV>& zya, zyV zyo) { $L{ zya.push(zyo); } }\n"
				"int zyread(const zyV& zyo, int zyk) { zyV zyn = $[zyo$|zyV(zyk)$]; if ($T) { zytouch(zyn, 3); return zyn.n; } return zyo.id; }\n"
				"int zylocal(int zyk) { zyV zyn = zyV(zyk); if ($T) { $[zytouch(zyn, 3);$|zynew(zyn, 7);$|throw `t${zyk}`;$|zyV zym = zyn; zytouch(zym, 1); zyn = zym;$] return zyn.n + zyn.id; } return zyn.id; }\n"
				"shared_ptr<zyV> zyhand(int zyk, shared_ptr<zyV> zyo) { if ($T) { return make_shared<zyV>(zyk); } return zyo; }\n");
			out += filled(("zyV zyval(zyV zyo, int zyk) { if ($T) { " + thrown + " } " + end + " }\n").c_str());
			out += filled(("zyV zyref(zyV& zyo, int zyk) { if ($T) { " + thrown + " } return zyo; }\n").c_str());
			const bool caught = rng_.chance(35);
			const std::string body = caught ? statements(k_ops, 1, 3, "\t\ttry { ", " } catch (zyx) { zylog += `!${zyx}`; }\n") : statements(k_ops, 1, 3);
			out += "string zyrun(int zyz) {\n\tint zyc = 0; zyV zyo = zyV(1); array<zyV> zys = [zyV(2), zyV(3)]; shared_ptr<zyV> zyh = make_shared<zyV>(4);\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n" + body +
			       "\t\tzylog += \"/\"; zyo.id %= 1000; for (zyV& zyb : zys) { zyb.id %= 1000; }\n\t}\n\treturn `${zyc} ${zyo.id}:${zyo.n} ${zys[0].id}:${zys[0].n} ${zys.size()} ${zyh.id}`;\n}\n";
			return out + runs(" + zylog");
		}

		// ---- coroutines that hold a reference, a handle or a value across their yields ----
		std::string coroutines() {
			static constexpr const char* const k_held[] = {"int& zyr = xs[1];", "int& zyr = v;", "int& zyr = zyg;", "int& zyr = zyga[1];", "auto& zyr = xs[0];", "int zyo = 1; int& zyr = zyo;"};
			static constexpr const char* const k_inside[] = {
				"zyr += 1;", "zyr += zyi;", "zyup(zyr, zyi);", "if ($I) { zyup(zyr, 2); }", "v += 1;", "xs.push(zyi);", "zyl += zyinc(zyi);", "for (int zyj = 0; zyj < 2; ++zyj) { yield zyr + zyj; }", "if (zyi % 3 == 0) { continue; }", "zyr = zyl;", "if ($I) { xs = [zyi, 5, 6]; }",
				"zyl += zyr;", "zyup(zyl, 1);", "yield zyl;", "zyup(xs[0], 1);"};
			static constexpr const char* const k_outside[] = {
				"zyo.v += 1;", "zyh.v += 1;", "zyo.xs[1] += 10;", "zyh.xs[1] = zyi;", "zyup(zyh.xs[1], 3);", "zyh.xs.push(zyi);", "zyg += 1;", "zyga.push(zyi);", "zyup(zyga[1], 1);", "zyh = make_shared<zyP>(zyi);", "zya[0] = 50;", "zyc += zyinc(zyi);", "if ($I) { zyh.xs = [7, 8, 9]; }"};
			const auto of_handle = [](std::string text) { return replaced(replaced(replaced(std::move(text), "v += 1;", "zyh.v += 1;"), "= v;", "= zyh.v;"), "xs", "zyh.xs"); };
			std::string out = filled("void zyup(int& zyn, int zyb) { $L{ zyn += zyb; } }\nint zyinc(int zyk) { if ($T) { int zyn = zyk; zyup(zyn, 1); return zyn; } return zyk; }\nint zyg = 1; array<int> zyga = [1, 2, 3];\nclass zyP { int v = 2; array<int> xs = [3, 4, 5]; zyP(int zya) { v = zya; }\n");
			for (const bool method : {true, false}) {
				std::string kept = row(k_held);
				std::string body = statements(k_inside, 2, 4, "", " ");
				if (!method) { kept = of_handle(std::move(kept)); body = of_handle(std::move(body)); }
				out += method ? "\tcoroutine int walk(int zyn) { int zyl = 0; " : "coroutine int zyco(shared_ptr<zyP> zyh, int zyn) { int zyl = 0; ";
				out += kept + " for (int zyi = 0; zyi < zyn; ++zyi) { " + body + "yield zyr; ";
				out += filled(method ? "} $[return zyl;$|$] }\n}\n" : "$[$|$|zyh = make_shared<zyP>(zyi);$|shared_ptr<zyP> zyk = zyh; zyk.v += 2;$] } }\n");
			}
			out += filled("coroutine int zyval(zyP zyh, array<int> zya, int zyn) { int& zyr = $[zyh.v$|zya[0]$|zyh.xs[1]$]; for (int zyi = 0; zyi < zyn; ++zyi) { $[zya.push(zyi);$|zyup(zyr, 1);$|zyh.v += zyi;$|zya.insert(0, zyi);$] yield zyr + zya.size(); zyr += 1; } }\n"
				"string zyrun(int zyz) {\n\tstring zyw = \"\"; int zyc = 0; zyP zyo = zyP(1); shared_ptr<zyP> zyh = make_shared<zyP>(2); array<int> zya = [1, 2];\n");
			const std::string made = "$[zyco(zyh, #)$|zyo.walk(#)$|zyval(zyo, zya, #)$|zyh.walk(#)$]";
			const std::string passes = number(2, 9);
			const std::string first = replaced(filled(made.c_str()), "#", passes);
			const std::string outside = statements(k_outside, 1, 2, "", " ");
			if (rng_.chance(50)) {
				out += "\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n\t\tfor (auto zyy : " + first + ") { zyc = (zyc * 3 + zyy) % 100003; " + outside;
				out += filled("$[$|$|if (zyy % 7 == 6) { break; }$] }\n");
			} else {
				const std::string second = replaced(filled(made.c_str()), "#", passes);
				out += "\tauto zyy1 = " + first + "; auto zyy2 = " + second + ";\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n\t\tif (zyy1.done()) { zyy1 = " + first + "; } else { var zyv = zyy1.next(); zyw += `${zyv},`; }\n\t\t" + outside;
				out += filled("\n\t\tif ($I && !zyy2.done()) { var zyv = zyy2.next(); zyw += `${zyv};`; }");
				out += rng_.chance(50) ? " if (zyy2.done()) { zyy2 = " + second + "; }\n" : "\n";
			}
			out += "\t\tif (zyh.xs.size() > 30) { zyh = make_shared<zyP>(3); } if (zyo.xs.size() > 30) { zyo = zyP(3); } if (zyga.size() > 30) { zyga = [1, 2, 3]; }\n\t}\n"
			       "\treturn zyw + `${zyc} ${zyo.v}${zyo.xs} ${zyh.v}${zyh.xs} ${zya} ${zyg} ${zyga}`;\n}\n";
			return out + runs();
		}

		// ---- loops over containers their names let go of ----
		std::string held() {
			static constexpr const char* const k_steps[] = {
				"zys += C[zyk];", "C[zyk] = zys % 9;", "C[zyk] += 1;", "if (C[zyk] % 3 == 0) { continue; }", "if (zys > 90000) { break; }", "zys += C[zyk] * C[(zyk + 1) % 5];", "++C[zyk];", "C[zyk] = C[4 - zyk];", "zys += zyt[zyk];", "zyt[zyk] = C[zyk];"};
			static constexpr const char* const k_vars[] = {
				"zyu = zyu + 1;", "zyw += `${zypass(zyu, zyk)},`;", "zyw += `${zyadd(zyu, zyk)},`;", "zys += zysum(zyu, zyk);", "if (zyu == zyk) { ++zys; }", "zyf = zyu;", "zyo.any = zyk; zyf = zyo.any;", "++zyf;"};
			static constexpr const char* const k_changes[] = {
				"C = zyt;", "C = [zyi, 1, 2, 3, 4];", "zyset(C, zyi);", "zygrow(C, zyi);", "C.push(zyi); C.erase(0);", "zyup(C[zyk], zyi);", "zyt = C;", "zyo = zyH();", "zyh = make_shared<zyH>();", "zyturn(zyu, zyi);", "zyu = zyi * 0.5;", "zyu = `u${zyi}`;", "zyu = zyi;", "zyo.any = zyu;",
				"zygrow(C, 1); zys += C.size();", "zys += zysum(zyu, zyk);", "throw `t${zyi}`;", "zyu = null;"};
			std::string out = filled(
				"void zyup(int& zyn, int zyb) { $L{ zyn += zyb; } }\nvoid zyset(array<int>& zya, int zyb) { $L{ zya = [zyb, 2, 3, 4, 5]; } }\nvoid zygrow(array<int>& zya, int zyb) { $L{ zya.push(zyb); } }\nvoid zyturn(var& zyu, int zyk) { $L{ zyu = $[zyk * 0.5$|`s${zyk}`$|zyk % 2 == 0$|null$|[zyk]$]; } }\n"
				"int zysum(var zyu, int zyk) { if ($T) { zyup(zyk, 1); } string zyt = `${zyu}`; return zyt.size() + zyk; }\nvar zyadd(var zya, var zyb) { return zya + zyb; }\nvar zypass(var zya, int zyk) { if ($T) { return zyk; } return zya; }\n"
				"class zyH { array<int> xs = [1, 2, 3, 4, 5]; var any = 1; }\narray<int> zyga = [5, 4, 3, 2, 1];\n");
			std::vector<std::string> steps;
			for (int64_t left = rng_.range(1, 4); left > 0; --left) { steps.push_back(row(k_steps)); }
			if (rng_.chance(50)) { for (int64_t left = rng_.range(1, 2); left > 0; --left) { steps.push_back(row(k_vars)); } }
			std::string change = filled("if ($[$I$|zyi == $1$|$I && zyk == $1$]) { ");
			change += row(k_changes);
			steps.insert(steps.begin() + static_cast<std::ptrdiff_t>(rng_.below(static_cast<uint32_t>(steps.size() + 1))), change + " }");
			std::string body;
			for (const std::string& step : steps) { body += step + " "; }
			body = replaced(body, "C", filled("$[zya$|zyga$|zyo.xs$|zyh.xs$|zyr$|zym$]"));
			out += filled("string zyrun(int zyz) {\n\tint zys = 0; string zyw = \"\"; array<int> zya = [1, 2, 3, 4, 5]; array<int> zyt = [6, 7, 8, 9, 10]; zyH zyo = zyH(); shared_ptr<zyH> zyh = make_shared<zyH>(); array<int>& zyr = $[zya$|zyo.xs$|zyt$]; var zym = [3, 1, 4, 1, 5]; var zyu = $[1$|0.5$|zyz$]; var zyf = 0;\n"
				"\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n\t\tfor ($[int zyk = 0; zyk < 5; ++zyk$|int zyk = 4; zyk >= 0; --zyk$|int zyk = 0; zyk < 5; zyk += 2$]) { ") + body;
			out += "}\n\t\tzys = zys % 100003;\n\t}\n\treturn zyw + `${zys} ${zya} ${zyt} ${zyo.xs} ${zyh.xs} ${zym} ${zyu} ${zyf} ${zyo.any}`;\n}\n";
			return out + runs(" + `${zyga}`");
		}

		// ---- calls no caller takes in, inside the arguments of a local lambda ----
		std::string argument(int depth) {
			if (depth <= 0 || rng_.chance(15)) { return filled("$[zyi$|$1$|zyn$|zya[0]$|zyo.k$]"); }
			const std::string text = filled("$[zyadd(@, #)$|zybig(@, #)$|zymix(zya, @)$|zyo.m(@)$|zyo.two(@, #)$|zyh(@)$|zyh(@)$|zyg(@, #)$|(@ + #)$|zyeven(@, #)$]");
			const std::string first = argument(depth - 1);
			std::string out = replaced(text, "@", "\1");
			if (out.find('#') != std::string::npos) { const std::string second = argument(depth - 1); out = replaced(out, "#", second); }
			return replaced(out, "\1", first);
		}
		std::string kept_arguments() {
			std::string out = filled(
				"int zyadd(int zya, int zyb) { return (zya + zyb) % 1009; }\nint zybig(int zya, int zyb) { try { return (zya * 10 + zyb) % 1013; } catch (zyx) { return -1; } }\nint zymix(array<int>& zya, int zyb) { try { return zya[0] * 100 + zyb; } catch (zyx) { return -1; } }\n"
				"int zyeven(int zya, int zyk) { try { if ($T) { throw zya; } return zyk; } catch (zyx) { return zya + 1; } }\n"
				"class zyO { int k = 3; int m(int zya) { try { return zya + k; } catch (zyx) { return -1; } } int two(int zya, int zyb) { $[try { return zya * k + zyb; } catch (zyx) { return -2; }$|return zya * k + zyb;$] } }\n");
			std::string body;
			for (int64_t left = rng_.range(1, 4); left > 0; --left) {
				const std::string text = filled("$[zyn += @;$|zyn = @ - zyn;$|zya.push(@);$|zya[0] = @ % 50;$|if (@ > zyn) { ++zyn; }$|for (int zyk = 0; zyk < 3; ++zyk) { zyn += @; }$|int $f = @; zyn += $g;$|zyo.k = @ % 7;$]");
				const std::string value = argument(static_cast<int>(rng_.range(2, 4)));
				body += "\t{ " + replaced(text, "@", value) + " }\n\tzyn = zyn % 100003;\n";
			}
			out += filled("int zystep(int zyi) {\n\t$[var zyh = (int zyx) => zyx * 2;$|auto zyh = [](int zyx) { return zyx * 2; };$|auto zyh = [zyi](int zyx) { return zyx + zyi; };$|var zyh = (int zyx) => zybig(zyx, 1);$] $[var zyg = (int zyx, int zyy) => zyx * 3 + zyy;$|auto zyg = [](int zyx, int zyy) { return zyx - zyy; };$]\n\tarray<int> zya = [4, 5]; zyO zyo = zyO(); int zyn = 1;\n") + body;
			out += "\treturn zyn + zya[0] + zya.back() + zyo.k;\n}\nstring zyrun(int zyz) { string zyw = \"\"; for (int zyi = 0; zyi < zyz; ++zyi) { zyw += `${zystep(zyi)},`; } return zyw; }\n";
			return out + runs();
		}

		// ---- a T& handed on through three functions, one of them with more locals than an instruction's short forms reach ----
		struct many { std::string text, sum; };   // the locals and what is done to them, and the int they come to
		many many_locals(const std::string& k) {
			const int count = std::stoi(filled("$[20$|33$|40$|66$|70$|100$|130$]"));
			many out;
			std::string last_int;
			for (int i = 0; i < count; ++i) {
				const std::string name = "zyl" + std::to_string(i), type = filled("$[int$|int$|int$|float$|var$]");
				out.text += type + " " + name + " = " + k + " + " + std::to_string(i) + "; ";
				out.sum += (i ? " + " : "") + name;
				if (type == "int") { last_int = name; }
			}
			for (int i = 0; i < 3; ++i) { out.text += "zyl" + std::to_string(rng_.below(static_cast<uint32_t>(count))) + " += 1; "; }
			if (!last_int.empty()) {
				const std::string act = filled("$[zyup(@, 2);$|if (#) { zyup(@, 2); }$|auto zym = [&@](int zyd) { @ += zyd; }; if (#) { zym(2); }$|$]");
				out.text += replaced(replaced(act, "@", last_int), "#", one_pass(k)) + " ";
			}
			out.sum = "int(" + out.sum + ")";
			out.text += "int zyq = " + out.sum + " % 13; ";
			out.sum = "(" + out.sum + " + zyq)";
			return out;
		}
		std::string hops() {
			struct kind { const char* type; const char* first; const char* write; const char* read; };
			static constexpr kind k_kinds[] = {
				{"int", "1", "@ += zyk;", "@"},
				{"var", "1", "$[@ = @ + 1;$|@ = zyk * 0.5;$|@ = zyk;$]", "zyof(@)"},
				{"string", "\"s\"", "@ += \"x\";", "@.size()"},
				{"array<int>", "[1, 2]", "$[@.push(zyk);$|@[0] += zyk;$|@ = [zyk, 2];$]", "(@[0] + @.size())"},
				{"zyP", "zyP(1)", "$[@.v += zyk;$|@ = zyP(zyk);$|@.xs[1] += 1;$]", "(@.v + @.xs[1])"},
				{"shared_ptr<zyP>", "make_shared<zyP>(1)", "$[@.v += zyk;$|@ = make_shared<zyP>(zyk);$]", "@.v"}};
			static constexpr const char* const k_ops[] = {
				"zyc += zyhop3($[zyv$|zys[1]$|zyh.f$|zyg$], zyi);", "zyc += zyhop3($[zyv$|zys[1]$|zyh.f$|zyg$], zyi);", "zyc += zyh.m($[zyv$|zys[1]$|zyh.f$|zyg$], zyi);", "zyc += zyh.own(zyi);", "zyc += zyhop2($[zyv$|zys[1]$|zyh.f$|zyg$], zyi);", "&"};
			const kind& of = k_kinds[rng_.below(static_cast<uint32_t>(std::size(k_kinds)))];
			const std::string write = filled(of.write), type = of.type, first = of.first;
			const auto writes = [&](const char* name) { return replaced(write, "@", name); };
			const auto reads = [&](const char* name) { return replaced(of.read, "@", name); };
			many extra[4];   // of the loop, and of the first, second and third function
			const uint32_t wide = rng_.below(4);
			for (many& e : extra) { e.sum = "0"; }
			extra[wide] = many_locals(wide == 0 ? "zyz" : "zyk");

			std::string out = filled("class zyP { int v = 1; array<int> xs = [1, 2]; zyP(int zya) { v = zya; } }\nint zyof(var zyu) { string zys = `${zyu}`; return zys.size(); }\nvoid zyup(int& zyn, int zyb) { $L{ zyn += zyb; } }\n");
			out += "int zyhop1(" + type + "& zyr, int zyk) { " + extra[1].text + loop_ + "{ " + writes("zyr") + " } return " + extra[1].sum + " % 7; }\n";
			const std::string second = replaced(filled("if ($T) { $[@$|return zyhop1(zyr, zyk);$|throw `t${zyk}`;$|return 3;$] } int zya = zyhop1(zyr, zyk); $[$|@$]"), "@", writes("zyr"));
			out += "int zyhop2(" + type + "& zyr, int zyk) { " + extra[2].text + second + " return zya + " + extra[2].sum + " % 11; }\n";
			const std::string copy = rng_.chance(50) ? type + " zyo = zyr; " + writes("zyo") + " zyhop2(zyo, zyk); int zye = " + reads("zyo") + "; " : "int zye = 0; ";
			const std::string third = replaced(filled("if (!($T)) { $[return zyhop2(zyr, zyk);$|return 1;$|@ return 2;$] } $[return zyhop2(zyr, zyk) + zye;$|int zyb = zyhop2(zyr, zyk); zyhop1(zyr, zyb); return zyb + zye;$]"), "@", writes("zyr"));
			out += "int zyhop3(" + type + "& zyr, int zyk) { " + extra[3].text + copy + third + " }\n";
			const std::string rare = one_pass("zyk");
			out += "class zyH { " + type + " f = " + first + "; int m(" + type + "& zyr, int zyk) { return zyhop3(zyr, zyk) + zyhop2(f, zyk); } int own(int zyk) { if (" + rare + ") { return zyhop3(f, zyk); } return " + reads("f") + "; } }\n" + type + " zyg = " + first + ";\n";
			const bool caught = rng_.chance(30);
			const std::string body = replaced(caught ? statements(k_ops, 1, 4, "\t\ttry { ", " } catch (zyx) { zyw += `!${zyx}`; }\n") : statements(k_ops, 1, 4), "&", type + "& zyr = zys[0]; zyc += zyhop3(zyr, zyi); zyc += " + reads("zyr") + ";");
			out += "string zyrun(int zyz) {\n\tstring zyw = \"\"; int zyc = 0; " + extra[0].text + type + " zyv = " + first + "; array<" + type + "> zys = [" + first + ", " + first + "]; zyH zyh = zyH();\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n" + body;
			out += "\t\tzyc = zyc % 1000003;\n\t}\n\treturn zyw + `${zyc} ${" + reads("zyv") + "} ${" + reads("zys[0]") + "} ${" + reads("zys[1]") + "} ${" + reads("zyh.f") + "} ${" + extra[0].sum + "}`;\n}\n";
			return out + runs(" + `${" + reads("zyg") + "}`");
		}

		// ---- vars that change their kind on their way through small functions ----
		std::string vars() {
			static constexpr const char* const k_changes[] = {
				"zyany(zyn, zyk);", "zyn = zyn + 1;", "zyn = [zyk];", "zyn = null;", "zyn = zyk * 0.5;", "zyn = `s${zyk}`;", "zyn = zyk % 2 == 0;", "return null;", "return zyn;", "throw `t${zyk}`;", "zyn = zysee(zyn);", "auto zyl = [&zyn](var zyd) { zyn = zyd; }; zyl(zyk);", "var& zyr = zyn; zyr = zyk;", "zyu = zyn;", "zyn += 1;"};
			static constexpr const char* const k_ops[] = {
				"zyw += `${zyf(zyv, zyi)},`;", "zyv = zyf(zyv, zyi);", "zyc += zysee(zyf(zyv, zyi));", "if (zyf(zyv, zyi) == zyi) { ++zyc; }", "zyv = zyi;", "var& zyr = zyv; zyr = zyf(zyr, zyi);", "zys[zyi % 3] = zyf(zys[(zyi + 1) % 3], zyi);", "zym[\"a\"] = zyf(zyi, zyi);", "zyw += `${zyone(zyi)},`;",
				"zyv = zyone(zyi);", "var zyr = zyone(zyi); zyr = zyf(zyr, zyi); zyw += `${zyr},`;", "zyc += zytwo(zyi, zyv);", "zyw += `${zyo.up(zyi)},`;", "zyw += `${zyo.up(zyv)},`;", "zyv = zyo.up(zyv);", "if ($I) { zyv = $[0.5$|\"v\"$|null$|true$|zyi$|[1]$]; }", "zyint(zyv, zyi);", "zyv = zyf(zyi * 0.5, zyi);", "int zyr = zytwo(zyi, zyi); zyc += zyr;"};
			std::string out = filled("var zyu = 0;\nvoid zyany(var& zyn, int zyk) { $L{ zyn = $[zyk * 0.5$|`a${zyk}`$|zyk + 1$|null$]; } }\nint zysee(var zyn) { string zyt = `${zyn}`; return zyt.size(); }\nvoid zyint(var& zyn, int zyk) { if ($T) { zyn = zyk; } }\n");
			for (const char* head : {"var zyf(var zyn, int zyk) { ", "var zyone(int zyk) { var zyn = zyk; ", "int zytwo(int zyk, var zyn) { "}) {
				std::string change = row(k_changes);
				const bool count = head[0] == 'i';
				if (count && change.rfind("return", 0) == 0) { change = "return 7;"; }
				const std::string test = one_pass("zyk");
				out += head;
				out += "if (" + test + ") { " + change + " } ";
				out += count ? "return zysee(zyn);" : filled("$[return zyn;$|return zyn;$|var zym = zyn; return zym;$|return zyk;$|return zyn == null ? zyk : zyn;$]");
				out += " }\n";
			}
			out += filled("class zyO { var any = 1; int n = 0; var up(var zyk) { $[any = zyk; return any;$|n += 1; any = any == null ? n : any; return any;$|if (n++ % 4 == 3) { any = zyk; } return any;$|var zyt = any; any = zyk; return zyt;$] } }\n"
				"string zyrun(int zyz) {\n\tstring zyw = \"\"; int zyc = 0; var zyv = $[0$|1.5$|\"x\"$]; array<var> zys = [1, 2.5, \"three\"]; map<string, var> zym = {\"a\": 1}; zyO zyo = zyO();\n\tfor (int zyi = 0; zyi < zyz; ++zyi) {\n");
			const bool caught = rng_.chance(60);
			out += caught ? statements(k_ops, 2, 4, "\t\ttry { ", " } catch (zyx) { zyw += `!${zyx}`; }\n") : statements(k_ops, 2, 4);
			out += "\t\tif (zyi % 16 == 15) { zyv = zyi; zyo.any = zyi; zys[0] = zyi; zys[1] = zyi; zys[2] = zyi; }\n\t}\n\treturn zyw + `${zyc} ${zyv} ${zys} ${zym} ${zyo.any} ${zyo.n}`;\n}\n";
			return out + runs(" + `${zyu}`");
		}

		fuzz_rng rng_;
		std::string loop_;                                  // $L
		std::string fresh_, plain_drawn_;                   // $g, $r
		int names_ = 0;
		bool missing_ = false;                              // a row named a kind the scope has none of
		std::vector<variable>* made_ = nullptr;             // takes a variable of each kind a text names and the scope has none of
		std::vector<std::string> ints_, floats_, plain_, objects_, handles_, arrays_, strings_, maps_, vars_, enums_;
	};

} // namespace jai::fuzz
