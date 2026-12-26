// A statement that updates a member body's bare field (a compound, ++ or --, an arithmetic binary stored into the field) is its executor's
// field row where the field holds an int or a float: read and written where it lives, in the lane and on the dispatcher. Every case holds
// the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build
// carries the lever, and asks the vm's counters how many updates the rows wrote.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace {
struct update_probe : jai::script_extensible {
	virtual ~update_probe() = default;
	int64_t v = 5;
	int64_t sets = 0;
	int64_t get_w() const { return v * 10; }
	void set_w(int64_t a) { v = a / 10; ++sets; }
};
}

namespace jai::foundry::tests {

class field_update_rows_tests : public suite {
public:
	field_update_rows_tests() : suite("Field Update Rows") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	using sequence_fn = std::function<std::string(engine&)>;
	static std::string run(which w, const sequence_fn& body, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = body(*e); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all(const sequence_fn& body, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, body);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, body, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, body), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, body, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		all([script](engine& e) { return e.execute(script).to_string(); }, expected, label);
	}

	void forge_tests() override {
		test("bare_field_updates_run_in_place", [this]() {
			// every form over int and float fields, after typed work in the same body (a lane run) and alone (the dispatcher); the calls stand at
			// program scope, where no method body is grafted into the caller, and handle tests keep the body's spans off the cell tier
			all(R"JAI(class Mover {
	int x = 1; int y = 2; int vx = 3; int vy = -4; int hp = 100; int cd = 7; int m = 6; shared_ptr<Mover> link = null; int flips = 0;
	float fx = 0.5; float fv = 0.25;
	function step(int k) -> int {
		int t = k * 2;
		x += vx;
		y = y + vy;
		hp -= 3;
		--cd;
		cd++;
		if (link == null) { flips += 1; }
		++cd;
		fx += fv;
		fx = fx * 1.5;
		fx -= 1;
		fx = fx + t;
		if (link == null) { flips += 1; }
		x *= 2;
		x /= 3;
		x = x % 1000;
		m = m << 2;
		m = m >> 1;
		m = m & 255;
		m = m | 1;
		m = m ^ t;
		if (link == null) { flips += 1; }
		x = x - t;
		y += t;
		hp = hp + 1;
		return t;
	}
	function alone() { x += vx; hp -= 1; --cd; fx += fv; }
	function show() -> string { return to_string(x) + "," + to_string(y) + "," + to_string(hp) + "," + to_string(cd) + "," + to_string(m) + "," + to_string(fx) + "," + to_string(flips); }
}
shared_ptr<Mover> a = make_shared<Mover>();
int s = 0;
for (int i = 0; i < 6; ++i) { s += a.step(i); a.alone(); }
to_string(s) + ":" + a.show();)JAI", "30:-7,8,82,7,189,57.02734375,18", "forms");
		});

		test("a_raise_names_its_statement_and_leaves_the_field", [this]() {
			// an overflow, a zero divisor and a shift count out of range in each form: the executor raises its own text and the field keeps its value
			all(R"JAI(class Box {
	int x = 9223372036854775800; int lo = -9223372036854775807; int big = 100; int zero = 0; int wide = 64; int n = 7; float f = 1.0;
	function attempt(int which) -> string {
		int t = which + 1;
		try {
			if (which == 0) { x += big; }
			else if (which == 1) { x = x + big; }
			else if (which == 2) { --lo; --lo; }
			else if (which == 3) { lo -= big; }
			else if (which == 4) { x *= big; }
			else if (which == 5) { n /= zero; }
			else if (which == 6) { n = n / zero; }
			else if (which == 7) { n = n % zero; }
			else if (which == 8) { n = n << wide; }
			else if (which == 9) { n = n >> zero; n = n << -1; }
			else if (which == 10) { f /= zero; f = f / zero; }
			return "ok" + to_string(t);
		} catch (e) {
			return "" + e;
		}
	}
	function show() -> string { return to_string(x) + "," + to_string(lo) + "," + to_string(n) + "," + to_string(f); }
}
shared_ptr<Box> b = make_shared<Box>();
string out = "";
for (int i = 0; i < 11; ++i) { out += b.attempt(i) + "|"; }
out + b.show();)JAI", "Integer overflow in '+='|Integer overflow in '+'|Integer overflow in '--'|Integer overflow in '-='|Integer overflow in '*='|Division by zero|Division by zero|Modulo by zero|"
				"Shift amount must be between 0 and 63|Shift amount must be between 0 and 63|ok11|9223372036854775800,-9223372036854775808,7,inf", "raises");
		});

		test("fields_of_other_kinds_take_their_executors", [this]() {
			// a var field through its kinds, a string field, an int field given a float, a class value with its operators, a reference operand
			all(R"JAI(class Acc { int v = 0; Acc(int a) { v = a; } Acc operator+(Acc o) { return Acc(v + o.v); } }
class Holder {
	var w = 1; string s = "a"; int i = 4; float f = 2.0; bool on = false; Acc acc = Acc(1); Acc one = Acc(2);
	function bump(int& r) -> string {
		w += 2;
		w = w + r;
		w = "t";
		w += "u";
		s += "b";
		s = s + "c";
		var half = 0.5;
		try { i += half; } catch (e) { s += "!"; }
		i += r;
		i = i - r;
		f += r;
		f = f + i;
		acc += one;
		acc = acc + one;
		++r;
		return to_string(w) + s + to_string(i) + to_string(f) + to_string(acc.v) + to_string(r);
	}
}
shared_ptr<Holder> h = make_shared<Holder>();
int k = 3;
string out = "";
for (int n = 0; n < 3; ++n) { out += h.bump(k) + ","; h.w = n; }
out;)JAI", "tuabc!49.054,tuabc!bc!417.095,tuabc!bc!bc!426.0136,", "kinds");
		});

		test("a_reload_that_moves_the_field_takes_the_new_layout", [this]() {
			// the frame's layout verdict: a class redefined with its fields in another order and another type
			const std::string prelude = R"JAI(class Box {
	int x = 1; int pad = 0; float g = 0.5;
	function bump(int k) -> string { x += k; x = x * 2; ++x; g += 0.25; return to_string(x) + "/" + to_string(g); }
}
shared_ptr<Box> box = make_shared<Box>();
0;)JAI";
			auto sequence = [prelude](engine& e) {
				e.execute(prelude);
				std::string out;
				for (int i = 0; i < 3; ++i) { out += e.execute("box.bump(1);").to_string() + " "; }
				e.execute(R"JAI(class Box {
	int pad = 7; int more = 8; int x = 1; float g = 0.5;
	function bump(int k) -> string { x += k; x = x * 2; ++x; g += 0.25; return to_string(x) + "/" + to_string(g) + "/" + to_string(more); }
})JAI");
				for (int i = 0; i < 3; ++i) { out += e.execute("box.bump(1);").to_string() + " "; }
				e.execute(R"JAI(class Box {
	float x = 1.5; float g = 0.5;
	function bump(int k) -> string { x += k; x = x * 2; ++x; g += 0.25; return to_string(x) + "/" + to_string(g); }
})JAI");
				for (int i = 0; i < 2; ++i) { out += e.execute("box.bump(1);").to_string() + " "; }
				return out;
			};
			all(sequence, "5/0.75 13/1.0 29/1.25 61/1.5/8 125/1.75/8 253/2.0/8 509.0/2.25 1021.0/2.5 ", "reloads");
		});

		test("a_fused_compounds_general_form_stores_its_own_target", [this]() {
			// a compound over two bare fields whose kinds the rows refuse runs its general pair at its own instruction: the store is the
			// target's, never the right side's, whether it raises (a float into an int) or converts (an int into a float)
			all(R"JAI(class Pair {
	int l = 1; var r = 2.5; float g = 0.5; var n = 3; string s = "s";
	function step() -> string {
		string out = "";
		try { l += r; out += "?"; } catch (e) { out += e; }
		g += n;
		try { s += r; } catch (e) { s += "!"; }
		return out + "|" + to_string(l) + "," + to_string(r) + "," + to_string(g) + "," + to_string(n) + "," + s;
	}
}
shared_ptr<Pair> p = make_shared<Pair>();
p.step() + ";" + p.step();)JAI",
				"Cannot assign float to field 'l' of Pair (declared int)|1,2.5,3.5,3,s!;Cannot assign float to field 'l' of Pair (declared int)|1,2.5,6.5,3,s!!", "pairs");
		});

		test("this_spellings_take_the_member_rows", [this]() {
			// `this.f`, `this->f` and a bare name mixed in one statement, read into a temp and stored through the member rows: an int, a
			// float, a var through its kinds, an overflow's text, a host property's getter and setter
			const std::string script = R"JAI(class Spell {
	int x = 1; int vx = 3; float fx = 0.5; var vv = 2; int big = 9223372036854775807;
	function step(int k) -> string {
		int t = k * 2;
		this.x += this.vx;
		this.x = this.x + this->vx;
		x += this.vx;
		this->fx = this.fx * 2.0 + t;
		this.vv = this.vv + this.x;
		if (k == 2) { this.vv = "s"; }
		string out = "";
		try { this.x = this.big + this.vx; } catch (e) { out += e; }
		try { x += this.big; } catch (e) { out += "|" + e; }
		return out + "|" + to_string(this.x) + "," + to_string(this->fx) + "," + to_string(vv) + ";";
	}
}
class Layered : Probe {
	int x = 0;
	Layered() : super() {}
	function step() { this.v += 1; this.w = this.w + 10; x += this.v; this.x = this.x + this.w; }
}
shared_ptr<Spell> s = make_shared<Spell>();
string out = "";
for (int i = 0; i < 4; ++i) { try { out += s.step(i); } catch (e) { out += "!" + e; } }
shared_ptr<Layered> l = make_shared<Layered>();
for (int i = 0; i < 3; ++i) { l.step(); }
out + to_string(l.v) + "," + to_string(l.w) + "," + to_string(l.sets) + "," + to_string(l.x);)JAI";
			auto sequence = [script](engine& e) {
				dynamic_binder<update_probe>(e, "Probe").constructor<>().property("v", &update_probe::v).property("sets", &update_probe::sets)
					.property("w", &update_probe::get_w, &update_probe::set_w).build();
				return e.execute(script).to_string();
			};
			all(sequence, "Integer overflow in '+'|Integer overflow in '+='|10,1.0,12;Integer overflow in '+'|Integer overflow in '+='|19,4.0,31;Integer overflow in '+'|Integer overflow in '+='|28,12.0,s;!cannot apply '+' to 'string' and 'int': stringify it with to_string(x) or `${x}`11,110,3,297", "this");
		});

		test("a_this_read_after_a_mid_call_redefinition_is_member_access", [this]() {
			// a running method's `this.name` reads, its class redefined under it by a host call: the fields move, then one is removed, and the
			// reads after the call find them as member access does (the moved field by name, the removed one with member access's error)
			auto sequence = [](engine& e) {
				const std::string body = R"JAI(
	function bump(int next) -> string {
		this.x += this.vx;
		int a = this.x + this.vx;
		redefine(next);
		int b = this.x + this.vx;
		this.x = b;
		return to_string(a) + "/" + to_string(b);
	}
})JAI";
				const std::string moved = "class Box { int pad = 7; int more = 8; int x = 1; int vx = 3;" + body;
				const std::string removed = "class Box { int pad = 7; int x = 1; function bump(int next) -> string { return \"gone\"; } }";
				engine* raw = &e;
				e.add_function("redefine", [raw, moved, removed](int64_t which) { if (which == 1) { raw->execute(moved); } else if (which == 2) { raw->execute(removed); } });
				e.execute("class Box { int x = 1; int vx = 3;" + body + "\nshared_ptr<Box> box = make_shared<Box>();\n0;");
				std::string out;
				for (int which : { 0, 1, 0, 2, 0 }) {
					try { out += e.execute("box.bump(" + std::to_string(which) + ");").to_string() + " "; } catch (const std::exception& ex) { out += std::string("throw:") + ex.what() + " "; }
				}
				return out;
			};
			all(sequence, "7/7 13/13 19/19 throw:Box has no member 'vx' gone ", "redefined");
		});

		test("a_host_property_with_a_setter_is_never_a_row", [this]() {
			// a script class over a bound C++ class: its own field takes the row, the C++ property's getter and setter run every time
			const std::string script = R"JAI(class Layered : Probe {
	int x = 0;
	Layered() : super() {}
	function step() { v += 1; v = v + 2; ++v; w += 20; w = w + 10; x += v; x = x + 1; }
}
shared_ptr<Layered> l = make_shared<Layered>();
for (int i = 0; i < 4; ++i) { l.step(); }
to_string(l.v) + "," + to_string(l.w) + "," + to_string(l.sets) + "," + to_string(l.x);)JAI";
			auto sequence = [script](engine& e) {
				dynamic_binder<update_probe>(e, "Probe").constructor<>().property("v", &update_probe::v).property("sets", &update_probe::sets)
					.property("w", &update_probe::get_w, &update_probe::set_w).build();
				return e.execute(script).to_string();
			};
			all(sequence, "33,330,8,94", "host");
		});
	}
};

}

using field_update_rows_tests = jai::foundry::tests::field_update_rows_tests;
FOUNDRY_REGISTER(field_update_rows_tests)
