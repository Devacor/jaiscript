#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// A local's object that outlives the local counts as created then, for reflect::instances (docs/site/guide/12-reflection.html): the locals of
// an ending scope leave innermost first and last declared first, whichever way the scope was entered and ends
class instances_order_tests : public suite {
public:
	instances_order_tests() : suite("Instances Order") {}

	void forge_tests() override {
		test("a_function_native_code_calls_ends_as_one_a_script_calls", [this]() {
			on_every_way(prelude() + R"(
				int two(int b) { P y = P(b); P w = P(b + 1); hold(); return y.id; }
				P given(int b) { P y = P(b); P w = P(b + 1); P v = P(b + 2); hold(); return w; }
				int raises(int b) { P y = P(b); P w = P(b + 1); hold(); throw "x"; }
				class C { int m(int b) { P y = P(b); P w = P(b + 1); hold(); return y.id; } }
				string run() {
					C c = C();
					string s = "";
					two(1); s += left("called");
					[1].for_each([](int i) { P y = P(i); P w = P(i + 1); hold(); }); s += left("lambda");
					[1].for_each([](int i) { P y = P(i); if (i == 1) { P w = P(2); hold(); return; } P v = P(3); }); s += left("inner return");
					[1].for_each([](int i) { P y = P(i); for (P q : ps) { P z = P(7); hold(); if (i == 1) { return; } } }); s += left("loop return");
					try { [1].for_each([](int i) { P y = P(i); for (P q : ps) { P z = P(7); hold(); throw "x"; } }); } catch (var e) {} s += left("loop throw");
					try { [1].for_each(raises); } catch (var e) {} s += left("throw");
					auto bound = reflect::bind(c, "m");
					[1].for_each([&](int i) { bound(i); }); s += left("bound");
					reflect::call("two", 1); s += left("by name");
					reflect::invoke(c, "m", 1); s += left("method by name");
					{ var got = reflect::call("given", 1); s += left("result"); }
					return s;
				}
				run();
			)", "called 2 1; lambda 2 1; inner return 2 1; loop return 7 8 1; loop throw 7 8 1; throw 2 1; bound 2 1; by name 2 1; method by name 2 1; result 2 3 1; ");
		});

		test("a_range_for_ends_its_bodys_locals_then_its_variable_at_each_pass", [this]() {
			on_every_way(prelude() + R"(
				int passes(int b) { P y = P(b); for (P q : ps) { P z = P(7); hold(); } return 0; }
				int untyped(int b) { P y = P(b); for (auto q : ps) { P z = P(7); hold(); } return 0; }
				int alone(int b) { P y = P(b); for (P q : ps) { hold(); } return 0; }
				int only(int b) { for (P q : ps) { for (auto r : ps) { r.id += 10; hold(); if (b == 1) { return 0; } } } return 0; }
				int next(int b) { P y = P(b); for (P q : ps) { P z = P(7); hold(); if (q.id == 8) { continue; } P x = P(6); hold(); } return 0; }
				int breaks(int b) { P y = P(b); for (P q : ps) { P z = P(7); hold(); if (b == 1) { break; } } return 0; }
				int returns(int b) { P y = P(b); for (P q : ps) { P z = P(7); hold(); return q.id; } return 0; }
				int nested(int b) { P y = P(b); for (P q : ps) { for (P r : ps) { P z = P(7); if (r.id == 9) { hold(); return q.id; } } } return 0; }
				int reference(int b) { P y = P(b); for (const P& q : ps) { P z = P(7); hold(); return q.id; } return 0; }
				int numbers(int b) { P y = P(b); for (int n : [4, 5]) { P z = P(n); hold(); if (n == 5) { return n; } } return 0; }
				map<string, P> table = {};
				int entries(int b) { P y = P(b); for (auto [k, v] : table) { P z = P(7); hold(); if (k == "b") { return 0; } } return 0; }
				int dynamic(int b) { P y = P(b); for (var [k, v] : table) { P z = P(7); hold(); } return 0; }
				int caught(int b) { P y = P(b); try { for (P q : ps) { P z = P(7); hold(); throw "x"; } } catch (var e) { P u = P(5); hold(); } return 0; }
				P carried(int b) { P y = P(b); for (P q : ps) { P z = P(7); hold(); return q; } return y; }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						passes(1); s += left("passes");
						untyped(1); s += left("untyped");
						alone(1); s += left("alone");
						only(1); s += left("only");
						next(1); s += left("next");
						breaks(1); s += left("breaks");
						returns(1); s += left("returns");
						nested(1); s += left("nested");
						reference(1); s += left("reference");
						numbers(1); s += left("numbers");
						caught(1); s += left("caught");
						{ var got = carried(1); s += left("carried"); }
						s += "/";
					}
					table["a"] = P(3); table["b"] = P(4);
					entries(1); s += left("entries");
					dynamic(1); s += left("dynamic");   // a var's object is standalone from the start
					return s;
				}
				run();
			)", twice("passes 7 8 7 9 1; untyped 7 8 7 9 1; alone 8 9 1; only 18 8; next 7 8 6 7 9 1; breaks 7 8 1; returns 7 8 1; nested 7 9 8 1; reference 7 1; numbers 4 5 1; "
			          "caught 7 8 5 1; carried 8 7 1; /") + "entries 3 4 7 3 7 4 1; dynamic 3 4 3 7 4 7 1; ");
		});

		test("a_coroutines_locals_leave_where_it_ends_or_is_dropped", [this]() {
			on_every_way(prelude() + R"(
				coroutine int walk(int way) {
					P y = P(1);
					P w = P(2);
					hold();
					yield 1;
					for (P q : ps) {
						P z = P(7);
						hold();
						yield 2;
						if (way == 1) { return 5; }
						if (way == 2) { throw "x"; }
					}
				}
				coroutine int straight(int b) { P y = P(b); P w = P(b + 1); hold(); if (b == 1) { return 3; } yield 4; }
				coroutine P makes(int b) { P y = P(b); yield y; P w = P(b + 1); yield w; }
				int each(int b) { P y = P(b); for (P q : makes(20)) { P z = P(7); hold(); } return 0; }
				int run_out(int way) { auto g = walk(way); int n = 0; while (!g.done()) { g.next(); ++n; } return n; }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						run_out(0); s += left("ran out");
						run_out(1); s += left("returned");
						try { run_out(2); } catch (var e) {} s += left("threw");
						{ auto g = walk(0); g.next(); } s += left("dropped");
						{ auto g = walk(0); g.next(); g.next(); } s += left("dropped in the loop");
						{ auto g = straight(1); g.next(); } s += left("never yielded");
						for (int v : walk(1)) { } s += left("ranged over");
						each(1); s += left("yielded");
						s += "/";
					}
					return s;
				}
				run();
			)", twice("ran out 7 8 7 9 2 1; returned 7 8 2 1; threw 7 8 2 1; dropped 2 1; dropped in the loop 7 8 2 1; never yielded 2 1; ranged over 7 8 2 1; yielded 7 20 7 21 21 20 1; /"));
		});

		test("a_loop_a_native_call_or_a_coroutine_leaves_dies_before_the_locals_ahead_of_it", [this]() {
			on_every_way(R"(
				string log = "";
				class D { int id = 0; D(int i) { id = i; } D(const D& o) { id = o.id; } ~D() { log += ` ~${id}`; } }
				array<D> made() { array<D> r; r.push(D(5)); r.push(D(6)); log = ""; return r; }
				coroutine int walk(int n) { D y = D(9); for (D q : made()) { D z = D(8); yield q.id; if (n == 1) { return 7; } if (n == 2) { throw "x"; } } }
				string taken() { string s = log + ";"; log = ""; return s; }
				int called(int n) { D y = D(9); for (D q : made()) { D z = D(8); if (n == 1) { return 0; } } return 0; }
				string run() {
					string s = "";
					called(1); s += taken();
					[1].for_each([](int n) { D y = D(9); for (D q : made()) { D z = D(8); if (n == 1) { return; } } }); s += taken();
					[1].for_each([](int n) { D y = D(9); for (const D& q : made()) { D z = D(8); if (n == 1) { return; } } }); s += taken();
					try { [1].for_each([](int n) { D y = D(9); for (D q : made()) { D z = D(8); throw "x"; } }); } catch (var e) {} s += taken();
					reflect::call("called", 1); s += taken();
					{ auto g = walk(1); g.next(); g.next(); s += "|" + taken(); } s += taken();
					{ auto g = walk(2); g.next(); try { g.next(); } catch (var e) {} s += "|" + taken(); } s += taken();
					{ auto g = walk(0); g.next(); } s += taken();
					return s;
				}
				run();
			)", " ~8 ~5 ~6 ~5 ~9; ~8 ~5 ~6 ~5 ~9; ~8 ~6 ~5 ~9; ~8 ~5 ~6 ~5 ~9; ~8 ~5 ~6 ~5 ~9;| ~8 ~5 ~6 ~5 ~9;;| ~8 ~5 ~6 ~5 ~9;; ~8 ~5 ~6 ~5 ~9;");
		});

		// the variable of a pass dies after the body's locals and before the range is asked for its next element
		test("a_range_for_variable_dies_with_its_pass", [this]() {
			const std::string program = R"(
				string log = "";
				void note(string text) { log += " " + text; }
				string taken(string name) { string s = name + log + "; "; log = ""; return s; }
				class D { int id = 0; D(int i) { id = i; } D(const D& o) { id = o.id + 100; log += ` +${id}`; } ~D() { log += ` ~${id}`; } }
				class C { int id = 0; C(int i) { id = i; log += ` +${i}`; } ~C() { log += ` ~${id}`; } }
				class K { int id = 0; K(int i) { id = i; } K(const K& o) { id = o.id; log += ` +k${id}`; } ~K() { log += ` ~k${id}`; } bool operator<(const K& o) { return id < o.id; } }
				class T { char id = 'z'; T(char c) { id = c; log += ` +${c}`; } ~T() { log += ` ~${id}`; } }
				class G { int id = 0; G(int i) { id = i; } ~G() { log += ` ~${id}`; if (id < 5) { held.push(make_shared<G>(id + 10)); } if (id == 20) { held.clear(); } if (id == 30) { throw "x"; } } }
				array<shared_ptr<G>> held;
				array<D> all = [D(1), D(2)];
				array<array<D>> rows = [[D(3)], [D(4)]];
				map<string, D> named;
				map<K, D> keyed;
				array<shared_ptr<D>> handles() { return [make_shared<D>(1), make_shared<D>(2)]; }
				coroutine shared_ptr<D> made() { for (int i = 1; i < 3; ++i) { note("make"); yield make_shared<D>(i); note("resumed"); } }
				coroutine shared_ptr<D> named_first() { for (int i = 1; i < 3; ++i) { auto p = make_shared<D>(i); yield p; note("resumed"); } }
				coroutine int within() { for (auto e : all) { yield e.id; note("r" + to_string(e.id)); } }
				void through_held() { for (auto e : held) { note("b" + to_string(e.id)); for (int i = 0; i < held.size(); ++i) { if (held[i] == e) { held[i] = null; } } } }
				string arrays() {
					string s = "";
					for (auto e : all) { note("b" + to_string(e.id)); } s += taken("auto");
					for (D e : all) { D z = D(9); note("b"); } s += taken("typed");
					for (D e : all) { if (e.id == 101) { continue; } note("b"); break; } s += taken("left");
					for (auto e : rows) { note("b" + to_string(e[0].id)); } s += taken("nested");
					auto hs = handles();
					for (auto e : hs) { note("b" + to_string(e.id)); hs[e.id - 1] = null; } s += taken("handles");
					for (C e : [1, 2]) { note("b"); } s += taken("converted");
					for (const C& e : [1, 2]) { note("b"); } note("end"); s += taken("converted to a reference");
					for (const C& e : [1, 2, 3]) { note("b"); if (e.id == 2) { break; } } note("end"); s += taken("a reference left");
					for (var e : [1, 2]) { int i = e; e = make_shared<D>(i); note("b"); } s += taken("assigned");
					for (T e : "ab") { note("."); } s += taken("a string's");
					for (var e : "ab") { e = make_shared<D>(7); note("b"); } s += taken("a string's assigned");
					return s;
				}
				string changed() {
					string s = "";
					held = [make_shared<G>(1)]; through_held(); note("size " + to_string(held.size())); s += taken("grown");
					held = [make_shared<G>(20), make_shared<G>(21)]; through_held(); note("size " + to_string(held.size())); s += taken("cleared");
					held = [make_shared<G>(30), make_shared<G>(31)]; try { through_held(); } catch (e) { note("caught"); } held.clear(); s += taken("thrown");
					return s;
				}
				string others() {
					string s = "";
					for (auto e : made()) { note("b" + to_string(e.id)); } s += taken("yielded");
					for (const auto& e : made()) { note("b" + to_string(e.id)); } s += taken("yielded by reference");
					for (auto& e : made()) { note("b"); if (e.id == 2) { break; } } note("end"); s += taken("left");
					for (auto e : named_first()) { note("b" + to_string(e.id)); } s += taken("a local yielded");
					{ auto g = made(); g.next(); note("dropped"); { auto e = g.next(); note("b" + to_string(e.id)); } note("end"); } s += taken("stepped by hand");
					for (auto i : within()) { note(to_string(i)); } s += taken("across a yield");
					for (auto e : named) { note(e.first + to_string(e.second.id)); } s += taken("entries");
					for (auto [k, v] : named) { note(k + to_string(v.id)); } s += taken("bound entries");
					for (auto e : keyed) { note("b"); } s += taken("keys");
					for (auto& e : keyed) { note("b"); } s += taken("entry references");
					return s;
				}
				string kept() {
					string s = "";
					{
						array<function<int()>> reads;
						auto hs = handles();
						for (auto e : hs) { reads.push([&]() { return e.id; }); hs[e.id - 1] = null; }
						note("end"); for (auto f : reads) { note(to_string(f())); } reads.clear(); s += taken("a closure's variable");
					}
					{
						array<var> pairs;
						for (auto e : named) { pairs.push(e); note("b"); }
						note("end"); note(to_string(pairs[0].second.id)); pairs.clear(); s += taken("a kept entry");
					}
					return s;
				}
				named["a"] = D(5); named["b"] = D(6); keyed[K(7)] = D(7); keyed[K(8)] = D(8); log = "";
			)";
			on_every_way(program + "arrays() + arrays();", twice("auto +101 b101 ~101 +102 b102 ~102; typed +101 b ~9 ~101 +102 b ~9 ~102; left +101 ~101 +102 b ~102; "
					"nested +103 b103 ~103 +104 b104 ~104; handles b1 ~1 b2 ~2; converted +1 b ~1 +2 b ~2; "
					"converted to a reference +1 b ~1 +2 b ~2 end; a reference left +1 b ~1 +2 b ~2 end; assigned b ~1 b ~2; "
					"a string's +a . ~a +b . ~b; a string's assigned b ~7 b ~7; "));
			on_every_way(program + "changed() + changed();", twice("grown b1 ~1 b11 ~11 size 2; cleared b20 ~20 ~21 size 0; thrown b30 ~30 caught ~31; "));
			on_every_way(program + "others() + others();", twice("yielded make b1 ~1 resumed make b2 ~2 resumed; yielded by reference make b1 ~1 resumed make b2 ~2 resumed; "
					"left make b ~1 resumed make b ~2 end; a local yielded b1 resumed ~1 b2 resumed ~2; stepped by hand make ~1 dropped resumed make b2 ~2 end; across a yield +101 101 r101 ~101 +102 102 r102 ~102; "
					"entries +105 a105 ~105 +106 b106 ~106; bound entries +105 a105 ~105 +106 b106 ~106; "
					"keys +k7 +107 b ~107 ~k7 +k8 +108 b ~108 ~k8; entry references b b; "));
			on_every_way(program + "kept() + kept();", twice("a closure's variable end 1 2 ~2 ~1; a kept entry +105 +205 b ~105 +106 +206 b ~106 end 205 ~206 ~205; "));
		});

		test("locals_are_listed_in_the_order_of_their_declaration_however_they_are_kept", [this]() {
			// what a reference, a capture or an argument names is kept in a cell its slot shares: it stays the local it is, and the name for it is none. A var is none declared with the class
			on_every_way(R"(
				class P { public: int n = 0; P(int a) { n = a; } int plus(const P& o) { return n + o.n; } int less(P& o) { return n; } int operator+(const P& o) { return n + o.n; } }
				string seen() { string out = ""; for (var p : reflect::instances("P")) { out += `${p.n} `; } return out; }
				P one = P(8); P two = P(9); shared_ptr<P> held = make_shared<P>(7);
				string s = "";
				void name(string n) { s += `${n}: ${seen()}| `; }
				void none() { P a = P(1); P b = P(2); P c = P(3); name("none"); }
				void ref() { P a = P(1); P b = P(2); P& r = b; P c = P(3); name("T&"); }
				void aut() { P a = P(1); P b = P(2); auto& r = b; P c = P(3); name("auto&"); }
				void cap() { P a = P(1); P b = P(2); auto f = [&b]() { return b.n; }; P c = P(3); name("captured"); f(); }
				void arg() { P a = P(1); P b = P(2); P c = P(3); a.plus(b); name("argument"); a.less(c); name("T& argument"); }
				void op() { P a = P(1); P b = P(2); P c = P(3); a + b; name("operand"); }
				void all() { P a = P(1); P b = P(2); P c = P(3); P& r = c; P& q = a; auto& t = b; name("all"); }
				void gone() { P a = P(1); P b = P(2); { P& r = b; } P c = P(3); name("reference ended"); }
				void block() { P a = P(1); { P b = P(2); P& r = b; { P c = P(3); P& q = c; name("blocks"); } } name("after"); }
				void program() { P a = P(1); auto& r = one; P& q = two; P& h = held; P b = P(2); name("program"); }
				void param(P a, P b) { P& r = b; P c = P(3); name("parameters"); }
				void inner(P& r, const P& q) { P d = P(4); auto& t = r; name("outer's"); }
				void outer() { P a = P(1); P b = P(2); P c = P(3); inner(c, a); }
				void temp(const P& r) { P a = P(1); P& q = a; P b = P(2); name("temporary"); }
				void loop() { for (int i = 1; i < 3; ++i) { P a = P(i); P b = P(i + 1); P& r = b; name("loop"); } }
				void copies() { array<P> ps = [P(5), P(6)]; for (P x : ps) { P& r = x; P a = P(1); name("copies"); break; } for (P& x : ps) { auto& r = x; P a = P(1); name("elements"); break; } }
				void lam() { P a = P(1); auto f = [&a]() { P b = P(2); P& r = b; P c = P(3); auto& q = a; name("lambda"); }; P d = P(4); f(); }
				coroutine int waits() { P a = P(1); P b = P(2); P& r = b; yield 1; yield r.n; }
				void suspended() { auto w = waits(); w.next(); P c = P(3); P& q = c; name("suspended"); }
				void autos() { auto a = P(1); auto b = P(2); auto& r = b; var c = P(3); var& q = c; name("autos"); }
				function<string()> kept; void ends() { P a = P(1); P b = P(2); kept = [&a]() { auto& r = a; P c = P(3); return seen(); }; }
				none(); ref(); aut(); cap(); arg(); op(); all(); gone(); block(); program(); param(P(1), P(2)); outer(); temp(P(6)); loop(); copies(); lam(); autos(); suspended();
				ends(); s += `ended: ${kept()}| `; kept = null;
				s;
			)", "none: 8 9 7 1 2 3 | T&: 8 9 7 1 2 3 | auto&: 8 9 7 1 2 3 | captured: 8 9 7 1 2 3 | argument: 8 9 7 1 2 3 | T& argument: 8 9 7 1 2 3 | operand: 8 9 7 1 2 3 | all: 8 9 7 1 2 3 | reference ended: 8 9 7 1 2 3 | blocks: 8 9 7 1 2 3 | after: 8 9 7 1 | program: 8 9 7 1 2 | parameters: 8 9 7 1 2 3 | outer's: 8 9 7 1 2 3 4 | temporary: 8 9 7 6 1 2 | loop: 8 9 7 1 2 | loop: 8 9 7 2 3 | copies: 8 9 7 5 1 5 6 | elements: 8 9 7 1 5 6 | lambda: 8 9 7 1 4 2 3 | autos: 8 9 7 3 1 2 | suspended: 8 9 7 1 2 3 | ended: 8 9 7 1 3 | ");
		});
	}

private:
	// hold() keeps every instance there is; left(name) lists the ones that stand alone and lets them go. The two of ps come last in each list
	static std::string prelude() {
		return R"(
			class P { int id = 0; P(int i) { id = i; } }
			array<P> ps = [P(8), P(9)];
			array<var> kept;
			void hold() { for (int i = 0; i < 1; ++i) { kept.push(reflect::instances("P")); } }
			string left(string name) {
				array<var> all = reflect::instances("P");
				string s = name;
				for (int i = 0; i < all.size() - 2; ++i) { s += " " + to_string(reflect::get(all[i], "id")); }
				all.clear();
				kept.clear();
				return s + "; ";
			}
		)";
	}
	static std::string twice(const std::string& text) { return text + text; }

	static std::shared_ptr<engine> engine_for(int way) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way == 2) { eng->vm_reference_mode(true); }
		if (way >= 3) { jai::detail::engine_access::register_vm(*eng, true); }
		if (way == 4) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		if (way == 5) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::at_once); }
		return eng;
	}
	static std::string answer(int way, const std::string& source) {
		auto eng = engine_for(way);
		try {
			return eng->execute(source).as_string();
		} catch (const std::exception& error) {
			return error.what();
		}
	}
	// expected (none: the interpreter's own answer) on the interpreter, the VM, its reference mode and register form, its loops handed over when hot, never or at once
	void on_every_way(const std::string& source, std::string expected = "") {
		static constexpr const char* k_names[] = {"interpreter", "vm", "vm-reference", "registers", "loops in registers", "loops handed over"};
		if (expected.empty()) { expected = answer(0, source); }
		for (int way = 0; way < 6; ++way) { check_eq(expected, answer(way, source), k_names[way]); }
	}
};

} // namespace jai::foundry::tests

using instances_order_tests = jai::foundry::tests::instances_order_tests;
FOUNDRY_REGISTER(instances_order_tests)
