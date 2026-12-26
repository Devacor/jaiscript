// Spellings of one meaning in a typed loop: an inline local's field reads
// (viewed or not), a branch on a constant or on two constants (a literal, a program const). Each shape runs on the interpreter and the vm
// with the same result.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class block_gaps_tests : public suite {
public:
	block_gaps_tests() : suite("Block Gaps") {}

	struct run_result { std::string interp, vm; };

	// the program's definitions, then `call` on each backend
	static run_result run_both(const std::string& defs, const std::string& call) {
		run_result result;
		{
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::interpreter);
			stdlib::register_all(*e);
			e->execute(defs);
			result.interp = e->execute(call).to_string();
		}
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		stdlib::register_all(*e);
		e->execute(defs);
		result.vm = e->execute(call).to_string();
		return result;
	}

	void check_both(const std::string& defs, const std::string& call, const std::string& expected, const std::string& what) {
		const run_result r = run_both(defs, call);
		check_eq(expected, r.interp, what + ": the interpreter");
		check_eq(expected, r.vm, what + ": the vm");
	}

	void forge_tests() override {
		test("a_miss_in_a_head_guards_life_reads_the_guarded_container", [this]() {
			// the loop's head is the subscript's container guard, whose place the region's entry holds: an element read that misses there
			// resumes the general form with the container in the guard's temp, so the general read raises the index's own error
			const std::string program = R"(
				int g0 = 3;
				auto v2 = [0, 20, 20, 30, 40];
				int g4 = 0;
				string seen = "";
				try {
					while ((12 <= v2[g0 % v2.size()]) && g4 < 5) { g4 = g4 + 1; g0 = g0 - 2; string v5 = "b"; }
				} catch (e) { seen = e.message; }
				`${g4} ${seen}`;
			)";
			check_both("", program, "2 Array index -1 out of bounds for array of size 5", "a negative index read under the head's guard");
			auto reference = jai::foundry::make_default_engine();
			reference->set_backend(backend_type::vm);
			reference->vm_reference_mode(true);
			stdlib::register_all(*reference);
			check_eq(std::string("2 Array index -1 out of bounds for array of size 5"), reference->execute(program).to_string(), "the vm-reference backend");
		});
		test("an_inline_locals_field_reads_stay_in_the_block", [this]() {
			const std::string defs = R"(
				class Tint {
					int r = 0;
					int g = 0;
					int b = 0;
					Tint(int a_r, int a_g, int a_b) { r = a_r; g = a_g; b = a_b; }
				}
				function shade(int n) -> int {
					Tint tint = Tint(3, 5, 7);
					int sum = 0;
					for (int i = 0; i < n; ++i) { sum += (i * tint.r + tint.g) % tint.b; }
					return sum;
				}
			)";
			check_both(defs, "shade(2000);", "5998", "a local no view stands over");
		});
		test("a_viewed_inline_locals_field_reads_stay_in_the_block", [this]() {
			// a graft reads the local's fields: its fallback passes the local whole, so the local is viewed and the block reads the view's fields
			const std::string defs = R"(
				class Stats {
					int attack = 0;
					int defense = 0;
					Stats(int a, int d) { attack = a; defense = d; }
				}
				int mitigate(int raw, const Stats& target) {
					int reduced = raw - target.defense / 2;
					return reduced < 1 ? 1 : reduced;
				}
				function fight(int n) -> int {
					Stats ogre = Stats(55, 20);
					int hp = 1000000;
					for (int t = 0; t < n; ++t) { hp -= mitigate(t % 40, ogre); }
					return hp;
				}
			)";
			check_both(defs, "fight(4000);", "955400", "a viewed local read through a graft");
		});
		test("a_method_store_on_a_viewed_local_is_read_back_in_the_block", [this]() {
			// a grafted method writes the local's field through its view and the next read in the same iteration sees it
			const std::string defs = R"(
				class Rng {
					int state = 0;
					Rng(int seed) { state = seed; }
					int next() { state = (state * 1103515245 + 12345) & 2147483647; return state; }
				}
				function roll(int n) -> int {
					Rng rng = Rng(20261024);
					int sum = 0;
					for (int i = 0; i < n; ++i) { sum = (sum + rng.next() % 1000 + rng.state % 7) & 16777215; }
					return sum;
				}
			)";
			check_both(defs, "roll(3000);", "1481551", "a method writing the viewed local's field");
		});
		test("an_inline_local_declared_inside_the_loop_reads_each_iterations_value", [this]() {
			const std::string defs = R"(
				class P {
					int x = 0;
					int y = 0;
					P(int a_x, int a_y) { x = a_x; y = a_y; }
				}
				function walk(int n) -> int {
					int sum = 0;
					for (int i = 0; i < n; ++i) {
						P p = P(i, i * 3);
						for (int k = 0; k < 4; ++k) { sum += p.x * k + p.y; }
					}
					return sum;
				}
			)";
			check_both(defs, "walk(500);", "2245500", "an inner loop over an outer iteration's local");
		});
		test("a_class_redefined_by_a_call_inside_the_loop_boxes_the_local_and_the_loop_reads_the_object", [this]() {
			// the host call runs a redefinition, which boxes every inline local of the class: the block's landing finds the local boxed and the
			// general form reads the object from there on
			const std::string defs = R"(
				class V {
					int a = 0;
					int b = 0;
					V(int x, int y) { a = x; b = y; }
				}
				function sum_v(int n) -> int {
					V v = V(2, 9);
					int s = 0;
					for (int i = 0; i < n; ++i) {
						s += v.a * i + v.b;
						if (i == n / 2) { redefine(); }
					}
					return s;
				}
			)";
			const std::string call = "sum_v(1000);";
			std::string results[2];
			for (int k = 0; k < 2; ++k) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(k == 0 ? backend_type::interpreter : backend_type::vm);
				stdlib::register_all(*e);
				engine* raw = e.get();
				e->add_function("redefine", [raw]() { raw->execute("class V { int a = 0; int b = 0; int c = 4; V(int x, int y) { a = x; b = y; } }"); });
				e->execute(defs);
				results[k] = e->execute(call).to_string();
			}
			check_eq(std::string("1008000"), results[0], "the interpreter");
			check_eq(results[0], results[1], "the vm reads the boxed object after the redefinition");
		});
		test("a_branch_on_a_constant_stays_in_the_block", [this]() {
			const std::string defs = R"(
				const int LEVEL = 12;
				const bool DEBUG = false;
				function f_true(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (true) { s += a[i]; } } return s; }
				function f_not_false(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (!false) { s += a[i]; } } return s; }
				function f_false_else(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (false) { s -= a[i]; } else { s += a[i] * 2; } } return s; }
				function f_level(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (LEVEL > 10) { s += a[i]; } } return s; }
				function f_level_not(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (LEVEL < 10) { s += 1000; } else { s += a[i]; } } return s; }
				function f_level_and(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (LEVEL >= 12 && a[i] > 2) { s += a[i]; } } return s; }
				function f_debug(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (DEBUG) { s -= a[i]; } else { s += a[i]; } } return s; }
				function f_while_true(array<int>& a) -> int { int s = 0; int i = 0; while (true) { if (i >= a.size()) { break; } s += a[i]; i += 1; } return s; }
				array<int> A = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
			)";
			check_both(defs, "f_true(A);", "55", "if (true)");
			check_both(defs, "f_not_false(A);", "55", "if (!false)");
			check_both(defs, "f_false_else(A);", "110", "if (false) else");
			check_both(defs, "f_level(A);", "55", "a program const compared with a literal");
			check_both(defs, "f_level_not(A);", "55", "a program const's false branch");
			check_both(defs, "f_level_and(A);", "52", "a program const in a && chain");
			check_both(defs, "f_debug(A);", "55", "a const bool");
			check_both(defs, "f_while_true(A);", "55", "while (true)");
		});
		test("an_operator_over_literals_is_a_literal_and_its_raises_stay_the_runs", [this]() {
			const std::string defs = R"(
				function f_cmp(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (1 < 2) { s += a[i]; } } return s; }
				function f_arith(array<int>& a) -> int { int s = 0; for (int i = 0; i < a.size(); ++i) { if (2 * 3 == 6 && !(1 > 2)) { s += a[i]; } else { s -= 100; } } return s; }
				function f_while(array<int>& a) -> int { int s = 0; int i = 0; while (1 + 1 == 2) { if (i >= a.size()) { break; } s += a[i]; i += 1; } return s; }
				array<int> A = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
			)";
			check_both(defs, "f_cmp(A);", "55", "if (1 < 2)");
			check_both(defs, "f_arith(A);", "55", "a condition of literal arithmetic");
			check_both(defs, "f_while(A);", "55", "while (1 + 1 == 2)");
			// values and raises as the run makes them: the fold decides only what cannot raise
			const char* shapes[] = {
				"to_string(0.1 + 0.2 == 0.3) + to_string(1 == 1.0) + to_string(7 / 2) + to_string(-7 % 3) + to_string(7.0 / 2) + to_string(1 << 62) + to_string(~5) + to_string(-(-3)) + to_string(2.5 > 2);",
				"1 / 0;",
				"5 % 0;",
				"9223372036854775807 + 1;",
				"-(-9223372036854775807 - 1);",
				"1 << 64;",
				"1.0 / 0.0 > 1.0e308;",
				"true && 1 < 2 || false;",
			};
			for (const char* shape : shapes) {
				std::string results[2];
				for (int k = 0; k < 2; ++k) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(k == 0 ? backend_type::interpreter : backend_type::vm);
					stdlib::register_all(*e);
					try { results[k] = e->execute(shape).to_string(); } catch (const std::exception& ex) { results[k] = std::string("threw: ") + ex.what(); }
				}
				check_eq(results[0], results[1], std::string(shape) + " on both backends");
			}
		});
		test("a_boundary_statement_runs_the_general_forms_rows", [this]() {
			// a statement the block does not take is a boundary: the loop stays a block and the statement runs as the general form runs it
			// outside one (the map's get row, the dynamic add)
			const std::string defs = R"(
				function in_arm(map<string, int>& tab, array<string>& src) -> int {
					int top = 0; int acc = 0;
					for (int i = 0; i < src.size(); ++i) {
						acc = (acc * 31 + i * 7 + (i >> 2)) & 16777215;
						acc = (acc ^ (i * 13)) & 16777215;
						acc = (acc + (i & 15) * 3) & 16777215;
						if (i % 8 == 0) { int c = tab.get(src[i], 0) + 1; tab[src[i]] = c; if (c > top) { top = c; } }
					}
					return top * 100000000 + acc;
				}
				array<string> SRC = [];
				for (int i = 0; i < 400; ++i) { SRC.push(to_string(i % 37)); }
				map<string, int> T1 = {};
			)";
			const run_result arm = run_both(defs, "in_arm(T1, SRC);");
			check_eq(arm.interp, arm.vm, "a boundary in an arm: both backends");
		});
		test("a_program_const_a_block_compares_is_read_again_after_its_unit_runs_again", [this]() {
			// a body holding a block takes no fold: the block reads the const at its entry, so the unit run again with another value (the
			// function kept from its first run) is the value the next call compares, on both backends
			const std::string path = "D:/virtual/block_gaps/level.jai";
			auto unit = [](int level) { return "const int LEVEL = " + std::to_string(level) + "; function g(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { if (LEVEL > 10) { s += 1; } else { s += 100; } } return s; }"; };
			for (const char* backend : {"interpreter", "vm"}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(std::string(backend) == "vm" ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute_file_source(path, unit(12));
				check_eq(std::string("50"), e->execute("g(50);").to_string(), std::string(backend) + ": the first value");
				e->execute_file_source(path, "const int LEVEL = 3;");
				check_eq(std::string("5000"), e->execute("g(50);").to_string(), std::string(backend) + ": the unit's new value");
			}
		});
	}
};

}

using block_gaps_tests = jai::foundry::tests::block_gaps_tests;
FOUNDRY_REGISTER(block_gaps_tests)
