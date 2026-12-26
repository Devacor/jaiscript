#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// A class value stored into a field, a local or through a reference is assigned field by field where it stands; what runs script, and a pair of two classes,
// keeps the general assignment. Every program leaves the same text on each form
class class_value_store_tests : public suite {
public:
	class_value_store_tests() : suite("Class Value Stores") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (miss_every && engine::miss_injection_available()) { e->cells_miss_every(miss_every); }
		stdlib::register_all(*e);
		e->execute("string text = \"\"; void out(var s) { text += `${s}\\n`; }");
		std::string result;
		for (const std::string& step : steps) {
			try { e->execute(step); } catch (const std::exception& ex) { result += std::string(ex.what()).substr(0, std::string(ex.what()).find('\n')) + "\n"; }
		}
		return result + e->execute("text").to_string();
	}

	void agrees(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, steps), label + ": interpreter");
		check_eq(expected, run(which::vm, steps), label + ": vm");
		check_eq(expected, run(which::vm, steps, 2), label + ": vm, every second row missed");
		check_eq(expected, run(which::vm_reference, steps), label + ": vm-reference");
	}

	void forge_tests() override {
		test("every_spelling_of_the_store_copies_the_value_and_keeps_the_object", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; float y = 0.0; string s = "-"; V() {} V(int a) { x = a; y = a * 0.5; s = `v${a}`; } string show() { return `${x}/${y}/${s}`; } }
				class B { V at; V to; int n = 0;
					void bare(const V& a) { at = a; } void through(const V& a) { this.at = a; } void own() { at = to; } void temp(int k) { at = V(k); } void elem(const array<V>& xs, int k) { at = xs[k]; }
					void held(shared_ptr<V> p) { at = p; } void self() { at = at; } void back() { to = at; } }
				V made(int k) { V v(k); v.s = "made"; return v; }
				V top;
				string run() { string r = ""; B b; array<B> bs = [B(), B()]; V a(1); V l; V& rl = l; V& rf = b.at; int& rx = b.at.x; array<V> xs = [V(20), V(21)]; auto p = make_shared<V>(30); map<string, V> m;
					for (int i = 0; i < 4; ++i) {
						a.x = i; a.s = `a${i}`;
						b.bare(a); r += b.at.show() + ` ${rf.x} ${rx};`; a.x += 100; b.at.y = 9.5; r += `${a.show()};`;
						b.through(a); r += b.at.show() + ` ${rf.x} ${rx};`; b.to.x = i + 40; b.own(); r += b.at.show() + ";"; b.temp(i); r += b.at.show() + ` ${rx};`; b.elem(xs, i & 1); xs[i & 1].x += 1; r += b.at.show() + ";";
						b.held(p); p.x += 1; r += b.at.show() + ";"; b.self(); b.back(); r += b.to.show() + ";";
						b.at = a; a.s += "!"; r += b.at.show() + ` ${rf.x} ${rx};`; b.at = made(i); r += b.at.show() + ";"; b.at = b.at; b.at = xs[i & 1]; r += b.at.show() + ";"; b.at = p; r += rf.show() + ";";
						bs[i & 1].at = a; bs[i & 1].to = bs[i & 1].at; bs[i & 1].at.x = 7; r += `${bs[i & 1].at.show()} ${bs[i & 1].to.show()};`; bs[i & 1].at = made(i); r += bs[i & 1].at.show() + ";";
						l = a; a.y += 1.0; r += `${l.show()} ${rl.show()};`; rl = b.at; l.x += 1; r += `${l.show()} ${b.at.show()};`; l = made(i); r += rl.show() + ";"; l = l; rl = l; r += l.show() + ";";
						top = a; a.x = 5; r += top.show() + ";"; m["k"] = a; m["k"] = top; r += m["k"].show() + "\n";
					} return r; }
				out(run());
			)JAI" },
			       "0/0.5/a0 0 0;100/0.5/a0;100/0.5/a0 100 100;40/0.0/-;0/0.0/v0 0;20/10.0/v20;30/15.0/v30;30/15.0/v30;100/0.5/a0 100 100;0/0.0/made;21/10.0/v20;31/15.0/v30;7/0.5/a0! 100/0.5/a0!;0/0.0/made;100/0.5/a0! 100/0.5/a0!;32/15.0/v30 31/15.0/v30;0/0.0/made;0/0.0/made;100/1.5/a0!;100/1.5/a0!\n"
			       "1/1.5/a1 1 1;101/1.5/a1;101/1.5/a1 101 101;41/15.0/v30;1/0.5/v1 1;21/10.5/v21;31/15.0/v30;31/15.0/v30;101/1.5/a1 101 101;1/0.5/made;22/10.5/v21;32/15.0/v30;7/1.5/a1! 101/1.5/a1!;1/0.5/made;101/1.5/a1! 101/1.5/a1!;33/15.0/v30 32/15.0/v30;1/0.5/made;1/0.5/made;101/2.5/a1!;101/2.5/a1!\n"
			       "2/2.5/a2 2 2;102/2.5/a2;102/2.5/a2 102 102;42/15.0/v30;2/1.0/v2 2;21/10.0/v20;32/15.0/v30;32/15.0/v30;102/2.5/a2 102 102;2/1.0/made;22/10.0/v20;33/15.0/v30;7/2.5/a2! 102/2.5/a2!;2/1.0/made;102/2.5/a2! 102/2.5/a2!;34/15.0/v30 33/15.0/v30;2/1.0/made;2/1.0/made;102/3.5/a2!;102/3.5/a2!\n"
			       "3/3.5/a3 3 3;103/3.5/a3;103/3.5/a3 103 103;43/15.0/v30;3/1.5/v3 3;22/10.5/v21;33/15.0/v30;33/15.0/v30;103/3.5/a3 103 103;3/1.5/made;23/10.5/v21;34/15.0/v30;7/3.5/a3! 103/3.5/a3!;3/1.5/made;103/3.5/a3! 103/3.5/a3!;35/15.0/v30 34/15.0/v30;3/1.5/made;3/1.5/made;103/4.5/a3!;103/4.5/a3!\n"
			       "\n", "every spelling of the store copies the value and keeps the object");
		});

		test("a_value_that_holds_class_values_is_assigned_part_by_part", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; float y = 0.0; string s = "-"; V() {} V(int a) { x = a; y = a * 0.5; s = `v${a}`; } string show() { return `${x}/${y}/${s}`; } }
				class R { V from; int n = 0; V way; R() {} R(int k) : from(k), n(k), way(k + 1) {} string show() { return `(${from.show()} ${n} ${way.show()})`; } }
				class T { R r; string name = "t"; R q; void put(const R& a) { r = a; } void swap() { R h = r; r = q; q = h; } }
				string run() { string r = ""; T t; T u; R a(3); R l; V& rv = t.r.way; int& ry = t.r.from.x; array<T> ts = [T(), T()];
					for (int i = 0; i < 4; ++i) { a.n = i; a.way.s = `w${i}`; a.from.x = i * 3;
						t.put(a); a.from.x += 50; r += `${t.r.show()} ${rv.show()} ${ry};`; t.q = R(i + 7); t.swap(); r += `${t.r.show()} ${t.q.show()} ${rv.show()} ${ry};`;
						u = t; t.r.way.x = -1; r += `${u.r.show()} ${u.name};`; l = u.q; u.q.n = 99; r += l.show() + ";"; u.r = u.r; u = u; ts[i & 1] = u; ts[i & 1].r = l; ts[1 - (i & 1)].q = ts[i & 1].q; r += `${ts[0].q.show()} ${ts[1].r.show()}\n`;
					} return r; }
				out(run());
			)JAI" },
			       "(0/1.5/v3 0 4/2.0/w0) 4/2.0/w0 0;(7/3.5/v7 7 8/4.0/v8) (0/1.5/v3 0 4/2.0/w0) 8/4.0/v8 7;(7/3.5/v7 7 8/4.0/v8) t;(0/1.5/v3 0 4/2.0/w0);(0/1.5/v3 99 4/2.0/w0) (0/0.0/- 0 0/0.0/-)\n"
			       "(3/1.5/v3 1 4/2.0/w1) 4/2.0/w1 3;(8/4.0/v8 8 9/4.5/v9) (3/1.5/v3 1 4/2.0/w1) 9/4.5/v9 8;(8/4.0/v8 8 9/4.5/v9) t;(3/1.5/v3 1 4/2.0/w1);(3/1.5/v3 99 4/2.0/w1) (3/1.5/v3 1 4/2.0/w1)\n"
			       "(6/1.5/v3 2 4/2.0/w2) 4/2.0/w2 6;(9/4.5/v9 9 10/5.0/v10) (6/1.5/v3 2 4/2.0/w2) 10/5.0/v10 9;(9/4.5/v9 9 10/5.0/v10) t;(6/1.5/v3 2 4/2.0/w2);(6/1.5/v3 99 4/2.0/w2) (3/1.5/v3 1 4/2.0/w1)\n"
			       "(9/1.5/v3 3 4/2.0/w3) 4/2.0/w3 9;(10/5.0/v10 10 11/5.5/v11) (9/1.5/v3 3 4/2.0/w3) 11/5.5/v11 10;(10/5.0/v10 10 11/5.5/v11) t;(9/1.5/v3 3 4/2.0/w3);(9/1.5/v3 99 4/2.0/w3) (9/1.5/v3 3 4/2.0/w3)\n"
			       "\n", "a value that holds class values is assigned part by part");
		});

		test("a_value_that_is_a_part_of_its_target", [this]() {
			agrees({ R"JAI(
				class P { int v = 0; P() {} P(int a) { v = a; } }
				class C { int k = 0; P p; P q; C() {} C(int a) : k(a), p(a + 1), q(a + 2) {} }
				class D : P { C c; D(int a) : c(a) { v = a + 5; } }
				class N { int v = 0; var next; N() {} N(int a) { v = a; } }
				void run() { for (int i = 0; i < 3; ++i) { C x(1); x.p = D(10); x.q = D(20); out(`${x.k} ${x.p.v} ${x.q.v}`); D& d = dynamic_cast<D&>(x.p); d.c.p.v = 77; x = d.c; out(`${x.k} ${x.p.v} ${x.q.v}`);
					N n(1); n.next = N(2); n.next.next = N(3); n = n.next; out(`${n.v} ${n.next.v}`); n = n.next; out(`${n.v} ${n.next == null}`); } }
				run();
			)JAI" },
			       "1 15 25\n"
			       "10 77 12\n"
			       "2 3\n"
			       "3 true\n"
			       "1 15 25\n"
			       "10 77 12\n"
			       "2 3\n"
			       "3 true\n"
			       "1 15 25\n"
			       "10 77 12\n"
			       "2 3\n"
			       "3 true\n", "a value that is a part of its target");
		});

		test("operator_equals_a_copy_constructor_and_a_destructor_run_as_they_did", [this]() {
			agrees({ R"JAI(
				string log = "";
				class O { int x = 0; O() {} O(int a) { x = a; } void operator=(const O& o) { x = o.x + 100; log += `=${o.x};`; } }
				class Y { int x = 0; Y() {} Y(int a) { x = a; } Y(const Y& o) { x = o.x + 1; log += `c${o.x};`; } }
				class G { int x = 0; G() {} G(int a) { x = a; } ~G() { log += `~${x};`; } }
				class H { O o; Y y; G g; int n = 0; void all(const O& a, const Y& b, const G& c) { o = a; y = b; g = c; n += 1; } void temps(int k) { o = O(k); y = Y(k); g = G(k); } }
				class W { H h; int m = 0; }
				void run() { H h; O o(1); Y y(2); G g(3); H l; W w; W u;
					for (int i = 0; i < 3; ++i) { h.all(o, y, g); h.o = o; h.y = y; h.g = g; out(`${h.o.x} ${h.y.x} ${h.g.x} ${log}`); log = ""; h.temps(i + 10); out(`${h.o.x} ${h.y.x} ${h.g.x} ${log}`); log = ""; h.o = O(4); h.y = Y(5); h.g = G(6); out(log); log = "";
						l = h; out(`${l.o.x} ${l.y.x} ${l.g.x} ${log}`); log = ""; w.h = l; u = w; out(`${u.h.o.x} ${u.h.y.x} ${u.h.g.x} ${log}`); log = ""; } }
				run(); out(log);
			)JAI" },
			       "101 2 3 =1;=1;\n"
			       "110 10 10 =10;~10;\n"
			       "=4;~6;\n"
			       "204 5 6 =104;\n"
			       "404 5 6 =204;=304;\n"
			       "101 2 3 =1;=1;\n"
			       "111 11 11 =11;~11;\n"
			       "=4;~6;\n"
			       "204 5 6 =104;\n"
			       "404 5 6 =204;=304;\n"
			       "101 2 3 =1;=1;\n"
			       "112 12 12 =12;~12;\n"
			       "=4;~6;\n"
			       "204 5 6 =104;\n"
			       "404 5 6 =204;=304;\n"
			       "~6;~6;~6;~3;~6;\n", "operator equals a copy constructor and a destructor run as they did");
		});

		test("a_handle_let_go_by_the_store_or_by_the_value_behind_it_ends_its_object_there", [this]() {
			agrees({ R"JAI(
				string log = "";
				class G { int x = 0; G(int a) { x = a; } ~G() { log += `~${x};`; string pad = ""; for (int i = 0; i < 40; ++i) { pad += "x"; } log += `${pad.size()}`; } }
				class S { shared_ptr<G> g; int n = 0; S() {} S(int a) : g(make_shared<G>(a)), n(a) {} }
				class B { S s; S t; void take(int k) { s = S(k); log += "|"; } void copy(const S& a) { s = a; log += "|"; } }
				void run() { B b; S l; S keep(50); array<B> bs = [B(), B()]; for (int i = 0; i < 4; ++i) { b.take(i); log += "a"; b.copy(keep); log += "b"; b.s = S(i + 10); log += "c"; b.s = S(i + 20); log += "d"; bs[i & 1].s = S(i + 30); log += "e"; l = S(i + 40); log += "f"; l = keep; b.t = l; b.s = b.t; log += "g"; out(`${b.s.n} ${b.t.g.x} ${l.g.use_count()} ${log}`); log = ""; } }
				run(); out(log);
			)JAI" },
			       "50 50 4 |a~0;40|bc~10;40def~40;40~20;40g\n"
			       "50 50 4 |a~1;40|bc~11;40def~41;40~21;40g\n"
			       "50 50 4 |a~2;40|bc~12;40d~30;40ef~42;40~22;40g\n"
			       "50 50 4 |a~3;40|bc~13;40d~31;40ef~43;40~23;40g\n"
			       "~33;40~32;40~50;40\n", "a handle let go by the store or by the value behind it ends its object there");
		});

		test("containers_and_functions_behind_a_class_value_are_copied", [this]() {
			agrees({ R"JAI(
				class P { int v = 0; P() {} P(int a) { v = a; } }
				class K { P p; array<int> xs; map<string, int> m; var any; function<int(int)> f; array<array<int>> rows; int n = 0; K() {} K(int a) { xs = [a, a + 1]; m = {"a": a}; any = [a]; f = [=](int q) { return q + a; }; rows = [[a]]; n = a; p = P(a); } string show() { return `${p.v} ${xs} ${m} ${any} ${f ? f(1) : -1} ${rows} ${n}`; } }
				class B { K k; void put(const K& a) { k = a; } }
				void run() { B b; K a(1); K l; for (int i = 0; i < 3; ++i) { b.put(a); a.xs.push(i); a.m["b"] = i; a.any.push(i); a.rows[0].push(i); out(b.k.show()); b.k = a; b.k.xs[0] = 9; out(a.show()); l = b.k; l.rows[0][0] = 8; out(`${b.k.show()} ${l.show()}`); b.k = K(i + 5); out(b.k.show()); l = K(i); out(l.show()); } }
				run();
			)JAI" },
			       "1 [1, 2] {\"a\": 1} [1] 2 [[1]] 1\n"
			       "1 [1, 2, 0] {\"a\": 1, \"b\": 0} [1, 0] 2 [[1, 0]] 1\n"
			       "1 [9, 2, 0] {\"a\": 1, \"b\": 0} [1, 0] 2 [[1, 0]] 1 1 [9, 2, 0] {\"a\": 1, \"b\": 0} [1, 0] 2 [[8, 0]] 1\n"
			       "5 [5, 6] {\"a\": 5} [5] 6 [[5]] 5\n"
			       "0 [0, 1] {\"a\": 0} [0] 1 [[0]] 0\n"
			       "1 [1, 2, 0] {\"a\": 1, \"b\": 0} [1, 0] 2 [[1, 0]] 1\n"
			       "1 [1, 2, 0, 1] {\"a\": 1, \"b\": 1} [1, 0, 1] 2 [[1, 0, 1]] 1\n"
			       "1 [9, 2, 0, 1] {\"a\": 1, \"b\": 1} [1, 0, 1] 2 [[1, 0, 1]] 1 1 [9, 2, 0, 1] {\"a\": 1, \"b\": 1} [1, 0, 1] 2 [[8, 0, 1]] 1\n"
			       "6 [6, 7] {\"a\": 6} [6] 7 [[6]] 6\n"
			       "1 [1, 2] {\"a\": 1} [1] 2 [[1]] 1\n"
			       "1 [1, 2, 0, 1] {\"a\": 1, \"b\": 1} [1, 0, 1] 2 [[1, 0, 1]] 1\n"
			       "1 [1, 2, 0, 1, 2] {\"a\": 1, \"b\": 2} [1, 0, 1, 2] 2 [[1, 0, 1, 2]] 1\n"
			       "1 [9, 2, 0, 1, 2] {\"a\": 1, \"b\": 2} [1, 0, 1, 2] 2 [[1, 0, 1, 2]] 1 1 [9, 2, 0, 1, 2] {\"a\": 1, \"b\": 2} [1, 0, 1, 2] 2 [[8, 0, 1, 2]] 1\n"
			       "7 [7, 8] {\"a\": 7} [7] 8 [[7]] 7\n"
			       "2 [2, 3] {\"a\": 2} [2] 3 [[2]] 2\n", "containers and functions behind a class value are copied");
		});

		test("a_subclass_into_a_base_field_and_back", [this]() {
			agrees({ R"JAI(
				class A { int a = 1; string name() { return `A${a}`; } } class S : A { int s = 2; string name() override { return `S${a}${s}`; } } class Z : S { int z = 3; string name() override { return `Z${a}${s}${z}`; } }
				class B { A at; A to; void put(const A& v) { at = v; } }
				void run() { B b; A a; S s; Z z; A l; for (int i = 0; i < 4; ++i) { a.a = i; s.a = i + 10; s.s = i; z.z = i + 20; b.put(a); string r = b.at.name(); b.put(s); r += b.at.name(); b.put(s); r += b.at.name(); b.at = z; r += b.at.name(); b.at = z; r += b.at.name(); b.at = a; r += b.at.name(); l = s; r += l.name(); l = s; r += l.name(); l = a; r += l.name(); b.to = s; b.at = b.to; b.at = b.to; r += b.at.name(); out(r); } }
				run();
			)JAI" },
			       "A0S100S100Z1220Z1220A0S100S100A0S100\n"
			       "A1S111S111Z1221Z1221A1S111S111A1S111\n"
			       "A2S122S122Z1222Z1222A2S122S122A2S122\n"
			       "A3S133S133Z1223Z1223A3S133S133A3S133\n", "a subclass into a base field and back");
		});

		test("a_var_field_and_an_auto_field", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; float y = 0.0; string s = "-"; V() {} V(int a) { x = a; y = a * 0.5; s = `v${a}`; } string show() { return `${x}/${y}/${s}`; } }
				class B { var any; auto held = V(4); var none; void put(const V& a) { any = a; held = a; none = a; } }
				void run() { B b; V a(1); var l = V(2); for (int i = 0; i < 4; ++i) { a.x = i; b.put(a); a.x += 10; out(`${b.any.x} ${b.held.x} ${b.none.x}`); b.any = a; b.held = a; auto& r = b.any; b.any = V(i + 60); out(`${b.any.x} ${b.held.x} ${r.x}`); l = a; a.x += 1; out(l.x); l = V(i); l = a; out(l.x); b.any = i; b.none = "t"; } }
				run();
			)JAI" },
			       "0 0 0\n"
			       "60 10 60\n"
			       "10\n"
			       "11\n"
			       "1 1 1\n"
			       "61 11 61\n"
			       "11\n"
			       "12\n"
			       "2 2 2\n"
			       "62 12 62\n"
			       "12\n"
			       "13\n"
			       "3 3 3\n"
			       "63 13 63\n"
			       "13\n"
			       "14\n", "a var field and an auto field");
		});

		// the type the field is declared decides, not the class of what it holds: a var takes the new object, where a D is assigned
		test("a_var_field_takes_a_new_object_and_ends_the_one_it_held", [this]() {
			agrees({ R"JAI(string log = "";
class D { int n = 0; D(int i) { n = i; } ~D() { log += `~${n} `; } string to_string() { return `D${n}`; } }
class E : D { int m = 5; E(int i) : D(i) { m = i + 100; } ~E() { log += "~E "; } string to_string() override { return `E${n}`; } }
class H { var b = 0; D d = D(5); auto a = D(6); void put(const var& v) { b = v; } void temp(int i) { b = D(i); } void sub(int i) { b = E(i); } void typed(const D& v) { b = v; } void own(int i) { d = D(i); } void fixed(int i) { a = D(i); }
	void by_this(int i) { this.b = D(i); } void from_field() { b = d; } void in_lambda(int i) { auto f = [this, i]() { b = D(i); }; f(); } void loop(int i) { for (int q = 0; q < 2; ++q) { b = D(i + q); } } }
class S : H { void inherited(int i) { b = D(i); } }
class G<T> { T b; G(const T& v) : b(v) { } void put(const T& v) { b = v; } }
D named(77);
void step(string name, H& h, function<void(int)> f) { log = ""; string all = ""; for (int i = 10; i < 18; ++i) { f(i); log += `${h.b}; `; if (i < 13) { all += log; } log = ""; } out(name + ": " + all); }
void run() {
	H h; S s; H& r = h;
	step("a temporary", h, [&](int i) { r.temp(i); }); step("a named object", h, [&](int i) { r.put(named); }); step("a subclass", h, [&](int i) { r.sub(i); }); step("back to its base", h, [&](int i) { r.temp(i); });
	step("a const D&", h, [&](int i) { r.typed(named); }); step("this.b", h, [&](int i) { r.by_this(i); }); step("a field", h, [&](int i) { r.from_field(); }); step("a lambda", h, [&](int i) { r.in_lambda(i); }); step("a loop", h, [&](int i) { r.loop(i); });
	step("inherited", s, [&](int i) { s.inherited(i); }); step("a field declared D", h, [&](int i) { r.own(i); }); step("an auto field", h, [&](int i) { r.fixed(i); });
	r.temp(1); var& held = r.b; var copy = r.b; log = ""; r.temp(2); r.temp(3); out(`others: ${held} ${copy} ${log}`);
	G<var> gv(D(1)); G<D> gd(D(1)); log = ""; for (int i = 10; i < 13; ++i) { gv.put(D(i)); log += "; "; } out("G<var>: " + log); log = ""; for (int i = 10; i < 13; ++i) { gd.put(D(i)); log += "; "; } out("G<D>: " + log);
}
run();)JAI" },
			       "a temporary: D10; ~10 D11; ~11 D12; \n"
			       "a named object: ~17 D77; ~77 D77; ~77 D77; \n"
			       "a subclass: ~77 E10; ~E ~10 E11; ~E ~11 E12; \n"
			       "back to its base: ~E ~17 D10; ~10 D11; ~11 D12; \n"
			       "a const D&: ~17 D77; ~77 D77; ~77 D77; \n"
			       "this.b: ~77 D10; ~10 D11; ~11 D12; \n"
			       "a field: ~17 D5; ~5 D5; ~5 D5; \n"
			       "a lambda: ~5 D10; ~10 D11; ~11 D12; \n"
			       "a loop: ~17 ~10 D11; ~11 ~11 D12; ~12 ~12 D13; \n"
			       "inherited: D10; ~10 D11; ~11 D12; \n"
			       "a field declared D: ~10 D18; ~11 D18; ~12 D18; \n"
			       "an auto field: ~10 D18; ~11 D18; ~12 D18; \n"
			       "others: D3 D1 ~1 ~2 \n"
			       "G<var>: ~1 ~10 ; ~10 ~11 ; ~11 ~12 ; \n"
			       "G<D>: ~10 ; ~11 ; ~12 ; \n", "a var field over an object");
		});

		// each time, whichever way the store is written: the object stays, and a class with an operator= is asked
		test("a_class_value_into_a_var_field_that_holds_a_handle_is_the_handles_objects", [this]() {
			agrees({ R"JAI(string log = "";
class D { int n = 0; D(int i) { n = i; } ~D() { log += `~${n} `; } string to_string() { return `D${n}`; } }
class A { int n = 0; A(int i) { n = i; } A& operator=(const A& o) { log += "= "; n = o.n; return this; } string to_string() { return `A${n}`; } }
class H { var b = 0; void hold(const var& v) { b = v; } void temp(int i) { b = D(i); } void assign(int i) { b = A(i); } void text() { b = "text"; } void point(shared_ptr<D> p) { b = p; } void by_this(int i) { this.b = D(i); }
	string used(int i) { var x = (b = D(i)); return `${x}`; } void given(var v) { b = v; } }
void run() {
	H h; auto d = make_shared<D>(1); auto a = make_shared<A>(1); h.hold(d); log = "";
	for (int i = 10; i < 14; ++i) { h.temp(i); out(`bare ${h.b} ${d} ${d.use_count()} ${log}`); log = ""; }
	for (int i = 20; i < 23; ++i) { h.by_this(i); out(`this. ${h.b} ${d} ${d.use_count()} ${log}`); log = ""; }
	for (int i = 30; i < 33; ++i) { string x = h.used(i); out(`used ${x} ${h.b} ${d} ${log}`); log = ""; }
	for (int i = 40; i < 43; ++i) { h.given(D(i)); out(`given ${h.b} ${d} ${log}`); log = ""; }
	h.hold(a); for (int i = 50; i < 54; ++i) { h.assign(i); out(`operator= ${h.b} ${a} ${log}`); log = ""; }
	h.hold(d); auto other = make_shared<D>(2); for (int i = 0; i < 3; ++i) { h.point(other); h.point(d); } h.point(other); out(`another handle ${h.b} ${d} ${other} ${d.use_count()} ${other.use_count()}`); h.text(); out(`a text ${h.b} ${other} ${other.use_count()} ${log}`);
}
run();)JAI" },
			       "bare D10 D10 2 ~10 \n"
			       "bare D11 D11 2 ~11 \n"
			       "bare D12 D12 2 ~12 \n"
			       "bare D13 D13 2 ~13 \n"
			       "this. D20 D20 2 ~20 \n"
			       "this. D21 D21 2 ~21 \n"
			       "this. D22 D22 2 ~22 \n"
			       "used D30 D30 D30 ~30 \n"
			       "used D31 D31 D31 ~31 \n"
			       "used D32 D32 D32 ~32 \n"
			       "given D40 D40 ~40 \n"
			       "given D41 D41 ~41 \n"
			       "given D42 D42 ~42 \n"
			       "operator= A50 A50 = \n"
			       "operator= A51 A51 = \n"
			       "operator= A52 A52 = \n"
			       "operator= A53 A53 = \n"
			       "another handle D2 D42 D2 1 2\n"
			       "a text text D2 1 \n", "a var field over a handle");
		});

		test("a_store_leaves_no_object_behind", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; float y = 0.0; string s = "-"; V() {} V(int a) { x = a; y = a * 0.5; s = `v${a}`; } string show() { return `${x}/${y}/${s}`; } }
				class R { V from; V way; } class B { R r; V at; void put(const V& a) { at = a; r.way = a; } }
				int live() { int n = 0; for (auto& v : reflect::instances("V")) { n += 1; } return n; }
				void run() { B b; V a(1); R q; R l; for (int i = 0; i < 4; ++i) { b.put(a); b.at = a; b.r = q; l = b.r; l = q; b.r = R(); b.at = V(3); out(live()); } }
				run();
			)JAI" },
			       "8\n"
			       "8\n"
			       "8\n"
			       "8\n", "a store leaves no object behind");
		});

		test("a_field_that_was_null_takes_a_text_and_back", [this]() {
			agrees({ R"JAI(
				class V { int x = 1; var y; string s; V() {} V(int a) { x = a; if (a > 2) { y = "text"; } } }
				class B { V at; } void run() { B b; for (int i = 0; i < 6; ++i) { V a(i); b.at = a; out(`${b.at.x} ${b.at.y} ${b.at.s}`); b.at.y = i; b.at = V(1); out(`${b.at.y == null}`); } }
				run();
			)JAI" },
			       "0 null \n"
			       "true\n"
			       "1 null \n"
			       "true\n"
			       "2 null \n"
			       "true\n"
			       "3 text \n"
			       "true\n"
			       "4 text \n"
			       "true\n"
			       "5 text \n"
			       "true\n", "a field that was null takes a text and back");
		});

		test("a_parallel_body_stores_into_its_own_objects", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; float y = 0.0; string s = "-"; V() {} V(int a) { x = a; y = a * 0.5; s = `v${a}`; } string show() { return `${x}/${y}/${s}`; } }
				class R { V from; V way; int n = 0; } class B { R r; V at; void put(const V& a) { at = a; r.way = a; } }
				void run() { array<B> bs; for (int i = 0; i < 64; ++i) { bs.push(B()); } V shared_v(5); R shared_r; shared_r.way.s = "shared"; for (int i = 0; i < 64; ++i) { bs[i].r.n = i; }
					for (int k = 0; k < 3; ++k) { parallel_for (B& b : bs) { V own(b.r.n); B mine; mine.put(own); mine.at = own; mine.r.from = mine.at; R l; l = mine.r; l.way = own; mine.r = l; b.put(own); b.at = V(b.r.n + k); int n = b.r.n; b.r = l; b.r.n = n; b.r.from = shared_v; b.r.way.y = mine.r.from.x; } }
					for (int i : [0, 31, 63]) { out(`${bs[i].at.show()} ${bs[i].r.way.show()} ${bs[i].r.from.show()} ${bs[i].r.n}`); } out(shared_v.show()); }
				run();
			)JAI" },
			       "2/1.0/v2 0/0.0/v0 5/2.5/v5 0\n"
			       "33/16.5/v33 31/31.0/v31 5/2.5/v5 31\n"
			       "65/32.5/v65 63/63.0/v63 5/2.5/v5 63\n"
			       "5/2.5/v5\n", "a parallel body stores into its own objects");
		});

		test("a_destructor_that_throws_at_the_end_of_the_store", [this]() {
			agrees({ R"JAI(
				string log = ""; bool armed = false;
				class G { int x = 0; G(int a) { x = a; } ~G() { log += `~${x};`; if (armed && x == 7) { armed = false; throw "end"; } } }
				class S { shared_ptr<G> g; S() {} S(int a) : g(make_shared<G>(a)) {} } class B { S s; void take(int k) { s = S(k); log += "after"; } }
				void run() { B b; S l; for (int i = 0; i < 4; ++i) { b.s = S(7); armed = i > 1; try { b.s = S(1); log += "no"; } catch (string e) { log += e; } armed = false; out(log); log = "";
					b.take(7); armed = i > 1; try { b.take(2); } catch (string e) { log += e; } armed = false; out(log); log = ""; l = S(7); armed = i > 1; try { l = S(3); log += "no"; } catch (string e) { log += e; } armed = false; out(log); log = ""; } }
				run();
			)JAI" },
			       "~7;no\n"
			       "~1;after~7;after\n"
			       "~7;no\n"
			       "~2;~7;no\n"
			       "~1;after~7;after\n"
			       "~3;~7;no\n"
			       "~2;~7;end\n"
			       "~1;after~7;end\n"
			       "~3;~7;end\n"
			       "~2;~7;end\n"
			       "~1;after~7;end\n"
			       "~3;~7;end\n", "a destructor that throws at the end of the store");
		});

		test("a_class_loaded_again_between_two_stores", [this]() {
			agrees({ R"JAI(
				class V { int x = 0; string s = "a"; V() {} V(int a) { x = a; } }
				class W { V v; int n = 0; }
				class B { V at; W w; void put(const V& a) { at = a; } void whole(const W& a) { w = a; } }
				B b; V a(1); W w; V l;
				void run(int k) { for (int i = 0; i < 4; ++i) { a.x = i + k; w.v = a; w.n = i; b.put(a); b.whole(w); b.at = a; b.w = w; l = a; } }
				run(10); out(`${b.at.x} ${b.at.s} ${b.w.v.x} ${b.w.n} ${l.x}`);
			)JAI",
			         R"JAI(
				class V { string t = "new"; int x = 0; string s = "a"; float f = 1.5; V() {} V(int a) { x = a; } }
				a.t = "given"; a.f = 2.5; run(20); out(`${b.at.x} ${b.at.t} ${b.at.f} ${b.w.v.x} ${b.w.v.t} ${b.w.n} ${l.x} ${l.t}`);
			)JAI",
			         R"JAI(
				class V { string t = "new"; int x = 0; string s = "a"; float f = 1.5; V() {} V(int a) { x = a; } void operator=(const V& o) { x = o.x + 1000; } }
				run(30); out(`${b.at.x} ${b.at.t} ${b.w.v.x} ${b.w.n} ${l.x}`);
			)JAI",
			         R"JAI(
				class V { int x = 0; V() {} V(int a) { x = a; } } class W { int n = 0; V v; V u; }
				w.u = V(5); run(40); out(`${b.at.x} ${b.w.v.x} ${b.w.u.x} ${b.w.n} ${l.x}`);
			)JAI" },
			       "13 a 13 3 13\n"
			       "23 given 2.5 23 given 3 23 given\n"
			       "1033 given 2033 3 1033\n"
			       "43 43 5 3 43\n", "a class loaded again between two stores");
		});
	}
};

} // namespace jai::foundry::tests

using class_value_store_tests = jai::foundry::tests::class_value_store_tests;
FOUNDRY_REGISTER(class_value_store_tests)
