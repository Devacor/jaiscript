#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <string>

namespace jai::foundry::tests {

// A class or a generic is declared at program scope, in a namespace or in a class, a namespace in one of the first two; none in a block
class class_declaration_scope_tests : public suite {
public:
	class_declaration_scope_tests() : suite("Class Declaration Scope") {}

	static std::string refusal(const std::string& a_kind, const std::string& a_name, const std::string& a_included = {}) {
		return a_kind + " '" + a_name + "' is declared inside a block or a function body: a " + a_kind +
		       (a_kind == "namespace" ? " is declared at program scope or in a namespace" : " is declared at program scope, in a namespace or in a class") +
		       (a_included.empty() ? "" : "; import '" + a_included + "' instead of including it there");
	}

	// a_code's load fails with the listing of one error: the refusal, at a_at ("line:column")
	static void refused(const std::string& a_code, const std::string& a_kind, const std::string& a_name, const std::string& a_at) {
		auto e = make_engine();
		stdlib::register_all(*e);
		const std::string got = printed_output(*e, a_code);
		check_true(got.starts_with("ERROR parse failed:") && got.find(":" + a_at + ": error: " + refusal(a_kind, a_name) + "\n") != std::string::npos, a_code + "\ngot: " + got);
		check_eq(got.find("error: "), got.rfind("error: "), a_code + "\ngot: " + got);
	}

	void forge_tests() override {
		test("a_class_in_a_block_is_a_parse_error", [this]() {
			refused("{ class Q { int v = 1; } }", "class", "Q", "1:9");
			refused("{ nocopy class Q { int v = 1; } Q q; print(q.v); }", "class", "Q", "1:16");
			refused("if (true) { class Q {} }", "class", "Q", "1:19");
			refused("if (false) {} else { class Q {} }", "class", "Q", "1:28");
			refused("for (int i = 0; i < 2; ++i) { class Q { int n = i; } }", "class", "Q", "1:37");
			refused("for (auto x : [1, 2]) { class Q {} }", "class", "Q", "1:31");
			refused("while (false) { class Q {} }", "class", "Q", "1:23");
			refused("do { class Q {} } while (false);", "class", "Q", "1:12");
			refused("switch (1) { case 1: { class Q {} } }", "class", "Q", "1:30");
			refused("try { class Q {} } catch (e) {}", "class", "Q", "1:13");
			refused("try {} catch (e) { class Q {} }", "class", "Q", "1:26");
			refused("{ { class Q {} } }", "class", "Q", "1:11");
			refused("[[warn_mode]] { class Q {} }", "class", "Q", "1:23");
			refused("class B {}\n{ class Q : B { int m() { return 1; } } Q q; print(q.m()); }", "class", "Q", "2:9");
		});

		test("a_class_as_the_one_statement_of_a_branch_or_a_loop_is_the_same_error", [this]() {
			refused("if (true) class Q {}", "class", "Q", "1:17");
			refused("if (false) {} else class Q {}", "class", "Q", "1:26");
			refused("while (false) class Q {}", "class", "Q", "1:21");
			refused("for (int i = 0; i < 1; ++i) nocopy class Q {}", "class", "Q", "1:42");
			refused("int f(int n) { if (n > 0) class Q {} return n; }", "class", "Q", "1:33");
		});

		test("a_class_in_a_function_body_is_a_parse_error", [this]() {
			refused("function f() { class Q { int v = 1; } }\nf();", "class", "Q", "1:22");
			refused("int f(int n) { if (n > 0) { class Q {} } return n; }", "class", "Q", "1:35");
			refused("auto f = []() { class Q {} };", "class", "Q", "1:23");
			refused("class A { void m() { class Q {} } }", "class", "Q", "1:28");
			refused("class A { A() { class Q {} } }", "class", "Q", "1:23");
			refused("namespace n { void f() { class Q {} } }", "class", "Q", "1:32");
		});

		test("a_generic_in_a_block_is_a_parse_error", [this]() {
			refused("{ T twice<T>(T a) { return a + a; } print(twice(4)); }", "generic", "twice", "1:5");
			refused("{ class Box<T> { T v; } Box<int> b; print(b.v); }", "generic", "Box", "1:9");
			refused("for (int i = 0; i < 2; ++i) { class Box<T> { T v; } }", "generic", "Box", "1:37");
			refused("void g() { T same<T>(T x) { return x; } same(1); }", "generic", "same", "1:14");
			refused("void g() { class Box<T> { T v; } }", "generic", "Box", "1:18");
			refused("try { T same<T>(T x) { return x; } } catch (e) {}", "generic", "same", "1:9");
		});

		test("a_namespace_in_a_block_is_a_parse_error", [this]() {
			refused("{ namespace ns { int k = 1; } }", "namespace", "ns", "1:13");
			refused("{ namespace ns { int k = 1; } print(ns::k); }", "namespace", "ns", "1:13");
			refused("{ namespace ns {} }", "namespace", "ns", "1:13");
			refused("{ namespace a::b { int k = 1; } }", "namespace", "a::b", "1:13");
			refused("if (true) namespace ns { int k = 1; }", "namespace", "ns", "1:21");
			refused("for (int i = 0; i < 2; ++i) { namespace ns { int k = i; } }", "namespace", "ns", "1:41");
			refused("switch (1) { case 1: namespace ns { int k = 1; } }", "namespace", "ns", "1:32");
			refused("void f() { namespace ns { int k = 1; } }\nf();", "namespace", "ns", "1:22");
			refused("auto f = []() { namespace ns { int k = 1; } };", "namespace", "ns", "1:27");
			refused("class A { void m() { namespace ns { int k = 1; } } }", "namespace", "ns", "1:32");
			refused("namespace n { void f() { namespace ns { int k = 1; } } }", "namespace", "ns", "1:36");
		});

		test("every_class_in_a_block_is_named", [this]() {
			auto e = make_engine();
			const std::string got = printed_output(*e, "{ class A {} class B {} T c<T>(T x) { return x; } }");
			for (const auto& text : {refusal("class", "A"), refusal("class", "B"), refusal("generic", "c")}) {
				check_true(got.find(text) != std::string::npos, text + "\ngot: " + got);
			}
		});

		test("the_places_a_class_and_a_generic_have", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"class Q { int v = 3; } T twice<T>(T a) { return a + a; } { Q q; print(twice(q.v)); }", "6"},
				{"namespace n { class Q { int v = 3; } T twice<T>(T a) { return a + a; } } { n::Q q; print(n::twice(q.v)); }", "6"},
				{"class Q { int v = 3; T plus<T>(T a) { return a + v; } } { Q q; print(q.plus(4)); }", "7"},
				{"int get() { return Q().v; } class Q { int v = 3; } print(get());", "3"},
			}, {}, true);
		});

		test("a_class_reads_the_program_and_its_namespace", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"int seed = 5; class Q { int v = seed; int now() { return seed; } } seed = 6; Q q; seed = 7; print(`${q.v} ${q.now()}`);", "6 7"},
				{"int seed = 5; namespace n { int seed = 50; class Q { int v = seed; int now() { return seed; } } } n::seed = 60; n::Q q; n::seed = 70; seed = 1; print(`${q.v} ${q.now()}`);", "60 70"},
			}, {}, true);
		});

		test("what_else_a_block_declares_stays_the_blocks_own", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"function<int()> kept = []() { return 0; }; { int n = 4; kept = [=]() { n = n + 1; return n; }; } print(kept() + kept());", "11"},
				{"{ enum Kind { low, high } Kind k = Kind::high; print(k == Kind::high); }", "true"},
				{"array<function<int()>> kept; for (int i = 0; i < 3; ++i) { kept.push([i]() { return i * 10; }); } print(kept[0]() + kept[1]() + kept[2]());", "30"},
			}, {}, true);
		});

		test("an_include_in_a_block_brings_no_class_generic_or_namespace", [this]() {
			const script_folder f("class_scope");
			f.write("one_class.jai", "int before = 1;\nclass Q { int v = 3; }\n");
			f.write("one_generic.jai", "T twice<T>(T a) { return a + a; }\n");
			f.write("one_namespace.jai", "int before = 1;\nnamespace ns { int k = 5; }\n");
			f.write("empty_namespace.jai", "namespace ns {}\n");
			f.write("deep_namespace.jai", "namespace a::b { int k = 5; }\n");
			f.write("spaced.jai", "namespace n { class Q {} }\n");
			f.write("through.jai", "include \"one_class.jai\";\n");
			f.write("braced.jai", "{ include \"one_class.jai\"; }\n");
			const std::string of_class = refusal("class", "Q", "one_class.jai"), of_generic = refusal("generic", "twice", "one_generic.jai"),
			                  of_namespace = refusal("namespace", "ns", "one_namespace.jai");
			for (const auto& [code, text] : std::vector<std::pair<std::string, std::string>>{
				{"{ include \"one_class.jai\"; Q q; print(q.v); }", "one_class.jai:2:7: error: " + of_class},
				{"if (true) { include \"one_class.jai\"; }", of_class},
				{"if (true) include \"one_class.jai\";", of_class},
				{"if (false) print(1); else include \"one_generic.jai\";", of_generic},
				{"int i = 0; while (i++ < 2) include \"one_namespace.jai\";", of_namespace},
				{"string p = \"one_class.jai\"; if (true) include(p);", of_class},
				{"string p = \"one_namespace.jai\"; if (true) include(p);", of_namespace},
				{"for (int i = 0; i < 2; ++i) { include \"one_class.jai\"; }", of_class},
				{"for (int i = 0; i < 2; ++i) include \"one_class.jai\";", of_class},
				{"switch (1) { case 1: include \"one_class.jai\"; }", of_class},
				{"{ var r = include \"one_class.jai\"; }", of_class},
				{"{ print(include \"one_class.jai\"); }", of_class},
				{"{ { print(include \"one_class.jai\"); } }", of_class},
				{"{ include \"one_generic.jai\"; }", of_generic},
				{"{ include \"spaced.jai\"; }", refusal("class", "Q", "spaced.jai")},
				{"{ include \"spaced.jai\"; }", refusal("namespace", "n", "spaced.jai")},
				{"{ include \"one_namespace.jai\"; print(ns::k); }", "one_namespace.jai:2:11: error: " + of_namespace},
				{"{ include \"empty_namespace.jai\"; }", refusal("namespace", "ns", "empty_namespace.jai")},
				{"{ include \"deep_namespace.jai\"; }", refusal("namespace", "a::b", "deep_namespace.jai")},
				{"void f() { include \"deep_namespace.jai\"; } f();", refusal("namespace", "a::b", "deep_namespace.jai")},
				{"for (int i = 0; i < 2; ++i) include \"one_namespace.jai\";", of_namespace},
				{"void f() { include \"one_namespace.jai\"; } f();", "one_namespace.jai:2:11: error: " + of_namespace},
				{"void f() { var r = include \"one_namespace.jai\"; } f();", of_namespace},
				{"{ include(\"one_class.jai\"); }", of_class},
				{"void f() { include(\"one_class.jai\"); } f();", of_class},
				{"{ include \"through.jai\"; }", of_class},
				{"{ print(include \"through.jai\"); }", of_class},
				{"include \"braced.jai\";", of_class},
				{"string p = \"braced.jai\"; include(p);", of_class},
				{"void f() { include \"one_class.jai\"; } f();", of_class},
				{"void f() { include \"one_generic.jai\"; } f();", of_generic},
				{"void f() { include \"through.jai\"; } f();", of_class},
				{"void f() { var r = include \"one_class.jai\"; } f();", of_class},
				{"string p = \"one_class.jai\"; { include(p); }", "one_class.jai:2:7: error: " + of_class},
				{"string p = \"one_class.jai\"; { print(include(p)); }", of_class},
				{"string p = \"one_class.jai\"; for (int i = 0; i < 2; ++i) include(p);", of_class},
				{"string p = \"one_class.jai\"; void f() { include(p); } f();", of_class},
				{"void f(string p) { if (p != \"\") include(p); } f(\"one_class.jai\");", of_class},
				{"string p = \"one_generic.jai\"; { include(p); }", of_generic},
				{"void f(string p) { include(p); } f(\"one_generic.jai\");", of_generic},
				{"string p = \"one_namespace.jai\"; { include(p); print(ns::k); }", of_namespace},
				{"void f(string p) { include(p); } f(\"one_namespace.jai\");", of_namespace},
				{"string p = \"through.jai\"; { include(p); }", of_class},
				{"void f(string p) { print(include(p)); } f(\"through.jai\");", of_class},
			}) {
				const std::string got = f.run(code);
				check_true(got.starts_with("ERROR parse failed:") && got.find(text) != std::string::npos, code + "\ngot: " + got);
			}
			const std::string caught = f.run("string p = \"one_class.jai\"; try { include(p); } catch (e) { print(\"caught\"); print(e); }");
			check_true(caught.starts_with("caught\nparse failed:") && caught.find(of_class) != std::string::npos, caught);
		});

		test("an_import_brings_a_class_from_a_block_and_an_include_at_program_scope_does", [this]() {
			const script_folder f("class_scope");
			f.write("held_class.jai", "class Q { int v = 3; }\nT twice<T>(T a) { return a + a; }\n");
			f.write("through_held.jai", "include \"held_class.jai\";\n");
			check_eq(std::string("6"), f.run("{ import \"held_class.jai\"; } Q q; print(twice(q.v));"));
			check_eq(std::string("6"), f.run("void f() { import \"held_class.jai\"; } f(); Q q; print(twice(q.v));"));
			check_eq(std::string("6"), f.run("include \"held_class.jai\"; Q q; print(twice(q.v));"));
			check_eq(std::string("6"), f.run("include \"through_held.jai\"; Q q; print(twice(q.v));"));
		});

		// what loads a file only under a condition: its class, its namespace, its function and its variable are the program's
		test("a_file_loaded_under_a_condition_joins_the_program", [this]() {
			const script_folder f("class_scope");
			f.write("chosen.jai", "class Made { int v = 3; }\nnamespace cfg { int k = 10; }\nint help() { return 100; }\nint seen = 1000;\n");
			const std::string read = " print(Made().v + cfg::k + help() + seen);";
			check_each(std::vector<std::string>{
				"bool debug = true; if (debug) { import \"chosen.jai\"; }",
				"bool debug = true; if (debug) import \"chosen.jai\";",
				"bool debug = true; string p = \"chosen.jai\"; if (debug) { import(p); }",
				"void load(string p) { import(p); } load(\"chosen.jai\");",
				"void load(bool debug) { if (debug) { import \"chosen.jai\"; } } load(true);",
				"bool debug = true; string p = \"chosen.jai\"; if (debug) import(p);",
			}, [&](const std::string& code) { check_eq(std::string("1113"), f.run(code + read)); });
		});

		test("a_host_runs_a_class_beside_its_instance_variables", [this]() {
			const script_folder f("class_scope");
			f.write("beside.jai", "class Beside { int v = 3; }\n");
			auto e = make_engine();
			stdlib::register_all(*e);
			e->add_include_path(f.at.string());
			check_eq(script_int(7), e->execute("include \"beside.jai\"; Beside b; b.v + extra;", {{"extra", script_value(script_int(4), e.get())}}).as_int());
		});
	}
};

}
using class_declaration_scope_tests = jai::foundry::tests::class_declaration_scope_tests;
FOUNDRY_REGISTER(class_declaration_scope_tests)
