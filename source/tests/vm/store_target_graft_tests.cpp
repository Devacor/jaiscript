// A call in a store's target grafts as a call in its value does: the store runs its value first, so the
// value is read into a temp ahead of the grafted body (a member read by the general read, a getter included), a call a graft already
// answered is its result temp, and the statement stores through the target's result temp. Every case holds the interpreter, the vm and
// the vm-reference backend to one stated text (the interpreter's order is the oracle, so a reordered read or body shows in what is
// printed), the vm again with a row declined every nth time where the build carries the lever, and asks the guard's counters or the
// listing whether the graft was there.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class store_target_graft_tests : public suite {
public:
	store_target_graft_tests() : suite("Store Target Graft") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	// several executes on one engine: what each prints and returns, joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		auto printed = std::make_shared<std::ostringstream>();
		e->set_output_stream(printed);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return printed->str() + values;
	}

	// the vm's graft verdicts
	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps, 0), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// DeltaBlue's equality constraint: input() and output() pick one of two variables by the direction, execute() copies the input's
	// value into the output, mark_inputs() stamps the input; Var's value is read through _get_value where a step declares it
	static std::string constraint_prelude() {
		return R"JAI(
class Var { int value = 0; int mark = 0; Var(int v) { value = v; } }
class Eq {
	shared_ptr<Var> v1 = null; shared_ptr<Var> v2 = null; int direction = 1;
	Eq(shared_ptr<Var> a, shared_ptr<Var> b) { v1 = a; v2 = b; }
	shared_ptr<Var> input() { return direction == 1 ? v1 : v2; }
	shared_ptr<Var> output() { return direction == 1 ? v2 : v1; }
	void execute() { output().value = input().value; }
	void mark_inputs(int mark) { input().mark = mark; }
	void bump() { output().value += input().value; }
}
)JAI";
	}

	void forge_tests() override {
		test("both_calls_of_a_store_graft", [this]() {
			const std::string loop = R"JAI(
function run(int n) -> string {
	shared_ptr<Var> a = new Var(3); shared_ptr<Var> b = new Var(0);
	shared_ptr<Eq> e = new Eq(a, b);
	int s = 0;
	for (int i = 0; i < n; ++i) {
		a.value = i;
		e.execute();
		e.mark_inputs(i * 2);
		e.bump();
		s += b.value + a.mark;
		if (i == 2) { e.direction = 2; }
	}
	return to_string(s) + "," + to_string(a.value) + "," + to_string(b.value) + "," + to_string(a.mark) + "," + to_string(b.mark);
}
run(6);
)JAI";
			all_steps({ constraint_prelude() + loop }, "36,8,4,4,10|", "the constraint's three stores");
		});

		test("the_value_runs_ahead_of_the_target", [this]() {
			// a getter on value prints; output() prints and writes the input's value: the read comes first in every case
			all_steps({ R"JAI(
class Var { int value = 0; int raw = 0; Var(int v) { value = v; raw = v; } int _get_value() { print("get " + to_string(raw)); return raw; } }
class Eq {
	shared_ptr<Var> v1 = null; shared_ptr<Var> v2 = null;
	Eq(shared_ptr<Var> a, shared_ptr<Var> b) { v1 = a; v2 = b; }
	shared_ptr<Var> input() { return v1; }
	shared_ptr<Var> output() { print("out"); v1.raw = v1.raw + 100; return v2; }
	shared_ptr<Var> quiet() { return v2; }
	void loud_both() { output().raw = input().value; }
	void loud_getter() { quiet().raw = input().value; }
	void loud_body() { output().raw = input().raw; }
}
function run() -> string {
	shared_ptr<Var> a = new Var(1); shared_ptr<Var> b = new Var(0);
	shared_ptr<Eq> e = new Eq(a, b);
	string log = "";
	for (int i = 0; i < 3; ++i) {
		e.loud_both(); log += to_string(b.raw) + ",";
		e.loud_getter(); log += to_string(b.raw) + ",";
		e.loud_body(); log += to_string(b.raw) + ";";
	}
	return log;
}
run();
)JAI" }, "get 1\nout\nget 101\nout\nget 201\nout\nget 301\nout\nget 401\nout\nget 501\nout\n1,101,101;201,301,301;401,501,501;|", "a printing getter, a printing body that writes the read field, both");
		});

		test("a_subclass_in_the_handle_reads_as_the_store_reads_it", [this]() {
			// the input handle holds a subclass instance: one without an accessor, one whose _get_value prints and answers its own number,
			// then a reload of the plain subclass alone gives it such an accessor
			all_steps({ constraint_prelude() + R"JAI(
class Plain : Var { Plain(int v) : super(v) {} }
class Loud : Var { Loud(int v) : super(v) {} int _get_value() { print("loud"); return 40; } }
function run(shared_ptr<Var> in) -> string {
	shared_ptr<Var> b = new Var(0);
	shared_ptr<Eq> e = new Eq(in, b);
	string log = "";
	for (int i = 0; i < 3; ++i) { e.execute(); log += to_string(b.value) + ","; b.value = 0; }
	return log;
}
run(new Plain(5)) + run(new Loud(6));
)JAI", "class Plain : Var { Plain(int v) : super(v) {} int _get_value() { print(\"reloaded\"); return 70; } }\nrun(new Plain(5));" },
				"loud\nloud\nloud\nreloaded\nreloaded\nreloaded\n5,5,5,40,40,40,|70,70,70,|", "a subclass instance, an accessor, an accessor added by a reload");
		});

		test("a_class_value_field_copies_as_the_store_copies_it", [this]() {
			all_steps({ R"JAI(
string LOG = "";
class Big { int n = 0; Big() {} Big(const Big& o) { n = o.n; LOG += "copy" + to_string(n) + " "; } void operator=(const Big& o) { n = o.n; LOG += "assign" + to_string(n) + " "; } }
class Var { Big b = Big(); }
class Eq {
	shared_ptr<Var> v1 = null; shared_ptr<Var> v2 = null;
	Eq(shared_ptr<Var> a, shared_ptr<Var> c) { v1 = a; v2 = c; }
	shared_ptr<Var> input() { return v1; }
	shared_ptr<Var> output() { return v2; }
	void execute() { output().b = input().b; }
}
function run() -> string {
	shared_ptr<Var> a = new Var(); shared_ptr<Var> c = new Var();
	shared_ptr<Eq> e = new Eq(a, c);
	for (int i = 1; i < 4; ++i) { a.b.n = i; e.execute(); LOG += to_string(c.b.n) + "; "; }
	return LOG;
}
run();
)JAI" }, "assign1 1; assign2 2; assign3 3; |", "a class value through the store");
		});

		test("a_class_value_the_target_call_changes_stores_as_the_store_reads_it", [this]() {
			// output() changes the member of the class value the store's value reads, before it returns: read directly, and through a
			// reference parameter naming that field
			all_steps({ R"JAI(
string LOG = "";
class Big { int n = 0; Big() {} Big(const Big& o) { n = o.n; LOG += "copy" + to_string(n) + " "; } void operator=(const Big& o) { n = o.n; LOG += "assign" + to_string(n) + " "; } }
class Var { Big b = Big(); }
class Eq {
	shared_ptr<Var> v1 = null; shared_ptr<Var> v2 = null;
	Eq(shared_ptr<Var> a, shared_ptr<Var> c) { v1 = a; v2 = c; }
	shared_ptr<Var> input() { return v1; }
	shared_ptr<Var> output() { v1.b.n = 7; return v2; }
	void execute() { output().b = input().b; }
	void from(Big& src) { output().b = src; }
}
function run() -> string {
	shared_ptr<Var> a = new Var(); shared_ptr<Var> c = new Var();
	shared_ptr<Eq> e = new Eq(a, c);
	for (int i = 1; i < 4; ++i) {
		a.b.n = i; e.execute(); LOG += to_string(c.b.n) + "; ";
		a.b.n = i + 20; e.from(a.b); LOG += to_string(c.b.n) + "; ";
	}
	return LOG;
}
run();
)JAI" }, "assign7 7; assign7 7; assign7 7; assign7 7; assign7 7; assign7 7; |", "a class value whose member the target's call changes, read directly and through a reference parameter");
		});

		test("a_redefined_target_method_takes_the_real_call", [this]() {
			all_steps({ constraint_prelude() + R"JAI(
shared_ptr<Var> a = new Var(4); shared_ptr<Var> b = new Var(0);
shared_ptr<Eq> e = new Eq(a, b);
function run() -> string { string log = ""; for (int i = 0; i < 3; ++i) { a.value = i + 10; e.execute(); log += to_string(b.value) + ","; } return log; }
run();
)JAI", "class Eq {\n\tshared_ptr<Var> v1 = null; shared_ptr<Var> v2 = null; int direction = 1;\n\tEq(shared_ptr<Var> x, shared_ptr<Var> y) { v1 = x; v2 = y; }\n"
				"\tshared_ptr<Var> input() { return v1; }\n\tshared_ptr<Var> output() { print(\"redefined\"); return v1; }\n"
				"\tvoid execute() { output().value = input().value + 1; }\n\tvoid mark_inputs(int mark) { input().mark = mark; }\n\tvoid bump() { output().value += input().value; }\n}\nrun();" },
				"redefined\nredefined\nredefined\n10,11,12,|12,12,12,|", "the target's method redefined between rounds");
		});

		test("a_value_the_block_cannot_spill_keeps_the_target_call", [this]() {
			// the value is a call no graft takes: it stands before the target's call and cannot move into a temp ahead of a body, so both stay
			all_steps({ constraint_prelude() + R"JAI(
int TICKS = 0;
function slow(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += i; } TICKS += 1; return s; }
class Eq2 : Eq { Eq2(shared_ptr<Var> a, shared_ptr<Var> b) : super(a, b) {} void execute() override { output().value = slow(input().value); } }
function run() -> string {
	shared_ptr<Var> a = new Var(4); shared_ptr<Var> b = new Var(0);
	shared_ptr<Eq2> e = new Eq2(a, b);
	string log = "";
	for (int i = 0; i < 3; ++i) { a.value = i + 3; e.execute(); log += to_string(b.value) + ","; }
	return log + to_string(TICKS);
}
run();
)JAI" }, "3,6,10,3|", "a value that is a kept call");
		});

		test("a_member_read_before_a_call_in_a_loop_keeps_the_block", [this]() {
			// the member read of a parameter's instance lands by the member temp a block takes, so the call grafts and the loop closes
			const std::string script = R"JAI(
class Obj { int v = 3; int w = 5; }
int helper(int x) { return (x & 7) + 1; }
int run(shared_ptr<Obj> p, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += p.v + helper(i); } return s; }
shared_ptr<Obj> P = make_shared<Obj>();
to_string(run(P, 50)) + "," + to_string(run(P, 7));
)JAI";
			all_steps({ script }, "369,49|", "a member read before a call in a loop");
		});

		test("order_and_views_hold_inside_a_loop", [this]() {
			// in a loop: a getter on the read field prints, the grafted callee writes the field the store reads, a class value's member
			// changes under the read
			all_steps({ R"JAI(
string LOG = "";
class Big { int n = 0; Big() {} Big(const Big& o) { n = o.n; LOG += "copy "; } void operator=(const Big& o) { n = o.n; LOG += "assign" + to_string(n) + " "; } }
class Var { int raw = 0; Big b = Big(); int _get_value() { LOG += "get" + to_string(raw) + " "; return raw; } }
int bump(shared_ptr<Var> v) { v.raw = v.raw + 10; v.b.n = 77; return 1; }
function run(shared_ptr<Var> a, shared_ptr<Var> c, int n) -> string {
	int s = 0;
	for (int i = 0; i < n; ++i) {
		a.raw = i;
		s += a.value + bump(a);
		c.b = a.b;
	}
	return to_string(s) + " " + to_string(c.b.n) + " " + LOG;
}
run(make_shared<Var>(), make_shared<Var>(), 3);
)JAI" }, "6 77 get0 assign77 get1 assign77 get2 assign77 |", "order and views in a loop");
		});
	}
};

}

using store_target_graft_tests = jai::foundry::tests::store_target_graft_tests;
FOUNDRY_REGISTER(store_target_graft_tests)
