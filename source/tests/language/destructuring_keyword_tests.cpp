#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace jai::foundry::tests {

// What each keyword of a destructuring declares: `var [a, b]` names are vars, as `var a = e[0];` is; `auto [a, b]` names hold their
// elements' kinds, unless the elements have no static type (an array<var>, a var, a mixed literal), where an auto is a var
class destructuring_keyword_tests : public suite {
public:
	destructuring_keyword_tests() : suite("Destructuring Keywords") {}

	static std::string printed(const std::string& a_code) {
		auto e = make_engine();
		stdlib::register_all(*e);
		return printed_output(*e, a_code);
	}

	void forge_tests() override {
		using case_t = std::pair<const char*, const char*>;

		test("a_var_destructuring_declares_vars_and_an_auto_one_keeps_its_elements_kinds", [this]() {
			const case_t cases[] = {
				{R"(var [a, b] = [1, 2]; a = "text"; print(a, " ", b);)", "text 2"},
				{R"(auto [a, b] = [1, 2]; a = "text"; print(a, " ", b);)", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(const var [a, b] = [1, 2]; print(a + b, " ", reflect::type_of(a));)", "3 int"},
				{R"(const [a, b] = [1, 2]; print(a + b);)", "3"},
				{R"(const auto [a, b] = [1, 2]; print(a + b);)", "3"},
				{R"(var [p, q, r] = [1, 2]; r = "x"; r = 5; print(r);)", "5"},
				{R"(auto [p, q, r] = [1, 2]; r = "x"; r = 5; print(r);)", "ERROR Cannot assign int to 'r' (declared string)"},
				{R"(var [a, b] = [1, 2]; a += 0.5; b *= 1.5; print(a, " ", b);)", "1.5 3.0"},
				{R"(var [a] = [1]; print(reflect::type_of(a)); a = "s"; print(reflect::type_of(a)); a = [1]; print(reflect::type_of(a));)", "int\nstring\narray"},
				{R"(void show(var x) { x = "in"; print(x); } var [a, b] = [1, 2]; show(a); a = [3]; print(a);)", "in\n[3]"},
				{R"(int twice(int x) { return x * 2; } var [a, b] = [1, 2]; print(twice(a)); a = "s"; print(a);)", "2\ns"},
				{R"(var [a, b] = [1, 2]; auto set = [&]() { a = "set"; }; set(); print(a); auto get = [a]() { return a; }; a = 7; print(get(), " ", a);)", "set\nset 7"},
				{R"(var [a, b] = [1, 2]; auto later = [&]() { return a; }; a = "late"; print(later());)", "late"},
				{R"(var [i, n] = [0, 3]; for (; i < n; ++i) {} i = "done"; print(i, n);)", "done3"},
				{R"(var [i] = [0]; while (i < 3) { i += 1; } print(i); i = 1.5; print(i);)", "3\n1.5"},
				{R"(var [s] = [0]; for (int k = 0; k < 4; ++k) { s += k; } s = to_string(s) + "!"; print(s);)", "6!"},
			};
			check_outputs(cases, {}, true);
		});

		test("an_element_or_an_entry_unpacks_as_the_array_it_names", [this]() {
			const case_t cases[] = {
				{R"(auto [a, b] = rows[0]; print(a, b);)", "12"},
				{R"(auto [a, b] = m["k"]; print(a, b);)", "12"},
				{R"(auto [a, b] = rows.back(); print(a, b);)", "3null"},
				{R"(auto [a, b] = m.get("k"); print(a, b);)", "12"},
				{R"(H h; h.g = [[1, 2]]; auto [a, b] = h.g[0]; a = 9; print(a, b, h.g);)", "92[[1, 2]]"},
				{R"(auto [a, b] = (rows[0]); print(a, b);)", "12"},
				{R"(bool c = true; auto [a, b] = c ? rows[0] : rows[1]; print(a, b);)", "12"},
				{R"(auto [a, b] = m["k"] ?? [3, 4]; auto [c, d] = m.get("z") ?? [3, 4]; print(a, b, c, d);)", "1234"},
				{R"(var v = {"k": [1, "x"]}; auto [a, b] = v["k"]; print(a, b);)", "1x"},
				{R"(var y = [[1, 2]]; auto [a, b, c] = y[0]; print(a, b, c);)", "12null"},
				{R"(var [a, b] = rows[0]; a = "text"; print(a, b, rows);)", "text2[[1, 2], [3]]"},
				{R"(const auto [a, b] = rows[0]; print(a, b);)", "12"},
				{R"(void f() { auto [a, b] = rows[0]; a += 5; print(a, b, rows); } f(); auto g = [&]() { auto [a, b] = rows[0]; print(a, b); }; g();)", "62[[1, 2], [3]]\n12"},
				{R"(array<array<P>> ps; ps.push([]); ps[0].push(P(1)); ps[0].push(P(2)); auto [a, b] = ps[0]; a.n = 7; print(ps[0][0].n, a.n, b.n);)", "172"},
				{R"(var y = [1, 3]; auto [a, b] = y[0]; print(a);)", "ERROR Destructuring requires an array on the right-hand side"},
				{R"(auto [a, b] = rows[5]; print(a);)", "ERROR Array index 5 out of bounds for array of size 2"},
			};
			check_outputs(cases, "class P { int n = 0; P() {} P(int a) { n = a; } } class H { array<array<int>> g; } "
			                     "array<array<int>> rows = [[1, 2], [3]]; map<string, array<int>> m = {\"k\": [1, 2]};\n", true);
		});

		test("a_var_destructured_name_behaves_as_a_var_declaration_of_its_element", [this]() {
			// each pair prints alike: the destructuring and the var declarations of its elements
			const std::pair<const char*, const char*> pairs[] = {
				{R"(var [a, b] = [1, "x"]; a = b; b = 2.5; print(a, b, reflect::type_of(a), reflect::type_of(b));)",
				 R"(var s = [1, "x"]; var a = s[0]; var b = s[1]; a = b; b = 2.5; print(a, b, reflect::type_of(a), reflect::type_of(b));)"},
				{R"(array<int> v = [4, 5]; var [a, b] = v; a = "t"; a += "u"; b -= 1; print(a, b);)",
				 R"(array<int> v = [4, 5]; var a = v[0]; var b = v[1]; a = "t"; a += "u"; b -= 1; print(a, b);)"},
				{R"(enum Bits { none = 0, a = 1, b = 2, c = 4 } var [x] = [Bits.b]; print(reflect::type_of(x)); x = "s"; print(x);)",
				 R"(enum Bits { none = 0, a = 1, b = 2, c = 4 } var s = [Bits.b]; var x = s[0]; print(reflect::type_of(x)); x = "s"; print(x);)"},
				{R"(enum Bits { none = 0, a = 1, b = 2, c = 4 } array<Bits> v = [Bits.b]; var [x] = v; x += 1; print(x, " ", reflect::type_of(x));)",
				 R"(enum Bits { none = 0, a = 1, b = 2, c = 4 } array<Bits> v = [Bits.b]; var x = v[0]; x += 1; print(x, " ", reflect::type_of(x));)"},
				{R"(class P { int n = 1; } var [p, q] = [P(), P()]; p.n = 5; p = "gone"; print(p, q.n);)",
				 R"(class P { int n = 1; } var s = [P(), P()]; var p = s[0]; var q = s[1]; p.n = 5; p = "gone"; print(p, q.n);)"},
			};
			std::string failures;
			for (const auto& [destructured, declared] : pairs) {
				const std::string got = printed(destructured), want = printed(declared);
				if (got != want) { failures += std::string(destructured) + "\n  got: " + got + "\n  want: " + want + "\n"; }
			}
			check_true(failures.empty(), failures);
		});

		test("each_destructuring_form_takes_its_keyword", [this]() {
			const case_t cases[] = {
				{R"(for (var [a, b, c] : [[1, 2, 3], [4, 5, 6]]) { a = "t"; print(a, b, c); })", "t23\nt56"},
				{R"(array<array<int>> rows = [[1, 2, 3]]; for (auto [a, b, c] : rows) { a = "t"; print(a); })", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(array<array<int>> rows = [[1, 2, 3]]; for (var [a, b, c] : rows) { a = "t"; print(a, b, c); })", "t23"},
				{R"(for (const var [a, b, c] : [[1, 2, 3]]) { print(a + b + c); })", "6"},
				{R"(for (const [a, b, c] : [[1, 2, 3]]) { print(a + b + c); })", "6"},
				{R"(map<string, int> m = {"a": 1}; for (var [k, v] : m) { v = "t"; print(k, v); })", "at"},
				{R"(for (var [a, b] : [[1, 2]]) { a = "t"; print(a, b); })", "t2"},
				{R"(map<string, int> m = {"a": 1}; for (var& [k, v] : m) { v += 1; } print(m);)", "{\"a\": 2}"},
				{R"(map<string, int> m = {"a": 1}; for (const var [k, v] : m) { print(k, v); })", "a1"},
				{R"(array<int> v = [1, 2]; var& [a, b] = v;)", "ERROR expected variable name"},
				{R"(array<int> v = [1, 2]; auto& [a, b] = v;)", "ERROR expected variable name"},
				{R"(for (var& [a, b, c] : [[1, 2, 3]]) {})", "ERROR a structured binding of 3 names copies an array element's values"},
			};
			check_outputs(cases, {}, true);
		});

		test("an_auto_destructuring_over_elements_without_a_static_type_declares_vars", [this]() {
			const case_t cases[] = {
				{R"(array<var> v = [1, "x"]; auto [a, b] = v; a = "text"; b = 2; print(a, b);)", "text2"},
				{R"(var w = [1, 2]; auto [a, b] = w; a = "text"; print(a, b);)", "text2"},
				{R"(auto [a, b] = [1, "x"]; a = "text"; b = 3; print(a, b);)", "text3"},
				{R"(array<var> rows = [[1, 2, 3]]; for (auto [a, b, c] : rows) { a = "t"; print(a, b, c); })", "t23"},
				{R"(for (auto [a, b, c] : [[1, 2, 3], [4, 5, 6]]) { a = "t"; print(a, b, c); })", "t23\nt56"},
				{R"(var made() { return [1, 2]; } auto [a, b] = made(); a = "t"; print(a, b);)", "t2"},
				{R"(array<var> v = [1, "x"]; const auto [a, b] = v; print(a, b);)", "1x"},
				// the concrete ones keep the lock
				{R"(array<int> v = [1, 2]; auto [a, b] = v; a = "t";)", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(array<int> made() { return [1, 2]; } auto [a, b] = made(); a = "t";)", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(array<string> v = ["x", "y"]; auto [a, b] = v; a = 1;)", "ERROR Cannot assign int to 'a' (declared string)"},
				{R"(auto [a, b] = ["x", "y"]; b = 1;)", "ERROR Cannot assign int to 'b' (declared string)"},
				{R"(void f(array<int>& r) { auto [a, b] = r; a = "t"; } array<int> v = [1, 2]; f(v);)", "ERROR Cannot assign string to 'a' (declared int)"},
			};
			check_outputs(cases, {}, true);
			// an auto [...] over var elements agrees with an auto of one element
			const std::pair<const char*, const char*> pairs[] = {
				{R"(array<var> v = [1, "x"]; auto [a, b] = v; a = "t"; print(a, reflect::type_of(b));)", R"(array<var> v = [1, "x"]; auto a = v[0]; auto b = v[1]; a = "t"; print(a, reflect::type_of(b));)"},
				{R"(var w = [1, 2]; auto [a, b] = w; a = "t"; print(a, b);)", R"(var w = [1, 2]; auto a = w[0]; auto b = w[1]; a = "t"; print(a, b);)"},
			};
			std::string failures;
			for (const auto& [destructured, single] : pairs) {
				const std::string got = printed(destructured), want = printed(single);
				if (got != want) { failures += std::string(destructured) + "\n  got: " + got + "\n  want: " + want + "\n"; }
			}
			check_true(failures.empty(), failures);
		});

		test("a_destructured_var_in_every_scope", [this]() {
			const case_t cases[] = {
				{R"(string f() { var [a, b] = [1, 2]; a = "f"; return a + to_string(b); } print(f());)", "f2"},
				{R"(void f() { auto [a, b] = [1, 2]; a = "f"; } f();)", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(string f() { array<var> v = [1, 2]; auto [a, b] = v; a = "f"; return a; } print(f());)", "f"},
				{R"(class C { string m() { var [a, b] = [1, 2]; a = "m"; return a + to_string(b); } } print(C().m());)", "m2"},
				{R"(class C { void m() { auto [a, b] = [1, 2]; a = "m"; } } C().m();)", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(int s = 0; for (int i = 0; i < 200; ++i) { var [a, b] = [i, 1]; a = "x"; s += b; } print(s);)", "200"},
				{R"(int f() { int s = 0; for (int i = 0; i < 200; ++i) { var [a, b] = [i, 1]; a = "x"; s += b; } return s; } print(f());)", "200"},
				{R"(int f() { int s = 0; for (int i = 0; i < 200; ++i) { for (var [a, b, c] : [[i, 1, 2]]) { a = "x"; s += b; } } return s; } print(f());)", "200"},
				{R"(int f() { int s = 0; for (int i = 0; i < 200; ++i) { auto [a, b] = [i, 1]; s += a + b; } return s; } print(f());)", "20100"},
				{R"(auto run = [](int k) { var [a, b] = [k, 2]; a = "l"; return a + to_string(b); }; print(run(1));)", "l2"},
				{R"(coroutine int gen() { var [a, b] = [1, 2]; yield b; a = "c"; yield a.size(); } auto g = gen(); print(g.next()); print(g.next());)", "2\n1"},
			};
			check_outputs(cases, {}, true);
		});

		test("a_reloaded_function_takes_its_destructurings_new_keyword", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			const std::filesystem::path file = std::filesystem::temp_directory_path() /
				("jai_destructure_reload_" + std::to_string(reinterpret_cast<uintptr_t>(e.get())) + ".jai");
			auto version = [&](const char* a_keyword, const char* a_over) {
				{
					std::ofstream out(file, std::ios::binary | std::ios::trunc);
					out << "string probe() { " << a_over << " " << a_keyword << " [a, b] = v; try { a = \"text\"; } catch (e) { return \"locked\"; } return a; }\n"
					    << "string probe_loop() { string r = \"\"; array<array<int>> rows = [[1, 2, 3]]; for (" << a_keyword
					    << " [a, b, c] : rows) { try { a = \"t\"; r += a; } catch (e) { r += \"locked\"; } } return r; }\n"
					    << "string probe_map() { string r = \"\"; map<string, int> m = {\"a\": 1}; for (" << a_keyword
					    << " [k, v] : m) { try { var t = \"t\"; v = t; r += to_string(v); } catch (e) { r += \"locked\"; } } return r; }\n";
				}
				e->execute_file(file.string());
				return e->execute("probe() + \"|\" + probe_loop() + \"|\" + probe_map();").to_string();
			};
			check_eq(std::string("locked|locked|locked"), version("auto", "array<int> v = [1, 2];"));
			check_eq(std::string("text|t|t"), version("var", "array<int> v = [1, 2];"));
			check_eq(std::string("locked|locked|locked"), version("auto", "array<int> v = [1, 2];"));
			check_eq(std::string("text|locked|locked"), version("auto", "array<var> v = [1, 2];"));
			std::filesystem::remove(file);
		});

		test("a_range_for_auto_binding_holds_its_containers_types", [this]() {
			const case_t cases[] = {
				// a map's key and value types, at load where the checker sees them
				{R"(map<string, int> m = {"a": 1}; for (auto [k, v] : m) { v = "text"; })", "ERROR cannot assign 'string' to 'v' declared 'int'"},
				{R"(map<string, int> m = {"a": 1}; for (auto [k, v] : m) { int n = k; })", "ERROR cannot initialize 'n' declared 'int' with 'string'"},
				{R"(map<string, int> m = {"a": 1}; for (auto [k, v] : m) { var t = "text"; v = t; })", "ERROR Cannot assign string to 'v' (declared int)"},
				{R"(map<string, int> m = {"a": 1, "b": 2}; int s = 0; for (auto [k, v] : m) { v += 10; s += v; } print(s, " ", m);)", "23 {\"a\": 1, \"b\": 2}"},
				{R"(map<string, int> m = {"a": 1}; for (const auto [k, v] : m) { print(k, v + 1); })", "a2"},
				{R"(void f(map<string, float>& m) { for (auto [k, v] : m) { v = 2; print(v); } } map<string, float> m = {"a": 1.5}; f(m);)", "2.0"},
				// a class element's first and second fields
				{R"(class P { int first = 1; string second = "s"; } array<P> ps = [P()]; for (auto [a, b] : ps) { a = "t"; })", "ERROR cannot assign 'string' to 'a' declared 'int'"},
				{R"(class P { int first = 1; string second = "s"; } array<P> ps = [P()]; for (auto [a, b] : ps) { b += "!"; print(a, b); })", "1s!"},
				{R"(class P { var first = 1; var second = "s"; } array<P> ps = [P()]; for (auto [a, b] : ps) { a = "t"; b = 2; print(a, b); })", "t2"},
				// an array element's halves lock at run time (one past a short element binds null, so the checker leaves them open)
				{R"(array<array<int>> rows = [[1, 2]]; for (auto [a, b] : rows) { a = "t"; })", "ERROR Cannot assign string to 'a' (declared int)"},
				{R"(array<array<int>> rows = [[1]]; for (auto [a, b] : rows) { print(a, " ", b); b = 5; print(b); })", "1 null\n5"},
				// no static type: vars
				{R"(map<string, var> m = {"a": 1}; for (auto [k, v] : m) { v = "text"; print(k, v); })", "atext"},
				{R"(map<var, int> m = {}; m[1] = 2; for (auto [k, v] : m) { int c = k; print(c + v); })", "3"},
				{R"(array<var> rows = [[1, 2]]; for (auto [a, b] : rows) { a = "t"; print(a, b); })", "t2"},
				{R"(array<array<var>> rows = [[1, 2]]; for (auto [a, b] : rows) { a = "t"; print(a, b); })", "t2"},
				{R"(var m = {"a": 1}; for (auto [k, v] : m) { v = "text"; print(k, v); })", "atext"},
				{R"(for (auto [a, b] : [[1, 2]]) { a = "t"; print(a, b); })", "t2"},
				// var stays var, references stay references
				{R"(map<string, int> m = {"a": 1}; for (var [k, v] : m) { v = "text"; print(k, v); })", "atext"},
				{R"(map<string, int> m = {"a": 1}; for (auto& [k, v] : m) { v += 1; } print(m);)", "{\"a\": 2}"},
				// every scope
				{R"(int f(map<string, int> m) { int s = 0; for (auto [k, v] : m) { s += v; } return s; } print(f({"a": 1, "b": 2}));)", "3"},
				{R"(class C { map<string, int> m = {"a": 1}; void go() { for (auto [k, v] : m) { var t = "x"; v = t; } } } C().go();)", "ERROR Cannot assign string to 'v' (declared int)"},
				{R"(int f() { map<string, int> m = {"a": 1, "b": 2}; int s = 0; for (int i = 0; i < 100; ++i) { for (auto [k, v] : m) { s += v; } } return s; } print(f());)", "300"},
			};
			check_outputs(cases, {}, true);
		});
	}
};

}

using destructuring_keyword_tests = jai::foundry::tests::destructuring_keyword_tests;
FOUNDRY_REGISTER(destructuring_keyword_tests)
