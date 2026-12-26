#pragma once

// Forms band: one kind of value, read from one source, put through one or two forms, in one context, and held to the text its literal
// prints. Four tables cross (kinds x sources x forms x contexts) and each grows by a row. The expected text is the table's own, so a
// crash, an error or a wrong text every backend shares is a finding (self_check): agreement clears none of them. Where a form makes its
// own copy, the cell changes the source before it reads the result, and the result before it reads the source. Its own RNG stream and
// name prefix `zj` (a cell's locals end in its number and link instead): the main program's draws are unchanged.
//
// In a row: # the kind's type, ~ its literal, ^ another value of it, $ the source, % the place a change writes, @ the link's own suffix.

#include "fuzz_harness.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace jai::fuzz {

	class forms_band {
	public:
		// what a row may ask of a kind
		enum trait : uint32_t {
			scalar = 1,      // a number, a bool, a char, a text or an enum's value
			container = 2,   // T x(v) and T x{v} mean a size and an element
			object = 4,      // a class value
			copied = 8,      // its class has a copy constructor, or a var field that may hold one that does
			handle = 16,
			untyped = 32,    // var
			derived = 64,    // the value's class derives from the declared one
			converted = 128, // the literal is of another type, which a slot of this one converts
			from_enum = 256  // converted, and the literal is an enum's value
		};

		struct kind {
			const char* type;
			const char* literal;
			const char* shown;
			const char* other;
			const char* change;
			const char* changed;
			uint32_t traits;
		};

		struct source {
			const char* name;
			const char* declarations;
			const char* statements;
			const char* value;
			bool place;      // a change through `value` is read back by it
			uint32_t refuses;
		};

		struct form {
			const char* name;
			const char* declarations;
			const char* statements;
			const char* value;
			bool place;      // `value` is an lvalue, and its own copy
			uint32_t refuses;
		};

		struct context {
			const char* name;
			const char* text;   // BODY sets the string `@g`; the cell is the function @
		};

		// a crossing whose defect is open: the zoo row that holds it, deleted with the entry once it is fixed. The names are prefixes ("" any), 0 is any kind
		struct held {
			const char* source;
			const char* form;
			uint32_t traits;
			const char* context;
			const char* zoo;
		};

		static constexpr std::array kinds {
			kind{"int", "7", "7", "3", "% += 1;", "8", scalar},
			kind{"float", "2.5", "2.5", "0.5", "% *= 2.0;", "5.0", scalar},
			kind{"bool", "true", "true", "false", "% = false;", "false", scalar},
			kind{"char", "'k'", "k", "'z'", "% = 'm';", "m", scalar},
			kind{"string", "\"ab\"", "ab", "\"zz\"", "% += \"c\";", "abc", scalar},
			kind{"utf8_string", "utf8_string(\"ab\")", "ab", "utf8_string(\"zz\")", "% += \"c\";", "abc", scalar},
			kind{"zjE", "zjE::b", "b", "zjE::a", "% = zjE::c;", "c", scalar},
			kind{"math::vec2", "math::vec2(1, 2)", "(1.0, 2.0)", "math::vec2(8, 9)", "%.x = 5.0;", "(5.0, 2.0)", 0},
			kind{"array<int>", "[1, 2]", "[1, 2]", "[9]", "%.push(5);", "[1, 2, 5]", container},
			kind{"array<string>", "[\"a\"]", "[\"a\"]", "[]", "%[0] += \"c\";", "[\"ac\"]", container},
			kind{"array<array<int>>", "[[1], [2, 3]]", "[[1], [2, 3]]", "[[9]]", "%[1].push(5);", "[[1], [2, 3, 5]]", container},
			kind{"array<zjP>", "[zjP(4)]", "[zjP{n: 4, s: \"s\"}]", "[]", "%[0].n = 5;", "[zjP{n: 5, s: \"s\"}]", container},
			kind{"map<string, int>", "{\"k\": 1}", "{\"k\": 1}", "{\"z\": 9}", "%[\"k\"] = 5;", "{\"k\": 5}", container},
			kind{"map<int, array<int>>", "{{4, [1]}}", "{4: [1]}", "{{9, []}}", "%[4].push(5);", "{4: [1, 5]}", container},
			kind{"zjP", "zjP(4)", "zjP{n: 4, s: \"s\"}", "zjP(9)", "%.n += 1;", "zjP{n: 5, s: \"s\"}", object},
			kind{"zjP", "zjD()", "zjD{n: 1, s: \"s\", d: 4}", "zjP(9)", "%.n = 5;", "zjD{n: 5, s: \"s\", d: 4}", object | derived},
			kind{"zjR", "zjR{[1, 2], {\"k\": 1}}", "zjR{xs: [1, 2], m: {\"k\": 1}}", "zjR()", "%.xs.push(5);", "zjR{xs: [1, 2, 5], m: {\"k\": 1}}", object},
			kind{"zjV", "zjV{[1, 2], 3}", "zjV{xs: [1, 2], v: 3}", "zjV()", "%.xs.push(5);", "zjV{xs: [1, 2, 5], v: 3}", object | copied},
			kind{"zjC", "zjC(4)", "zjC{n: 4}", "zjC(9)", "%.n += 1;", "zjC{n: 5}", object | copied},
			kind{"zjK", "zjK(4)", "zjK{n: 4}", "zjK(9)", "% += 1;", "zjK{n: 5}", object},
			kind{"shared_ptr<zjP>", "new zjP(4)", "zjP{n: 4, s: \"s\"}", "new zjP(9)", "% = new zjP(6);", "zjP{n: 6, s: \"s\"}", handle},
			kind{"int", "zjE::b", "1", "3", "% += 1;", "2", scalar | converted | from_enum},
			kind{"int", "true", "1", "3", "% += 1;", "2", scalar | converted},
			kind{"float", "3", "3.0", "0.5", "% *= 2.0;", "6.0", scalar | converted},
			kind{"string", "'k'", "k", "\"zz\"", "% += \"c\";", "kc", scalar | converted},
			kind{"array<float>", "[1, 2]", "[1.0, 2.0]", "[9.5]", "%.push(5);", "[1.0, 2.0, 5.0]", container | converted},
			kind{"zjP", "new zjP(4)", "zjP{n: 4, s: \"s\"}", "zjP(9)", "%.n += 1;", "zjP{n: 5, s: \"s\"}", object | converted},
			kind{"var", "[1, \"x\"]", "[1, \"x\"]", "2.5", "%.push(5);", "[1, \"x\", 5]", untyped},
		};

		static constexpr std::array sources {
			source{"literal", "", "", "~", false, 0},
			source{"local", "", "# s@ = ~;", "s@", true, 0},
			source{"var", "", "var s@ = ~;", "s@", true, converted},
			source{"parameter", "", "auto f@ = [](# x) -> # { return x; };", "f@(~)", false, 0},
			source{"element", "", "array<#> s@ = [^, ~];", "s@[1]", true, 0},
			source{"entry", "", "map<string, #> s@ = {\"k\": ~};", "s@[\"k\"]", true, 0},
			source{"field", "class zjF@ { # v; }", "zjF@ s@{~};", "s@.v", true, 0},
			source{"field through a handle", "class zjF@ { # v; }", "shared_ptr<zjF@> s@ = new zjF@{~};", "s@.v", true, 0},
			source{"field of an element", "class zjF@ { # v; }", "array<zjF@> s@ = [zjF@{^}, zjF@{~}];", "s@[1].v", true, 0},
			source{"element of a field", "class zjF@ { array<#> v; }", "zjF@ s@{[~]};", "s@.v[0]", true, 0},
			source{"reference", "", "# b@ = ~; #& s@ = b@;", "s@", true, 0},
			source{"reference to an element", "", "array<#> b@ = [~]; auto& s@ = b@[0];", "s@", true, 0},
			source{"T& result", "class zjF@ { static # v; } #& zjm@() { return zjF@::v; }", "zjF@::v = ~;", "zjm@()", true, 0},
			source{"T& method", "class zjF@ { # v; #& at() { return v; } }", "zjF@ s@{~};", "s@.at()", true, 0},
			source{"static field", "class zjF@ { static # v; }", "zjF@::v = ~;", "zjF@::v", true, 0},
			source{"namespace variable", "namespace zjN@ { # v; }", "zjN@::v = ~;", "zjN@::v", true, 0},
			source{"destructured", "", "array<#> b@ = [~, ^]; auto [s@, o@] = b@;", "s@", true, 0},
			source{"result", "# zjm@() { return ~; }", "", "zjm@()", false, 0},
			source{"element of a result", "array<#> zjm@() { return [~]; }", "", "zjm@()[0]", false, 0},
			source{"back() of a result", "array<#> zjm@() { return [~]; }", "", "zjm@().back()", false, 0},
			source{"entry of a result", "map<string, #> zjm@() { return {\"k\": ~}; }", "", "zjm@()[\"k\"]", false, 0},
			source{"field of a temporary", "class zjF@ { # v; }", "", "zjF@{~}.v", false, 0},
			source{"pop()", "", "array<#> s@ = [~];", "s@.pop()", false, 0},
			source{"get()", "", "map<string, #> s@ = {\"k\": ~};", "s@.get(\"k\")", false, 0},
			source{"conditional", "", "# s@ = ~; # o@ = ^;", "(zjyes ? s@ : o@)", false, 0},
			source{"coalesce", "", "var s@ = ~;", "(zjnull ?? s@)", false, converted},
			source{"captured", "", "# b@ = ~; auto s@ = [b@]() { return b@; };", "s@()", false, 0},
			source{"yielded", "coroutine # zjm@() { yield ~; }", "", "zjm@().next()", false, 0},
			source{"generic result", "T zjm@<T>(T x) { return x; }", "", "zjm@<#>(~)", false, 0},
		};

		static constexpr std::array forms {
			form{"declaration", "", "# r@ = $;", "r@", true, 0},
			form{"auto", "", "auto r@ = $;", "r@", true, untyped | converted},
			form{"var", "", "var r@ = $;", "r@", true, converted},
			form{"const T&", "", "const #& r@ = $;", "r@", false, 0},
			form{"T x(v)", "", "# r@($);", "r@", true, container | untyped},
			form{"T x{v}", "", "# r@{$};", "r@", true, container | untyped},
			form{"assignment", "", "# r@ = ^; r@ = $;", "r@", true, 0},
			form{"chained assignment", "", "# r@ = ^; # q@ = ^; r@ = q@ = $;", "r@", true, 0},
			form{"store through T&", "", "# q@ = ^; #& r@ = q@; r@ = $;", "q@", true, 0},
			form{"by-value parameter", "# zjp@(# x) { return x; }", "# r@ = zjp@($);", "r@", true, 0},
			form{"const T& parameter", "# zjp@(const #& x) { return x; }", "# r@ = zjp@($);", "r@", true, 0},
			form{"untyped parameter", "# zjp@(x) { return x; }", "# r@ = zjp@($);", "r@", true, converted},
			form{"generic parameter", "T zjp@<T>(T x, int n) { T y = x; return n == 0 ? y : zjp@<T>(y, n - 1); }", "# r@ = zjp@<#>($, 2);", "r@", true, 0},
			form{"lambda parameter", "", "auto f@ = [](# x) -> # { return x; }; # r@ = f@($);", "r@", true, 0},
			form{"method parameter", "class zjA@ { int pad = 1; # m(# x) { return x; } }", "# r@ = zjA@().m($);", "r@", true, 0},
			form{"store by T& parameter", "void zjp@(#& x, # y) { x = y; }", "# r@ = ^; zjp@(r@, $);", "r@", true, 0},
			form{"function value", "# zjp@(# x) { return x; }", "function<#(#)> f@ = zjp@; # r@ = f@($);", "r@", true, 0},
			form{"one field, T x{v}", "class zjA@ { # v; }", "zjA@ r@{$};", "r@.v", true, 0},
			form{"one field, T x(v)", "class zjA@ { # v; }", "zjA@ r@($);", "r@.v", true, 0},
			form{"one field, T{v}", "class zjA@ { # v; }", "auto r@ = zjA@{$};", "r@.v", true, 0},
			form{"one field, new T{v}", "class zjA@ { # v; }", "auto r@ = new zjA@{$};", "r@.v", true, 0},
			form{"one field, new T(v)", "class zjA@ { # v; }", "shared_ptr<zjA@> r@ = new zjA@($);", "r@.v", true, 0},
			form{"one field, make_shared", "class zjA@ { # v; }", "auto r@ = make_shared<zjA@>($);", "r@.v", true, 0},
			form{"one field, returned", "class zjA@ { # v; } zjA@ zjp@(# x) { return zjA@{x}; }", "zjA@ r@ = zjp@($);", "r@.v", true, 0},
			form{"one field, argument", "class zjA@ { # v; } zjA@ zjp@(zjA@ x) { return x; }", "zjA@ r@ = zjp@(zjA@{$});", "r@.v", true, 0},
			form{"one field, element", "class zjA@ { # v; }", "array<zjA@> r@ = [zjA@{$}];", "r@[0].v", true, 0},
			form{"nested braces", "class zjA@ { # v; } class zjB@ { zjA@ a; int pad; }", "zjB@ r@{zjA@{$}, 3};", "r@.a.v", true, 0},
			form{"second field", "class zjA@ { int pad; # v; }", "zjA@ r@{3, $};", "r@.v", true, 0},
			form{"inherited field", "class zjB@ { # v; } class zjA@ : zjB@ { int pad = 2; }", "zjA@ r@{$};", "r@.v", true, 0},
			form{"generic class", "class zjA@<T> { T v; T& at() { return v; } }", "zjA@<#> r@{$};", "r@.at()", true, 0},
			form{"constructor's initializer", "class zjA@ { # v; zjA@(# x) : v(x) {} }", "zjA@ r@($);", "r@.v", true, 0},
			form{"constructor's body", "class zjA@ { # v; zjA@(const #& x) { v = x; } }", "zjA@ r@{$};", "r@.v", true, 0},
			form{"array field, T x{[v]}", "class zjA@ { array<#> v; }", "zjA@ r@{[$]};", "r@.v[0]", true, 0},
			form{"array field, T x([v])", "class zjA@ { array<#> v; }", "zjA@ r@([$]);", "r@.v[0]", true, 0},
			form{"array field, new T{[v]}", "class zjA@ { array<#> v; }", "auto r@ = new zjA@{[$, ^]};", "r@.v[0]", true, 0},
			form{"map field, T x{{k: v}}", "class zjA@ { map<string, #> v; }", "zjA@ r@{{\"k\": $}};", "r@.v[\"k\"]", true, 0},
			form{"field store", "class zjA@ { # v = ^; }", "zjA@ r@; r@.v = $;", "r@.v", true, 0},
			form{"field store through a handle", "class zjA@ { # v = ^; }", "auto r@ = new zjA@(); r@.v = $;", "r@.v", true, 0},
			form{"store into a T& result", "class zjA@ { # v = ^; #& at() { return v; } }", "zjA@ r@; r@.at() = $;", "r@.v", true, 0},
			form{"static field store", "class zjA@ { static # v = ^; }", "zjA@::v = $;", "zjA@::v", true, 0},
			form{"array literal", "", "array<#> r@ = [^, $];", "r@[1]", true, 0},
			form{"element store", "", "array<#> r@ = [^]; r@[0] = $;", "r@[0]", true, 0},
			form{"push", "", "array<#> r@; r@.push($);", "r@[0]", true, 0},
			form{"insert", "", "array<#> r@ = [^]; r@.insert(0, $);", "r@[0]", true, 0},
			form{"resize", "", "array<#> r@; r@.resize(3, $);", "r@[1]", true, 0},
			form{"concat", "", "auto r@ = array::concat([^], [$]);", "r@[1]", true, untyped | derived | converted},
			form{"copied array", "", "array<#> q@ = [$]; auto r@ = q@;", "r@[0]", true, 0},
			form{"map literal", "", "map<int, #> r@ = {{4, $}, {2, ^}};", "r@[4]", true, 0},
			form{"entry store", "", "map<string, #> r@; r@[\"k\"] = $;", "r@[\"k\"]", true, 0},
			form{"destructured", "", "array<#> q@ = [$, ^]; auto [r@, o@] = q@;", "r@", true, 0},
			form{"destructured element", "", "array<array<#>> q@ = [[$, ^]]; auto [r@, o@] = q@[0];", "r@", true, 0},
			form{"range-for", "", "# r@ = ^; for (auto x : [$]) { r@ = x; }", "r@", true, 0},
			form{"range-for by reference", "", "array<#> r@ = [^]; for (auto& x : r@) { x = $; }", "r@[0]", true, 0},
			form{"range-for over a map", "", "map<int, #> r@ = {{1, ^}}; for (auto& [k, x] : r@) { x = $; }", "r@[1]", true, 0},
			form{"capture", "", "auto f@ = [x = $]() { return x; }; # r@ = f@();", "r@", true, 0},
			form{"store by a capture", "", "# r@ = ^; auto f@ = [&r@](# x) { r@ = x; }; f@($);", "r@", true, 0},
			form{"thrown", "", "# r@ = ^; try { throw $; } catch (e) { r@ = e; }", "r@", true, 0},
			form{"coroutine argument", "coroutine # zjp@(# x) { yield x; }", "auto h@ = zjp@($);", "h@.next()", false, 0},
			form{"coroutine result", "coroutine # zjp@(# x) { return x; }", "auto h@ = zjp@($); h@.next();", "h@.result()", false, 0},
			form{"advance", "coroutine # zjp@(# x) { yield x; }", "# r@ = ^; zjp@($).advance(r@);", "r@", true, 0},
			form{"conditional", "", "# r@ = zjyes ? $ : ^;", "r@", true, 0},
			form{"coalesce", "", "# r@ = zjnull ?? $;", "r@", true, 0},
			form{"switch", "", "# r@ = ^; switch (r@ == r@) { case false: r@ = ^; case true: r@ = $; }", "r@", true, 0},
			form{"if declaration", "", "# r@ = ^; if (# q@ = $; zjyes) { r@ = q@; }", "r@", true, 0},
			form{"json", "", "# r@ = from_json<#>(to_json($));", "r@", true, untyped | converted},
			form{"binary", "", "# r@ = from_binary<#>(to_binary($));", "r@", true, untyped | converted},
		};

		static constexpr std::array contexts {
			context{"function", "string @() { string @g = \"\"; BODY return @g; }"},
			context{"program scope", "string @g = \"\"; BODY string @() { return @g; }"},
			context{"program block", "string @o = \"\"; { string @g = \"\"; try { BODY } catch (e) { @g = `raised ${e}`; } @o = @g; } string @() { return @o; }"},
			context{"method", "class @C { int pad = 0; string run() { string @g = \"\"; BODY return @g; } } string @() { return @C().run(); }"},
			context{"lambda", "string @() { auto f = () => { string @g = \"\"; BODY return @g; }; return f(); }"},
			context{"coroutine", "coroutine string @c() { string @g = \"\"; BODY yield @g; } string @() { return @c().next(); }"},
			context{"generic function", "string @t<T>(T pad) { string @g = \"\"; BODY return @g; } string @() { return @t<int>(1); }"},
			context{"loop", "string @() { string @g = \"\"; for (int zji = 0; zji < 3; ++zji) { BODY } return @g; }"},
			context{"try in a loop", "string @() { string @g = \"\"; while (@g == \"\") { try { BODY throw @g; } catch (string e) { @g = e; } } return @g; }"},
		};

		static constexpr std::array<held, 0> holds {};

		static constexpr const char* preamble =
			"enum zjE { a, b, c }\n"
			"class zjP { int n = 1; string s = \"s\"; zjP() {} zjP(int a) : n(a) {} }\n"
			"class zjD : zjP { int d = 4; }\n"
			"class zjR { array<int> xs; map<string, int> m; }\n"
			"class zjV { array<int> xs; var v; }\n"
			"class zjC { int n = 0; zjC() {} zjC(int a) : n(a) {} zjC(const zjC& o) : n(o.n) {} }\n"
			"class zjK { int n = 0; zjK() {} zjK(int a) : n(a) {} zjK& operator+=(int a) { n += a; return this; } int operator<=>(const zjK& o) { return n - o.n; } }\n"
			"bool zjyes = true;\nvar zjnull = null;\nint zjheld = 0;\n"
			"void zjcheck(string cell, function<string()> run, string want) {\n"
			"\ttry { string got = run(); if (got == want) { zjheld += 1; } else { print(\"ZR-VIOLATION \" + cell, \"gives\", got, \"not\", want); } }\n"
			"\tcatch (e) { print(\"ZR-VIOLATION \" + cell, \"raised\", e); }\n}\n";

		explicit forms_band(uint64_t seed) : rng_(mix64(seed + 0x7C15F39CC0605CEDULL)) {}

		bool roll() { return rng_.chance(25); }

		std::string emit() {
			std::string result = preamble;
			const int cells = static_cast<int>(rng_.range(6, 11));
			for (int i = 0; i < cells; ++i) {
				const kind& k = kinds[rng_.below(static_cast<uint32_t>(kinds.size()))];
				const source& s = sources[rng_.below(static_cast<uint32_t>(sources.size()))];
				const context& c = contexts[rng_.below(static_cast<uint32_t>(contexts.size()))];
				const form* first = draw_form(k, s.name, c);
				if (!first || (s.refuses & k.traits)) { continue; }
				const form* second = rng_.chance(40) ? draw_form(k, first->name, c) : nullptr;
				result += cell(k, s, *first, second, c, std::to_string(i));
			}
			return result + "zjheld;\n";
		}

		// one cell: its declarations, its function and its check
		static std::string cell(const kind& k, const source& s, const form& first, const form* second, const context& c, const std::string& id) {
			const std::string from = fill(s.value, k, id + "s", "");
			std::string declarations = fill(s.declarations, k, id + "s", "") + "\n" + fill(first.declarations, k, id + "a", "") + "\n";
			std::string body = fill(s.statements, k, id + "s", "") + " " + fill(first.statements, k, id + "a", from) + " ";
			if (s.place && copies(first)) { body += fill(k.change, k, "", from) + " "; }
			std::string result = fill(first.value, k, id + "a", "");
			bool own = first.place;
			std::string read_back, want = k.shown;
			if (s.place && copies(first)) { read_back = "|${" + from + "}"; }
			if (second) {
				declarations += fill(second->declarations, k, id + "b", "") + "\n";
				body += fill(second->statements, k, id + "b", result) + " ";
				if (own && copies(*second)) {
					body += fill(k.change, k, "", result) + " ";
					read_back = "|${" + result + "}" + read_back;
				}
				result = fill(second->value, k, id + "b", "");
				own = second->place;
			}
			body += "@g = `${" + result + "}`; ";
			if (!read_back.empty()) {
				if (own) { body += fill(k.change, k, "", result) + " "; }
				body += "@g += `" + read_back + "`; ";
				for (const char ch : read_back) { if (ch == '|') { want += std::string("|") + k.changed; } }
			}
			const std::string name = "zjc" + id;
			std::string text = c.text;
			replace_all(text, "BODY", body);
			replace_all(text, "@", name);
			const std::string label = std::string(k.type) + " " + k.literal + ", " + s.name + ", " + first.name + (second ? std::string(", ") + second->name : std::string()) + ", " + c.name;
			return declarations + text + "\nzjcheck(" + quoted(label) + ", " + name + ", " + quoted(want) + ");\n";
		}

		static bool is_held(const kind& k, std::string_view from, std::string_view into, std::string_view where) {
			return std::any_of(holds.begin(), holds.end(), [&](const held& h) {
				return from.starts_with(h.source) && into.starts_with(h.form) && where.starts_with(h.context) && (!h.traits || (k.traits & h.traits));
			});
		}

	private:
		// every form but the one that binds a name to its source
		static bool copies(const form& a_form) { return std::string_view(a_form.name) != "const T&"; }

		// null when the draw takes no such value or its defect is open: the cell goes without the form
		const form* draw_form(const kind& k, std::string_view from, const context& where) {
			const form& drawn = forms[rng_.below(static_cast<uint32_t>(forms.size()))];
			return (drawn.refuses & k.traits) || is_held(k, from, drawn.name, where.name) ? nullptr : &drawn;
		}

		static std::string fill(const char* row, const kind& k, const std::string& id, const std::string& from) {
			std::string result;
			for (const char* at = row; *at; ++at) {
				switch (*at) {
					case '#': result += k.type; break;
					case '~': result += k.literal; break;
					case '^': result += k.other; break;
					case '$': case '%': result += from; break;
					case '@': result += id; break;
					default: result += *at;
				}
			}
			return result;
		}

		static std::string quoted(const std::string& text) {
			std::string result = "\"";
			for (const char ch : text) {
				if (ch == '"' || ch == '\\') { result += '\\'; }
				result += ch;
			}
			return result + "\"";
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
