#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// A base's constructor enters its frame by its own plan, as a constructor without a base does: what it is called with, what it answers as and what
// ends when it throws are the interpreter's
class base_constructor_frame_tests : public suite {
public:
	base_constructor_frame_tests() : suite("Base Constructor Frames") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> made(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		return e;
	}

	static std::string step(engine& e, const std::string& code) {
		try { return e.execute(code).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void agrees(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		for (const auto& [w, name] : std::vector<std::pair<which, std::string>>{{which::interp, "interpreter"}, {which::vm, "vm"}, {which::vm_reference, "vm-reference"}}) {
			auto e = made(w);
			std::string result;
			for (const std::string& code : steps) { result += (result.empty() ? "" : "#") + step(*e, code); }
			check_eq(expected, result, label + ": " + name);
		}
	}

	void forge_tests() override {
		test("a_base_answers_as_itself_while_its_constructor_runs", [this]() {
			agrees({ R"JAI(
				string log = "";
				class A { int a = 1; string n = "a"; A(int k) { a = k; log += `A${k}${who()};`; } string who() { return "A"; } ~A() { log += "~A;"; } }
				class B { int b = 2; B() { log += "B;"; } B(int k, float f = 1.5) { b = k; if (k == 13) { throw "thirteen"; } log += `B${k}${f};`; } ~B() { log += "~B;"; } }
				class C : A { int c = 3; C(int k) : A(k + 1) { c = k; log += `C${who()};`; } string who() override { return "C"; } ~C() { log += "~C;"; } }
				class D : C { int d = 4; D(int k) : C(k * 2) { d = a + c; } string who() override { return "D"; } }
				string run(int k) { log = ""; string r = ""; { C c(k); D d(k); r = `${c.a} ${c.c} ${d.a} ${d.c} ${d.d} ${d.who()}`; } return r + " " + log; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "4 3 7 6 13 D A4A;CC;A7A;CC;~C;~A;~C;~A;", "a base answers as itself while its constructor runs");
		});

		test("two_bases_and_a_second_one_that_throws", [this]() {
			agrees({ R"JAI(
				string log = "";
				class A { int a = 1; string n = "a"; A(int k) { a = k; log += `A${k}${who()};`; } string who() { return "A"; } ~A() { log += "~A;"; } }
				class B { int b = 2; B() { log += "B;"; } B(int k, float f = 1.5) { b = k; if (k == 13) { throw "thirteen"; } log += `B${k}${f};`; } ~B() { log += "~B;"; } }
				class E : A, B { int e = 5; E(int k) : A(k), B(k) { e = a + b; } }
				string run(int k) { log = ""; string r = ""; { E e(k); r = `${e.a} ${e.b} ${e.e}`; } log += "/"; try { E e(13); r += " no throw"; } catch (x) { r += ` caught ${to_string(x)}`; } try { E e(13); } catch (x) { r += " again"; } { E e(k + 1); r += ` ${e.e}`; } return r + " " + log; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "3 3 6 caught thirteen again 8 A3A;B31.5;~B;~A;/A13A;~A;A13A;~A;A4A;B41.5;~B;~A;", "two bases and a second one that throws");
		});

		test("arguments_a_plan_binds_and_arguments_it_leaves", [this]() {
			agrees({ R"JAI(
				string log = "";
				class A { int a = 1; string n = "a"; A(int k) { a = k; log += `A${k}${who()};`; } string who() { return "A"; } ~A() { log += "~A;"; } }
				class B { int b = 2; B() { log += "B;"; } B(int k, float f = 1.5) { b = k; if (k == 13) { throw "thirteen"; } log += `B${k}${f};`; } ~B() { log += "~B;"; } }
				class F : A { float f = 0.0; F(float x) : A(cast<int>(x)) { f = x; } F(int k, string s) : A(k) { n = s; } }
				class G : B { int g = 1; }
				class W : B { W(int k) : B(k, k) {} W(var v, bool two) : B(v) {} }
				class Out { int o = 0; Out(int& into, var& any) { o = into; into += 10; any = "w"; } }
				class P : Out { P(int& x, var& y) : Out(x, y) { x += 1; } P(array<int>& xs, map<string, var>& m) : Out(xs[0], m["k"]) {} }
				class H : A { shared_ptr<A> p; H(shared_ptr<A> q, int k) : A(k) { p = q; } }
				class I { shared_ptr<A> p; I(shared_ptr<A> q) { p = q; } } class J : I { J(shared_ptr<A> q) : I(q) {} J(shared_ptr<H> q, int k) : I(q) {} J() : I(null) {} }
				string run(int k) { log = ""; string r = ""; F f(k + 0.5); F g(k, `s${k}`); G h; r += `${f.a} ${f.f} ${g.n} ${h.b} | `; W w(k); W v(k, true); r += `${w.b} ${v.b} | `;
					int x = k; var y = 1; P p(x, y); array<int> xs = [k]; map<string, var> m; m["k"] = 2; P q(xs, m); r += `${p.o} ${x} ${y} ${q.o} ${xs} ${m} | `;
					shared_ptr<A> one = make_shared<A>(k); J a(one); J b; J c(make_shared<H>(one, k), k); r += `${a.p == one} ${b.p == null} ${c.p.a}`; return r; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "3 3.5 s3 2 | 3 3 | 3 14 w 3 [13] {\"k\": \"w\"} | true true 3", "arguments a plan binds and arguments it leaves");
		});

		test("class_values_and_texts_reach_the_base", [this]() {
			agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float p, float q) { x = p; y = q; } }
				int copies = 0; class K { int k = 1; K() {} K(int n) { k = n; } K(const K& o) { k = o.k; copies += 1; } }
				class S { V at; string name; S(const V& v, string s) : at(v) { name = s; } } class T : S { int t = 0; T(V v, string s, int k) : S(v, s) { t = k; at.x += 1.0; name += "!"; } }
				class L { K held; L(K k) : held(k) {} } class M : L { M(const K& k) : L(k) {} }
				string run(int k) { V v(k, 2.0); string s = `n${k}`; T t(v, s, k); T u(V(7.0, 8.0), "lit", k); K one(k); copies = 0; M m(one); int c = copies; m.held.k += 5; return `${t.at.x} ${t.at.y} ${t.name} ${s} ${v.x} ${u.at.x} ${u.name} | ${one.k} ${m.held.k} ${c}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "4.0 2.0 n3! n3 3.0 8.0 lit! | 3 8 2", "class values and texts reach the base");
		});

		test("a_base_that_constructs_its_own_kind_and_a_handle_to_the_object_made", [this]() {
			agrees({ R"JAI(
				class B { int b = 0; B(int k) { b = k; } } class R : B { int r = 0; R(int k) : B(k) { r = k == 0 ? 0 : R(k - 1).r + 1; } }
				class N : B { shared_ptr<N> next; N(int k) : B(k) { if (k > 0) { next = make_shared<N>(k - 1); } } }
				string run(int k) { R r(k); shared_ptr<N> n = make_shared<N>(k); int depth = 0; shared_ptr<N> at = n; while (at != null) { depth += at.b; at = at.next; } array<R> rs = [R(1), R(2)]; rs.push(R(k)); auto f = [](int q) { R z(q); return z.r; }; return `${r.r} ${depth} ${rs[2].r} ${rs[1].b} ${f(5)}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "3 6 3 2 5", "a base that constructs its own kind and a handle to the object made");
		});

		test("a_parallel_body_makes_derived_objects", [this]() {
			agrees({ R"JAI(
				class B { int b = 0; string n; B(int k) { b = k; n = `n${k}`; } } class C : B { int c = 0; C(int k) : B(k * 2) { c = b + 1; } } class D : C { D(int k) : C(k + 1) {} }
				string run(int k) { array<int> out; out.resize(64); parallel_for (int i = 0; i < 64; ++i) { D d(i); out[i] = d.c + d.n.size(); } return `${out[0]} ${out[3]} ${out[63]}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "5 11 133", "a parallel body makes derived objects");
		});

		test("a_base_that_is_an_instance_of_a_generic_class", [this]() {
			agrees({ R"JAI(
				class Box<T> { T held; int n = 0; Box(T v, int k = 2) { held = v; n = k; } T get() { return held; } }
				class Ints : Box<int> { int twice = 0; Ints(int k) : Box<int>(k) { twice = get() * n; } } class Texts : Box<string> { Texts(string s, int k) : Box<string>(s, k) {} }
				class Lists<T> : Box<array<T>> { Lists(array<T> v) : Box<array<T>>(v, 7) { held.push(v[0]); } }
				string run(int k) { Ints i(k); Texts t(`t${k}`, k); array<int> xs = [k, 1]; Lists<int> l(xs); Lists<string> s(["a"]); return `${i.held} ${i.twice} ${i.n} | ${t.held} ${t.n} | ${l.held} ${l.n} ${xs} | ${s.held}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "3 6 2 | t3 3 | [3, 1, 3] 7 [3, 1] | [\"a\", \"a\"]", "a base that is an instance of a generic class");
		});

		test("what_a_base_that_raises_leaves_to_destroy", [this]() {
			agrees({ R"JAI(
				string log = ""; class Part { int p = 0; Part(int k) { p = k; } ~Part() { log += `~P${p};`; } }
				class A { Part one = Part(1); int a = 0; A(int k) { Part mine(2); if (k == 9) { throw "nine"; } a = k; log += "A;"; } ~A() { log += "~A;"; } }
				class B { Part two = Part(3); B(int k) { if (k == 8) { throw "eight"; } log += "B;"; } ~B() { log += "~B;"; } }
				class C : A, B { Part three = Part(4); int c = 0; C(int k) : A(k), B(k) { log += "C;"; if (k == 7) { throw "seven"; } c = k; } ~C() { log += "~C;"; } }
				class D : C { Part four = Part(5); D(int k) : C(k) { log += "D;"; } ~D() { log += "~D;"; } }
				string one(int k) { log = ""; try { D d(k); log += "made;"; } catch (e) { log += "caught " + to_string(e) + ";"; } return log; }
				string run(int k) { string r = ""; for (int i = 9; i > 5; --i) { r += one(i) + " | "; } r += one(k); try { Part p(6); shared_ptr<D> h = make_shared<D>(9); } catch (e) { } return r + " | " + log; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "~P2;~P1;caught nine; | A;~P2;~P3;~A;~P1;caught eight; | A;~P2;B;C;~P4;~B;~P3;~A;~P1;caught seven; | A;~P2;B;C;D;made;~D;~P5;~C;~P4;~B;~P3;~A;~P1; | A;~P2;B;C;D;made;~D;~P5;~C;~P4;~B;~P3;~A;~P1; | A;~P2;B;C;D;made;~D;~P5;~C;~P4;~B;~P3;~A;~P1;~P2;~P1;~P6;", "what a base that raises leaves to destroy");
		});

		test("a_class_value_taken_by_value_is_the_bases_own", [this]() {
			agrees({ R"JAI(
				class V { float x = 0.0; string s = "v"; array<int> xs; } class S { V at; int sum = 0; S(V v, int k = 1) { v.x += k; v.xs.push(k); at = v; sum = v.xs.size(); } } class T : S { T(V v) : S(v) { v.x = 50.0; at.s += "!"; } }
				class U : S { U(V& v) : S(v, 4) { v.x = 60.0; } } V make(float f) { V v; v.x = f; return v; } class W : S { W(float f) : S(make(f)) {} }
				string run(int k) { V v; v.x = k; v.xs = [9]; T t(v); string a = `${t.at.x} ${t.at.s} ${t.at.xs} ${t.sum} ${v.x} ${v.s} ${v.xs}`; U u(v); W w(5.0); return `${a} | ${u.at.x} ${u.at.xs} ${v.x} ${v.xs} | ${w.at.x} ${w.at.xs}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "4.0 v! [9, 1] 2 3.0 v [9] | 7.0 [9, 4] 60.0 [9] | 6.0 [1]", "a class value taken by value is the bases own");
		});

		test("defaults_that_read_and_run_code_in_a_base", [this]() {
			agrees({ R"JAI(
				int calls = 0; int next() { calls += 1; return calls; } class B { int b = 0; string s; B(int k, int more = next(), string t = `d${calls}`) { b = k + more; s = t; } } class C : B { C(int k) : B(k) {} C(int k, int m) : B(k, m) {} C(int k, int m, string t) : B(k, m, t) {} }
				string run(int k) { calls = 0; C a(k); C b(k, 5); C c(k, 6, "x"); C d(k); return `${a.b} ${a.s} ${b.b} ${b.s} ${c.b} ${c.s} ${d.b} ${calls}`; }
				string all() { string last; for (int i = 0; i < 40; ++i) { string now = run(3); if (i > 0 && now != last) { return `pass ${i}: ${now} after ${last}`; } last = now; } return last; }
				all();
			)JAI" },
			       "4 d1 8 d1 9 x 5 2", "defaults that read and run code in a base");
		});

		test("a_reload_of_the_base_between_two_constructions", [this]() {
			agrees({ R"JAI(
				[[warn_mode]];
				class B { int b = 1; B(int k) { b = k; } }
				class C : B { int c = 0; C(int k) : B(k) { c = b + 1; } }
				string run() { int t = 0; for (int i = 0; i < 20; ++i) { C c(i); t += c.c; } C d(3); return `${t} ${d}`; }
				run();
			)JAI", "[[warn_mode]]; class B { int extra = 7; int b = 1; B(int k) { b = k * 10; } } run();", "[[warn_mode]]; class B { int b = 1; B(int k, int j = 2) { b = k + j; } } run();",
			         "[[warn_mode]]; class B { int b = 6; } class C : B { int c = 0; C(int k) { c = b + k; } } run();" },
			       "210 C{b: 3, c: 4}#1920 C{extra: 7, b: 30, c: 31}#250 C{b: 5, c: 6}#310 C{b: 6, c: 9}", "a base declared again");
		});

		test("a_chain_of_constructors_past_the_call_depth_raises_and_the_engine_goes_on", [this]() {
			for (const which w : {which::interp, which::vm}) {
				auto e = made(w);
				step(*e, "class B { int b = 0; B(int k) { b = k; } } class C : B { int c = 0; C(int k) : B(k) { c = k == 0 ? 0 : C(k - 1).c + 1; } } class E : B { E(int k) : B(E(k + 1).b) {} }");
				check_eq(std::string("50"), step(*e, "C c(50); c.c;"));
				check_true(step(*e, "E x(1); x.b;").rfind("throw:", 0) == 0, "a base argument that constructs without end raises");
				check_eq(std::string("20"), step(*e, "C c2(20); c2.c;"));
				e->execution_step_budget(3000);
				check_true(step(*e, "int t = 0; while (true) { C c3(1); t += c3.c; } t;").rfind("throw:", 0) == 0, "the budget stops a loop of constructions");
				e->execution_step_budget(0);
				check_eq(std::string("7"), step(*e, "C c4(7); c4.b;"));
			}
		});
	}
};
}

using base_constructor_frame_tests = jai::foundry::tests::base_constructor_frame_tests;
FOUNDRY_REGISTER(base_constructor_frame_tests)
