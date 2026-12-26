#pragma once

// Two bands with a computed answer, under the forms band's switch and label; each has its own RNG stream.
//   text images (prefix `zp`): one call on a string and on a utf8_string whose letters are mapped to characters of two to four bytes.
//     Every position is a character's, so the second answer mapped back is the first. The table grows by a row.
//   switch (prefix `zx`): cases in any order over an int, a string, a char and an enum's value, a default, shared labels, breaks and
//     fallthroughs, run for every label and one value no case names; the generator walks the same clauses for the text expected.

#include "fuzz_harness.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace jai::fuzz {

	class text_image_band {
	public:
		// over the text s, its result in got: A and B are texts, I and J integers, N a count
		struct call {
			const char* text;
			const char* zoo;   // the open defect that keeps the row from being drawn, "" none
		};

		static constexpr std::array calls {
			call{"got = `${s.substr(I)}`;", ""}, call{"got = `${s.substr(I, J)}`;", ""}, call{"s.insert(I, A);", ""}, call{"s.erase(I);", ""}, call{"s.erase(I, J);", ""},
			call{"got = `${s.find(A)}`;", ""}, call{"got = `${s.find(A, I)}`;", ""}, call{"got = `${s.rfind(A)}`;", ""}, call{"got = `${s.rfind(A, I)}`;", ""},
			call{"got = `${s.find_first_of(A, I)}`;", ""}, call{"got = `${s.find_last_of(A, I)}`;", ""}, call{"got = `${s.find_first_not_of(A, I)}`;", ""}, call{"got = `${s.find_last_not_of(A, I)}`;", ""},
			call{"got = `${s.split()}`;", ""}, call{"got = `${s.split(A)}`;", ""}, call{"got = `${s.split(A, N)}`;", ""}, call{"got = `${s.explode(A, N)}`;", ""}, call{"got = `${s.lines()}`;", ""},
			call{"got = `${s.count(A)}`;", ""}, call{"got = `${s.contains(A)}`;", ""}, call{"got = `${s.starts_with(A)}`;", ""}, call{"got = `${s.ends_with(A)}`;", ""}, call{"got = `${s.partition(A)}`;", ""},
			call{"s.replace(A, B);", ""}, call{"s.replace_first(A, B);", ""}, call{"s.replace_last(A, B);", ""}, call{"got = `${string::replace(s, A, B)}`;", ""},
			call{"s.remove_prefix(N);", ""}, call{"s.remove_suffix(N);", ""}, call{"s.reverse();", ""}, call{"s.repeat(N);", ""}, call{"got = `${string::repeat(s, N)}`;", ""},
			call{"s.pad_left(N, \"a\");", ""}, call{"s.pad_right(N, \"ab\");", ""}, call{"s.pad_center(N, \"c\");", ""}, call{"got = `${string::pad_left(s, N, \"ab\")}`;", ""}, call{"got = `${string::pad_right(s, N, \"x\")}`;", ""},
			call{"s.trim();", ""}, call{"s.trim(A);", ""}, call{"s.trim_left(A);", ""}, call{"s.trim_right(A);", ""}, call{"got = `${string::trim(s)}`;", ""},
			call{"got = `${s.at(I)}`;", ""}, call{"got = `${s[I]}`;", ""}, call{"got = `${s.front()}${s.back()}`;", ""}, call{"got = `${s.size()} ${s.length()} ${s.empty()}`;", ""},
			call{"s.append(A, B);", ""}, call{"s += A;", ""}, call{"got = `${s + A}`;", ""}, call{"got = `${A + s}`;", ""}, call{"got = `${s == A}`;", ""}, call{"for (auto c : s) { got += `${c},`; }", ""},
			call{"got = string::join(s.split(\"b\"), B);", ""}, call{"auto t = s; t += A; got = `${t}`;", ""}, call{"s[I] = \"x\";", ""},
		};

		explicit text_image_band(uint64_t seed) : rng_(mix64(seed + 0x2B7E151628AED2A6ULL)) {}

		bool roll() { return rng_.chance(15); }

		std::string emit() {
			std::string result = "int zpheld = 0;\nstring zpplain(string t) {\n\tstring r = t;\n";
			for (const auto& [letter, bytes] : letters) { result += std::string("\tr.replace(\"") + bytes + "\", \"" + letter + "\");\n"; }
			result += "\treturn r;\n}\nvoid zpcheck(string call, string plain, string mapped) {\n\tif (plain == mapped) { zpheld += 1; } else { print(\"ZR-VIOLATION \" + call, \"gives\", mapped, \"not\", plain); }\n}\n";
			const int count = static_cast<int>(rng_.range(4, 8));
			for (int i = 0; i < count; ++i) {
				const std::string id = std::to_string(i);
				const std::string text = letters_drawn(12), statement = drawn_call();
				result += function("zpa" + id, "string", text, statement) + function("zpb" + id, "utf8_string", longer(text), longer_literals(statement));
				std::string label;
				for (const char ch : text + ": " + statement) { label += ch == '"' ? '\'' : ch == '`' || ch == '$' ? ' ' : ch; }
				result += "zpcheck(\"" + label + "\", zpa" + id + "(), zpplain(zpb" + id + "()));\n";
			}
			return result + "zpheld;\n";
		}

	private:
		static constexpr std::array<std::pair<char, const char*>, 5> letters {{ {'a', "\\xC3\\x9F"}, {'b', "\\xC3\\xA9"}, {'c', "\\xC3\\xB6"}, {'x', "\\xE6\\xBC\\xA2"}, {'y', "\\xF0\\x9F\\x98\\x80"} }};

		static std::string function(const std::string& name, const std::string& type, const std::string& text, const std::string& statement) {
			return "string " + name + "() { " + type + " s = " + "\"" + text + "\"; string got = \"\"; try { " + statement + " } catch (e) { got += `raised ${e}`; } return got + `|${s}`; }\n";
		}

		static std::string longer(const std::string& text) {
			std::string result;
			for (const char ch : text) {
				const auto at = std::find_if(letters.begin(), letters.end(), [ch](const auto& entry) { return entry.first == ch; });
				if (at == letters.end()) { result += ch; } else { result += at->second; }
			}
			return result;
		}

		// the same over a statement: only what its string literals hold
		static std::string longer_literals(const std::string& statement) {
			std::string result, held;
			bool inside = false;
			for (const char ch : statement) {
				if (ch != '"') { (inside ? held : result) += ch; continue; }
				result += longer(held) + ch;
				held.clear();
				inside = !inside;
			}
			return result;
		}

		std::string letters_drawn(int64_t longest) {
			std::string result;
			const int64_t size = rng_.range(0, longest);
			for (int64_t i = 0; i < size; ++i) { result += "aabcxy "[rng_.below(7)]; }
			return result;
		}

		std::string drawn_call() {
			const call* drawn = nullptr;
			do { drawn = &calls[rng_.below(static_cast<uint32_t>(calls.size()))]; } while (drawn->zoo[0]);
			const std::string a = "\"" + letters_drawn(3) + "\"", b = "\"" + letters_drawn(3) + "\"";
			const std::string i = std::to_string(edges[rng_.below(static_cast<uint32_t>(edges.size()))]), j = std::to_string(edges[rng_.below(static_cast<uint32_t>(edges.size()))]);
			const std::string n = std::to_string(rng_.range(0, 14));
			std::string result;
			for (const char* at = drawn->text; *at; ++at) {
				switch (*at) {
					case 'A': result += a; break;
					case 'B': result += b; break;
					case 'I': result += i; break;
					case 'J': result += j; break;
					case 'N': result += n; break;
					default: result += *at;
				}
			}
			return result;
		}

		static constexpr std::array<int64_t, 9> edges { 0, 1, 2, 3, 5, 13, -1, -2, 9223372036854775807 };

		fuzz_rng rng_;
	};

	class switch_band {
	public:
		explicit switch_band(uint64_t seed) : rng_(mix64(seed + 0x9216D5D98979FB1BULL)) {}

		bool roll() { return rng_.chance(15); }

		std::string emit() {
			std::string result = "enum zxE { e0, e1, e2, e3, e4, e5, e6 }\nint zxheld = 0;\n";
			result += "void zxcheck(string cell, string got, string want) { if (got == want) { zxheld += 1; } else { print(\"ZR-VIOLATION switch \" + cell, \"gives\", got, \"not\", want); } }\n";
			const int count = static_cast<int>(rng_.range(2, 4));
			for (int i = 0; i < count; ++i) { result += one(std::to_string(i)); }
			return result + "zxheld;\n";
		}

	private:
		enum class ending : uint8_t { falls_out, breaks, falls_through };

		struct clause {
			std::vector<int> labels;
			bool is_default = false;
			ending end = ending::falls_out;
		};

		static std::string value(uint32_t subject, int n) {
			switch (subject) {
				case 0: return std::to_string(n * 3 - 3);
				case 1: return "\"k" + std::to_string(n) + "\"";
				case 2: return std::string("'") + static_cast<char>('p' + n) + "'";
				default: return "zxE::e" + std::to_string(n);
			}
		}

		std::string one(const std::string& id) {
			static constexpr std::array types { "int", "string", "char", "zxE" };
			const uint32_t subject = rng_.below(4);
			std::vector<int> values { 0, 1, 2, 3, 4, 5 };
			for (size_t i = values.size(); i > 1; --i) { std::swap(values[i - 1], values[rng_.below(static_cast<uint32_t>(i))]); }
			std::vector<clause> clauses(static_cast<size_t>(rng_.range(2, 4)));
			size_t next = 0;
			for (clause& c : clauses) {
				c.labels.push_back(values[next++]);
				if (next < 6 && rng_.chance(25)) { c.labels.push_back(values[next++]); }
				c.end = static_cast<ending>(rng_.below(3));
				if (next >= values.size()) { break; }
			}
			std::erase_if(clauses, [](const clause& c) { return c.labels.empty(); });
			if (rng_.chance(75)) {
				clause fallback;
				fallback.is_default = true;
				fallback.end = static_cast<ending>(rng_.below(3));
				const uint32_t at = rng_.below(static_cast<uint32_t>(clauses.size()) + 1);
				clauses.insert(clauses.begin() + at, fallback);
			}
			if (clauses.back().end == ending::falls_through) { clauses.back().end = ending::breaks; }
			const bool looped = rng_.chance(40);   // a break inside a switch leaves the switch, not the loop around it
			std::string text = std::string("string zxf") + id + "(" + types[subject] + " v) {\n\tstring s = \"\";\n\t";
			if (looped) { text += "for (int i = 0; i < 2; ++i) { "; }
			text += "switch (v) {\n";
			for (size_t c = 0; c < clauses.size(); ++c) {
				for (const int label : clauses[c].labels) { text += "\t\tcase " + value(subject, label) + ":\n"; }
				if (clauses[c].is_default) { text += "\t\tdefault:\n"; }
				const bool block = rng_.chance(30);
				text += std::string("\t\t\t") + (block ? "{ " : "") + "s += \"" + static_cast<char>('A' + c) + "\";" + (block ? " }" : "");
				text += clauses[c].end == ending::breaks ? " break;\n" : clauses[c].end == ending::falls_through ? " fallthrough;\n" : "\n";
			}
			text += std::string("\t}") + (looped ? " s += \".\"; }" : "") + "\n\treturn s;\n}\n";
			for (int v = 0; v < 7; ++v) {
				std::string once = walk(clauses, v);
				if (looped) { once += "."; once += once; }
				const std::string call = "zxf" + id + "(" + value(subject, v) + ")";
				std::string label;
				for (const char ch : call) { label += ch == '"' ? '\'' : ch; }
				text += "zxcheck(\"" + label + "\", " + call + ", \"" + once + "\");\n";
			}
			return text;
		}

		static std::string walk(const std::vector<clause>& clauses, int v) {
			size_t at = clauses.size();
			for (size_t c = 0; c < clauses.size(); ++c) { for (const int label : clauses[c].labels) { if (label == v) { at = c; } } }
			if (at == clauses.size()) { for (size_t c = 0; c < clauses.size(); ++c) { if (clauses[c].is_default) { at = c; } } }
			std::string result;
			for (; at < clauses.size(); ++at) {
				result += static_cast<char>('A' + at);
				if (clauses[at].end != ending::falls_through) { break; }
			}
			return result;
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
