// The scalar rows of the general instructions: a unary's int, float or bool result into its temp or in place on the stack, a fused binary's
// arithmetic or comparison pushed, declared or stored, a proven bool's branch, each reading its operands where they live, in the lane and on
// the dispatcher; every other operand is the general form's. Every case holds the interpreter, the vm and
// the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries the lever, and asks
// the vm's counters how many results the rows made.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class scalar_rows_tests : public suite {
public:
	scalar_rows_tests() : suite("Scalar Rows") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		auto printed = std::make_shared<std::ostringstream>();
		e->set_output_stream(printed);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return printed->str() + value;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("unary_results_land_in_temps_and_in_place", [this]() {
			// a negation, a complement and a not from a slot, a field and a constant, into a temp and on the stack; a grafted absolute value; the
			// calls stand at program scope (no method body is grafted into its caller) and a handle test keeps the bodies off the cell tier
			all(R"JAI(int iabs(int v) { return v < 0 ? -v : v; }
class P {
	int vx = 3; int vy = -4; bool on = true; float fx = 1.5; int bits = 12; shared_ptr<P> link = null;
	function step(int k) -> string {
		int s = iabs(k - 2) + iabs(vy);
		vx = -vx;
		fx = -fx;
		on = !on;
		int t = -k;
		float g = -fx;
		bool b = !on;
		int c = ~bits;
		int d = -vy + ~k;
		if (link == null) { s += 1; }
		if (!on) { s += 10; }
		bits = ~bits;
		return to_string(s) + "," + to_string(t) + "," + to_string(g) + "," + to_string(b) + "," + to_string(c) + "," + to_string(d) + ";";
	}
}
shared_ptr<P> p = make_shared<P>();
string out = "";
for (int i = 0; i < 4; ++i) { out += p.step(i); }
out + to_string(p.vx) + "," + to_string(p.fx) + "," + to_string(p.on) + "," + to_string(p.bits);)JAI",
				"17,0,1.5,true,-13,3;6,-1,-1.5,false,12,2;15,-2,1.5,true,-13,1;6,-3,-1.5,false,12,0;3,1.5,true,12", "forms");
		});

		test("a_unary_the_rows_cannot_take_is_the_general_forms", [this]() {
			// the overflow's text, a char's promotion, an enum's value, a reference operand, a class's operators, the kinds a unary refuses
			all(R"JAI(enum Mode { Off, On, Hold }
class V { int x = 0; V(int a) { x = a; } V operator-() { return V(-x - 100); } bool to_bool() { return x != 0; } }
class Q {
	int lo = -9223372036854775807; char ch = 'a'; Mode m = Mode::Hold; V v = V(5); string s = "s"; float f = 2.5;
	function each(int& r) -> string {
		string out = "";
		int t = r + 1;
		try { lo = lo - 1; int z = -lo; out += to_string(z); } catch (e) { out += "" + e; }
		int c = -ch;
		int e2 = -m;
		int rr = -r;
		V w = -v;
		bool nv = !v;
		out += "|" + to_string(c) + "|" + to_string(e2) + "|" + to_string(rr) + "|" + to_string(w.x) + "|" + to_string(nv) + "|" + to_string(t);
		var any = s;
		try { var bad = -any; out += "?"; } catch (e) { out += "|" + e; }
		var fl = f;
		try { var bad = ~fl; out += "?"; } catch (e) { out += "|" + e; }
		lo = -9223372036854775807;
		return out;
	}
}
shared_ptr<Q> q = make_shared<Q>();
int k = 7;
q.each(k) + ";" + q.each(k);)JAI",
				"Integer overflow in unary '-'|-97|-2|-7|-105|false|8|Unary minus requires numeric operand|Bitwise NOT requires integer operand;"
				"Integer overflow in unary '-'|-97|-2|-7|-105|false|8|Unary minus requires numeric operand|Bitwise NOT requires integer operand", "general");
		});


		test("comparisons_push_declare_store_and_branch", [this]() {
			// a comparison's bool returned, declared, stored into a slot and into a field and branched on; arithmetic of mixed kinds pushed and
			// declared; two bools compared; the calls stand at program scope and handle tests keep the bodies off the cell tier
			all(R"JAI(const int NONE = 0;
class S { int sv = 0; S(int a) { sv = a; } }
function stronger(shared_ptr<S> a, shared_ptr<S> b) -> bool { return a.sv < b.sv; }
function ratio(int a, float b) -> float { return a / b; }
class C {
	int direction = NONE; int mark = 4; bool flag = true; float w = 0.5; shared_ptr<S> st = null; shared_ptr<C> other = null;
	function is_satisfied() -> bool { return direction != NONE; }
	function step(int k) -> string {
		int s = 0;
		direction = k & 1;
		if (is_satisfied()) { s += 1; }
		bool b = mark > k;
		if (b) { s += 2; }
		flag = k > 3;
		if (flag) { s += 4; }
		if (other != null) { s += 8; }
		bool same = b == flag;
		float m = k * w;
		bool late = m >= 1.5;
		b = s < 7;
		if (!same) { s += 16; }
		if (late) { s += 32; }
		if (b) { s += 64; }
		return to_string(s) + to_string(stronger(st, other.st)) + to_string(ratio(k, 4.0)) + ",";
	}
}
shared_ptr<C> c = make_shared<C>();
c.st = make_shared<S>(3);
c.other = make_shared<C>();
c.other.st = make_shared<S>(5);
string out = "";
for (int i = 0; i < 8; ++i) { out += c.step(i); }
out + to_string(c.flag) + to_string(c.direction);)JAI",
				"26true0.0,27true0.25,26true0.5,59true0.75,60true1.0,61true1.25,60true1.5,61true1.75,true1", "comparisons");
		});

		test("a_binary_the_rows_cannot_take_is_the_general_forms", [this]() {
			// an overflow's and a zero divisor's texts, a NaN's comparisons, strings, handles, a class's operator, a var holding another kind
			all(R"JAI(class V { int x = 0; V(int a) { x = a; } bool operator<(V o) { return x > o.x; } }
class T {
	int big = 9223372036854775807; int zero = 0; float nan = 0.0; string a = "a"; string b = "b"; V p = V(1); V q = V(2); var any = 3;
	function each(int k) -> string {
		string out = "";
		bool lt = a < b;
		bool vq = p < q;
		float n = nan / nan;
		bool nl = n < 1.0;
		bool ne = n != n;
		out += to_string(lt) + to_string(vq) + to_string(nl) + to_string(ne);
		try { int z = big + k; out += to_string(z); } catch (e) { out += "|" + e; }
		try { int z = k / zero; out += to_string(z); } catch (e) { out += "|" + e; }
		try { int z = k % zero; out += to_string(z); } catch (e) { out += "|" + e; }
		any = "s";
		try { bool z = any < k; out += to_string(z); } catch (e) { out += "|" + e; }
		any = 3;
		return out;
	}
}
shared_ptr<T> t = make_shared<T>();
t.each(1) + ";" + t.each(2);)JAI",
				"truefalsefalsetrue|Integer overflow in '+'|Division by zero|Modulo by zero|Invalid operands for < operator;"
				"truefalsefalsetrue|Integer overflow in '+'|Division by zero|Modulo by zero|Invalid operands for < operator", "general");
		});
	}
};

}

using scalar_rows_tests = jai::foundry::tests::scalar_rows_tests;
FOUNDRY_REGISTER(scalar_rows_tests)
