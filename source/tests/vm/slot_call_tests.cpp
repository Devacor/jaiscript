// A method call whose receiver and arguments are frame slots, constants or this runs the same on the interpreter, the vm and the
// vm-reference backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class slot_call_tests : public suite {
public:
	slot_call_tests() : suite("Slot Call") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::string& script) {
		auto e = make_for(w);
		std::string result;
		try { result = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	// the three backends agree on the expected value; the bare-name calls op_probe_callee's head took on the vm are returned
	void bare(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
	}

	// the three backends agree on the expected value; the vm's compound landings are returned
	void landings(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
	}

	// the three backends agree on the expected value; the vm's slot calls are returned
	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
	}

	void forge_tests() override {
		test("slot_calls_take_handle_int_constant_string_and_this_operands", [this]() {
			all(R"(
				class Node { int v = 3; }
				class Box {
					int n = 0;
					int one(shared_ptr<Node> x) { switch (0) { default: { return x.v + n; } } }
					int add(int a, int b) { n += a; return n + b; }
					int self_arg(shared_ptr<Box> other) { switch (0) { default: { return other.n + 1; } } }
					int via_this(shared_ptr<Node> x, int k) { switch (0) { default: { int s = 0; for (int i = 0; i < k; ++i) { s += this.one(x); s += this.add(i, 2); } return s; } } }
					string text(string a) { return a + "!"; }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					string t = "";
					for (int i = 0; i < 20; ++i) { s += b.one(x); s += b.add(i, 1); s += b.add(2, i); s += b.self_arg(b); t = b.text("a"); }
					s += b.via_this(x, 5);
					return to_string(s) + t;
				}
				go();
			)", "9375a!", "operand kinds");
		});

		test("a_slot_receiver_outlives_its_method_dropping_every_other_owner", [this]() {
			all(R"(
				string log = "";
				class Boss { string name = ""; Boss(string n) { name = n; } ~Boss() { ::log += "dtor " + name + ";"; } void drop_global() { ::g = null; ::log += "after " + name + ";"; } }
				shared_ptr<Boss> g = null;
				function go() { shared_ptr<Boss> b = make_shared<Boss>("x"); g = b; for (int i = 0; i < 3; ++i) { g = b; b.drop_global(); } log += "returned;"; }
				go();
				log += "end;";
				log;
			)", "after x;after x;after x;returned;dtor x;end;", "the caller's slot owns the receiver");
		});

		test("a_receiver_whose_only_owner_its_method_drops_dies_after_the_method_returns", [this]() {
			all(R"(
				string log = "";
				class Boss {
					string name = "";
					Boss(string n) { name = n; }
					~Boss() { ::log += "dtor " + name + ";"; }
					void defeat() { ::boss = null; ::log += "after " + name + ";"; ::log += "still " + name + ";"; }
					void die(int i) { ::enemies.erase(i); ::log += "erased " + name + ";"; }
				}
				shared_ptr<Boss> boss = null;
				array<shared_ptr<Boss>> enemies;
				function go() {
					for (int r = 0; r < 3; ++r) {
						boss = make_shared<Boss>("g" + to_string(r));
						boss.defeat();
						log += "returned;";
						enemies.push(make_shared<Boss>("e" + to_string(r)));
						enemies[0].die(0);
						log += "returned2;";
					}
				}
				go();
				log;
			)", "after g0;still g0;dtor g0;returned;erased e0;dtor e0;returned2;after g1;still g1;dtor g1;returned;erased e1;dtor e1;returned2;"
			    "after g2;still g2;dtor g2;returned;erased e2;dtor e2;returned2;", "a global and an element receiver retained");
		});

		test("a_receiver_slot_a_closure_holds_by_reference_is_retained", [this]() {
			all(R"(
				string log = "";
				function killer = []() {};
				class Boss { string name = ""; Boss(string n) { name = n; } ~Boss() { ::log += "dtor " + name + ";"; } void run_killer() { ::killer(); ::log += "after " + name + ";"; } }
				function go() {
					for (int r = 0; r < 3; ++r) {
						shared_ptr<Boss> b = make_shared<Boss>("x" + to_string(r));
						killer = [&b]() { b = null; };
						b.run_killer();
						log += "returned;";
					}
				}
				go();
				log;
			)", "after x0;dtor x0;returned;after x1;dtor x1;returned;after x2;dtor x2;returned;", "a boxed receiver slot");
		});

		test("a_receiver_that_drops_its_owner_and_raises_dies_as_the_raise_leaves_it", [this]() {
			all(R"(
				string log = "";
				class Boss { string name = ""; Boss(string n) { name = n; } ~Boss() { ::log += "dtor " + name + ";"; } void fall() { ::boss = null; ::log += "after " + name + ";"; throw "fell"; } }
				shared_ptr<Boss> boss = null;
				function go() {
					for (int r = 0; r < 3; ++r) {
						boss = make_shared<Boss>("g" + to_string(r));
						shared_ptr<Boss> b = boss;
						try { b = null; boss.fall(); } catch (e) { log += "caught " + e + ";"; }
					}
				}
				go();
				log;
			)", "after g0;dtor g0;caught fell;after g1;dtor g1;caught fell;after g2;dtor g2;caught fell;", "drop then raise");
		});

		test("a_coroutine_method_that_drops_its_owner_keeps_its_object_across_suspensions", [this]() {
			all(R"(
				string log = "";
				class Gen { string name = ""; Gen(string n) { name = n; } ~Gen() { ::log += "dtor " + name + ";"; } coroutine int run() { ::holder = null; ::log += "dropped " + name + ";"; yield 1; ::log += "resumed " + name + ";"; yield 2; } }
				shared_ptr<Gen> holder = null;
				function go() {
					for (int r = 0; r < 2; ++r) {
						holder = make_shared<Gen>("c" + to_string(r));
						for (int v : holder.run()) { log += to_string(v) + ";"; }
						log += "done;";
					}
				}
				go();
				log;
			)", "dropped c0;1;resumed c0;2;dtor c0;done;dropped c1;1;resumed c1;2;dtor c1;done;", "the coroutine's frame holds its receiver");
		});

		test("a_slot_call_result_dies_at_the_end_of_its_full_expression", [this]() {
			all(R"(
				string log = "";
				class Noisy { int v = 1; Noisy(int k) { v = k; ::log += "c" + to_string(k) + ";"; } ~Noisy() { ::log += "d" + to_string(v) + ";"; } int bad() { throw "bad" + to_string(v); } }
				class Maker { Noisy make(int k) { return Noisy(k); } shared_ptr<Noisy> fresh(int k) { return make_shared<Noisy>(k); } }
				function go() {
					shared_ptr<Maker> m = make_shared<Maker>();
					int s = 0;
					for (int i = 0; i < 3; ++i) { s += m.make(i).v; log += "s;"; }
					for (int i = 10; i < 12; ++i) { s += m.fresh(i).v; log += "h;"; }
					for (int i = 20; i < 22; ++i) { try { s += m.make(i).bad(); } catch (e) { log += "caught " + e + ";"; } }
					log += to_string(s) + ";";
				}
				go();
				log;
			)", "c0;d0;s;c1;d1;s;c2;d2;s;c10;d10;h;c11;d11;h;c20;d20;caught bad20;c21;d21;caught bad21;24;", "a class value, a last handle, a raise before the consumer");
		});

		test("a_compound_over_a_method_call_matches_the_interpreter_and_its_result_dies_at_the_statement_end", [this]() {
			all(R"(
				string log = "";
				class Noisy { int v = 1; Noisy(int k) { v = k; ::log += "c" + to_string(k) + ";"; } ~Noisy() { ::log += "d" + to_string(v) + ";"; } }
				class Acc { int total = 0; void operator+=(Noisy n) { total += n.v; ::log += "add" + to_string(n.v) + ";"; } }
				class Maker {
					Noisy make(int k) { return Noisy(k); }
					int count(int k) { return k * 2; }
					float half(int k) { return k / 2.0; }
					var either(int k) { if (k % 2 == 0) { return k; } return k + 0.5; }
					string name(int k) { return "n" + to_string(k); }
					int bad(int k) { if (k == 3) { throw "bad"; } return k; }
				}
				function go() {
					shared_ptr<Maker> m = make_shared<Maker>();
					Acc acc;
					int s = 0;
					float f = 0.0;
					var d = 0;
					string t = "";
					for (int i = 0; i < 4; ++i) {
						acc += m.make(i); log += "s;";
						s += m.count(i);
						f += m.half(i);
						d += m.either(i);
						t += m.name(i);
						try { s += m.bad(i); } catch (e) { log += "caught " + e + ";"; }
					}
					float mixed = 0.5;
					for (int i = 0; i < 3; ++i) { mixed += m.count(i); mixed -= m.half(i); }
					log += to_string(acc.total) + " " + to_string(s) + " " + to_string(f) + " " + to_string(d) + " " + t + " " + to_string(mixed) + ";";
				}
				go();
				log;
			)", "c0;add0;d0;s;c1;add1;d1;s;c2;add2;d2;s;c3;add3;d3;s;caught bad;6 15 3.0 7.0 n0n1n2n3 5.0;", "class, int, float, var, string and mixed results");
		});

		test("a_site_whose_method_takes_a_default_that_computes_keeps_its_general_form", [this]() {
			all(R"(
				class Node { int v = 2; }
				int five = 5;
				class Box { int two(shared_ptr<Node> x, int k = ::five) { return x.v + k; } int one(shared_ptr<Node> x) { return x.v; } }
				function go() -> int { shared_ptr<Node> x = make_shared<Node>(); shared_ptr<Box> b = make_shared<Box>(); int s = 0; for (int i = 0; i < 10; ++i) { s += b.two(x); } return s; }
				go();
			)", "70", "a default that computes");
		});

		test("constant_defaults_join_the_plans_of_methods_siblings_and_functions", [this]() {
			const std::string script = R"(
				class Node { int v = 3; }
				int fdef(shared_ptr<Node> x, int k = 1, float w = 0.5, string tag = "a", bool on = true) { return x.v + k + (on ? 1 : 0) + tag.size(); }
				string grow(string s = "a") { s += "b"; return s; }
				int fexpr(shared_ptr<Node> x, int k = 2 * 3) { return x.v + k; }
				int fglobal(shared_ptr<Node> x, int k = ::base) { return x.v + k; }
				int base = 10;
				class Box {
					int n = 1;
					int two(shared_ptr<Node> x, int k = 5) { return x.v + k + n; }
					int many(int a, int b = 2, int c = 3) { return a * 100 + b * 10 + c; }
					int run(shared_ptr<Node> x, int count) { int s = 0; for (int i = 0; i < count; ++i) { shared_ptr<Node> o = x; s += two(o); s += many(i); s += many(i, 7); s += two(o, i); } return s; }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					string t = "";
					for (int i = 0; i < 20; ++i) {
						shared_ptr<Node> o = x;
						s += fdef(o); s += fdef(o, i); s += fdef(o, i, 1.5); s += fdef(o, i, 1.5, "xyz"); s += fdef(o, i, 1.5, "q", false);
						s += b.two(o); s += b.two(o, i); s += b.many(i); s += b.many(i, 1, 1);
						s += fexpr(o); s += fglobal(o);
						t = grow(); t = grow(t);
						if (i == 10) { base = 20; }
					}
					s += b.run(x, 10);
					return to_string(s) + " " + t;
				}
				go();
			)";
			const std::string want = "51095 abb";
			check_eq(want, run(which::interp, script), "interpreter");
			check_eq(want, run(which::vm, script), "vm");
			check_eq(want, run(which::vm_reference, script), "vm-reference");
		});

		test("slot_calls_reach_the_depth_limit_as_the_general_form_does", [this]() {
			all(R"(
				class R { int down(int n) { if (n == 0) { return 0; } shared_ptr<R> me = make_shared<R>(); return 1 + me.down(n - 1); } }
				function go() -> string { shared_ptr<R> r = make_shared<R>(); string out = to_string(r.down(50)); try { r.down(1000000); } catch (e) { out += " caught"; } return out; }
				go();
			)", "50 caught", "depth");
		});

		test("a_receiver_read_before_the_argument_pushes_grow_the_stack_is_read_again_after_them", [this]() {
			// capacity grows once per engine at each doubling: each padding moves where the first crossing of each size lands, so some crossing
			// falls inside the head's argument pushes
			const std::string script = R"(
				class A { int v = 1; int deep(int n, int a, int b, int c, int d, int e) {
					if (n == 0) { return v + a + e; } shared_ptr<A> me = make_shared<A>(); int m = n - 1; return me.deep(m, a, b, c, d, e) + 1; } }
				class B { int v = 2; int deep(int n, int a, int b, int c, int d, int e) {
					int p = a; int q = b; int r = c;
					if (n == 0) { return v + p + q + r; } shared_ptr<B> me = make_shared<B>(); int m = n - 1; return me.deep(m, a, b, c, d, e) + 1; } }
				class C { int v = 3; int deep(int n, int a, int b, int c, int d, int e) {
					int p = a; int q = b; int r = c; int s = d; int t = e;
					if (n == 0) { return v + p + q + r + s + t; } shared_ptr<C> me = make_shared<C>(); int m = n - 1; return me.deep(m, a, b, c, d, e) + 1; } }
				function go() -> int {
					shared_ptr<A> a = make_shared<A>(); shared_ptr<B> b = make_shared<B>(); shared_ptr<C> c = make_shared<C>();
					PADS
					int s = 0;
					for (int k = 1; k < 150; k += 7) { s += a.deep(k, 1, 2, 3, 4, 5); s += b.deep(k, 1, 2, 3, 4, 5); s += c.deep(k, 1, 2, 3, 4, 5); }
					return s;
				}
				go();
			)";
			for (int pad = 0; pad < 12; ++pad) {
				std::string pads;
				for (int k = 0; k < pad; ++k) { pads += "int pad" + std::to_string(k) + " = " + std::to_string(k) + "; "; }
				std::string padded = script;
				padded.replace(padded.find("PADS"), 4, pads);
				all(padded, "5643", "stack growth inside the head's argument pushes, padding " + std::to_string(pad));
			}
		});

		test("a_reference_receiver_is_retained_and_outlives_its_method_dropping_what_the_reference_names", [this]() {
			all(R"(
				string log = "";
				class Boss { string name = ""; Boss(string n) { name = n; } ~Boss() { ::log += "dtor " + name + ";"; }
					void erase_all() { ::bosses.clear(); ::log += "after " + name + ";"; } int one() { return 1; } }
				array<shared_ptr<Boss>> bosses;
				function go() {
					int s = 0;
					for (int r = 0; r < 4; ++r) {
						bosses.push(make_shared<Boss>("x" + to_string(r)));
						for (shared_ptr<Boss>& b : bosses) { s += b.one(); }
						shared_ptr<Boss>& last = bosses[bosses.size() - 1];
						last.erase_all();
						log += "returned;";
					}
					log += to_string(s) + ";";
				}
				go();
				log;
			)", "after x0;dtor x0;returned;after x1;dtor x1;returned;after x2;dtor x2;returned;after x3;dtor x3;returned;4;", "a reference to an element its method erases");
		});

		test("a_slot_calls_result_feeding_a_compound_lands_in_the_compounds_slot", [this]() {
			landings(R"(
				class Node { int v = 3; }
				class Box {
					int one(shared_ptr<Node> x) { switch (0) { default: { return x.v; } } }
					int two(shared_ptr<Node> x, int k) { switch (0) { default: { return k * 2; } } }
					int three(shared_ptr<Node> x) { switch (0) { default: { return 3; } } }
					float half(shared_ptr<Node> x, int k) { switch (0) { default: { return k * 0.5; } } }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					float d = 1.0;
					for (int i = 0; i < 10; ++i) { s += b.one(x); s -= b.two(x, i); d += b.one(x); d *= b.half(x, 2); }
					int m = 1;
					for (int i = 0; i < 5; ++i) { m *= b.three(x); }
					return to_string(s) + " " + to_string(m) + (d == 31.0 ? " d31" : " d?");
				}
				go();
			)", "-60 243 d31", "int and float slots, + - * (a switch keeps each callee out of the graft)");
		});

		test("a_method_lane_calls_result_feeding_a_compound_lands_in_the_compounds_slot", [this]() {
			landings(R"(
				class Node { int v = 3; }
				class Box {
					int one(shared_ptr<Node> x) { return x.v; }
					int two(shared_ptr<Node> x, int k) { return k * 2; }
					float half(shared_ptr<Node> x, int k) { return k * 0.5; }
					string name(shared_ptr<Node> x) { return "n"; }
				}
				class Holder { shared_ptr<Box> b = make_shared<Box>(); }
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Holder> h = make_shared<Holder>();
					int s = 0;
					float d = 1.0;
					string t = "";
					for (int i = 0; i < 10; ++i) { s += h.b.one(x); s -= h.b.two(x, i + 1); d += h.b.one(x); d *= h.b.half(x, i - i + 2); t += h.b.name(x); }
					return to_string(s) + " " + t + (d == 31.0 ? " d31" : " d?");
				}
				go();
			)", "-80 nnnnnnnnnn d31", "a field receiver and a computed argument: the general form's op_call_method and its lane, + - * on int and float slots, a string's compound its own");
		});

		test("a_program_scope_qualified_callee_takes_the_bare_names_head_and_never_a_shadowing_local", [this]() {
			all(R"(
				int f(int k) { switch (0) { default: return k + 1; } }
				function go() -> string {
					function f = [](int k) -> int { return k * 100; };
					int s = 0;
					for (int i = 0; i < 4; ++i) { int t = i; s += ::f(t); s += f(t); }
					return to_string(s);
				}
				go();
			)", "610", "::f against a local function variable of the same name");
		});

		test("a_compound_over_a_slot_call_keeps_its_own_path_for_every_other_shape", [this]() {
			landings(R"(
				class Node { int v = 1; }
				class Box {
					int one(shared_ptr<Node> x) { return x.v; }
					string name(shared_ptr<Node> x) { return "b"; }
					int bump(int& r) { r += 10; return 1; }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					int& r = s;
					string t = "";
					int u = 0;
					auto peek = [&u]() { return u; };
					int v = 0;
					int w = 0;
					int z = 0;
					for (int i = 0; i < 6; ++i) {
						t += b.name(x);
						r += b.one(x);
						u += b.one(x);
						v += b.bump(v);
						z = (w += b.one(x));
					}
					return t + " " + to_string(s) + " " + to_string(u) + " " + to_string(peek()) + " " + to_string(v) + " " + to_string(w) + " " + to_string(z);
				}
				go();
			)", "bbbbbb 6 6 6 66 6 6", "a string slot, a reference local, a shared slot, a reference parameter, a used result");
		});

		test("an_overflowing_compound_over_a_slot_call_raises_from_the_compound", [this]() {
			const std::string script = R"(
				class Node { int v = 1; }
				class Box { int one(shared_ptr<Node> x) { switch (0) { default: { return x.v; } } } }
				function go() -> int {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 9223372036854775800;
					for (int i = 0; i < 20; ++i) { s += b.one(x); }
					return s;
				}
				go();
			)";
			const std::string expected = run(which::interp, script);
			check_true(expected.rfind("throw:", 0) == 0, "the interpreter raises: " + expected);
			landings(script, expected, "the eighth add overflows");
		});

		test("a_raise_out_of_a_compound_slot_call_leaves_its_record_with_no_destination", [this]() {
			landings(R"(
				class Box { int maybe(int i) { if (i == 5) { throw "five"; } return i; } int plain(int i) { return i + 1; } }
				class Holder { shared_ptr<Box> box = make_shared<Box>(); }
				function go() -> string {
					shared_ptr<Box> b = make_shared<Box>();
					shared_ptr<Holder> h = make_shared<Holder>();
					int s = 0;
					string log = "";
					for (int r = 0; r < 4; ++r) {
						try { for (int i = 0; i < 8; ++i) { s += b.maybe(i); } } catch (e) { log += e + ";"; }
						int t = h.box.plain(r);
						h.box.plain(t);
						s += t;
					}
					return log + to_string(s);
				}
				go();
			)", "five;five;five;five;50", "the record the raise unwound serves a member receiver's call next");
		});

		test("bare_name_calls_take_functions_lambdas_siblings_and_inherited_methods", [this]() {
			bare(R"(
				class Node { int v = 3; }
				int fone(shared_ptr<Node> x, int k) { switch (0) { default: { return x.v + k; } } }
				string ftext(string a, int k) { return a + to_string(k); }
				class Base { int n = 1; int inherited(shared_ptr<Node> x) { switch (0) { default: { return x.v * 10 + n; } } } }
				class Box : Base {
					int inner(shared_ptr<Node> x, int k) { switch (0) { default: { return x.v + k + n; } } }
					int self_arg(shared_ptr<Box> other) { switch (0) { default: { return other.n + 1; } } }
					int run(shared_ptr<Node> x, int count) { switch (0) { default: { int s = 0; for (int i = 0; i < count; ++i) { shared_ptr<Node> o = x; s += inner(o, i); s += inherited(o); s += self_arg(this); s += fone(o, 2); } return s; } } }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					function twice = [](shared_ptr<Node> y, int k) -> int { switch (0) { default: { return y.v * k; } } };
					int s = 0;
					string t = "";
					for (int i = 0; i < 20; ++i) { shared_ptr<Node> o = x; s += fone(o, i); s += twice(o, i); t = ftext("a", 7); s += fone(x, 1); }
					s += b.run(x, 10);
					return to_string(s) + t;
				}
				go();
			)", "1365a7", "functions, a lambda local, siblings, an inherited method, this and constant operands");
		});

		test("a_bare_call_follows_its_name_rebound_inside_a_loop", [this]() {
			bare(R"(
				int one(int k) { return k + 1; }
				int two(int k) { return k + 100; }
				var op = one;
				var maybe = null;
				function go() -> string {
					function local = one;
					int s = 0;
					string out = "";
					for (int i = 0; i < 40; ++i) {
						shared_ptr<int> keep = null;
						s += op(i); s += local(i);
						if (i == 20) { op = two; local = two; }
						try { out += to_string(maybe(i)) + ";"; } catch (e) { out += "x;"; }
						if (i == 2) { maybe = one; }
						if (i == 4) { maybe = null; }
					}
					return to_string(s) + " " + out;
				}
				go();
			)", "5402 x;x;x;4;5;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;x;", "a global and a local rebound mid-loop, a null callee");
		});

		test("a_bare_call_enters_the_reloaded_function_and_method_after_a_reload", [this]() {
			const std::string first = R"(
				class Node { int v = 3; }
				int f(shared_ptr<Node> x, int k) { return x.v + k; }
				class Box { int g(int k) { return k; } int run(shared_ptr<Node> x, int n) { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node> o = x; s += g(i); } return s; } }
			)";
			const std::string second = R"(
				int f(shared_ptr<Node> x, int k) { return x.v * 100 + k; }
				class Box { int g(int k) { return k * 1000; } int run(shared_ptr<Node> x, int n) { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node> o = x; s += g(i); } return s; } }
			)";
			const std::string call = R"(
				function go() -> int { shared_ptr<Node> x = make_shared<Node>(); shared_ptr<Box> b = make_shared<Box>(); int s = 0; for (int i = 0; i < 10; ++i) { shared_ptr<Node> o = x; s += f(o, i); } return s + b.run(x, 10); }
				go();
			)";
			auto reloads = [&](which w) {
				auto e = make_for(w);
				std::string out;
				try {
					e->execute(first);
					out += e->execute(call).to_string() + ";";
					out += e->execute(call).to_string() + ";";
					e->execute(second);
					out += e->execute(call).to_string() + ";";
					out += e->execute(call).to_string() + ";";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string want = "120;120;48045;48045;";
			check_eq(want, reloads(which::interp), "interpreter");
			check_eq(want, reloads(which::vm), "vm");
			check_eq(want, reloads(which::vm), "vm, counted");
			check_eq(want, reloads(which::vm_reference), "vm-reference");
		});

		test("bare_slot_calls_recurse_to_the_depth_limit_and_keep_the_tail_splice", [this]() {
			// depth reads a field, so it forms no frame program and its sibling call takes the head
			bare(R"(
				int down(int n) { if (n == 0) { return 0; } int m = n - 1; return 1 + down(m); }
				int tail(int n, int acc) { if (n == 0) { return acc; } int m = n - 1; int a = acc + 1; return tail(m, a); }
				class R { int zero = 0; int depth(int n) { if (n == 0) { return zero; } int m = n - 1; return 1 + depth(m); } }
				function go() -> string {
					shared_ptr<R> r = make_shared<R>();
					string out = to_string(down(50)) + " " + to_string(r.depth(50)) + " " + to_string(tail(50, 0));
					try { down(1000000); } catch (e) { out += " caught"; }
					try { r.depth(1000000); } catch (e) { out += " caught2"; }
					return out;
				}
				go();
			)", "50 50 50 caught caught2", "recursion and the depth limit");
		});

		test("a_raise_inside_a_bare_slot_call_unwinds_to_its_caller", [this]() {
			bare(R"(
				string log = "";
				class Noisy { int v = 0; Noisy(int k) { v = k; } ~Noisy() { ::log += "d" + to_string(v) + ";"; } }
				int deeper(shared_ptr<Noisy> n, int k) { switch (0) { default: { if (k == 3) { throw "bad" + to_string(k); } return n.v; } } }
				int risky(shared_ptr<Noisy> n, int k) { switch (0) { default: { int r = deeper(n, k); return r + 1; } } }
				class Box {
					int sib(shared_ptr<Noisy> n, int k) { switch (0) { default: { if (k == 4) { throw "sib" + to_string(k); } return n.v; } } }
					int run(int count) { int s = 0; try { for (int i = 0; i < count; ++i) { shared_ptr<Noisy> o = make_shared<Noisy>(i + 10); s += sib(o, i); } } catch (e) { ::log += e + ";"; } return s; }
				}
				function go() {
					int s = 0;
					for (int r = 0; r < 2; ++r) {
						try { for (int i = 0; i < 6; ++i) { shared_ptr<Noisy> o = make_shared<Noisy>(i); s += risky(o, i); log += "i" + to_string(i) + ";"; } } catch (e) { log += e + ";"; }
					}
					shared_ptr<Box> b = make_shared<Box>();
					s += b.run(6);
					log += to_string(s);
				}
				go();
				log;
			)", "i0;d0;i1;d1;i2;d2;d3;bad3;i0;d0;i1;d1;i2;d2;d3;bad3;d10;d11;d12;d13;d14;sib4;58", "a raise through two entered functions and from a sibling");
		});

		test("a_bare_slot_calls_result_feeding_a_compound_through_its_temp_lands_in_the_compounds_slot", [this]() {
			const std::string script = R"(
				class Node { int v = 3; }
				int f(shared_ptr<Node> x, int k) { switch (0) { default: { return x.v + k; } } }
				var fv(shared_ptr<Node> x, int k) { switch (0) { default: { if (k % 2 == 0) { return k; } return k + 0.5; } } }
				int big(shared_ptr<Node> x, int k) { switch (0) { default: { return 9223372036854775000; } } }
				class Box {
					int g(shared_ptr<Node> x, int k) { switch (0) { default: { return k * 3; } } }
					int run(shared_ptr<Node> x, int n) { switch (0) { default: { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node> o = x; s += g(o, i); s -= g(o, 1); s *= 1; } return s; } } }
				}
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					float fl = 0.5;
					var d = 0;
					for (int i = 0; i < 10; ++i) { shared_ptr<Node> o = x; s += f(o, i); s -= f(o, 1); fl += f(o, i); d += fv(o, i); }
					int m = 1;
					for (int i = 1; i < 6; ++i) { shared_ptr<Node> o = x; m *= f(o, i); }
					string out = to_string(s) + " " + to_string(fl) + " " + to_string(d) + " " + to_string(m) + " " + to_string(b.run(x, 10));
					try { int t = 100; for (int i = 0; i < 3; ++i) { shared_ptr<Node> o = x; t += big(o, i); } out += " no"; } catch (e) { out += " caught: " + e; }
					return out;
				}
				go();
			)";
			const std::string want = "35 75.5 47.5 6720 105 caught: Integer overflow in '+='";
			check_eq(want, run(which::interp, script), "interpreter");
			check_eq(want, run(which::vm, script), "vm");
			check_eq(want, run(which::vm_reference, script), "vm-reference");
		});

		test("a_free_function_named_in_a_method_enters_from_its_plan_while_no_member_of_the_receivers_class_takes_the_name", [this]() {
			bare(R"(
				class Node { int v = 3; }
				int helper(shared_ptr<Node> x, int k) { switch (0) { default: { return x.v + k; } } }
				class Box {
					int run(shared_ptr<Node> x, int n) { switch (0) { default: { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node> o = x; s += helper(o, i); } return s; } } }
				}
				class Shadow : Box { int helper(shared_ptr<Node> x, int k) { switch (0) { default: { return 1000; } } } }
				class Field : Box { int helper = 5; }
				function go() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					shared_ptr<Box> s = make_shared<Shadow>();
					string out = "";
					for (int r = 0; r < 3; ++r) { out += to_string(b.run(x, 10)) + " " + to_string(s.run(x, 10)) + " "; }
					try { shared_ptr<Box> f = make_shared<Field>(); out += to_string(f.run(x, 3)); } catch (e) { out += "caught: " + e; }
					return out;
				}
				go();
			)", "75 10000 75 10000 75 10000 caught: Cannot call 'helper': it is an int, not a function", "a base method on its class and on subclasses whose method or field takes the name");
		});

		test("a_polymorphic_sibling_site_enters_each_receiver_class_from_its_row_and_follows_a_reload_of_one", [this]() {
			std::string classes = R"(
				class Node { int v = 3; }
				class Base {
					int n = 1;
					int pick(shared_ptr<Node> x, int k) { return x.v + k; }
					int tag() { return 0; }
					int go(shared_ptr<Node> x, int count) { int s = 0; for (int i = 0; i < count; ++i) { shared_ptr<Node> o = x; s += pick(o, i) * 10 + tag(); } return s; }
				}
			)";
			for (int j = 1; j <= 6; ++j) {
				const std::string n = std::to_string(j);
				classes += "class K" + n + " : Base { int pick(shared_ptr<Node> x, int k) override { return k + " + std::to_string(j * 100) + "; } int tag() override { return " + n + "; } }\n";
			}
			const std::string call = R"(
				function rounds() -> int {
					shared_ptr<Node> x = make_shared<Node>();
					array<shared_ptr<Base>> pool = [make_shared<Base>(), make_shared<K1>(), make_shared<K2>(), make_shared<K3>(), make_shared<K4>(), make_shared<K5>(), make_shared<K6>()];
					int s = 0;
					for (int r = 0; r < 3; ++r) { for (int j = 0; j < pool.size(); ++j) { s += pool[j].go(x, 4) * (j + 1); } }
					return s;
				}
				rounds();
			)";
			const std::string reload = "class K2 : Base { int pick(shared_ptr<Node> x, int k) override { return k + 9000; } int tag() override { return 7; } }\n";
			auto steps = [&](which w) {
				auto e = make_for(w);
				std::string out;
				try {
					out += e->execute(classes + call).to_string() + ";";
					out += e->execute(call).to_string() + ";";
					e->execute(reload);
					out += e->execute(call).to_string() + ";";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string want = "1350744;1350744;4518924;";
			check_eq(want, steps(which::interp), "interpreter");
			check_eq(want, steps(which::vm), "vm");
			check_eq(want, steps(which::vm), "vm, counted");
			check_eq(want, steps(which::vm_reference), "vm-reference");
		});

		test("a_converted_closures_captured_function_enters_through_its_cell", [this]() {
			bare(R"(
				class Node { int v = 0; }
				int one(int k) { return k + 1; }
				int two(int k) { return k + 100; }
				function<int(int)> make_adder(int amount) { return [amount](int x) -> int { return x + amount; }; }
				function<int(int)> compose(function<int(int)> first, function<int(int)> second) { return [first, second](int x) -> int { int a = first(x); return second(a); }; }
				function go() -> string {
					function<int(int)> t = compose(make_adder(1), one);
					function g = one;
					function h = [&g](int x) -> int { return g(x); };
					int s = 0;
					for (int i = 0; i < 20; ++i) { shared_ptr<Node> keep = null; s += t(i); s += h(i); if (i == 10) { g = two; } }
					return to_string(s);
				}
				go();
			)", "1331", "a composed closure's captures and a lambda's by-reference capture rebound mid-loop");
		});

		test("a_function_that_needs_a_frame_environment_runs_through_the_probe_and_its_redefinition_takes_the_head", [this]() {
			const std::string first = R"(
				int z(int k) { int r = k; try { r += 1; } catch (string e) { r = 0; } return r; }
				function go() -> int { int s = 0; for (int i = 0; i < 20; ++i) { shared_ptr<int> keep = null; s += z(i); } return s; }
			)";
			const std::string second = "int z(int k) { return k * 2; }\n";
			auto steps = [&](which w) {
				auto e = make_for(w);
				std::string out;
				try {
					e->execute(first);
					out += e->execute("go();").to_string() + ";";
					e->execute(second);
					out += e->execute("go();").to_string() + ";";
				} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string want = "210;380;";
			check_eq(want, steps(which::interp), "interpreter");
			check_eq(want, steps(which::vm), "vm");
			check_eq(want, steps(which::vm), "vm, counted");
			check_eq(want, steps(which::vm_reference), "vm-reference");
		});

		test("bare_slot_calls_inside_coroutines_and_parallel_bodies", [this]() {
			bare(R"(
				int sq(int k) { return k * k; }
				class Gen {
					int base = 5;
					int add(int k) { return base + k; }
					coroutine int run(int n) { for (int i = 0; i < n; ++i) { int k = i; yield add(k) + sq(k); } }
				}
				coroutine int counter(int n) { for (int i = 0; i < n; ++i) { int k = i; yield sq(k); } }
				function go() -> string {
					shared_ptr<Gen> g = make_shared<Gen>();
					int s = 0;
					for (int r = 0; r < 3; ++r) { for (int v : g.run(6)) { s += v; } for (int v : counter(6)) { s += v; } }
					array<array<int>> rows = [[], [], [], []];
					parallel_for (auto& row : rows) { for (int i = 0; i < 4; ++i) { int k = i; row.push(sq(k)); } }
					return to_string(s) + " " + to_string(rows);
				}
				go();
			)", "465 [[0, 1, 4, 9], [0, 1, 4, 9], [0, 1, 4, 9], [0, 1, 4, 9]]", "coroutine bodies and a parallel body");
		});

		// a program-scope name among a call's arguments (by value or bound to a T&) is read through its load's armed lookup row
		test("slot_calls_take_program_scope_names_as_arguments_and_references", [this]() {
			const std::string script = R"(
				class Rng { int state = 7; int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; } }
				class Node { int v = 3; }
				class Box {
					int n = 0;
					int roll(Rng& r, int k) { return r.next() % 7 + k; }
					int add(int a, string t) { n += a; return n + t.size(); }
					int peek(shared_ptr<Node> x) { return x.v; }
					int bump(int& c) { c += 1; return c; }
				}
				int fbump(int& c, int k) { c += k; return c; }
				Rng rng = Rng();
				int gk = 4;
				string gt = "ab";
				shared_ptr<Node> gn = make_shared<Node>();
				int counter = 0;
				Box box = Box();
				int s = 0;
				for (int i = 0; i < 12; ++i) { s += box.roll(rng, gk); s += box.add(gk, gt); s += box.peek(gn); s += box.bump(counter); s += rng.next() % 5; s += fbump(counter, gk); }
				function go() -> int {
					int t = 0;
					Box b = Box();
					function fl = [](Rng& r, int k) -> int { return r.next() % 3 + k; };
					for (int i = 0; i < 12; ++i) { t += b.roll(rng, gk); t += b.bump(counter); t += rng.next() % 3; t += fl(rng, gk); t += fbump(counter, gk); }
					return t;
				}
				s += go();
				class Holder { Rng own = Rng(); int k = 2; int go(Box& b) { int t = 0; for (int i = 0; i < 6; ++i) { t += b.roll(own, k); t += b.roll(rng, gk); t += own.next() % 4; } return t; } }
				Holder h = Holder();
				s += h.go(box);
				to_string(s) + " " + to_string(counter) + " " + to_string(rng.state) + " " + to_string(h.own.state);
			)";
			const std::string expected = "3634 120 1007755549 1662195227";
			check_eq(expected, run(which::interp, script), "interpreter");
			check_eq(expected, run(which::vm, script), "vm");
			check_eq(expected, run(which::vm_reference, script), "vm-reference");
		});

		test("a_reference_to_a_program_scope_variable_sees_every_write_to_it", [this]() {
			all(R"(
				class Rng { int state = 1; }
				Rng g = Rng();
				int gi = 10;
				void poke() { g.state = 50; gi = 70; }
				class W {
					int via(Rng& r, int& k) { r.state += 1; g.state += 10; k += 1; gi += 100; poke(); return r.state * 1000 + k; }
					int swap(Rng& r) { g = Rng(); g.state = 9; return r.state; }
				}
				int fvia(Rng& r) { g.state = 33; return r.state; }
				W w = W();
				string log = "";
				for (int i = 0; i < 4; ++i) { g = Rng(); gi = i; log += to_string(w.via(g, gi)) + "/" + to_string(g.state) + "/" + to_string(gi) + ";"; log += to_string(w.swap(g)) + "," + to_string(fvia(g)) + ";"; }
				function go() -> string { string t = ""; for (int i = 0; i < 4; ++i) { g = Rng(); gi = i; t += to_string(w.via(g, gi)) + "/" + to_string(gi) + ";" + to_string(fvia(g)) + ";"; } return t; }
				log += go();
				log;
			)", "50070/50/70;9,33;50070/50/70;9,33;50070/50/70;9,33;50070/50/70;9,33;50070/70;33;50070/70;33;50070/70;33;50070/70;33;",
			    "through the reference, through the name, from a function the callee calls, and a new value stored into the variable");
		});

		test("a_program_scope_receiver_its_method_replaces_lives_until_the_method_returns", [this]() {
			all(R"(
				string log = "";
				class Boss { string name = ""; Boss(string n) { name = n; } ~Boss() { ::log += "dtor " + name + ";"; } int hit(int k) { ::boss = make_shared<Boss>("next"); ::log += "after " + name + ";"; return k; } }
				class Val { int v = 0; Val(int a) { v = a; } int set(int k) { ::gv = Val(k * 10); return v; } }
				shared_ptr<Boss> boss = make_shared<Boss>("first");
				Val gv = Val(1);
				int s = 0;
				for (int i = 0; i < 3; ++i) { int k = i; s += boss.hit(k); s += gv.set(k); }
				function go() -> int { int t = 0; for (int i = 0; i < 3; ++i) { int k = i; t += boss.hit(k); t += gv.set(k); } return t; }
				s += go();
				log + to_string(s);
			)", "after first;dtor first;after next;dtor next;after next;dtor next;after next;dtor next;after next;dtor next;after next;dtor next;66",
			    "a handle and a class value the method stores over");
		});

		test("a_compound_over_a_call_lands_in_a_program_scope_variable_and_raises_from_the_compound", [this]() {
			landings(R"(
				class Box { int big(int k) { return k; } float half(int k) { return k * 0.5; } }
				int total = 0;
				float ft = 1.0;
				Box b = Box();
				for (int i = 0; i < 10; ++i) { int k = i; total += b.big(k); total -= b.big(1); ft += b.half(k); ft *= b.big(1); }
				function go() -> int { for (int i = 0; i < 10; ++i) { int k = i; total += b.big(k); ft += b.half(k); } return total; }
				string r = to_string(go()) + " " + to_string(ft);
				int huge = 9223372036854775800;
				try { for (int i = 0; i < 20; ++i) { int k = 1; huge += b.big(k); } } catch (e) { r += " " + e; }
				r + " " + to_string(huge);
			)", "80 46.0 Integer overflow in '+=' 9223372036854775807", "int and float variables, + - *, an overflow");
		});

		test("a_method_bodys_field_and_a_name_past_its_members_as_arguments_by_value_and_by_reference", [this]() {
			all(R"(
				int gk = 2;
				class Box { int n = 1; int twice(int k) { return k * 2; } int bump(int& c) { c += n; return c; } }
				class User {
					int f = 5;
					int go() { int s = 0; Box local = Box(); for (int i = 0; i < 6; ++i) { s += local.twice(f); s += local.twice(gk); s += local.bump(f); s += local.bump(gk); } return s; }
				}
				int free_go(User& u) { int s = 0; Box local = Box(); for (int i = 0; i < 6; ++i) { s += local.twice(gk); s += local.bump(gk); } return s + u.f; }
				User u = User();
				to_string(u.go()) + " " + to_string(u.f) + " " + to_string(gk) + " " + to_string(free_go(u));
			)", "228 11 8 206", "a field and a global from a method's body, a global from a function's");
		});

		test("a_static_field_a_lambda_in_a_method_and_a_static_method_pass_names_the_member_scope_answers", [this]() {
			all(R"(
				int gk = 3;
				class Box { int n = 1; int twice(int k) { return k * 2; } int bump(int& c) { c += n; return c; } }
				class C {
					static int LIMIT = 4;
					int f = 1;
					int go() { Box b = Box(); int s = 0; for (int i = 0; i < 5; ++i) { s += b.twice(LIMIT); s += b.bump(LIMIT); s += b.twice(gk); } return s; }
					int via_lambda() { function g = [this](int m) -> int { Box b = Box(); int s = 0; for (int i = 0; i < m; ++i) { s += b.twice(gk); s += b.bump(gk); s += b.twice(f); } return s; }; return g(5); }
					static int stat() { Box b = Box(); int s = 0; for (int i = 0; i < 5; ++i) { s += b.twice(LIMIT); s += b.bump(gk); } return s; }
				}
				C c = C();
				to_string(c.go()) + " " + to_string(c.via_lambda()) + " " + to_string(C::stat()) + " " + to_string(C::LIMIT) + " " + to_string(gk);
			)", "125 90 145 9 13", "a static field by value and by reference, a global from a lambda in a method and from a static method");
		});

		test("a_program_scope_operand_follows_a_host_redefinition_and_a_reference_keeps_the_cell_it_bound", [this]() {
			for (which w : {which::interp, which::vm, which::vm_reference}) {
				auto e = make_for(w);
				e->add_function("rebind", [eng = e.get()](int k) { eng->add_global("gk", script_value(script_int{k}, eng)); });
				std::string result;
				try {
					result = e->execute(R"(
						class Box { int twice(int k) { return k * 2; } int keep(int& k) { rebind(k + 5); return k; } }
						int gk = 1;
						Box b = Box();
						int s = 0;
						for (int i = 0; i < 6; ++i) { s += b.twice(gk); if (i == 2) { rebind(10); } }
						int r = 0;
						for (int i = 0; i < 4; ++i) { r += b.keep(gk); }
						to_string(s) + " " + to_string(r) + " " + to_string(gk);
					)").to_string();
				} catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				check_eq(std::string("66 70 30"), result, w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference");
			}
		});
	}
};

}

using slot_call_tests = jai::foundry::tests::slot_call_tests;
FOUNDRY_REGISTER(slot_call_tests)
