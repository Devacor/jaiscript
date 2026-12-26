// A sibling method of the frame's class whose frame program reads and writes only fields of its receiver and scalars: a method program whose
// environment cells are its receiver's fields is raw-enterable, and a block's call of it by its bare name enters it raw on the caller's receiver.
// Every shape runs the same on the interpreter, the vm and the vm-reference backend, with type proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class sibling_raw_tests : public suite {
public:
	sibling_raw_tests() : suite("Sibling Raw Calls") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, bool proofs, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (!proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, true, script), label + ": interpreter");
		check_eq(expected, run(which::vm, true, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, true, script), label + ": vm-reference");
		check_eq(expected, run(which::interp, false, script), label + ": interpreter, no proofs");
		check_eq(expected, run(which::vm, false, script), label + ": vm, no proofs");
		if (!engine::miss_injection_available()) { return; }
		for (uint32_t every = 1; every <= 5; ++every) {
			auto e = jai::foundry::make_default_engine(); e->set_backend(backend_type::vm); e->cells_miss_every(every); e->execution_budget(0); stdlib::register_all(*e);
			std::string got;
			try { got = e->execute(script).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
			check_eq(expected, got, label + ": a miss at every " + std::to_string(every));
		}
	}


	static constexpr const char* k_entity = R"(
class E {
	int x = 100;
	int y = 200;
	int vx = 3;
	int vy = -2;
	int hp = 50;
	int step(int g, int px) {
		if (g < 0) { return step(g + 1, px) + 1; }
		int dx = px - x;
		int dy = g - y;
		int d2 = dx * dx + dy * dy;
		x += vx;
		y += vy;
		if (x < 0 || x >= 65536) { vx = -vx; }
		if (y < 0 || y >= 65536) { vy = -vy; }
		if (d2 < 4194304) { hp -= 3; } else if (g % 10 == 0) { --hp; }
		return d2 & 7;
	}
	int run(int n) { int t = 0; for (int j = 0; j < n; ++j) { t += step(j, 300); } return t; }
}
E e = E();
string out = to_string(e.run(50)) + " " + to_string(e.x) + " " + to_string(e.y) + " " + to_string(e.hp);
out;
)";

	static constexpr const char* k_fields = R"(
class C {
	int x = 0;
	int y = 5;
	int scale(int v) {
		if (v < 0) { return scale(v + 1) + 1; }
		int a = v * 3 + y;
		int b = a ^ (v << 2);
		return (a + b) % 1000 + x;
	}
	int bump(int k) {
		if (k < 0) { return bump(k + 1) + 1; }
		x += k;
		int d = scale(k);
		x += 1;
		return x + y + d;
	}
	int run(int n) {
		int t = 0;
		for (int i = 0; i < n; ++i) {
			t += bump(i);
			t += x;
			y = i;
			t += bump(1);
			x = x - 1;
		}
		return t;
	}
}
C c = C();
string out = to_string(c.run(50)) + " " + to_string(c.x) + " " + to_string(c.y);
out;
)";
	static constexpr const char* k_override = R"(
class C {
	int x = 2;
	int over(int k) {
		if (k < 0) { return over(k + 1) + 1; }
		return k + x;
	}
	int run_over(int n) {
		int t = 0;
		for (int i = 0; i < n; ++i) { t += over(i); x += 1; }
		return t;
	}
}
class D : C {
	int over(int k) override {
		if (k < 0) { return over(k + 1) + 1; }
		return k * 10 + x;
	}
}
C c = C();
D d = D();
shared_ptr<C> h = make_shared<D>();
string out = to_string(c.run_over(20)) + " " + to_string(d.run_over(20)) + " " + to_string(h.run_over(20)) + " " + to_string(c.run_over(5));
out;
)";
	static constexpr const char* k_raise = R"(
string LOG = "";
class C {
	int x = 0;
	int id = 0;
	C(int i) { id = i; }
	~C() { LOG += "dtor " + to_string(id) + ";"; }
	int boom(int k) {
		if (k < 0) { return boom(k + 1) + 1; }
		x = 9223372036854775800;
		x += k * 4;
		return 1;
	}
	int run(int n) {
		int t = 0;
		for (int i = 0; i < n; ++i) { try { t += boom(i); } catch (e) { t += 1000; x = i; } }
		return t;
	}
}
void f(int i) {
	shared_ptr<C> c = make_shared<C>(i);
	LOG += "run " + to_string(c.run(4)) + ";";
	LOG += "leaving " + to_string(i) + ";";
}
f(1);
LOG += "between;";
f(2);
LOG;
)";
	static constexpr const char* k_drop = R"(
string LOG = "";
class C {
	int x = 1;
	~C() { LOG += "dtor x=" + to_string(x) + ";"; }
	int kill(int k) {
		if (k < 0) { return kill(k + 1) + 1; }
		G = null;
		x += k;
		return x;
	}
	int run(int n) {
		int t = 0;
		for (int i = 0; i < n; ++i) { t += kill(i); LOG += "after kill " + to_string(i) + ";"; }
		return t;
	}
}
shared_ptr<C> G = make_shared<C>();
LOG += "result " + to_string(G.run(3)) + ";";
LOG += "end";
LOG;
)";
	static constexpr const char* k_mixed = R"(
class P {
	float e = 1.5;
	bool on = false;
	int n = 0;
	float tick(float dt) {
		if (dt < 0.0) { return tick(dt + 1.0) + 1.0; }
		e = e * 0.5 + dt;
		on = !on;
		if (on) { ++n; }
		return e;
	}
	float run(int m) {
		float s = 0.0;
		for (int i = 0; i < m; ++i) { s += tick(0.25); if (on) { s += 1.0; } }
		return s;
	}
}
P p = P();
string out = to_string(p.run(9)) + " " + to_string(p.e) + " " + to_string(p.on) + " " + to_string(p.n);
out;
)";

	static constexpr const char* k_convert = R"(
class C {
	float x = 0.5;
	int n = 0;
	float g(int k) {
		if (k < 0) { return g(k + 1) + 1.0; }
		x = x + k;
		n += 1;
		if (k % 2 == 0) { return 1; }
		return x;
	}
	float run(int m) {
		float t = 0.0;
		for (int i = 0; i < m; ++i) { t += g(i); t += n; }
		return t;
	}
}
C c = C();
to_string(c.run(9)) + " " + to_string(c.x) + " " + to_string(c.n);
)";

	static constexpr const char* k_this = R"(
string log = "";
void say(string t) { log += t + "|"; }
int gone(int x) { return -x; }
class Plain { int n = 2; int made = 0; int who(int k) { return k + n; } void bump(int& x) { x += 1; }
	int over(int a) { return a; } int over(int a, int b) { return a * 100 + b; } int def(int a, int b = 7) { return a * b; }
	int down(int k) { return k <= 0 ? n : this.down(k - 1) + 1; }
	int tail(int k, int& seen) { seen += 1; if (k == 0) { return n; } return this.tail(k - 1, seen); }
	int refs(int i) { int z = i; this.bump(z); this.bump(n); this.bump(this.n); return z * 100 + n + this.who(i) + who(i); }
	int drive(int k) { int s = 0; for (int i = 0; i < k; ++i) { s += this.who(i) + who(i) + this.over(i) + this.over(i, 1) + this.def(i) + def(i, 2); } return s; }
	int local(int k) { int who = 5; int s = 0; for (int i = 0; i < k; ++i) { s += this.who(i) + who; } return s; }
	int captured(int k) { auto who = [](int x) { return 1000 + x; }; auto l = [who, this](int x) { return this.who(x) + who(x); }; int s = 0; for (int i = 0; i < k; ++i) { s += l(i) + this.who(i) + who(i); } return s; }
	int boxed(int k) { int who = 1; auto l = [&who]() { who += 1; return who; }; int s = 0; for (int i = 0; i < k; ++i) { l(); s += this.who(i) + who; } return s; }
	void boom(int x) { if (x > 1) { throw `boom ${x}`; } }
	void raise(int k) { for (int i = 0; i < k; ++i) { this.boom(i); } }
	string format(string s, int k) { return s + `${k}`; } int sleep(int k) { return k * 2; }
	string named() { return this.format("{}a", 1) + `${this.sleep(4)}`; }
	int gone(int x) { return x * 2; } int both(int x) { return this.gone(x) * 1000 + gone(x) + ::gone(x); }
	int order(int k) { return this.over(this.step(k), this.step(k)) + this.who(this.step(this.who(1))); } int step(int k) { made++; return made * k; }
	int asked(int k) { return this.def(k); }
}
class Mid : Plain { int who(int k) override { return 20 * k + n; } int up(int k) { return super::who(k) + this.who(k); } }
class Asks : Mid { int _get_def() { return 7; } }
class Ctor { int v = 0; int at = 0; Ctor(int k) { v = this.kind(k) * 10 + kind(k); } int kind(int k) { return 1; } ~Ctor() { say(`~${this.kind(0)}`); } }
class Ctor2 : Ctor { Ctor2() : super(3) { at = this.kind(1); } int kind(int k) override { return 2; } }
class Sink { int id = 0; Sink(int k) { id = k; } ~Sink() { say(`-${id}`); } int drop() { cur = null; return this.after() + id; } int after() { return id * 2; } }
shared_ptr<Sink> cur = null;
void all(Plain& b) {
	for (int r = 0; r < 2; ++r) {
		int seen = 0; say(`${b.drive(5)} ${b.local(4)} ${b.captured(3)} ${b.boxed(3)} ${b.down(6)} ${b.tail(9, seen)}/${seen} ${b.refs(2)} ${b.named()} ${b.both(3)} ${b.order(r)}`);
		try { b.raise(4); } catch (string e) { say(e); }
		try { say(`${b.asked(2)}`); } catch (e) { say(`${e}`); }
	}
}
void run() {
	Plain b; Mid m; Asks a; all(b); all(m); say(`${m.up(3)}`); for (int i = 0; i < 3; ++i) { try { say(`${a.asked(i)} ${b.asked(i)} ${m.asked(i)}`); } catch (e) { say(`${b.asked(i)} ${e}`); } }
	for (int i = 0; i < 2; ++i) { Ctor c(1); Ctor2 d; say(`${c.v} ${d.v} ${d.at}`); }
	for (int i = 1; i < 4; ++i) { cur = make_shared<Sink>(i); say(`${cur.drop()}`); }
}
run(); log;)";

	void forge_tests() override {
		// a method's frame program over its receiver's scalar fields and its scalar parameters reads nothing else at its entry: it is raw-enterable
		test("a_method_program_over_its_fields_is_raw_enterable", [this]() {
			all(k_entity, "50 250 100 -100", "the entity's step");
		});
		// a frame program's sibling call whose plan holds enters at its probe in the frame-program loop, with nothing left to decide
		test("a_sibling_call_in_a_frame_program_enters_at_its_probe", [this]() {
			auto e = jai::foundry::make_default_engine(); e->set_backend(backend_type::vm); stdlib::register_all(*e);
			check_eq(std::string("50 250 100 -100"), e->execute(k_entity).to_string(), "the entity on the vm");
			all(k_fields, "127981 1325 49", "bump and its nested sibling through the lane");
		});
		// a callee writes fields its caller holds in cells, at its return and at a probe of its own: the caller reads them again
		test("a_callee_writes_fields_its_caller_holds", [this]() {
			all(k_fields, "127981 1325 49", "bump writes x before and after a raw sibling call of its own");
			all(k_mixed, "10.498046875 0.501953125 true 5", "a float and a bool field written by the callee");
		});
		// a sibling resolves in the receiver's class: an override in a derived class is the one entered, through a value and through a handle
		test("an_override_is_entered_for_its_receiver", [this]() {
			all(k_override, "420 2130 2130 130", "C::over and D::over");
		});
		// a raise inside the raw frame unwinds through it: the receiver is still the caller's, its destructor runs when its last owner leaves
		test("a_raise_through_the_raw_frame_keeps_destruction_in_place", [this]() {
			all(k_raise, "run 2002;leaving 1;dtor 1;between;run 2002;leaving 2;dtor 2;", "boom overflows inside the sibling");
		});
		// a sibling returning another kind than its declared one (an int from a float method) leaves through the general return
		test("a_converting_return_leaves_through_the_general_return", [this]() {
			all(k_convert, "102.0 36.5 9", "g returns 1 on even passes");
		});
		// the callee drops the receiver's last named owner: the running frames keep the object until they leave
		test("a_callee_dropping_its_receivers_owner", [this]() {
			all(k_drop, "after kill 0;after kill 1;after kill 2;dtor x=4;result 7;end", "kill nulls G");
		});
		// this.m() is the call of the bare name m where the class has the method: past a local, a capture or a function of that name, an override
		// of the receiver's, a subclass's _get_m ahead of it, in a constructor and a destructor
		test("a_call_written_on_this", [this]() {
			all(k_this,
				"1145 34 6024 18 8 2/10 316 {}a18 6003 19|boom 2|14|1165 42 6036 24 10 4/10 322 {}a18 6003 453|boom 2|14|1525 148 6138 75 8 2/10 392 {}a18 6003 1444|"
				"boom 2|14|1545 156 6150 81 10 4/10 398 {}a18 6003 3531|boom 2|14|75|0 Cannot call 'def': it is an int, not a function|7 Cannot call 'def': it is an int, not a function|"
				"14 Cannot call 'def': it is an int, not a function|11 11 2|~1|~1|11 11 2|~1|~1|-1|3|-2|6|-3|9|", "this.m()");
		});
		test("a_call_written_on_this_after_a_reload", [this]() {
			auto e = make_engine();
			e->execute("class A { int m(int k) { return k + 1; } int t(int k) { return this.m(k); } }\nA a; int go() { int s = 0; for (int i = 0; i < 40; ++i) { s = a.t(i); } return s; }");
			check_eq(std::string("40"), e->execute("go()").to_string());
			e->execute("class A { int m(int k) { return k + 2; } int t(int k) { return this.m(k); } }");
			check_eq(std::string("41"), e->execute("go()").to_string());
		});
	}
};

} // namespace jai::foundry::tests

using sibling_raw_tests = jai::foundry::tests::sibling_raw_tests;
FOUNDRY_REGISTER(sibling_raw_tests)
