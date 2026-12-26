#pragma once

// Loose container band: an array or a map whose own type names nothing for what it holds (a literal, an array<var>, a map<var, var>, a var's, a
// call's result, a field, an element, an entry) given to a typed parameter, a typed reference or a typed local and read there as its declared type.
// Four tables make a program: what holds the container, how it is received, how it is read, and the kinds of its values, one of them now and then
// no such type's at all. Its own RNG stream and name prefix `zlc`. Under the read-only local band's switch. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class loose_container_band {
	public:
		explicit loose_container_band(uint64_t seed) : rng_(mix64(seed + 0x7C15F39CC0605CEDULL)) {}

		bool roll() { return rng_.chance(35); }

		std::string emit() {
			const bool map = rng_.chance(50);
			const bool text_key = map && rng_.chance(50);
			const char* const element = pick("float", "float", "int", "string", "bool");
			const std::string key = text_key ? "string" : "int";
			const std::string type = map ? "map<" + key + ", " + element + ">" : std::string("array<") + element + ">";
			const std::string loose = map ? "map<var, var>" : "array<var>";
			const std::string literal = values(map, text_key, element);
			std::string out = "class zlcH { " + loose + " c = " + (map ? "{}" : "[]") + "; var v = null; " + type + " t = " + (map ? "{}" : "[]") + "; }\n";
			out += loose + " zlcmade(int i, float f, string t, bool b) { return " + literal + "; }\nvar zlcany(int i, float f, string t, bool b) { return " + literal + "; }\n";
			out += loose + "& zlcpass(" + loose + "& c) { return c; }\n";
			const std::string taken = std::string(rng_.chance(70) ? "const " : "") + type + (rng_.chance(85) ? "& c" : " c");
			out += "string zlctake(" + taken + ") {\n\tstring s = \"\";\n\t" + reads(map, text_key, element) + "\n\treturn s;\n}\n";
			out += "string zlcon(const " + type + "& c) { return zlctake(c); }\n";
			out += "class zlcK { string s = \"\"; zlcK(const " + type + "& c) { s = zlctake(c); } string take(const " + type + "& c) { return zlctake(c); } }\n";
			out += "string zlcrun(int i, float f, string t, bool b) {\n\tstring r = \"\"; zlcH h; auto fn = [](const " + type + "& c) { return zlctake(c); };\n";
			out += "\t" + loose + " l = " + literal + "; h.c = l; h.v = zlcany(i, f, t, b); var v = " + literal + "; array<var> rows = [" + literal + "]; map<string, var> named = {\"k\": " + literal + "};\n";
			for (int n = 0, count = static_cast<int>(rng_.range(3, 6)); n < count; ++n) {
				const std::string held = pick(literal.c_str(), literal.c_str(), "l", "v", "h.c", "h.v", "zlcmade(i, f, t, b)", "zlcany(i, f, t, b)", "zlcpass(l)", "rows[0]", "named[\"k\"]");
				std::string call;
				switch (rng_.below(7)) {
					case 0: call = "zlcon(" + held + ")"; break;
					case 1: call = "fn(" + held + ")"; break;
					case 2: call = "zlcK(" + held + ").s"; break;
					case 3: call = "h.t = " + held + "; r += zlctake(h.t)"; break;
					default: call = "zlctake(" + held + ")"; break;
				}
				out += "\ttry { " + (call.starts_with("h.t = ") ? call : "r += " + call) + "; } catch (e) { r += e; } r += \"|\";\n";
			}
			out += "\treturn r;\n}\nzlcrun(3, 2.5, \"tx\", true) + zlcrun(-7, 0.25, \"a text longer than sixteen\", false);\n";
			return out;
		}

	private:
		template <class... T>
		const char* pick(const T&... of) {
			const char* const all[] = { of... };
			return all[rng_.below(static_cast<uint32_t>(sizeof...(of)))];
		}
		// what a program writes for a value of the element type, an int among floats and a char among texts as often as not, and rarely one of no such type
		std::string value(const std::string& element) {
			if (rng_.chance(4)) { return pick("t", "f", "b", "i"); }
			if (element == "float") { return pick("f", "i", "2", "1.5", "i + 1"); }
			if (element == "int") { return pick("i", "2", "i * 3", "b"); }
			if (element == "string") { return pick("t", "\"lit\"", "'c'", "t + \"x\""); }
			return pick("b", "true", "i > 0", "i");
		}
		std::string values(bool map, bool text_key, const std::string& element) {
			std::string out = map ? "{" : "[";
			for (int n = 0, count = static_cast<int>(rng_.range(1, 4)); n < count; ++n) {
				if (n) { out += ", "; }
				if (map) { out += text_key ? "\"k" + std::to_string(n) + "\": " : std::to_string(n) + ": "; }
				out += value(element);
			}
			return out + (map ? "}" : "]");
		}
		std::string reads(bool map, bool text_key, const std::string& element) {
			const bool number = element == "float" || element == "int";
			const std::string at = !map ? "c[0]" : text_key ? "c[\"k0\"]" : "c[0]";
			std::string out;
			for (int n = 0, count = static_cast<int>(rng_.range(2, 4)); n < count; ++n) {
				const std::string end = " s += \";\"; ";
				switch (rng_.below(number ? 9 : 5)) {
					case 0: out += (map ? "for (auto [k, x] : c) { s += `${k}${x}`; }" : "for (auto x : c) { s += `${x}`; }") + end; break;
					case 1: out += (map ? "for (const auto& [k, x] : c) { s += `${k}${x}`; }" : "for (const auto& x : c) { s += `${x}`; }") + end; break;
					case 2: out += "{ " + element + " x = " + at + "; s += `${x}${c.size()}`; }" + end; break;
					case 3: out += "s += `${" + at + "}`;" + end; break;
					case 4: out += (map ? std::string("for (") + element + " x : c.values()) { s += `${x}`; }" : std::string("for (") + element + " x : c) { s += `${x}`; }") + end; break;
					case 5: out += "s += `${" + at + " / 2}`;" + end; break;
					case 6: out += "{ " + element + " q = 0; " + (map ? "for (auto [k, x] : c)" : "for (auto x : c)") + " { q += x * 3; } s += `${q}`; }" + end; break;
					case 7: out += "{ " + element + " q = 1; " + (map ? "for (auto [k, x] : c)" : "for (auto x : c)") + " { q = q + x / 2; } s += `${q}`; }" + end; break;
					default: out += map ? "s += `${c.get(" + std::string(text_key ? "\"k0\"" : "0") + ", 1) * 2}`;" + end : "{ " + element + " q = 0; for (int j = 0; j < c.size(); ++j) { q += c[j] / 2; } s += `${q}`; }" + end; break;
				}
			}
			return out;
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
