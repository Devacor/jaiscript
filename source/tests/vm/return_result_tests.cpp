// What a return hands its caller: the result each route of the vm's return lands (a null into a handle type, a handle out of its own
// slot or a field, a reference, a converted value) is the interpreter's, with the same type, holders, destructor order and error text,
// on the interpreter, the vm and the vm-reference backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class return_result_tests : public suite {
public:
	return_result_tests() : suite("Return Results") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
	}

	// each step executed in turn on one engine (the vm again with a row declined every nth time where the build carries the lever)
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}
	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run_steps(which::interp, steps), label + ": interpreter");
		check_eq(expected, run_steps(which::vm, steps), label + ": vm");
		check_eq(expected, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u }) { check_eq(expected, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_null_returned_into_a_handle_type_carries_the_handle_type", [this]() {
			// a null literal, a typed null local, a null field and a conditional's null out of shared_ptr<T> methods and a function, called
			// often enough that planned frames return them, from a function, the top level and a try block: each is a null of the return
			// type, a local with a destructor dies before the caller goes on, and a null receiver raises the general text
			all(R"(
				class Node { int v = 7; }
				class Noisy { string tag = ""; Noisy(string t) { tag = t; } ~Noisy() { log += "~" + tag; } }
				string log = "";
				class Box {
					shared_ptr<Node> node = new Node();
					shared_ptr<Node> gone = null;
					shared_ptr<Node> lit(int x) { switch (x) { default: return null; } }
					shared_ptr<Node> local(int x) { shared_ptr<Node> t = null; switch (x) { default: return t; } }
					shared_ptr<Node> field(int x) { switch (x) { default: return gone; } }
					shared_ptr<Node> pick(int x) { switch (x) { default: return x > 100 ? node : gone; } }
					shared_ptr<Node> noisy(int x) { Noisy n = Noisy("n" + to_string(x)); switch (x) { default: return null; } }
					shared_ptr<Node> some(int x) { switch (x % 2) { case 0: return node; default: return null; } }
					weak_ptr<Node> weak(int x) { switch (x) { default: return null; } }
				}
				shared_ptr<Node> plain(int x) { switch (x) { default: return null; } }
				string drive(shared_ptr<Box> b) {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						auto a = b.lit(i);
						auto c = b.local(i);
						auto d = b.field(i);
						auto e = b.pick(i);
						auto f = plain(i);
						auto w = b.weak(i);
						out += reflect::type_of(a) + reflect::type_of(c) + reflect::type_of(d) + reflect::type_of(e) + reflect::type_of(f) + reflect::type_of(w);
						out += to_string(a == null) + to_string(f == null) + " ";
						a = b.node;
						out += to_string(a.v) + to_string(b.node.use_count()) + " ";
						auto n = b.noisy(i);
						log += "|";
						auto s = b.some(i);
						out += reflect::type_of(s) + to_string(s == null) + ";";
					}
					return out;
				}
				shared_ptr<Box> b = new Box();
				string out = drive(b);
				for (int i = 0; i < 3; ++i) { out += reflect::type_of(b.lit(i)) + reflect::type_of(b.local(i)); }
				try {
					for (int i = 0; i < 3; ++i) { out += reflect::type_of(b.lit(i)) + to_string(b.field(i) == null); }
					out += to_string(b.lit(1).v);
				} catch (e) { out += " caught:" + e; }
				out + "|" + log;
			)", "objectobjectobjectobjectobjectweak_ptrtruetrue 72 Nodefalse;objectobjectobjectobjectobjectweak_ptrtruetrue 72 objecttrue;"
			    "objectobjectobjectobjectobjectweak_ptrtruetrue 72 Nodefalse;objectobjectobjectobjectobjectweak_ptrtruetrue 72 objecttrue;"
			    "objectobjectobjectobjectobjectobjectobjecttrueobjecttrueobjecttrue caught:Cannot access 'v' on null ('lit(...)' returned null)"
			    "|~n0|~n1|~n2|~n3|", "nulls into handle returns");
		});

		test("a_handle_returned_from_its_own_slot_or_read_elsewhere_keeps_its_holders", [this]() {
			// a handle local, a by-value parameter, a local a later local's destructor counts, a local a stored [&] lambda shares, one a
			// [=] lambda copied, one a reference rebinds, a field, a global, a static, a temporary receiver's field, a coroutine's return:
			// each result is the object the slot held, every holder counted as C++ counts it at each moment: a yielded handle belongs to
			// whoever took the step (keep, y, z and the coroutine's result are 4), a returned local has moved out by the time w dies (c3), and a
			// result only its member is read of lives to the end of the full expression (18, 6)
			all(R"(
				class Node { int v = 0; Node(int x) { v = x; } }
				string log = "";
				shared_ptr<Node> keep = make_shared<Node>(1);
				class Witness { string tag = ""; Witness(string t) { tag = t; } ~Witness() { log += tag + to_string(keep.use_count()) + " "; } }
				shared_ptr<Node> g_node = make_shared<Node>(5);
				class Box {
					shared_ptr<Node> node = make_shared<Node>(2);
					function peek = null;
					static shared_ptr<Node> shared_one = make_shared<Node>(3);
					shared_ptr<Node> local(int x) { shared_ptr<Node> t = keep; switch (x) { default: return t; } }
					shared_ptr<Node> param(shared_ptr<Node> p) { switch (p.v) { default: return p; } }
					shared_ptr<Node> witnessed(int x) { shared_ptr<Node> t = keep; Witness w = Witness("w"); switch (x) { default: return t; } }
					shared_ptr<Node> shared_by_lambda(int x) {
						shared_ptr<Node> t = keep;
						peek = [&]() { return t.v + t.use_count() * 10; };
						switch (x) { default: return t; }
					}
					shared_ptr<Node> captured_by_copy(int x) {
						shared_ptr<Node> t = keep;
						function f = [=]() { return t.use_count(); };
						switch (x) { default: return t; }
					}
					shared_ptr<Node> referenced(int x) {
						shared_ptr<Node> t = keep;
						shared_ptr<Node>& r = t;
						r = node;
						switch (x) { default: return t; }
					}
					shared_ptr<Node> field(int x) { switch (x) { default: return node; } }
					shared_ptr<Node> global(int x) { switch (x) { default: return g_node; } }
					shared_ptr<Node> stat(int x) { switch (x) { default: return shared_one; } }
					shared_ptr<Node> fresh(int x) { shared_ptr<Node> t = make_shared<Node>(x); switch (x) { default: return t; } }
				}
				shared_ptr<Box> make_box() { return make_shared<Box>(); }
				coroutine shared_ptr<Node> walk(int x) { shared_ptr<Node> t = keep; Witness w = Witness("c"); yield t; return t; }
				shared_ptr<Node> plain_local(int x) { shared_ptr<Node> t = keep; switch (x) { default: return t; } }
				string drive(shared_ptr<Box> b) {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						shared_ptr<Node> a = b.local(i);
						out += to_string(a.v) + to_string(keep.use_count());
						shared_ptr<Node> p = b.param(keep);
						out += to_string(p.v) + to_string(keep.use_count());
						shared_ptr<Node> w = b.witnessed(i);
						out += to_string(keep.use_count());
						shared_ptr<Node> l = b.shared_by_lambda(i);
						out += to_string(keep.use_count()) + to_string(b.peek());
						shared_ptr<Node> c = b.captured_by_copy(i);
						out += to_string(keep.use_count());
						shared_ptr<Node> r = b.referenced(i);
						out += to_string(r.v) + to_string(b.node.use_count());
						shared_ptr<Node> f = b.field(i);
						out += to_string(f.v) + to_string(b.node.use_count());
						shared_ptr<Node> gl = b.global(i);
						out += to_string(gl.v) + to_string(g_node.use_count());
						shared_ptr<Node> s = b.stat(i);
						out += to_string(s.v) + to_string(Box::shared_one.use_count());
						shared_ptr<Node> t = make_box().field(i);
						out += to_string(t.v) + to_string(t.use_count());
						out += to_string(b.fresh(i).use_count()) + to_string(plain_local(i).v) + to_string(keep.use_count()) + " ";
					}
					return out;
				}
				shared_ptr<Box> b = make_shared<Box>();
				string out = drive(b);
				b.peek = null;
				out += to_string(keep.use_count());
				auto h = walk(1);
				shared_ptr<Node> y = h.next();
				shared_ptr<Node> z = h.next();
				out += to_string(keep.use_count()) + to_string(h.done());
				shared_ptr<Node> rz = h.result();
				out += to_string(rz.v) + to_string(keep.use_count()) + " ";
				if (true) { shared_ptr<Node> blk = keep; out += to_string(keep.use_count()); }
				out += to_string(keep.use_count());
				try { for (int i = 0; i < 3; ++i) { out += to_string(b.local(i).v) + to_string(b.field(i).v) + to_string(keep.use_count()); } } catch (e) { out += "caught"; }
				out + "|" + log;
			)", "1213466172223523221118 1314566172223523221118 1314566172223523221118 1314566172223523221118 14true15 65126126126|w4 w5 w5 w5 c3 ",
			    "handles out of returns");
		});

		test("a_destructor_that_counts_during_a_return_sees_the_holders_cpp_has", [this]() {
			// a local, a parameter and a local of an inner block returned past a Witness whose destructor counts: the result is the one holder
			// the returned local had. The third pass runs in registers under --regvm
			all(R"(
				class Node { int v = 0; Node(int x) { v = x; } }
				string log = "";
				shared_ptr<Node> keep = make_shared<Node>(1);
				class Witness { string tag = ""; Witness(string t) { tag = t; } ~Witness() { log += tag + to_string(keep.use_count()) + " "; } }
				shared_ptr<Node> plain(int x) { shared_ptr<Node> t = keep; Witness w = Witness("p"); return t; }
				shared_ptr<Node> switched(int x) { shared_ptr<Node> t = keep; Witness w = Witness("s"); switch (x) { default: return t; } }
				shared_ptr<Node> blocked(int x) { shared_ptr<Node> t = keep; Witness w = Witness("b"); if (x >= 0) { return t; } return null; }
				shared_ptr<Node> looped(int x) { shared_ptr<Node> t = keep; Witness w = Witness("l"); for (int i = 0; i < 3; ++i) { if (i == 1) { return t; } } return null; }
				shared_ptr<Node> tried(int x) { shared_ptr<Node> t = keep; Witness w = Witness("t"); try { return t; } catch (e) { return null; } }
				shared_ptr<Node> given(shared_ptr<Node> t) { Witness w = Witness("g"); return t; }
				var untyped(int x) { shared_ptr<Node> t = keep; Witness w = Witness("u"); return t; }
				shared_ptr<Node> inner(int x) { shared_ptr<Node> t = keep; { Witness w = Witness("i"); return t; } }
				shared_ptr<Node> in_for(int x) { shared_ptr<Node> t = keep; for (int i = 0; i < 2; ++i) { Witness w = Witness("f"); return t; } return null; }
				shared_ptr<Node> second(int x) { shared_ptr<Node> t = keep; { Witness w = Witness("2"); shared_ptr<Node> u = t; return u; } }
				class Box {
					shared_ptr<Node> m(int x) { shared_ptr<Node> t = keep; Witness w = Witness("m"); return t; }
					shared_ptr<Node> ms(int x) { shared_ptr<Node> t = keep; Witness w = Witness("M"); switch (x) { default: return t; } }
				}
				void run(int n) {
					Box b = Box();
					for (int i = 0; i < n; ++i) { log += "| "; plain(i); switched(i); blocked(i); looped(i); tried(i); given(keep); untyped(i); inner(i); in_for(i); second(i); b.m(i); b.ms(i); }
				}
				run(3);
				log;
			)", "| p2 s2 b2 l2 t2 g2 u2 i2 f2 23 m2 M2 | p2 s2 b2 l2 t2 g2 u2 i2 f2 23 m2 M2 | p2 s2 b2 l2 t2 g2 u2 i2 f2 23 m2 M2 ",
			    "holders during a return");
		});

		// C++ [stmt.return]: a returned expression's temporaries die ahead of the function's locals, on whichever word they end
		test("a_returned_numbers_temporaries_die_ahead_of_the_locals", [this]() {
			all(R"JAI(string log = "";
class C { float re = 1.5; int n = 3; var any = 2.5; C(int k) { n = k; } ~C() { log += `~C${n} `; } C twice() { return C(n * 2); } }
class L { int id = 0; L(int k) { id = k; } ~L() { log += `~L${id} `; } }
class Bad { float re = 1.5; ~Bad() { log += "~Bad "; throw "bad"; } }
class Hook { function<void()> fn; float re = 1.0; Hook(function<void()> f) { fn = f; } ~Hook() { fn(); log += "~Hook "; } }
class Complex { float re = 0.0; float im = 0.0; Complex(float r, float i) { re = r; im = i; } ~Complex() { log += "~Z "; } Complex operator*(const Complex& o) { return Complex(re * o.re - im * o.im, re * o.im + im * o.re); }
	Complex conj() { return Complex(re, -im); } float norm2() { return (this * conj()).re; } }
C make(int k) { log += `m${k} `; return C(k); }
Bad bad() { return Bad(); }
Hook hook(function<void()> f) { return Hook(f); }
float outside(int k) { L l(k); return make(k).re; }
float inside(int k) { L l(k); try { return make(k).re; } catch (e) { return 0.0; } }
float in_catch(int k) { L l(k); try { throw "x"; } catch (e) { return make(k).re; } }
float behind(int k) { L l(k); try { log += "t "; } catch (e) { } return make(k).re; }
float two(int k) { L l(k); return make(k).re + make(k + 1).twice().re; }
float widened(int k) { L l(k); return make(k).n; }
float untyped(int k) { L l(k); return make(k).any; }
var undeclared(int k) { L l(k); return make(k).re; }
float chosen(int k) { L l(k); return k % 2 == 0 ? make(k).re : make(k).twice().re; }
float block(int k) { for (int i = 0; i < 3; ++i) { L l(i); if (i == 1) { return make(k).re; } } return 0.0; }
float own(int k) { float loc = 1.0; auto set = [&]() { loc = 9.0; }; return loc + hook(set).re; }
float raises(int k) { L l(k); return bad().re; }
float copied(int k) { L l(k + 5); return outside(k) + two(k) * 2.0; }
float copied_method(int k) { Complex z(float(k), 2.0); return z.norm2() + 1.0; }
string got(string name, function<var(int)> f) {
	string all = "";
	for (int i = 0; i < 40; ++i) { log = ""; string gave = ""; try { gave = `${f(i % 2)}`; } catch (e) { gave = `!${e}`; } string line = `${gave} ${log}`; if (i < 2) { all += line + "|"; } else if (!all.contains(line + "|")) { all += `pass ${i}: ${line}|`; } }
	return `${name}: ${all}\n`;
}
got("outside", outside) + got("inside", inside) + got("in a catch", in_catch) + got("behind a try", behind) + got("two", two) + got("an int as a float", widened) + got("an untyped field", untyped) + got("no declared result", undeclared) + got("a conditional", chosen) + got("a block of a loop", block) + got("a local its destructor writes", own) + got("a destructor that raises", raises) + got("inside its caller", copied) + got("a method inside its caller", copied_method);)JAI",
			    "outside: 1.5 m0 ~C0 ~L0 |1.5 m1 ~C1 ~L1 |\n"
			    "inside: 1.5 m0 ~C0 ~L0 |1.5 m1 ~C1 ~L1 |\n"
			    "in a catch: 1.5 m0 ~C0 ~L0 |1.5 m1 ~C1 ~L1 |\n"
			    "behind a try: 1.5 t m0 ~C0 ~L0 |1.5 t m1 ~C1 ~L1 |\n"
			    "two: 3.0 m0 m1 ~C2 ~C1 ~C0 ~L0 |3.0 m1 m2 ~C4 ~C2 ~C1 ~L1 |\n"
			    "an int as a float: 0.0 m0 ~C0 ~L0 |1.0 m1 ~C1 ~L1 |\n"
			    "an untyped field: 2.5 m0 ~C0 ~L0 |2.5 m1 ~C1 ~L1 |\n"
			    "no declared result: 1.5 m0 ~C0 ~L0 |1.5 m1 ~C1 ~L1 |\n"
			    "a conditional: 1.5 m0 ~C0 ~L0 |1.5 m1 ~C2 ~C1 ~L1 |\n"
			    "a block of a loop: 1.5 ~L0 m0 ~C0 ~L1 |1.5 ~L0 m1 ~C1 ~L1 |\n"
			    "a local its destructor writes: 2.0 ~Hook |2.0 ~Hook |\n"
			    "a destructor that raises: !bad ~Bad ~L0 |!bad ~Bad ~L1 |\n"
			    "inside its caller: 7.5 m0 ~C0 ~L0 m0 m1 ~C2 ~C1 ~C0 ~L0 ~L5 |7.5 m1 ~C1 ~L1 m1 m2 ~C4 ~C2 ~C1 ~L1 ~L6 |\n"
			    "a method inside its caller: 5.0 ~Z ~Z ~Z |6.0 ~Z ~Z ~Z |\n",
			    "a returned number");
		});

		test("a_yielded_handle_belongs_to_whoever_took_the_step", [this]() {
			// a local read after its yield, one that is not, a global's and a temporary's handle, a step nobody takes, a handle dropped half
			// way: a co_yield copies the local, which keeps its own holder until the body ends, and next() moves that copy out
			all(R"(
				class Node { int v = 0; Node(int x) { v = x; } }
				string log = "";
				shared_ptr<Node> keep = make_shared<Node>(1);
				void at(string where) { log += where + to_string(keep.use_count()) + " "; }
				class Witness { string tag = ""; Witness(string t) { tag = t; } ~Witness() { at(tag); } }
				coroutine shared_ptr<Node> walk(bool reads) {
					shared_ptr<Node> t = keep;
					at("in");
					yield t;
					at("on");
					if (reads) { int k = t.v; at("read"); }
					yield keep;
					at("on");
					yield make_shared<Node>(9);
					at("on");
					{ Witness w = Witness("w"); return t; }
				}
				void steps(bool reads) {
					auto h = walk(reads);
					at("made");
					shared_ptr<Node> a = h.next();
					at("a");
					h.next();
					at("left");
					shared_ptr<Node> n = h.next();
					at("n");
					log += "own" + to_string(n.use_count()) + " ";
					a = null;
					at("gone");
					shared_ptr<Node> z = h.next();
					at("z");
					shared_ptr<Node> r = h.result();
					at("r");
				}
				steps(true);
				log += "| ";
				steps(false);
				log += "| ";
				{ auto h = walk(true); shared_ptr<Node> a = h.next(); at("a"); }
				at("end");
				log;
			)", "made1 in2 a3 on3 read3 left3 on3 n3 own1 gone2 on2 w2 z3 r4 | made1 in2 a3 on3 left3 on3 n3 own1 gone2 on2 w2 z3 r4 | in2 a3 end1 ",
			    "holders of a yielded handle");
		});

		test("an_int_returned_into_a_float_return_type_converts_as_the_slot_table_converts_it", [this]() {
			// a literal, an expression, a parameter, a field and an enum's value out of float methods and a function, one past 2^53, in a
			// loop, in a try, beside the converting route's own rows (a class value through a throwing to_int, a derived value into a base
			// return type): each result is the float the table gives, and a raise inside a conversion reaches the caller's catch
			all(R"(
				enum Color { red, green, blue }
				class Meters { int n = 0; Meters(int x) { n = x; } int to_int() { if (n < 0) { throw "negative " + to_string(n); } return n * 100; } }
				class Base { int k = 1; int kind() { return k; } }
				class Derived : Base { int extra = 5; Derived() { k = 2; } }
				class Box {
					int n = 3;
					Color c = Color::blue;
					float lit(int x) { switch (x) { default: return 0; } }
					float twice(int x) { switch (x) { default: return x * 2; } }
					float param(int x) { switch (x) { default: return x; } }
					float field(int x) { switch (x) { default: return n; } }
					float shade(int x) { switch (x) { default: return c; } }
					float huge(int x) { switch (x) { default: return 9007199254740993; } }
					float kept(int x) { switch (x) { default: return 0.25; } }
					float guarded(int x) { try { if (x > 100) { throw "big"; } return x + 1; } catch (e) { return -1; } }
					int metered(Meters m) { switch (m.n) { default: return m; } }
					Base sliced(int x) { Derived d = Derived(); switch (x) { default: return d; } }
				}
				float plain(int x) { if (x > 2) { return 1; } return 0.5; }
				string show(float f) { return to_string(f) + reflect::type_of(f); }
				string drive(Box b) {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						out += show(b.lit(i)) + " " + show(b.twice(i)) + " " + show(b.param(i)) + " " + show(b.field(i)) + " " + show(b.shade(i)) + " ";
						out += show(b.huge(i)) + " " + show(b.kept(i)) + " " + show(b.guarded(i)) + " " + show(plain(i)) + " ";
						var v = b.lit(i);
						v = v + 1;
						out += to_string(v) + " " + to_string(b.metered(Meters(i))) + " ";
						Base s = b.sliced(i);
						out += to_string(s.kind()) + reflect::type_of(s) + ";";
					}
					return out;
				}
				Box b;
				string out = drive(b);
				try { out += to_string(b.metered(Meters(-4))); } catch (e) { out += " caught:" + e; }
				for (int i = 0; i < 3; ++i) { out += " " + show(b.twice(i) + b.param(i)); }
				out;
			)", "0.0float 0.0float 0.0float 3.0float 2.0float 9007199254740992.0float 0.25float 1.0float 0.5float 1.0 0 2Derived;"
			    "0.0float 2.0float 1.0float 3.0float 2.0float 9007199254740992.0float 0.25float 2.0float 0.5float 1.0 100 2Derived;"
			    "0.0float 4.0float 2.0float 3.0float 2.0float 9007199254740992.0float 0.25float 3.0float 0.5float 1.0 200 2Derived;"
			    "0.0float 6.0float 3.0float 3.0float 2.0float 9007199254740992.0float 0.25float 4.0float 1.0float 1.0 300 2Derived;"
			    " caught:negative -4 0.0float 3.0float 6.0float", "ints into float returns");
		});

		test("a_subclass_handle_returned_into_a_base_handle_type_takes_the_base_type", [this]() {
			// a Derived handle out of shared_ptr<Base> methods and a function: a field, a local, a fresh object a local holds, a var field,
			// a construction: each result is the object returned, counted and destroyed as the interpreter does, and a var holding an
			// unrelated class raises the return's own text
			all(R"(
				class Base { int k = 1; int kind() { return k; } }
				class Derived : Base { int e = 2; Derived() { k = 2; } }
				class Other { int z = 0; }
				string log = "";
				class Noisy : Derived { ~Noisy() { log += "~noisy "; } }
				class Box {
					shared_ptr<Base> b = make_shared<Base>();
					shared_ptr<Derived> d = make_shared<Derived>();
					var loose = make_shared<Derived>();
					shared_ptr<Base> exact(int x) { switch (x) { default: return b; } }
					shared_ptr<Base> up(int x) { switch (x) { default: return d; } }
					shared_ptr<Base> uplocal(int x) { shared_ptr<Derived> t = d; switch (x) { default: return t; } }
					shared_ptr<Base> fresh(int x) { shared_ptr<Derived> t = make_shared<Noisy>(); switch (x) { default: return t; } }
					shared_ptr<Base> from_var(int x) { switch (x) { default: return loose; } }
					shared_ptr<Base> made(int x) { switch (x) { default: return make_shared<Derived>(); } }
				}
				shared_ptr<Base> plain_up(shared_ptr<Derived> p) { switch (p.e) { default: return p; } }
				string drive(shared_ptr<Box> box) {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						shared_ptr<Base> a = box.exact(i);
						shared_ptr<Base> u = box.up(i);
						shared_ptr<Base> l = box.uplocal(i);
						out += to_string(a.kind()) + to_string(u.kind()) + to_string(l.kind()) + to_string(box.d.use_count()) + " ";
						shared_ptr<Base> f = box.fresh(i);
						out += to_string(f.kind()) + to_string(f.use_count());
						f = null;
						log += "|";
						shared_ptr<Base> v = box.from_var(i);
						shared_ptr<Base> m = box.made(i);
						shared_ptr<Base> p = plain_up(box.d);
						out += to_string(v.kind()) + to_string(m.kind()) + to_string(p.kind()) + to_string(box.d.use_count()) + reflect::type_of(u) + ";";
						u = box.b;
						out += to_string(u.kind());
					}
					return out;
				}
				shared_ptr<Box> box = make_shared<Box>();
				string out = drive(box);
				box.loose = make_shared<Other>();
				try { for (int i = 0; i < 3; ++i) { out += to_string(box.from_var(i).kind()); } } catch (e) { out += " caught:" + e; }
				out + "|" + log;
			)", "1223 212224Derived;11223 212224Derived;11223 212224Derived;11223 212224Derived;1"
			    " caught:Cannot return Other from 'from_var' (declared -> shared_ptr<Base>)|~noisy |~noisy |~noisy |~noisy |", "upcast handle returns");
			// an overload set chooses by the class the returned handle holds, and the chosen parameter takes it
			const std::string overloads = R"(
				class Base { int k = 1; }
				class Derived : Base { int e = 2; }
				class Box { shared_ptr<Derived> d = new Derived(); shared_ptr<Base> up(int x) { switch (x) { default: return d; } } }
				string pick(shared_ptr<Base> b) { return "base"; }
				string pick(shared_ptr<Derived> d) { return "derived"; }
				Box b;
				string out = "";
				for (int i = 0; i < 4; ++i) {
					try { out += pick(b.up(i)) + " "; } catch (e) { out += "caught:" + e + " "; }
					auto a = b.up(i);
					try { out += pick(a) + " "; } catch (e) { out += "caught:" + e + " "; }
				}
				out;
			)";
			all(overloads, "derived derived derived derived derived derived derived derived ", "overloads over an upcast result");
		});

		test("a_method_reloaded_between_calls_returns_through_each_new_body_s_row", [this]() {
			// the class redefined between calls so one method returns an upcast handle, then a null, then its own local, then the upcast
			// again, beside an int, a literal and an expression into a float: each call returns what its body's return gives now
			all_steps({
				R"(class Base { int k = 1; int kind() { return k; } } class Derived : Base { Derived() { k = 2; } } class Box { shared_ptr<Derived> d = make_shared<Derived>(); shared_ptr<Base> get(int x) { switch (x) { default: return d; } } float num(int x) { switch (x) { default: return x; } } } shared_ptr<Box> b = make_shared<Box>(); string out = ""; for (int i = 0; i < 4; ++i) { shared_ptr<Base> g = b.get(i); out += to_string(g.kind()) + to_string(b.num(i)); } out + to_string(b.d.use_count());)",
				R"(class Box { shared_ptr<Derived> d = make_shared<Derived>(); shared_ptr<Base> get(int x) { switch (x) { default: return null; } } float num(int x) { switch (x) { default: return 0.5; } } } string o2 = ""; for (int i = 0; i < 4; ++i) { shared_ptr<Base> g = b.get(i); o2 += reflect::type_of(g) + to_string(g == null) + to_string(b.num(i)); } o2 + to_string(b.d.use_count());)",
				R"(class Box { shared_ptr<Derived> d = make_shared<Derived>(); shared_ptr<Base> get(int x) { shared_ptr<Derived> t = d; switch (x) { default: return t; } } float num(int x) { switch (x) { default: return x * 3; } } } string o3 = ""; for (int i = 0; i < 4; ++i) { shared_ptr<Base> g = b.get(i); o3 += to_string(g.kind()) + to_string(b.d.use_count()) + to_string(b.num(i)); } o3;)",
				R"(class Box { shared_ptr<Derived> d = make_shared<Derived>(); shared_ptr<Base> get(int x) { switch (x) { default: return d; } } float num(int x) { switch (x) { default: return x; } } } string o4 = ""; for (int i = 0; i < 4; ++i) { shared_ptr<Base> g = b.get(i); o4 += to_string(g.kind()) + to_string(b.num(i)); } o4 + to_string(b.d.use_count());)"
			}, "20.021.022.023.01|objecttrue0.5objecttrue0.5objecttrue0.5objecttrue0.51|220.0223.0226.0229.0|20.021.022.023.01|", "returns across reloads");
		});

		test("a_parallel_body_s_callees_return_through_the_rows", [this]() {
			// workers run methods returning an upcast local, a null, their own handle local and an int into a float: the element totals are
			// the serial ones
			all(R"(
				class Base { int k = 1; int kind() { return k; } }
				class Derived : Base { Derived() { k = 2; } }
				class Cell {
					int n = 0;
					float f = 0.0;
					shared_ptr<Base> up(int x) { shared_ptr<Derived> t = make_shared<Derived>(); switch (x) { default: return t; } }
					shared_ptr<Base> none(int x) { switch (x) { default: return null; } }
					shared_ptr<Derived> mine(int x) { shared_ptr<Derived> t = make_shared<Derived>(); switch (x) { default: return t; } }
					float twice(int x) { switch (x) { default: return x * 2; } }
					void work() {
						for (int i = 0; i < 20; ++i) {
							shared_ptr<Base> u = up(i);
							shared_ptr<Base> z = none(i);
							shared_ptr<Derived> m = mine(i);
							if (z == null) { n += u.kind() + m.kind(); }
							f += twice(i);
						}
					}
				}
				array<Cell> cells = [];
				for (int i = 0; i < 16; ++i) { cells.push(Cell()); }
				parallel_for (auto& each : cells) { each.work(); }
				int total = 0;
				float sum = 0.0;
				for (auto& c : cells) { total += c.n; sum += c.f; }
				to_string(total) + " " + to_string(sum);
			)", "1280 6080.0", "returns on workers");
		});
	}
};

}

using return_result_tests = jai::foundry::tests::return_result_tests;
FOUNDRY_REGISTER(return_result_tests)
