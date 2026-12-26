// The VM's normal form: two spellings of one meaning compile from one tree, every rule leaves the tree no larger
// than the program wrote it, and what a program does stays the program's: its output, a raise's text, a destructor's moment, a profile.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/profile_report.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class normal_form_tests : public suite {
public:
	normal_form_tests() : suite("Normal Form") {}

	struct trees {
		std::string text;   // every chunk's normal form, as compiled
		size_t nodes = 0;
		std::string output;
	};

	static trees trees_of(const std::string& script, bool normalize = true) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		stdlib::register_all(*e);
		detail::engine_access::normalize(*e, normalize);
		trees result;
		e->disassembly_sink([&result](const std::string& listing, const std::string&) {
			const size_t at = listing.find("\nnormal form\n");
			if (at != std::string::npos) { result.text += listing.substr(at + 13); }
		});
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { e->execute(script); } catch (const std::exception& ex) { result.output += std::string("throw:") + ex.what(); }
		result.output = out->str() + result.output;
		for (const char c : result.text) { if (c == '\n') { ++result.nodes; } }
		check_eq(output_of(script), result.output, "the listed run");
		return result;
	}

	static std::string output_of(const std::string& script) {
		auto e = make_engine();
		stdlib::register_all(*e);
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { e->execute(script); } catch (const std::exception& ex) { return out->str() + "throw:" + ex.what(); }
		return out->str();
	}

	// the two spellings compile from one tree; the first is no larger than it was written, and smaller when a rule fired
	void same_tree(const std::string& a, const std::string& b) {
		const trees na = trees_of(a), nb = trees_of(b), wa = trees_of(a, false);
		check_eq(nb.text, na.text);
		check_eq(nb.output, na.output);
		check_eq(wa.output, na.output);
		check_true(na.nodes < wa.nodes, "the rule left " + std::to_string(na.nodes) + " of " + std::to_string(wa.nodes) + " nodes");
	}

	// rules cascade within the one walk, bottom-up, to a fixed point: the program reaches the tree shown, which is the tree of its
	// normal spelling, and the pass leaves that spelling's tree as written
	void cascades_to(const std::string& program, const std::string& normal, const std::string& tree) {
		same_tree(program, normal);
		const trees reached = trees_of(program);
		check_true(reached.text.find(tree) != std::string::npos, reached.text);
		check_eq(trees_of(normal, false).text, trees_of(normal).text);
	}

	void forge_tests() override {
		test("a_fold_feeds_every_enclosing_fold_down_to_the_arm_it_picks", [this]() {
			cascades_to("int f(int a, int b) {\n\treturn ((1 + 2) * 3 < 10) ? a : b;\n}\nprint(f(4, 5));\n",
			            "int f(int a, int b) {\n\treturn a;\n}\nprint(f(4, 5));\n",
			            "block\n  return value\n    name slot known :: 0\n");
		});
		test("a_folded_condition_s_live_arm_lets_its_block_flatten", [this]() {
			cascades_to("int f(int n) {\n\tint s = n;\n\t{\n\t\tif (2 > 1) {\n\t\t\ts += 3;\n\t\t}\n\t}\n\treturn s;\n}\nprint(f(4));\n",
			            "int f(int n) {\n\tint s = n;\n\ts += 3;\n\treturn s;\n}\nprint(f(4));\n",
			            "block\n  decl 2 :: int slot 1\n    name slot known :: 0\n  expr_decl\n    assign op62 class1 proof0\n      literal int :: 3\n      name slot known :: 1\n  return value\n    name slot known :: 1\n");
		});
		test("a_literal_if_in_a_while_true_body_is_its_arm_in_the_for", [this]() {
			cascades_to("int f(int n) {\n\twhile (true) {\n\t\tif (1 == 1) {\n\t\t\tn += 2;\n\t\t}\n\t\tif (n > 9) { break; }\n\t}\n\treturn n;\n}\nprint(f(4));\n",
			            "int f(int n) {\n\tfor (;;) {\n\t\tn += 2;\n\t\tif (n > 9) { break; }\n\t}\n\treturn n;\n}\nprint(f(4));\n",
			            "block\n  for\n    block\n      expr_decl\n        assign op62 class1 proof0\n          literal int :: 2\n          name slot known :: 0\n      if\n        binary op71 class1\n          name slot known :: 0\n          literal int :: 9\n        block\n          statement27\n  return value\n    name slot known :: 0\n");
		});
		test("a_loop_body_under_if_true_is_the_loop_body", [this]() {
			same_tree("int f(int n) {\n\tint s = 0;\n\tfor (int i = 0; i < n; i++) {\n\t\tif (true) {\n\t\t\ts += i;\n\t\t}\n\t}\n\treturn s;\n}\nprint(f(4));\n",
			          "int f(int n) {\n\tint s = 0;\n\tfor (int i = 0; i < n; i++) {\n\t\ts += i;\n\t}\n\treturn s;\n}\nprint(f(4));\n");
		});
		test("a_literal_compare_condition_is_no_condition", [this]() {
			same_tree("int f(int n) {\n\tint s = n;\n\tif (1 < 2) {\n\t\ts += 3;\n\t} else {\n\t\ts -= 3;\n\t}\n\treturn s;\n}\nprint(f(4));\n",
			          "int f(int n) {\n\tint s = n;\n\ts += 3;\n\treturn s;\n}\nprint(f(4));\n");
		});
		test("a_statement_under_if_true_among_others_is_that_statement", [this]() {
			same_tree("int f(int n) {\n\tint s = 0;\n\tfor (int i = 0; i < n; i++) {\n\t\tint h = i * 3;\n\t\tif (true) { s += h; }\n\t\ts -= 1;\n\t}\n\treturn s;\n}\nprint(f(4));\n",
			          "int f(int n) {\n\tint s = 0;\n\tfor (int i = 0; i < n; i++) {\n\t\tint h = i * 3;\n\t\ts += h;\n\t\ts -= 1;\n\t}\n\treturn s;\n}\nprint(f(4));\n");
		});
		test("a_block_that_declares_nothing_is_its_statements", [this]() {
			same_tree("int f(int n) {\n\tint s = n;\n\t{\n\t\ts += 3;\n\t\t{ s *= 2; }\n\t}\n\treturn s;\n}\nprint(f(4));\n",
			          "int f(int n) {\n\tint s = n;\n\ts += 3;\n\ts *= 2;\n\treturn s;\n}\nprint(f(4));\n");
		});
		test("while_true_is_for_ever", [this]() {
			same_tree("int f(int n) {\n\twhile (true) {\n\t\tif (n > 9) { break; }\n\t\tn += 2;\n\t}\n\treturn n;\n}\nprint(f(4));\n",
			          "int f(int n) {\n\tfor (;;) {\n\t\tif (n > 9) { break; }\n\t\tn += 2;\n\t}\n\treturn n;\n}\nprint(f(4));\n");
		});
		test("a_literal_ternary_is_its_arm", [this]() {
			same_tree("int f(int a, int b) {\n\tint x = true ? a : b;\n\treturn false ? b : x;\n}\nprint(f(4, 5));\n",
			          "int f(int a, int b) {\n\tint x = a;\n\treturn x;\n}\nprint(f(4, 5));\n");
		});
		test("a_literal_conditional_of_two_storage_arms_is_the_arm_it_picks", [this]() {
			// both arms name storage, so the conditional is the lvalue it picks: the store lands in a, and the conditional's node is gone
			// (the arm keeps the reference cast the parser gave an assigned conditional's arms)
			const std::string src = "int f(int n) {\n\tint a = n;\n\tint b = 2;\n\t(true ? a : b) = 7;\n\treturn a + b;\n}\nprint(f(4));\n";
			const trees normal = trees_of(src), written = trees_of(src, false);
			check_eq(std::string("9\n"), normal.output);
			check_eq(written.output, normal.output);
			check_true(normal.nodes < written.nodes, "the rule left " + std::to_string(normal.nodes) + " of " + std::to_string(written.nodes) + " nodes");
		});
		test("a_long_literal_chain_loads_and_runs", [this]() {
			// a left-leaning chain of 100,000 literals at program scope and in a body, as main loads it
			std::string chain = "1";
			for (int i = 1; i < 100000; ++i) { chain += " + 1"; }
			check_eq(std::string("100000\n100000\n"), output_of("int x = " + chain + ";\nprint(x);\nint f() { return " + chain + "; }\nprint(f());\n"));
		});
		test("a_folded_literal_expression_is_its_value", [this]() {
			same_tree("int f(int a) {\n\tint x = 2 + 3 * 4 - (7 << 1);\n\tfloat y = -1.5 * 2.0;\n\tbool z = !(3 < 4) || 1 == 1;\n\treturn a + x + int(y) + (z ? 1 : 0);\n}\nprint(f(4));\n",
			          "int f(int a) {\n\tint x = 0;\n\tfloat y = -3.0;\n\tbool z = true;\n\treturn a + x + int(y) + (z ? 1 : 0);\n}\nprint(f(4));\n");
		});
		test("leading_literals_fold_and_separated_ones_stay_apart", [this]() {
			// `12 + 523 + y` is (12 + 523) + y: one literal by the plain fold; `y + 12 + 523` is (y + 12) + 523, which no rule regroups
			const trees leading = trees_of("int f(int y) {\n\tauto x = 12 + 523 + y;\n\treturn x;\n}\nprint(f(1));\n");
			check_true(leading.text.find("literal int :: 535") != std::string::npos, leading.text);
			check_true(leading.text.find("literal int :: 12\n") == std::string::npos, leading.text);
			check_eq(std::string("536\n"), output_of("int f(int y) {\n\tauto x = 12 + 523 + y;\n\treturn x;\n}\nprint(f(1));\n"));
			const trees trailing = trees_of("int f(int y) {\n\tauto x = y + 12 + 523;\n\treturn x;\n}\nprint(f(1));\n");
			check_true(trailing.text.find("literal int :: 523") != std::string::npos, trailing.text);
		});
		test("a_pure_builtin_over_literals_is_its_value", [this]() {
			same_tree("float f(float a) {\n\treturn a + math::sqrt(16.0) + \"abc\".size();\n}\nprint(f(1.0));\n",
			          "float f(float a) {\n\treturn a + 4.0 + 3;\n}\nprint(f(1.0));\n");
		});
		test("a_dead_statement_leaves_one_stop", [this]() {
			const trees n = trees_of("int f(int n) {\n\tif (false) { n += 1; }\n\twhile (false) { n += 2; }\n\treturn n;\n}\nprint(f(4));\n");
			const trees w = trees_of("int f(int n) {\n\tif (false) { n += 1; }\n\twhile (false) { n += 2; }\n\treturn n;\n}\nprint(f(4));\n", false);
			check_true(n.nodes < w.nodes);
			check_eq(std::string("4\n"), n.output);
		});
		test("an_operation_that_raises_keeps_its_node_and_its_text", [this]() {
			// beside a fold, the operation that raises raises its own text at its own line, as the same operation over a variable does
			const auto over = [](const char* op, const char* argument) { return std::string("int f(int v) {\n\treturn ") + op + ";\n}\nprint(f(" + argument + "));\n"; };
			check_eq(output_of(over("5 / v", "0")), output_of(over("v + (2 + 3) / (1 - 1)", "1")));
			check_eq(output_of(over("v * 2", "9223372036854775807")), output_of(over("v + 9223372036854775807 * 2", "1")));
			check_eq(output_of(over("1 << v", "64")), output_of(over("v + (1 << 64)", "1")));
			check_true(output_of(over("5 / v", "0")).find("Division by zero") != std::string::npos);
		});
		test("a_literal_condition_keeps_each_destructor_where_it_was", [this]() {
			const std::string script =
				"class D {\n\tstring n;\n\tD(string s) { n = s; }\n\t~D() { print(\"bye \" + n); }\n}\n"
				"void f() {\n\tif (false) {\n\t\tD a = D(\"dead\");\n\t}\n\tif (true) {\n\t\tD b = D(\"live\");\n\t\tprint(\"in\");\n\t}\n\tprint(\"after\");\n\twhile (true) {\n\t\tD c = D(\"loop\");\n\t\tbreak;\n\t}\n\tprint(\"end\");\n}\nf();\n";
			check_eq(std::string("in\nbye live\nafter\nbye loop\nend\n"), output_of(script));
		});
		test("the_path_census_counts_a_removed_condition_s_arm_on_its_own_line", [this]() {
#ifdef JAISCRIPT_VM_COVERAGE
			auto e = make_engine();
			if (e->get_backend_type() != backend_type::vm || e->vm_reference_mode()) { return; }   // the reference mode keeps the condition
			detail::engine_access::register_vm(*e, false);   // the census counts the stack loop's operations
			e->execution_budget(0.0);
			e->execute("int f(int n) {\n\tint s = 0;\n\tfor (int i = 0; i < n; i++) {\n\t\tif (true) {\n\t\t\ts += i;\n\t\t}\n\t}\n\treturn s;\n}\nint total = f(1000);\n");
			check_eq(int64_t(499500), e->get_variable("total").as_int());
			const std::string rows = detail::engine_access::vm_coverage_rows(*e);
			check_true(rows.find(":5\t") != std::string::npos, rows);   // the arm's line keeps its operations
			check_true(rows.find(":4\t") == std::string::npos, rows);   // the removed condition runs nothing
#endif
		});
		test("a_profile_section_around_a_removed_condition_counts_as_written", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execution_budget(0.0);
			e->profile(true);
			e->execute("int f(int n) {\n\tauto s = profile::scoped(\"hot\");\n\tint t = 0;\n\tif (true) {\n\t\tt += n;\n\t}\n\treturn t;\n}\nint total = 0;\nfor (int i = 0; i < 5; i++) { total += f(i); }\n");
			e->profile(false);
			const profile_report r = e->profile_report();
			uint64_t entries = 0;
			for (const profile_section& s : r.sections()) { if (s.name == "hot") { entries += s.entries; } }
			check_eq(uint64_t(5), entries);
			check_eq(int64_t(10), e->get_variable("total").as_int());
		});
	}
};

}

using normal_form_tests = jai::foundry::tests::normal_form_tests;
FOUNDRY_REGISTER(normal_form_tests)
