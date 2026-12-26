// A class value made for an array's push, on the register VM: where the construction runs no code the element is made in the array's own
// buffer, and everything a script can see is what the interpreter shows, which makes an object and copies it in.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

class register_elem_build_tests : public suite {
public:
	register_elem_build_tests() : suite("Register Element Build") {}

	void forge_tests() override {
		test("a_construction_a_push_takes_is_made_in_the_array", [this]() {
			// a constructor's body, its initializer list, an aggregate and a default construction, on a local, a field and a reference. A site's
			// first passes fill it (a called function's first three), so the count is one that only all five sites together reach
			const unsigned long long made = everywhere(R"(
				enum Op { push, add, jump }
				class Body { int x = 0; float w = 1.5; bool on = false; char c = 'k'; Body(int a, float b) { x = a; w = b; on = true; } }
				class Listed { int x; int y; Listed(int x, int y) : x(x), y(y) {} }
				class Mixed { int a = 1; int b = 2; int c = 3; Mixed(int p) : b(7) { a = p; } }
				class Plain { Op op; int a = 4; int b = 5; }
				class Holder { array<Plain> code; void emit(Op op, int a) { code.push(Plain{op, a}); } }
				void add(array<Listed>& to, int i) { to.push(Listed(i, i * 2)); }
				string run(int n) {
					array<Body> bs = []; array<Listed> ls = []; array<Mixed> ms = []; array<Plain> ps = []; array<Plain> qs = []; Holder h;
					for (int i = 0; i < n; ++i) { bs.push(Body(i, 0.5)); add(ls, i); ms.push(Mixed(i)); ps.push(Plain()); qs.push(Plain{}); h.emit(Op::jump, i); }
					string out = "";
					for (int i = 0; i < n; i += 19) {
						out += `${bs[i].x},${bs[i].w},${bs[i].on},${bs[i].c} ${ls[i].x},${ls[i].y} ${ms[i].a},${ms[i].b},${ms[i].c} `;
						out += `${ps[i].op},${ps[i].a},${ps[i].b} ${qs[i].op},${qs[i].a},${qs[i].b} ${h.code[i].op},${h.code[i].a},${h.code[i].b} `;
					}
					return out;
				}
				run(20);
			)", "0,0.5,true,k 0,0 0,7,3 push,4,5 push,4,5 jump,0,5 19,0.5,true,k 19,38 19,7,3 push,4,5 push,4,5 jump,19,5 ");
			check_true(made > 4 * 19, "elements made in place: " + std::to_string(made));
		});

		test("a_push_reads_its_receiver_after_the_construction_and_still_takes_it_in_place", [this]() {
			// a program variable, and members read through this, a parameter and a handle
			const unsigned long long made = everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } }
				class Bag { array<P> ps; }
				class Holder { Bag bag; shared_ptr<Bag> far = make_shared<Bag>(); void own(int i) { this.bag.ps.push(P(i)); } void over(int i) { far->ps.push(P(i)); } }
				array<P> all;
				void named(int i) { all.push(P(i)); }
				void through(Bag& b, int i) { b.ps.push(P(i)); }
				string run(int n) {
					Holder h; Bag b;
					for (int i = 0; i < n; ++i) { h.own(i); h.over(i); named(i); through(b, i); }
					return `${h.bag.ps[n - 1].n} ${h.far->ps[n - 1].n} ${all[n - 1].n} ${b.ps[n - 1].n} ${h.bag.ps.size() + h.far->ps.size() + all.size() + b.ps.size()}`;
				}
				run(20);
			)", "19 19 19 19 80");
			check_true(made > 3 * 19, "elements made in place: " + std::to_string(made));
		});

		test("a_site_finds_its_constructor_again_after_the_program_declares_a_name", [this]() {
			// a constructor that runs no code pushes no frame: its site fills again without one
			const unsigned long long made = everywhere(R"(
				class P { int n = 0; int m = 1; P(int a) { n = a; } }
				string run(int n) {
					array<P> ps = []; int sum = 0;
					for (int i = 0; i < n; ++i) { ps.push(P(i)); }
					for (const P& p : ps) { sum += p.n * p.m; }
					return `${sum}`;
				}
				run(10); run(10);
				int later = 1;
				run(10); run(10); run(10);
				run(10);
			)", "45");
			check_true(made > 4 * 10, "elements made in place: " + std::to_string(made));
		});

		test("a_site_keeps_its_constructor_beside_a_closure_made_each_pass", [this]() {
			const unsigned long long made = everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } }
				int seen(int i) { int q = i; auto look = [&]() -> int { return q; }; q += 1; return look(); }
				string run(int n) {
					array<P> ps = []; int sum = 0;
					for (int i = 0; i < n; ++i) { ps.push(P(i)); sum += seen(i); }
					for (const P& p : ps) { sum += p.n; }
					return `${sum}`;
				}
				run(20);
			)", "400");
			check_true(made >= 15, "elements made in place: " + std::to_string(made));
		});

		test("a_constructor_that_reads_or_changes_the_array_sees_it_without_the_element", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } P(array<P>& from, int a) { n = from.size() * 100 + a; from.push(P(-1)); } }
				array<P> all = [];
				class G { int n = 0; G(int a) { n = all.size() * 10 + a; if (a == 2) { all.clear(); } } }
				string run() {
					array<P> ps = [];
					for (int i = 0; i < 3; ++i) { ps.push(P(ps, i)); all.push(P(i)); }
					array<G> gs = [];
					for (int i = 0; i < 4; ++i) { gs.push(G(i)); }
					string out = "";
					for (const P& p : ps) { out += `${p.n} `; }
					for (const G& g : gs) { out += `${g.n} `; }
					return `${out}${all.size()}`;
				}
				run();
			)", "-1 0 -1 201 -1 402 30 31 32 3 0");
		});

		test("the_arguments_are_evaluated_before_the_array_grows", [this]() {
			everywhere(R"(
				class P { int n = 0; int m = 0; P(int a, int b) { n = a; m = b; } }
				array<P> ps = [];
				int grow(int i) { ps.push(P(50 + i, ps.size())); return ps.size(); }
				string run() {
					for (int i = 0; i < 3; ++i) { ps.push(P(ps.size(), grow(i))); }
					array<P> other = [];
					array<P>& name = other;
					for (int i = 0; i < 2; ++i) { name.push(P(i, i)); }
					array<P> kept = other;
					other.push(P(9, 9));
					string out = "";
					for (const P& p : ps) { out += `${p.n}/${p.m} `; }
					return `${out}${other.size()} ${kept.size()}`;
				}
				run();
			)", "50/0 0/1 51/2 2/3 52/4 4/5 3 2");
		});

		test("an_argument_that_replaces_the_array_leaves_the_push_on_the_first_one", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } }
				class W {
					array<P> ps;
					int swap_out(int i) { array<P> fresh = []; fresh.push(P(100 + i)); ps = fresh; return i; }
					string run() {
						for (int i = 0; i < 3; ++i) { ps.push(P(swap_out(i))); }
						string out = "";
						for (const P& p : ps) { out += `${p.n} `; }
						return out;
					}
				}
				W w;
				string run() { return w.run(); }
				run();
			)", "");
		});

		test("a_constructor_that_throws_leaves_the_array_as_it_was", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { if (a == 1) { throw "no"; } n = a; } }
				class Q { int n = 0; Q(int a) { n = a; } }
				int bad(int i) { if (i == 1) { throw "arg"; } return i; }
				string run() {
					array<P> ps = []; array<Q> qs = []; string out = "";
					for (int i = 0; i < 3; ++i) {
						try { ps.push(P(i)); } catch (e) { out += `${e}@${ps.size()} `; }
						try { qs.push(Q(bad(i))); } catch (e) { out += `${e}@${qs.size()} `; }
					}
					return `${out}${ps.size()} ${ps[1].n} ${qs.size()} ${qs[1].n}`;
				}
				run();
			)", "no@1 arg@1 2 2 2 2");
		});

		test("copies_and_destructors_run_as_often_and_when_they_did", [this]() {
			everywhere(R"(
				string log = "";
				class D { int n = 0; D(int a) { n = a; } ~D() { log += `~${n} `; } }
				class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n + 100; log += `c${o.n} `; } }
				string run() {
					{
						array<D> ds = []; array<C> cs = [];
						for (int i = 0; i < 2; ++i) { ds.push(D(i)); cs.push(C(i)); log += "| "; }
						for (int i = 5; i < 7; ++i) { D d = D(i); ds.push(d); C c = C(i); cs.push(c); log += "/ "; }
						for (const C& c : cs) { log += `${c.n} `; }
						log += "end ";
					}
					return log;
				}
				run();
			)", "");
		});

		test("a_local_pushed_and_named_afterwards_is_its_own_object", [this]() {
			everywhere(R"(
				class P { int n = 0; function<int()> peek() { return [this]() -> int { return this.n; }; } }
				class S { string name; int n = 0; array<int> more = []; }
				string run() {
					array<P> ps = []; array<S> ss = []; string out = "";
					for (int i = 0; i < 3; ++i) {
						P p; p.n = i; auto see = p.peek(); ps.push(p); p.n += 10; out += `${see()} `;
						S s; s.name = `s${i}`; s.more.push(i); S& same = s; ss.push(s); same.name += "!"; same.more.push(7); out += `${s.name}${s.more.size()} `;
						S last; last.name = `l${i}`; last.more.push(i); ss.push(last);
					}
					for (const P& p : ps) { out += `${p.n} `; }
					for (const S& s : ss) { out += `${s.name}${s.more.size()} `; }
					return out;
				}
				run();
			)", "10 s0!2 11 s1!2 12 s2!2 0 1 2 s01 l01 s11 l11 s21 l21 ");
		});

		test("a_derived_object_in_an_array_of_its_base_keeps_its_class", [this]() {
			everywhere(R"(
				class B { int n = 1; B() {} B(int a) { n = a; } string who() { return `B${n}`; } }
				class K : B { int k = 5; K(int a) : super(a) { k = a * 2; } string who() override { return `K${n}/${k}`; } }
				class Lone { int n = 0; Lone(int a) { n = a; } }
				string run() {
					array<B> bs = []; array<Lone> ls = []; string out = "";
					for (int i = 0; i < 3; ++i) { bs.push(B(i)); bs.push(K(i)); bs.push(B()); ls.push(Lone(i)); }
					for (B& b : bs) { out += b.who() + " "; }
					return `${out}${ls[2].n}`;
				}
				run();
			)", "B0 K0/0 B1 B1 K1/2 B1 B2 K2/4 B1 2");
		});

		test("field_defaults_that_call_and_container_and_var_fields", [this]() {
			everywhere(R"(
				int made = 0;
				int next() { return ++made; }
				class N { int id = next(); int n = 0; N(int a) { n = a; } }
				class T { string text; int kind = 0; T(string t, int k) { text = t; kind = k; } }
				class V { var any = null; var other = 2; V(var a) { any = a; } }
				class A { array<int> xs = []; map<string, int> m; A(int a) { xs.push(a); m["k"] = a; } }
				class U { string text; array<int> xs; int n = 3; }
				string run() {
					array<N> ns = []; array<T> ts = []; array<V> vs = []; array<A> as_ = []; array<U> us = []; string out = "";
					for (int i = 0; i < 3; ++i) { ns.push(N(i)); ts.push(T(`t${i}`, i)); vs.push(V(i)); vs.push(V("s")); as_.push(A(i)); us.push(U{`u${i}`, [i, i]}); us.push(U()); }
					as_[0].xs.push(9); us[1].xs.push(8);
					for (const N& x : ns) { out += `${x.id}:${x.n} `; }
					for (const T& x : ts) { out += `${x.text}${x.kind} `; }
					for (const V& x : vs) { out += `${x.any}${x.other} `; }
					for (const A& x : as_) { out += `${x.xs}${x.m["k"]} `; }
					for (const U& x : us) { out += `${x.text}${x.xs}${x.n} `; }
					return out;
				}
				run();
			)", "");
		});

		test("an_argument_of_another_kind_converts_into_the_parameter", [this]() {
			everywhere(R"(
				class F { float f = 0.0; int n = 0; F(float a, int b) { f = a; n = b; } }
				class G { float f = 0.0; int n = 0; }
				string run() {
					array<F> fs = []; array<G> gs = []; string out = "";
					var loose = 3;
					for (int i = 0; i < 3; ++i) { fs.push(F(i, loose)); fs.push(F(0.5, i)); gs.push(G{i, loose}); gs.push(G{0.5, i}); }
					for (const F& x : fs) { out += `${x.f},${x.n} `; }
					for (const G& x : gs) { out += `${x.f},${x.n} `; }
					return out;
				}
				run();
			)", "0.0,3 0.5,0 1.0,3 0.5,1 2.0,3 0.5,2 0.0,3 0.5,0 1.0,3 0.5,1 2.0,3 0.5,2 ");
		});

		test("a_reference_into_the_array_held_across_the_push_follows_its_element", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } int bump(array<P>& all) { for (int i = 0; i < 40; ++i) { all.push(P(i)); n += 1; } return n; } }
				string run() {
					array<P> ps = [];
					ps.push(P(7));
					P& first = ps[0];
					int& field = ps[0].n;
					for (int i = 0; i < 100; ++i) { ps.push(P(i)); first.n += 1; field += 1; }
					int by_method = ps[0].bump(ps);
					return `${ps[0].n} ${first.n} ${field} ${by_method} ${ps.size()}`;
				}
				run();
			)", "247 247 247 247 141");
		});

		test("the_result_of_the_call_and_a_handle_take_the_general_way", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } }
				string run() {
					array<P> ps = []; array<shared_ptr<P>> hs = []; array<var> vs = []; string out = "";
					for (int i = 0; i < 3; ++i) {
						hs.push(make_shared<P>(i)); vs.push(P(i));
						array<P> made = [P(i)]; made.push(P(i + 1)); ps = made;
					}
					return `${ps.size()}${ps[1].n} ${hs[2].n}${hs[2].use_count()} ${vs[2].n}`;
				}
				run();
			)", "23 21 2");
		});

		test("a_class_redefined_between_pushes_makes_its_new_fields", [this]() {
			std::string answers[2];
			for (const bool registers : { false, true }) {
				auto e = make_default_engine();
				e->set_backend(registers ? backend_type::vm : backend_type::interpreter);
				if (registers) { in_registers(*e); }
				e->execute("class P { int n = 0; P(int a) { n = a; } } array<P> ps = []; void fill(int k) { for (int i = 0; i < k; ++i) { ps.push(P(i)); } } fill(4);");
				e->execute("class P { int n = 0; float w = 2.5; P(int a) { n = a * 10; w = 1.5; } }");
				e->execute("fill(3);");
				answers[registers] = e->execute("`${ps.size()} ${ps[3].n} ${ps[3].w} ${ps[6].n} ${ps[6].w}`;").as_string();
			}
			check_eq(answers[0], answers[1], "a push after the redefinition");
			check_true(answers[0].rfind("7 3 ", 0) == 0 && answers[0].ends_with("20 1.5"), "the pushes ran on both classes: " + answers[0]);
		});

		test("an_initializer_list_gives_each_field_the_parameter_it_names", [this]() {
			// names crossed between fields and parameters, a body after the list, a literal, a list that reads a field, a program
			// constant or an expression, and a field the list leaves to its default
			const unsigned long long made = everywhere(R"(
				const int K = 9;
				class Crossed { int a; int b; Crossed(int b, int a) : a(b), b(a) {} }
				class Then { int a; int b = 6; int c; Then(int x, int y) : a(x), c(y) { a = y; } }
				class Fixed { bool on; char c; float w; Fixed(bool b, float f) : on(b), c('z'), w(f) {} }
				class Reads { int a; int b; int k; Reads(int x) : a(x), b(a + 1), k(K) {} }
				class Named { int a; int b; Named(int x) : a(x), b(a) {} }
				string run() {
					array<Crossed> cs = []; array<Then> ts = []; array<Fixed> fs = []; array<Reads> rs = []; array<Named> ns = []; string out = "";
					for (int i = 0; i < 2; ++i) { cs.push(Crossed(i, i + 10)); ts.push(Then(i, i + 20)); fs.push(Fixed(i == 1, 0.5)); rs.push(Reads(i)); ns.push(Named(i + 3)); }
					for (const Crossed& x : cs) { out += `${x.a},${x.b} `; }
					for (const Then& x : ts) { out += `${x.a},${x.b},${x.c} `; }
					for (const Fixed& x : fs) { out += `${x.on},${x.c},${x.w} `; }
					for (const Reads& x : rs) { out += `${x.a},${x.b},${x.k} `; }
					for (const Named& x : ns) { out += `${x.a},${x.b} `; }
					return out;
				}
				run();
			)", "0,10 1,11 20,6,20 21,6,21 false,z,0.5 true,z,0.5 0,1,9 1,2,9 3,3 4,4 ");
			check_true(made >= 3, "the listed constructors' elements are made in place: " + std::to_string(made));   // the second pass of the three that run no code
		});

		test("a_temporary_of_a_class_with_text_moves_in_and_a_held_one_is_copied", [this]() {
			// a construction, a function's result, a conditional's, an element, a local that is named again, a map's value, and a value
			// that left a reference to itself behind
			everywhere(R"(
				class S { string t; int n = 0; S(string a, int b) { t = a; n = b; } }
				class Seen { string t = "s"; int n = 0; Seen(int a, array<shared_ptr<Box>>& to) { n = a; } }
				class Box { int k = 0; }
				class Watch { string t; int n = 0; Watch(int a) { t = "w"; n = a; } function<int()> look() { return [&]() -> int { return n; }; } }
				S make(int i) { S s = S(`m${i}`, i); s.n += 1; return s; }
				string run() {
					array<S> ss = []; array<Watch> ws = []; array<Seen> es = []; array<shared_ptr<Box>> bs = []; string out = "";
					map<int, S> holds; holds[0] = S("h", 1);
					for (int i = 0; i < 2; ++i) {
						ss.push(S(`c${i}`, i)); ss.push(make(i)); ss.push(i == 0 ? S("t", 5) : make(8)); ss.push(ss[0]);
						S local = S("l", i); ss.push(local); local.n = 99; ss.push(holds[0]); holds[0].n += 10;
						Watch w = Watch(i); auto f = w.look(); ws.push(w); w.n += 7; out += `${f()} `;
						es.push(Seen(i, bs));
					}
					ss[3].n = 42;
					for (const S& s : ss) { out += `${s.t}${s.n} `; }
					for (const Watch& w : ws) { out += `${w.t}${w.n} `; }
					for (const Seen& s : es) { out += `${s.t}${s.n} `; }
					return out;
				}
				run();
			)", "");
		});

		test("a_value_of_another_class_raises_as_before", [this]() {
			everywhere(R"(
				class S { string t = "s"; } class O { string t = "o"; }
				class In { int n = 0; In(int a) { n = a; } } class Out { int n = 0; Out(int a) { n = a; } }
				var any(int k) { if (k == 0) { return S(); } if (k == 1) { return O(); } if (k == 2) { return In(3); } return Out(4); }
				string run() {
					array<S> ss = []; array<In> is = []; string out = "";
					for (int i = 0; i < 4; ++i) {
						try { ss.push(any(i)); } catch (e) { out += `[${e}]`; }
						try { is.push(any(i)); } catch (e) { out += `[${e}]`; }
					}
					return `${out} ${ss.size()} ${is.size()}`;
				}
				run();
			)", "");
		});

		test("the_memory_cap_stops_a_loop_of_pushes", [this]() {
			for (const char* body : { "ps.push(P(1, 2));", "ps.push(Q{1, 2});", "P p; p.x = 1; ps.push(p);" }) {
				const bool q = std::string(body).find("Q{") != std::string::npos;
				auto e = make_default_engine();
				e->set_backend(backend_type::vm);
				in_registers(*e);
				e->memory_cap(8 * 1024 * 1024);
				std::string raised;
				try {
					e->execute(std::string("class P { int x = 0; int y = 0; P() {} P(int a, int b) { x = a; y = b; } } class Q { int x = 0; int y = 0; } void run() { array<") + (q ? "Q" : "P") + "> ps = []; while (true) { " + body + " } } run();");
				} catch (const std::exception& error) { raised = error.what(); }
				check_true(raised.find("memory") != std::string::npos, std::string(body) + ": " + raised);
			}
		});

		test("a_parallel_body_builds_its_own_arrays", [this]() {
			everywhere(R"(
				class P { int n = 0; P(int a) { n = a; } }
				int total(int k) { array<P> ps = []; for (int i = 0; i < k; ++i) { ps.push(P(i)); } int sum = 0; for (const P& p : ps) { sum += p.n; } return sum; }
				string run() {
					array<int> ks = []; for (int i = 0; i < 40; ++i) { ks.push(i); }
					auto sums = parallel_transform(ks, [](int k) -> int { return total(k); });
					return `${sums[39]} ${sums[3]} ${total(5)}`;
				}
				run();
			)", "741 3 10");
		});
	}

private:
	static void in_registers(engine& eng) {
		jai::detail::engine_access::register_vm(eng, true);
		jai::detail::engine_access::register_loops(eng, jai::detail::engine_access::loops::never);
	}

	// source's answer on the interpreter (expected, where given), the shipped VM, the register VM, and the register VM with every loop in
	// registers: how many elements that one made in place
	unsigned long long everywhere(const std::string& source, const std::string& expected) {
		auto answer = [&source](engine& eng) -> std::string {
			jai::stdlib::register_all(eng);
			try { return eng.execute(source).as_string(); } catch (const std::exception& error) { return std::string("raised: ") + error.what(); }
		};
		auto oracle = make_default_engine();
		oracle->set_backend(backend_type::interpreter);
		const std::string want = answer(*oracle);
		check_answer(expected, want, "interpreter");
		check_true(want.rfind("raised: ", 0) != 0, "the oracle runs the program: " + want);
		auto plain = make_default_engine();
		plain->set_backend(backend_type::vm);
		check_eq(want, answer(*plain), "vm");
		auto registers = make_default_engine();
		registers->set_backend(backend_type::vm);
		jai::detail::engine_access::register_vm(*registers, true);
		check_eq(want, answer(*registers), "register form");
		auto looped = make_default_engine();
		looped->set_backend(backend_type::vm);
		in_registers(*looped);
		bool translated = false;
		looped->disassembly_sink([&](const std::string& listing, const std::string&) { translated = translated || listing.find("== reg run (") != std::string::npos; });
		check_eq(want, answer(*looped), "loops in registers");
		check_true(translated, "run is in register form");
		return jai::detail::engine_access::cells_counters(*looped).elements_made_in_place;
	}
};

} // namespace jai::foundry::tests

using register_elem_build_tests = jai::foundry::tests::register_elem_build_tests;
FOUNDRY_REGISTER(register_elem_build_tests)
