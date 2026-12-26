// A graft is admitted by the function a call resolves to and the static types of what it passes, never by a spelling: a namespace's
// function called by its qualified name grafts as a program function called by its bare name does, and a local declared `auto` passes its
// initializer's static type as a local that spells the type does. Every case holds the interpreter, the vm and the vm-reference backend to
// one stated text, the vm again with a row declined every nth time where the build carries the lever, and asks the listing and the guard's
// counters whether the call grafted and held.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class graft_admission_tests : public suite {
public:
	graft_admission_tests() : suite("Graft Admission") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	static std::string listing(const std::string& script) {
		auto e = make_for(which::vm);
		std::string out;
		e->disassembly_sink([&out](const std::string& text, const std::string&) { out += text; out += "\n"; });
		try { e->execute(script); } catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static size_t count(const std::string& text, const std::string& what) {
		size_t n = 0;
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) { ++n; }
		return n;
	}

	static std::string stats_prelude() {
		return R"JAI(
class Stats {
	int attack = 0;
	int defense = 0;
	Stats(int a, int d) { attack = a; defense = d; }
}
namespace rules {
int mitigate(int raw, const Stats& target) {
	int reduced = raw - target.defense / 2;
	return reduced < 1 ? 1 : reduced;
}
}
int roll(const Stats& source, const Stats& target, int r) {
	int raw = source.attack + r % 6;
	return rules::mitigate(raw, target);
}
)JAI";
	}

	void forge_tests() override {
		test("a_template_string_whose_head_a_graft_spills_joins_every_splice", [this]() {
			// the graft of read() spills the template's head into a temp: the clone's chain starts at that temp and each splice still joins as text
			all_steps({R"JAI(
int base = 10;
int k() { return 4; }
int call() { return k() + k(); }
int read() { return base + 3; }
auto later() { return [](int x) { return k() + x; }; }
string r() { return `${call()} ${read()} ${later()(1)} ` + `${k()}`; }
r();)JAI"}, "8 13 5 4|", "a template's head spilled");
		});

		test("a_method_a_class_below_overrides_keeps_its_call_whatever_it_returns", [this]() {
			// a site compiled before the overriding class exists grafts, and its guard sends that class's receivers to the call; a site compiled
			// while it exists keeps the call; a later unit that redeclares the class without the override changes no result (whether a site
			// compiled then grafts again is the rule's to say: the earlier definition may still stand below Base). The first site passes no
			// variable, so its body does not rest on the name v (vm_compiler::rests_on) and stands when Over declares it
			const std::vector<std::string> steps = {
				R"JAI(class Base { int k = 1; int v(int x) { return x + k; } }
int run(shared_ptr<Base> b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += b.v(i + 0); } return s; }
to_string(run(make_shared<Base>(), 10));)JAI",
				R"JAI(class Over : Base { int v(int x) override { return x * 100; } }
to_string(run(make_shared<Over>(), 10)) + " " + to_string(run(make_shared<Base>(), 10));)JAI",
				R"JAI(int run2(shared_ptr<Base> b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += b.v(i); } return s; }
to_string(run2(make_shared<Base>(), 10)) + " " + to_string(run2(make_shared<Over>(), 10));)JAI",
				R"JAI(class Over : Base { }
int run3(shared_ptr<Base> b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += b.v(i); } return s; }
to_string(run2(make_shared<Over>(), 10)) + " " + to_string(run3(make_shared<Over>(), 10)) + " " + to_string(run(make_shared<Over>(), 10));)JAI",
			};
			all_steps(steps, "55|4500 55|55 4500|55 55 55|", "an overriding class declared later, then removed");
			run_steps(which::vm, { steps[0], steps[1] }, 0);
		});

		test("a_void_call_alone_in_its_statement_says_why_it_stays_a_call", [this]() {
			// astar's `open.push(distance(start, goal), start);`: the argument's leaf grafts first, and the listing names the void call's own reason
			const std::string script = R"JAI(int dist(int a, int b) { return a > b ? a - b : b - a; }
class Heap { array<int> items; void push(int p, int c) { items.push(p * 100 + c); } }
function run() -> string { Heap h; h.push(dist(3, 10), 3); return to_string(h.items); }
run();)JAI";
			all_steps({ script }, "[703]|", "a void call after a graft in its statement");
		});

		test("lambdas_with_and_without_a_capture_environment_in_one_loop", [this]() {
			const std::string script = R"JAI(
class Node { int v = 0; }
int run(int n) {
	shared_ptr<Node> x = make_shared<Node>();
	int bias = 2;
	function plain = [](shared_ptr<Node> y, int k) -> int { return k; };
	function by_value = [bias](shared_ptr<Node> y, int k) -> int { return bias + k; };
	function by_ref = [&bias](shared_ptr<Node> y, int k) -> int { return bias * k; };
	function every = [=](shared_ptr<Node> y, int k) -> int { return bias - k; };
	int s = 0;
	for (int i = 0; i < n; ++i) { s += plain(x, i); s += by_value(x, i); s += by_ref(x, i); s += every(x, i); }
	return s;
}
run(10);)JAI";
			all_steps({script}, "175|", "lambdas with and without a capture environment");
		});

		// the admission knows a capturing lambda by its body's address: a body freed with its file's earlier version (Hot Reload Tests'
		// reloaded_code_is_freed_once_nothing_runs_it) answers for no function that later stands at that address, so a later unit's
		// functions graft whatever lambdas lived and died before them and every engine compiles the same chunks
		test("a_freed_capturing_lambda_refuses_no_later_function", [this]() {
			const int made = 400;
			auto version = [](int round) {
				const std::string k = std::to_string(round);
				std::string text = "int ROUND = " + k + ";\n";
				std::string calls;
				for (int f = 0; f < 8; ++f) {
					const std::string n = std::to_string(f);
					text += "int host" + n + "(int n) { int bias = " + k + "; function by_value = [bias](int v) -> int { return bias + v; }; function by_ref = [&bias](int v) -> int { return bias * v; }; "
					        "int s = 0; for (int i = 0; i < n; ++i) { s += by_value(i) + by_ref(i); } return s; }\n";
					calls += " s += host" + n + "(3);";
				}
				return text + "int drive() { int s = 0;" + calls + " return s; }\ndrive();\n";
			};
			std::string program;
			for (int k = 0; k < made; ++k) {
				const std::string n = std::to_string(k);
				program += "int leaf" + n + "(int a) { return a + " + n + "; }\n";
				program += "int user" + n + "(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += leaf" + n + "(i); } return s; }\n";
			}
			program += "int total = 0;\n";
			for (int k = 0; k < made; ++k) { program += "total += user" + std::to_string(k) + "(3);\n"; }
			program += "total;";
			const script_int expected = 3 * made + 3 * (made * (made - 1) / 2);
			check_eq(expected, make_for(which::interp)->execute(program).as_int(), "the interpreter");
			std::string first;
			for (int engine = 1; engine <= 2; ++engine) {
				auto e = make_for(which::vm);
				const std::filesystem::path file = std::filesystem::temp_directory_path() / ("jai_freed_lambdas_" + std::to_string(reinterpret_cast<uintptr_t>(e.get())) + ".jai");
				for (int round = 0; round < 120; ++round) {
					{ std::ofstream out(file, std::ios::binary | std::ios::trunc); out << version(round); }
					e->execute_file(file.string());
				}
				std::error_code ignored;
				std::filesystem::remove(file, ignored);
				std::string m;
				e->disassembly_sink([&m](const std::string&, const std::string& manifest) { m += manifest; m += "\n"; });
				check_eq(expected, e->execute(program).as_int(), "engine " + std::to_string(engine) + ": the vm");
				if (engine == 1) { first = m; } else { check_true(first == m, "engine " + std::to_string(engine) + " compiles the chunks the first did"); }
			}
		});

		// every engine compiles the same chunks
		test("a_refused_compiles_loop_marks_go_with_its_chunk", [this]() {
			const int made = 40;
			std::string program = R"JAI(
class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } }
int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
int tri(int k) { int t = 0; for (int j = 0; j < k; ++j) { t += j; } return t; }
int leaf(int v) { return v + 1; }
)JAI";
			for (int k = 0; k < made; ++k) {
				const std::string n = std::to_string(k);
				program += "int work" + n + "(int n) { P p = P(" + n + ", 2); int s = tri(n); for (int i = 0; i < n; ++i) { s += leaf(p.x + i) + fact(3); } return s; }\n";
			}
			program += "int total = 0;\n";
			for (int k = 0; k < made; ++k) { program += "total += work" + std::to_string(k) + "(4);\n"; }
			program += "total;";
			all_steps({program}, std::to_string(2 * made * (made - 1) + 40 * made) + "|", "forty functions that retry and loop");
			std::string first;
			for (int engine = 1; engine <= 8; ++engine) {
				auto e = make_for(which::vm);
				std::string m;
				e->disassembly_sink([&m](const std::string&, const std::string& manifest) { m += manifest; m += "\n"; });
				e->execute(program);
				if (engine == 1) { first = m; } else { check_true(first == m, "engine " + std::to_string(engine) + " compiles the chunks the first did"); }
			}
		});

		test("a_qualified_call_grafts_as_the_bare_one_does", [this]() {
			const std::vector<std::string> steps = { stats_prelude() + R"JAI(
function fight(int n) -> int {
	Stats hero = Stats(40, 12);
	Stats ogre = Stats(55, 20);
	int total = 0;
	for (int t = 0; t < n; ++t) { int d = roll(hero, ogre, t); int m = rules::mitigate(t, hero); total = total + d + m; }
	return total;
}
fight(50);)JAI" };
			all_steps(steps, "2574|", "the qualified calls");
			// the graft takes the namespace's binding when it is the script function itself, as a program function's is; a binding of
			// another kind keeps the call
			bool plain = false;
			{
				auto e = make_for(which::vm);
				e->execute(stats_prelude());
				const script_value bound = e->execute("rules::mitigate");
				plain = bound.is_function() && bound.as_function().target<script_callable_thunk>() != nullptr;
			}
			if (plain) {
				run_steps(which::vm, steps, 0);
			}
		});

		test("a_qualified_graft_holds_across_its_callers_environments", [this]() {
			// a qualified call's binding is its namespace's cell, which no caller's environment answers: the site's verdict holds while each
			// call of the function that holds it runs in its caller's own environment (a body declaring a function makes one per call), so
			// the guard's verdicts do not grow with the calls
			auto program = [](int rounds) {
				return std::vector<std::string>{ R"JAI(
namespace geo { function sq(int v) -> int { return v * v + 1; } }
function run(int n, int k) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + geo::sq(i) + k; } return s; }
function outer(int n, int k) -> int {
	function one(int v) -> int { return v + 1; }
	return run(n, k) + one(0);
}
int total = 0;
for (int r = 0; r < )JAI" + std::to_string(rounds) + R"JAI(; ++r) { total = total + outer(5, 1) + outer(5, 2); }
total;)JAI" };
			};
			all_steps(program(20), "1740|", "calls from frames with environments of their own");
			run_steps(which::vm, program(20), 0);
			run_steps(which::vm, program(40), 0);
		});

		test("a_redefined_namespace_function_takes_the_real_call", [this]() {
			const std::vector<std::string> steps = {
				"namespace ns { int f(int x) { return x + 1; } }\nfunction g(int x) -> int { return ns::f(x) * 10; }\ng(1);",
				"namespace ns { int f(int x) override { return x + 2; } }\ng(1);",
			};
			all_steps(steps, "20|30|", "the redefinition");
		});

		test("a_qualified_body_that_reads_its_namespace_keeps_the_call", [this]() {
			// the body's bare k is the namespace's: a clone in the caller would read the program's k
			const std::string script = R"JAI(
int k = 100;
namespace ns { int k = 5; int g(int x) { return x + k; } }
function h(int x) -> int { return ns::g(x); }
h(1);)JAI";
			all_steps({script}, "6|", "the namespace's name");
		});

		test("a_static_method_called_by_its_class_grafts", [this]() {
			// the guard holds for the class's static method and takes the real call once the class answers the name with another body; a
			// static that reads the class's own static field keeps its call (the clone would read the caller's name)
			const std::vector<std::string> steps = {
				R"JAI(
class Grid {
	static int wrap(int v, int size) { return v < 0 ? v + size : v >= size ? v - size : v; }
}
class Tally {
	static int base = 7;
	static int plus(int v) { return v + base; }
}
function run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += Grid::wrap(i % 300 - 100, 128); } return s; }
function tally(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += Tally::plus(i); } return s; }
run(400) * 1000 + tally(10);)JAI",
				"class Grid { static int wrap(int v, int size) { return v + size; } }\nrun(400);",
			};
			all_steps(steps, "26184115|61000|", "the static calls");
			run_steps(which::vm, { steps[0] }, 0);
		});
		test("a_static_method_that_gains_an_overload_takes_the_real_call", [this]() {
			// a reload that adds an overload keeps the class's dispatch value for C::f: the guard's method epoch sees it
			const std::vector<std::string> steps = {
				R"JAI(
class Grid {
	static int wrap(int v, int size) { return v < 0 ? v + size : v >= size ? v - size : v; }
}
function run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += Grid::wrap(i % 300 - 100, 128); } return s; }
run(400);)JAI",
				"class Grid {\n\tstatic int wrap(int v, int size) { return v < 0 ? v + size : v >= size ? v - size : v; }\n\tstatic int wrap(int v) { return -v; }\n}\n"
				"run(400) + Grid::wrap(5);",
				"class Grid { static int wrap(int v, int size) { return 1; } }\nrun(400);",
			};
			all_steps(steps, "26184|26179|400|", "a static that gains an overload, then another body");
		});

		test("an_auto_local_passes_its_initializers_static_type", [this]() {
			const std::string script = stats_prelude() + R"JAI(
int sign(int value) { return value > 0 ? 1 : value < 0 ? -1 : 0; }
int strike(const Stats& source, const Stats& target, int r) { return source.attack + r % 6 - target.defense / 2; }
function fight(int n) -> int {
	auto hero = Stats(40, 12);
	auto ogre = Stats(55, 20);
	int total = 0;
	for (int t = 0; t < n; ++t) { auto d = t - 25; int r = strike(hero, ogre, t); int s = sign(d); total = total + r + s; }
	return total;
}
fight(50);)JAI";
			all_steps({script}, "1620|", "the autos");
			const std::string l = listing(script);
			check_eq(size_t(0), count(l, "of an unknown declared type"), "no typed reference argument is unknown:\n" + l);
		});

		test("a_grafted_var_local_stays_a_var_in_a_block", [this]() {
			// the callee's var local lands on a compiler slot of the loop's block: a value of another kind stored there is the var's, never
			// converted to the kind its initializer gave it, and a miss hands the general form a var
			const std::string bool_into_int = R"JAI(
function f() -> bool {
	var v = 3;
	v = (6 > v);
	return (v + 1) == 2;
}
function g() { return 1; }
g();
int n = 0;
string seen = "";
try {
	for (int i = 0; i < 2; i++) { bool k = f(); if (k) { n += 1; } }
} catch (e) { seen = e.message; }
`${n} ${seen}`;)JAI";
			const std::string int_into_float = R"JAI(
function f() -> int {
	var v = 2.5;
	v = 3;
	var t = v / 2;
	int r = 0;
	if (t == 1) { r = 1; }
	return r;
}
function g() { return 1; }
g();
int s = 0;
for (int i = 0; i < 3; i++) { s += f(); }
s;)JAI";
			const std::string float_into_int = R"JAI(
function f() -> int {
	var v = 3;
	v = 2.5;
	var t = v * 2;
	return 7;
}
function g() { return 1; }
g();
int s = 0;
for (int i = 0; i < 3; i++) { s += f(); }
s;)JAI";
			all_steps({bool_into_int}, "0 Invalid operands for + operator|", "a bool stored into the var");
			all_steps({int_into_float}, "3|", "an int stored into a var that held a float");
			all_steps({float_into_int}, "21|", "a float stored into a var that held an int");
		});
	}
};

}

using graft_admission_tests = jai::foundry::tests::graft_admission_tests;
FOUNDRY_REGISTER(graft_admission_tests)
