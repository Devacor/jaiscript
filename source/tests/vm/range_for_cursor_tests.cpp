// A by-reference range-for over an array in a frame slot steps by its cursor row (vm_backend::iter_cursor_step: ITER_NEXT and its
// JUMP_IF_FALSE whole, from the dispatcher and from the lane), and a method called on an element reference over an array of handles
// takes its receiver where the array keeps it, retained (enter_slot_call). Every case holds the interpreter, the vm, the vm without proofs,
// the vm-reference backend and the miss lever to one stated text, in a function body and at program scope; the vm's counters pin the shapes.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class range_for_cursor_tests : public suite {
public:
	range_for_cursor_tests() : suite("Range For Cursor") {}

	enum class which { interp, vm, vm_no_proofs, vm_reference };

	static std::shared_ptr<engine> make(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0, cell_counters* counted = nullptr) {
		auto e = make(w);
		if (counted) { detail::engine_access::register_vm(*e, false); }   // the rows it counts are the general form's
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string result;
		try { result = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		if (counted) { check_eq(run(w, script, miss_every), result, "the counted run"); }
		if (counted) { *counted = detail::engine_access::cells_counters(*e); }
		return result;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_no_proofs, script), label + ": vm without proofs");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("the_body_grows_shrinks_clears_and_stores_through_the_cursor", [this]() {
			// push (the buffer moves), two pops past the cursor, a handle stored through the reference, an int array resized and
			// cleared under it, and the current element removed (its reference then raises), in a function and at program scope
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } }
function walk() -> string {
	string out = "";
	array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2), make_shared<C>(3)];
	for (auto& c : hs) { out += to_string(c.v); if (c.v < 3) { hs.push(make_shared<C>(c.v + 10)); } }
	out += "|";
	for (auto& c : hs) { out += to_string(c.v); if (c.v == 2) { hs.pop(); hs.pop(); } }
	out += "|";
	for (auto& c : hs) { out += to_string(c.v); if (c.v == 1) { c = make_shared<C>(7); out += to_string(hs[0].v); } }
	out += "|";
	array<int> xs = [1, 2, 3, 4];
	for (auto& x : xs) { x = x * 10; if (x == 20) { xs.resize(3); } }
	for (int x : xs) { out += to_string(x) + ","; }
	out += "|";
	for (auto& x : xs) { out += to_string(x); xs.clear(); }
	out += to_string(xs.size()) + "|";
	array<int> ys = [1, 2, 3, 4, 5];
	try {
		for (auto& y : ys) { if (y == 2) { ys.remove(1); out += "r"; out += to_string(y); } else { out += to_string(y); } }
	} catch (e) { out += " caught " + e; }
	return out;
}
string top = "";
array<shared_ptr<C>> ths = [make_shared<C>(1), make_shared<C>(2)];
for (auto& c : ths) { top += to_string(c.v); if (c.v == 1) { ths.push(make_shared<C>(5)); } c = make_shared<C>(c.v * 100); }
for (auto& c : ths) { top += "," + to_string(c.v); }
walk() + " top " + top;)JAI", "1231112|123|1723|10,20,30,|100|1r caught Reference to a removed array element top 125,100,200,500", "mutations");
		});

		test("destructors_run_where_the_general_step_runs_them", [this]() {
			// a method that clears the array its receiver lives in finishes on the receiver, which dies at the call's end; an element
			// replaced from a callee or through the cursor dies at the store; a temporary array's elements die at the loop's end
			all(R"JAI(array<string> log = [];
class T {
	int v = 0;
	T(int a) { v = a; }
	~T() { log.push("die" + to_string(v)); }
	void drop_all() { held.clear(); log.push("after clear " + to_string(v)); }
	void replace() { held[0] = make_shared<T>(v * 10); log.push("replaced " + to_string(v)); }
}
array<shared_ptr<T>> held = [];
function make(int n) -> array<shared_ptr<T>> {
	array<shared_ptr<T>> out = [];
	for (int i = 1; i <= n; ++i) { out.push(make_shared<T>(i)); }
	return out;
}
function walk() -> string {
	held = make(3);
	for (auto& t : held) { t.drop_all(); log.push("back"); }
	held = make(2);
	for (auto& t : held) { t.replace(); log.push("next " + to_string(t.v)); }
	held = [];
	for (auto& t : make(2)) { log.push("walk" + to_string(t.v)); }
	log.push("popped");
	array<shared_ptr<T>> keep = make(2);
	for (auto& t : keep) { if (t.v == 1) { t = make_shared<T>(9); } log.push("now" + to_string(t.v)); }
	keep = [];
	string out = "";
	for (auto& x : log) { out += x + " "; }
	return out;
}
string first = walk();
log = [];
held = make(2);
for (auto& t : held) { t.drop_all(); }
for (auto& t : make(2)) { log.push("walk" + to_string(t.v)); }
string tl = "";
for (auto& x : log) { tl += x + " "; }
first + "/ " + tl;)JAI",
			    "die3 die2 after clear 1 die1 back replaced 1 die1 next 10 die10 replaced 2 next 2 die2 die20 walk1 walk2 die2 die1 popped die1 now9 now2 "
			    "die2 die9 / die2 after clear 1 die1 walk1 walk2 die2 die1 ", "destructor order");
		});

		test("break_continue_throw_nesting_and_retained_cursors", [this]() {
			// the loop leaves by break, continue and a throw; two loops over one array nest, the inner store and the outer pop seen by
			// both; an alias, a capture and a pushed handle keep the element a cursor named, so the next element gets a fresh cursor
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } int twice() { return v * 2; } }
function fail_at(int v) -> int { if (v == 3) { throw "three"; } return v; }
function walk() -> string {
	array<shared_ptr<C>> hs = [];
	for (int i = 1; i <= 5; ++i) { hs.push(make_shared<C>(i)); }
	string out = "";
	for (auto& c : hs) { if (c.v == 2) { continue; } if (c.v == 4) { break; } out += to_string(c.twice()); }
	out += "|";
	try {
		for (auto& c : hs) { out += to_string(fail_at(c.v)); }
	} catch (e) { out += " caught " + e; }
	out += "|";
	for (auto& a : hs) {
		if (a.v > 3) { break; }
		for (auto& b : hs) { if (b.v > a.v) { break; } out += to_string(a.v * 10 + b.v) + ","; if (a.v == 2 && b.v == 2) { hs[4] = make_shared<C>(50); } }
	}
	out += "|" + to_string(hs[4].v) + "|";
	int sum = 0;
	for (auto& a : hs) { for (auto& b : hs) { sum += a.v * b.v; } if (a.v == 1) { hs.pop(); } }
	out += to_string(sum) + "|";
	for (auto& c : hs) { auto& r = c; out += to_string(r.v); }
	out += "|";
	array<function> fs = [];
	for (auto& c : hs) { fs.push([&c]() { return c.v; }); }
	for (auto& f : fs) { out += to_string(f()); }
	out += "|";
	array<shared_ptr<C>> refs = [];
	for (var& c : hs) { refs.push(c); c = make_shared<C>(c.v + 100); }
	for (auto& c : refs) { out += to_string(c.v) + ","; }
	for (auto& c : hs) { out += to_string(c.v) + ","; }
	return out;
}
walk();)JAI", "26|12 caught three|11,21,22,31,32,33,|50|150|1234|1234|1,2,3,4,101,102,103,104,", "control");
		});

		test("a_coroutine_yields_inside_and_a_parallel_body_loops_inside", [this]() {
			// the coroutine's loop parks with its cursor at each yield and the body grows the array between two; a parallel_for body
			// runs its own by-reference loop on a worker
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } void bump() { v += 1; } }
array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2), make_shared<C>(3)];
coroutine int walk_all() {
	int t = 0;
	for (auto& c : hs) { c.bump(); yield c.v; t += c.v; if (c.v == 3) { hs.push(make_shared<C>(10)); } }
	return t;
}
function drive() -> string {
	auto h = walk_all();
	string out = "";
	while (!h.done()) { out += to_string(h.next()) + ","; }
	return out;
}
array<array<int>> grid = [[1, 2], [3, 4, 5], [6]];
function par() -> string {
	parallel_for (auto& row : grid) { for (auto& x : row) { x = x * 10; } }
	string out = "";
	for (auto& row : grid) { for (auto& x : row) { out += to_string(x) + ","; } }
	return out;
}
drive() + "|" + par();)JAI", "2,3,4,11,20,|10,20,30,40,50,60,", "coroutine and parallel");
		});

		test("an_inline_array_steps_its_declared_class_and_boxes_under_the_loop", [this]() {
			// Entity& over an inline array is declared as the array's class; a Boss stored mid-loop boxes the array, so the declared
			// steps after it judge each element; auto& and const Entity& over the same array, and the same loop at program scope
			all(R"JAI(class Entity { int hp = 10; int x = 0; Entity(int a) { x = a; } int update(int d) { x += d; return x; } }
class Boss : Entity { Boss(int a) : super(a) {} int update(int d) override { x += d * 100; return x; } }
function walk() -> string {
	array<Entity> es = [];
	for (int i = 1; i <= 4; ++i) { es.push(Entity(i)); }
	string out = "";
	int shots = 0;
	for (Entity& e : es) { shots += e.update(2); }
	out += to_string(shots) + "|";
	for (auto& e : es) { e.hp -= e.x; }
	for (const Entity& e : es) { out += to_string(e.hp) + ","; }
	out += "|";
	for (Entity& e : es) { out += to_string(e.update(1)) + ","; if (e.x == 4) { es[2] = Boss(0); } }
	out += "|";
	for (Entity& e : es) { out += to_string(e.update(1)) + ","; if (e.x == 6) { es.push(Entity(40)); } }
	out += "|" + to_string(es.size());
	return out;
}
array<Entity> top = [Entity(1), Entity(2)];
int t = 0;
for (Entity& e : top) { t += e.update(5); }
for (auto& e : top) { t += e.x; }
walk() + " " + to_string(t);)JAI", "18|7,6,5,4,|4,5,100,7,|5,6,200,8,41,|5 26", "inline elements");
		});

		test("declared_scalar_and_string_references_over_their_own_arrays", [this]() {
			// const and mutable int, float, bool, char and string references over arrays of exactly their type step by the row, a store
			// through each landing in its element and a push seen by the loop; a declared string over an array of var judges each element,
			// and a cleared array's element raises at its next touch
			all(R"JAI(function walk() -> string {
	array<string> ws = ["a", "b", "c"];
	array<int> xs = [1, 2, 3];
	array<float> fs = [0.5, 1.5];
	array<bool> bs = [true, false];
	array<char> cs = ['x', 'y'];
	string out = "";
	for (const string& w : ws) { out += w; }
	for (string& w : ws) { w += "!"; if (w == "b!") { ws.push("d"); } }
	for (const string& w : ws) { out += w; }
	for (int& x : xs) { x = x * 10; }
	for (const int& x : xs) { out += to_string(x); }
	for (float& f : fs) { f += 1.0; out += to_string(f); }
	for (bool& b : bs) { b = !b; }
	for (const bool& b : bs) { out += b ? "T" : "F"; }
	for (char& c : cs) { out += c; }
	out += "|";
	array<var> vs = ["p", 1];
	try { for (const string& v : vs) { out += v; } } catch (e) { out += "caught " + e; }
	out += "|";
	try { for (int& x : xs) { xs.clear(); out += to_string(x); } } catch (e) { out += "caught " + e; }
	return out;
}
walk();)JAI", "abca!b!c!d!1020301.52.5FTxy|pcaught Cannot initialize 'v' (declared string) with int|caught Reference to a removed array element", "declared references");
		});

		test("a_declared_reference_of_any_other_type_over_its_own_array", [this]() {
			// handles (a null, a derived one), arrays, maps, enums, vectors and functions: the row takes the element the general step's admission
			// always takes; an array of var, or of another handle type, judges each element
			all(R"JAI(string log = "";
class A { int x = 1; } class B : A { int y = 2; } class S { int v = 1; ~S() { log += `~${v} `; } }
enum E { p, q, r }
string handles() {
	array<shared_ptr<A>> es = [make_shared<A>(), make_shared<B>(), null]; string o = ""; shared_ptr<A> kept;
	for (shared_ptr<A>& e : es) { if (!e) { e = make_shared<B>(); } o += `${e.use_count()}`; kept = e; e = make_shared<A>(); e.x += 4; }
	for (const shared_ptr<A>& e : es) { o += ` ${e.x}${e.use_count()}`; }
	return o + `${kept.use_count()}`;
}
string ends() { log = ""; array<shared_ptr<S>> es; for (int i = 0; i < 4; ++i) { es.push(make_shared<S>()); es.back().v = i; } for (shared_ptr<S>& e : es) { if (e.v == 1) { e = null; log += "| "; } else if (e.v == 2) { es.erase(3); log += "/ "; } } es.clear(); return log; }
string arrays() { array<array<int>> es = [[1], [2]]; string o = ""; for (array<int>& e : es) { e.push(5); if (es.size() < 5) { es.push([7]); es.push(e); } e.push(6); o += `${e} `; } return o + `${es}`; }
string maps() { array<map<string, int>> es = [{"a": 1}, {"b": 2}, {"c": 3}]; string o = ""; for (map<string, int>& e : es) { if (e.size() == 1) { es.erase(0); } try { e["z"] = 4; o += `${e} `; } catch (x) { o += `! ${x} `; } } return o + `${es}`; }
string enums() { array<E> es = [E::p, E::q, E::r]; string o = ""; for (E& e : es) { if (e == E::q) { e = E::r; } else { e = E::q; } o += `${e} `; } for (const E& e : es) { switch (e) { case E::q: o += "1"; break; default: o += "0"; } } return o + ` ${es}`; }
string vectors() { array<math::vec2> es = [math::vec2(1.0, 2.0), math::vec2(3.0, 4.0)]; float s = 0.0; for (math::vec2& e : es) { e.x += 1.0; e *= 2.0; s += e.y; } for (const math::vec2& e : es) { s += e.x; } return `${s} ${es}`; }
string functions() { int n = 0; array<function<void()>> es = [[&n]() { n += 1; }, [&n]() { n += 10; }]; for (function<void()>& e : es) { e(); e = [&n]() { n += 100; }; e(); } for (const function<void()>& e : es) { e(); } return `${n}`; }
string captured() { array<shared_ptr<A>> es = [make_shared<A>(), make_shared<A>()]; array<function<int()>> later; for (shared_ptr<A>& e : es) { later.push([&e]() -> int { return e.x; }); e.x = 7; } es[0] = make_shared<B>(); string o = ""; for (auto& f : later) { o += `${f()} `; } return o; }
int inner(array<array<shared_ptr<A>>>& all) { int s = 0; for (array<shared_ptr<A>>& row : all) { for (shared_ptr<A>& e : row) { s += e.x; if (s == 3) { row.push(make_shared<B>()); } } } return s; }
string nested() { array<array<shared_ptr<A>>> all = [[make_shared<A>(), make_shared<A>()], [make_shared<B>()], []]; return `${inner(all)} ${inner(all)}`; }
string values() { array<A> es = [A(), B()]; string o = ""; for (A& e : es) { e.x += 2; o += `${e.x}`; } for (const A& e : es) { o += `${e.x}`; } return o; }
string untyped() { array<var> es = [make_shared<A>(), 3]; array<var> below = [make_shared<A>(), make_shared<B>()]; string o = ""; try { for (shared_ptr<A>& e : es) { o += `${e.x} `; } } catch (x) { o += `! ${x} `; } try { for (shared_ptr<A>& e : below) { o += `${e.x} `; } } catch (x) { o += `! ${x}`; } return o; }
string derived() { array<shared_ptr<B>> es = [make_shared<B>()]; string o = ""; for (const shared_ptr<A>& e : es) { o += `${e.x}`; } return o; }
string entries() { map<string, int> m = {"a": 1, "b": 2}; string o = ""; for (auto& [k, v] : m) { v += 1; o += `${k}${v} `; } return o + `${m}`; }
string walk() { return handles() + "|" + ends() + "|" + arrays() + "|" + maps() + "|" + enums() + "|" + vectors() + "|" + functions() + "|" + captured() + "|" + nested() + "|" + values() + "|" + untyped() + "|" + derived() + "|" + entries(); }
walk();
walk();)JAI", R"JAI(111 51 51 511|~1 | ~3 / ~2 ~0 |[1, 5, 6] [2, 5, 6] [7, 5, 6] [1, 5, 5, 6] [7, 5, 6] [2, 5, 5, 6] [[1, 5, 6], [2, 5, 6], [7, 5, 6], [1, 5, 5, 6], [7, 5, 6], [2, 5, 5, 6]]|! Reference to a removed array element {"c": 3, "z": 4} [{"c": 3, "z": 4}]|q r q 101 [q, r, q]|24.0 [(4.0, 4.0), (8.0, 8.0)]|411|1 7 |4 5|3333|1 ! Cannot initialize 'e' (declared shared_ptr<A>) with int 1 ! Cannot initialize 'e' (declared shared_ptr<A>) with B|1|a2 b3 {"a": 2, "b": 3})JAI", "declared references of every kind");
			struct row { const char* type; const char* values; };
			for (const row& r : { row{"shared_ptr<A>", "[make_shared<A>(), make_shared<B>(), null]"}, row{"weak_ptr<A>", "[kept, kept, kept]"}, row{"array<int>", "[[1], [2], [3]]"},
			                      row{"map<string, int>", "[{\"a\": 1}, {\"b\": 2}, {\"c\": 3}]"}, row{"E", "[E::p, E::q, E::p]"}, row{"math::vec2", "[math::vec2(1.0, 2.0), math::vec2(3.0, 4.0), math::vec2(5.0, 6.0)]"},
			                      row{"function<int()>", "[kept_v, kept_v, kept_v]"}, row{"utf8_string", "[utf8_string(\"a\"), utf8_string(\"b\"), utf8_string(\"c\")]"} }) {
				for (const std::string declared : { "", "const " }) {
					const std::string type = r.type, program = "class A { int x = 1; } class B : A { } enum E { p, q }\nint kept_v() { return 1; }\nint walk() { shared_ptr<A> kept = make_shared<A>(); array<" + type + "> es = " + r.values +
						"; int n = 0; for (" + declared + type + "& e : es) { ++n; } return n; }\nwalk();";
					cell_counters counted{};
					check_eq(std::string("3"), run(which::vm, program, 0, &counted), declared + type + "&");
					check(counted.iter_cursor_rows >= 3, declared + type + "& steps by the cursor row: " + std::to_string(counted.iter_cursor_rows));
				}
			}
			cell_counters judged{};
			check_eq(std::string("2"), run(which::vm, "class A { int x = 1; }\nint walk() { array<var> es = [make_shared<A>(), make_shared<A>()]; int n = 0; for (shared_ptr<A>& e : es) { ++n; } return n; }\nwalk();", 0, &judged), "an array of var");
			check(judged.iter_cursor_rows == 0, "an array of var judges each handle: " + std::to_string(judged.iter_cursor_rows));
		});

		test("a_running_loop_keeps_the_array_a_reload_converts", [this]() {
			struct row { const char* type; const char* values; const char* after; const char* expected; };
			for (const row& r : { row{"array<int>", "[[1], [2], [3]]", "array<float>", "[1] [2] [3] | [1.0] [2.0] [3.0] "}, row{"E", "[E::p, E::q, E::p]", "int", "p q p | 0 1 0 "},
			                      row{"shared_ptr<A>", "[make_shared<A>(), make_shared<A>(), null]", "var", "A A - | A A - "} }) {
				const std::string type = r.type, shown = type == "shared_ptr<A>" ? "e ? \"A\" : \"-\"" : "`${e}`";
				const auto declaration = [&](const std::string& element, const std::string& values, const std::string& declared, const std::string& change) {
					return "class A { } enum E { p, q }\nclass H { array<" + element + "> es = " + values + "; string walk() { string o = \"\"; for (" + declared + "& e : es) { o += " + shown + "; o += \" \"; " + change + " } return o; } }\n";
				};
				for (const which w : { which::interp, which::vm, which::vm_no_proofs, which::vm_reference }) {
					auto e = make(w);
					int left = 1;
					e->add_function("change", [&left, host = e.get(), text = declaration(r.after, "[]", "auto", "")]() { if (left-- == 1) { host->execute(text); } });
					std::string answered;
					try { answered = e->execute(declaration(type, r.values, type, "change();") + "H h; h.walk() + \"| \" + h.walk();").to_string(); }
					catch (const std::exception& error) { answered = error.what(); }
					check_eq(std::string(r.expected), answered, type + "&, way " + std::to_string(static_cast<int>(w)));
				}
			}
		});

		test("element_references_as_receivers", [this]() {
			// a loop's cursor and a declared element reference call methods on handles, an override among them; a replaced element is
			// the element; a removed one and a null one raise the general receiver's texts
			all(R"JAI(class Animal { string name = ""; Animal(string n) { name = n; } string speak() { return name + ":..."; } }
class Dog : Animal { Dog(string n) : super(n) {} string speak() override { return name + ":woof"; } }
function walk() -> string {
	array<shared_ptr<Animal>> pets = [make_shared<Animal>("a"), make_shared<Dog>("d"), make_shared<Animal>("b")];
	string out = "";
	for (auto& p : pets) { out += p.speak() + ","; }
	out += "|";
	for (int k = 0; k < 2; ++k) { for (auto& p : pets) { out += p.speak(); } out += ","; }
	out += "|";
	auto& first = pets[1];
	out += first.speak();
	pets[1] = make_shared<Animal>("z");
	out += first.speak() + "|";
	auto& last = pets[2];
	pets.pop();
	try { out += last.speak(); } catch (e) { out += "caught " + e + "|"; }
	array<shared_ptr<Animal>> holes = [make_shared<Animal>("h"), null];
	try {
		for (auto& p : holes) { out += p.speak(); }
	} catch (e) { out += " caught " + e; }
	return out;
}
walk();)JAI", "a:...,d:woof,b:...,|a:...d:woofb:...,a:...d:woofb:...,|d:woofz:...|caught Reference to a removed array element|h:... caught Cannot call 'speak' on null ('p' is null)", "receivers");
		});

		test("the_budget_stops_an_endless_cursor_loop", [this]() {
			// the step's poll is the general step's: a due poll leaves the row to the general step, which raises the budget's text
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = make(w);
				e->execution_budget(0.05);
				std::string text;
				try { e->execute("class C { int v = 1; void f() { v += 1; } }\nfunction spin() { array<shared_ptr<C>> hs = [make_shared<C>()]; for (auto& c : hs) { c.f(); hs.push(c); } }\nspin();"); }
				catch (const std::exception& ex) { text = ex.what(); }
				check(text.find("Script execution budget exceeded") != std::string::npos, "the budget's text: " + text);
				e->execution_budget(jai::foundry::k_test_budget_seconds);
				check_eq((int64_t)4, e->execute("2 + 2").as_int(), "the engine recovers");
			}
		});

		test("a_debugger_stopping_in_the_loop_reads_the_cursor", [this]() {
			// the body arms a session mid-loop and the stops read the loop variable; the session ends at the second stop and the loop
			// steps on unhooked from the cursor the hooked steps left
			const std::string program =
				"class C { int v = 0; C(int a) { v = a; } }\n"
				"function walk() -> int {\n"
				"  array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2), make_shared<C>(3), make_shared<C>(4), make_shared<C>(5)];\n"
				"  int s = 0;\n"
				"  for (auto& c : hs) {\n"
				"    if (c.v == 2) { arm(); }\n"
				"    s = s * 10 + c.v;\n"
				"  }\n"
				"  return s;\n"
				"}\n"
				"walk();\n";
			auto stopped = [&program](which w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string stops;
				int count = 0;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += std::to_string(s.line) + ":";
					for (const auto& v : dbg.list_locals(0)) { if (v.name == "c" || v.name == "s") { stops += " " + v.name + "=" + v.value; } }
					stops += ";";
					if (++count == 2) { dbg.set_enabled(false); } else { dbg.resume(); }
				});
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				e->add_function("arm", [d, raw]() { d->set_breakpoints("<script>", {7}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			const std::string oracle = stopped(which::interp);
			check(oracle.rfind("12345 7:", 0) == 0 && oracle.find("s=1") != std::string::npos && oracle.find("s=12") != std::string::npos, "the interpreter stops twice with the loop's locals: " + oracle);
			check_eq(oracle, stopped(which::vm), "vm");
			check_eq(oracle, stopped(which::vm_reference), "vm-reference");
		});

		test("the_vm_takes_the_cursor_row_and_the_element_receiver", [this]() {
			// the counters: a method's by-reference loop over handles steps by the row and calls its body's method on the element where the
			// array keeps it; a by-value loop, a map's entries, a string's characters and the vm-reference backend take neither
			const std::string shaped = R"JAI(class C { int v = 0; C(int a) { v = a; } void bump() { v += 1; } }
class Plan {
	array<shared_ptr<C>> v = [];
	void run() { for (auto& c : v) { c.bump(); } }
}
Plan p;
for (int i = 0; i < 4; ++i) { p.v.push(make_shared<C>(i)); }
for (int k = 0; k < 3; ++k) { p.run(); }
int t = 0;
for (auto& c : p.v) { t += c.v; }
t;)JAI";
			cell_counters vm{};
			check_eq(std::string("18"), run(which::vm, shaped, 0, &vm), "the shaped program");
			check(vm.iter_cursor_rows >= 9, "the method's loop steps by the cursor row: " + std::to_string(vm.iter_cursor_rows));
			const std::string in_run = R"JAI(class C { int v = 0; C(int a) { v = a; } void bump() { v += 1; } }
function walk(array<shared_ptr<C>>& cs) -> int {
	int k = 0;
	for (auto& c : cs) { c.bump(); k = k + 1; }
	return k;
}
array<shared_ptr<C>> cs = [make_shared<C>(1), make_shared<C>(2), make_shared<C>(3)];
int t = 0;
for (int i = 0; i < 4; ++i) { t += walk(cs); }
t;)JAI";
			cell_counters lane{};
			check_eq(std::string("12"), run(which::vm, in_run, 0, &lane), "the single loop's program");
			check(lane.iter_cursor_rows >= 8, "the loop's step takes the cursor row: " + std::to_string(lane.iter_cursor_rows));
			cell_counters reference{};
			check_eq(std::string("18"), run(which::vm_reference, shaped, 0, &reference), "vm-reference");
			check(reference.iter_cursor_rows == 0, "the vm-reference backend takes no row");
			const std::string other = R"JAI(function walk() -> string {
	map<string, int> m = {"a": 1, "b": 2};
	string out = "";
	for (auto& kv : m) { out += kv.first; }
	for (char ch : "xy") { out += ch; }
	return out;
}
walk();)JAI";
			cell_counters declared{};
			const std::string counted = R"JAI(function n(array<string>& ws) -> int { int t = 0; for (const string& w : ws) { t += w.size(); } return t; }
array<string> words = ["ab", "cde", "f"];
n(words);)JAI";
			check_eq(std::string("6"), run(which::vm, counted, 0, &declared), "a declared string's loop");
			check(declared.iter_cursor_rows >= 4, "a const string& over an array of strings steps by the cursor row: " + std::to_string(declared.iter_cursor_rows));
			cell_counters values{};
			const std::string copied = "int sum() { array<int> xs = [1, 2, 3]; int t = 0; for (int x : xs) { t += x; } return t; }\nsum();";
			check_eq(std::string("6"), run(which::vm, copied, 0, &values), "an int's loop by value");
			check(values.iter_cursor_rows >= 3, "an int by value over an array of ints steps by the cursor row: " + std::to_string(values.iter_cursor_rows));
			cell_counters none{};
			check_eq(std::string("abxy"), run(which::vm, other, 0, &none), "the other loops");
			check(none.iter_cursor_rows == 0, "no other loop steps by the cursor row: " + std::to_string(none.iter_cursor_rows));
		});

		test("a_loop_the_row_cannot_take_closes_its_mark", [this]() {
			// a string's characters never take the row: the first step closes the loop's mark, so later steps and calls do not ask it
			// again; a loop over a var takes the row for an array of strings and closes its mark for an array of vars, which the next
			// array of strings opens again once the back-off runs out
			const std::string chars = R"JAI(function chars(const string& s) -> int { int h = 7; for (char c : s) { h = (h * 31 + c) & 0xFFFF; } return h; }
int t = 0;
for (int k = 0; k < 4000; ++k) { t = (t + chars("abc")) & 0xFFFF; }
t;)JAI";
			const std::string sizes = R"JAI(function sizes(const var& ws) -> int { int t = 0; for (const string& w : ws) { t += w.size(); } return t; }
array<string> words = ["ab", "cde", "f"];
array<var> mixed = ["x", "yz"];
int t = 0;
for (int k = 0; k < 4000; ++k) { t = (t + sizes(words) + sizes(mixed)) & 0xFFFF; }
t;)JAI";
			all(chars, "4576", "a string's characters");
			all(sizes, "36000", "a var's arrays");
			cell_counters text{};
			check_eq(std::string("4576"), run(which::vm, chars, 0, &text), "counted characters");
			check(text.iter_cursor_marks_closed >= 1 && text.iter_cursor_rows == 0, "the characters' mark closed and no step took the row: " +
			      std::to_string(text.iter_cursor_marks_closed) + ", " + std::to_string(text.iter_cursor_rows));
			cell_counters arrays{};
			check_eq(std::string("36000"), run(which::vm, sizes, 0, &arrays), "counted arrays");
			check(arrays.iter_cursor_marks_closed >= 1, "the array of vars closed the mark: " + std::to_string(arrays.iter_cursor_marks_closed));
			check(arrays.iter_cursor_marks_opened >= 1, "the back-off opened it again: " + std::to_string(arrays.iter_cursor_marks_opened));
			check(arrays.iter_cursor_rows >= 8, "the arrays of strings took the row, after the back-off too: " + std::to_string(arrays.iter_cursor_rows));
		});
	}
};

}

using range_for_cursor_tests = jai::foundry::tests::range_for_cursor_tests;
FOUNDRY_REGISTER(range_for_cursor_tests)
