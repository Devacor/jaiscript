#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include "../case_table.hpp"

#include <string>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A reference parameter bound to a field or a local of its caller: whatever the parameter's slot holds (a holder, or a place naming the
// referent in the frames above the call), every read, store, escape and raise is the one the interpreter gives
class reference_place_tests : public suite {
public:
	reference_place_tests() : suite("Reference Places") {}

	std::string run(const std::string& src) {
		auto eng = make_engine();
		jai::stdlib::register_all(eng);
		try { return eng->execute(prelude() + src + "\nlog;").to_string(); }
		catch (const std::exception& e) { return std::string("threw: ") + e.what(); }
	}

	// what the program prints, on the runner's backend
	void check_program(const std::string& a_expected, const std::string& a_program) {
		auto eng = make_engine();
		jai::stdlib::register_all(eng);
		check_eq(a_expected, printed_output(*eng, a_program));
	}

	static std::string prelude() {
		return R"jai(class Node { int x = 1; int y = 2; shared_ptr<Node> left = null; shared_ptr<Node> right = null; }
class V { int x = 1; int y = 2; }
class Rig { int i = 3; shared_ptr<Node> h = null; V v; var any = 5; string s = "abc"; array<int> a = [1, 2, 3]; }
string log = "";
void note(string t) { log = log + t + "|"; }
class Loud { int id = 0; Loud(int a_id) { id = a_id; } ~Loud() { note("~" + to_string(id)); } }
class Box { shared_ptr<Loud> l = null; var w = 0; }
)jai";
	}

	void forge_tests() override {
		test("field_read_const_and_plain", [this]() {
			check_eq(std::string(R"x(3|7|3|4|2|abc!|5|-1|)x"), run(R"jai(
int rd_i(const int& p) { return p; }
int rd_h(const shared_ptr<Node>& p) { return p.x; }
int rd_v(const V& p) { return p.x + p.y; }
int rd_im(int& p) { return p + 1; }
int rd_hm(shared_ptr<Node>& p) { return p == null ? -1 : p.y; }
string rd_s(const string& p) { return p + "!"; }
int rd_a(const array<int>& p) { return p.size() + p[1]; }
shared_ptr<Rig> g = new Rig(); g.h = new Node(); g.h.x = 7;
void run() {
	shared_ptr<Rig> r = g;
	note(to_string(rd_i(r.i))); note(to_string(rd_h(r.h))); note(to_string(rd_v(r.v))); note(to_string(rd_im(r.i))); note(to_string(rd_hm(r.h)));
	note(rd_s(r.s)); note(to_string(rd_a(r.a)));
	r.h = null; note(to_string(rd_hm(r.h)));
}
run();)jai"));
		});
		test("field_read_sees_the_referent_now", [this]() {
			check_eq(std::string(R"x(313|109|13|)x"), run(R"jai(
shared_ptr<Rig> G = new Rig();
int twice(const int& p) { int before = p; G.i = G.i + 10; return before * 100 + p; }
int handle(const shared_ptr<Node>& p) { int before = p.x; G.h = new Node(); G.h.x = 9; return before * 100 + p.x; }
void run() { shared_ptr<Rig> r = G; r.h = new Node(); note(to_string(twice(r.i))); note(to_string(handle(r.h))); note(to_string(r.i)); }
run();)jai"));
		});
		test("field_read_passed_on", [this]() {
			check_eq(std::string(R"x(16|8|)x"), run(R"jai(
int leaf(const shared_ptr<Node>& p, int d) { if (d > 0) { return leaf(p, d - 1); } return p.x; }
int mid(const shared_ptr<Node>& p) { return leaf(p, 3) + leaf(p, 0); }
int top(shared_ptr<Node>& p) { return mid(p) * 2; }
void run() { shared_ptr<Rig> r = new Rig(); r.h = new Node(); r.h.x = 4; note(to_string(top(r.h))); note(to_string(mid(r.h))); }
run();)jai"));
		});
		test("field_write_lands_in_the_field", [this]() {
			check_eq(std::string(R"x(5|7|1,9|abcde|null|)x"), run(R"jai(
void put(shared_ptr<Node>& slot, shared_ptr<Node> v) { slot = v; }
void bump(int& p) { p = p + 1; p += 2; ++p; }
void setv(V& p) { p.x = 40; p = V(); p.y = 9; }
void text(string& p) { p = p + "d"; p += "e"; }
void run() {
	shared_ptr<Rig> r = new Rig(); shared_ptr<Node> n = new Node(); n.x = 5;
	put(r.h, n); bump(r.i); setv(r.v); text(r.s);
	note(to_string(r.h.x)); note(to_string(r.i)); note(to_string(r.v.x) + "," + to_string(r.v.y)); note(r.s);
	put(r.h, null); note(r.h == null ? "null" : "set");
}
run();)jai"));
		});
		test("narrowed_field_raises_at_its_next_use", [this]() {
			check_eq(std::string(R"x(woof>Reference to a 'Dog' now names a 'Cat'|Reference to an 'int' now names a 'string'|)x"), run(R"jai(
[[warn_mode]];
class Animal { string say() { return "..."; } }
class Dog : Animal { string say() override { return "woof"; } }
class Cat : Animal { string say() override { return "meow"; } }
class Pen { var pet = 0; Animal kept; }
shared_ptr<Pen> P = new Pen();
string swap_then_say(Dog& d) { string before = d.say(); P.pet = Cat(); try { return before + d.say(); } catch (e) { return before + ">" + e; } }
string int_then(int& n) { P.pet = "text"; try { return to_string(n + 1); } catch (e) { return e; } }
void run() {
	shared_ptr<Pen> p = P;
	p.pet = Dog(); note(swap_then_say(p.pet));
	p.pet = 5; note(int_then(p.pet));
}
run();)jai"));
		});
		test("base_local_written_by_the_same_call", [this]() {
			check_eq(std::string(R"x(Reference to a destroyed object|gone|Reference to a destroyed object|gone|6|)x"), run(R"jai(
string drop(shared_ptr<Node>& field, shared_ptr<Node>& owner) { owner = null; try { field = new Node(); return "stored"; } catch (e) { return e; } }
string read_after(const shared_ptr<Node>& field, shared_ptr<Node>& owner) { owner = null; try { return field == null ? "null" : to_string(field.x); } catch (e) { return e; } }
string by_value(const shared_ptr<Node>& field, shared_ptr<Node> owner) { owner = null; return field == null ? "null" : to_string(field.x); }
void run() {
	shared_ptr<Node> a = new Node(); a.left = new Node(); note(drop(a.left, a)); note(a == null ? "gone" : "kept");
	shared_ptr<Node> b = new Node(); b.left = new Node(); note(read_after(b.left, b)); note(b == null ? "gone" : "kept");
	shared_ptr<Node> c = new Node(); c.left = new Node(); c.left.x = 6; note(by_value(c.left, c));
}
run();)jai"));
		});
		test("base_local_written_by_a_later_argument", [this]() {
			check_eq(std::string(R"x(call: Reference to a destroyed object|gone|Reference to a destroyed object|gone|Reference to a destroyed object|gone|)x"), run(R"jai(
int kill(shared_ptr<Node>& owner) { owner = null; return 1; }
string use(shared_ptr<Node>& field, int k) { try { field = new Node(); return "stored"; } catch (e) { return e; } }
string use_closure(shared_ptr<Node>& field, function f) { f(); try { field = new Node(); return "stored"; } catch (e) { return e; } }
void run() {
	shared_ptr<Node> a = new Node(); a.left = new Node(); try { note(use(a.left, kill(a))); } catch (e) { note(`call: ${e}`); } note(a == null ? "gone" : "kept");
	shared_ptr<Node> b = new Node(); b.left = new Node(); note(use_closure(b.left, [&]() { b = null; })); note(b == null ? "gone" : "kept");
	shared_ptr<Node> c = new Node(); c.left = new Node(); function later = [&]() { c = null; }; note(use_closure(c.left, later)); note(c == null ? "gone" : "kept");
}
run();)jai"));
		});
		test("object_let_go_elsewhere_dies_on_schedule", [this]() {
			check_eq(std::string(R"x(in|~1|cleared|null|in|~2|stored|done|after|in|stored|done|held|~3|end|)x"), run(R"jai(
shared_ptr<Box> G = new Box();
void clear() { G.l = null; }
string watch(const shared_ptr<Loud>& p) { note("in"); clear(); note("cleared"); return p == null ? "null" : to_string(p.id); }
string take(shared_ptr<Loud>& p) { note("in"); p = null; note("stored"); return "done"; }
void run() {
	shared_ptr<Box> b = G; b.l = new Loud(1); note(watch(b.l));
	b.l = new Loud(2); note(take(b.l)); note("after");
	shared_ptr<Box> own = new Box(); own.l = new Loud(3); shared_ptr<Loud> keep = own.l; note(take(own.l)); note("held"); keep = null; note("end");
}
run();)jai"));
		});
		test("reference_kept_past_the_call", [this]() {
			check_eq(std::string(R"x(8|9|-1|4|5|5|50|51|1|57|57|)x"), run(R"jai(
function capture(shared_ptr<Node>& p) { return [&p]() { return p == null ? -1 : p.x; }; }
function capture_all(int& p) { return [&]() { p = p + 1; return p; }; }
int& pick(int& p) { return p; }
shared_ptr<Node>& pick_h(shared_ptr<Node>& p) { return p; }
int alias(int& p) { int& q = p; q = q + 5; auto& z = q; z += 1; return p; }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node(); r.h.x = 8;
	function f = capture(r.h); note(to_string(f())); r.h.x = 9; note(to_string(f())); r.h = null; note(to_string(f()));
	function inc = capture_all(r.i); note(to_string(inc())); note(to_string(inc())); note(to_string(r.i));
	pick(r.i) = 50; note(to_string(r.i)); int& kept = pick(r.i); kept += 1; note(to_string(r.i));
	pick_h(r.h) = new Node(); note(to_string(r.h.x));
	note(to_string(alias(r.i))); note(to_string(r.i));
}
run();)jai"));
		});
		test("kept_reference_outlives_other_calls", [this]() {
			check_eq(std::string(R"x(2|2|70,2|2|70|)x"), run(R"jai(
int& pick(int& p) { return p; }
int rd(const int& p) { return p; }
void run() {
	shared_ptr<Rig> a = new Rig(); shared_ptr<Rig> b = new Rig(); a.i = 1; b.i = 2;
	int& kept = pick(a.i);
	note(to_string(rd(b.i))); note(to_string(rd(b.i)));
	kept = 70; note(to_string(a.i) + "," + to_string(b.i));
	function f = [&kept]() { return kept; };
	note(to_string(rd(b.i))); note(to_string(f()));
}
run();)jai"));
		});
		test("tail_calls", [this]() {
			check_eq(std::string(R"x(3|3|)x"), run(R"jai(
int last(const int& p, int d) { if (d > 0) { return last(p, d - 1); } return p; }
int leafx(const shared_ptr<Node>& p) { return p.x; }
int tail(shared_ptr<Rig> r) { return last(r.i, 2); }
int tail_h(shared_ptr<Rig> r) { r.h = new Node(); r.h.x = 3; return leafx(r.h); }
void run() { shared_ptr<Rig> r = new Rig(); note(to_string(tail(r))); note(to_string(tail_h(new Rig()))); }
run();)jai"));
		});
		test("in_a_coroutine_body", [this]() {
			check_eq(std::string(R"x(1|1|10|10|11|11|)x"), run(R"jai(
int rd(const shared_ptr<Node>& p) { return p.x; }
void wr(int& p, int v) { p = v; }
coroutine int body(shared_ptr<Rig> r) { yield rd(r.h); r.h.x = 5; yield rd(r.h) + rd(r.h); wr(r.i, 11); yield r.i; }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node();
	var a = body(r); var b = body(r);
	note(to_string(a.next())); note(to_string(b.next())); note(to_string(a.next())); note(to_string(b.next())); note(to_string(a.next())); note(to_string(r.i));
}
run();)jai"));
		});
		test("throw_while_bound_then_bound_again", [this]() {
			check_eq(std::string(R"x(deep 3|4|deep 4|5|deep 5|6|)x"), run(R"jai(
int risky(const shared_ptr<Node>& p, int d) { if (d == 0) { throw "deep " + to_string(p.x); } return risky(p, d - 1); }
int rd(const shared_ptr<Node>& p) { return p.x; }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node(); r.h.x = 3;
	for (int i = 0; i < 3; ++i) { try { risky(r.h, i + 2); } catch (e) { note(e); } r.h.x = r.h.x + 1; note(to_string(rd(r.h))); }
}
run();)jai"));
		});
		test("deep_recursion_grows_the_stack_under_a_place", [this]() {
			check_eq(std::string(R"x(12|4|12|)x"), run(R"jai(
int down(const shared_ptr<Node>& p, int d) { int a = d; int b = d + 1; int c = d + 2; if (d == 0) { return p.x; } return down(p, d - 1) + (a + b + c) * 0; }
int grow(const int& p, int d) { if (d == 0) { return p; } array<int> pad = [d, d, d]; return grow(p, d - 1) + pad[0] * 0; }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node(); r.h.x = 12; r.i = 4;
	note(to_string(down(r.h, 120))); note(to_string(grow(r.i, 120))); note(to_string(down(r.h, 3)));
}
run();)jai"));
		});
		test("treap_through_field_references", [this]() {
			check_eq(std::string(R"x(211|22155|15|)x"), run(R"jai(
void merge(shared_ptr<Node> lower, shared_ptr<Node> greater, shared_ptr<Node>& result) {
	if (lower == null) { result = greater; } else if (greater == null) { result = lower; }
	else if (lower.y < greater.y) { result = lower; merge(lower.right, greater, lower.right); }
	else { result = greater; merge(lower, greater.left, greater.left); }
}
void split(shared_ptr<Node> orig, shared_ptr<Node>& lower, shared_ptr<Node>& greater_or_equal, int value) {
	if (orig == null) { lower = null; greater_or_equal = null; }
	else if (orig.x < value) { lower = orig; split(orig.right, orig.right, greater_or_equal, value); }
	else { greater_or_equal = orig; split(orig.left, lower, orig.left, value); }
}
int seed = 7;
int next() { seed = (seed * 1103515245 + 12345) % 2147483648; return seed; }
void insert(shared_ptr<Node>& root, int x) {
	shared_ptr<Node> lower = null; shared_ptr<Node> rest = null; shared_ptr<Node> equal = null; shared_ptr<Node> greater = null;
	split(root, lower, rest, x); split(rest, equal, greater, x + 1);
	if (equal == null) { equal = new Node(); equal.x = x; equal.y = next(); }
	shared_ptr<Node> tmp = null; merge(lower, equal, tmp); merge(tmp, greater, root);
}
int count(const shared_ptr<Node>& n) { if (n == null) { return 0; } return 1 + count(n.left) + count(n.right); }
int depth(const shared_ptr<Node>& n) { if (n == null) { return 0; } int a = depth(n.left); int b = depth(n.right); return 1 + (a > b ? a : b); }
int sum(const shared_ptr<Node>& n) { if (n == null) { return 0; } return n.x + sum(n.left) + sum(n.right); }
void run() {
	shared_ptr<Node> root = null;
	for (int i = 0; i < 300; ++i) { insert(root, (i * 37) % 211); }
	note(to_string(count(root))); note(to_string(sum(root))); note(to_string(depth(root)));
}
run();)jai"));
		});
		test("a_handle_reference_takes_no_count", [this]() {
			check_eq(std::string(R"x(1|1|11|2|1|)x"), run(R"jai(
int counts(const shared_ptr<Node>& p) { return p.use_count(); }
int counts_on(shared_ptr<Node>& p) { return counts(p) * 10 + p.use_count(); }
int by_value(shared_ptr<Node> p) { return p.use_count(); }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node();
	note(to_string(r.h.use_count())); note(to_string(counts(r.h))); note(to_string(counts_on(r.h))); note(to_string(by_value(r.h))); note(to_string(r.h.use_count()));
}
run();)jai"));
		});
		test("local_read_const_and_plain", [this]() {
			check_eq(std::string(R"x(3|7|3|4|abc!|5|3.0|4|-1|10|8|7|x!|6|)x"), run(R"jai(
int rd_i(const int& p) { return p; }
int rd_h(const shared_ptr<Node>& p) { return p == null ? -1 : p.x; }
int rd_v(const V& p) { return p.x + p.y; }
int rd_im(int& p) { return p + 1; }
string rd_s(const string& p) { return p + "!"; }
int rd_a(const array<int>& p) { return p.size() + p[1]; }
float rd_f(const float& p) { return p * 2.0; }
int rd_any(const var& p) { return p; }
void run() {
	int li = 3; shared_ptr<Node> lh = new Node(); lh.x = 7; V lv; string ls = "abc"; array<int> la = [1, 2, 3]; float lf = 1.5; var lany = 4; shared_ptr<Node> ln = null;
	note(to_string(rd_i(li))); note(to_string(rd_h(lh))); note(to_string(rd_v(lv))); note(to_string(rd_im(li))); note(rd_s(ls)); note(to_string(rd_a(la)));
	note(to_string(rd_f(lf))); note(to_string(rd_any(lany))); note(to_string(rd_h(ln)));
	li = 10; lh.x = 8; lv.x = 5; ls = "x"; la.push(9);
	note(to_string(rd_i(li))); note(to_string(rd_h(lh))); note(to_string(rd_v(lv))); note(rd_s(ls)); note(to_string(rd_a(la)));
}
run();)jai"));
		});
		test("local_write_lands_in_the_local", [this]() {
			check_eq(std::string(R"x(5|7|1,9|abcde|9,4|45|5|24,31|)x"), run(R"jai(
void put(shared_ptr<Node>& slot, shared_ptr<Node> v) { slot = v; }
void bump(int& p) { p = p + 1; p += 2; ++p; }
void setv(V& p) { p.x = 40; p = V(); p.y = 9; }
void text(string& p) { p = p + "d"; p += "e"; }
void grow(array<int>& p) { p.push(4); p[0] = 9; }
void add(int& total, const int& i) { total = total + i; }
void skip(int& i) { i = i + 1; }
void run() {
	int li = 3; shared_ptr<Node> lh = null; V lv; string ls = "abc"; array<int> la = [1, 2, 3]; shared_ptr<Node> n = new Node(); n.x = 5;
	put(lh, n); bump(li); setv(lv); text(ls); grow(la);
	note(to_string(lh.x)); note(to_string(li)); note(to_string(lv.x) + "," + to_string(lv.y)); note(ls); note(to_string(la[0]) + "," + to_string(la.size()));
	int total = 0; for (int i = 0; i < 10; ++i) { add(total, i); } note(to_string(total));
	int seen = 0; for (int i = 0; i < 10; ++i) { skip(i); seen = seen + 1; } note(to_string(seen));
	int sum = 0; for (int i = 0; i < 6; ++i) { int before = li; bump(li); sum += li - before; } note(to_string(sum) + "," + to_string(li));
}
run();)jai"));
		});
		test("local_reference_kept_past_the_call", [this]() {
			check_eq(std::string(R"x(2|11|11|2|2|70,2|7|7|41|42|)x"), run(R"jai(
function capture(int& p) { return [&p]() { p = p + 1; return p; }; }
int& pick(int& p) { return p; }
int rd(const int& p) { return p; }
int alias(int& p) { int& q = p; q = q + 5; return p; }
function make() { int owned = 40; return capture(owned); }
void run() {
	int a = 1; int b = 2;
	function f = capture(a); note(to_string(f())); a = 10; note(to_string(f())); note(to_string(a));
	int& kept = pick(a); note(to_string(rd(b))); note(to_string(rd(b))); kept = 70; note(to_string(a) + "," + to_string(b));
	note(to_string(alias(b))); note(to_string(b));
	function g = make(); note(to_string(g())); note(to_string(g()));
}
run();)jai"));
		});
		test("local_under_recursion_and_tail_calls", [this]() {
			check_eq(std::string(R"x(4|12|6|4|)x"), run(R"jai(
int down(const int& p, int d) { if (d == 0) { return p; } array<int> pad = [d, d, d]; return down(p, d - 1) + pad[0] * 0; }
int last(const int& p, int d) { if (d > 0) { return last(p, d - 1); } return p; }
int tail() { int x = 6; return last(x, 2); }
int deep(const shared_ptr<Node>& p, int d) { int a = d; int b = d; if (d == 0) { return p.x; } return deep(p, d - 1) + (a - b); }
void run() {
	int li = 4; shared_ptr<Node> lh = new Node(); lh.x = 12;
	note(to_string(down(li, 120))); note(to_string(deep(lh, 120))); note(to_string(tail())); note(to_string(down(li, 2)));
}
run();)jai"));
		});
		test("local_narrowed_or_let_go_during_the_call", [this]() {
			check_eq(std::string(R"x(woof>Reference to a 'Dog' now names a 'Cat'|woofwoof|in|~1|cleared|null|after|in|cleared|2|held|~2|end|)x"), run(R"jai(
[[warn_mode]];
class Animal { string say() { return "..."; } }
class Dog : Animal { string say() override { return "woof"; } }
class Cat : Animal { string say() override { return "meow"; } }
string hear(Dog& d, function change) { string before = d.say(); change(); try { return before + d.say(); } catch (e) { return before + ">" + e; } }
string watch(const shared_ptr<Loud>& p, function clear) { note("in"); clear(); note("cleared"); return p == null ? "null" : to_string(p.id); }
void run() {
	var pet = Dog(); note(hear(pet, [&]() { pet = Cat(); }));
	Dog rex; note(hear(rex, [&]() { rex = Dog(); }));
	shared_ptr<Loud> l = new Loud(1); note(watch(l, [&]() { l = null; })); note("after");
	shared_ptr<Loud> m = new Loud(2); shared_ptr<Loud> also = m; note(watch(m, [&]() { also = null; })); note("held"); m = null; note("end");
}
run();)jai"));
		});
		test("stores_of_every_kind_through_a_field_and_a_local", [this]() {
			check_eq(std::string(R"x(1|Cannot assign string to field 'i' of Bag (declared int)|null,2.25,9,true,t,3,7,105|82|store|~1|stored|~2|cleared|after|1|Cannot assign string to 'p' (declared int&)|null,2.25,9,true,t,3,105|82|store|~3|stored|~2|cleared|end|)x"), run(R"jai(
class Base { int n = 1; }
class Derived : Base { int m = 2; }
class Counted { int n = 0; Counted& operator=(const Counted& o) { n = o.n + 100; return this; } }
class Bag { shared_ptr<Base> b = null; float f = 1.5; int i = 3; bool flag = false; string s = "s"; array<int> a = [1]; var any = 1; Counted c; shared_ptr<Loud> l = null; }
void seth(shared_ptr<Base>& p, shared_ptr<Base> v) { p = v; }
void setd(shared_ptr<Base>& p) { p = new Derived(); }
void setf(float& p) { p = 2; p = p + 0.25; }
string seti(int& p) { p = 9; var t = "text"; try { p = t; return "stored"; } catch (e) { return e; } }
void setb(bool& p) { p = true; p = !p; p = 1 < 2; }
void sets(string& p) { p = "t"; }
void seta(array<int>& p) { p = [4, 5, 6]; p = p; }
void setany(var& p) { p = "now text"; p = [1, 2]; p = 7; }
void setc(Counted& p) { Counted fresh; fresh.n = 5; p = fresh; }
int chained(int& p) { int seen = (p = 41); return seen + p; }
void setl(shared_ptr<Loud>& p) { note("store"); p = new Loud(2); note("stored"); p = null; note("cleared"); }
string look(shared_ptr<Bag> g) { return (g.b == null ? "null" : to_string(g.b.n)) + "," + to_string(g.f) + "," + to_string(g.i) + "," + to_string(g.flag) + "," + g.s + "," + to_string(g.a.size()) + "," + to_string(g.any) + "," + to_string(g.c.n); }
void run() {
	shared_ptr<Bag> g = new Bag();
	seth(g.b, new Base()); setd(g.b); note(to_string(g.b.n)); seth(g.b, null); setf(g.f); note(seti(g.i)); setb(g.flag); sets(g.s); seta(g.a); setany(g.any); setc(g.c);
	note(look(g)); note(to_string(chained(g.i))); g.l = new Loud(1); setl(g.l); note("after");
	shared_ptr<Base> lb = null; float lf = 1.5; int li = 3; bool lflag = false; string ls = "s"; array<int> la = [1]; Counted lc; shared_ptr<Loud> ll = new Loud(3);
	seth(lb, new Base()); setd(lb); note(to_string(lb.n)); seth(lb, null); setf(lf); note(seti(li)); setb(lflag); sets(ls); seta(la); setc(lc);
	note((lb == null ? "null" : "set") + "," + to_string(lf) + "," + to_string(li) + "," + to_string(lflag) + "," + ls + "," + to_string(la.size()) + "," + to_string(lc.n));
	note(to_string(chained(li))); setl(ll); note("end");
}
run();)jai"));
		});
		test("compound_stores_through_a_field_and_a_local", [this]() {
			check_eq(std::string(R"x(4,4.5,sabc,xy|Cannot apply '+=' to int and string|4,4.5,sabc,xy|Cannot apply '+=' to int and string|)x"), run(R"jai(
class Bag { float f = 1.5; int i = 3; string s = "s"; array<int> a = [1]; var any = 1; }
void math(int& p) { p += 4; p *= 3; p -= 1; p /= 2; p %= 7; ++p; p++; --p; }
void fmath(float& p) { p += 1; p *= 2.0; p -= 0.5; }
void text(string& p) { p += "a"; p += 'b'; p = p + "c"; }
void anyof(var& p) { p += 1; p = "x"; p += "y"; }
string bad(int& p) { var t = "text"; try { p += t; return "added"; } catch (e) { return e; } }
void run() {
	shared_ptr<Bag> g = new Bag(); math(g.i); fmath(g.f); text(g.s); anyof(g.any); note(to_string(g.i) + "," + to_string(g.f) + "," + g.s + "," + g.any); note(bad(g.i));
	int li = 3; float lf = 1.5; string ls = "s"; var lany = 1; math(li); fmath(lf); text(ls); anyof(lany); note(to_string(li) + "," + to_string(lf) + "," + ls + "," + lany); note(bad(li));
}
run();)jai"));
		});
		test("private_fields_keep_their_access_answer", [this]() {
			check_eq(std::string(R"x(2|3|12|12|4|3602|1601|)x"), run(R"jai(
int grow(int& p) { p = p + 1; return p; }
int peek(const int& p) { return p; }
class Inner { int n = 1; }
class R {
private:
	Inner inner; int count = 5; shared_ptr<Inner> held = null;
public:
	R() { held = new Inner(); }
	int a() { return grow(inner.n); }
	int b() { return grow(count) + peek(count); }
	int c(shared_ptr<R> other) { return grow(other.count) + peek(other.count); }
	int d() { return grow(held.n) + peek(held.n); }
	int total() { return inner.n * 1000 + count * 100 + held.n; }
}
void run() {
	shared_ptr<R> r = new R(); shared_ptr<R> o = new R();
	note(to_string(r.a())); note(to_string(r.a())); note(to_string(r.b())); note(to_string(r.c(o))); note(to_string(r.d())); note(to_string(r.total())); note(to_string(o.total()));
}
run();)jai"));
		});
		test("a_bare_field_of_this", [this]() {
			check_eq(std::string(R"x(4903|8,6,1,9|8610|8|111|234|243|123,6,1,9|1008|7903|11,6,1,9|22|let go|~Quiet|4|after|)x"), run(R"jai(
int rd(const int& p) { return p; }
int rdh(const shared_ptr<Node>& p) { return p == null ? -1 : p.x; }
int rdv(const V& p) { return p.x + p.y; }
void bump(int& p) { p = p + 1; p += 2; }
void put(shared_ptr<Node>& p, shared_ptr<Node> v) { p = v; }
void setv(V& p) { p.x = 40; p = V(); p.y = 9; }
int& pick(int& p) { return p; }
class Base { int count = 5; shared_ptr<Node> h = null; V v; string s = "s"; var any = 1;
	int reads() { return rd(count) * 1000 + rdh(h) * 100 + rdv(v); }
	void writes(shared_ptr<Node> n) { bump(count); put(h, n); setv(v); }
	int tail() { return rd(count); }
	int kept() { int& k = pick(count); rd(count); bump(count); k = k + 100; return count; }
	int twice() { bump(count); bump(count); return rd(count) + rd(count); }
	int through_lambda() { function f = [&]() { bump(count); return rd(count); }; return f() + f(); }
	string text() { return to_string(count) + "," + (h == null ? "null" : to_string(h.x)) + "," + to_string(v.x) + "," + to_string(v.y); }
}
class Derived : Base { int extra = 7; int own() { bump(extra); bump(count); return rd(extra) * 100 + rd(count); } }
shared_ptr<Base> G = null;
int drop_then_read(const int& p) { G = null; note("dropped"); return p; }
class Quiet { int n = 3; ~Quiet() { note("~Quiet"); } int go() { return drop_me(n); } }
shared_ptr<Quiet> Q = null;
int drop_me(int& p) { Q = null; note("let go"); p = p + 1; return p; }
void run() {
	shared_ptr<Base> b = new Base(); shared_ptr<Node> n = new Node(); n.x = 6;
	note(to_string(b.reads())); b.writes(n); note(b.text()); note(to_string(b.reads())); note(to_string(b.tail())); note(to_string(b.kept())); note(to_string(b.twice()));
	note(to_string(b.through_lambda())); note(b.text());
	shared_ptr<Derived> d = new Derived(); note(to_string(d.own())); note(to_string(d.reads())); d.writes(n); note(d.text());
	note(to_string((new Base()).twice()));
	Q = new Quiet(); note(to_string(Q.go())); note("after");
}
run();)jai"));
		});
		test("a_this_field_of_this", [this]() {
			check_eq(std::string(R"x(4903|8,6,1,9|8610|8|111|234|243|123,6,1,9|1008|7903|11,6,1,9|22|let go|~Quiet|4|after|)x"), run(R"jai(
int rd(const int& p) { return p; }
int rdh(const shared_ptr<Node>& p) { return p == null ? -1 : p.x; }
int rdv(const V& p) { return p.x + p.y; }
void bump(int& p) { p = p + 1; p += 2; }
void put(shared_ptr<Node>& p, shared_ptr<Node> v) { p = v; }
void setv(V& p) { p.x = 40; p = V(); p.y = 9; }
int& pick(int& p) { return p; }
class Base { int count = 5; shared_ptr<Node> h = null; V v; string s = "s"; var any = 1;
	int reads() { return rd(this.count) * 1000 + rdh(this.h) * 100 + rdv(this.v); }
	void writes(shared_ptr<Node> n) { bump(this.count); put(this.h, n); setv(this.v); }
	int tail() { return rd(this.count); }
	int kept() { int& k = pick(this.count); rd(this.count); bump(this.count); k = k + 100; return count; }
	int twice() { bump(this.count); bump(this.count); return rd(this.count) + rd(this.count); }
	int through_lambda() { function f = [&]() { bump(this.count); return rd(this.count); }; return f() + f(); }
	string text() { return to_string(count) + "," + (h == null ? "null" : to_string(h.x)) + "," + to_string(v.x) + "," + to_string(v.y); }
}
class Derived : Base { int extra = 7; int own() { bump(this.extra); bump(this.count); return rd(this.extra) * 100 + rd(this.count); } }
shared_ptr<Base> G = null;
int drop_then_read(const int& p) { G = null; note("dropped"); return p; }
class Quiet { int n = 3; ~Quiet() { note("~Quiet"); } int go() { return drop_me(this.n); } }
shared_ptr<Quiet> Q = null;
int drop_me(int& p) { Q = null; note("let go"); p = p + 1; return p; }
void run() {
	shared_ptr<Base> b = new Base(); shared_ptr<Node> n = new Node(); n.x = 6;
	note(to_string(b.reads())); b.writes(n); note(b.text()); note(to_string(b.reads())); note(to_string(b.tail())); note(to_string(b.kept())); note(to_string(b.twice()));
	note(to_string(b.through_lambda())); note(b.text());
	shared_ptr<Derived> d = new Derived(); note(to_string(d.own())); note(to_string(d.reads())); d.writes(n); note(d.text());
	note(to_string((new Base()).twice()));
	Q = new Quiet(); note(to_string(Q.go())); note("after");
}
run();)jai"));
		});
		test("this_and_bare_fields_judge_alike", [this]() {
			check_eq(std::string(R"x(Reference to a 'Dog' now names a 'Cat'|~T|Reference to a 'Dog' now names a 'Cat'|~T|dropped|~T|4|dropped|~T|4|8,9|5,6|~T|~T|Reference to a 'Dog' now names a 'Cat'|~T|Reference to a 'Dog' now names a 'Cat'|~T|dropped|~T|4|dropped|~T|4|8,9|5,6|~T|~T|Reference to a 'Dog' now names a 'Cat'|~T|Reference to a 'Dog' now names a 'Cat'|~T|dropped|~T|4|dropped|~T|4|8,9|5,6|~T|~T|)x"), run(R"jai(
class Animal { int n = 0; }
class Dog : Animal { Dog() { n = 1; } }
class Cat : Animal { Cat() { n = 2; } }
shared_ptr<T> G = null;
int hold(Dog& d) { G.pet = Cat(); return d.n; }
int read_after_drop(const int& p) { G = null; note("dropped"); return p; }
int bump(int& p) { p = p + 1; return p; }
class T {
	var pet = Dog(); int hp = 4;
	~T() { note("~T"); }
private:
	int secret = 7;
public:
	string names_bare() { try { return to_string(hold(pet)); } catch (e) { return e; } }
	string names_this() { try { return to_string(hold(this.pet)); } catch (e) { return e; } }
	string dead_bare() { try { return to_string(read_after_drop(hp)); } catch (e) { return e; } }
	string dead_this() { try { return to_string(read_after_drop(this.hp)); } catch (e) { return e; } }
	string grow() { return to_string(bump(secret)) + "," + to_string(bump(this.secret)); }
}
class U : T { string grow_derived() { return to_string(bump(hp)) + "," + to_string(bump(this.hp)); } }
void run() {
	for (int i = 0; i < 3; ++i) {
		G = new T(); note(G.names_bare()); G = new T(); note(G.names_this());
		G = new T(); note(G.dead_bare()); G = new T(); note(G.dead_this());
		G = new T(); note(G.grow()); shared_ptr<U> u = new U(); note(u.grow_derived()); G = null;
	}
}
run();)jai"));
		});
		test("fields_of_a_class_with_private_members", [this]() {
			check_eq(std::string(R"x(4,4,1|5,5,9|6,6,9|607|708|809|506,803|Cannot access private member 'secret' of class 'Vault'|Cannot access private member 'secret' of class 'Vault'|)x"), run(R"jai(
int grow(int& p) { p = p + 1; return p; }
int peek(const int& p) { return p; }
int peekh(const shared_ptr<Node>& p) { return p == null ? -1 : p.x; }
void put(shared_ptr<Node>& p, shared_ptr<Node> v) { p = v; }
class Vault {
private:
	int secret = 5; shared_ptr<Node> hidden = null;
public:
	int open = 3; shared_ptr<Node> shown = null;
	Vault() { hidden = new Node(); shown = new Node(); }
	int inside(shared_ptr<Vault> other) { function keep = [&]() { return secret; }; return grow(other.secret) * 100 + peek(other.secret) + peekh(other.hidden) + keep() * 0; }
	int total() { return secret * 100 + open; }
}
string outside(var v) { try { return to_string(grow(v.secret)); } catch (e) { return e; } }
void run() {
	shared_ptr<Vault> a = new Vault(); shared_ptr<Vault> b = new Vault(); shared_ptr<Node> n = new Node(); n.x = 9;
	for (int i = 0; i < 3; ++i) { note(to_string(grow(a.open)) + "," + to_string(peek(a.open)) + "," + to_string(peekh(a.shown))); put(a.shown, n); }
	for (int i = 0; i < 3; ++i) { note(to_string(a.inside(b))); }
	note(to_string(a.total()) + "," + to_string(b.total()));
	for (int i = 0; i < 2; ++i) { note(outside(a)); }
}
run();)jai"));
		});
		test("class_value_local_and_var_field", [this]() {
			check_eq(std::string(R"x(6|12|5|3|9|Cannot pass string to parameter 'p' of 'rd' (declared int&)|)x"), run(R"jai(
int rd(const int& p) { return p; }
int rdany(const var& p) { return p; }
void wr(int& p) { p = p * 2; }
void run() {
	V v; v.x = 6; note(to_string(rd(v.x))); wr(v.x); note(to_string(v.x));
	Rig r; note(to_string(rdany(r.any))); r.any = 9; note(to_string(rd(r.i)));
	try { note(to_string(rd(r.any))); } catch (e) { note(e); }
	r.any = "t"; try { note(to_string(rd(r.any))); } catch (e) { note(e); }
}
run();)jai"));
		});
		test("handle_parameter_bound_to_an_object_reference", [this]() {
			check_eq(std::string(R"x(2|30|30|)x"), run(R"jai(
int obj(const Node& p) { return p.x; }
void setx(Node& p) { p.x = 30; }
void run() {
	shared_ptr<Rig> r = new Rig(); r.h = new Node(); r.h.x = 2;
	note(to_string(obj(r.h))); setx(r.h); note(to_string(r.h.x));
	note(to_string(obj(r.h.left == null ? r.h : r.h.left)));
}
run();)jai"));
		});
		// the slot call's head binds a T& parameter to the caller's local where the plain frame's bind would: a place, a place passed on,
		// a boxed local's cell, a local it boxes, a var
		test("slot_call_reference_rows", [this]() {
			check_eq(std::string(R"x(4|a!|-1|2,11|4|104|210|5|1|209|a!!|0|2,21|209|309|620|6|2|619|a!!!|1|2,31|619|719|1440|7|3|2|4|6|10,1439|in|~7|5|null|)x"), run(R"jai(
int bump(int& p) { p = p + 1; return p; }
string grow(string& s) { s += "!"; return s; }
int relink(shared_ptr<Node>& h, int k) { int old = h == null ? -1 : h.x; h = new Node(); h.x = k; return old; }
int setv(V& v) { v.x = v.x + 10; return v.y; }
int both(int& a, int b) { a = a + 100; return b; }
int leaf(int& p) { p = p * 2; return p; }
int mid(int& p) { return leaf(p) + 1; }
int top(int& p) { return mid(p) + 1; }
int anyref(var& p) { p = p + 1; return 0; }
class Keep { int n = 5; shared_ptr<Loud> l = null; int drop(shared_ptr<Keep>& self) { self = null; shared_ptr<Keep> other = new Keep(); other.n = 99; note("in"); return n; } int add(int& p, int k) { p = p + k; return n; } }
void run() {
	int i = 3; string s = "a"; shared_ptr<Node> h = null; V v; var w = 4;
	for (int k = 0; k < 3; ++k) {
		note(to_string(bump(i))); note(grow(s)); note(to_string(relink(h, k))); note(to_string(setv(v)) + "," + to_string(v.x));
		note(to_string(both(i, i))); note(to_string(i));
		note(to_string(top(i)));
		anyref(w); note(to_string(w));
		int t = k; bump(t); note(to_string(t));
	}
	int c = 0;
	function f = [&]() { c = c + 1; };
	for (int k = 0; k < 3; ++k) { bump(c); f(); note(to_string(c)); }
	shared_ptr<Keep> b = new Keep(); b.l = new Loud(7);
	shared_ptr<Keep> keep = b;
	int r = 0;
	for (int k = 0; k < 2; ++k) { r = r + b.add(i, k); }
	note(to_string(r) + "," + to_string(i));
	keep = null;
	note(to_string(b.drop(b)));
	note(b == null ? "null" : "set");
}
run();)jai"));
		});
		// a T& operand naming the receiver's own slot: the callee's store through it drops the caller's handle, and the receiver lives
		// until its call's pop (a borrowed receiver would read a recycled instance)
		test("slot_call_receiver_named_by_a_reference_operand", [this]() {
			check_eq(std::string(R"x(in|~0|null|in|~1|null|in|~2|null|15|)x"), run(R"jai(
class Keep { int n = 5; shared_ptr<Loud> l = null; int drop(shared_ptr<Keep>& self) { self = null; shared_ptr<Keep> other = new Keep(); other.n = 99; note("in"); return n; } }
int run() {
	int r = 0;
	for (int k = 0; k < 3; ++k) {
		shared_ptr<Keep> b = new Keep(); b.l = new Loud(k);
		r = r + b.drop(b);
		note(b == null ? "null" : "set");
	}
	return r;
}
note(to_string(run()));)jai"));
		});
		// a T& argument naming a program-scope variable or a bare field binds on the plain frame as the general bind binds it
		test("program_scope_reference_arguments", [this]() {
			check_eq(std::string(R"x(11|-1|2,11|12|0|2,21|13|1|2,31|6|16|74|)x"), run(R"jai(
int bump(int& p) { p = p + 1; return p; }
int relink(shared_ptr<Node>& h, int k) { int old = h == null ? -1 : h.x; h = new Node(); h.x = k; return old; }
int setv(V& v) { v.x = v.x + 10; return v.y; }
class Counter { int count = 0; int total = 0; int go() { for (int k = 0; k < 3; ++k) { bump(count); bump(gi); total = total + count; } return total; } }
int gi = 10; shared_ptr<Node> gh = null; V gv;
for (int k = 0; k < 3; ++k) { note(to_string(bump(gi))); note(to_string(relink(gh, k))); note(to_string(setv(gv)) + "," + to_string(gv.x)); }
shared_ptr<Counter> c = new Counter();
note(to_string(c.go())); note(to_string(gi));
int s = 0;
for (int k = 0; k < 4; ++k) { s = s + bump(gi); }
note(to_string(s));)jai"));
		});
		// a counted loop whose end, step or variable a reference binding boxes mid-loop reads them through the box from then on
		test("counted_loop_operands_boxed_mid_loop", [this]() {
			check_eq(std::string(R"x(36343|)x"), run(R"jai(
void grow(int& p) { switch (0) { default: p = p + 2; } }
int run() {
	shared_ptr<Node> x = new Node();
	int n = 4; int step = 1; int seen = 0;
	for (int i = 0; i < n; i += step) { shared_ptr<Node> o = x; seen = seen + 1; if (i == 1) { grow(n); grow(step); } if (seen > 50) { return -1; } }
	int m = 3; int seen2 = 0;
	for (int i = 0; i < m; ++i) { shared_ptr<Node> o = x; seen2 = seen2 + 1; if (i == 0) { function f = [&]() { m = m + 1; }; f(); } if (seen2 > 50) { return -2; } }
	int k = 0; int seen3 = 0;
	for (k = 0; k < 5; ++k) { shared_ptr<Node> o = x; seen3 = seen3 + 1; if (k == 1) { grow(k); } if (seen3 > 50) { return -3; } }
	return seen * 10000 + n * 1000 + step * 100 + seen2 * 10 + seen3;
}
note(to_string(run()));)jai"));
		});
		// `s = s + x` through a reference parameter naming its caller's unboxed local (a place, from the callee's second call on): the
		// append lands in the caller's slot for every parameter kind and store form (the chain and a program-scope operand are the
		// store's other two rows)
		test("string_self_append_through_a_local_place", [this]() {
			check_eq(std::string(R"x(a!b!c!|a0bbc!?d!dexx|a<0>bg|a!b!c!|a1bbc!?d!dexx|a<1>bg|a!b!c!|a2bbc!?d!dexx|a<2>bg|)x"), run(R"jai(
string G = "g";
void bang(string& s) { s = s + "!"; }
void bang_var(var& s) { s = s + "!"; }
void bang_auto(auto& s) { s = s + "!"; }
void join(string& s, string x) { s = s + x; }
void dbl(string& s) { s = s + s; }
void two(string& s) { s = s + "!"; s = s + "?"; }
void keep(string& s) { string before = s; s = s + "!"; s = s + before; }
void fill(string& s, int k) { for (int i = 0; i < k; ++i) { s = s + "x"; } }
void chain(string& s, int i) { s = s + "<" + to_string(i) + ">"; }
void global(string& s) { s = s + G; }
string kinds() { string a = "a"; bang(a); string b = "b"; bang_var(b); string c = "c"; bang_auto(c); return a + b + c; }
string forms(int n) { string a = "a"; join(a, to_string(n)); string b = "b"; dbl(b); string c = "c"; two(c); string d = "d"; keep(d); string e = "e"; fill(e, 2); return a + b + c + d + e; }
string rows(int n) { string a = "a"; chain(a, n); string b = "b"; global(b); return a + b; }
for (int r = 0; r < 3; ++r) { note(kinds()); note(forms(r)); note(rows(r)); })jai"));
		});
		test("string_self_append_wherever_the_local_is_declared", [this]() {
			check_eq(std::string(R"x(0!x!c!v!|b!.|0!1!|1!y!c!v!|l!b!.|0!1!|2!x!c!v!|l!l!b!s!|0!1!|t!|t!|)x"), run(R"jai(
array<string> T = ["x", "y"];
void bang(string& s) { s = s + "!"; }
string locals(int n, string v) { string a = to_string(n); bang(a); string b = T[n & 1]; bang(b); auto c = "c"; bang(c); bang(v); return a + b + c + v; }
string scopes(int n) {
	string out = "";
	for (int i = 0; i < n; ++i) { string ch = "l"; bang(ch); out += ch; }
	{ string ch = "b"; bang(ch); out += ch; }
	switch (n) { case 2: { string ch = "s"; bang(ch); out += ch; break; } default: { out += "."; } }
	return out;
}
string one(int i) { string ch = to_string(i); bang(ch); return ch; }
string called(int n) { string out = ""; for (int i = 0; i < n; ++i) { out += one(i); } return out; }
for (int r = 0; r < 3; ++r) { note(locals(r, "v")); note(scopes(r)); note(called(2)); }
for (int r = 0; r < 2; ++r) { string t = "t"; bang(t); note(t); })jai"));
		});
		// one local under two parameters, a place passed on, a method's and a lambda's parameter, a raise after the store, and a copy
		// taken before the call, which keeps its text
		test("string_self_append_through_shared_and_passed_places", [this]() {
			check_eq(std::string(R"x(aab!!!c!!de|a#b~k!1|a!|ab!:long|aa!a!!|aab!!!c!!de|a#b~k!2|a!|ab!:long|aa!a!!|aab!!!c!!de|a#b~k!3|a!|ab!:long|aa!a!!|)x"), run(R"jai(
void bang(string& s) { s = s + "!"; }
void pair(string& a, string& b) { a = a + b; }
void deep(string& s, int d) { if (d > 0) { deep(s, d - 1); } s = s + "!"; }
void mid(string& s) { bang(s); bang(s); }
void risky(string& s) { s = s + "!"; if (s.size() > 2) { throw "long"; } }
class K { int n = 0; void mark(string& s) { s = s + "#"; n += 1; } string own() { string ch = "k"; bang(ch); return ch; } }
string shared() { string a = "a"; pair(a, a); string b = "b"; deep(b, 2); string c = "c"; mid(c); string d = "d"; string e = "e"; pair(d, e); return a + b + c + d; }
string callees(K& k) { string a = "a"; k.mark(a); auto lam = [](string& s) { s = s + "~"; }; string b = "b"; lam(b); return a + b + k.own() + to_string(k.n); }
string raised(string v) { string ch = v; try { risky(ch); } catch (e) { return ch + ":" + e; } return ch; }
string copied() { string a = "a"; string before = a; bang(a); string after = a; bang(a); return before + after + a; }
K k;
for (int r = 0; r < 3; ++r) { note(shared()); note(callees(k)); note(raised("a")); note(raised("ab")); note(copied()); })jai"));
		});
		// a reference declared from a place takes it on; every way out of the frame mints it as any place's copy does: a reference returned,
		// a lambda that captures it by reference and runs after the frame returns, one that copies its value, a coroutine driven while the
		// frame holds it, a reference declared from it and passed on, and a coroutine body's own declared reference across its yields
		test("a_reference_declared_from_a_place", [this]() {
			check_eq(std::string(R"x(7|3|13|13|4|303|3|5|5|2|7|)x"), run(R"jai(
int& keep(int& p) { int& q = p; q = q + 1; return q; }
function hold(int& p) { int& q = p; q = q + 2; return [&q]() { q = q + 10; return q; }; }
function relay(int& p) { return hold(p); }
function hold_copy(int& p) { int& q = p; return [q]() { return q; }; }
coroutine int ticks(int n) { for (int i = 0; i < n; ++i) { yield i; } }
int drive(int& p) { int& q = p; var c = ticks(3); int s = 0; for (int i = 0; i < 3; ++i) { s += c.next(); q = q + 1; } return s * 100 + q; }
int bump(int& x) { x = x + 1; return x; }
int twice(int& p) { int& q = p; int& w = q; w = w + 3; return bump(q); }
coroutine int own(int v) { int& q = v; yield q; q = q + 5; yield q; }
void run() {
	int a = 1; int& k = keep(a); k = k + 5; note(to_string(a));
	int b = 1; function f = relay(b); note(to_string(b)); note(to_string(f())); note(to_string(b));
	int c = 4; function g = hold_copy(c); c = 9; note(to_string(g()));
	int d = 0; note(to_string(drive(d))); note(to_string(d));
	int e = 1; note(to_string(twice(e))); note(to_string(e));
	var o = own(2); note(to_string(o.next())); note(to_string(o.next()));
}
run();)jai"));
		});
		// a place passed on through a general push (a callee no plain frame takes: a defaulted parameter, handles by value) stays a place, and every way out of the callee mints
		// it: a reference returned, a lambda that captures it by reference and runs after both frames return, a store through it, and
		// the handle row and the admission the general bind asks
		test("a_place_passed_on_through_a_general_push", [this]() {
			check_eq(std::string(R"x(7|11|11|7|6|)x"), run(R"jai(
shared_ptr<Node> spare = null;
int& pick(int& p, int h = 0) { p = p + 1; return p; }
function grab(int& p, int h = 0) { return [&p]() { p = p + 10; return p; }; }
void merge(shared_ptr<Node> a, shared_ptr<Node> b, shared_ptr<Node>& out) { if (a == null) { out = b; } else { out = a; } }
int& via(int& p) { return pick(p); }
function via_grab(int& p) { return grab(p); }
void via_merge(shared_ptr<Node>& root, shared_ptr<Node> x) { merge(null, x, root); }
int rd_v(V& v, int h = 0) { return v.x + v.y; }
int via_v(V& v) { return rd_v(v); }
void run() {
	int a = 1; int& k = via(a); k = k + 5; note(to_string(a));
	int b = 1; function f = via_grab(b); note(to_string(f())); note(to_string(b));
	shared_ptr<Node> root = null; shared_ptr<Node> n = new Node(); n.x = 7; via_merge(root, n); note(to_string(root.x));
	V v; v.x = 4; note(to_string(via_v(v)));
}
run();)jai"));
		});
		// A handle given to a U& names the handle's object, wherever the handle lives, for as long as something keeps the object: no count is taken, a touch after
		// its end raises, and a handle only the argument keeps lives to the end of the call. Each call runs often enough for its site and its row to be warm
		// An element of a by-value call's result dies with its statement, at whatever depth: a T& that would lose the store is refused it. What a
		// call returns by T&, or a handle on the way, names a place at every step
		test("an_element_of_a_call_s_result_is_a_place_where_the_call_returned_one", [this]() {
			const std::string given = R"jai(
class P { int a = 1; array<int> own = [4, 5]; void bump() { a += 1; } }
class N { array<array<int>> xs = [[1, 2], [3]]; map<string, map<string, int>> m = {{"a", {{"b", 1}}}}; array<array<P>> ps = [[P()]]; array<array<shared_ptr<P>>> hs = [[new P()]]; array<array<array<int>>> cube = [[[1, 2]]];
	array<array<int>> nums() { return xs; } array<array<int>>& numr() { return xs; } map<string, map<string, int>> maps() { return m; } map<string, map<string, int>>& mapr() { return m; }
	array<array<P>> two() { return ps; } array<array<P>>& twor() { return ps; } array<array<shared_ptr<P>>> hands() { return hs; } array<array<array<int>>>& cuber() { return cube; } }
void set(int& x) { x += 70; } int look(int& x) { return x; }
int& at(var z, int i) { return z.numr()[0][i]; }
)jai";
			check_program("[[71, 73], [73]]\n"
				"{\"a\": {\"b\": 72}}\n"
				"72[4, 5, 6]\n"
				"71[4, 9]\n"
				"[[[72, 72]]]\n"
				"[[141, 73], [143]][[[142, 142]]]\n"
				"[[141, 73], [143]]\n"
				"737272\n"
				"143730214\n"
				"[[1, 1], [143]]\n"
				"[[71, 72], [213]]\n"
				"{\"a\": {\"b\": 143}}\n"
				"143[4, 5, 6, 6]\n"
				"141[4, 9]\n"
				"[[[213, 212]]]\n"
				"[[141, 72], [283]][[[283, 282]]]\n"
				"[[141, 72], [283]]\n"
				"72143143\n"
				"283720213\n"
				"[[1, 1], [283]]",
				given + R"jai(
N held; void go(var& w, N& n) { int one = 1; var v = 0; bool yes = true;
set(w.numr()[0][0]); set(w.numr()[v][v + 1]); set(w.numr()[one][one - 1]); auto& a = w.numr()[0][one]; a += 1; print(n.xs);
set(w.mapr()["a"]["b"]); auto& b = w.mapr()["a"]["b"]; b += 1; print(n.m);
set(w.twor()[0][0].a); auto& c = w.twor()[0][0]; c.a += 1; w.twor()[0][0].own.push(6); print(n.ps[0][0].a, n.ps[0][0].own);
set(w.hands()[0][0]->a); auto& d = w.hands()[0][0]->own[1]; d = 9; print(n.hs[0][0]->a, n.hs[0][0]->own);
set(w.cuber()[0][0][1]); set(w.cuber()[v][v][v + 0]); w.cuber()[0][0][0] += 1; print(n.cube);
set(n.xs.back()[0]); set(n.cube.back()[0][1]); set(n.cube.first()[one - 1][0]); set((yes ? w.numr() : n.xs)[0][0]); print(n.xs, n.cube);
at(n, 1) = 5; print(n.xs);
print(look(w.nums()[0][1]), look(w.two()[0][0].a), look(w.maps()["a"]["b"]));
const auto& e = w.nums()[1][0]; int f = w.nums()[0][1]; auto g = w.two()[0][0]; g.a = 0; w.two()[0][0].bump(); print(e, f, g.a, w.nums()[0][0] + w.nums()[0][1]);
for (auto& x : w.numr()[0]) { x = 1; } for (auto& x : w.nums()[0]) { x = 2; } print(n.xs);
}
var& hw = held; for (int i = 0; i < 2; ++i) { go(hw, held); }
)jai");
			const std::string no_place = "Cannot take reference of non-lvalue expression", no_argument = "Cannot pass non-lvalue to reference parameter 'x' of 'set'";
			struct refused { const char* use; std::string said; };
			for (const refused& r : std::vector<refused>{
			         {"auto& a = w.nums()[0][0]; a = 7;", no_place}, {"int& a = w.nums()[i][i + 1]; a = 7;", no_place}, {"auto& a = w.maps()[\"a\"][\"b\"]; a = 7;", no_place},
			         {"auto& a = w.two()[0][0]; a.a = 7;", no_place}, {"auto& a = w.two()[0][0].a; a = 7;", no_place}, {"auto lam = []() { return [[1, 2]]; }; auto& a = lam()[0][0]; a = 7;", no_place},
			         {"set(w.nums()[0][0]);", no_argument}, {"set(w.nums()[i][i + 1]);", no_argument}, {"set(w.maps()[\"a\"][\"b\"]);", no_argument}, {"set(w.two()[0][0].a);", no_argument},
			         {"cast<int&>(w.nums()[0][0]) = 7;", no_place}, {"part(w) = 7;", "Function with reference return type must return an lvalue reference"}}) {
				const std::string program = given + "int& part(var z) { return z.nums()[0][0]; } string tried(var w, int i) { try { " + r.use + " return \"ran\"; } catch (e) { return e; } } "
				                            "N n; string first = tried(n, 0); for (int k = 0; k < 3; ++k) { if (tried(n, 0) != first) { print(\"another\"); } } print(first);";
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				const std::string got = printed_output(*eng, program);
				check_true(got.starts_with(r.said), std::string(r.use) + " -> " + got);
			}
		});

		// The same with a member between, `w.held().c[0]`: an element of a field is a place where the field is one
		test("an_element_of_a_field_of_a_call_s_result_is_a_place_where_the_field_is", [this]() {
			const std::string given = R"jai(
class P { int a = 1; }
class H { array<int> c = [1, 2]; map<string, int> m = {{"a", 1}}; array<P> ps = [P()]; array<array<int>> g = [[1, 2], [3]]; array<int>& _get_items() { return c; } array<int> _get_copy() { return c; } }
class O { H in; shared_ptr<H> h = new H(); array<H> hs = [H()]; H held() { return in; } H& ref() { return in; } shared_ptr<H> hand() { return h; } shared_ptr<H> fresh() { return new H(); } array<H> all() { return hs; } array<H>& allr() { return hs; } }
void set(int& x) { x += 70; } int look(int& x) { return x; } int read(const int& x) { return x; } int taken(P p) { p.a += 1; return p.a; } int total(const array<int>& xs) { return xs[0] + xs[1]; }
int& at(var q, int i) { return q.ref().c[i]; }
)jai";
			check_program("[71, 72]{\"a\": 71}71[[1, 142], [3]]\n"
				"[71, 2][[1, 72], [4]]72\n"
				"[71, 73][[1, 142], [3, 4]]{\"a\": 72}\n"
				"[1, 72][[71, 2], [3]][141, 73][71, 3]\n"
				"73721071\n"
				"731727272143737371\n"
				"[213, 144, 215]\n"
				"[211, 143]{\"a\": 142}141[[1, 282], [3, 4]]\n"
				"[142, 3][[1, 142], [5]]143\n"
				"[211, 144][[1, 282], [3, 4, 4]]{\"a\": 143}\n"
				"[1, 142][[141, 2], [3]][281, 144][142, 4]\n"
				"14414310141\n"
				"1441142142142283144144141\n"
				"[213, 144, 215]",
				given + R"jai(
O real; array<int> out = [0, 0, 0]; void go(var& w, O& o) { int one = 1; var v = 0;
set(w.ref().c[0]); set(w.ref().c[one]); set(w.ref().m["a"]); set(w.ref().ps[0].a); set(w.ref().g[0][1]); set(w.ref().g[v][v + 1]); print(o.in.c, o.in.m, o.in.ps[0].a, o.in.g);
set(w.hand()->c[0]); set(w.hand()->g[0][one]); set(w.hand()->ps[0].a); auto& a = w.hand()->g[1][0]; a += 1; P& p = w.hand()->ps[0]; p.a += 1; print(o.h->c, o.h->g, o.h->ps[0].a);
int& b = w.ref().c[1]; b += 1; auto& c = w.ref().g[1]; c.push(4); cast<int&>(w.ref().m["a"]) += 1; at(w, 0) += 5; print(o.in.c, o.in.g, o.in.m);
set(w.allr()[0].c[1]); set(w.allr()[v].g[v][v]); set(w.ref().items[0]); int& d = w.hand()->items[1]; d += 1; set(w.fresh()->c[0]); print(o.hs[0].c, o.hs[0].g, o.in.c, o.h->c);
const int& e = w.held().c[1]; const auto& f = w.hand()->c[0]; o.h->c[0] += 1; int g = w.held().g[0][0]; auto h = w.held().ps[0]; h.a = 0; print(e, f, g, h.a, o.in.ps[0].a);
print(look(w.held().c[1]), read(w.held().g[0][0]), read(w.all()[0].c[1]), taken(w.held().ps[0]), taken(w.ref().ps[0]), total(w.held().g[0]), look(w.held().copy[1]), look(o.held().c[1]), o.in.ps[0].a);
parallel_for (int i = 0; i < 3; ++i) { O q; set(q.ref().c[0]); set(q.hand()->c[0]); set(q.hand()->g[0][i % 2]); q.ref().c[1] = i; out[i] = q.in.c[0] + q.h->c[0] + q.h->g[0][0] + q.in.c[1]; } print(out);
}
var& vo = real; for (int i = 0; i < 2; ++i) { go(vo, real); }
)jai");
			const std::string no_place = "Cannot take reference of non-lvalue expression", no_argument = "Cannot pass non-lvalue to reference parameter 'x' of 'set'";
			struct refused { const char* use; std::string said; };
			for (const refused& r : std::vector<refused>{
			         {"set(w.held().c[0]);", no_argument}, {"set(w.held().c[i]);", no_argument}, {"set(w.held().m[\"a\"]);", no_argument}, {"set(w.held().ps[0].a);", no_argument}, {"set(w.held().g[0][1]);", no_argument},
			         {"set(w.held().g[i][i + 1]);", no_argument}, {"set(w.all()[0].c[1]);", no_argument}, {"set(w.all()[0].ps[0].a);", no_argument}, {"set(w.held().copy[0]);", no_argument}, {"set(w.ref().copy[0]);", no_argument},
			         {"int& a = w.held().c[0]; a = 7;", no_place}, {"auto& a = w.held().g[0]; a.push(7);", no_place}, {"P& a = w.held().ps[0]; a.a = 7;", no_place}, {"auto& a = w.fresh()->c[0]; a = 7;", no_place},
			         {"cast<int&>(w.held().c[0]) = 7;", no_place}, {"part(w) = 7;", "Function with reference return type must return an lvalue reference"}}) {
				const std::string program = given + "int& part(var z) { return z.held().c[0]; } string tried(var w, int i) { try { " + r.use + " return \"ran\"; } catch (e) { return e; } } "
				                            "O n; string first = tried(n, 0); for (int k = 0; k < 3; ++k) { if (tried(n, 0) != first) { print(\"another\"); } } print(first);";
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				const std::string got = printed_output(*eng, program);
				check_true(got.starts_with(r.said), std::string(r.use) + " -> " + got);
			}
		});

		// A store into a container a call gave by value is refused, whatever lies beside the element in it and however the key is spelled; one through a
		// handle in it, or into what the call returned by T&, is made
		test("a_store_into_what_a_call_gave_is_refused_but_through_a_handle", [this]() {
			check_program("EEEEEEEEE\nEEEEEEEEEEEEEEEEEEEEE\nEEEEEEEEEEEEEEEEEEEEE\nokokokokokokokokokokokok15[7, 14][9, 2]\nokokok[[8, -1], [9, 7]]{\"k\": [7, 5]}EEEEEE\nEEEEEEokokok4\nKey \"zz\" not found in map|Array index must be an integer", R"jai(
class P { int v = 0; array<int> l = [1, 2]; P(int a) { v = a; } } shared_ptr<P> G = new P(3); shared_ptr<P> H = new P(5);
var plain(int i) { return {"a": {"n": i, "l": [i, i + 1]}}; }
var valued(int i) { return {"a": {"n": i, "p": P(i), "l": [i, i + 1]}, "b": [P(i)]}; }
var handled(int i) { return {"a": {"n": i, "p": P(i), "h": G, "l": [i, i + 1]}, "b": [G, H]}; }
class N { array<array<int>> xs = [[1, 2], [3, 4]]; map<string, array<int>> m = {{"k", [1, 2]}}; array<array<int>>& numr() { return xs; } array<array<int>> nums() { return xs; } map<string, array<int>>& mapr() { return m; } } N n; var& vn = n;
string key(string k) { return k; } int at(int i) { return i; }
string tried(function<void()> f) { string s = ""; for (int i = 0; i < 3; ++i) { try { f(); s += "ok"; } catch (e) { s += e.message.starts_with("Cannot assign to ") ? "E" : e.message; } } return s; }
string k = "a"; string l = "l";
print(tried([&]() { plain(1)["a"]["l"][1] = 4; }), tried([&]() { plain(1)[key("a")]["l"][1] = 4; }), tried([&]() { plain(1)[k][l][1] += 4; }));
print(tried([&]() { valued(1)["a"]["l"][1] = 4; }), tried([&]() { valued(1)[key("a")]["l"][1] = 4; }), tried([&]() { valued(1)[k][l][1] = 4; }), tried([&]() { valued(1)[k][l][at(1)] += 4; }), tried([&]() { valued(1)[key("a")][key("l")][1]++; }), tried([&]() { valued(1)["b"][0].l[1] = 4; }), tried([&]() { valued(1)[key("a")]["p"].v = 4; }));
print(tried([&]() { handled(1)["a"]["l"][1] = 4; }), tried([&]() { handled(1)[key("a")]["l"][1] = 4; }), tried([&]() { handled(1)[k][l][1] = 4; }), tried([&]() { handled(1)[k][l][at(1)] += 4; }), tried([&]() { handled(1)[key("b")][0] = H; }), tried([&]() { handled(1)[key("a")]["p"].l[1] = 4; }), tried([&]() { handled(1)[key("a")]["p"].v += 4; }));
print(tried([&]() { handled(1)["a"]["h"]->v += 4; }), tried([&]() { handled(1)[key("a")]["h"]->l[1] += 4; }), tried([&]() { handled(1)[key("b")][at(1)]->l[0] = 9; }), tried([&]() { handled(1)[k][key("h")]->l[0] = 7; }), G->v, G->l, H->l);
print(tried([&]() { vn.numr()[1][0] = 9; vn.numr()[at(1)][at(1)] += 1; vn.mapr()["k"][0] = 7; vn.mapr()[key("k")][1]++; n.numr()[0][at(0)] *= 2; n.numr()[0][1]--; }), n.xs, n.m, tried([&]() { vn.nums()[1][0] = 9; }), tried([&]() { vn.nums()[at(1)][at(0)] += 9; }));
var beside(int i) { return {"a": {"p": P(i)}, "b": {"h": H}, "c": [H]}; } string once(function<void()> f) { try { f(); return "ok"; } catch (e) { return e.message; } } H->v = 1;
print(tried([&]() { beside(1)[key("a")]["p"].v = 4; }), tried([&]() { beside(1)[key("a")]["p"].l[1] += 4; }), tried([&]() { beside(1)[key("b")]["h"]->v += 1; }), H->v);
print(once([&]() { beside(1)["zz"]["p"].v = 4; }) + "|" + once([&]() { beside(1)["c"]["p"].v = 4; }));
)jai");
		});

		// In a constructor's initializer list a parameter's name is the parameter, whatever part of it a T& takes and whatever field or program variable has
		// the name; a field's own initializer names the class's members
		test("an_initializer_binds_a_part_of_the_constructor_s_parameter", [this]() {
			check_program(R"out(4 4 5 5 5 5 10 10 5
11 6 12 13 1 14 Z 2.0 14 6 true Zb (2.0, 2.0)
7 8 9 8 5 50
15 4 176 14 4
15 4 1504 16 3 16 4 3
4 4 5 5 5 5 10 10 5
11 6 12 13 1 14 Z 2.0 14 6 true Zb (2.0, 2.0)
7 8 9 8 5 50
15 5 176 14 5
15 4 1504 16 3 16 4 3
4 4 5 5 5 5 10 10 5
11 6 12 13 1 14 Z 2.0 14 6 true Zb (2.0, 2.0)
7 8 9 8 5 50
15 6 176 14 6
15 4 1504 16 3 16 4 3
[1244, 2355, 3466])out", R"jai(
class Coin { int v = 3; string t = "ab"; Coin& self() { return this; } } class Row { Coin coin; array<Coin> cs = [Coin()]; shared_ptr<Coin> h = new Coin(); math::vec2 at = math::vec2(1.0, 2.0); }
int one() { return 1; } int bump(int& x) { x += 1; return x; } int bump2(int& x, int y) { x += y; return x; } int zero(shared_ptr<Coin>& h) { h = null; return 1; } float nx(float& f) { f += 1.0; return f; } int seen(const Coin& c) { return c.v; }
class C { int n = 0; C(Coin& c) { c.v += 1; n = c.v; } } class I { int n = 0; I(int& x) { x += 1; n = x; } I(int& x, int y) { x += y; n = x; } } class T { int m(int& x) { x += 1; return x; } static int s(int& x) { x += 1; return x; } }
class Base : C { Base(Row& r) : C(r.coin) {} } class Super : I { Super(var& r) : super(r.cs[0].v, one()) {} } class Copy : C { int late = 0; Copy(Row r) : C(r.coin) { late = r.coin.v; } }
class Held { I i; C c; Held(Row& r) : i(r.cs[0].v), c(r.coin) {} } class Again { int n; Again(Row& r) : this(r.coin.v, 5) {} Again(int& x, int k) { x += k; n = x; } }
class Fields { int a; int b; int c; int d; int e; shared_ptr<I> f; char g; float x; Fields(Row& r, bool first) : a(bump(r.coin.v)), b(bump2(r.cs[0].v, one())), c(bump(cast<int&>(r.coin.v))), d(bump(first ? r.coin.v : r.cs[0].v)), e(zero(r.h)), f(new I(r.coin.v)), g(r.coin.t[0] = 'Z'), x(nx(r.at.x)) {} }
class Whole { int a; int b; int c; Whole(int& r, bool first, T& t, shared_ptr<Row> h) : a(bump(first ? r : N)), b(bump(cast<int&>(r))), c(t.m(h->coin.v) + T::s(h->coin.v)) {} } int N = 50;
Row y; class Between { int a; int own = bump(y.coin.v); int b; Between(Row y) : a(bump(y.coin.v)), b(bump(y.coin.v)) { b = b * 10 + y.coin.v; } }
Row g; class Named { Row r; int a; int b; int c; Named(Row& r, Row& g) : a(bump(r.coin.v)), b(bump(g.coin.v)), c(seen(r.coin) * 100 + seen(g.coin)) {} } class Under : Named { int d; Under(Row& r, Row& g) : super(r, g), d(bump(r.coin.v)) {} }
void go() {
	Row r; Base b(r); Super s(r); Copy c(r); Held h(r); Again a(r); print(`${b.n} ${s.n} ${c.n} ${c.late} ${h.i.n} ${h.c.n} ${a.n} ${r.coin.v} ${r.cs[0].v}`);
	Fields f(r, true); print(`${f.a} ${f.b} ${f.c} ${f.d} ${f.e} ${f.f->n} ${f.g} ${f.x} ${r.coin.v} ${r.cs[0].v} ${r.h == null} ${r.coin.t} ${r.at}`);
	T t; shared_ptr<Row> held = new Row(); Whole u(r.cs[0].v, true, t, held); print(`${u.a} ${u.b} ${u.c} ${r.cs[0].v} ${held->coin.v} ${N}`);
	Between w(r); print(`${w.a} ${w.own} ${w.b} ${r.coin.v} ${y.coin.v}`);
	Row k; Under n(r, k); print(`${n.a} ${n.b} ${n.c} ${n.d} ${n.r.coin.v} ${r.coin.v} ${k.coin.v} ${g.coin.v}`);
}
for (int i = 0; i < 3; ++i) { go(); }
array<int> out = [0, 0, 0]; parallel_for (int i = 0; i < 3; ++i) { Row q; q.coin.v = i; Base b(q); Held h(q); Row k; Under n(q, k); out[i] = b.n * 1000 + h.c.n * 100 + n.d * 10 + q.coin.v; } print(out);
)jai");
		});

		test("a_handle_given_to_a_class_reference_names_its_object", [this]() {
			const std::string units = R"jai(
class Unit { int hp = 1; int id = 0; Unit(int n) { hp = n; id = n; } ~Unit() { log += "~" + string(id); } int read() { return hp; } }
class Boss : Unit { int rage = 5; Boss(int n) : super(n) {} }
class Crate { shared_ptr<Unit> h; array<shared_ptr<Unit>> hs; shared_ptr<Unit>& place() { return h; } }
class Skin { int of = 0; Skin(shared_ptr<Unit> u) { of = u.hp * 10; } }
shared_ptr<Unit> P = make_shared<Unit>(3);
Crate G;
int look(const Unit& u) { int r = u.hp + u.read(); if (r < 0) { for (int i = 0; i < 3; ++i) { r += u.hp; } } return r; }
void hurt(Unit& u, int by) { u.hp -= by; if (u.hp < -1000) { for (int i = 0; i < 3; ++i) { u.hp += 1; } } }
)jai";
			check_eq(std::string("188,57,13,90;172,54,15,100;142,54,18,100;128,48,20,110;~4~3~6~11~4~3~6~11~4~3~6~11~4~3~6~11~12~11~10~9~8~7~6~5~4"), run(units + R"jai(
int skin(const Skin& s) { return s.of; }
int by_value(Unit u) { P.hp += 100; int r = u.hp; P.hp -= 100; return r; }
int handed(const Unit& u) { return look(u) + by_value(u); }
int down(Unit& u, int n) { if (n == 0) { return u.hp; } u.hp += 1; return down(u, n - 1); }
string spelled() {
	string out = "";
	shared_ptr<Unit> l = make_shared<Unit>(4);
	array<shared_ptr<Unit>> hs = [make_shared<Unit>(5), make_shared<Boss>(6)];
	array<var> vs = [make_shared<Unit>(7)];
	map<string, shared_ptr<Unit>> m = {"a": make_shared<Unit>(8)};
	shared_ptr<Boss> b = make_shared<Boss>(9);
	var v = make_shared<Unit>(10);
	Crate o; o.h = make_shared<Unit>(11); o.hs = [make_shared<Unit>(12)];
	int s = 0;
	for (int k = 0; k < 4; ++k) {
		hurt(l, 1); hurt(P, 1); hurt(hs[0], 1); hurt(hs[1], 1); hurt(hs[k % 2], 1); hurt(vs[0], 1); hurt(m["a"], 1); hurt(b, 1); hurt(v, 1); hurt(o.h, 1); hurt(o.hs[0], 1); hurt(o.place(), 1); hurt(G.h, 1);
		s = look(l) + look(P) + look(hs[0]) + look(hs[1]) + look(hs[k % 2]) + look(vs[0]) + look(m["a"]) + look(b) + look(v) + look(o.h) + look(o.hs[0]) + look(o.place()) + look(G.h);
		out += string(s) + "," + string(handed(l) + handed(P) + handed(hs[1]) + handed(o.h)) + "," + string(down(l, 3) + down(hs[1], 2)) + "," + string(skin(l) + skin(hs[0])) + ";";
	}
	return out;
}
G.h = make_shared<Unit>(20);
string got = spelled(); log = got + log;)jai"), "every name a handle has");
			check_eq(std::string("R|R|40|40|R|R;R|R|41|41|R|R;R|R|42|42|R|R;"), run(units + R"jai(
string gone(const Unit& u, int how, array<shared_ptr<Unit>>& hs, Crate& o) {
	if (how == 0) { P = make_shared<Unit>(31); } else if (how == 1) { hs.clear(); } else if (how == 2) { o.h.reset(); } else if (how == 3) { hs[0] = make_shared<Unit>(32); } else if (how == 4) { hs.insert(0, make_shared<Unit>(33)); } else if (how == 5) { hs.push(make_shared<Unit>(34)); hs.push(make_shared<Unit>(34)); }
	log += "in";
	try { return string(u.hp); } catch (e) { return string(e) == "Reference to a destroyed object" ? "R" : string(e); }
}
string out = "";
void away(int k) {
	array<shared_ptr<Unit>> hs = [make_shared<Unit>(40 + k)]; Crate o; o.h = make_shared<Unit>(50 + k); P = make_shared<Unit>(60 + k); log = "";
	out += gone(P, 0, hs, o) + "|" + gone(o.h, 2, hs, o) + "|" + gone(hs[0], 4, hs, o) + "|" + gone(hs[1], 5, hs, o) + "|" + gone(hs[0], 3, hs, o) + "|" + gone(hs[1], 1, hs, o) + ";";
	if (log != "~" + string(60 + k) + "in~" + string(50 + k) + "ininin~33in~34~34~" + string(40 + k) + "~32in") { out += log; }
}
for (int k = 0; k < 3; ++k) { away(k); } log = out;)jai"), "the object goes while the parameter names it");
			check_eq(std::string("in~2~1:102;in~2~1:102;in~2~1:102;"), run(units + R"jai(
shared_ptr<Unit> made(int n) { return make_shared<Unit>(n); }
int two(const Unit& a, const Unit& b) { log += "in"; return a.hp * 100 + b.hp; }
for (int k = 0; k < 3; ++k) { int r = two(make_shared<Unit>(1), made(2)); log += ":" + string(r) + ";"; })jai"), "an object the arguments alone keep");
			check_eq(std::string("75,76,1,77:D:D;76,77,1,78:D:D;77,78,1,79:D:D;"), run(units + R"jai(
function<int()> kept;
void keep(Unit& u) { kept = [&u]() { return u.hp; }; }
Unit& same(Unit& u) { Unit& r = u; r.hp += 1; return r; }
string told(string e) { return e == "Reference to a destroyed object" ? ":D" : e; }
shared_ptr<Unit> K; string out = "";
for (int k = 0; k < 3; ++k) {
	K = make_shared<Unit>(70 + k); keep(K); K.hp += 5; string s = string(kept()) + "," + string(same(K).hp) + "," + string(K.use_count());
	Unit& back = same(K); s += "," + string(back.hp);
	K.reset(); try { s += string(kept()); } catch (e) { s += told(string(e)); } try { s += string(back.hp); } catch (e) { s += told(string(e)); }
	out += s + ";";
}
log = out;)jai"), "captured, declared again, returned");
			check_eq(std::string("Reference target is null|Reference target is null|90truehp 9052;Reference target is null|Reference target is null|91truehp 9152;Reference target is null|Reference target is null|92truehp 9252;"
			                     "Cannot pass Unit to parameter 'b' of 'raging' (declared Boss&)|92"), run(units + R"jai(
shared_ptr<Unit> none; array<shared_ptr<Unit>> gaps = [null];
void assign(Unit& u, const Unit& from) { u = from; }
void throws(const Unit& u) { if (u.hp > 0) { throw "hp " + string(u.hp); } }
int raging(const Boss& b) { return b.rage; }
string out = "";
for (int k = 0; k < 3; ++k) {
	try { look(none); } catch (e) { out += string(e) + "|"; }
	try { look(gaps[0]); } catch (e) { out += string(e) + "|"; }
	shared_ptr<Unit> a = make_shared<Unit>(80); shared_ptr<Unit> b = make_shared<Unit>(90 + k); assign(a, b); out += string(a.hp) + string(a != b);
	try { throws(a); } catch (string e) { out += e; }
	shared_ptr<Boss> boss = make_shared<Boss>(1); out += string(raging(boss)) + string(look(boss)) + ";";
}
var as_var = make_shared<Unit>(1);
try { raging(as_var); } catch (e) { out += string(e) + "|"; }
array<Unit> flat = [Unit(1), Unit(2)];
int mixed = 0; for (int k = 0; k < 6; ++k) { Unit u(k); mixed += look(flat[k % 2]) + look(u); if (k % 2 == 0) { mixed += look(P); } P = make_shared<Unit>(k); mixed += look(P); }
log = out + string(mixed);)jai"), "null, assigned through, thrown over, another class, one site of a value and a handle");
			check_eq(std::string("3:406:606:4;2:604:606:4;3:606:808:6;3:806:808:6;4:808:1010:8;4:1008:1010:8;"), run(units + R"jai(
coroutine int told(shared_ptr<Unit> h) { for (int k = 0; k < 8; ++k) { yield look(h) * 100 + look(P); hurt(h, -1); } }
shared_ptr<Unit> h = make_shared<Unit>(2); var A = told(h); var B = told(P); string out = "";
string drive(Unit& u, int deep) { if (deep > 0) { return drive(u, deep - 1); } string s = string(u.hp) + ":" + string(A.next()) + ":" + string(B.next()); hurt(u, 1); return s + ":" + string(look(u)) + ";"; }
for (int k = 0; k < 3; ++k) { out += drive(P, k) + drive(h, k); }
log = out;)jai"), "named while coroutines run on their own stacks");
		});
		// An element binds by the row that judged the last one, whatever its array keeps: one parameter given elements, locals and temporaries in turn, of the
		// very type, of a subclass, null, an array<var>'s, moved or removed by a later argument
		test("elements_of_every_kind", [this]() {
			check_eq(std::string("2 1 4 10 11 1 1a1 20 31,3 2 -1 11 22 two 2bctwo 20 31,|7 2 4 13 21 1 6a!1 23 36,8 3 77 14 32 w 7bc!w 23 36,|12 3 4 16 31 1 11a!!1 26 41,13 4 77 17 42 w 12bc!!w 26 41,|7,Cannot pass string to "
			                     "parameter 'x' of 'wn' (declared int&),12,Cannot pass string to parameter 'x' of 'wn' (declared int&),101 101 101 101 101;Reference to a removed array element Reference to a removed array element "
			                     "Reference to a removed array element Reference to a removed array element Reference to a removed array element;301 301 301 301 301;398 398 398 398 398;101 101 101 101 101;Reference to a removed array "
			                     "element Reference to a removed array element Reference to a removed array element Reference to a removed array element Reference to a removed array element;44 1,76 2,108 3,11 [16, 17, 18, 19]"), run(R"jai(
class Unit { int hp = 0; Unit(int h) { hp = h; } }
class Boss : Unit { int rage = 1; Boss(int h) : super(h) {} }
class Pack { array<Unit> us; array<int> ns; array<string> ss; array<shared_ptr<Unit>> hs; }
int rn(const int& x) { return x + 1; }
void wn(int& x) { x += 5; }
int rs(const string& s) { return s.size(); }
void ws(string& s) { s += "!"; }
int rh(const shared_ptr<Unit>& h) { return h ? h.hp : -1; }
void wh(shared_ptr<Unit>& h) { h = make_shared<Unit>(77); }
int ro(const Unit& u) { return u.hp; }
void wo(Unit& u) { u.hp += 3; }
int rr(const array<int>& row) { return row.size() * 10 + row[0]; }
void wr(array<int>& row) { row.push(9); }
string rv(const var& v) { return `${v}`; }
void wv(var& v) { v = "w"; }
string ra(const auto& v) { return `${v}`; }
void kinds() {
	array<int> ns = [1, 2]; array<string> ss = ["a", "bc"]; array<var> vs = [1, "two"]; array<array<int>> rows = [[1], [2, 3]];
	array<shared_ptr<Unit>> hs = [make_shared<Unit>(4), null]; array<Unit> us = [Unit(10), Boss(11)]; Unit lone(20); int n = 30;
	for (int round = 0; round < 3; ++round) {
		for (int i = 0; i < 2; ++i) {
			log += `${rn(ns[i])} ${rs(ss[i])} ${rh(hs[i])} ${ro(us[i])} ${rr(rows[i])} ${rv(vs[i])} ${ra(ns[i])}${ra(ss[i])}${ra(vs[i])} ${ro(lone)} ${rn(n)},`;
			wn(ns[i]); ws(ss[i]); wo(us[i]); wr(rows[i]);
		}
		wh(hs[1]); wv(vs[1]); wo(lone); wn(n); log += "|";
	}
}
void loose() {
	array<var> vs = [1, "three"];
	for (int i = 0; i < 4; ++i) { try { wn(vs[i % 2]); log += `${rn(vs[i % 2])},`; } catch (e) { log += `${e},`; } }
}
int two_u(const Unit& u, int n) { return u.hp * 100 + n; }
int two_n(const int& x, int n) { return x * 100 + n; }
int two_s(const string& x, int n) { return x.size() * 100 + n; }
int two_h(const shared_ptr<Unit>& x, int n) { return x.hp * 100 + n; }
Pack fill() { Pack p; for (int i = 1; i < 5; ++i) { p.us.push(Unit(i)); p.ns.push(i); p.ss.push("abcdefgh".substr(0, i)); p.hs.push(make_shared<Unit>(i)); } return p; }
int move(Pack& p, int by) {
	if (by > 0) { p.us.insert(0, Unit(9)); p.ns.insert(0, 9); p.ss.insert(0, "123456789"); p.hs.insert(0, make_shared<Unit>(9)); }
	while (p.us.size() > 4 + by) { p.us.remove(0); p.ns.remove(0); p.ss.remove(0); p.hs.remove(0); }
	return by;
}
void later() {
	for (int i = 0; i < 6; ++i) {
		int at = i % 4; int by = i % 2 == 0 ? 1 : -2; Pack p = fill();
		try { log += `${two_u(p.us[at], move(p, by))} `; } catch (e) { log += `${e} `; } p = fill();
		try { log += `${two_n(p.ns[at], move(p, by))} `; } catch (e) { log += `${e} `; } p = fill();
		try { log += `${two_s(p.ss[at], move(p, by))} `; } catch (e) { log += `${e} `; } p = fill();
		try { log += `${two_h(p.hs[at], move(p, by))} `; } catch (e) { log += `${e} `; } p = fill();
		try { log += `${two_u(p.hs[at], move(p, by))};`; } catch (e) { log += `${e};`; }
	}
}
int over(array<Unit>& us, array<int>& ns, array<shared_ptr<Unit>>& hs) { int s = 0; for (int i = 0; i < us.size(); ++i) { s += ro(us[i]) + rn(ns[i]) + rh(hs[i]) + ro(hs[i]); wo(us[i]); wn(ns[i]); } return s; }
array<Unit> made(int n) { return [Unit(n), Unit(n + 1)]; }
void through() { Pack p = fill(); for (int r = 0; r < 3; ++r) { log += `${over(p.us, p.ns, p.hs)} ${ro(made(r)[1])},`; } log += `${p.us[1].hp} ${p.ns}`; }
kinds(); loose(); later(); through();)jai"));
		});
		// A field behind members of a program's variable, a T& parameter, a local or `this`: named without a hold on its object, which may end during the call,
		// and kept by a closure as long as the variable it was reached from
		test("fields_reached_through_members", [this]() {
			check_eq(std::string("10 10 20 20 4 4 10 10 74 74 44 44 44 3010 10,16 13 24 24 9 5 13 13 105 99 59 54 48 3014 10,22 16 28 28 14 6 16 16 136 124 74 64 52 3018 10,28 19 32 32 19 7 19 19 167 149 89 74 56 3022 10,Reference to "
			                     "a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a "
			                     "destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a "
			                     "destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a "
			                     "destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Reference to a destroyed object,Cannot access 'arm' on "
			                     "null ('guest' is null),Cannot access 'arm' on null ('guest' is null),10,10,100 10 10 Reference to a destroyed object 10 Reference to a destroyed object 101 10 10 Reference to a destroyed object 10 "
			                     "Reference to a destroyed object 13 "), run(R"jai(
class Part { int hp = 1; string name = "p"; Part(int h) { hp = h; } }
class Body { Part arm = Part(10); shared_ptr<Part> hold = make_shared<Part>(20); int n = 3; string s = "body"; }
class World { Body lead = Body(); shared_ptr<Body> guest = make_shared<Body>(); int n = 7;
	int look() { return ro(lead.arm) + rh(guest.hold) + rn(guest.n) + ro(this.lead.arm) + ro(guest.hold) + ro(w.lead.arm); }
	void touch() { wo(lead.arm); wn(guest.n); wo(guest.hold); wh(this.guest.hold); }
	int named(int i) { Body lead; lead.arm.hp = 1000; auto by = [lead, i]() { return ro(lead.arm) + i; }; auto at = [&]() { return ro(lead.arm) + ro(this.lead.arm); }; return by() + at() + ro(lead.arm); }
}
World w; shared_ptr<World> h = make_shared<World>();
int rn(const int& x) { return x + 1; }
void wn(int& x) { x += 5; }
int rs(const string& s) { return s.size(); }
void ws(string& s) { s += "!"; }
int rh(const shared_ptr<Part>& p) { return p ? p.hp : -1; }
void wh(shared_ptr<Part>& p) { p = make_shared<Part>(p ? p.hp + 1 : 5); }
int ro(const Part& p) { return p.hp; }
void wo(Part& p) { p.hp += 3; }
int of(World& x) { return ro(x.lead.arm) + ro(x.guest.arm) + rn(x.lead.n) + rh(x.guest.hold); }
int deeper(const Part& p, int d) { return d == 0 ? p.hp : deeper(p, d - 1); }
void read() {
	World o; shared_ptr<World> q = h;
	for (int i = 0; i < 4; ++i) {
		log += `${ro(w.lead.arm)} ${ro(h.guest.arm)} ${ro(w.guest.hold)} ${rh(h.guest.hold)} ${rn(w.lead.n)} ${rs(h.guest.s)} ${ro(o.lead.arm)} ${ro(q.guest.arm)} ${w.look()} ${h.look()} ${of(w)} ${of(h)} ${of(o)} ${o.named(i)} ${deeper(w.guest.arm, 3)},`;
		wo(w.lead.arm); wo(h.guest.arm); wn(w.lead.n); ws(h.guest.s); wo(o.lead.arm); w.touch(); h.touch(); wh(o.guest.hold);
	}
}
int use(Part& p, int how) {
	h.guest = null;
	if (how == 0) { return p.hp; }
	if (how == 1) { p.hp += 4; return 1; }
	if (how == 2) { p = Part(9); return 2; }
	if (how == 3) { auto l = [&p]() { return p.hp; }; return l(); }
	if (how == 4) { return deeper(p, 1); }
	Part& q = p; return q.hp;
}
int use_n(int& n, int how) { h.guest = null; if (how == 0) { return n; } if (how == 1) { n = 4; return 1; } n++; return 2; }
int use_s(string& s, int how) { h.guest = null; if (how == 0) { return s.size(); } if (how == 1) { s = "x"; return 1; } s += "x"; return 2; }
int kept_by(const Part& p) { w.lead = Body(); w = World(); return p.hp; }
void gone() {
	for (int k = 0; k < 24; ++k) {
		h.guest = make_shared<Body>(); int how = k % 12;
		try { log += `${how < 6 ? use(h.guest.arm, how) : how < 9 ? use_n(h.guest.n, how - 6) : use_s(h.guest.s, how - 9)},`; } catch (e) { log += `${e},`; }
	}
	h.guest = null; for (int k = 0; k < 2; ++k) { try { log += `${ro(h.guest.arm)},`; } catch (e) { log += `${e},`; } }
	for (int k = 0; k < 2; ++k) { w.lead.arm.hp = 50; log += `${kept_by(w.lead.arm)},`; }
}
function<int()> kept;
void keep(const Part& p) { kept = [&p]() { return p.hp; }; }
void mid(Body& b) { keep(b.arm); }
void told() { try { log += `${kept()} `; } catch (e) { log += `${e} `; } }
void outlive() {
	for (int i = 0; i < 2; ++i) {
		{ Body b; b.arm.hp = 100 + i; mid(b); } told();
		{ Body b; auto l = [&b]() { return b.n; }; keep(b.arm); l(); } told();
		{ World x; keep(x.lead.arm); told(); } told();
		{ World x; keep(x.guest.arm); told(); } told();
	}
	mid(w.lead); wo(w.lead.arm); told();
}
read(); gone(); outlive();)jai"));
		});
		// a variable that holds a function binds to a T& wherever it is named; a function's name is no variable
		test("a_function_variable_given_to_a_reference", [this]() {
			check_program(R"out(1101
2222
3343
4464
5585
6
7
107
207
1208
2209
3210
32174217
42245224
52316231
62387238
8238
9238
!Cannot call 'f': it is null, not a function
!Cannot call 'f': it is null, not a function
9239
9240
9241)out", R"jai(int hits = 0;
function<void()> go = []() { hits += 1; };
auto open = [](int k) { return k + 1; };
var any = [](int k) { return k * 2; };
int run(const function<void()>& f) { f(); return hits; }
int run_i(const function<int(int)>& f, int k) { return f(k); }
int any_i(const auto& f, int k) { return f(k); }
void set_it(function<void()>& f) { f = []() { hits += 100; }; }
void set_during(const function<void()>& f) { f(); go = []() { hits += 1000; }; f(); }
class H { static function<void()> cb; function<void()> own; int go_cb() { return run(cb); } int go_own() { return run(own); } }
H::cb = []() { hits += 7; };
int step() { return run(go); }
for (int i = 0; i < 5; ++i) { print(run(go), run_i(open, i), run_i(any, i), any_i(open, i)); }
for (int i = 0; i < 4; ++i) { if (i == 2) { set_it(go); } print(step()); }
for (int i = 0; i < 3; ++i) { go = []() { hits += 1; }; set_during(go); print(hits); }
H h; h.own = go; for (int i = 0; i < 4; ++i) { print(h.go_cb(), h.go_own()); }
for (int i = 0; i < 4; ++i) { if (i == 2) { go = nullptr; } try { print(run(go)); } catch (e) { print("!", e); } }
go = []() { hits += 1; }; for (int i = 0; i < 3; ++i) { print(run(go)); })jai");
			check_program(R"out(10
'named' is a function: it cannot bind to a reference; pass a function variable (function g = named;)
20
'named' is a function: it cannot bind to a reference; pass a function variable (function g = named;)
30
'named' is a function: it cannot bind to a reference; pass a function variable (function g = named;))out", R"jai(int hits = 0;
void named() { hits += 1; }
function<void()> go = []() { hits += 10; };
int run(const function<void()>& f) { f(); return hits; }
for (int i = 0; i < 3; ++i) { print(run(go)); try { print(run(named)); } catch (e) { print(e); } })jai");
			auto eng = make_engine();   // a reload makes the variable a function: the site that kept the variable's cell refuses it from then on
			jai::stdlib::register_all(eng);
			eng->execute("int hits = 0; function<void()> go = []() { hits += 10; }; int run(const function<void()>& f) { f(); return hits; } "
			             "int step() { int r = 0; for (int i = 0; i < 4; ++i) { r = run(go); } return r; }");
			check_eq((int64_t)40, eng->execute("step()").as_int());
			eng->execute("void go() { hits += 1000; }");
			std::string refused;
			try { eng->execute("step()"); } catch (const std::exception& e) { refused = e.what(); }
			check(refused.find("'go' is a function: it cannot bind to a reference") != std::string::npos, "refused: " + refused);
		});
		// a function field called on an element, a map's entry, a getter's T& or a handle in either: the function outlives whatever the call
		// does to the container it was found in, and the receiver's object dies where the container lets go of it
		test("a_function_field_called_on_any_receiver", [this]() {
			check_program(R"out(built
warma0 a10 a20 a0 0 0 a1 a11 a21 a1 2 1 a2 a12 a22 a2 4 4 a0 a10 a20 a0 3 0 a1 a11 a21 a1 5 4 a2 a12 a22 a2 7 10 
self0~2 ~1 ~0 | ~50 in100 ~100 size 0 | ~50 in100 ~100 size 0 
self1| ~51 in101 ~101 size 0 | ~51 in101 ~101 size 0 
self2| in102 size 41 ~52 ~102 | in102 size 41 
self3~52 ~102 | in103 ~103 size 1 ~53 | in103 ~103 size 1 
self4~53 | ~54 in104 ~104 size 1 | ~54 in104 ~104 size 1 
self5| in105 size 2 ~55 ~105 | in105 size 2 
cleared~55 ~105 
hself0~12 ~11 ~10 | in200 ~200 | in200 ~200 
hself1| in201 ~201 | in201 ~201 
hself2| in202 ~202 | in202 
!Cannot call 'action': it is null, not a function
!Array index 5 out of bounds for array of size 1
!Cannot call 'action' on null
!Cannot call 'action': it is null, not a function
!Array index 5 out of bounds for array of size 1
!Cannot call 'action' on null
!Cannot call 'action': it is null, not a function
!Array index 5 out of bounds for array of size 1
!Cannot call 'action' on null
!inside
!inside
!inside
mix~202 a70 method sub a70 method sub a70 method sub 
late81 81 92 94 
gone~81 ~80 ~90 ~91 ~92 ~93 ~95 95 ~95 96 ~95 97 
end~22 ~21 ~20 ~70 )out", R"jai(int dead = 0; string log = "";
class Tok { int id; Tok(int n) { id = n; } ~Tok() { log += `~${id} `; } }
class Ev { int t = 0; function<void()> action; function<int(int)> calc; var any; }
array<Ev> q; array<shared_ptr<Ev>> hq; map<string, Ev> m;
Ev make(int id) { auto tok = make_shared<Tok>(id); Ev e; e.t = id; e.action = [tok]() { log += `a${tok.id} `; }; e.calc = [tok](int x) { return x + tok.id; }; e.any = [tok](int x) { return x * tok.id; }; return e; }
Ev& at(int i) { return q[i]; }
void call_el(int i) { q[i].action(); }
void call_h(int i) { hq[i].action(); }
void call_m(string k) { m[k].action(); }
void call_at(int i) { at(i).action(); }
int calc_el(int i, int x) { return q[i].calc(x); }
int any_el(int i, int x) { return q[i].any(x); }
void show(string n) { print(n, log); log = ""; }
for (int i = 0; i < 3; ++i) { q.push(make(i)); hq.push(make_shared<Ev>(make(10 + i))); m[`${i}`] = make(20 + i); }
show("built");
for (int i = 0; i < 6; ++i) { call_el(i % 3); call_h(i % 3); call_m(`${i % 3}`); call_at(i % 3); log += `${calc_el(i % 3, i)} ${any_el(i % 3, i)} `; }
show("warm");
// the callback clears, shrinks, grows, replaces what it is called from
void self(int how) {
	auto tok = make_shared<Tok>(100 + how);
	Ev e = make(50 + how);
	e.action = [tok, how]() {
		if (how == 0) { q.clear(); } else if (how == 1) { q.remove(0); } else if (how == 2) { for (int i = 0; i < 40; ++i) { q.push(Ev()); } } else if (how == 3) { q[0].action = []() { log += "new "; }; } else if (how == 4) { q[0] = Ev(); } else { q.insert(0, Ev()); }
		log += `in${tok.id} `;
	};
	tok = nullptr; q.clear(); q.push(e); e = Ev(); log += "| ";
	call_el(0); log += `size ${q.size()} `;
}
for (int how = 0; how < 6; ++how) { for (int r = 0; r < 2; ++r) { self(how); } show(`self${how}`); }
q.clear(); show("cleared");
void hself(int how) {
	auto tok = make_shared<Tok>(200 + how); auto e = make_shared<Ev>();
	e.action = [tok, how]() { if (how == 0) { hq.clear(); } else if (how == 1) { hq[0] = nullptr; } else { hq.insert(0, make_shared<Ev>()); } log += `in${tok.id} `; };
	tok = nullptr; hq.clear(); hq.push(e); e = nullptr; log += "| "; call_h(0);
}
for (int how = 0; how < 3; ++how) { hself(how); hself(how); show(`hself${how}`); }
// no function there, the element gone, a null handle, a raise inside
q.clear(); q.push(Ev()); hq.clear(); hq.push(nullptr);
for (int i = 0; i < 3; ++i) { try { call_el(0); } catch (e) { print("!", e); } try { call_el(5); } catch (e) { print("!", e); } try { call_h(0); } catch (e) { print("!", e); } }
q[0].action = []() { throw "inside"; }; for (int i = 0; i < 3; ++i) { try { call_el(0); } catch (e) { print("!", e); } }
// another class at the same site, and a method by the field's name
class Sub : Ev { int more = 1; } class Meth { void action() { log += "method "; } }
array<var> mix; mix.push(make(70)); mix.push(Meth()); mix.push(Sub()); mix[2].action = []() { log += "sub "; };
void call_mix(int i) { mix[i].action(); } for (int i = 0; i < 9; ++i) { call_mix(i % 3); } show("mix");
// an argument that changes the array before the call
q.clear(); q.push(make(80)); q.push(make(81));
int shift(int x) { q.insert(0, make(90 + x)); return x; }
int late(int x) { return q[1].calc(shift(x)); } for (int i = 0; i < 4; ++i) { log += `${late(i)} `; } show("late");
int gone(int x) { q.clear(); return x; } int late_gone(int x) { return q[0].calc(gone(x)); }
for (int i = 0; i < 3; ++i) { q.clear(); q.push(make(95)); try { log += `${late_gone(i)} `; } catch (e) { log += `! ${e} `; } } show("gone");
q.clear(); hq.clear(); m.clear(); mix.clear(); show("end");)jai");
		});
		// a function<int(int)> slot judges a function it is first given, wherever that comes from; one that holds the slot's own type was judged by a slot of it
		test("a_signature_is_judged_wherever_a_function_is_stored", [this]() {
			check_program(R"out(declare: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
const parameter: lambda expects 2 arguments, got 1
return: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
return good took it
field: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
field two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
aggregate: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
static: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
literal: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
insert: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
map: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
resize: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
fill: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
null then: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through a reference: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through var: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
captured: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
ternary: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
swap: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
reference parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
auto keeps: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
json: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
good all over took it
declare: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
const parameter: lambda expects 2 arguments, got 1
return: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
return good took it
field: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
field two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
aggregate: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
static: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
literal: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
insert: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
map: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
resize: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
fill: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
null then: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through a reference: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through var: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
captured: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
ternary: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
swap: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
reference parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
auto keeps: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
json: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
good all over took it
declare: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
declare from two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign open: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
assign two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
parameter two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
const parameter: lambda expects 2 arguments, got 1
return: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
return good took it
field: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
field two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
aggregate: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
static: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
element two: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
literal: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
insert: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
map: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
resize: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
fill: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
null then: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through a reference: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
through var: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
captured: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
ternary: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
swap: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
reference parameter: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
auto keeps: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
json: Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
good all over took it)out", R"jai(// every way a function value reaches a function<int(int)> slot: a fitting one passes, an unfitting one raises there
class Box { function<int(int)> f; function<int(int)> g = [](int x) { return x; }; static function<int(int)> s; }
var bad = [](string a, string b) { return 1; }; var good = [](int k) { return k + 1; }; auto wide = [](var k) { return 2; };
function<int(int)> one = good; function open = bad; function<int(string, string)> two = bad; var vt = two; array<var> held = [two, one]; var vone = one;
void t(string name, function<void()> f) { try { f(); print(name, " took it"); } catch (e) { print(name, ": ", e); } }
int take(function<int(int)> f) { return f(1); } int take_c(const function<int(int)>& f) { return f(1); } function<int(int)> give(int how) { if (how == 0) { return good; } return bad; }
for (int r = 0; r < 3; ++r) {
	t("declare", []() { function<int(int)> h = bad; h(1); }); t("declare from open", []() { function<int(int)> h = open; h(1); }); t("declare from two", []() { function<int(int)> h = held[0]; h(1); });
	t("assign", []() { function<int(int)> h = good; h = bad; h(1); }); t("assign open", []() { function<int(int)> h = good; h = open; h(1); }); t("assign two", []() { function<int(int)> h = good; h = vt; h(1); });
	t("parameter", []() { take(bad); }); t("parameter two", []() { take(vt); }); t("const parameter", []() { take_c(vt); }); t("return", []() { give(1); }); t("return good", []() { give(0)(1); });
	t("field", []() { Box b; b.f = bad; }); t("field two", []() { Box b; b.f = vt; }); t("aggregate", []() { Box b = Box{vt, one}; }); t("static", []() { Box::s = vt; });
	t("element", []() { array<function<int(int)>> a; a.push(bad); }); t("element two", []() { array<function<int(int)>> a = [one]; a[0] = vt; }); t("literal", []() { array<function<int(int)>> a = [one, vt]; }); t("insert", []() { array<function<int(int)>> a; a.insert(0, vt); });
	t("map", []() { map<string, function<int(int)>> m; m["a"] = vt; }); t("resize", []() { array<function<int(int)>> a; a.resize(2, vt); }); t("fill", []() { array<function<int(int)>> a = [one]; a.fill(vt); });
	t("null then", []() { function<int(int)> h; h = null; h = vt; }); t("through a reference", []() { function<int(int)> h = one; auto& r = h; r = vt; }); t("through var", []() { function<int(int)> h = one; var v = h; v = vt; h = v; });
	t("captured", []() { function<int(int)> h = one; auto w = [&h]() { h = vt; }; w(); }); t("ternary", []() { function<int(int)> h = one ? one : one; var c = true; h = c ? vt : vt; }); t("swap", []() { array<var> a = [one, vt]; function<int(int)> h = a[1]; });
	t("reference parameter", []() { function<int(int)> h = one; auto put = [](function<int(int)>& f) { f = vt; }; put(h); }); t("auto keeps", []() { auto h = one; h = vt; }); t("json", []() { array<var> vs = [vt]; for (function<int(int)> h : vs) { h(1); } });
	t("good all over", []() { function<int(int)> a = one; function<int(int)> b = a; b = one; Box x; x.f = b; array<function<int(int)>> q = [b, x.f]; q[0] = a; a = q[1]; a(1); function<int(int)> w = wide; w = a; });
})jai");
			check_program(R"out(0 1
0 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
1 1
1 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
2 1
2 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
3 1
3 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
4 1
4 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
5 1
5 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
6 1
6 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
7 1
7 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
8 1
8 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
9 1
9 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
10 1
10 ! lambda expects 2 arguments, got 1
swapped ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
0 1
0 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
1 1
1 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
2 1
2 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
3 1
3 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
4 1
4 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
5 1
5 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
6 1
6 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
7 1
7 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
8 1
8 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
9 1
9 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
10 1
10 ! lambda expects 2 arguments, got 1
swapped ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
0 1
0 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
1 1
1 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
2 1
2 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
3 1
3 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
4 1
4 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
5 1
5 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
6 1
6 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
7 1
7 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
8 1
8 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
9 1
9 ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1
10 1
10 ! lambda expects 2 arguments, got 1
swapped ! Cannot use a lambda as function<int(int)>: it takes 2 arguments, the signature passes 1)out", R"jai(// an unfitting function seen through a const reference of the declared type, then stored
class Box { function<int(int)> f; }
var bad = [](string a, string b) { return 1; }; function<int(int)> fit = [](int k) { return k; };
int from(const function<int(int)>& f, int how) {
	if (how == 0) { function<int(int)> h = f; return h(1); }
	if (how == 1) { auto h = f; function<int(int)> k = h; return k(1); }
	if (how == 2) { Box b; b.f = f; return b.f(1); }
	if (how == 3) { array<function<int(int)>> a; a.push(f); return a[0](1); }
	if (how == 4) { auto w = [f]() { function<int(int)> k = f; return k(1); }; return w(); }
	if (how == 5) { var v = f; function<int(int)> k = v; return k(1); }
	if (how == 6) { array<var> a = [f]; function<int(int)> k = a[0]; return k(1); }
	if (how == 7) { auto w = [](function<int(int)> g) { return g(1); }; return w(f); }
	if (how == 8) { auto w = [&f]() { return f; }; function<int(int)> k = w(); return k(1); }
	if (how == 9) { Box b = Box{f}; return b.f(1); }
	return f(1);
}
int swapped(int how) { var v = fit; const function<int(int)>& r = v; v = bad; function<int(int)> k = r; return k(1); }
for (int r = 0; r < 3; ++r) { for (int how = 0; how < 11; ++how) { for (int b = 0; b < 2; ++b) { try { if (b == 0) { print(how, " ", from(fit, how)); } else { print(how, " ", from(bad, how)); } } catch (e) { print(how, " ! ", e); } } } try { print(swapped(0)); } catch (e) { print("swapped ! ", e); } })jai");
		});
		// a function's first call binds its T& parameter to the caller's local in place, as its later calls do (the plain frame's push compiles
		// the body there): the local is never boxed, so the caller's loop keeps its block, with no miss at the call's landing
		test("a_first_call_binds_a_local_in_place", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			check_eq(std::string("4759039"), eng->execute(R"jai(
int peek(int& acc, int k) {
	if (k < 0) { return peek(acc, k + 1); }
	int t = k * 3 + acc % 5;
	for (int q = 0; q < 3; ++q) { t = t + q * k; }
	return t;
}
int run(int n) {
	int acc = 0; int s = 0;
	for (int i = 0; i < n; ++i) { s += peek(acc, i); acc += i % 3; }
	return s * 1000 + acc;
}
to_string(run(40));)jai").to_string());
		});
	}
};

}

using reference_place_tests = jai::foundry::tests::reference_place_tests;
FOUNDRY_REGISTER(reference_place_tests)
