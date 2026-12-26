// A member store whose field-store row names a plain field writes it there: a constant of a scalar field's kind, and a handle tagged
// exactly the field's declared shared_ptr<T> or a null, where the old value is a null or has another holder. Every case holds the
// interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build
// carries the lever, and asks the vm's counters how many stores those rows wrote.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace {
struct store_probe : jai::script_extensible {
	virtual ~store_probe() = default;
	int64_t v = 5;
};
}

namespace jai::foundry::tests {

class member_store_rows_tests : public suite {
public:
	member_store_rows_tests() : suite("Member Store Rows") {}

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

	// the vm's count of member stores the rows wrote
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
		test("constants_and_nulls_store_where_the_field_lives", [this]() {
			// a scalar constant into an int, float or bool field and a null into a handle field, on a local base, on a this-field base and
			// on `this`; the stored null carries the field's type into a typed parameter and a typed declaration
			all(R"JAI(class Node { int id = 0; float w = 0.0; bool on = false; shared_ptr<Node> link = null; Node(int a) { id = a; } }
class Box {
	shared_ptr<Node> held = null;
	int n = 0;
	void clear() { held.link = null; held.w = 1.5; held.on = true; held.id = 3; this.n = 9; }
}
function id_of(shared_ptr<Node> p) -> int { return p == null ? -1 : p.id; }
function main() -> string {
	shared_ptr<Node> a = make_shared<Node>(1);
	shared_ptr<Node> b = make_shared<Node>(2);
	int seen = 0;
	for (int i = 0; i < 4; ++i) {
		a.link = b;
		seen += a.link.id;
		a.link = null;
		a.id = 7;
		a.w = 2.5;
		a.on = true;
		seen += a.id + id_of(a.link);
	}
	shared_ptr<Box> box = make_shared<Box>();
	box.held = a;
	box.held.link = b;
	box.clear();
	shared_ptr<Node> back = a.link;
	return to_string(seen) + "," + to_string(a.w) + "," + to_string(a.on) + "," + to_string(id_of(a.link)) + "," + to_string(back == null) + ","
		+ to_string(box.n) + "," + to_string(a.id) + "," + to_string(b.use_count()) + "," + reflect::type_of(a.link);
}
main();)JAI", "32,1.5,true,-1,true,9,3,1,object", "constants");
		});

		test("a_handle_stores_through_every_member_store_form", [this]() {
			// the statement store over a local (SET_MEMBER_VALUE), a value computed onto the stack (SET_MEMBER_FUSED), a call's result as the
			// base (SET_MEMBER) and the expression form; the holders after each
			all(R"JAI(class Node { int id = 0; shared_ptr<Node> link = null; Node(int a) { id = a; } shared_ptr<Node> self() { return shared_from_this(); } }
function pick(shared_ptr<Node> p) -> shared_ptr<Node> { return p; }
function main() -> string {
	shared_ptr<Node> a = make_shared<Node>(1);
	shared_ptr<Node> b = make_shared<Node>(2);
	string out = "";
	for (int i = 0; i < 3; ++i) {
		a.link = b;
		out += to_string(b.use_count());
		a.link = make_shared<Node>(10 + i);
		out += to_string(a.link.id);
		a.link = b.self();
		out += to_string(b.use_count());
		pick(a).link = null;
		out += to_string(b.use_count());
		pick(a).link = b;
		out += to_string(b.use_count());
		shared_ptr<Node> r = (a.link = b);
		out += to_string(r.id) + to_string(b.use_count()) + " ";
	}
	a.link = null;
	return out + to_string(b.use_count());
}
main();)JAI", "21021223 21121223 21221223 1", "forms");
		});

		test("an_old_value_that_is_its_last_holder_dies_at_the_store", [this]() {
			// a store that releases the old value's last holder runs its destructor at the store, before the next statement; a destructor that
			// stores into the same field and one that stores into another field of the same object; a null over a shared old value does not
			all(R"JAI(array<string> log = [];
class Tracked {
	int id = 0;
	var back = null;
	Tracked(int a) { id = a; }
	~Tracked() { log.push("die" + to_string(id)); if (back != null) { back.other = make_shared<Tracked>(100 + id); back = null; } }
}
class Holder { shared_ptr<Tracked> t = null; shared_ptr<Tracked> other = null; }
function main() -> string {
	shared_ptr<Holder> h = make_shared<Holder>();
	for (int r = 0; r < 2; ++r) {
		h.t = make_shared<Tracked>(1);
		log.push("a");
		h.t = make_shared<Tracked>(2);
		log.push("b");
		shared_ptr<Tracked> keep = h.t;
		h.t = null;
		log.push("c");
		keep = null;
		log.push("d");
		h.t = make_shared<Tracked>(3);
		h.t.back = h;
		h.t = null;
		log.push("e" + to_string(h.other.id));
		h.other = null;
		log.push("f");
	}
	string s = "";
	for (auto& x : log) { s += x + " "; }
	return s;
}
main();)JAI", "a die1 b c die2 d die3 e103 die103 f a die1 b c die2 d die3 e103 die103 f ", "lifetimes");
		});

		test("a_subclass_handle_takes_the_row_and_another_class_the_general_store", [this]() {
			// a handle tagged a subclass into a base-typed field keeps its class (the row admits the subclass once per stamp); another class
			// raises the field store's text and a var field's handle is no row's
			all(R"JAI(class Base { int k() { return 1; } }
class Derived : Base { int k() override { return 2; } }
class Other { }
class Slot { shared_ptr<Base> b = null; var any = 0; }
function main() -> string {
	shared_ptr<Slot> s = make_shared<Slot>();
	shared_ptr<Derived> d = make_shared<Derived>();
	string out = "";
	for (int i = 0; i < 3; ++i) {
		s.b = d;
		out += to_string(s.b.k()) + reflect::type_of(s.b) + to_string(d.use_count());
		s.any = d;
		out += to_string(d.use_count());
		var o = make_shared<Other>();
		try { s.b = o; } catch (e) { out += " " + e; }
		out += to_string(s.b.k()) + " ";
		s.b = null;
		s.any = 0;
	}
	return out;
}
main();)JAI", "2Derived23 Cannot assign Other to field 'b' of Slot (declared shared_ptr<Base>)2 2Derived23 Cannot assign Other to field 'b' of Slot (declared shared_ptr<Base>)2 2Derived23 Cannot assign Other to field 'b' of Slot (declared shared_ptr<Base>)2 ", "general");
		});

		test("subclass_stamps_alternate_and_a_reload_moves_the_admission", [this]() {
			// two subclasses alternate at one store; the stored handle reads back as its own class through a var into a subclass
			// declaration; a reload that takes the subclass out from under the field's class refuses it with the field's text
			auto sequence = [](engine& e) {
				e.execute(R"JAI(class Base { int k() { return 1; } }
class Left : Base { int k() override { return 2; } }
class Right : Base { int k() override { return 3; } }
class Slot { shared_ptr<Base> b = null; }
shared_ptr<Slot> s = make_shared<Slot>();
shared_ptr<Left> l = make_shared<Left>();
shared_ptr<Right> r = make_shared<Right>();
function put_left() -> string { try { s.b = l; var back = s.b; shared_ptr<Left> again = back; return to_string(s.b.k()) + to_string(again.k()); } catch (e) { return "" + e; } }
function put_right() -> string { try { s.b = r; return to_string(s.b.k()) + to_string(r.use_count()); } catch (e) { return "" + e; } }
0;)JAI");
				std::string out;
				for (int i = 0; i < 3; ++i) { out += e.execute("put_left() + put_right();").to_string() + " "; }
				e.execute("class Left { int k() { return 9; } }");
				e.execute("l = make_shared<Left>();");
				for (int i = 0; i < 2; ++i) { out += e.execute("put_left() + put_right();").to_string() + " "; }
				return out;
			};
			const std::string refused = "Cannot assign Left to field 'b' of Slot (declared shared_ptr<Base>)";
			all(sequence, "2232 2232 2232 " + refused + "32 " + refused + "32 ", "alternation");
		});

		test("a_value_on_the_stack_stores_where_the_field_lives", [this]() {
			// Richards' queue: a frame slot's instance takes a bare field's value, a call's handle and a null over a kept holder through the
			// fused store; the expression form, a nested base and a last holder take the general store
			all(R"JAI(array<string> log = [];
class Node {
	int n = 0;
	float w = 0.0;
	shared_ptr<Node> link = null;
	int id = 0;
	Node(int a) { id = a; }
	~Node() { log.push("die" + to_string(id)); }
	shared_ptr<Node> self() { return shared_from_this(); }
}
class Owner {
	int count = 7;
	float weight = 2.5;
	shared_ptr<Node> keep = make_shared<Node>(1);
	string run(shared_ptr<Node> p, shared_ptr<Node> q, int rounds) {
		int seen = 0;
		for (int i = 0; i < rounds; ++i) {
			p.n = count;
			p.w = weight;
			p.link = keep;
			p.link = q.self();
			int r = (p.n = count + i);
			seen += r + p.n;
			p.link.n = count;
			p.link = make_shared<Node>(10 + i);
			log.push("stored");
		}
		return to_string(seen) + "," + to_string(p.w) + "," + to_string(p.link.id) + "," + to_string(keep.use_count()) + "," + to_string(q.use_count());
	}
}
function main() -> string {
	shared_ptr<Owner> o = make_shared<Owner>();
	shared_ptr<Node> p = make_shared<Node>(2);
	shared_ptr<Node> q = make_shared<Node>(3);
	string out = o.run(p, q, 3);
	for (auto& x : log) { out += " " + x; }
	return out;
}
main();)JAI", "48,2.5,12,1,2 stored die10 stored die11 stored", "fused");
		});

		test("a_field_with_a_setter_never_takes_the_row", [this]() {
			all(R"JAI(class Node { int id = 0; Node(int a) { id = a; } }
class S {
	shared_ptr<Node> n = null;
	int count = 0;
	int sets = 0;
	void _set_n(shared_ptr<Node> v) { sets += 1; }
	void _set_count(int v) { sets += 10; }
}
function main() -> string {
	shared_ptr<S> s = make_shared<S>();
	shared_ptr<Node> b = make_shared<Node>(2);
	for (int i = 0; i < 3; ++i) { s.n = b; s.n = null; s.count = 4; }
	return to_string(s.sets) + "," + to_string(s.n == null) + "," + to_string(s.count) + "," + to_string(b.use_count());
}
main();)JAI", "36,true,0,1", "setters");
		});

		test("a_reload_between_stores_follows_the_new_declaration", [this]() {
			// the site armed for one layout and type: a reload moves the field, then retypes it to another class and to var
			const std::string prelude = R"JAI(class Node { int id = 0; Node(int a) { id = a; } }
class Other { int id = 5; }
class Box { int pad = 0; shared_ptr<Node> held = null; }
shared_ptr<Box> box = make_shared<Box>();
shared_ptr<Node> n = make_shared<Node>(3);
function put(shared_ptr<Box> b, shared_ptr<Node> v) -> string {
	try { b.held = v; b.held = null; b.held = v; return to_string(b.held.id) + ":" + to_string(v.use_count()); } catch (e) { return "" + e; }
}
0;)JAI";
			auto sequence = [prelude](engine& e) {
				e.execute(prelude);
				std::string out;
				for (int i = 0; i < 3; ++i) { out += e.execute("put(box, n);").to_string() + " "; }
				e.execute("class Box { shared_ptr<Node> held = null; int pad = 1; int more = 2; }");
				for (int i = 0; i < 3; ++i) { out += e.execute("put(box, n);").to_string() + " "; }
				e.execute("class Box { shared_ptr<Other> held = null; int pad = 1; }");
				for (int i = 0; i < 2; ++i) { out += e.execute("put(box, n);").to_string() + " "; }
				e.execute("class Box { var held = 0; int pad = 1; }");
				for (int i = 0; i < 2; ++i) { out += e.execute("put(box, n);").to_string() + " "; }
				return out;
			};
			const std::string refused = "Cannot assign Node to field 'held' of Box (declared shared_ptr<Other>)";
			all(sequence, "3:3 3:3 3:3 3:3 3:3 3:3 " + refused + " " + refused + " 3:3 3:3 ", "reloads");
		});

		test("a_script_field_beside_a_host_member", [this]() {
			// a script class over a bound C++ class: its own handle field takes the row, the C++ property never does
			const std::string script = R"JAI(class Node { int id = 0; Node(int a) { id = a; } }
class Layered : Probe { shared_ptr<Node> link = null; Layered() : super() {} }
function main() -> string {
	shared_ptr<Layered> l = make_shared<Layered>();
	shared_ptr<Node> b = make_shared<Node>(4);
	string out = "";
	for (int i = 0; i < 3; ++i) { l.link = b; l.v = 6 + i; out += to_string(l.link.id) + to_string(l.v) + to_string(b.use_count()); l.link = null; }
	return out + to_string(b.use_count());
}
main();)JAI";
			auto sequence = [script](engine& e) {
				dynamic_binder<store_probe>(e, "Probe").constructor<>().property("v", &store_probe::v).build();
				return e.execute(script).to_string();
			};
			all(sequence, "4624724821", "host");
		});

		test("a_private_member_costs_what_a_public_one_does", [this]() {
			// one class with `hp`, `inner` and `xs` public, then private: every form asks for a member by its name as often in the one as in the
			// other, whether it names a public member from outside or a private one in the class's own methods
			const std::vector<std::string> bodies = {
				"s += u.y;", "u.y = 0.5;", "u.y += 0.5;", "u.n++;", "u.on = !u.on;", "u.name = word;", "u.at += step;", "u.at.x = 1.5;", "u.link = h; u.link = null;", "us[i % 2].y += 0.5;", "h.y += 0.5;",
				"tank.y = 0.5;", "tank.extra += 0.5;", "touch(u);", "tool.set(u);", "Unit& r = us[1]; r.y = r.y + 0.5;", "vars[0].y = 0.5;", "s += u.cb(i);", "s += u.left();", "s += u.half;", "Unit t = u + one;",
				"s += u.mine();", "u.keep(0.5);", "u.gain(0.5);", "s += u.other(one);", "u.give(one);", "u.hurt(one);", "s += u.peek(one, i % 2);", "one.fill(i % 2);", "s += h.other(one);", "s += tank.other(one);",
				"s += Unit::look(one);", "s += u.total(us);", "s += u.outer(one);", "Unit t = u - one;", "s += vars[0].left();",
				"s += u.loose(vars[0]);", "s += u.calls(vars[0]);", "s += u.halved();", "s += u.sorted(us, 0.5);", "s += u.nested(us);", "s += u.over(vars[0]) ? 1.0 : 0.5;", "u.half = 0.5;" };
			const auto asked = [&bodies](bool hides, bool registers) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				jai::detail::engine_access::register_vm(*e, registers);
				stdlib::register_all(*e);
				e->execute("class Unit { float y = 2.0; int n = 1; bool on = false; string name = \"unit\"; math::vec2 at = math::vec2(1.0, 2.0); shared_ptr<Unit> link = null; function<int(int)> cb = [](int a) { return a + 1; }; " +
				           std::string(hides ? "private: " : "") + "float hp = 1.0; array<float> xs = [1.0, 2.0]; float inner(float k) { return hp * k; } float _get_half_hp() { return hp * 0.5; } bool operator>(const Unit& o) { return hp > o.hp; } " + (hides ? "public: " : "") + R"JAI(
	float left() { return hp; } float _get_half() { return y * 0.5; } float mine() { return this.hp; } void keep(float v) { this.hp = v; } void gain(float v) { this.hp += v; }
	float other(const Unit& o) { return o.hp; } void give(Unit& o) { o.hp = 0.5; } void hurt(Unit& o) { o.hp += 0.5; } float peek(const Unit& o, int i) { return o.xs[i]; } void fill(int i) { xs[i] = 0.5; }
	static float look(const Unit& o) { return o.hp; } float total(const array<Unit>& all) { float s = 0.0; for (const Unit& o : all) { s += o.hp; } return s; } float outer(Unit& o) { return inner(0.5) + o.inner(0.5); }
	Unit operator+(const Unit& o) { Unit r; r.y = y + o.y; return r; } Unit operator-(const Unit& o) { Unit r; r.hp = hp - o.hp; return r; } void _set_half(float v) { y = v * 2.0; }
	bool over(const Unit& o) { return this > o; } float loose(var& o) { return o.hp; } float calls(var& o) { return o.inner(0.5); } float halved() { return this.half_hp; }
	float sorted(array<Unit>& all, float k) { auto less = [](const Unit& a, const Unit& b) { return a.hp < b.hp; }; auto near = [k](const Unit& a) { return a.hp * k; }; return less(all[0], all[1]) ? 1.0 : near(all[0]); }
	float nested(array<Unit>& all) { auto outer = [](const Unit& a) { auto inside = [](const Unit& b) { return b.hp; }; return inside(a); }; return outer(all[0]); }
}
class Tank : Unit { float extra = 1.0; }
class Tool { float k = 0.5; void set(Unit& u) { u.y = k; } }
void touch(Unit& u) { u.y = 0.25; }
array<Unit> us = [Unit(), Unit()]; array<var> vars = [Unit()]; Unit u; Unit one; Tank tank; auto h = make_shared<Unit>(); Tool tool; string word = "other"; math::vec2 step = math::vec2(0.5, 0.25);)JAI");
				std::vector<unsigned long long> result;
				for (size_t k = 0; k < bodies.size(); ++k) {
					const std::string name = "run" + std::to_string(k);
					e->execute("void " + name + "(int times) { float s = 0.0; for (int i = 0; i < times; ++i) { " + bodies[k] + " } }");
					e->execute(name + "(10);");
					const auto before = jai::detail::engine_access::cells_counters(*e);
					e->execute(name + "(200);");
					const auto after = jai::detail::engine_access::cells_counters(*e);
					result.push_back(after.general_members - before.general_members + after.general_named_calls - before.general_named_calls);
				}
				return result;
			};
			for (const bool registers : {false, true}) {
				const auto open = asked(false, registers), hidden = asked(true, registers);
				check_true(open.back() >= 200, "a user's setter is asked for by its name each time: " + std::to_string(open.back()));
				for (size_t k = 0; k < bodies.size(); ++k) { check_eq(open[k], hidden[k], bodies[k] + (registers ? " in registers" : " on the stack") + ": members asked for by name in 200 passes"); }
			}
		});

		test("a_store_site_still_refuses_a_private_field", [this]() {
			// one site over a class that has the field public and one that has it private, in every order; the class's own methods store it
			all(R"JAI(class Open { float hp = 1.0; }
class Shut { float x = 0.0; private: float hp = 1.0; public: float left() { return hp; } void heal(Shut& o) { o.hp = 5.0; o.hp += 1.0; } }
class Sub : Shut { int extra = 2; }
void put(var& u, float v) { u.hp = v; }
void add(var& u, float v) { u.hp += v; }
string main() {
	string out = "";
	Open open; Shut shut; Sub sub;
	for (int i = 0; i < 6; ++i) {
		try { if (i % 3 == 0) { put(open, 9.0 + i); } else if (i % 3 == 1) { put(shut, 9.0); } else { put(sub, 9.0); } out += "stored "; } catch (e) { out += `${e}; `; }
		try { if (i % 3 == 0) { add(open, 1.0); } else if (i % 3 == 1) { add(shut, 9.0); } else { add(sub, 9.0); } out += "added "; } catch (e) { out += `${e}; `; }
		sub.heal(shut); shut.heal(sub); shut.x = 1.5 + i; shut.x += 1.0;
	}
	return out + `${open.hp} ${shut.left()} ${sub.left()} ${shut.x}`;
}
main();)JAI", [] {
				const std::string shut = "Cannot access private member 'hp' of class 'Shut'; ";
				const std::string turn = "stored added " + shut + shut + shut + shut;
				return turn + turn + "13.0 6.0 6.0 7.5";
			}(), "one site");
		});
	}
};

}

using member_store_rows_tests = jai::foundry::tests::member_store_rows_tests;
FOUNDRY_REGISTER(member_store_rows_tests)
