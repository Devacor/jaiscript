// A by-value handle parameter takes an argument the checker typed by a declaration of that very handle: a local, a parameter, a bare field or
// a field read through a typed handle. The graft evaluates the arguments as the call does, each taken where it is evaluated and held on the
// operand stack until the last one ran, then binds them in order by the parameter's own lane, so whatever a field holds at run time (null, a
// subclass's handle, a value a host wrote past the field's declaration) binds, converts or is refused as the call binds it, and a getter a
// later argument runs sees every count and lifetime the call shows it. Every case holds the interpreter, the vm and the vm-reference backend
// to one stated text, the vm again with a row declined every nth time where the build carries the lever, and asks the listing whether the
// call grafted.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class handle_argument_graft_tests : public suite {
public:
	handle_argument_graft_tests() : suite("Handle Argument Graft") {}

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

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label, bool interpreter = true) {
		const std::string oracle = run_steps(which::vm_reference, steps);
		check_eq(expected, oracle, label + ": expected");
		if (interpreter) { check_eq(oracle, run_steps(which::interp, steps), label + ": interpreter"); }
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static size_t count(const std::string& text, const std::string& what) {
		size_t n = 0;
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) { ++n; }
		return n;
	}

	// strengths compared through free functions of handle parameters, called with fields
	static std::string strength_prelude() {
		return R"JAI(
class Strength {
	int value = 0;
	Strength(int v) { value = v; }
}
class Weaker : Strength { Weaker(int v) : super(v + 10) {} }
bool stronger(shared_ptr<Strength> s1, shared_ptr<Strength> s2) { return s1.value < s2.value; }
bool weaker(shared_ptr<Strength> s1, shared_ptr<Strength> s2) { return s1.value > s2.value; }
shared_ptr<Strength> weakest_of(shared_ptr<Strength> s1, shared_ptr<Strength> s2) { return weaker(s1, s2) ? s1 : s2; }
int counted(shared_ptr<Strength> s) { return s.use_count(); }
class Var { shared_ptr<Strength> walk = null; Var(shared_ptr<Strength> w) { walk = w; } }
class Link {
	shared_ptr<Strength> strength = null;
	shared_ptr<Var> v1 = null;
	int picked = 0;
	Link(shared_ptr<Strength> s, shared_ptr<Var> v) { strength = s; v1 = v; }
	void choose() { picked = stronger(strength, v1.walk) ? 1 : 2; }
	int weakness() { shared_ptr<Var> v = v1; return weakest_of(strength, v.walk).value; }
	int held() { return counted(strength) * 10 + counted(v1.walk); }
}
)JAI";
	}

	// a later argument's getter that reads the earlier argument's count, rebinds the field it was read from, or raises after dropping it
	static std::string getter_prelude() {
		return R"JAI(
string log = "";
class Str { int sv = 0; string tag = ""; Str(int v, string t) { sv = v; tag = t; } ~Str() { log += "~" + tag + " "; } }
bool stronger(shared_ptr<Str> a, shared_ptr<Str> b) { log += "in:" + to_string(a.use_count()) + " "; return a.sv < b.sv; }
class Var { shared_ptr<Str> walk = null; }
class Owner {
	shared_ptr<Str> strength = null;
	shared_ptr<Var> v = null;
	int picks = 0;
	void pick() { if (stronger(strength, v.walk)) { ++picks; } }
	void guarded() { try { pick(); } catch (e) { log += "caught "; } log += "after "; }
	void local_catch() { try { if (stronger(strength, v.walk)) { ++picks; } } catch (e) { log += "caught "; } log += "after "; }
	void pick_loop(int n) { for (int i = 0; i < n; ++i) { if (stronger(strength, v.walk)) { ++picks; } } }
	void guarded_loop(int n) { try { pick_loop(n); } catch (e) { log += "caught "; } log += "after "; }
	void catch_loop(int n) { try { for (int i = 0; i < n; ++i) { if (stronger(strength, v.walk)) { ++picks; } } } catch (e) { log += "caught "; } log += "after "; }
	void loop_catch(int n) { for (int i = 0; i < n; ++i) { try { if (stronger(strength, v.walk)) { ++picks; } } catch (e) { log += "caught "; } log += "after "; } }
}
shared_ptr<Owner> o = make_shared<Owner>();
class Trap : Var {
	shared_ptr<Str> _get_walk() { log += "get:" + to_string(o.strength.use_count()) + " "; o.strength = make_shared<Str>(9, "new"); return make_shared<Str>(5, "w"); }
}
class Boom : Var {
	shared_ptr<Str> _get_walk() { o.strength = null; throw "boom"; }
}
)JAI";
	}

	void forge_tests() override {
		test("a_field_argument_of_a_handle_parameter_grafts", [this]() {
			const std::string script = strength_prelude() + R"JAI(
shared_ptr<Strength> a = make_shared<Strength>(3);
shared_ptr<Strength> b = make_shared<Strength>(5);
shared_ptr<Link> l = make_shared<Link>(a, make_shared<Var>(b));
string out = "";
l.choose(); out += to_string(l.picked) + "," + to_string(l.weakness()) + "," + to_string(l.held()) + " ";
l.strength = make_shared<Weaker>(1);
l.choose(); out += to_string(l.picked) + "," + to_string(l.weakness()) + "," + to_string(l.held()) + " ";
out;)JAI";
			all_steps({script}, "1,5,33 2,11,23 |", "the grafts");
			const std::string l = listing(script);
			check_eq(size_t(0), count(l, "an unproven argument"), "no call is kept for a handle argument's proof:\n" + l);
			check_eq(size_t(0), count(l, "a value argument a later argument may write"), "no call is kept for a later member read:\n" + l);
		});

		test("a_later_getter_sees_what_the_call_shows_it", [this]() {
			// the getter reads the earlier argument's count, rebinds the field it was read from, and the callee sees the value taken first
			const std::string script = getter_prelude() + R"JAI(
o.strength = make_shared<Str>(3, "old");
o.v = make_shared<Trap>();
o.pick();
log + to_string(o.picks);)JAI";
			all_steps({script}, "get:2 in:1 ~w ~old 1|", "a rebinding getter");
		});

		test("a_raise_in_a_later_argument_drops_the_earlier_one_where_the_call_does", [this]() {
			// the earlier argument dies before the handler runs, in the frame that catches and in an outer one; a null base raises in place
			const std::string script = getter_prelude() + R"JAI(
o.strength = make_shared<Str>(4, "s4");
o.v = make_shared<Boom>();
o.guarded();
log += "| ";
o.strength = make_shared<Str>(5, "s5");
o.local_catch();
log += "| ";
o.strength = make_shared<Str>(6, "s6");
o.v = null;
o.local_catch();
log + to_string(o.picks);)JAI";
			all_steps({script}, "~s4 caught after | ~s5 caught after | caught after 0|", "a raising getter");
		});

		test("in_a_loop_a_later_getter_sees_what_the_call_shows_it", [this]() {
			// each turn's getter reads the earlier argument's count and rebinds the field it was read from; the callee sees the value taken first
			const std::string script = getter_prelude() + R"JAI(
o.strength = make_shared<Str>(3, "old");
o.v = make_shared<Trap>();
o.pick_loop(2);
log + to_string(o.picks);)JAI";
			all_steps({script}, "get:2 in:1 ~w ~old get:2 in:1 ~w ~new 1|", "a rebinding getter in a loop");
		});

		test("in_a_loop_a_raise_in_a_later_argument_drops_the_earlier_one_where_the_call_does", [this]() {
			// the earlier argument dies before the handler runs: a handler in an outer frame, one in the frame around the loop, one inside it
			const std::string script = getter_prelude() + R"JAI(
o.strength = make_shared<Str>(4, "s4");
o.v = make_shared<Boom>();
o.guarded_loop(3);
log += "| ";
o.strength = make_shared<Str>(5, "s5");
o.catch_loop(3);
log += "| ";
o.strength = make_shared<Str>(6, "s6");
o.loop_catch(2);
log + to_string(o.picks);)JAI";
			all_steps({script}, "~s4 caught after | ~s5 caught after | ~s6 caught after caught after 0|", "a raising getter in a loop");
			const std::string l = listing(script);
			check_eq(size_t(0), count(l, "a value argument a later argument may write"), "no call is kept for a later member read in a loop:\n" + l);
		});

		test("in_a_loop_every_argument_the_calls_lean_bind_takes_binds_as_it_does", [this]() {
			// one loop per kind, none of which keeps a call: a handle of the parameter's class, a null handle local, a string and an array bind
			// from the operand stack by the call's lean bind; a class value is the caller's variable; a subclass's handle and a
			// var parameter keep the call
			const std::string script = R"JAI(
class Node { int v = 0; Node(int x) { v = x; } }
class Sub : Node { Sub(int x) : super(x) {} }
class P { int a = 2; int b = 5; }
int fh(shared_ptr<Node> x) { return x.v; }
int fz(shared_ptr<Node> x) { return 7; }
int fs(string s) { return s.size(); }
int fa(array<int> a) { return a[0]; }
int fp(P p) { return p.a + p.b; }
int fv(var x) { return 1; }
int run_handle(int n) { shared_ptr<Node> h = make_shared<Node>(3); int s = 0; for (int i = 0; i < n; ++i) { s += fh(h); } return s * 10 + h.use_count(); }
int run_null(int n) { shared_ptr<Node> z = null; int s = 0; for (int i = 0; i < n; ++i) { s += fz(z); } return s; }
int run_string(int n) { string t = "abcd"; int s = 0; for (int i = 0; i < n; ++i) { s += fs(t); } return s; }
int run_array(int n) { array<int> a = [7, 2, 3]; int s = 0; for (int i = 0; i < n; ++i) { s += fa(a); } return s; }
int run_value(int n) { P q; int s = 0; for (int i = 0; i < n; ++i) { s += fp(q); } return s; }
int run_sub(int n) { shared_ptr<Sub> d = make_shared<Sub>(4); int s = 0; for (int i = 0; i < n; ++i) { s += fh(d); } return s * 10 + d.use_count(); }
int run_var(int n) { shared_ptr<Node> h = make_shared<Node>(3); int s = 0; for (int i = 0; i < n; ++i) { s += fv(h) + fv(i); } return s * 10 + h.use_count(); }
to_string(run_handle(3)) + " " + to_string(run_null(3)) + " " + to_string(run_string(3)) + " " + to_string(run_array(3)) + " " + to_string(run_value(3)) + " " +
	to_string(run_sub(3)) + " " + to_string(run_var(3));)JAI";
			all_steps({script}, "91 21 12 21 21 121 61|", "every kind in a loop");
			const std::string l = listing(script);
			for (const char* fn : { "run_handle", "run_null", "run_string", "run_array" }) {
				const size_t at = l.find(std::string("== ") + fn + " ");
				check_true(at != std::string::npos, std::string(fn) + " is listed:\n" + l);
				if (at == std::string::npos) { continue; }
			}
		});

		test("a_null_or_a_field_a_host_wrote_binds_as_the_call_binds_it", [this]() {
			// a null field binds, and its member read raises in the callee's body; an int a host wrote past the field's declaration is refused
			// by the parameter's own conversion with the call's text
			const std::string prelude = strength_prelude() + R"JAI(
shared_ptr<Strength> a = make_shared<Strength>(3);
shared_ptr<Link> l = make_shared<Link>(null, make_shared<Var>(a));
function attempt() -> string { try { l.choose(); return to_string(l.picked); } catch (e) { return "" + e; } }
0;)JAI";
			auto sequence = [&](which w, uint32_t miss_every) {
				auto e = make_for(w, miss_every);
				std::string out;
				try {
					e->execute(prelude);
					out += e->execute("attempt();").to_string() + "|";
					auto instance = e->execute("l").as<jai::strong_ptr<jai::class_instance>>();
					instance->set_field_unchecked(detail::engine_access::symbolize(*e, "strength"), jai::script_value(int64_t(7), e.get()));
					out += e->execute("attempt();").to_string() + "|";
					instance->set_field_unchecked(detail::engine_access::symbolize(*e, "strength"), e->execute("make_shared<Weaker>(0)"));
					out += e->execute("attempt();").to_string() + "|";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string oracle = sequence(which::vm_reference, 0);
			check_true(oracle.find("Cannot access 'value' on null ('s1' is null)") != std::string::npos, "the null raises in the body:\n" + oracle);
			check_eq(oracle, sequence(which::interp, 0), "the interpreter");
			check_eq(oracle, sequence(which::vm, 0), "the graft's bind");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, sequence(which::vm, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("a_redefined_callee_takes_the_real_call", [this]() {
			const std::vector<std::string> steps = {
				strength_prelude() + R"JAI(
shared_ptr<Link> l = make_shared<Link>(make_shared<Strength>(3), make_shared<Var>(make_shared<Strength>(5)));
l.choose();
l.picked;)JAI",
				"bool stronger(shared_ptr<Strength> s1, shared_ptr<Strength> s2) { return s1.value > s2.value; }\nl.choose();\nl.picked;",
			};
			all_steps(steps, "1|2|", "the redefinition");
		});

		test("a_handle_result_passed_on_counts_once", [this]() {
			// a graft's handle result handed to a handle parameter is moved there, as the call's result is: one count while a later argument
			// and the callee run
			const std::string script = R"JAI(
class Node { int id = 0; Node(int i) { id = i; } }
class Pair {
	shared_ptr<Node> first_node = null;
	Pair(shared_ptr<Node> f) { first_node = f; }
	shared_ptr<Node> first() { return first_node; }
}
int bumps = 0;
function bump(shared_ptr<Node> watched) -> int { bumps = bumps * 10 + watched.use_count(); return 1; }
function two(shared_ptr<Node> n, int k) -> int { return n.use_count() * 10 + k; }
function main() -> string {
	shared_ptr<Node> x = make_shared<Node>(1);
	shared_ptr<Pair> p = make_shared<Pair>(x);
	string out = to_string(two(p.first(), bump(x)));
	return out + "," + to_string(bumps) + "," + to_string(x.use_count());
}
main();)JAI";
			all_steps({script}, "31,4,2|", "a method's handle result as a function's argument");
			std::string method = script;
			method.replace(method.find("function two(shared_ptr<Node> n, int k) -> int"), std::string("function two(shared_ptr<Node> n, int k) -> int").size(), "class Box { int two(shared_ptr<Node> n, int k) { return n.use_count() * 10 + k; } }\nfunction unused(shared_ptr<Node> n, int k) -> int");
			method.replace(method.find("to_string(two("), std::string("to_string(two(").size(), "to_string(make_shared<Box>().two(");
			all_steps({method}, "31,4,2|", "a method's handle result as a method's argument");
		});
	}
};

}

using handle_argument_graft_tests = jai::foundry::tests::handle_argument_graft_tests;
FOUNDRY_REGISTER(handle_argument_graft_tests)
