// A method of the frame's own class declared shared_ptr<T> whose body is one return of a bare field, or of a condition between two, grafts
// as a place where the call's result is only a member's base: `call().f` reads the field's member into a temp, `call().f = v` (or a
// compound) stores through the field, each behind the method's guard with the statement as written for its fallback. Every case holds
// the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the
// build carries the lever, and asks the listing or the guard's counters whether the place was taken.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class place_graft_tests : public suite {
public:
	place_graft_tests() : suite("Place Graft") {}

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

	// a link whose input and output select one of its two variables by its direction, and the statements that use them as places
	static std::string link_prelude() {
		return R"JAI(
const int FORWARD = 1;
const int BACKWARD = -1;
class Var {
	int value = 0;
	int mark = 0;
	Var(int v) { value = v; }
}
class Link {
	shared_ptr<Var> v1 = null;
	shared_ptr<Var> v2 = null;
	int direction = FORWARD;
	Link(shared_ptr<Var> a, shared_ptr<Var> b) { v1 = a; v2 = b; }
	shared_ptr<Var> input() { return direction == FORWARD ? v1 : v2; }
	shared_ptr<Var> output() { return direction == FORWARD ? v2 : v1; }
	shared_ptr<Var> first() { return v1; }
	void execute() { output().value = input().value; }
	void mark_inputs(int mark) { input().mark = mark; }
	void bump() { output().mark += 2; ++input().mark; first().value -= 1; }
	int read() { return input().value * 10 + output().value; }
}
)JAI";
	}

	void forge_tests() override {
		test("a_member_read_and_a_store_land_as_places", [this]() {
			const std::string script = link_prelude() + R"JAI(
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Var> b = make_shared<Var>(4);
shared_ptr<Link> l = make_shared<Link>(a, b);
string out = "";
for (int k = 0; k < 2; ++k) {
	l.execute(); l.mark_inputs(k + 5); l.bump();
	out += to_string(a.value) + "," + to_string(b.value) + "," + to_string(a.mark) + "," + to_string(b.mark) + "," + to_string(l.read()) + "," + to_string(a.use_count()) + " ";
	l.direction = BACKWARD;
}
out;)JAI";
			all_steps({script}, "2,3,6,2,23,2 2,3,8,7,32,2 |", "the places");
			run_steps(which::vm, {script}, 0);
		});

		test("a_null_field_raises_as_the_calls_null_result", [this]() {
			// the member's base stands for the call: the text names the call's null result, at the caller's statement and line, and a
			// trace names no frame of the callee (the call returned before its result's member was reached)
			const std::vector<std::string> steps = {
				link_prelude() + R"JAI(
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Link> l = make_shared<Link>(a, null);
function attempt(shared_ptr<Link> q, int which) -> string {
	try {
		if (which == 0) { q.execute(); }
		else if (which == 1) { q.mark_inputs(1); }
		else if (which == 2) { q.bump(); }
		else { return to_string(q.read()); }
		return "ok";
	} catch (e) { return "" + e; }
}
string out = "";
for (int d = 0; d < 2; ++d) {
	for (int w = 0; w < 4; ++w) { out += attempt(l, w) + "; "; }
	l.direction = BACKWARD;
}
out;)JAI",
				"l.execute();",
				"l.direction = FORWARD;\nl.read();",
			};
			const std::string store = "Cannot assign to 'value' on null ('output(...)' returned null)";
			const std::string oracle = run_steps(which::interp, steps);
			check_true(oracle.find(store) != std::string::npos, "the store's text names the call:\n" + oracle);
			check_true(oracle.find("Cannot access 'value' on null ('input(...)' returned null)") != std::string::npos, "and so does the read's:\n" + oracle);
			all_steps(steps, oracle, "the null bases");
		});

		test("a_field_a_host_wrote_past_its_declaration_takes_the_call", [this]() {
			// set_field_unchecked: a handle of a subclass stamped as the subclass, then an int. The guard takes neither as the place (the
			// call's return would convert the one and refuse the other), so the call answers: the subclass's value, the return's own text
			const std::string prelude = link_prelude() + R"JAI(
class Sub : Var { Sub(int v) : super(v) {} }
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Var> b = make_shared<Var>(4);
shared_ptr<Link> l = make_shared<Link>(a, b);
shared_ptr<Sub> s = make_shared<Sub>(9);
function probe(shared_ptr<Link> q) -> string { try { q.execute(); return to_string(q.read()) + ":" + to_string(q.v2.value); } catch (e) { return "" + e; } }
0;)JAI";
			auto sequence = [&](which w, uint32_t miss_every) {
				auto e = make_for(w, miss_every);
				std::string out;
				try {
					e->execute(prelude);
					auto instance = e->execute("l").as<jai::strong_ptr<jai::class_instance>>();
					const uint64_t v1 = detail::engine_access::symbolize(*e, "v1");
					out += e->execute("probe(l);").to_string() + "|";
					instance->set_field_unchecked(v1, e->execute("s"));
					out += e->execute("probe(l);").to_string() + "|";
					instance->set_field_unchecked(v1, jai::script_value(int64_t(7), e.get()));
					out += e->execute("probe(l);").to_string() + "|";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string oracle = sequence(which::interp, 0);
			check_eq("33:3|99:9|Cannot return int from 'input' (declared -> shared_ptr<Var>)|", oracle, "the oracle");
			check_eq(oracle, sequence(which::vm, 0), "the guard's field check");
			check_eq(oracle, sequence(which::vm, 0), "the guard's field check, counted");
			check_eq(oracle, sequence(which::vm_reference, 0), "the call");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, sequence(which::vm, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("user_code_in_the_member_access_takes_the_call", [this]() {
			// a subclass with an accessor over the member: its getter and setter run while the call's result holds the handle (a count
			// they could observe); the guard refuses that class and the call runs. A member declared a class value keeps the
			// call at compile time (its store would run an assignment)
			const std::vector<std::string> steps = {
				R"JAI(
string log = "";
class Probe { int value = 0; }
class Loud : Probe {
	int _get_value() { log += "get "; return 5; }
	void _set_value(int v) { log += "set" + to_string(v) + " "; }
}
class Box { int n = 0; Box(int a) { n = a; } }
class Pick {
	shared_ptr<Probe> p1 = null;
	shared_ptr<Probe> p2 = null;
	bool left = true;
	Pick(shared_ptr<Probe> a, shared_ptr<Probe> b) { p1 = a; p2 = b; }
	shared_ptr<Probe> input() { return left ? p1 : p2; }
	shared_ptr<Probe> output() { return left ? p2 : p1; }
	void execute() { output().value = input().value + 1; }
}
class Holder { Box box = Box(1); }
class HoldLink {
	shared_ptr<Holder> h = null;
	HoldLink(shared_ptr<Holder> a) { h = a; }
	shared_ptr<Holder> held() { return h; }
	void swap() { held().box = Box(held().box.n + 5); }
}
shared_ptr<Probe> x = make_shared<Loud>();
shared_ptr<Probe> y = make_shared<Probe>();
shared_ptr<Pick> p = make_shared<Pick>(x, y);
p.execute(); p.left = false; p.execute();
shared_ptr<HoldLink> hl = make_shared<HoldLink>(make_shared<Holder>());
hl.swap();
log + to_string(x.value) + "," + to_string(y.value) + "," + to_string(hl.h.box.n);)JAI",
			};
			const std::string oracle = run_steps(which::interp, steps);
			all_steps(steps, oracle, "the accessors");
			run_steps(which::vm, steps, 0);
		});

		test("the_value_runs_before_the_target", [this]() {
			// E2 before E1: a value that moves the direction runs before the output is selected, and a value read from a global that the
			// statement's store may reach is taken before it
			const std::vector<std::string> steps = {
				link_prelude() + R"JAI(
int g = 40;
class Turn : Link {
	Turn(shared_ptr<Var> a, shared_ptr<Var> b) : super(a, b) {}
	int flip() { direction = -direction; return 7; }
	void run() { output().value = flip(); output().mark = g; output().value += input().value; }
}
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Var> b = make_shared<Var>(4);
shared_ptr<Turn> t = make_shared<Turn>(a, b);
t.run();
to_string(a.value) + "," + to_string(b.value) + "," + to_string(a.mark) + "," + to_string(b.mark);)JAI",
			};
			all_steps(steps, "11,4,40,0|", "the order");
		});

		test("a_redefined_method_takes_the_real_call", [this]() {
			// the base class defined again with another input and output: the subclass's method compiled the places, its receiver's class now
			// resolves the names to other bodies, and the guard sends the statement to the calls as written, for an instance made before the
			// redefinition and one made after it
			const std::vector<std::string> steps = {
				link_prelude() + R"JAI(
class Eq : Link {
	Eq(shared_ptr<Var> a, shared_ptr<Var> b) : super(a, b) {}
	void run() { output().value = input().value; }
}
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Var> b = make_shared<Var>(4);
shared_ptr<Eq> e = make_shared<Eq>(a, b);
e.run();
to_string(a.value) + "," + to_string(b.value);)JAI",
				R"JAI(
class Link {
	shared_ptr<Var> v1 = null;
	shared_ptr<Var> v2 = null;
	int direction = FORWARD;
	Link(shared_ptr<Var> a, shared_ptr<Var> b) { v1 = a; v2 = b; }
	shared_ptr<Var> input() { return v2; }
	shared_ptr<Var> output() { return v1; }
}
b.value = 5;
e.run();
to_string(a.value) + "," + to_string(b.value);)JAI",
				"b.value = 6;\ne = make_shared<Eq>(a, b);\ne.run();\nto_string(a.value) + \",\" + to_string(b.value);",
			};
			all_steps(steps, "3,3|5,5|6,6|", "the redefinition");
			run_steps(which::vm, steps, 0);
		});

		test("a_place_inside_a_loop_grafts_where_the_loop_stays_open", [this]() {
			// the first compile, where a block may run the loop, keeps the calls (a handle result lands by no block instruction); the method
			// call leaves the loop open, and the loop compiled open grafts its places as any statement's
			const std::string script = link_prelude() + R"JAI(
class Loop : Link {
	Loop(shared_ptr<Var> a, shared_ptr<Var> b) : super(a, b) {}
	int run(int n) { for (int i = 0; i < n; ++i) { output().value += input().value; } return output().value; }
	int count(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += output().value; } return s; }
}
shared_ptr<Loop> q = make_shared<Loop>(make_shared<Var>(1), make_shared<Var>(2));
q.run(4) * 100 + q.count(3);)JAI";
			all_steps({script}, "618|", "the loops");
		});

		test("a_receiver_class_verdict_follows_a_retyped_field_a_new_subclass_a_var_field_and_a_debugger", [this]() {
			// a class whose candidate fields are declared the place type is taken on its verdict without reading the fields; a reload that
			// retypes a field, a subclass added mid-run, a field declared var and an attached debugger each send the guard back to its reads
			const std::string warm = link_prelude() + R"JAI(
shared_ptr<Var> a = make_shared<Var>(3);
shared_ptr<Var> b = make_shared<Var>(4);
shared_ptr<Link> l = make_shared<Link>(a, b);
for (int k = 0; k < 3; ++k) { l.execute(); }
to_string(l.read());)JAI";
			const std::string retyped = R"JAI(
class Other { int value = 70; }
class Link {
	shared_ptr<Var> v1 = null;
	var v2 = null;
	int direction = FORWARD;
	Link(shared_ptr<Var> a, shared_ptr<Var> b) { v1 = a; v2 = b; }
	shared_ptr<Var> input() { return direction == FORWARD ? v1 : v2; }
	shared_ptr<Var> output() { return direction == FORWARD ? v2 : v1; }
	void execute() { output().value = input().value; }
	int read() { return input().value * 10 + output().value; }
}
to_string(l.read());)JAI";
			all_steps({warm, retyped, "l.v2 = make_shared<Other>();\nto_string(l.read());"}, "33|33|throw:Cannot return Other from 'output' (declared -> shared_ptr<Var>)|", "a reload retypes a candidate field var, then it holds another class");
			const std::string subclass = "class Big : Var { int extra = 1; Big(int v) : super(v) {} }\nl.v2 = make_shared<Big>(9);\nl.execute();\nto_string(l.read()) + \",\" + to_string(l.v2.value);";
			all_steps({warm, subclass}, "33|33,3|", "a subclass added mid-run, its instance in a candidate field");
			const std::string var_field = R"JAI(
class Var { int value = 0; Var(int v) { value = v; } }
class Other { int value = 50; }
class Loose {
	var v1 = null;
	Loose(shared_ptr<Var> a) { v1 = a; }
	shared_ptr<Var> first() { return v1; }
	int read() { return first().value; }
}
shared_ptr<Loose> q = make_shared<Loose>(make_shared<Var>(5));
int s = 0;
for (int k = 0; k < 3; ++k) { s += q.read(); }
to_string(s);)JAI";
			all_steps({var_field, "q.v1 = make_shared<Other>();\nto_string(q.read());"}, "15|throw:Cannot return Other from 'first' (declared -> shared_ptr<Var>)|", "a field declared var keeps the guard's reads");
			const std::string oracle = run_steps(which::interp, {warm});
			auto e = make_for(which::vm);
			e->debugger().set_enabled(true);
			std::string debugged;
			try { debugged = e->execute(warm).to_string() + "|"; } catch (const std::exception& ex) { debugged = std::string("throw:") + ex.what() + "|"; }
			check_eq(oracle, debugged, "an enabled debugger: the calls as written");
		});
	}
};
}

using place_graft_tests = jai::foundry::tests::place_graft_tests;
FOUNDRY_REGISTER(place_graft_tests)
