// An assignment is an lvalue, its target (the guide's "What names storage"), so a consumed one is read as a copy of what the
// target now holds: `var g = (o = a);` copies `o`, never sharing `a`'s storage or `o`'s. V's copy constructor adds 1000, so
// every copy shows. Every case is one text on the interpreter, the vm and the vm's reference mode.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class assignment_value_tests : public suite {
public:
	assignment_value_tests() : suite("Assignment Values") {}

	static constexpr const char* k_prelude = R"JAI(
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; } }
function row(int i) -> array<V> { array<V> out = []; out.push(V(i)); return out; }
)JAI";

	static std::string run_on(int mode, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
		if (mode == 2) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		try { return e->execute(std::string(k_prelude) + script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		static constexpr const char* k_modes[] = { "interpreter", "vm", "vm-reference" };
		for (int mode = 0; mode < 3; ++mode) {
			check_eq(expected, run_on(mode, script), what + ": " + k_modes[mode]);
		}
	}

	void forge_tests() override {
		test("a_consumed_assignment_to_a_variable_copies_the_variable", [this]() {
			everywhere(R"JAI(
array<V> a = row(1);
array<V> o;
var g = (o = a);
g[0].x = 7;
string s = to_string(a[0].x) + " " + to_string(o[0].x) + " " + to_string(same_object(g, a)) + " " + to_string(same_object(g, o));
var g2 = (o = row(2));
g2[0].x = 0;
s += " | " + to_string(o[0].x) + " " + to_string(same_object(g2, o));
function inside() -> string {
	array<V> b = row(1); array<V> p;
	var h = (p = b); h[0].x = 7;
	var h2 = (p = row(2)); h2[0].x = 0;
	return to_string(b[0].x) + " " + to_string(same_object(h, b)) + " " + to_string(p[0].x) + " " + to_string(same_object(h2, p));
}
function captured() -> string { array<V> c; auto f = [&]() { c[0].x = 9; }; var h = (c = row(8)); h[0].x = 0; return to_string(c[0].x) + " " + to_string(same_object(h, c)); }
var dyn = V(1);
var g3 = (dyn = row(7));
g3[0].x = 0;
s + " | " + inside() + " | " + captured() + " | " + to_string(dyn[0].x) + " " + to_string(same_object(g3, dyn))
)JAI", "1001 2001 false false | 1002 false | 1001 false 1002 false | 1008 false | 1007 false",
			           "a named and a temporary source; a global, a local, a captured local and a var");
		});

		test("a_consumed_assignment_through_a_reference_copies_the_variable_it_names", [this]() {
			everywhere(R"JAI(
class S { public: int n = 0; S(int k) { n = k; } S& operator=(const S& o) { n = o.n + 10; return this; } }
function param(array<V>& r, array<V>& a) -> string { array<V> t = (r = a); t[0].x = 9; var u = (r = row(4)); u[0].x = 9; return to_string(a[0].x) + " " + to_string(r[0].x); }
function named() -> string {
	array<V> a = row(1); var q = 0; var& r = q; var t = (r = a); t[0].x = 9;
	V v = V(1); V w = V(2); V& e = w; V c = (e = v); c.x = 9;
	S s = S(1); S z = S(2); S& k = z; S y = (k = s); y.n = 9;
	array<V> p; array<V>& pr = p; (pr = a).push(V(5));
	return to_string(a[0].x) + " " + to_string(q[0].x) + " " + to_string(v.x) + " " + to_string(w.x) + " " + to_string(s.n) + " " + to_string(z.n) + " " + to_string(a.size());
}
function converts() -> string { float f = 1.5; float& r = f; var t = (r = 7); array<float> fs = [1.5]; float& e = fs[0]; var u = (e = 7); return to_string(t / 2) + " " + to_string(u / 2); }
array<V> a = row(1); array<V> q; array<V>& r = q; array<V> t = (r = a); t[0].x = 9; float f = 1.5; float& n = f; var g = (n = 7);
string s = to_string(a[0].x) + " " + to_string(q[0].x) + " " + to_string(g / 2);
s + " | " + param(q, a) + " | " + named() + " | " + converts()
)JAI", "1001 2001 3.5 | 1001 1004 | 1001 2001 1 1 1 11 1 | 3.5 3.5",
			           "a T& parameter, a var&, a class value, one with an operator=, a receiver, a converted source; program scope too");
		});

		test("a_consumed_assignment_to_a_bare_member_copies_the_member", [this]() {
			everywhere(R"JAI(
class U { public: array<V> items; static array<V> st;
	function set_temp() -> string { var g = (items = row(3)); g[0].x = 0; return to_string(items[0].x) + " " + to_string(same_object(g, items)); }
	function set_held(array<V> h) -> string { var g = (items = h); return to_string(g[0].x) + " " + to_string(items[0].x) + " " + to_string(same_object(g, h)); }
	function set_static() -> string { var g = (st = row(4)); g[0].x = 0; return to_string(st[0].x) + " " + to_string(same_object(g, st)); }
	static function sset() -> string { var g = (st = row(5)); g[0].x = 0; return to_string(st[0].x) + " " + to_string(same_object(g, st)); } }
U u;
u.set_temp() + " | " + u.set_held(row(6)) + " | " + u.set_static() + " | " + U::sset()
)JAI", "1003 false | 3006 2006 false | 1004 false | 1005 false", "a field and a static of the method's class");
		});
	}
};

}

using assignment_value_tests = jai::foundry::tests::assignment_value_tests;
FOUNDRY_REGISTER(assignment_value_tests)
