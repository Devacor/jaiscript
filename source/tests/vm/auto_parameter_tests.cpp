#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <functional>
#include <iterator>
#include <map>
#include <string>

namespace jai::foundry::tests {

// An auto parameter takes what an auto local takes: its argument's static type, or it is a var where that is not known. p says which
class auto_parameter_tests : public suite {
public:
	auto_parameter_tests() : suite("Auto Parameters") {}

	void forge_tests() override {
		struct row { const char* name; const char* declares; const char* argument; const char* expected; };
		static const row table[] = {
			{ "an int variable", "int v = 3;", "v", "locked" },
			{ "a var variable", "var v = 3;", "v", "var" },
			{ "an auto of an int", "auto v = 3;", "v", "locked" },
			{ "a literal", "", "3", "locked" },
			{ "an array<int> element", "array<int> v = [3];", "v[0]", "locked" },
			{ "an array<var> element", "array<var> v = [3, 4];", "v[0]", "var" },
			{ "a var-held array's element", "var v = [3, 4];", "v[0]", "var" },
			{ "a map<string, var> value", "map<string, var> v; v[\"a\"] = 3;", "v[\"a\"]", "var" },
			{ "a map<string, int> value", "map<string, int> v; v[\"a\"] = 3;", "v[\"a\"]", "locked" },
			{ "an int function's result", "", "g()", "locked" },
			{ "a var function's result", "", "f()", "var" },
			{ "an untyped function's result", "", "u()", "var" },
			{ "arithmetic on a var", "var v = 3;", "v + 1", "var" },
			{ "a ternary with a var arm", "var v = 3;", "true ? v : 4", "var" },
			{ "a ternary of ints", "bool b = true;", "b ? 3 : 4", "locked" },
			{ "a var field", "H h;", "h.a", "var" },
			{ "an int field", "H h;", "h.b", "locked" },
			{ "a var through an int parameter", "var v = 3;", "keep(v)", "locked" },
			{ "an int through a var parameter", "", "hand(3)", "var" },
			{ "a fallback of a var", "var v = null;", "v ?? 3", "var" },
			{ "a swapped array<var>'s element", "array<var> v = [3, 4, 5]; turn(v);", "v[1]", "var" },
			{ "a swapped array<int>'s element", "array<int> v = [3, 4, 5]; turn_ints(v);", "v[1]", "locked" },
			{ "a var stored in an array<int>", "var w = 3; array<int> v; v.push(w);", "v[0]", "locked" },
			{ "a var stored in an array<var>", "var w = 3; array<var> v; v.push(w);", "v[0]", "var" },
			{ "an int stored in an array<var>", "int w = 3; array<var> v; v.push(w);", "v[0]", "var" },
			{ "a local read back from an array<var>", "array<var> v = [3]; int w = v[0];", "w", "locked" },
		};
		test("a_parameter_takes_what_a_local_takes", [this]() {
			for (const row& r : table) {
				const std::string body = std::string(r.declares) + " string r = p(" + r.argument + "); auto q = " + r.argument +
					"; try { q = any(\"s\"); r += \" var\"; } catch (e) { r += \" locked\"; } return r;";
				agree(std::string(r.expected) + " " + r.expected, "string t() { " + body + " } t();", r.name);
			}
		});
		// 400 calls in one loop: the block that runs them gives each the answer the first had
		test("a_hot_loop_answers_as_its_first_pass", [this]() {
			for (const row& r : table) {
				const std::string body = std::string(r.declares) + " int vars = 0; for (int i = 0; i < 400; ++i) { if (p(" + r.argument + ") == \"var\") { ++vars; } } return vars;";
				agree(std::string(r.expected) == "var" ? "400" : "0", "int t() { " + body + " } t();", r.name);
			}
		});

		// one call given 3, an array<var>'s element and a var
		static const char* const exact = "locked var var";
		static const row ways[] = {
			{ "a free function", "", "p(3) + ' ' + p(av[1]) + ' ' + p(w)", exact },
			{ "a method", "", "m.p(3) + ' ' + m.p(av[1]) + ' ' + m.p(w)", exact },
			{ "a static method", "", "M::s(3) + ' ' + M::s(av[1]) + ' ' + M::s(w)", exact },
			{ "a constructor", "", "C(3).r + ' ' + C(av[1]).r + ' ' + C(w).r", exact },
			{ "a constructor through new", "", "(new C(3)).r + ' ' + (new C(av[1])).r + ' ' + (new C(w)).r", exact },
			{ "a constructor beside a reference parameter", "int n = 1;", "B(n, 3).r + ' ' + B(n, av[1]).r + ' ' + B(n, w).r", exact },
			{ "a declared construction", "C a(3); C b(av[1]); C c(w);", "a.r + ' ' + b.r + ' ' + c.r", exact },
			{ "super(...)", "", "D(1).r + ' ' + D(\"x\").r + ' ' + D(true).r", exact },
			{ "this(...)", "", "E(1).r + ' ' + E(\"x\").r + ' ' + E(true).r", exact },
			{ "a lambda", "auto l = [](auto x) { try { x = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };", "l(3) + ' ' + l(av[1]) + ' ' + l(w)", exact },
			{ "an arrow function", "auto l = (auto x) => { try { x = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };", "l(3) + ' ' + l(av[1]) + ' ' + l(w)", exact },
			{ "a :x parameter", "auto l = [](:x) { try { x = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };", "l(3) + ' ' + l(av[1]) + ' ' + l(w)", exact },
			{ "a var holding the function", "var h = p;", "h(3) + ' ' + h(av[1]) + ' ' + h(w)", exact },
			{ "a var holding the class", "var h = C;", "h(3).r + ' ' + h(av[1]).r + ' ' + h(w).r", exact },
			{ "a generic's instance", "", "gp<int>(1, 3) + ' ' + gp<int>(1, av[1]) + ' ' + gp<int>(1, w)", exact },
			{ "a default", "", "d() + ' ' + dv() + ' ' + d(w)", exact },
			{ "a coroutine", "", "co(3).next() + ' ' + co(av[1]).next() + ' ' + co(w).next()", exact },
			{ "a method's coroutine", "", "m.co(3).next() + ' ' + m.co(av[1]).next() + ' ' + m.co(w).next()", exact },
			{ "a coroutine's default", "", "cd().next() + ' ' + cdv().next() + ' ' + cd(w).next()", exact },
			{ "a parameter a reference is taken of", "", "taken(3) + ' ' + taken(av[1]) + ' ' + taken(w)", exact },
			{ "a parameter a lambda captures by reference", "", "caught(3) + ' ' + caught(av[1]) + ' ' + caught(w)", exact },
			{ "a parameter handed to a reference", "", "handed(3) + ' ' + handed(av[1]) + ' ' + handed(w)", exact },
			{ "a parameter advance() writes", "", "advanced(3) + ' ' + advanced(av[1]) + ' ' + advanced(w)", exact },
			{ "a parameter one arm of a store names", "", "either(3) + ' ' + either(av[1]) + ' ' + either(w)", exact },
			{ "a call operator", "", "v(3) + ' ' + v(av[1]) + ' ' + v(w)", exact },
			// a builtin's callback: the container's element type
			{ "for_each", "", "each_int([1]) + each_var(av)", "locked var var " },
			{ "map", "array<int> xs = [1, 2]; array<string> a = array::map(xs, (auto x) => { try { x = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } });"
			         "array<string> b = array::map(av, (auto x) => { try { x = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } });", "a[0] + ' ' + b[0]", "locked var" },
			{ "sort", "string r = \"\"; array<int> xs = [2, 1]; array<var> ys = [2, 1];"
			          "xs.sort([&r](auto a, auto b) { try { a = any(\"s\"); r = \"var\"; } catch (e) { r = \"locked\"; } return false; }); string first = r;"
			          "ys.sort([&r](auto a, auto b) { try { a = any(\"s\"); r = \"var\"; } catch (e) { r = \"locked\"; } return false; });", "first + ' ' + r", "locked var" },
			{ "an index", "string r = \"\"; av.for_each([&r](auto x, auto i) { try { i = any(\"s\"); r = \"var\"; } catch (e) { r = \"locked\"; } });", "r", "locked" },
			{ "a map's entries", "string r = \"\"; map<string, int> a = {\"k\": 1}; map<string, var> b = {\"k\": 1};"
			                     "a.remove_if([&r](auto k, auto x) { try { x = any(\"s\"); r += \"var \"; } catch (e) { r += \"locked \"; } return false; });"
			                     "b.remove_if([&r](auto k, auto x) { try { x = any(\"s\"); r += \"var \"; } catch (e) { r += \"locked \"; } return false; });"
			                     "b.remove_if([&r](auto k, auto x) { try { k = any(1); r += \"var\"; } catch (e) { r += \"locked\"; } return false; });", "r", "locked var locked" },
			// no expression names the argument where the call is made: a var
			{ "an operator", "var o = v;", "(v + 3) + ' ' + (v + av[1]) + ' ' + (v + w) + ' ' + (o + 3) + ' ' + (o + av[1])", "var var var var var" },
			{ "a subscript operator", "var o = v;", "v[3] + ' ' + v[av[1]] + ' ' + o[3]", "var var var" },
			{ "a setter", "V a; a.x = 3; string first = a.r; a.x = av[1]; string second = a.r; a.x = w;", "first + ' ' + second + ' ' + a.r", "var var var" },
			{ "a conversion", "C a = 3; C b = av[1]; C c = w;", "a.r + ' ' + b.r + ' ' + c.r", "var var var" },
			{ "a function handed to a builtin", "array<int> xs = [1]; array<string> a = array::map(xs, p);", "a[0]", "var" },
			// a parallel body's own calls
			{ "a call in a parallel body", "array<string> a = parallel_transform([1, 2], inner);", "a[0]", exact },
		};
		test("every_call_reads_its_argument", [this]() {
			for (const row& r : ways) { agree(r.expected, given(r.declares, r.argument), r.name); }
		});

		test("an_auto_with_no_initializer_takes_its_first_store", [this]() {
			static const row stores[] = {
				{ "a known store", "auto x; x = 3;", "", "locked" },
				{ "an unknown store", "auto x; x = av[1];", "", "var" },
				{ "a var", "auto x; x = w;", "", "var" },
				{ "a known store ahead of an unknown one", "auto x; x = 3; x = av[1];", "", "locked" },
				{ "an unknown store in the other branch", "auto x; if (w == 4) { x = 3; } else { x = av[1]; }", "", "var" },
				{ "the same without braces", "auto x; if (w == 4) x = 3; else x = av[1];", "", "var" },
				{ "an unknown store in a loop", "auto x; for (int i = 0; i < 300; ++i) { x = av[i % 2]; }", "", "var" },
				{ "the known arm of two", "auto x; if (w == 3) { x = 3; } else { x = av[1]; }", "", "locked" },
				{ "two known arms, then an unknown store", "auto x; if (w == 4) { x = 3; } else { x = 4; } x = av[1];", "", "locked" },
				{ "a known store in a block of its own", "auto x; { x = 3; } x = av[1];", "", "locked" },
				{ "a known case of a switch", "auto x; switch (w) { case 3: x = 3; break; default: x = av[1]; }", "", "locked" },
				{ "an unknown default of a switch", "auto x; switch (w) { case 4: x = 3; break; default: x = av[1]; }", "", "var" },
				{ "a known store in a condition", "auto x; if ((x = 3) > 2) { x = av[1]; }", "", "locked" },
				{ "an unknown store in a condition", "auto x; if ((x = av[1]) == 2) { x = 3; }", "", "var" },
				{ "a known store in the first pass", "auto x; for (int i = 0; i < 300; ++i) { if (i == 0) { x = 3; } else { x = av[1]; } }", "", "locked" },
				{ "a lambda's unknown store", "auto x; auto f = [&]() { x = av[1]; }; f(); x = 3;", "", "var" },
				{ "a lambda's known store", "auto x; auto f = [&]() { x = 3; }; f(); x = av[1];", "", "locked" },
				{ "an int field of a var", "var o = H(); auto x; x = o.b;", "", "var" },
				{ "an int field of a var in a loop", "var o = H(); auto x; for (int i = 0; i < 300; ++i) { x = o.b; }", "", "var" },
				{ "??= of an unknown value", "auto x; x ??= av[1];", "", "var" },
				{ "??= of a known value", "auto x; x ??= 3; x = av[1];", "", "locked" },
			};
			for (const row& r : stores) {
				agree(r.expected, given(std::string(r.declares) + " string s = \"\"; try { x = any(\"s\"); s = \"var\"; } catch (e) { s = \"locked\"; }", "s"), r.name);
			}
		});
		// a conditional of two types is their common type wherever it stands (C++), a var and printed text included. Sides that share none: a
		// receiver that takes a var takes the side chosen, and where one type is needed the load refuses it
		test("a_conditional_is_its_sides_common_type", [this]() {
			struct side_row { const char* declares; const char* result; const char* first; const char* second; };
			static const side_row sides[] = {
				{ "", "(c ? 1 : 2.5) / 2", "float 0.5", "float 1.25" },
				{ "", "(c ? i : f) / 2", "float 0.5", "float 1.25" },
				{ "", "(c ? f : i) / 2", "float 1.25", "float 0.5" },
				{ "", "2 / (c ? 1 : 2.5)", "float 2.0", "float 0.8" },
				{ "", "(c ? 1 : 2.5) + 1", "float 2.0", "float 3.5" },
				{ "", "(c ? 1 : 2.5) % 2", "float 1.0", "float 0.5" },
				{ "", "-(c ? 1 : 2.5)", "float -1.0", "float -2.5" },
				{ "", "+(c ? i : f)", "float 1.0", "float 2.5" },
				{ "", "(c ? 1 : 2.5) == 1", "bool true", "bool false" },
				{ "", "(c ? i : f) <=> 1", "int 0", "int 1" },
				{ "", "(c ? -1 : 2.5) * 2", "float -2.0", "float 5.0" },
				{ "", "(c ? i + 2 : f) / 2", "float 1.5", "float 1.25" },
				{ "", "(c ? xs[1] : f) / 5", "float 1.6", "float 0.5" },
				{ "", "(c ? g() : f) / 2", "float 1.5", "float 1.25" },
				{ "H h;", "(c ? h.b : f) / 2", "float 1.5", "float 1.25" },
				{ "", "(c ? (d ? 1 : 2) : 2.5) / 2", "float 0.5", "float 1.25" },
				{ "", "(c ? (d ? 1 : 2.5) : 3) / 2", "float 0.5", "float 1.5" },
				{ "", "(c ? (d ? i : f) : f) / 2", "float 0.5", "float 1.25" },
				{ "var v = 3; v /= (c ? 1 : 2.5);", "v", "float 3.0", "float 1.2" },
				{ "float v = 5; v -= (c ? i : f);", "v", "float 4.0", "float 2.5" },
				{ "array<var> v = [3]; v[0] += (c ? 1 : 2.5);", "v[0]", "float 4.0", "float 5.5" },
				{ "float v = 0; for (int k = 0; k < 400; ++k) { v += (c ? k : f) / 2; }", "v", "float 39900.0", "float 500.0" },
				{ "auto v = (c ? 1 : 2.5) / 2;", "v", "float 0.5", "float 1.25" },
				{ "auto v = [(c ? 1 : 2.5), 2.5];", "v", "array [1.0, 2.5]", "array [2.5, 2.5]" },
				{ "auto v = [[(c ? i : f), 2.5], [3.5]];", "v", "array [[1.0, 2.5], [3.5]]", "array [[2.5, 2.5], [3.5]]" },
				{ "auto v = {\"k\": (c ? 1 : 2.5), \"l\": 2.5};", "v", "map {\"k\": 1.0, \"l\": 2.5}", "map {\"k\": 2.5, \"l\": 2.5}" },
				{ "array<float> v = [(c ? 1 : 2.5), 2.5];", "v", "array [1.0, 2.5]", "array [2.5, 2.5]" },
				{ "V v;", "(v * (c ? 1 : 2.5))", "string float", "string float" },
				{ "", "(c ? 1 : 2.5) | 1", "load: Bitwise", "load: Bitwise" },
				{ "", "~(c ? i : f)", "load: Bitwise NOT", "load: Bitwise NOT" },
				{ "auto v = [(c ? 1 : 2.5), 3];", "v", "load: cannot deduce one type for 'v'", "load: cannot deduce one type for 'v'" },
				{ "", "(c ? 1 : 2.5)", "float 1.0", "float 2.5" },
				{ "", "(c ? i : f)", "float 1.0", "float 2.5" },
				{ "const auto& v = c ? i : f;", "v", "float 1.0", "float 2.5" },
				{ "", "any(c ? i : f)", "float 1.0", "float 2.5" },
				{ "", "kind((c ? 1 : 2.5))", "string float", "string float" },
				{ "", "p(c ? i : f)", "string locked", "string locked" },
				{ "", "`${(c ? 1 : 2.5)}`", "string 1.0", "string 2.5" },
				{ "", "[(c ? 1 : 2.5)]", "array [1.0]", "array [2.5]" },
				{ "auto v; v = c ? 1 : 2.5;", "v", "float 1.0", "float 2.5" },
				{ "string v = \"\"; try { v = `${xs[(c ? 1 : 2.5)]}`; } catch (e) { v = \"raised\"; }", "v", "string raised", "string raised" },
				// a bool, a char, an enum's value and text
				{ "", "(c ? d : 5) + 1", "int 2", "int 6" },
				{ "", "(c ? true : 0)", "int 1", "int 0" },
				{ "", "(c ? 'a' : 1)", "int 97", "int 1" },
				{ "", "(c ? 'a' : 2.5)", "float 97.0", "float 2.5" },
				{ "", "(c ? 'a' : \"bc\").size()", "int 1", "int 2" },
				{ "auto v = c ? 'a' : \"bc\"; v += \"xyz\";", "v", "string axyz", "string bcxyz" },
				{ "", "(c ? Tone::high : 1)", "int 4", "int 1" },
				{ "", "(c ? Tone::high : 2.5)", "float 4.0", "float 2.5" },
				// a class that converts to the number beside it; one the number constructs too converts both ways
				{ "", "(c ? Nine() : 1) + 1", "int 10", "int 2" },
				{ "", "(c ? new Nine() : 1)", "int 9", "int 1" },
				{ "Nine n;", "any(c ? n : i)", "int 9", "int 1" },
				{ "int v = c ? Both(4) : 1;", "v", "int 4", "int 1" },
				{ "Both v = c ? 3 : Both(4);", "v.n", "int 3", "int 4" },
				{ "", "(c ? Both(4) : 1) + 1", "load: a conditional of 'Both' and 'int'", "load: a conditional of 'Both' and 'int'" },
				{ "", "(c ? Nine() : 2.5) + 1", "load: a conditional of 'Nine' and 'float'", "load: a conditional of 'Nine' and 'float'" },
				// two classes are their nearest shared base, and the object keeps its class
				{ "", "(c ? Left() : Right()).who()", "string left", "string right" },
				{ "auto v = c ? Left() : Right(); string first = v.who(); v = Right();", "first + ' ' + v.who()", "string left right", "string right right" },
				{ "auto v = c ? new Left() : new Right(); string first = v.who(); v = new Right();", "first + ' ' + v.who()", "string left right", "string right right" },
				{ "auto v = c ? Base() : (d ? Left() : Right()); string first = v.who(); v = Right();", "first + ' ' + v.who()", "string base right", "string left right" },
				{ "auto v = c ? Left() : Right(); v = Other();", "1", "load: cannot assign 'Other' to 'v' declared 'Base'", "load: cannot assign 'Other' to 'v' declared 'Base'" },
				{ "auto v = c ? Low() : Left(); v = Right();", "1", "load: cannot assign 'Right' to 'v' declared 'Left'", "load: cannot assign 'Right' to 'v' declared 'Left'" },
				// a declared type takes each side as a declaration converts it
				{ "Base v = c ? Left() : Right();", "v.who()", "string left", "string right" },
				{ "bool v = c ? new Left() : false;", "v", "bool true", "bool false" },
				{ "string v = \"no\"; if (c ? new Left() : false) { v = \"yes\"; }", "v", "string yes", "string no" },
				{ "Base v = c ? Left() : Other();", "1", "load: cannot initialize 'v' declared 'Base' with 'Other'", "load: cannot initialize 'v' declared 'Base' with 'Other'" },
				{ "string v = c ? 1 : \"s\";", "v", "load: cannot initialize 'v' declared 'string' with 'int'", "load: cannot initialize 'v' declared 'string' with 'int'" },
				{ "float v = c ? 'a' : 2.5;", "v", "load: cannot initialize 'v' declared 'float' with 'char'", "load: cannot initialize 'v' declared 'float' with 'char'" },
				{ "(c ? i : f) = 3;", "i", "load: cannot bind a reference to a conditional of 'int' and 'float'", "load: cannot bind a reference to a conditional of 'int' and 'float'" },
				// no common type: what takes a var takes the side chosen
				{ "", "(c ? 1 : \"s\")", "int 1", "string s" },
				{ "", "any(c ? 1 : \"s\")", "int 1", "string s" },
				{ "", "`${(c ? 1 : \"s\")}`", "string 1", "string s" },
				{ "", "[(c ? 1 : \"s\")]", "array [1]", "array [\"s\"]" },
				{ "", "(c ? Nine() : \"s\") ?? 1", "Nine Nine", "string s" },
				// a side of no static type, which a test of its type changes nothing about
				{ "var w = 1;", "(c ? w : f) / 2", "int 0", "float 1.25" },
				{ "var w = 1; string v = \"\"; if (reflect::type_of(w) == \"int\") { v = `${(c ? w : f) / 2}`; }", "v", "string 0", "string 1.25" },
			};
			const std::string types = R"(
				enum Tone { low = 3, high }
				class Nine { operator int() { return 9; } string to_string() { return "Nine"; } }
				class Both { int n = 0; Both(int a) { n = a; } operator int() { return n; } }
				class Base { string who() { return "base"; } }
				class Left : Base { override string who() { return "left"; } }
				class Right : Base { override string who() { return "right"; } }
				class Low : Left { override string who() { return "low"; } }
				class Other {}
			)";
			for (const side_row& r : sides) {
				const std::string source = types + "string t(bool c) { int i = 1; float f = 2.5; bool d = true; array<int> xs = [7, 8, 9]; " + std::string(r.declares) +
					" var r = " + r.result + "; return reflect::type_of(r) + ' ' + to_string(r); } ";
				agree(r.first, source + "t(true);", std::string(r.declares) + " " + r.result + ", the first side");
				agree(r.second, source + "t(false);", std::string(r.declares) + " " + r.result + ", the second side");
			}
		});
		test("a_conditional_with_no_common_type_is_refused_where_one_is_needed", [this]() {
			for (const char* use : { "auto v = c ? 1 : \"s\";", "auto v; v = c ? 1 : \"s\";", "const auto& v = c ? 1 : \"s\";", "const auto v = c ? 1 : \"s\";", "static const auto& v = c ? 1 : \"s\";",
			                         "if (const auto& v = c ? 1 : \"s\"; c) {}", "for (const auto& v = c ? 1 : \"s\"; c; c = false) {}",
			                         "auto v = c ? 2 : (c ? 1 : \"s\");", "auto v = [(c ? 1 : \"s\")];",
			                         "kind(c ? 1 : \"s\");", "var v = (c ? 1 : \"s\") + 1;", "bool v = 1 == (c ? 1 : \"s\");", "var v = -(c ? 1 : \"s\");", "var v = 1; v += c ? 1 : \"s\";",
			                         "var v = (c ? 1 : \"s\").size();", "var v = (c ? 1 : \"s\")[0];", "(c ? 1 : \"s\")[0] = 2;", "var v = (c ? 1 : \"s\")(2);" }) {
				agree("load: cannot deduce one type for a conditional of 'int' and 'string': cast one side, or declare a 'var' to take either", "void t(bool c) { " + std::string(use) + " } t(true);", use);
			}
			for (const char* taken : { "auto x", "const auto& x" }) {
				agree("load: cannot deduce one type for a conditional of 'int' and 'string'", std::string("bool c = true; void t(") + taken + " = c ? 1 : \"s\") {} t();", std::string("the default of ") + taken);
			}
			// a const T& takes each side as a T does
			for (const char* side : { "1 : \"s\"", "\"s\" : 1" }) {
				agree("load: cannot initialize 'v' declared 'int&' with 'string'", std::string("bool c = true; const int& v = c ? ") + side + "; v;", side);
			}
			agree("load: cannot initialize 'v' declared 'int&' with 'float'", "bool c = true; const int& v = c ? 1 : 2.5; v;", "a float for a const int&");
			agree("load: cannot initialize 'v' declared 'char&' with 'string': a char takes a string of exactly one character", "const char& v = \"ab\"; v;", "a literal keeps its reason");
			agree("1.0", "bool c = true; const float& v = c ? 1 : 2.5; `${v}`;", "an int for a const float&");
			agree("s", "bool c = false; const var& v = c ? 1 : \"s\"; `${v}`;", "a const var&");
			for (const char* source : { "class T { auto n = c ? 1 : \"s\"; }", "auto f() { return c ? 1 : \"s\"; }", "function f() { return c ? 1 : \"s\"; }", "class T { auto m() { return c ? 1 : \"s\"; } }",
			                            "auto l = []() { return c ? 1 : \"s\"; };", "auto l = () => c ? 1 : \"s\";", "auto l = [x = c ? 1 : \"s\"]() { return x; };" }) {
				agree("load: cannot deduce one type for a conditional of 'int' and 'string'", std::string("bool c = true; ") + source, source);
			}
			agree("1 s 1.0", "bool c = true; var f(bool c) { return c ? 1 : \"s\"; } auto g = [](bool c) -> var { return c ? 1 : \"s\"; }; auto h() { return c ? 1 : 2.5; } `${f(true)} ${g(false)} ${h()}`;", "a var result, and one type");
			// the containers of a range-for convert to no common one: a var takes each one's elements
			for (const char* held : { "string", "float" }) {
				const std::string arrays = std::string("bool c = true; array<int> a = [1]; array<") + held + "> b; int n = 0; ";
				for (const char* loop : { "auto x", "auto& x", "const auto& x" }) {
					agree(std::string("load: cannot deduce one type for a conditional of 'array<int>' and 'array<") + held + ">'", arrays + "for (" + loop + " : c ? a : b) { ++n; } n;", std::string(loop) + " over " + held);
				}
				agree("1", arrays + "for (var x : c ? a : b) { ++n; } n;", std::string("a var over ") + held);
			}
			agree("[5] [2]", "bool c = true; array<int> a = [1]; array<int> b = [2]; for (auto& x : c ? a : b) { x = 5; } `${a} ${b}`;", "one container type");
			for (const char* side : { "1 : \"s\"", "\"s\" : 1" }) {
				agree("load: argument 1 of 'whole': cannot bind 'string' to 'p' declared 'const int&'", std::string("bool c = true; void whole(const int& p) {} whole(c ? ") + side + ");", std::string("a const int& parameter, ") + side);
				agree("load: argument 1 of 'm': cannot bind 'string' to 'p' declared 'const int&'", std::string("bool c = true; class T { void m(const int& p) {} } T t; t.m(c ? ") + side + ");", std::string("a method's, ") + side);
			}
			agree("1.0 s", "bool c = true; string f(const float& p) { return to_string(p); } string g(const var& p) { return to_string(p); } `${f(c ? 1 : 2.5)} ${g(c ? \"s\" : 1)}`;", "a const float& and a const var&");
			agree("7 8 7 null", "class A { int n = 7; } class A1 : A {} class A2 : A { A2() { n = 8; } } bool c = true; int f(const A& p) { return p.n; } string g(const shared_ptr<A>& p) { return p ? to_string(p.n) : \"null\"; }"
			      "`${f(c ? A1() : A2())} ${f(c ? A2() : A1())} ${g(c ? make_shared<A1>() : make_shared<A2>())} ${g(c ? null : make_shared<A2>())}`;", "a const T& of a base, and a handle's");
			agree("load: a conditional of 'array<int>' and 'array<float>'", "bool c = true; array<int> a = [1]; array<float> b = [2.5]; auto v = c ? a : b;", "two typed arrays");
			agree("load: a conditional of 'Tone' and 'Hue'", "enum Tone { low } enum Hue { red } bool c = true; auto v = c ? Tone::low : Hue::red;", "two enums");
			for (const char* named : { "true", "false" }) {
				agree("raised 1 2.5", std::string("string t(bool c) { int i = 1; float f = 2.5; var store = [](var& x) { x = 9; }; string r = \"\"; try { store(c ? i : f); } catch (e) { r = \"raised\"; } return `${r} ${i} ${f}`; } t(") + named + ");",
				      std::string("a reference parameter the load cannot see binds neither side, ") + named);
			}
			agree("s 2", "bool c = false; string t() { [[warn_mode]]; auto v = c ? 1 : \"s\"; string s = v; v = 2; return s + ' ' + to_string(v); } t();", "a warning in a [[warn_mode]] function");
		});
		// a conditional written as a statement converts no side, so it runs no conversion of a class
		test("a_conditional_statement_drops_its_value", [this]() {
			agree("0", "int ran = 0; class Loud { operator int() { ++ran; return 9; } } bool c = true; c ? Loud() : 1; for (int i = 0; i < 2; c ? ++i : Loud()) {} ran;", "a statement and a loop's step");
			agree("9 1", "int ran = 0; class Loud { operator int() { ++ran; return 9; } } bool c = true; var v = c ? Loud() : 1; `${v} ${ran}`;", "a var");
		});
		// what an auto takes from a read through a T& name has the type the same read of a value gives it
		test("a_read_through_a_reference_types_an_auto_as_a_values_does", [this]() {
			struct read_row { const char* read; const char* other; const char* expected; };   // other: a value of another type
			static const read_row reads[] = {
				{ "f.n", "'q' + \"\"", "locked" }, { "f.x", "\"q\"", "locked" }, { "f.b", "\"q\"", "locked" }, { "f.name", "5", "locked" }, { "f.items", "5", "locked" }, { "f.m", "5", "locked" }, { "f.sub", "5", "locked" },
				{ "f.held", "5", "locked" }, { "f.at", "5", "locked" }, { "f.v", "\"q\"", "var" }, { "f.items[0]", "\"q\"", "locked" }, { "f.words[0]", "5", "locked" }, { "f.m[\"k\"]", "\"q\"", "locked" }, { "f.subs[0]", "5", "locked" },
				{ "f.handles[0]", "5", "locked" }, { "f.subs[0].name", "5", "locked" }, { "f.handles[0].num()", "\"q\"", "locked" }, { "f.sub.n", "\"q\"", "locked" }, { "f.held.name", "5", "locked" }, { "f.num()", "\"q\"", "locked" },
				{ "f.text()", "5", "locked" }, { "f.make()", "5", "locked" }, { "f.handle()", "5", "locked" }, { "f.array_of()", "5", "locked" }, { "f.array_of()[0]", "\"q\"", "locked" }, { "f.make().name", "5", "locked" },
				{ "f.number()", "\"q\"", "locked" }, { "f.list()", "5", "locked" }, { "f.list()[0]", "\"q\"", "locked" }, { "f.part().num()", "\"q\"", "locked" }, { "f.any_of()", "\"q\"", "var" }, { "f.items.size()", "\"q\"", "locked" },
				{ "f.m.keys()", "5", "locked" }, { "f.num() + 1", "\"q\"", "locked" }, { "f.v + 1", "\"q\"", "var" }, { "f + f", "5", "locked" }, { "-f", "\"q\"", "locked" }, { "f", "5", "locked" },
				{ "true ? f.num() : 2", "\"q\"", "locked" }, { "(f.num())", "\"q\"", "locked" }, { "f.held ?? f.handle()", "5", "locked" },
			};
			static const char* const ways[][2] = {
				{ "go(F f)", "go(o)" }, { "go(shared_ptr<F> f)", "go(make_shared<F>())" }, { "go(F& f)", "go(o)" }, { "go(const F& f)", "go(o)" }, { "go(F& f)", "go(h)" },
				{ "go(F& g)", "go(o)", }, { "go(array<F>& all)", "go(all)" }, { "go(array<F> all)", "go(all)" }, { "go(array<F>& any_all)", "go(all)" }, { "go(array<F>& ones)", "go(all)" },
			};
			static const char* const opens[] = { "", "", "", "", "", "auto& f = g; ", "for (auto& f : all) { ", "for (auto f : all) { ", "for (F& f : any_all) { ", "auto& f = ones[0]; " };
			static const char* const takes[] = {
				"auto q = @; try { q = any(#); r += \"var \"; } catch (e) { r += \"locked \"; }", "auto q; q = @; try { q = any(#); r += \"var \"; } catch (e) { r += \"locked \"; }", "r += took(@, any(#));",
				"r += T(@, any(#)).r;", "auto l = [q = @](var w) { try { q = w; return \"var \"; } catch (e) { return \"locked \"; } }; r += l(any(#));",
			};
			for (const char* take : takes) {
				for (size_t w = 0; w < std::size(ways); ++w) {
					std::string body, expected;
					for (const read_row& r : reads) {
						body += "{ " + filled(take, r.read, r.other) + " }\n";
						expected += std::string(r.expected) + " ";
					}
					const std::string open = opens[w];
					agree(expected, std::string(referents) + "string " + ways[w][0] + " { string r = \"\"; " + open + body + (open.find('{') != std::string::npos ? "}" : "") + " return r; } F o; shared_ptr<F> h = make_shared<F>(); array<F> all = [F()]; " + ways[w][1] + ";",
					      std::string(take) + ", " + ways[w][0] + " " + open);
				}
			}
		});
		test("a_name_of_a_plain_type_through_a_reference_does_too", [this]() {
			struct named { const char* type; const char* value; const char* read; const char* other; const char* expected; };
			static const named names[] = {
				{ "int", "3", "r", "\"q\"", "locked" }, { "int", "3", "r + 1", "\"q\"", "locked" }, { "float", "2.5", "r * 2", "\"q\"", "locked" }, { "bool", "true", "r", "\"q\"", "locked" }, { "char", "'c'", "r", "[1]", "locked" },
				{ "string", "\"abc\"", "r", "5", "locked" }, { "string", "\"abc\"", "r[0]", "\"zz\"", "locked" }, { "string", "\"abc\"", "r.substr(1)", "5", "locked" }, { "array<int>", "[1, 2]", "r", "5", "locked" },
				{ "array<int>", "[1, 2]", "r.back()", "\"q\"", "locked" }, { "map<string, int>", "{\"a\": 1}", "r.keys()", "5", "locked" }, { "shared_ptr<S>", "make_shared<S>()", "r", "5", "locked" },
				{ "shared_ptr<S>", "make_shared<S>()", "r.num()", "\"q\"", "locked" }, { "Tone", "Tone::low", "r", "\"q\"", "locked" }, { "math::vec2", "math::vec2(1.0, 2.0)", "r", "5", "locked" }, { "var", "3", "r", "\"q\"", "var" },
				{ "array<var>", "[1, 2]", "r[0]", "\"q\"", "var" },
				{ "function<int(int)>", "twice", "r(3)", "\"q\"", "locked" }, { "function<int(int)>", "twice", "r(3) + 1", "\"q\"", "locked" }, { "function<int(int)>", "twice", "true ? r(3) : 2", "\"q\"", "locked" },
				{ "function<array<int>(int)>", "pair", "r(3)[0]", "\"q\"", "locked" }, { "function<array<int>(int)>", "pair", "array::slice(r(3), 0, 1)[0]", "\"q\"", "locked" },
				{ "function<function<int(int)>(int)>", "[](int k) -> function<int(int)> { return twice; }", "r(1)(3)", "\"q\"", "locked" }, { "function<var(int)>", "loose_of", "r(3)", "\"q\"", "var" },
			};
			for (const named& n : names) {
				const std::string t = n.type, take = filled("string s = \"\"; auto q = @; try { q = any(#); s = \"var\"; } catch (e) { s = \"locked\"; } return s;", n.read, n.other);
				for (const std::string& way : { "string go(" + t + " r) { " + take + " } " + t + " o = " + n.value + "; go(o);", "string go(" + t + "& r) { " + take + " } " + t + " o = " + n.value + "; go(o);",
				                                "string go(const " + t + "& r) { " + take + " } " + t + " o = " + n.value + "; go(o);", "string go() { " + t + " o = " + n.value + "; " + t + "& r = o; " + take + " } go();",
				                                "string go() { " + t + " o = " + n.value + "; auto& r = o; " + take + " } go();", "string go() { array<" + t + "> all = [" + n.value + "]; for (auto& r : all) { " + take + " } return \"\"; } go();",
				                                "string go() { array<" + t + "> all = [" + n.value + "]; for (auto r : all) { " + take + " } return \"\"; } go();" }) {
					agree(n.expected, std::string(referents) + way, way);
				}
			}
		});
		test("an_auto_over_a_container_a_reference_reaches_does_too", [this]() {
			for (const char* way : { "F f", "shared_ptr<F> f", "F& f", "const F& f" }) {
				const std::string given = std::string(way).find("ptr") != std::string::npos ? "go(make_shared<F>());" : "F o; go(o);";
				agree("locked locked locked locked locked locked locked var ", std::string(referents) + "string go(" + way + R"() {
					string r = "";
					for (auto x : f.items) { try { x = any("q"); r += "var "; } catch (e) { r += "locked "; } break; }
					for (auto x : f.list()) { try { x = any("q"); r += "var "; } catch (e) { r += "locked "; } break; }
					for (auto [k, x] : f.m) { try { x = any("q"); r += "var "; } catch (e) { r += "locked "; } }
					for (auto& [k, v] : f.m) { auto x = v; try { x = any("q"); r += "var "; } catch (e) { r += "locked "; } }
					for (const auto& [k, v] : f.m) { auto x = k; try { x = any(5); r += "var "; } catch (e) { r += "locked "; } }
					auto [a, b] = f.items; try { a = any("q"); r += "var "; } catch (e) { r += "locked "; }
					auto [c, d] = f.array_of(); try { c = any("q"); r += "var "; } catch (e) { r += "locked "; }
					auto [g, h] = f.loose; try { g = any("q"); r += "var "; } catch (e) { r += "locked "; }
					return r; } )" + given, way);
				// an auto member takes the one type its constructors give it
				agree("Cannot assign string to field 'n' of K (declared int) Cannot assign string to field 'n' of L (declared int)", std::string(referents) + "class K { auto n; K(" + way + ") { n = f.num(); } } class L { auto n; L(" + way + R"() : n(f.num()) {} }
					string go()" + way + R"() { string r = ""; K k(f); L l(f); try { k.n = any("q"); } catch (e) { r = e; } try { l.n = any("q"); } catch (e) { r += " " + to_string(e); } return r; } )" + given, way);
			}
		});
		// array::slice and its kin give an array of their argument's type, which only the T& tells
		test("an_auto_over_an_array_copied_from_what_a_reference_reaches_does_too", [this]() {
			for (const char* way : { "F f", "shared_ptr<F> f", "F& f", "const F& f" }) {
				for (const char* copy : { "array::slice(f.items, 0, 2)", "array::filter(f.items, [](int v) -> bool { return v > 0; })", "array::sort(f.items)", "array::sort(f.items, [](int a, int b) { return a > b; })",
				                          "array::reverse(f.items)", "array::concat(f.items, f.items)", "array::append(f.items, [3])", "array::resize(f.items, 3)", "array::fill(f.items, 3)", "array::slice(f.list(), 0, 2)",
				                          "array::slice(array::reverse(f.items), 0, 2)", "f.items.empty() ? f.items : array::slice(f.items, 0, 2)" }) {
					const std::string given = std::string(way).find("ptr") != std::string::npos ? "go(make_shared<F>());" : "F o; go(o);";
					agree("locked locked locked locked locked locked ", std::string(referents) + "string go(" + way + ") { string r = \"\"; auto s = " + copy + "; { auto x = s[0]; try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } }"
					      " for (auto x : s) { try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } break; } for (auto x : " + copy + ") { try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } break; }"
					      " auto [a, b] = " + copy + "; try { a = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } array<string> z = []; for (int i = 0; i < s.size(); ++i) { z.push(\"\"); }"
					      " parallel_for (auto x, auto& w : " + copy + ", z) { try { x = any(\"q\"); w = \"var \"; } catch (e) { w = \"locked \"; } } r += z[0]; parallel_for (auto& w, auto x : z, " + copy + ") { try { x = any(\"q\"); w = \"var \"; } catch (e) { w = \"locked \"; } } return r + z[0]; } " + given, std::string(copy) + ", " + way);
				}
			}
			for (const char* way : { "F f", "F& f", "const F& f" }) {   // a conditional of two copies, rows that are arrays, a generic's T
				agree("locked locked locked locked int ", std::string(referents) + "string first_of<T>(array<T> xs) { T x = xs[0]; string r = \"\"; try { x = any(\"q\"); r += \"T is var \"; } catch (e) { r += \"int \"; } return r; } string go(" + way + ") { string r = \"\";"
				      " for (auto x : r.empty() ? array::slice(f.items, 0, 2) : array::reverse(f.items)) { try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } break; }"
				      " for (auto [x, y] : array::slice(f.grid, 0, 1)) { try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } } for (auto row : array::reverse(f.grid)) { for (auto x : row) { try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } break; } break; } for (const auto c : array::slice(f.items, 0, 2)) { auto x = c; try { x = any(\"q\"); r += \"var \"; } catch (e) { r += \"locked \"; } break; }"
				      " return r + first_of(array::slice(f.items, 0, 2)); } F o; go(o);", way);
			}
			agree("var", std::string(referents) + "string go(F& f) { auto s = array::slice(f.loose, 0, 1); auto x = s[0]; try { x = any(\"q\"); return \"var\"; } catch (e) { return \"locked\"; } } F o; go(o);", "var elements");
			agree("load: cannot assign 'string' to 'x' declared 'int'", std::string(referents) + "int go(F& f) { auto s = array::slice(f.items, 0, 1); auto x = s[0]; x = \"text\"; return x; } F o; go(o);", "a string into it");
		});
		// map::filter and map::merge give a map of their first argument's type, as array::filter gives an array of its
		test("an_auto_over_a_copied_map_has_the_map_s_type", [this]() {
			static const char* const maps[][5] = {   // type, value, key, the other map of a merge, what the map, a value read from it, one read at once and a loop's give
				{ "map<string, int>", "{\"k\": 1}", "\"k\"", "map<string, int> w = {\"z\": 2};", "locked locked locked locked " }, { "map<int, string>", "{1: \"a\"}", "1", "map<int, string> w = {2: \"b\"};", "locked locked locked locked " },
				{ "map<string, array<int>>", "{\"k\": [1]}", "\"k\"", "map<string, var> w = {\"z\": [2]};", "locked locked locked locked " }, { "map<string, float>", "{\"k\": 1.5}", "\"k\"", "map<string, int> w = {\"z\": 2};", "locked locked locked locked " },
				{ "map<string, var>", "{\"k\": 1}", "\"k\"", "map<string, int> w = {\"z\": 2};", "locked var var var " }, { "var", "{\"k\": 1}", "\"k\"", "map<string, int> w = {\"z\": 2};", "var var var var " },
			};
			const auto tried = [](const std::string& name) { return "try { " + name + " = any(S()); r += \"var \"; } catch (e) { r += \"locked \"; } "; };
			for (const auto& [type, value, key, other, expected] : maps) {
				for (const std::string copy : { "map::filter(m, [](var k, var v) -> bool { return true; })", "map::merge(m, w)", "map::merge(map::filter(m, [](var k, var v) -> bool { return true; }), w)" }) {
					for (const std::string way : { " m", "& m" }) {
						const std::string t = type, at = "[" + std::string(key) + "]";
						agree(expected, std::string(referents) + "string go(" + t + way + ") { string r = \"\"; " + other + " auto q = " + copy + "; auto e = q" + at + "; auto d = " + copy + at + "; " + tried("q") + tried("e") + tried("d") +
						                "for (auto [a, b] : " + copy + ") { " + tried("b") + "break; } return r; } " + t + " o = " + value + "; go(o);", copy + ", " + t + way);
					}
				}
			}
			agree("locked locked ", std::string(referents) + "string go() { string r = \"\"; auto m = {\"k\": 1}; auto q = map::filter(m, [](var k, var v) -> bool { return true; }); auto e = q[\"k\"]; " + tried("q") + tried("e") + "return r; } go();", "of an auto map");
			agree("load: cannot store into 'map<string,int>': expected 'int', got 'string'", std::string(referents) + "int go(map<string, int>& m) { auto q = map::merge(m, m); q[\"k\"] = \"text\"; return 1; } map<string, int> o = {}; go(o);", "another type into its value");
			agree("load: cannot assign 'int' to 'q' declared 'map<string,int>'", std::string(referents) + "int go(map<string, int> m) { auto q = map::merge(m, m); q = 5; return 1; } map<string, int> o = {}; go(o);", "another type into it");
			agree("Cannot store 'float' in map value of type 'int'", std::string(referents) + "string go(map<string, int>& m) { map<string, float> w = {\"z\": 2.5}; try { auto q = map::merge(m, w); return \"merged\"; } catch (e) { return e; } } map<string, int> o = {}; go(o);", "the first map's type holds");
		});
		// a parallel_for's variable names its element as a range-for's does, and its members stay the run time's to find
		test("an_auto_in_a_parallel_for_does_too", [this]() {
			const char* flat = "class F { int n = 2; string name = \"n\"; int num() { return 1; } } ";
			for (const char* loop : { "auto& f", "F& f", "auto f" }) {
				agree("locked locked ", std::string(flat) + "array<F> all = [F(), F()]; array<string> seen = [\"\", \"\"]; parallel_for (" + loop + R"(, string& out : all, seen) { string r = "";
					auto a = f.num(); try { var w = "q"; a = w; r += "var "; } catch (e) { r += "locked "; }
					auto b = f.name; try { var w = 5; b = w; r += "var "; } catch (e) { r += "locked "; }
					out = r; } seen[1];)", loop);
			}
			// as a plain for has it: auto& is the array's class, var& the object's own
			const std::string derived = std::string(flat) + "class G : F { int only() { return 7; } } array<F> all = [G(), G()]; ";
			for (const char* loop : { "for", "parallel_for" }) {
				agree("7", derived + loop + " (var& f : all) { f.n = f.only(); } all[1].n;", "a derived class's own method, " + std::string(loop));
				agree("load: no member 'only' in class 'F'", derived + loop + " (auto& f : all) { f.n = f.only(); } all[1].n;", "the same through auto&, " + std::string(loop));
			}
		});
		test("an_auto_through_a_reference_is_checked_at_load", [this]() {
			for (const char* way : { "F f", "shared_ptr<F> f", "F& f", "const F& f" }) {
				const std::string call = std::string(way).find("ptr") != std::string::npos ? "go(make_shared<F>());" : "F o; go(o);";
				agree("load: cannot assign 'string' to 'c' declared 'int'", std::string(referents) + "string go(" + way + ") { auto c = f.num(); c = \"text\"; return c; } " + call, way);
				agree("text", std::string(referents) + "string go(" + way + ") { var c = f.num(); c = \"text\"; return c; } " + call, std::string("a var, ") + way);
				// a derived class's method that gives another type
				agree("string own int 1", std::string(referents) + "class G : F { override string num() { return \"own\"; } } string go(" + way + ") { auto c = f.num(); return reflect::type_of(c) + ' ' + to_string(c); } string both() { " +
					(call[3] == 'm' ? "return go(make_shared<G>()) + ' ' + go(make_shared<F>()); }" : "G g; F o; return go(g) + ' ' + go(o); }") + " both();", std::string("an override, ") + way);
			}
			// a test of its class changes no declaration, and the narrowed name keeps the class's members
			agree("only 1", std::string(referents) + "class G : F { string only() { return \"only\"; } } string go(F& f) { if (reflect::is_instance_of(f, \"G\")) { auto& g = f; auto s = g.only(); return s + ' ' + to_string(g.num()); } return \"\"; } G o; go(o);", "a narrowed reference");
			// inside a loop and a lambda the checker walks ahead, beside a narrowing one
			agree("locked locked", std::string(referents) + R"(class G : F { string only() { return "only"; } } string go(F& f, var v) {
				string r = ""; for (int i = 0; i < 2; ++i) { auto c = f.num(); if (reflect::is_instance_of(v, "G")) { r = v.only(); } try { c = any("q"); r = "var"; } catch (e) { r = "locked"; } v = i == 0 ? v : null; }
				auto l = [&f](var w) { auto c = f.num(); if (reflect::is_instance_of(w, "G")) { w.only(); } try { c = any("q"); return "var"; } catch (e) { return "locked"; } };
				return r + ' ' + l(v); } F o; go(o, G());)", "a body walked ahead");
			// what a coroutine hands a loop is a var, and so is what takes it
			agree("var", std::string(referents) + "coroutine int count() { yield 1; yield 2; } string go() { string r = \"\"; for (auto x : count()) { auto c = x; try { c = any(\"q\"); r = \"var\"; } catch (e) { r = \"locked\"; } } return r; } go();", "a coroutine's value");
			// no side of a conditional is converted for a type only a reference tells: a var
			agree("int 1 float 2.5", std::string(referents) + "string go(F& f, bool b) { auto c = b ? f.num() : 2.5; string s = reflect::type_of(c) + ' ' + to_string(c); c = \"s\"; return s; } F o; go(o, true) + ' ' + go(o, false);", "two types");
		});
		test("an_init_capture_is_an_auto_local", [this]() {
			agree(exact, given("auto a = [c = 3]() { try { c = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };"
			                   "auto b = [c = av[1]]() { try { c = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };"
			                   "auto d = [c = w]() { try { c = any(\"s\"); return \"var\"; } catch (e) { return \"locked\"; } };", "a() + ' ' + b() + ' ' + d()"), "[c = e]");
		});

		// the parameter is its own value: the argument keeps its value and its type
		test("an_argument_is_not_its_parameter", [this]() {
			agree("3 locked 4", R"(
				void set(auto x) { x = any("s"); }
				string t() {
					array<var> av = [3, 4]; int n = 3; string r = "";
					set(av[1]); set(av[0]);
					r = to_string(av[0]);
					try { set(n); } catch (e) { r += " locked"; }
					return r + " " + to_string(av[1]);
				}
				t();)", "an element and a variable");
			agree("copied 2 gone gone", R"(
				string seen = "";
				class P { int a = 1; P() {} P(const P& o) { a = o.a + 1; seen += "copied "; } ~P() { seen += "gone "; } }
				void take(auto x) { seen += to_string(x.a) + " "; x = 3; }
				void t() { array<var> av = [P()]; seen = ""; take(av[0]); }
				t(); string::trim(seen);)", "one copy, freed by the store");
		});

		test("a_reloaded_function_reads_its_callers_arguments", [this]() {
			for (const auto& [name, make] : engines()) {
				auto e = make();
				(void)e->execute(std::string(prelude) + "string calls() { array<var> av = [1, 2]; var w = 3; return p(3) + ' ' + p(av[1]) + ' ' + p(w); }");
				check_eq(std::string("locked var var"), e->execute("calls();").to_string(), name + " first");
				(void)e->execute("string p(auto x) { try { x = any(\"s\"); return \"VAR\"; } catch (e) { return \"LOCKED\"; } }");
				check_eq(std::string("LOCKED VAR VAR"), e->execute("calls();").to_string(), name + " reloaded");
			}
		});
		test("a_cloned_engine_reads_its_callers_arguments", [this]() {
			for (const auto& [name, make] : engines()) {
				auto e = make();
				(void)e->execute(std::string(prelude) + "string calls() { array<var> av = [1, 2]; var w = 3; auto q = p; return p(3) + ' ' + p(av[1]) + ' ' + p(w) + ' ' + q(av[1]); }");
				const auto twin = e->clone([](engine& target) { jai::stdlib::register_all(target); });
				check_eq(std::string("locked var var var"), twin->execute("calls();").to_string(), name);
			}
		});
		test("a_clone_runs_the_register_code_of_its_source", [this]() {
			using access = jai::detail::engine_access;
			auto e = engine_of(backend_type::vm);
			access::register_vm(*e, true);
			access::register_loops(*e, access::loops::never);
			const auto listing = [](engine& a_engine) {
				std::string found;
				a_engine.disassembly_sink([&found](const std::string& a_text, const std::string&) { if (const size_t at = a_text.find("== reg drain ("); at != std::string::npos) { found = a_text.substr(at); } });
				(void)a_engine.execute("drain(ps, 0.5);");
				a_engine.disassembly_sink({});
				return found;
			};
			(void)e->execute("class P { float hp = 2.0; int n = 1; } array<P> ps = [P(), P()];"
				" float drain(array<P> all, float by) { float t = 0; for (int i = 0; i < 2; ++i) { t += all[i].hp * by + all[i].n; } return t; }");
			const auto twin = e->clone([](engine& target) { jai::stdlib::register_all(target); });
			const std::string source = listing(*e);
			check_true(source.find("MUL_FF") != std::string::npos, "the source runs typed words: " + source);
			check_eq(source, listing(*twin), "the clone's register code");
			check_true(access::register_loops(*twin) == access::loops::never, "the clone's loop setting");
		});
		test("a_hosts_argument_keeps_the_type_it_has", [this]() {
			for (const auto& [name, make] : engines()) {
				auto e = make();
				e->add_function("host_calls", [](std::function<std::string(int64_t)> f) { return f(3); });
				(void)e->execute(prelude);
				check_eq(std::string("locked"), e->get_variable("p").as_function()({ e->make_value(int64_t{3}) }).value().to_string(), name + " from outside");
				check_eq(std::string("locked"), e->execute("host_calls(p);").to_string(), name + " while a script runs");
				check_eq(std::string("var"), e->execute("host_calls((auto x) => V() + 1);").to_string(), name + " and what that callback calls");
			}
		});
	}

private:
	static constexpr const char* prelude = R"(
		var any(var v) { return v; }
		string p(auto x) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
		class H { var a = 3; int b = 3; }
		int g() { return 3; }
		var f() { return 3; }
		function u() { return 3; }
		int keep(int n) { return n; }
		var hand(var n) { return n; }
		void turn(array<var>& a) { for (int i = 0; i < 300; ++i) { var t = a[i % 3]; a[i % 3] = a[(i + 1) % 3]; a[(i + 1) % 3] = t; } }
		void turn_ints(array<int>& a) { for (int i = 0; i < 300; ++i) { var t = a[i % 3]; a[i % 3] = a[(i + 1) % 3]; a[(i + 1) % 3] = t; } }
		array<var> held = [1, 2];
		var loose = 3;
		class M {
			string p(auto x) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
			static string s(auto x) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
			coroutine string co(auto x) { try { x = any("s"); yield "var"; } catch (e) { yield "locked"; } }
		}
		class C { string r = ""; C(auto x) { try { x = any("s"); r = "var"; } catch (e) { r = "locked"; } } }
		class B { string r = ""; B(int& n, auto x) { n += 1; try { x = any("s"); r = "var"; } catch (e) { r = "locked"; } } }
		class D : C { D(int n) : super(3) {} D(string n) : super(held[1]) {} D(bool n) : super(loose) {} }
		class E { string r = ""; E(auto x, auto y) { try { x = any("s"); r = "var"; } catch (e) { r = "locked"; } }
			E(int n) : this(3, 0) {} E(string n) : this(held[1], 0) {} E(bool n) : this(loose, 0) {} }
		class V {
			string r = "";
			string operator+(auto o) { try { o = any("s"); return "var"; } catch (e) { return "locked"; } }
			string operator*(auto o) { return reflect::type_of(o); }
			string operator[](auto o) { try { o = any("s"); return "var"; } catch (e) { return "locked"; } }
			string operator()(auto o) { try { o = any("s"); return "var"; } catch (e) { return "locked"; } }
			void _set_x(auto o) { try { o = any("s"); r = "var"; } catch (e) { r = "locked"; } }
			int _get_x() { return 1; }
		}
		string gp<T>(T n, auto x) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
		string d(auto x = 3) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
		string dv(auto x = held[1]) { try { x = any("s"); return "var"; } catch (e) { return "locked"; } }
		coroutine string co(auto x) { try { x = any("s"); yield "var"; } catch (e) { yield "locked"; } }
		coroutine string cd(auto x = 3) { try { x = any("s"); yield "var"; } catch (e) { yield "locked"; } }
		coroutine string cdv(auto x = held[1]) { try { x = any("s"); yield "var"; } catch (e) { yield "locked"; } }
		string taken(auto x) { auto& r = x; try { r = any("s"); return "var"; } catch (e) { return "locked"; } }
		string caught(auto x) { auto l = [&x]() { x = any("s"); }; try { l(); return "var"; } catch (e) { return "locked"; } }
		void store(var& r) { r = any("s"); }
		string handed(auto x) { try { store(x); return "var"; } catch (e) { return "locked"; } }
		coroutine string texts() { yield "s"; }
		string advanced(auto x) { auto c = texts(); try { c.advance(x); return "var"; } catch (e) { return "locked"; } }
		string either(auto x) { var y = 1; bool first = true; try { (first ? x : y) = any("s"); return "var"; } catch (e) { return "locked"; } }
		string kind(auto x) { return reflect::type_of(x); }
		string inner(int n) { return p(3) + ' ' + p(held[1]) + ' ' + p(hand(n)); }
		string each_int(array<int> xs) { string r = ""; xs.for_each([&r](auto x) { try { x = any("s"); r += "var "; } catch (e) { r += "locked "; } }); return r; }
		string each_var(array<var> xs) { string r = ""; xs.for_each([&r](auto x) { try { x = any("s"); r += "var "; } catch (e) { r += "locked "; } }); return r; }
	)";

	// @: the read, #: a value of another type
	static std::string filled(std::string a_text, const std::string& a_read, const std::string& a_other) {
		for (const auto& [mark, text] : { std::pair<char, const std::string&>{ '@', a_read }, { '#', a_other } }) {
			for (size_t at = a_text.find(mark); at != std::string::npos; at = a_text.find(mark, at + text.size())) { a_text.replace(at, 1, text); }
		}
		return a_text;
	}

	static constexpr const char* referents = R"(
		enum Tone { low = 3, high }
		class S { int n = 1; string name = "s"; int num() { return 1; } }
		class F {
			int n = 2; float x = 1.5; bool b = true; string name = "n"; array<int> items = [1, 2]; array<array<int>> grid = [[1, 2], [3, 4]]; array<string> words = ["a"]; map<string, int> m = {"k": 1}; S sub; shared_ptr<S> held = make_shared<S>();
			array<S> subs = [S()]; array<shared_ptr<S>> handles = [make_shared<S>()]; array<var> loose = [1, "x"]; var v = 1; math::vec2 at = math::vec2(1.0, 2.0);
			int num() { return 1; } string text() { return "t"; } S make() { return S(); } shared_ptr<S> handle() { return held; } array<int> array_of() { return items; }
			int& number() { return n; } array<int>& list() { return items; } S& part() { return sub; } var any_of() { return 1; }
			F operator+(const F& o) { return F(); } int operator-() { return 1; }
		}
		int twice(int a) { return a * 2; } array<int> pair(int a) { return [a, a]; } var loose_of(int a) { return a; }
		string took(auto x, var w) { try { x = w; return "var "; } catch (e) { return "locked "; } }
		class T { string r = ""; T(auto x, var w) { try { x = w; r = "var "; } catch (e) { r = "locked "; } } }
	)";

	static std::string given(const std::string& a_declares, const std::string& a_result) {
		return "string t() { array<var> av = [1, 2]; var w = 3; M m; V v; " + a_declares + " return " + a_result + "; } t();";
	}

	std::string wrongRows;

	// a test lists every row that disagrees, not the first alone
	void test(const std::string& a_name, std::function<void()> a_rows) {
		suite::test(a_name, [this, a_rows] {
			wrongRows.clear();
			a_rows();
			check_eq(std::string(), wrongRows, "every row agrees");
		});
	}

	void agree(const std::string& a_expected, const std::string& a_source, const std::string& a_name) {
		std::map<std::string, std::string> others;
		for (const auto& [name, make] : engines()) {
			std::string seen;
			try {
				seen = make()->execute(std::string(prelude) + a_source).to_string();
			} catch (const std::exception& error) {
				seen = std::string("raised: ") + error.what();
			}
			const bool refused = a_expected.rfind("load: ", 0) == 0 && seen.find("static check failed") != std::string::npos && seen.find(a_expected.substr(6)) != std::string::npos;
			if (!refused && seen != a_expected) { others[seen] += others[seen].empty() ? name : ", " + name; }
		}
		for (const auto& [seen, on] : others) { wrongRows += "\n" + a_name + ": expected " + a_expected + ", got " + seen + " on " + on; }
	}

	using maker = std::function<std::shared_ptr<engine>()>;
	static std::vector<std::pair<std::string, maker>> engines() {
		using access = jai::detail::engine_access;
		std::vector<std::pair<std::string, maker>> result {
			{ "the interpreter", [] { return engine_of(backend_type::interpreter); } },
			{ "the vm", [] { return engine_of(backend_type::vm); } },
			{ "the vm without proofs", [] { auto e = engine_of(backend_type::vm); e->type_proofs(false); return e; } },
			{ "the reference vm", [] { auto e = engine_of(backend_type::vm); e->vm_reference_mode(true); return e; } },
		};
		for (const access::loops place : { access::loops::when_hot, access::loops::never, access::loops::at_once }) {
			result.emplace_back("registers, loops " + std::to_string(static_cast<int>(place)), [place] {
				auto e = engine_of(backend_type::vm);
				access::register_vm(*e, true);
				access::register_loops(*e, place);
				return e;
			});
		}
		return result;
	}
	static std::shared_ptr<engine> engine_of(backend_type a_backend) {
		auto result = make_default_engine();
		result->set_backend(a_backend);
		jai::stdlib::register_all(*result);
		return result;
	}
};

} // namespace jai::foundry::tests

using auto_parameter_tests = jai::foundry::tests::auto_parameter_tests;
FOUNDRY_REGISTER(auto_parameter_tests)
