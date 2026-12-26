#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <vector>

// Which form a register body's hot loop runs in, and what its calls keep alive meanwhile
namespace jai::foundry::tests {
class register_hot_loop_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_hot_loop_tests() : suite("Register Hot Loops") {}

	void forge_tests() override {
		// a call site lets go of the function it called before, though the run it is in goes on: the cap counts what is alive
		test("a_function_made_at_each_pass_goes_while_the_script_runs", [this]() {
			for (const char* const source : {
				"int slot(int n) { var g = [](int a) { return a + 1; }; auto f = g; int r = 0; for (int i = 0; i < n; ++i) { r += f(i); } return r; }\n"
				"int s = 0; for (int k = 0; k < 20000; ++k) { s = (s + slot(3)) & 65535; } `${s}`;",
				"var on = 0; int go(int n) { int s = 0; for (int k = 0; k < n; ++k) { on = [](int a) { return a + 1; }; s = (s + on(k)) & 65535; } return s; } `${go(20000)}`;",
				"var on = 0; int each(int k) { on = [](int a) { return a + 1; }; return on(k) + on(on(k)); } int s = 0; for (int k = 0; k < 20000; ++k) { s = (s + each(k)) & 65535; } `${s}`;"}) {
				agree({source}, 512 * 1024);
			}
		});

		// the callee a call waits in its argument for is held, whoever takes its name meanwhile; the fillers take freed memory
		test("a_callee_replaced_while_its_argument_runs_is_the_one_called", [this]() {
			agree({R"(
				var on = 0;
				var fill = 0;
				int again(int way, int k) {
					if (way == 0) { return k; }
					if (way % 2 == 0) { on = [](int a) { int s = 0; for (int i = 0; i < 2; ++i) { s += a; } return s + 1; }; }
					else { on = [](int a) { return a * 3; }; }
					for (int i = 0; i < 20; ++i) { fill = [](int a) { return a - 1; }; }
					return on(again(way - 1, k)) & 1023;
				}
				string out = "";
				on = [](int a) { return a + 100; };
				for (int k = 0; k < 40; ++k) { out += `${on(again(k % 7, k))} `; }
				out;
			)"});
		});

		// the callee called, inlined, and called beside an inner loop
		test("a_loop_with_a_call_left_in_it_and_one_without", [this]() {
			const std::string left = "int rec(int a, int b) { if (a < 0) { return rec(b, a); } return a + b; }\n"
			                         "int go(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + rec(i, 3)) & 65535; } return t; }\ngo(5000);";
			const std::string taken = "int leaf(int a, int b) { return a * 2 + b; }\n"
			                          "int go(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + leaf(i, 3)) & 65535; } return t; }\ngo(5000);";
			const std::string beside = "int rec(int a, int b) { if (a < 0) { return rec(b, a); } return a + b; }\n"
			                           "int go(int n) { int t = 0; for (int r = 0; r < 4; ++r) { t += rec(r, 3); for (int i = 0; i < n; ++i) { t = (t * 3 + i) & 65535; } } return t; }\ngo(5000);";
			for (const std::string& script : {left, taken, beside}) { agree({script}); }
		});

		test("a_function_that_calls_itself_from_its_loop", [this]() {
			agree({R"(
				int walk(int d) { if (d == 0) { return 1; } int s = 0; for (int i = 0; i < 3; ++i) { s += walk(d - 1); } return s & 255; }
				`${walk(0)} ${walk(1)} ${walk(3)} ${walk(6)}`;
			)"});
		});

		// a pass spends a tick at its call, its callee's back edges and its own, so the budget's polls fall on each of them in turn
		test("a_loop_of_calls_past_the_budgets_polls", [this]() {
			for (const char* const turn : {"sum(i, 4)", "sum(i, 6)", "sum(i, 1) + sum(i, 2)"}) {
				agree({"int sum(int a, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += a * i; } return t; }\n"
				       "int go(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + " + std::string(turn) + ") & 65535; } return t; }\ngo(4000);"});
			}
		});
	}

private:
	// -2: the interpreter, -1: the shipped VM, else registers, their loops run that way
	static std::shared_ptr<engine> engine_on(int a_way) {
		auto e = engine::make();
		e->execution_budget(60.0);   // the default ends a Debug run beside other work
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		return e;
	}

	// each step's value or error
	static std::vector<std::string> run(const std::vector<std::string>& a_steps, int a_way, size_t a_cap) {
		auto e = engine_on(a_way);
		if (a_cap != 0) { e->memory_cap(a_cap); }
		std::vector<std::string> result;
		for (const std::string& step : a_steps) {
			try { result.push_back(e->execute(step).to_string()); }
			catch (const std::exception& error) { result.push_back(std::string("raised: ") + error.what()); }
		}
		return result;
	}

	// the same answers on the interpreter, the shipped VM and each way a register body's loops run
	void agree(const std::vector<std::string>& a_steps, size_t a_cap = 0) {
		const std::vector<std::string> expected = run(a_steps, -2, a_cap);
		for (int way = -1; way < 3; ++way) {
			const std::vector<std::string> ran = run(a_steps, way, a_cap);
			for (size_t i = 0; i < a_steps.size(); ++i) { check_eq(expected[i], ran[i], "way " + std::to_string(way) + ", step " + std::to_string(i) + ": " + a_steps[i]); }
		}
	}
};
}
using register_hot_loop_tests = jai::foundry::tests::register_hot_loop_tests;
FOUNDRY_REGISTER(register_hot_loop_tests)
