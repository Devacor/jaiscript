#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include "../case_table.hpp"
#include <string>

namespace jai::foundry::tests {

// An include in a block is its file's text there: the variables are the block's, and a name is declared once in it
class include_in_block_tests : public suite {
public:
	include_in_block_tests() : suite("Include In Blocks") {}

	static script_folder files() {
		script_folder result("include_in_block");
		result.write("n.jai", "int n = 3;\n");
		result.write("value.jai", "int n = 3;\nn;\n");
		result.write("pair.jai", "int before = 0;\nvar [m, n] = [2, 3];\n");
		result.write("through.jai", "include \"n.jai\";\n");
		result.write("own_before.jai", "int n = 4;\ninclude \"n.jai\";\n");
		result.write("own_after.jai", "include \"n.jai\";\nint n = 4;\n");
		result.write("help.jai", "int help(int a) { return a * 2; }\nint n = 3;\n");
		result.write("inline.jai", "inline int n = 5;\n");
		result.write("skip.jai", "var [_, k] = [1, 2];\n");
		result.write("k.jai", "enum K { a, b }\n");
		result.write("wide.jai", "enum K { a, b, c }\n");
		result.write("wrong.jai", "int w = \"s\";\n");
		result.write("wraps.jai", "include \"n.jai\";\nint w = \"s\";\n");
		result.write("wraps_wrong.jai", "include \"wrong.jai\";\nint n = 1;\n");
		result.write("held.jai", "class Held { int v = 3; }\n");
		result.write("self.jai", "if (depth < 3) { ++depth; include \"self.jai\"; }\n");
		result.write("none.jai", "int other = 0;\n");
		result.write("text.jai", "string n = \"s\";\n");
		result.write("reads.jai", "print(n);\n");
		result.write("adds.jai", "n += 1;\nn;\n");
		result.write("writes_text.jai", "n = \"s\";\n");
		result.write("pushes.jai", "n.push(2);\n");
		result.write("takes.jai", "string s = n;\nprint(s);\n");
		result.write("calls.jai", "print(n(3));\n");
		result.write("nest.jai", "if (depth < 3) { ++depth; string q = \"nest.jai\"; include(q); }\n");
		return result;
	}

	void forge_tests() override {
		test("a_name_the_block_declares_is_not_declared_again", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"{ int n = 1; include \"n.jai\"; }", "n.jai:1:5"},
				{"{ int n = 1; include(\"n.jai\"); }", "n.jai:1:5"},
				{"string p = \"n.jai\"; { int n = 1; include(p); }", "n.jai:1:5"},
				{"string p = \"n.jai\"; { string n = \"a\"; include(p); }", "n.jai:1:5"},
				{"string p = \"n.jai\"; { auto [m, n] = [1, 2]; include(p); }", "n.jai:1:5"},
				{"string p = \"pair.jai\"; { int n = 1; include(p); }", "pair.jai:2:5"},
				{"string p = \"n.jai\"; if (true) { int n = 1; include(p); }", "n.jai:1:5"},
				{"string p = \"n.jai\"; for (int i = 0; i < 1; ++i) { int n = i; include(p); }", "n.jai:1:5"},
				{"string p = \"n.jai\"; try { int n = 1; include(p); } catch (e) { throw e; }", "n.jai:1:5"},
				{"void f(string p) { int n = 1; include(p); } f(\"n.jai\");", "n.jai:1:5"},
				{"void f(string p, int n) { include(p); } f(\"n.jai\", 1);", "n.jai:1:5"},
				{"auto f = [](string p, int n) { include(p); }; f(\"n.jai\", 1);", "n.jai:1:5"},
				{"class A { void m(string p) { int n = 1; include(p); } } A a; a.m(\"n.jai\");", "n.jai:1:5"},
				{"void f() { int n = 1; include \"n.jai\"; } f();", "n.jai:1:5"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(got.starts_with("ERROR static check failed:") && got.find(row.second + ": error: redeclaration of 'n' in the same scope") != std::string::npos, got);
			});
		});

		test("a_name_the_block_declares_later_or_twice_is_the_same_error", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::string>{
				"{ include \"n.jai\"; int n = 1; }",
				"string p = \"n.jai\"; { include(p); int n = 1; }",
				"string p = \"n.jai\"; { include(p); auto [m, n] = [1, 2]; }",
				"void f(string p) { include(p); int n = 1; } f(\"n.jai\");",
				"void f() { include \"n.jai\"; int n = 1; } f();",
				"{ include \"n.jai\"; include \"n.jai\"; }",
				"string p = \"n.jai\"; { include(p); include(p); }",
				"void f(string p) { include(p); include(p); } f(\"n.jai\");",
				"void f() { include \"n.jai\"; include \"n.jai\"; } f();",
				"string p = \"n.jai\"; string q = \"pair.jai\"; { include(p); include(q); }",
			}, [&](const std::string& code) {
				const std::string got = f.run(code);
				check_true(got.starts_with("ERROR static check failed:") && got.find(": error: redeclaration of 'n' in the same scope") != std::string::npos, got);
			});
		});

		// an enum's file read into one scope twice is imported instead; at program scope each include runs the file again
		test("an_enums_file_included_twice_in_one_block_is_to_be_imported", [this]() {
			script_folder f = files();
			f.write("k_through.jai", "include \"k.jai\";\n");
			f.write("k_twice.jai", "include \"k.jai\";\ninclude \"k_through.jai\";\n");
			f.write("two.jai", "enum K { a }\nenum K { b }\n");
			f.write("a/k.jai", "enum K { a }\n");
			f.write("b/k.jai", "enum K { a }\n");
			f.write("program.jai", "enum K { a, b }\nclass Q { int v = 3; }\nnamespace ns { class R { int v = 4; } }\nclass G<T> { T v = 5; }\nT twice<T>(T t) { return t + t; }\n");
			f.write("program_through.jai", "include \"program.jai\";\n");
			const std::string refused = ": error: redeclaration of 'K' in the same scope", remedy = "; import 'k.jai', which loads it once, instead of including it again";
			check_each(std::vector<std::string>{
				"{ include \"k.jai\"; include \"k.jai\"; }",
				"{ include \"k.jai\"; include \"k_through.jai\"; }",
				"{ include \"k_twice.jai\"; }",
				"if (true) { include \"k.jai\"; if (true) { print(K::a); } include \"k.jai\"; }",
				"void f() { include \"k.jai\"; include \"k.jai\"; } f();",
				"class A { void m() { include \"k_through.jai\"; include \"k.jai\"; } }",
				"auto l = []() { include \"k.jai\"; include \"k.jai\"; };",
				"[[warn_mode]]; { include \"k.jai\"; include \"k.jai\"; }",
				"string p = \"k.jai\"; { include(p); include(p); }",
				"string p = \"k.jai\"; { include \"k.jai\"; include(p); }",
				"string p = \"k.jai\"; { include(p); include \"k.jai\"; }",
				"string p = \"k_through.jai\"; { include(p); include(p); }",
				"string p = \"k_twice.jai\"; { include(p); }",
				"void f(string p) { include(p); include(p); } f(\"k.jai\");",
				"void f(string p) { include \"k.jai\"; include(p); } f(\"k.jai\");",
				"void f(string p) { include(p); include \"k.jai\"; } f(\"k.jai\");",
				"{ var one = include \"k.jai\"; var two = include \"k.jai\"; }",
			}, [&](const std::string& code) {
				const std::string got = f.run(code);
				check_true(got.starts_with("ERROR static check failed:") && got.find("k.jai:1:6" + refused + remedy) != std::string::npos, got);
			});
			check_each(std::vector<std::pair<std::string, std::string>>{   // two declarations written out, and a variable's
				{"{ enum K { a } enum K { a } }", ":1:21" + refused + " (declared at 1:8)"},
				{"enum K { a }\nenum K { a }", ":2:6" + refused + " (declared at 1:6)"},
				{"{ enum K { a } include \"k.jai\"; }", "k.jai:1:6" + refused},
				{"{ include \"k.jai\"; include \"wide.jai\"; }", "wide.jai:1:6" + refused},
				{"{ include \"two.jai\"; }", "two.jai:2:6" + refused},
				{"string p = \"two.jai\"; { include(p); }", "two.jai:2:6" + refused},
				{"string p = \"k.jai\"; { include(p); p = \"wide.jai\"; include(p); }", "wide.jai:1:6" + refused},
				{"{ include \"a/k.jai\"; include \"b/k.jai\"; }", "k.jai:1:6" + refused},
				{"string p = \"a/k.jai\"; { include(p); p = \"b/k.jai\"; include(p); }", "k.jai:1:6" + refused},
				{"{ include \"n.jai\"; include \"n.jai\"; }", "n.jai:1:5: error: redeclaration of 'n' in the same scope"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(got.find(row.second) != std::string::npos && got.find("import '") == std::string::npos, row.first + "\ngot: " + got);
			});
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"{ import \"k.jai\"; import \"k_through.jai\"; print(K::b); }", "b"},
				{"void f() { import \"k.jai\"; import \"k.jai\"; print(K::b); } f();", "b"},
				{"{ include \"k.jai\"; { include \"k.jai\"; print(K::b); } }", "b"},
				{"include \"program.jai\"; include \"program.jai\"; include \"program_through.jai\"; print(`${K::b} ${Q().v} ${ns::R().v} ${G<int>().v} ${twice(4)}`);", "b 3 4 5 8"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		test("an_include_in_expression_position_declares_there_too", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::string>{
				"string p = \"value.jai\"; { int n = include(p); }",
				"string p = \"value.jai\"; { int n = 1; print(include(p)); }",
				"{ int n = 1; print(include \"value.jai\"); }",
				"string p = \"value.jai\"; { print(include(p) + include(p)); }",
				"void f(string p) { var n = include(p); } f(\"value.jai\");",
			}, [&](const std::string& code) {
				const std::string got = f.run(code);
				check_true(got.find("value.jai:1:5: error: redeclaration of 'n' in the same scope") != std::string::npos, got);
			});
		});

		test("a_file_included_by_the_included_file_stands_in_the_block_too", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::string>{
				"{ int n = 1; include \"through.jai\"; }",
				"{ include \"through.jai\"; include \"n.jai\"; }",
				"string p = \"through.jai\"; { include(p); include(p); }",
				"void f(string p) { int n = 1; include(p); } f(\"through.jai\");",
				"void f(string p) { include(p); int n = 1; } f(\"through.jai\");",
				"{ include \"own_before.jai\"; }",
				"void f(string p) { include(p); } f(\"own_before.jai\");",
			}, [&](const std::string& code) {
				const std::string got = f.run(code);
				check_true(got.find("n.jai:1:5: error: redeclaration of 'n' in the same scope") != std::string::npos, got);
			});
			check_each(std::vector<std::string>{
				"{ include \"own_after.jai\"; }",
				"void f(string p) { include(p); } f(\"own_after.jai\");",
			}, [&](const std::string& code) {
				const std::string got = f.run(code);
				check_true(got.find("own_after.jai:2:5: error: redeclaration of 'n' in the same scope") != std::string::npos, got);
			});
			check_eq(std::string("3 4"), f.run("include \"own_before.jai\"; int a = n; include \"own_after.jai\"; print(`${a} ${n}`);"));   // program scope takes both
		});

		// an inline variable is the program's, whichever form the include has; so is the one statement of a branch or a loop a block
		test("a_file_with_an_inline_variable_is_refused_in_a_block", [this]() {
			const script_folder f = files();
			const std::string path = "string p = \"inline.jai\"; ";
			check_each(std::vector<std::string>{
				"{ include \"inline.jai\"; }",
				"{ include(p); }",
				"void f() { include \"inline.jai\"; } f();",
				"void f(string q) { include(q); } f(p);",
				"auto f = [=]() { include(p); }; f();",
				"if (true) include \"inline.jai\";",
				"if (true) include(p);",
				"if (false) { } else include \"inline.jai\";",
				"for (int i = 0; i < 1; ++i) include \"inline.jai\";",
				"for (int i = 0; i < 1; ++i) include(p);",
				"switch (1) { case 1: include \"inline.jai\"; }",
				"switch (1) { case 1: include(p); }",
			}, [&](const std::string& code) {
				const std::string got = f.run(path + code);
				check_true(got.find("inline.jai:1:1: error: an inline variable is declared at program scope or in a namespace") != std::string::npos, code + ": " + got);
			});
			check_eq(std::string("5"), f.run(path + "include(p); include \"inline.jai\"; print(n);"));
			check_eq(std::string("ran 5"), f.run(path + "try { if (true) include(p); } catch (e) { } include(p); print(\"ran \", n);"));
		});

		test("a_refused_include_is_caught_and_the_file_runs_elsewhere", [this]() {
			const script_folder f = files();
			check_eq(std::string("7\n3"), f.run("void f(string p) { int n = 1; include(p); } int after = 0; try { f(\"n.jai\"); } catch (e) { after = 7; } print(after); { include \"n.jai\"; print(n); }"));
		});

		test("a_blocks_included_variables_are_its_own", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"string p = \"n.jai\"; { include(p); n = n + 1; print(n); } { include(p); print(n); }", "4\n3"},
				{"string p = \"n.jai\"; { int n = 1; { include(p); print(n); } print(n); }", "3\n1"},
				{"string p = \"n.jai\"; { include(p); { include(p); n = 9; } print(n); }", "3"},
				{"string p = \"help.jai\"; { include(p); print(help(n)); }", "6"},
				{"void f(string p) { include(p); print(help(n)); } f(\"help.jai\"); f(\"help.jai\");", "6\n6"},
				{"class A { int n = 7; void m(string p) { include(p); print(`${n} ${this.n}`); } } A a; a.m(\"n.jai\");", "3 7"},
				{"string p = \"skip.jai\"; { var [_, m] = [3, 4]; include(p); print(m + k); }", "6"},
				{"string p = \"n.jai\"; switch (1) { case 1: { include(p); print(n); } }", "3"},
				{"include \"n.jai\"; include \"n.jai\"; print(n);", "3"},
				{"string p = \"n.jai\"; int n = 1; include(p); include(p); print(n);", "3"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		// what the computed include's file declares is found behind the include, in a function as at program scope; where it declares no n the
		// name is the variable outside the block
		test("a_name_behind_a_computed_include_is_the_files_variable_else_the_outer_one", [this]() {
			const script_folder f = files();
			const std::string paths = "string p = \"n.jai\"; string z = \"none.jai\"; string t = \"text.jai\"; string v = \"value.jai\"; ";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"int n = 1; { include(p); print(n); } print(n);", "3\n1"},
				{"int n = 1; { include(z); print(n); n = 5; } print(n);", "1\n5"},
				{"int n = 1; { include(p); n = 5; n += 1; ++n; n++; n *= 2; print(n); } print(n);", "16\n1"},
				{"int n = 1; { include(z); n = 5; n += 1; ++n; n++; n *= 2; print(n); } print(n);", "16\n16"},
				{"int n = 1; { print(n); include(p); { print(n); } } print(n);", "1\n3\n1"},
				{"int n = 1; { { include(p); } print(n); }", "1"},
				{"int n = 1; { include(z); print(n); { include(p); print(n); { include(z); print(n); } } print(n); }", "1\n3\n3\n1"},
				{"int n = 1; { include(p); if (n == 3) { include(z); n += 1; } print(n); for (int i = 0; i < 1; ++i) { include(z); n += i; print(n); } } print(n);", "4\n4\n1"},
				{"int n = 1; { include(p); { int n = 7; { include(z); print(n); } } for (int n = 5; n < 6; ++n) { include(z); print(n); } print(n); }", "7\n5\n3"},
				{"int n = 1; { include(z); int m = 2; { include(z); n += m; m = 6; } print(n, m); } print(n);", "36\n3"},
				{"int n = 1; { auto got = include(v); print(got + n); } print(n);", "6\n1"},
				{"int n = 1; if (n == 1) { include(p); print(n); } else { include(z); print(n); }", "3"},
				{"for (int n = 0; n < 2; ++n) { include(p); print(n); }", "3\n3"},
				{"for (int n = 0; n < 4; ++n) { include(z); ++n; print(n); }", "1\n3"},
				{"for (auto n : [1, 2]) { include(p); print(n); } for (auto n : [1, 2]) { include(z); print(n); }", "3\n3\n1\n2"},
				{"int n = 1; for (int i = 0; i < 2; ++i) { include(p); n += i; print(n); } print(n);", "3\n4\n1"},
				{"int n = 1; int i = 0; while (i++ < 2) { include(z); n += i; } print(n);", "4"},
				{"try { throw 1; } catch (n) { { include(p); print(n); } { include(z); print(n); } }", "3\n1"},
				{"int n = 1; try { include(p); print(n); throw 1; } catch (e) { print(n); }", "3\n1"},
				{"auto [m, n] = [1, 2]; { include(p); print(m + n); } { include(z); print(m + n); }", "4\n3"},
				{"array<int> n = [1]; { include(z); n.push(2); n[0] = 9; for (auto& e : n) { e += 1; } } print(n);", "[10, 3]"},
				{"int m = 1; int& n = m; { include(p); n = 5; } print(m); { include(z); n = 5; } print(m);", "1\n5"},
				{"int n = 1; { include(z); int& r = n; r = 4; print(n); } print(n);", "4\n4"},
				{"int n = 1; { include(z); array<int> r = [0, 0]; parallel_for (int i = 0; i < 2; ++i) { r[i] = n; } print(r); }", "[1, 1]"},
				{"int n = 1; { include(p); array<int> r = [0, 0]; parallel_for (int i = 0; i < 2; ++i) { r[i] = n; } print(r); }", "[3, 3]"},
				{"int n = 1; { include(t); n = \"q\"; string m = n + \"x\"; print(m, n.size(), n == \"q\"); } print(n);", "qx1true\n1"},
				{"const int n = 1; { include(z); n = 5; }", "ERROR cannot assign to const 'n'"},
				{"int n = 1; { include(z); n = \"q\"; }", "ERROR Cannot assign string to 'n' (declared int)"},
			}, [&](const auto& row) {
				for (const std::string& code : {"{ " + row.first + " }", "void f() { " + row.first + " } f();", "auto f = [=]() { " + row.first + " }; f();"}) {
					const std::string got = f.run(paths + code);
					check_true(row.second.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(row.second.substr(6)) != std::string::npos : got == row.second, code + ": " + got);
				}
			});
		});

		test("a_lambda_behind_a_computed_include_takes_the_name_it_finds", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"{ include(p); auto g = [&]() { n += 1; return n; }; print(g(), n); } print(n);", "44\n1|22\n2"},
				{"{ include(p); auto g = [=]() { n += 1; return n; }; print(g(), n); } print(n);", "43\n1|21\n1"},
				{"{ include(p); auto g = [n]() { return n; }; auto h = [&n]() { n = 8; }; h(); print(g(), n); } print(n);", "38\n1|18\n8"},
				{"{ include(p); int k = 5; auto g = [&]() { auto h = [&]() { return n + k; }; return h(); }; print(g()); }", "8|6"},
				{"{ include(p); auto g = () => n; print(g()); }", "3|1"},
				{"auto g = [n](string p) { include(p); return n; }; print(g(p));", "3|1"},
				{"auto g = [=](string p) { { include(p); print(n); } return n; }; print(g(p));", "3\n1|1\n1"},
				{"auto g = [&](string p) { { include(p); n = 6; } return n; }; print(g(p)); print(n);", "1\n1|6\n6"},
				{"auto g = [&](string p) { include(p); auto h = [&]() { return n; }; return h(); }; print(g(p));", "3|1"},
				{"array<function> all = []; for (int i = 0; i < 2; ++i) { include(p); all.push([&]() { return i + n; }); } print(all[0]() + all[1]());", "7|3"},
			}, [&](const auto& row) {
				const size_t cut = row.second.find('|');
				check_eq(row.second.substr(0, cut), f.run("void f(string p) { int n = 1; " + row.first + " } f(\"n.jai\");"), "n.jai");
				check_eq(row.second.substr(cut + 1), f.run("void f(string p) { int n = 1; " + row.first + " } f(\"none.jai\");"), "none.jai");
			});
		});

		// a computed include's file runs in its block: it sees every variable its text would see there, in a function as at program scope
		test("the_file_of_a_computed_include_sees_what_stands_there", [this]() {
			const script_folder f = files();
			const std::string paths = "string r = \"reads.jai\"; string w = \"adds.jai\"; string t = \"writes_text.jai\"; string a = \"pushes.jai\"; ";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"int n = 1; include(r);", "1"},
				{"int n = 1; { include(r); }", "1"},
				{"int n = 1; if (n == 1) include(r);", "1"},
				{"int n = 1; if (n == 1) { include(w); } print(n);", "2"},
				{"int n = 1; include(w); include(r); { { include(w); } } print(n);", "2\n3"},
				{"int n = 1; { include(r); int n = 2; include(r); } print(n);", "1\n2\n1"},
				{"for (int n = 0; n < 2; ++n) include(r);", "0\n1"},
				{"for (int n = 0; n < 4; ++n) { include(w); include(r); }", "1\n3"},
				{"for (auto n : [1, 2]) { include(r); }", "1\n2"},
				{"int n = 1; while (n < 3) { include(w); } print(n);", "3"},
				{"int n = 1; switch (n) { case 1: include(r); }", "1"},
				{"try { throw 1; } catch (n) { include(r); }", "1"},
				{"auto [n, m] = [1, 2]; include(r);", "1"},
				{"const int n = 1; include(r);", "1"},
				{"var n = 1; include(t); string s = n; print(s);", "s"},
				{"int n = 1; include(t);", "ERROR Cannot assign string to 'n' (declared int)"},
				{"auto n = 1; include(t);", "ERROR Cannot assign string to 'n' (declared int)"},
				{"array<int> n = [1]; { include(a); } print(n);", "[1, 2]"},
				{"int n = 1; auto v = include(w); print(v + n);", "4"},
				{"int n = 1; if (include(w) == 2) { print(n); }", "2"},
				{"int n = 1; auto g = [n]() { include(r); }; g();", "1"},
				{"int n = 1; auto g = [&]() { n += 1; include(r); }; g();", "2"},
				{"auto g = (int n) => include(w); print(g(4));", "5"},
				{"auto g = [](int n, string p) { if (n > 0) include(p); }; g(4, r);", "4"},
			}, [&](const auto& row) {
				for (const std::string& code : {"{ " + row.first + " }", "void f() { " + row.first + " } f();", "auto f = [=]() { " + row.first + " }; f();"}) {
					const std::string got = f.run(paths + code);
					check_true(row.second.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(row.second.substr(6)) != std::string::npos : got == row.second, code + ": " + got);
				}
			});
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"void f(int n) { include(\"\" + r); } f(4);", "4"},
				{"void f(int& n) { { include(w); } } int k = 1; f(k); print(k);", "2"},
				{"void f(int n) { if (n > 0) { f(n - 1); include(r); } } f(3);", "1\n2\n3"},
				{"void f() { static int n = 0; include(w); print(n); } f(); f();", "1\n2"},
				{"coroutine int f(int n) { include(w); yield n; { include(w); } yield n; } for (auto v : f(1)) { print(v); }", "2\n3"},
				{"class A { int n = 7; void m() { int n = 1; include(w); print(`${n} ${this.n}`); } } A x; x.m();", "2 7"},
				{"coroutine int f(int n) { { include(w); n += 1; } yield n; yield n + 1; } auto c = f(1); c.next(); auto saved = to_json(c); print(saved.size() > 0, c.next());", "true4"},
				{"class D { string s = \"\"; D(string a) { s = a; } ~D() { print(s); } } void f() { D a(\"a\"); { D b(\"b\"); include(\"\" + \"none.jai\"); D c(\"c\"); } print(\"end\"); } f(); print(\"after\");", "c\nb\nend\na\nafter"},
				{"void f(int n) { include(\"\" + \"n.jai\"); } f(1);", "ERROR redeclaration of 'n' in the same scope"},
			}, [&](const auto& row) {
				const std::string got = f.run(paths + row.first);
				check_true(row.second.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(row.second.substr(6)) != std::string::npos : got == row.second, row.first + ": " + got);
			});
		});

		// the literal form pastes the file's text; the computed one runs it, and means the same
		test("a_computed_include_means_what_the_literal_one_means_there", [this]() {
			const std::string of_class = "class B { int tw(int a) { return a * 100; } } class C : B { int v = 5; static int st = 6; static int sm(int a) { return a + 1; } override int tw(int a) { return a * 2; } ";
			const std::string method = of_class + "void m() { INC } } C c; c.m();", of_static = of_class + "static void m() { INC } } C::m();";
			const std::string in_lambda = of_class + "void m() { auto g = CAPTURES() { INC }; g(); } } C c; c.m();";
			const auto lambda = [&](const std::string& captures) { std::string text = in_lambda; return text.replace(text.find("CAPTURES"), 8, captures); };
			const std::string globals = "int v = 99; int st = 98; int tw(int a) { return 97; } int sm(int a) { return 96; } ";
			const std::string enum_use = "K x = K::a; print(`${x:d}`, x == K::a);", uncaptured = "ERROR lambda capture list does not capture ";
			const std::string nested = "' cannot use enclosing local 'n': a named function captures nothing";
			struct row { std::string program, file, expected; };
			std::vector<row> rows{
				{"enum K { a = 1 } void run() { enum K { a = 99 } INC } run();", enum_use, "99true"},
				{"void run() { enum K { a = 99 } INC } run();", enum_use, "99true"},
				{"{ enum K { a = 99 } INC }", enum_use, "99true"},
				{"enum K { a = 1 } { enum K { a = 99 } { if (true) { INC } } }", enum_use, "99true"},
				{"enum K { a = 1 } { enum K { a = 99 } INC }", "include \"enum_use.jai\";", "99"},
				{"enum K { a = 1 } { enum K { a = 99 } INC }", "int d(K k) { return k + 0; } print(d(K::a));", "99"},
				{"enum K { a = 1 } class C { void m() { enum K { a = 99 } INC } } C c; c.m();", enum_use, "99true"},
				{"enum K { a = 1 } void run() { int K = 5; INC } run();", "print(K);", "5"},
				{"enum K { a = 1 } { int K = 5; INC }", "print(K);", "5"},
				{"int h() { return 1; } void run() { int h() { return 9; } INC } run();", "print(h());", "9"},
				{"int h() { return 1; } { int h() { return 9; } INC }", "print(h());", "9"},
				{"{ INC }", "int g() { return 3; } int h() { return g(); } int f(int n) { return n < 2 ? 1 : n * f(n - 1); } print(h(), f(5));", "3120"},
				{"{ int n = 3; INC }", "int h() { return n; } print(h());", "ERROR nested function 'h" + nested},
				{"int n = 1; void run() { int n = 3; INC } run();", "int h() { return n; } print(h());", "ERROR nested function 'h" + nested},
				{"void run(int n) { INC } run(1);", "void h() { n += 1; } h(); print(n);", "ERROR nested function 'h" + nested},
				{"int n = 1; void run() { int n = 3; INC } run();", "auto h = [&]() { return n; }; auto k = [=]() { return n; }; print(h(), k(), (() => n)());", "333"},
				{"int n = 1; void run() { int n = 3; INC } run();", "print(n < 4, n > 4);", "truefalse"},
				// a lambda or a named function between the variable and the include
				{"int n = 1; void run() { int n = 3; auto g = []() { INC }; g(); } run();", "print(n);", uncaptured + "enclosing local 'n'"},
				{"int n = 1; void run() { int n = 3; auto g = [n]() { INC }; g(); } run();", "print(n);", "3"},
				{"int n = 1; void run() { int n = 3; auto g = [&n]() { INC }; g(); print(n); } run();", "n += 1;", "4"},
				{"int n = 1; void run() { int n = 3; auto g = [&]() { n += 1; INC }; g(); } run();", "print(n);", "4"},
				{"int n = 1; void run() { int n = 3; auto g = [=]() { int k = n; INC }; g(); } run();", "print(n);", "3"},
				{"int h() { return 1; } void run() { int h() { return 9; } auto g = [&]() { h(); INC }; g(); } run();", "print(h());", "9"},
				{"int n = 1; void run() { int n = 3; auto g = [&]() { int n = 4; INC }; g(); } run();", "print(n);", "4"},
				{"int n = 1; void run() { int n = 3; void g() { INC } g(); } run();", "print(n);", "ERROR nested function 'g" + nested},
				{"int n = 1; void run() { int n = 3; void g(int n) { INC } g(6); } run();", "print(n);", "6"},
				// a class's code
				{method, "auto g = []() { return v; }; print(g());", uncaptured + "'this' for member 'v'"},
				{of_class + "void m() { auto g = [&]() { this.v; INC }; g(); } } C c; c.m();", "print(v, tw(1), st);", "526"},
				{of_class + "void m() { auto g = [&]() { tw(1); INC }; g(); } } C c; c.m();", "print(v);", "5"},
				{lambda("[this]"), "print(v, tw(1), st, this.v);", "5265"},
				{lambda("[]"), "print(v);", uncaptured + "'this' for member 'v'"},
				{lambda("[]"), "print(this.v);", uncaptured + "'this'"},
				{lambda("[]"), "auto k = [&]() { return super::tw(1); };", uncaptured + "'this'"},
				{lambda("[]"), "print(st, C::sm(1));", "62"},
				{lambda("[&]"), "print(st, sm(1));", "62"},
				{"class C { private: int v = 5; static int st = 6; int tw(int a) { return a * 2; } public: void m() { INC } } C c; c.m();", "print(v, st, tw(4), this.v);", "5685"},
				{"enum E { a = 1 } class C { enum E { a = 4 } class Z { int q = 8; } void m() { INC } } C c; c.m();", "E e = E::a; Z z; print(`${e:d}`, z.q);", "48"},
				{"class C { int v = 5; C() { INC } } C c; print(c.v);", "v = 8; this.v += 1;", "9"},
				{"class C { int v = 5; ~C() { INC } } { C c; }", "print(v);", "5"},
				{"class O { static int st = 6; class C { int v = 5; void m() { INC } } } O::C c; c.m();", "print(v, st);", "56"},
				{"namespace N { int k = 3; class C { int v = 5; void m() { INC } } } N::C c; c.m();", "print(v, k);", "53"},
				{"class A { int v = 5; int f() { return 3; } } class C : A { void m() { INC } } C c; c.m();", "print(v, f());", "53"},
				{"class C { int v = 5; coroutine int m() { yield 1; INC yield v; } } C c; for (auto x : c.m()) { print(x); }", "v += 1;", "1\n6"},
				{"class C { int v = 5; int m() { return VALUE + 1; } } C c; print(c.m());", "v;", "6"},
			};
			for (const std::string& ahead : {std::string(), globals}) {   // the program's names stand behind the class's
				for (const auto& [file, expected] : std::vector<std::pair<std::string, std::string>>{
					{"print(v, st);", "56"}, {"print(tw(2));", "4"}, {"print(sm(1));", "2"}, {"v = 7; st = 8; print(this.v, C::st);", "78"},
					{"int s = 0; for (int i = 0; i < 3; ++i) { s += v; s += tw(i); } print(s);", "21"}, {"auto g = [&]() { return v + st; }; print(g());", "11"},
					{"auto g = [=]() { return tw(2); }; print(g(), (() => v)());", "45"}, {"int helper(int q) { return tw(q) + sm(q) + st + v; } print(helper(4));", "24"},
					{"print(`${v} ${tw(1)}`);", "5 2"}, {"print(this.v, this.tw(3), super::tw(1));", "56100"}, {"int v = 70; print(v, this.v);", "705"},
					{"include \"field_use.jai\";", "52"},
				}) { rows.push_back({ahead + method, file, expected}); }
				for (const auto& [file, expected] : std::vector<std::pair<std::string, std::string>>{
					{"print(st, sm(1));", "62"}, {"st += 3; print(C::st);", "9"}, {"int helper(int q) { return sm(q) + st; } print(helper(4));", "11"}, {"auto g = [&]() { return st; }; print(g());", "6"},
				}) { rows.push_back({ahead + of_static, file, expected}); }
			}
			const script_folder f = files();
			f.write("enum_use.jai", "K x = K::a; print(`${x:d}`);\n");
			f.write("field_use.jai", "print(v, tw(1));\n");
			std::string off;   // every row that is off, not the first alone
			for (const row& r : rows) {
				f.write("row.jai", r.file + "\n");
				const bool value = r.program.find("VALUE") != std::string::npos;
				for (const std::string& include : {std::string("include(\"row.jai\")"), std::string("include(rowp)"), std::string("include \"row.jai\"")}) {
					if (value && include.back() != ')') { continue; }
					std::string code = "string rowp = \"row.jai\"; " + r.program;
					code.replace(code.find(value ? "VALUE" : "INC"), value ? 5 : 3, value ? include : include + ";");
					const std::string got = f.run(code);
					if (!(r.expected.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(r.expected.substr(6)) != std::string::npos : got == r.expected)) {
						off += "\n" + code + " | " + r.file + " | expected " + r.expected + " | got " + got;
					}
				}
			}
			check_eq(std::string(), off);
		});

		// the checker holds the declarations of the files a program imports, not of the text that runs: a wrong type for a member of a class
		// declared there is refused as a computed file's line runs
		test("a_computed_file_gives_a_member_a_wrong_type", [this]() {
			const script_folder f = files();
			f.write("declares.jai", "class C { int v = 5; void m() { string p = \"row.jai\"; include(p); } }\n");
			const std::string use = " C c; c.m();", computed = "class C { int v = 5; void m() { string p = \"row.jai\"; include(p); } }" + use, literal = "class C { int v = 5; void m() { include \"row.jai\"; } }" + use;
			struct row { std::string file, at_load, at_run; };
			for (const row& r : std::vector<row>{
				{"v = \"x\";", "cannot assign 'string' to field 'v' declared 'int'", "Cannot assign string to field 'v' of C (declared int)"},
				{"this.v = \"x\";", "cannot assign 'string' to field 'v' declared 'int'", "Cannot assign string to field 'v' of C (declared int)"},
				{"string s = v;", "cannot initialize 's' declared 'string' with 'int'", "Cannot initialize 's' (declared string) with int"},
			}) {
				f.write("row.jai", r.file + "\n");
				for (const auto& [code, expected] : std::vector<std::pair<std::string, std::string>>{{literal, r.at_load}, {"import \"declares.jai\";" + use, r.at_load}, {computed, r.at_run}}) {
					const std::string got = f.run(code);
					check_true(got.starts_with("ERROR ") && got.find(expected) != std::string::npos, code + " | " + r.file + " | got " + got);
				}
			}
		});

		// a lambda that captures by default is made before the file is read: what only the file names, it does not hold
		test("a_default_capture_takes_what_the_lambdas_own_code_names", [this]() {
			const script_folder f = files();
			f.write("h.jai", "print(h());\n");
			f.write("v.jai", "print(v);\n");
			f.write("tw.jai", "print(tw(1));\n");
			f.write("this.jai", "print(this.v);\n");
			f.write("p.jai", "print(p);\n");
			const std::string of_class = "class C { int v = 5; int tw(int a) { return a * 2; } void m() { ";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"string r = \"reads.jai\"; int n = 1; void run() { int n = 3; auto g = [&]() { include(r); }; g(); } run();", "n"},
				{"string r = \"reads.jai\"; int n = 1; void run() { int n = 3; auto g = [=]() { include(r); }; g(); } run();", "n"},
				{"string r = \"reads.jai\"; int n = 1; void run() { int n = 3; auto g = () => include(r); g(); } run();", "n"},
				{"string r = \"reads.jai\"; int n = 1; void run() { static int n = 3; auto g = [&]() { include(r); }; g(); } run();", "n"},
				{"string r = \"reads.jai\"; int n = 1; { int n = 3; auto g = [&]() { include(r); }; g(); }", "n"},
				{"string r = \"reads.jai\"; int n = 1; void run() { int n = 3; auto f = [&]() { int k = n; auto g = [&]() { include(r); }; g(); }; f(); } run();", "n"},
				{"string r = \"h.jai\"; int h() { return 1; } void run() { int h() { return 9; } auto g = [&]() { include(r); }; g(); } run();", "h"},
				{"string r = \"v.jai\"; int v = 99; " + of_class + "auto g = [&]() { include(r); }; g(); } } C c; c.m();", "this"},
				{"string r = \"tw.jai\"; int tw(int a) { return 97; } " + of_class + "auto g = [&]() { include(r); }; g(); } } C c; c.m();", "this"},
				{"string r = \"this.jai\"; " + of_class + "auto g = [=]() { include(r); }; g(); } } C c; c.m();", "this"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(got.starts_with("ERROR ") && got.find("the lambda that includes this file does not capture '" + row.second + "'") != std::string::npos, row.first + ": " + got);
			});
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"string p = \"other\"; void run(string p) { auto g = [&]() { auto h = [&]() { include(p); }; h(); }; g(); } run(\"p.jai\");", "p.jai"},
				{"string p = \"other\"; { string p = \"p.jai\"; auto g = [&]() { include(p); }; g(); }", "p.jai"},
				{"string r = \"reads.jai\"; int n = 1; void run() { int n = 3; auto g = [&]() { auto h = [&]() { return n; }; include(r); }; g(); } run();", "3"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		// in a block the file's variables are the block's, and a named function captures nothing; at the top level they are globals
		test("a_files_named_functions_read_its_variables_at_the_top_level_alone", [this]() {
			const std::string held = "ERROR nested function 'h' cannot use enclosing local 'n': a named function captures nothing";
			struct row { std::string file, top, block; };
			const std::vector<row> rows{
				{"int n = 4; int h() { return n; } print(h());", "4", held},
				{"int n = 4; int h() { n += 1; return n; } print(h(), n);", "55", held},
				{"const int n = 4; int h() { return n; } print(h());", "4", held},
				{"auto [n, m] = [4, 5]; int h() { return n; } print(h());", "4", held},
				{"int n = 4; int h() { return (() => n)(); } print(h());", "4", held},
				{"int n = 4; coroutine int h() { yield n; } for (auto x : h()) { print(x); }", "4", held},
				{"int n = 4; int h() { include \"reads.jai\"; return 0; } h();", "4", held},
				{"int n = 4; int h() { string v = \"reads.jai\"; include(v); return 0; } h();", "4", held},
				{"int h() { return n; } int n = 4; print(h());", "4", "ERROR use of undeclared identifier 'n'"},
				{"int n = 4; int h(int n) { return n; } print(h(6));", "6", "6"},
				{"int n = 4; int h() { int n = 5; return n; } print(h(), n);", "54", "54"},
				{"int n = 4; auto g = [&]() { return n; }; auto k = () => n; n = 5; print(g(), k());", "55", "55"},
				{"int n = 4; auto g = []() { return n; }; print(g());", "4", "ERROR lambda capture list does not capture enclosing local 'n'"},
				{"int one() { return 3; } int h() { return one() + 1; } print(h());", "4", "4"},
				{"enum K { a = 4 } int h() { return K::a + 0; } print(h());", "4", "4"},
			};
			const script_folder f = files();
			std::string off;
			for (const row& r : rows) {
				f.write("row.jai", r.file + "\n");
				for (const std::string& place : {std::string("INC"), std::string("{ INC }"), std::string("if (true) INC"), std::string("for (int i = 0; i < 1; ++i) { INC }"), std::string("int n = 1; { INC }"),
				                                 std::string("void run() { INC } run();"), std::string("class C { void m() { INC } } C c; c.m();"), std::string("auto run = []() { INC }; run();")}) {
					if (place.starts_with("int n") && r.file.starts_with("int h() { return n;")) { continue; }
					const std::string& expected = place == "INC" ? r.top : r.block;
					for (const std::string& include : {std::string("include \"row.jai\";"), std::string("include(rowp);")}) {
						std::string code = "string rowp = \"row.jai\"; " + place;
						const std::string got = f.run(code.replace(code.find("INC"), 3, include));
						if (!(expected.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(expected.substr(6)) != std::string::npos : got == expected)) {
							off += "\n" + code + " | " + r.file + " | expected " + expected + " | got " + got;
						}
					}
				}
			}
			check_eq(std::string(), off);
		});

		test("a_function_keeps_its_variables_around_a_computed_include", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"void f(string p, int n) { include(p); print(n); } f(\"none.jai\", 1);", "1"},
				{"void f(string p, int n) { { include(p); print(n); n = 5; } print(n); } f(\"n.jai\", 1); f(\"none.jai\", 1);", "3\n1\n1\n5"},
				{"void f(string p, int& n) { { include(p); n = 5; } } int a = 1; f(\"n.jai\", a); print(a); f(\"none.jai\", a); print(a);", "1\n5"},
				{"int f(string p) { int n = 1; { include(p); return n; } } print(f(\"n.jai\") + f(\"none.jai\"));", "4"},
				{"coroutine int f(string p) { int n = 1; { include(p); yield n; n = 8; yield n; } yield n; } for (auto v : f(\"n.jai\")) { print(v); } for (auto v : f(\"none.jai\")) { print(v); }", "3\n8\n1\n1\n8\n8"},
				{"void f(string p) { static int n = 1; { include(p); n += 1; } print(n); } f(\"none.jai\"); f(\"n.jai\"); f(\"none.jai\");", "2\n2\n3"},
				{"class A { int n = 7; void m(string p) { int n = 1; { include(p); print(`${n} ${this.n}`); } } } A a; a.m(\"n.jai\"); a.m(\"none.jai\");", "3 7\n1 7"},
				{"class A { int v = 1; } void f(string p) { A n; auto h = make_shared<A>(); { include(p); n.v = 5; h->v = 6; h = make_shared<A>(); } print(n.v, h->v); } f(\"none.jai\");", "51"},
				{"class D { int v = 2; ~D() { print(\"gone\"); } } var kept = null; void f(string p) { D n; { include(p); kept = [&]() { return 1; }; print(n.v); } print(\"end\"); } f(\"none.jai\"); print(\"after\");", "2\nend\ngone\nafter"},
				{"class D { int v = 2; ~D() { print(\"gone\"); } } var kept = null; void f(string p) { D n; { include(p); kept = [&]() { return n.v; }; } print(\"end\"); } f(\"none.jai\"); print(\"after\"); kept = null; print(\"let go\");", "end\nafter\ngone\nlet go"},
				{"int n = 2; void f(string p) { { include(p); print(n); n = 4; } print(n); } f(\"n.jai\"); f(\"none.jai\");", "3\n2\n2\n4"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		test("a_loop_includes_a_file_each_turn_braced_or_not", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"string p = \"n.jai\"; int s = 0; for (int i = 0; i < 3; ++i) { include(p); s += n; } print(s);", "9"},
				{"int s = 0; for (int i = 0; i < 3; ++i) { include \"n.jai\"; s += n; } print(s);", "9"},
				{"string p = \"n.jai\"; for (int i = 0; i < 3; ++i) include(p); print(\"ran\");", "ran"},
				{"string p = \"n.jai\"; for (int x : [1, 2]) include(p); print(\"ran\");", "ran"},
				{"string p = \"n.jai\"; for (auto [k, v] : {\"a\": 1, \"b\": 2}) include(p); print(\"ran\");", "ran"},
				{"string p = \"value.jai\"; int s = 0; for (int i = 0; i < 3; ++i) s += include(p); print(s);", "9"},
				{"string p = \"value.jai\"; int s = 0; for (int x : [1, 2]) if (x > 0) s += include(p); print(s);", "6"},
				{"string p = \"n.jai\"; int i = 0; while (i < 2) { ++i; include(p); print(n); }", "3\n3"},
				{"string p = \"n.jai\"; int i = 0; do { include(p); print(n); } while (++i < 2);", "3\n3"},
				{"void f(string p) { int i = 0; while (i++ < 2) include(p); print(i); } f(\"n.jai\");", "3"},
				{"void f(string p) { int s = 0; for (int x : [1, 2]) s += include(p); print(s); } f(\"value.jai\");", "6"},
				{"string p = \"n.jai\"; switch (1) { case 1: int_loop(p); }", "3"},
			}, [&](const auto& row) {
				check_eq(row.second, f.run("void int_loop(string p) { int i = 0; for (; i < 3; ++i) include(p); print(i); } " + row.first));
			});
		});

		test("a_file_included_by_its_path_is_checked_as_the_program_loads", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"if (false) { include \"wrong.jai\"; }", "wrong.jai:1:5: error: cannot initialize 'w'"},
				{"if (false) include(\"wrong.jai\");", "wrong.jai:1:5: error: cannot initialize 'w'"},
				{"switch (1) { case 2: include \"wrong.jai\"; }", "wrong.jai:1:5: error: cannot initialize 'w'"},
				{"void f() { if (false) include \"wrong.jai\"; }", "wrong.jai:1:5: error: cannot initialize 'w'"},
				{"try { include \"wrong.jai\"; } catch (e) { print(\"caught\"); }", "wrong.jai:1:5: error: cannot initialize 'w'"},
				{"if (false) { include \"held.jai\"; }", "held.jai:1:7: error: "},
				{"void f() { if (false) include \"held.jai\"; }", "held.jai:1:7: error: "},
				{"if (false) { int n = 1; include \"n.jai\"; }", "n.jai:1:5: error: redeclaration of 'n' in the same scope"},
				{"int depth = 0; { include \"self.jai\"; }", "include 'self.jai' includes itself or nests too deep"},
				{"{ include \"n.jai\"; print(nn); }", "error: use of undeclared identifier 'nn'"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(got.starts_with("ERROR ") && got.find(row.second) != std::string::npos, got);
			});
			for (const auto& [file, place] : std::vector<std::pair<std::string, std::string>>{{"wraps.jai", "wraps.jai:2:5: error: "}, {"wraps_wrong.jai", "wrong.jai:1:5: error: "}}) {
				for (const std::string& code : {"{ include \"" + file + "\"; }", "string p = \"" + file + "\"; { include(p); }"}) {
					const std::string got = f.run(code);
					check_true(got.find(place + "cannot initialize 'w'") != std::string::npos && got.find("wraps_" + place) == std::string::npos, code + "\ngot: " + got);
				}
			}
			check_eq(std::string("ran"), f.run("string p = \"wrong.jai\"; if (false) { include(p); } print(\"ran\");"), "a computed path is read where it is reached");
			check_eq(std::string("caught"), f.run("string p = \"wrong.jai\"; try { include(p); } catch (e) { print(\"caught\"); }"));
			check_eq(std::string("3"), f.run("int depth = 0; string p = \"nest.jai\"; { include(p); } print(depth);"), "a file includes itself by a computed path");
		});

		test("a_missing_file_is_an_error_where_its_include_runs", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"if (false) { include \"gone.jai\"; } print(\"ran\");", "ran"},
				{"if (false) include \"gone.jai\"; print(\"ran\");", "ran"},
				{"void f(bool b) { if (b) { include \"gone.jai\"; } } f(false); print(\"ran\");", "ran"},
				{"void f(bool b) { if (b) include \"gone.jai\"; } f(false); print(\"ran\");", "ran"},
				{"try { include \"gone.jai\"; } catch (e) { print(e); } print(\"on\");", "Failed to open include file: gone.jai\non"},
				{"try { if (true) include \"gone.jai\"; } catch (e) { print(e); } print(\"on\");", "Failed to open include file: gone.jai\non"},
				{"void f() { try { include \"gone.jai\"; } catch (e) { print(e); } } f(); print(\"on\");", "Failed to open include file: gone.jai\non"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		test("a_loop_runs_the_text_its_program_loaded_and_a_computed_path_reads_the_file_each_turn", [this]() {
			for (const auto& [code, expected] : std::vector<std::pair<std::string, std::string>>{
				{"for (int i = 0; i < 2; ++i) { include \"turn.jai\"; save(); }", "1\n1"},
				{"string p = \"turn.jai\"; for (int i = 0; i < 2; ++i) { include(p); save(); }", "1\n22"},
			}) {
				const script_folder f("include_in_block_turn");
				f.write("turn.jai", "print(1);\n");
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->add_include_path(f.at.string());
				e->add_function("save", [&f]() { f.write("turn.jai", "print(22);\n"); });
				check_eq(expected, printed_output(*e, code), code);
				check_eq(std::string("22\n22"), printed_output(*e, code), "the next load reads the edit: " + code);
			}
		});

		test("a_files_enum_is_the_blocks_own", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"{ include \"k.jai\"; K k = K::b; print(k); print(k + 0); }", "b\n1"},
				{"void f() { include \"k.jai\"; K k = K::b; print(k); print(k + 0); } f();", "b\n1"},
				{"enum K { x, a, b } { include \"k.jai\"; print(K::b + 0); } print(K::b + 0);", "1\n2"},
				{"enum K { x, a, b } void f() { include \"k.jai\"; K k = K::b; print(k + 0); } f(); K k = K::b; print(k + 0);", "1\n2"},
				{"var v = null; { include \"k.jai\"; v = K::b; } { include \"k.jai\"; print(v == K::b); }", "true"},
				{"string p = \"k.jai\"; { include(p); auto k = K::b; print(k); print(K.b + 0); for (auto each : K) { print(each); } }", "b\n1\na\nb"},
				{"string p = \"k.jai\"; { include(p); auto k = K::b; switch (k) { case K::a: print(\"a\"); case K::b: print(\"b\"); } }", "b"},
				{"void f(string p) { include(p); auto k = K::b; print(k); print(K.b + 0); } f(\"k.jai\"); f(\"k.jai\");", "b\n1\nb\n1"},
				{"enum K { x, a, b } string p = \"k.jai\"; { include(p); print(K::b + 0); print(K.b + 0); } print(K::b + 0); K k = K::b; print(k + 0);", "1\n1\n2\n2"},
				{"enum K { x, a, b } void f(string p) { include(p); print(K::b + 0); } f(\"k.jai\"); print(K::b + 0);", "1\n2"},
				{"enum K { a, b } string p = \"wide.jai\"; { include(p); print(K::c); }", "c"},
				{"enum K { x, a, b } string p = \"k.jai\"; { include(p); print(::K::b + 0); }", "2"},
				{"string p = \"k.jai\"; { include(p); print(reflect::type_of(K::b)); }", "{k.jai}.K"},
				{"{ include \"k.jai\"; print(reflect::type_of(K::b)); }", "{k.jai}.K"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });
		});

		// A name a file declares in the block that includes it hides the program's from there on: every kind of name, in every kind of body, with the
		// code compiled before the file is known and after it
		test("a_name_a_computed_file_declares_hides_the_programs_in_its_block_alone", [this]() {
			const script_folder f("include_in_block_nearer");
			f.write("none.jai", "int other = 0;\n");
			f.write("near.jai", "const int G = 91; enum K { p, q, w, z, b } const int S = 92; const int N = 93; const bool B = false;\n");
			f.write("mark.jai", "const int M = ++ticks; enum L { a, b }\n");
			f.write("shared.jai", "const int G = 7; enum K { x, a, b }\n");
			f.write("names.jai", "enum C { S = 80 } enum ns { N = 81 } enum math { pi = 82 }\n");
			f.write("uses.jai", "int use() { int s = 0; for (int i = 0; i < 5; ++i) { s = K::b * 10 + K.b; } return s; }\nint got = use();\n");
			const std::string program =
				"int ticks = 0; import \"mark.jai\"; import \"shared.jai\"; const bool B = true;\n"
				"class C { public: static const int S = 4; int m(string p) { include(p); return READ; } int l(string p) { include(p); int s = 0; for (int i = 0; i < 5; ++i) { s = READ; } return s; } }\n"
				"namespace ns { const int N = 5; enum Q { u = 3 } int m(string p) { include(p); return READ; } int l(string p) { include(p); int s = 0; for (int i = 0; i < 5; ++i) { s = READ; } return s; } }\n"
				"C c;\n";
			const std::string body = "int f(string p) { include(p); return READ; }\n"
				"int l(string p) { include(p); int s = 0; for (int i = 0; i < 5; ++i) { s = READ; } return s; }\n"
				"int t(string p) { int s = 0; for (int i = 0; i < 2; ++i) { s = s * 1000 + READ; include(p); s = s * 1000 + READ; } return s; }\n";
			struct row { std::string read, file, outer, nearer; };
			const auto runs = [&](const row& r, const std::string& call, const std::string& text) {
				std::string source = text, expected;
				for (size_t at; (at = source.find("READ")) != std::string::npos;) { source.replace(at, 4, r.read); }
				for (const std::string& file : {std::string("none.jai"), r.file, std::string("none.jai")}) {
					source += "for (int r = 0; r < 3; ++r) { print(" + call + "(\"" + file + "\")); }\n";
					for (int turn = 0; turn < 3; ++turn) { expected += (expected.empty() ? "" : "\n") + (file == r.file ? r.nearer : r.outer); }
				}
				check_eq(expected, f.run(source), r.read + " by " + call + " beside " + r.file);
			};
			for (const row& r : std::vector<row>{{"G", "near.jai", "7", "91"}, {"K::b", "near.jai", "2", "4"}, {"K.b", "near.jai", "2", "4"}, {"(B ? 1 : 2)", "near.jai", "1", "2"},
			                                     {"::G", "near.jai", "7", "7"}, {"::K::b", "near.jai", "2", "2"}, {"G", "shared.jai", "7", "7"}, {"K::b", "shared.jai", "2", "2"},
			                                     {"C::S", "names.jai", "4", "4"}, {"ns::N", "names.jai", "5", "5"}, {"(math::pi > 3.0 ? 3 : 0)", "names.jai", "3", "3"}, {"ns::Q::u", "near.jai", "3", "3"}}) {
				runs(r, "f", program + body);
				runs(r, "l", program + body);
				const int64_t outer = std::stoll(r.outer), nearer = std::stoll(r.nearer);   // t reads ahead of its include and behind it, twice
				runs({r.read, r.file, std::to_string(outer * 1001001001), std::to_string((outer * 1000 + nearer) * 1000001)}, "t", program + body);
			}
			for (const row& r : std::vector<row>{{"S", "near.jai", "4", "92"}, {"K::b", "near.jai", "2", "4"}, {"C::S", "names.jai", "4", "4"}, {"G", "near.jai", "7", "91"}}) {
				runs(r, "c.m", program);
				runs(r, "c.l", program);
			}
			for (const row& r : std::vector<row>{{"N", "near.jai", "5", "93"}, {"K::b", "near.jai", "2", "4"}, {"Q::u", "near.jai", "3", "3"}, {"G", "near.jai", "7", "91"}}) {
				runs(r, "ns::m", program);
				runs(r, "ns::l", program);
			}
			runs({"got", "near.jai", "22", "44"}, "f", program + "int f(string p) { include(p); include(\"uses\" + \".jai\"); return got; }\n");
			runs({"got", "near.jai", "22", "44"}, "f", program + "int f(string p) { include(p); include \"uses.jai\"; return got; }\n");
			// one file, imported by the program and included in a block: each run's const is its own
			check_eq(std::string("21\n31\n41\n1"), f.run("int ticks = 0; import \"mark.jai\"; int f(string p) { include(p); return M * 10 + L::b; }\nfor (int r = 0; r < 3; ++r) { print(f(\"mark.jai\")); } print(M);"));
			check_eq(std::string("1\n21\n1\n31\n1"), f.run("int ticks = 0; import \"mark.jai\"; int f(string p) { if (p != \"\") { include(p); return M * 10 + L::b; } return M; }\nfor (string p : [\"\", \"mark.jai\", \"\", \"mark.jai\", \"\"]) { print(f(p)); }"));
		});

		// a file's text reads the block's enum as the block does, and one scope declares a name once, whichever text declares it
		test("a_block_and_its_files_declare_and_read_one_enum_of_a_name", [this]() {
			const script_folder f("include_in_block_enum");
			f.write("use.jai", "K x = K::a;");
			f.write("deep.jai", "include \"use.jai\";\n");
			f.write("e.jai", "enum K { a = 1, b = 2 }\n");
			f.write("own.jai", "enum K { a = 7 }\nK y = K::a;\n");
			f.write("fn.jai", "int help(K k) { return k + 0; }\nint h = help(K::a);\n");
			f.write("more.jai", "auto l = [&](K k) { return k == K::a; };\nmap<K, int> m = {K::a: 4};\nstring t = `${K::a:d} ${reflect::type_of(K::a) == \"K\"}`;\n");
			f.write("var.jai", "int K = 6;\n");
			struct row { std::string what, expected, program, code; };
			const std::vector<row> rows = {
				{ "literal include after it", "99 true", "enum K { a = 1 }", "enum K { a = 99 } include \"use.jai\"; print(`${x:d} ${x == K::a}`);" },
				{ "literal include after it, two deep", "99 true", "enum K { a = 1 }", "enum K { a = 99 } include \"deep.jai\"; print(`${x:d} ${x == K::a}`);" },
				{ "no other K", "99 true", "", "enum K { a = 99 } include \"use.jai\"; print(`${x:d} ${x == K::a}`);" },
				{ "in an inner block", "99\n1", "enum K { a = 1 }", "{ enum K { a = 99 } { include \"use.jai\"; print(`${x:d}`); } } include \"use.jai\"; print(`${x:d}`);" },
				{ "the file's own after the block's", "7\n99", "enum K { a = 1 }", "enum K { a = 99 } { include \"own.jai\"; print(`${y:d}`); } print(`${K::a:d}`);" },
				{ "the file's function", "99", "enum K { a = 1 }", "enum K { a = 99 } include \"fn.jai\"; print(h);" },
				{ "the file's lambda, map, text", "true 4 99 false", "enum K { a = 1 }", "enum K { a = 99 } include \"more.jai\"; print(`${l(K::a)} ${m[K::a]} ${t}`);" },
				{ "computed over an int", "ERROR redeclaration of 'K' in the same scope", "", "int K = 5; string p = \"e.jai\"; include(p); print(K);" },
				{ "computed over an int of the block around", "2\n5", "", "int K = 5; string p = \"e.jai\"; { include(p); print(`${K::b:d}`); } print(K);" },
				{ "computed over an enum", "ERROR redeclaration of 'K' in the same scope", "", "enum K { a = 99 } string p = \"e.jai\"; include(p); print(`${K::a:d}`);" },
				{ "computed over an enum of the block around", "99\n99", "", "enum K { a = 99 } string p = \"e.jai\"; { include(p); print(`${K.a:d}`); } print(`${K::a:d}`);" },
				{ "computed twice", "ERROR redeclaration of 'K' in the same scope", "", "string p = \"e.jai\"; include(p); include(p); print(K.a + 0);" },
				{ "computed enum, then a computed variable", "ERROR redeclaration of 'K' in the same scope", "", "string p = \"e.jai\"; include(p); p = \"var.jai\"; include(p); print(K);" },
				{ "computed variable, then a computed enum", "ERROR redeclaration of 'K' in the same scope", "", "string p = \"var.jai\"; include(p); p = \"e.jai\"; include(p); print(K);" },
				{ "computed variable over an enum", "ERROR redeclaration of 'K' in the same scope", "", "enum K { a = 99 } string p = \"var.jai\"; include(p); print(K);" },
				{ "computed enum over a function", "ERROR redeclaration of 'K' in the same scope", "", "int K() { return 4; } string p = \"e.jai\"; include(p); print(K());" },
				{ "computed over the program's", "1", "enum K { a = 5 }", "string p = \"e.jai\"; include(p); print(K.a + 0);" },
			};
			for (const auto& [what, expected, program, code] : rows) {
				for (const std::string& source : { program + " void run() { " + code + " } run();", program + " { " + code + " }" }) {
					const std::string got = f.run(source);
					check_true(expected.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(expected.substr(6)) != std::string::npos : got == expected, what + ": " + got);
				}
			}
			check_eq(std::string("99 true"), f.run("namespace N { enum K { a = 1 } void run() { enum K { a = 99 } include \"use.jai\"; print(`${x:d} ${x == K::a}`); } } N::run();"));
		});

		test("a_files_enum_ends_with_its_block", [this]() {
			const script_folder f = files();
			const std::string hint = "error: unknown type 'K'; for an enum of a file included by a computed path, write auto, or include the file by its literal path";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"{ include \"k.jai\"; } print(K::b);", "error: use of undeclared identifier 'K'"},
				{"if (true) include \"k.jai\"; print(K::b);", "error: use of undeclared identifier 'K'"},
				{"{ if (true) include \"k.jai\"; print(K::b); }", "error: use of undeclared identifier 'K'"},
				{"{ include \"k.jai\"; } K k = 1;", "error: unknown type 'K'"},
				{"void f() { include \"k.jai\"; } f(); print(K::b);", "error: use of undeclared identifier 'K'"},
				{"string p = \"k.jai\"; { include(p); } print(K::b);", "Class 'K' not found"},
				{"void f(string p) { include(p); } f(\"k.jai\"); print(K::b);", "Class 'K' not found"},
				{"string p = \"k.jai\"; { include(p); K k = K::b; }", hint},
				{"void f(string p) { include(p); K k = K::b; } f(\"k.jai\");", hint},
				{"void f(string p) { include(p); array<K> all = [K::b]; } f(\"k.jai\");", hint},
				{"enum K { x, a, b } string p = \"k.jai\"; { include(p); K k = K::b; }", "Cannot initialize 'k' (declared K) with {k.jai}.K"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(got.starts_with("ERROR ") && got.find(row.second) != std::string::npos, got);
			});
		});

		test("enums_of_one_name_in_two_files_blocks_are_two_types", [this]() {
			const script_folder f("include_in_block_units");
			f.write("one.jai", "var first = null;\n{ enum K { a, b } first = K::b; }\n");
			f.write("two.jai", "var second = null;\n{ enum K { c, d } second = K::d; }\n");
			check_eq(std::string("b d {one.jai}.K {two.jai}.K"), f.run("import \"one.jai\"; import \"two.jai\"; print(`${first} ${second} ${reflect::type_of(first)} ${reflect::type_of(second)}`);"));
			f.write("low.jai", "\n\nenum K { a, b }\n");
			check_eq(std::string("3\n1"), f.run("void f() {\n{\nenum K { x, y, a, b } print(K::b + 0); }\n{ include \"low.jai\"; print(K::b + 0); }\n} f();"), "one line and column in the function and in its file");
		});

		// the type is named for the file's base name, {menu.jai}.Kind
		test("enums_of_one_name_in_blocks_of_two_files_of_one_name_have_the_same_members", [this]() {
			const script_folder f("include_in_block_same_name");
			for (const char* folder : {"a", "b", "c"}) { std::filesystem::create_directories(f.at / folder); }
			const auto menu = [&](const std::string& folder, const std::string& variable, const std::string& members, const std::string& value) {
				f.write(folder + "/menu.jai", "var " + variable + " = null;\n{ enum Kind { " + members + " } " + variable + " = Kind::" + value + "; }\n");
			};
			menu("a", "first", "apple, pear", "pear");
			menu("b", "second", "red, green", "green");
			menu("c", "third", "apple, pear", "pear");
			const std::string text = "enum 'Kind' of a block has the type '{menu.jai}.Kind', which a block of another file declares with other members: rename one of the two, or declare it in a namespace (declared at ";
			const auto refused = [&](const std::string& got, const std::string& what) { check_true(got.starts_with("ERROR ") && got.find("menu.jai:2:8: error: " + text) != std::string::npos, what + ": " + got); };
			check_eq(std::string("pear"), f.run("import \"a/menu.jai\"; print(first);"));
			check_eq(std::string("green"), f.run("import \"b/menu.jai\"; print(second);"));
			check_each(std::vector<std::string>{   // the files' cached clean checks stand for no other company
				"import \"a/menu.jai\"; import \"b/menu.jai\"; print(first, second);",
				"include \"a/menu.jai\"; include \"b/menu.jai\"; print(first, second);",
				"import \"a/menu.jai\"; { include \"b/menu.jai\"; print(second); }",
				"import \"a/menu.jai\"; string p = \"b/menu.jai\"; { include(p); print(second); }",
			}, [&](const std::string& code) { refused(f.run(code), code); });
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"import \"a/menu.jai\"; import \"c/menu.jai\"; print(`${first} ${third} ${first == third}`);", "pear pear true"},
				{"{ include \"a/menu.jai\"; print(first); } { include \"b/menu.jai\"; print(second); }", "pear\ngreen"},
			}, [&](const auto& row) { check_eq(row.second, f.run(row.first)); });

			auto one = make_engine();
			one->add_include_path(f.at.string());
			one->execute_file((f.at / "a" / "menu.jai").string());
			std::string got;
			try { one->execute_file((f.at / "b" / "menu.jai").string()); } catch (const std::exception& error) { got = std::string("ERROR ") + error.what(); }
			refused(got, "two files the host runs");
			auto other = make_engine();
			other->execute_file((f.at / "b" / "menu.jai").string());
			check_eq(std::string("green"), printed_output(*other, "print(second);"));

			auto reloads = make_engine();
			reloads->add_include_path(f.at.string());
			check_eq(std::string("pear"), printed_output(*reloads, "import \"a/menu.jai\"; print(first);"));
			menu("a", "first", "apple, pear, plum", "plum");
			check_eq(std::string("plum"), printed_output(*reloads, "import \"a/menu.jai\"; print(first);"), "the file itself changes its members");
			menu("a", "first", "apple, pear", "pear");
			const std::string both = "import \"a/menu.jai\"; import \"c/menu.jai\"; print(`${first} ${third}`);";
			check_eq(std::string("pear pear"), printed_output(*reloads, both));
			menu("a", "first", "apple, pear, quince", "quince");
			menu("c", "third", "apple, pear, quince", "quince");
			check_eq(std::string("quince quince"), printed_output(*reloads, both), "both files change alike");
		});

		// the file is judged by what stands where the include does, whatever an earlier place held
		test("a_file_is_judged_at_each_place_a_computed_include_runs_it", [this]() {
			const script_folder f = files();
			const std::string undeclared = "ERROR reads.jai:1:7: error: use of undeclared identifier 'n'";
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"string p = \"reads.jai\"; try { { include(p); } } catch (e) { print(\"none\"); } { int n = 1; include(p); }", "none\n1"},
				{"string p = \"reads.jai\"; { int n = 1; include(p); } { include(p); }", undeclared},
				{"string p = \"reads.jai\"; void f() { include(p); } { int n = 1; include(p); } f();", undeclared},
				{"string p = \"reads.jai\"; void f(int n) { include(p); } void g(int k) { include(p); } f(3); try { g(3); } catch (e) { print(\"none\"); } f(4);", "3\nnone\n4"},
				{"string p = \"reads.jai\"; for (int i = 0; i < 4; ++i) { try { if (i % 2 == 1) { int n = i; include(p); } else { include(p); } } catch (e) { print(\"none\"); } }", "none\n1\nnone\n3"},
				{"string p = \"reads.jai\"; { int n = 1; import(p); }", undeclared},
				{"string p = \"reads.jai\"; void g() { import(p); } { int n = 1; g(); }", undeclared},
				{"string p = \"takes.jai\"; int n = 10; { string n = \"a\"; include(p); }", "a"},
				{"string p = \"takes.jai\"; int n = 10; { string n = \"a\"; include(p); } { include(p); }", "ERROR takes.jai:1:8: error: cannot initialize 's' declared 'string' with 'int'"},
				{"string p = \"writes_text.jai\"; int n = 10; { string n = \"a\"; include(p); print(n); } print(n);", "s\n10"},
				{"string p = \"writes_text.jai\"; const int n = 10; { string n = \"a\"; include(p); print(n); } print(n);", "s\n10"},
				{"string p = \"writes_text.jai\"; enum n { x } { string n = \"a\"; include(p); print(n); }", "s"},
				{"string p = \"calls.jai\"; int n(int a) { return a; } { auto n = [](int a) { return a * 100; }; include(p); } { include(p); }", "300\n3"},
				{"string p = \"calls.jai\"; int n(string a) { return 1; } { auto n = [](int a) { return a; }; include(p); }", "3"},
				{"string p = \"calls.jai\"; class n { int v; n(int a) { v = a; } } { auto n = [](int a) { return a; }; include(p); }", "3"},
				{"string p = \"reads.jai\"; class C { int n = 4; void m() { include(p); { include(p); } } } C c; c.m();", "4\n4"},
				{"string p = \"reads.jai\"; namespace N { int n = 5; void m() { include(p); } } N::m(); { include(p); }", undeclared},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(row.second.starts_with("ERROR ") ? got.starts_with("ERROR static check failed:") && got.find(row.second.substr(6)) != std::string::npos : got == row.second, got);
			});
		});

		test("a_files_cached_verdict_is_the_one_a_check_gives", [this]() {
			const script_folder f = files();
			const auto run = [&](const std::string& code, bool cache) {
				auto e = make_engine();
				e->jaibite_cache(cache);
				e->add_include_path(f.at.string());
				return printed_output(*e, "string p = \"reads.jai\"; " + code);
			};
			check_each(std::vector<std::string>{
				"include(p);", "import(p);", "{ include(p); }", "{ int n = 1; import(p); }", "void g() { import(p); } { int n = 1; g(); }",
			}, [&](const std::string& code) {
				const std::string judged = run(code, false);
				check_true(judged.find("reads.jai:1:7: error: use of undeclared identifier 'n'") != std::string::npos, judged);
				check_eq(std::string("1"), run("int n = 1; include(p);", true), "leaves a cache that checked clean");
				check_eq(judged, run(code, true));
				check_eq(judged, run(code, true), "and again");
			});
			check_eq(std::string("1"), run("int n = 1; include(p);", true));
		});

		test("a_host_variable_declares_a_files_name_for_its_own_run_alone", [this]() {
			const script_folder f = files();
			const std::string code = "string p = \"reads.jai\"; include(p);";
			for (const bool given_first : {true, false}) {
				auto e = make_engine();
				e->jaibite_cache(true);
				e->add_include_path(f.at.string());
				auto out = std::make_shared<std::ostringstream>();
				const auto given = [&]() {
					e->set_output_stream(out);
					e->execute(code, {{"n", script_value(script_int(4), e.get())}});
					check_eq(std::string("4\n"), out->str());
				};
				if (given_first) { given(); }
				const std::string got = printed_output(*e, code);
				check_true(got.find("reads.jai:1:7: error: use of undeclared identifier 'n'") != std::string::npos, got);
				if (!given_first) { given(); }
			}
		});

		test("a_reload_reads_an_included_file_as_its_place_did", [this]() {
			const script_folder f = files();
			f.write("rate.jai", "int rate() { return 1; }\n");
			auto e = make_engine();
			e->add_include_path(f.at.string());
			check_eq(std::string("1\n1"), printed_output(*e, "import \"rate.jai\"; string p = \"reads.jai\"; { int n = 1; include(p); } print(rate());"));
			f.write("rate.jai", "int rate() { return 100 + 1; }\n");
			check_eq(std::string("101"), printed_output(*e, "import \"rate.jai\"; print(rate());"));
		});

		// C++ gives the one statement of a branch or a loop a scope: what it includes hides an outer name and ends with it
		test("a_branch_or_a_loop_without_braces_is_a_scope", [this]() {
			const script_folder f = files();
			check_each(std::vector<std::pair<std::string, std::string>>{
				{"void f(string p, bool b) { int n = 1; if (b) include(p); else include(p); print(n); } f(\"n.jai\", true); f(\"n.jai\", false);", "1\n1"},
				{"string p = \"n.jai\"; { int n = 1; if (true) include(p); print(n); }", "1"},
				{"int n = 1; if (true) include \"n.jai\"; print(n);", "1"},
				{"string p = \"n.jai\"; int n = 1; if (false) print(0); else include(p); print(n);", "1"},
				{"int n = 1; int i = 0; while (i++ < 2) include \"n.jai\"; print(n);", "1"},
				{"string p = \"n.jai\"; int n = 1; switch (1) { case 1: include(p); include(p); print(n); }", "1"},
				{"int n = 1; switch (1) { case 1: include \"n.jai\"; include \"n.jai\"; print(n); }", "1"},
				{"string p = \"value.jai\"; int s = 0; if (true) s += include(p); print(s);", "3"},
				{"string p = \"n.jai\"; if (true) include(p); print(n);", "ERROR use of undeclared identifier 'n'"},
				{"[[warn_mode]] string p = \"n.jai\"; if (true) include(p); print(n);", "ERROR Undefined variable 'n'"},
				{"if (true) include \"n.jai\"; print(n);", "ERROR use of undeclared identifier 'n'"},
				{"[[warn_mode]]; int i = 0; while (i++ < 2) include \"n.jai\"; print(n);", "ERROR Undefined variable 'n'"},
				{"string p = \"help.jai\"; if (true) include(p); print(help(1));", "ERROR use of undeclared identifier 'help'"},
			}, [&](const auto& row) {
				const std::string got = f.run(row.first);
				check_true(row.second.starts_with("ERROR ") ? got.starts_with("ERROR ") && got.find(row.second.substr(6)) != std::string::npos : got == row.second, got);
			});
		});
	}
};

}
using include_in_block_tests = jai::foundry::tests::include_in_block_tests;
FOUNDRY_REGISTER(include_in_block_tests)
