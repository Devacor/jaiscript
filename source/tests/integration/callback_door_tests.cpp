#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <exception>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// A builtin's script callback entered by its function's plan (vm call_back) and by its function value where the plan declines:
// every shape gives what the interpreter gives
class callback_door_tests : public suite {
public:
	callback_door_tests() : suite("Callback Door") {}

	std::shared_ptr<engine> door_engine() {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		return eng;
	}

	std::string run(const std::string& source) { return door_engine()->execute(source).to_string(); }

	void forge_tests() override {
		test("a_comparator_returning_inside_its_range_for_leaves_the_callers_loop_intact", [this]() {
			check_eq(std::string("1:1,2:1,3:1,"), run(R"(
				array<int> outer = [1, 2, 3];
				array<int> small = [5, 6];
				string out = "";
				for (auto o : outer) {
					array<int> xs = [3, 1, 2];
					xs.sort((a, b) => { for (auto s : small) { return a < b; } return false; });
					out += to_string(o) + ":" + to_string(xs[0]) + ",";
				}
				out;
			)"));
		});
		test("a_comparator_that_throws_is_caught_by_the_caller_and_the_next_sort_runs", [this]() {
			check_eq(std::string("two:123"), run(R"(
				array<int> xs = [3, 1, 2];
				string out = "";
				try { xs.sort((a, b) => { if (a == 2 || b == 2) { throw "two"; } return a < b; }); } catch (string e) { out += e; }
				xs.sort((a, b) => a < b);
				out + ":" + to_string(xs[0]) + to_string(xs[1]) + to_string(xs[2]);
			)"));
		});
		test("an_uncaught_throw_in_a_comparator_keeps_the_comparators_frame_in_its_trace", [this]() {
			auto eng = door_engine();
			std::string trace = "no error";
			try {
				eng->execute(R"(
					int sorted_with_throw(int v) {
						array<int> xs = [3, 1, 2];
						xs.sort((a, b) => {
							if (a == v) { throw "boom"; }
							return a < b;
						});
						return 0;
					}
					sorted_with_throw(2);
				)");
			} catch (const std::exception&) { trace = eng->format_stack_trace(); }
			check_true(trace.find("at <lambda> (<script>:5)") != std::string::npos, "the throw's own frame: " + trace);
			check_true(trace.find("at sorted_with_throw (<script>:7)") != std::string::npos, "the builtin's caller: " + trace);
		});
		test("a_callback_that_shares_its_parameter_with_a_closure_keeps_each_calls_value", [this]() {
			check_eq(std::string("456"), run(R"(
				array<function<int()>> fs;
				array<int> xs = [4, 5, 6];
				array<var> ys = array::map(xs, x => { fs.push(() => x); return x; });
				to_string(fs[0]()) + to_string(fs[1]()) + to_string(fs[2]());
			)"));
		});
		test("an_untyped_parameter_is_a_var_whatever_its_argument_carried", [this]() {
			check_eq(std::string("3"), run(R"(
				array<int> xs = [1, 2, 3];
				array<int> kept = array::filter(xs, x => { x = "text"; return x == "text"; });
				to_string(kept.size());
			)"));
		});
		test("an_enum_element_keeps_its_enum_through_an_untyped_parameter", [this]() {
			auto eng = door_engine();
			const std::string expected = eng->execute(R"(
				enum Color { RED, GREEN, BLUE }
				Color c = Color::BLUE;
				var v = c;
				to_string(v) + reflect::type_of(v);
			)").to_string();
			check_eq(expected + expected, door_engine()->execute(R"(
				enum Color { RED, GREEN, BLUE }
				array<Color> cs = [Color::BLUE, Color::BLUE];
				string out = "";
				cs.for_each(c => { out += to_string(c) + reflect::type_of(c); });
				out;
			)").to_string());
		});
		test("each_argument_takes_its_own_stamp_when_the_kinds_alternate_between_door_calls", [this]() {
			const std::string prelude = R"(
				enum Color { RED, GREEN, BLUE }
				array<var> xs = [1, 2, Color::BLUE, 3, 2.5, 3.5, true, false, "s", "t", 'c', 'd', 4, Color::RED, 5];
				array<Color> cs = [Color::BLUE, Color::RED, Color::GREEN];
				string out = "";
				void untyped(var x) { out += reflect::type_of(x) + ":" + to_string(x) + ","; x = "w"; out += reflect::type_of(x) + ";"; }
				void typed(int x) { out += reflect::type_of(x) + ":" + to_string(x) + ";"; }
			)";
			const std::string expected = door_engine()->execute(prelude + R"(
				for (int i = 0; i < xs.size(); ++i) { untyped(xs[i]); }
				for (int i = 0; i < cs.size(); ++i) { typed(cs[i]); }
				out;
			)").to_string();
			check_eq(expected, door_engine()->execute(prelude + R"(
				xs.for_each(x => { out += reflect::type_of(x) + ":" + to_string(x) + ","; x = "w"; out += reflect::type_of(x) + ";"; });
				cs.for_each((int x) => { out += reflect::type_of(x) + ":" + to_string(x) + ";"; });
				out;
			)").to_string());
		});
		test("arguments_a_typed_parameter_converts_take_the_general_bind_between_door_calls", [this]() {
			check_eq(std::string("0.5,1.5,2,3"), run(R"(
				array<var> xs = [3, 1.5, 2, 0.5];
				xs.sort((float a, float b) => a < b);
				to_string(xs[0]) + "," + to_string(xs[1]) + "," + to_string(xs[2]) + "," + to_string(xs[3]);
			)"));
		});
		test("a_float_result_of_an_int_return_converts_at_the_return", [this]() {
			check_eq(std::string("float1.5"), run(R"(
				array<int> xs = [1, 2, 3];
				array<var> ys = array::map(xs, [](int x) -> float { return x; });
				reflect::type_of(ys[0]) + to_string(ys[1] - 0.5);
			)"));
		});
		test("a_closure_callback_trades_its_environment_with_the_caller", [this]() {
			check_eq(std::string("12:54"), run(R"(
				int total(array<int> xs, int k) { return xs.reduce((s, x) => s + x * k, 0); }
				int k_of(int y) { return y; }
				array<int> ys = [1, 2, 3];
				array<var> nested = array::map(ys, x => ys.reduce((s, y) => s + x * y + k_of(y), 0));
				to_string(total(ys, 2)) + ":" + to_string(nested[0] + nested[1] + nested[2]);
			)"));
		});
		test("a_program_scope_lambda_called_from_a_function_runs_in_the_program_scope", [this]() {
			check_eq(std::string("3:7"), run(R"(
				int offset = 4;
				auto cmp = (a, b) => a + offset > b + offset;
				array<int> sorted_in(array<int> xs) { xs.sort(cmp); return xs; }
				array<int> s = sorted_in([1, 3, 2]);
				to_string(s[0]) + ":" + to_string(s[0] + offset);
			)"));
		});
		test("a_callback_that_writes_the_container_it_walks", [this]() {
			check_eq(std::string("2:1"), run(R"(
				array<int> xs = [1, 2, 3];
				int n = xs.remove_if(x => { xs.push(9); return x > 1; });
				to_string(n) + ":" + to_string(xs.size());
			)"));
		});
		test("a_sort_inside_a_coroutine", [this]() {
			check_eq(std::string("123"), run(R"(
				coroutine int gen() { array<int> xs = [3, 1, 2]; xs.sort((a, b) => a < b); for (auto x : xs) { yield x; } }
				string out = "";
				for (auto v : gen()) { out += to_string(v); }
				out;
			)"));
		});
		test("the_step_budget_stops_a_sort_inside_its_comparisons_and_the_engine_runs_on", [this]() {
			auto eng = door_engine();
			eng->execute("array<int> xs; for (int i = 0; i < 5000; ++i) { xs.push((i * 7919) % 5000); }");
			eng->execution_step_budget(20);
			bool stopped = false;
			try { eng->execute("xs.sort((a, b) => a < b);"); } catch (const std::exception& e) { stopped = std::string(e.what()).find("budget") != std::string::npos; }
			check_true(stopped, "the budget's terminal error ends the sort");
			eng->execution_step_budget(0);
			check_eq(std::string("2"), eng->execute("1 + 1;").to_string());
		});
		test("the_depth_limit_reached_inside_a_comparator_raises_the_depth_error", [this]() {
			auto eng = door_engine();
			eng->max_call_depth(eng->get_backend_type(), 120);
			bool deep = false;
			try {
				eng->execute(R"(
					int down(int n) { if (n == 0) { return 0; } array<int> xs = [2, 1]; xs.sort((a, b) => down(n - 1) >= 0 && a < b); return 1; }
					down(1000);
				)");
			} catch (const std::exception& e) { deep = std::string(e.what()).find("depth") != std::string::npos; }
			check_true(deep, "the depth error, not a native overflow");
			check_eq(std::string("1"), eng->execute("down(3);").to_string());
		});
		test("a_callback_that_runs_the_program_again_is_called_as_it_stands_then", [this]() {
			auto eng = door_engine();
			engine* raw = eng.get();
			eng->add_function("run_again", [raw](int64_t part) {
				static const char* const parts[] = {
					"void f(int x) { said += \"new\" + to_string(x) + \" \"; }",
					"class K { static int s(int x) { return x + 500; } }",
					"namespace c { const int BY = 5; }",
					"int g(int x) { return -x; }",
				};
				raw->execute(parts[part]);
			});
			check_eq(std::string("old1 old2 old3 new1 new2 new3 [1, 2, 3][501, 502, 503][2, 10, 15][5, 4, 3, 2, 1]"), eng->execute(R"(
				string said = "";
				int n = 0;
				void f(int x) { said += "old" + to_string(x) + " "; if (++n == 1) { run_again(0); } }
				class K { static int s(int x) { if (++n == 1) { run_again(1); } return x; } }
				namespace c { const int BY = 2; }
				int g(int x) { return x; }
				array<int> a = [1, 2, 3];
				a.for_each(f);
				a.for_each(f);
				n = 0;
				said += to_string(array::map(a, K::s));
				said += to_string(array::map(a, K::s));
				n = 0;
				said += to_string(array::map(a, x => { int r = x * c::BY; if (++n == 1) { run_again(2); } return r; }));
				n = 0;
				array<int> b = [3, 1, 2, 5, 4];
				b.sort((x, y) => { if (++n == 1) { run_again(3); } return g(x) < g(y); });
				said + to_string(b);
			)").to_string());
		});
		test("a_reused_session_survives_a_nested_session_of_its_own_callback", [this]() {
			check_eq(std::string("6,15,24"), run(R"(
				array<array<int>> rows = [[3, 2, 1], [6, 5, 4], [9, 8, 7]];
				array<var> sums = array::map(rows, r => { r.sort((a, b) => a < b); return r.reduce((s, x) => s + x, 0); });
				to_string(sums[0]) + "," + to_string(sums[1]) + "," + to_string(sums[2]);
			)"));
		});
	}
};

}

using callback_door_tests = jai::foundry::tests::callback_door_tests;
FOUNDRY_REGISTER(callback_door_tests)
