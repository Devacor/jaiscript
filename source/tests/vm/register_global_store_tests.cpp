#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

// Writes of a variable found by name (g = v, g op= v, ++g) in register form, each against the interpreter's and the vm's answer
class register_global_store_tests : public suite {
public:
	register_global_store_tests() : suite("Register Global Store") {}

	void forge_tests() override {
		test("every_kind_of_variable_takes_every_write_as_a_statement_and_as_a_value", [this]() {
			same(R"JAI(
				enum Mode { off, on, idle }
				int gi = 1; float gf = 1.5; bool gb = false; char gc = 'a'; string gs = "s"; Mode gm = Mode::off; var gv = 0; utf8_string gu = "u";
				class Node { int n = 0; Node(int a) { n = a; } }
				shared_ptr<Node> gh = make_shared<Node>(1); var gd = null; array<int> ga = [1, 2]; map<string, int> gt = {"a": 1};
				void ints(int v) { gi = v; gi += 2; gi -= 1; gi *= 3; gi /= 2; gi %= 1000; gi &= 511; gi |= 1024; gi ^= 3; gi <<= 2; gi >>= 1; ++gi; gi--; }
				void floats(float v) { gf = v; gf += 2; gf -= 0.5; gf *= 3; gf /= 2; gf %= 100; ++gf; gf--; gf = 3; }
				void rest(int v) { gb = v > 3; gc = 'b'; gs = "t"; gs += "u"; gs += 'c'; gs = gs + "x"; gm = v % 2 == 0 ? Mode::on : Mode::idle; gu = gu; gu += "v"; }
				void handles(int v) { gh = make_shared<Node>(v); if (v % 3 == 0) { gh = null; } gd = gh; if (v % 4 == 0) { gd = null; } ga = [v, v + 1]; gt = {"b": v}; ga.push(v); }
				string vars(int v) { string r = ""; gv = v; r += `${gv} `; gv = 2.5; r += `${gv} `; gv += 1; r += `${gv} `; gv = "text"; gv += "!"; r += `${gv} `; gv = true; r += `${gv} `; gv = Mode::on; r += `${gv} `; gv = null; r += `${gv} `; gv = [v]; r += `${gv} `; gv = v; gv++; --gv; r += `${gv}`; return r; }
				string values(int v) {
					int a = (gi = v); float f = (gf = v); int b = (gi += 3); int c = gi++; int d = ++gi; int e = gi--; int g = --gi; string s = (gs = "q"); string t = (gs += "r"); float h = gf++; float i = --gf;
					bool k = (gb = !gb); var w = (gv = "z"); var y = (gv = null); shared_ptr<Node> n = (gh = make_shared<Node>(v)); array<int> q = (ga = [v]); q.push(9);
					float chain = (gf = (gi = 7));
					return `${a} ${f} ${b} ${c} ${d} ${e} ${g} ${s} ${t} ${h} ${i} ${k} ${w} ${y} ${n->n} ${q} ${ga} ${chain} ${gi} ${gf}`;
				}
				string out = "";
				for (int i = 0; i < 6; ++i) { ints(i * 7); floats(i * 1.25); rest(i); handles(i); out += `${gi} ${gf} ${gb} ${gc} ${gs} ${gm} ${gu} ${gh == null ? -1 : gh->n} ${gd == null ? -1 : gd->n} ${ga} ${gt["b"]} ${vars(i)} | ${values(i)}\n`; }
				out;
			)JAI", {"'gi' STORE", "'gi' COMPOUND_STORE", "'gi' INCDEC", "'gf' STORE", "'gs' COMPOUND_STORE", "'gh' STORE", "'gv' STORE", "'ga' STORE"});
		});

		test("a_write_is_seen_by_the_references_and_closures_that_share_the_variable", [this]() {
			same(R"JAI(
				int g = 0; int& r = g; string s = "a"; var& vr = s; float f = 0.5; class P { int x = 1; } shared_ptr<P> h = make_shared<P>(); shared_ptr<P>& hr = h;
				auto peek = [&g, &s]() { return `${g} ${s}`; };
				void put(int v) { g = v; g += 1; ++g; s = "n"; s += "m"; f = v; h = make_shared<P>(); h->x = v; }
				string out = "";
				for (int i = 0; i < 4; ++i) { put(i); out += `${g} ${r} ${peek()} ${vr} ${f} ${h == hr} ${hr->x};`; r = 50 + i; out += `${g} ${peek()};`; }
				int counters() {
					int k = 0; auto up = [&k](int v) { k = k + v; k += v; ++k; k--; return k; }; int t = 0;
					for (int i = 0; i < 50; ++i) { t += up(i); k = k + 1; }
					return t * 1000 + k;
				}
				out += `${counters()} `;
				function<int()> make(int from) { int n = from; return [&n]() { n = n + 1; n += 10; ++n; return n; }; }
				function<int()> held(int from) { int n = from; return [n]() { n = n + 1; n += 10; ++n; return n; }; }
				auto a = make(100); auto b = make(5000); auto c = held(1);
				for (int i = 0; i < 4; ++i) { out += `${a()} ${b()} ${c()} `; if (i == 1) { b = make(9000); } }
				out;
			)JAI", {"'g' STORE", "'n' STORE", "'n' COMPOUND_STORE", "'n' INCDEC"});
		});

		test("a_local_a_closure_shares_takes_every_write_where_it_is_declared", [this]() {
			same(R"JAI(
				string log = ""; enum Mode { off, on }
				class Node { int n = 0; Node(int a) { n = a; } ~Node() { log += `~${n} `; } }
				string all(int v) {
					int i = 0; float f = 0.5; bool b = false; string s = "a"; var w = 0; Mode m = Mode::off; char c = 'a'; array<int> xs = [0]; shared_ptr<Node> h = null; int& ri = i; string& rs = s;
					auto peek = [&]() { return `${i} ${f} ${b} ${s} ${w} ${m} ${c} ${xs} ${h == null ? -1 : h->n} ${ri} ${rs}`; };
					string r = "";
					for (int k = 0; k < 3; ++k) {
						i = v + k; i += 2; ++i; i--; f = i; f += 1; f *= 0.5; ++f; b = k > 1; s = "t"; s += "u"; s += 'c'; w = k; w += 1.5; w = "text"; w += "!"; w = null; m = k == 1 ? Mode::on : Mode::off; c = 'b'; xs = [v, k]; h = make_shared<Node>(v * 10 + k); if (k == 1) { h = null; }
						int a = (i = i + 1); float g = (f = i); int d = (i += 3); int e = i++; int o = --i; string t = (s = "q"); string u = (s += "r"); shared_ptr<Node> q = (h = h); array<int> ys = (xs = [k]); ys.push(9); var z = (w = "z");
						r += `${peek()} | ${a} ${g} ${d} ${e} ${o} ${t} ${u} ${q == h} ${ys} ${z}; `; ri = k; rs = "through"; r += `${i} ${s} ${peek()}\n`;
					}
					return r;
				}
				string out = ""; for (int v = 1; v < 5; ++v) { out += all(v); }
				int over() { int big = 9223372036854775806; auto see = [&big]() { return big; }; string r = ""; for (int k = 0; k < 3; ++k) { try { big += 1; } catch (e) { r += `${e} `; } try { ++big; } catch (e) { r += `${e} `; } } out += `${r}${see()} `; return 0; }
				over(); out + log;
			)JAI", {"STORE_V", "SLOT_COMPOUND", "STEP_V"});
		});

		test("a_number_keeps_its_rules_over_many_passes_of_one_write", [this]() {
			// the same site while the variable's kind changes, its environment gains a name, a member body runs it, and its int runs out
			same(R"JAI(
				int g = 0; float f = 0.0; var v = 1; int top = 9223372036854775800; int low = -9223372036854775800; string out = "";
				class K {
					int own = 0;
					void run(int n) { for (int i = 0; i < 40; ++i) { g += n; g -= 1; ++g; g--; f += n; f *= 0.5; f -= 1.5; v += n; own += 1; if (i % 10 == 0) { g = i; g *= 3; } } }
					string values(int n) { int a = (g += n); int b = g++; int c = --g; int d = ++g; float e = (f += n); int h = (g = n); return `${a} ${b} ${c} ${d} ${e} ${h}`; }
				}
				void kinds() { for (int i = 0; i < 12; ++i) { if (i == 4) { v = 0.5; } if (i == 8) { v = 3; } v += 1; ++v; v *= 2; out += `${v} `; } }
				void up() { for (int i = 0; i < 20; ++i) { top += 1; } }
				void step() { for (int i = 0; i < 20; ++i) { low--; } }
				K k = K();
				for (int i = 0; i < 3; ++i) { k.run(i); out += `${g} ${f} ${v} ${k.own} ${k.values(i)};`; }
				kinds();
				try { up(); } catch (e) { out += `${e} ${top};`; }
				try { step(); } catch (e) { out += `${e} ${low};`; }
				{ int inner = 2; for (int i = 0; i < 5; ++i) { g += inner; int late = i; g -= late; ++g; } }
				out + `${g}`;
			)JAI", {"'g' COMPOUND_STORE", "'g' INCDEC", "'f' COMPOUND_STORE", "'v' COMPOUND_STORE", "'top' COMPOUND_STORE", "'low' INCDEC"});
		});

		test("a_member_body_that_only_writes_a_program_variable_writes_it_by_name", [this]() {
			const std::string writes = "for (int i = 0; i < 6; ++i) { g += i; ++g; g -= 2; g--; g *= 2; if (i == 3) { g = i; } } int a = (g += n); int b = (g = n); out += `${a} ${b};`;";
			const auto body = [&writes](std::string declarations, const std::string& calls, const std::string& result = "`${out}${g}`") {
				for (size_t at; (at = declarations.find('@')) != std::string::npos;) { declarations.replace(at, 1, writes); }
				return "int g = 1; string out = \"\"; " + declarations + " " + calls + " " + result + ";";
			};
			const std::vector<std::string> sites { "'g' COMPOUND_STORE", "'g' INCDEC", "'g' STORE" };
			same(body("class K { int own = 0; void run(int n) { @ } } K k;", "for (int n = 0; n < 3; ++n) { k.run(n); }"), sites);
			same(body("class K { int own = 0; K(int n) { @ } }", "{ K k = K(3); K j = K(4); }"), sites);
			same(body("class K { int n = 5; ~K() { @ } }", "{ K k; K j; } { shared_ptr<K> held = make_shared<K>(); held = null; }"), sites);
			same(body("class K { int own = 0; int operator+(int n) { @ return own; } } K k;", "int z = 0; for (int i = 0; i < 3; ++i) { z = k + i; }"), sites);
			same(body("class K { int own = 0; int _get_x() { int n = own; @ return own; } void _set_x(int v) { own = v; } } K k;", "for (int i = 0; i < 3; ++i) { k.x = i; k.x += 1; }"), sites);
			same(body("class K { int own = 0; int _get_x() { return own; } void _set_x(int n) { @ own = n; } } K k;", "for (int i = 0; i < 3; ++i) { k.x = i; k.x += 1; }"), sites);
			same(body("class K { int own = 0; void mk(int v) { auto f = [this](int n) { @ own += 1; }; f(v); f(v + 1); } } K k;", "k.mk(2); k.mk(3);", "`${out}${g} ${k.own}`"), sites);
			same(body("class K { int own = 0; void mk(int v) { auto f = [&](int n) { @ own += v; }; f(v); f(v + 1); } } K k;", "k.mk(2); k.mk(3);", "`${out}${g} ${k.own}`"), {});
			same(body("class K { int own = 0; void mk(int n) { auto f = [n]() { @ }; f(); f(); } } K k;", "k.mk(2); k.mk(3);"), sites);
			same(body("class K { int own = 0; coroutine int walk(int n) { { @ } yield own; { @ } } } K k;", "auto c = k.walk(2); c.next();"), {});
			same(body("namespace N { int g = 40; class K { int own = 0; void run(int n) { @ } } } N::K k;", "k.run(3); k.run(4);", "`${out}${g} ${N::g}`"), {});
			same(body("namespace N { class K { int own = 0; void run(int n) { @ } } } N::K k;", "k.run(3); k.run(4);"), sites);
			same(body("class K { int own = 0; void run<T>(T n) { @ } } K k;", "k.run(3); k.run(4);"), sites);
			// what the name is belongs to the object: a base's body writes the program's variable, and the member a subclass gives the name
			same(body("class K { int own = 0; void run(int n) { @ } } class D : K { int g = 50; } class S : K { static int g = 60; } class A : K { void _set_g(int v) { own = v; } } K k; D d; S s; A a;",
			          "for (int n = 0; n < 3; ++n) { k.run(n); d.run(n); s.run(n); a.run(n); }", "`${out}${g} ${d.g} ${S::g} ${a.own}`"), sites);
			same(body("class B { int g = 9; } class K : B { int own = 0; void run(int n) { @ } } K k;", "k.run(3); k.run(4);", "`${out}${g} ${k.g}`"), {});
			same("string t = \"a\"; var v = 1; array<int> xs = [1]; class K { int own = 0; void run(int n) { for (int i = 0; i < 4; ++i) { t += \"b\"; t += to_string(i); xs = [i, n]; v = i; v = \"text\"; v += \"more\"; } } } K k; k.run(3); k.run(4); `${t} ${xs} ${v}`;",
			     { "'t' COMPOUND_STORE", "'xs' STORE", "'v' STORE" });
		});

		test("a_class_that_gains_the_name_while_its_body_writes_it_takes_the_writes_after", [this]() {
			const std::string run = " void run(int n) { for (int i = 0; i < n; ++i) { change(i); g += 1; ++g; if (i % 5 == 0) { g = i; } } }";
			const auto gains = [&](const std::string& first, const std::string& second, const std::string& result) {
				drive([&](engine& e) {
					bool done = false;
					e.add_function("change", [&e, &done, &second](int64_t at) { if (at == 7 && !done) { done = true; e.execute(second); } });
					e.execute("int g = 1; string out = \"\"; " + first + " K k; D d;");
					e.execute("d.run(12); out += `${g};`; d.run(12); k.run(12);");
					return e.execute("`${out}${g} " + result + "`;").as_string();
				}, { "'g' COMPOUND_STORE", "'g' INCDEC", "'g' STORE" });
			};
			const std::string base = "class K { int own = 0;" + run + " }", derived = "class D : K { int z = 0; }";
			gains(base + " " + derived, "class D : K { int z = 0; int g = 100; }", "${d.g}");
			gains(base + " " + derived, "class D : K { int z = 0; static int g = 100; }", "${D::g}");
			gains(base + " " + derived, "class K { int own = 0; int g = 100;" + run + " }", "${d.g} ${k.g}");
			gains(base + " " + derived, "class K { int own = 0; static int g = 100;" + run + " }", "${K::g}");
			gains("class B { int b = 0; } class K : B { int own = 0;" + run + " } " + derived, "class B { int b = 0; int g = 100; }", "${d.g} ${k.g}");
		});

		test("a_static_a_caught_a_destructured_and_a_reference_local_keep_their_own_rules", [this]() {
			same(R"JAI(
				string out = "";
				int calls(int v) { static int n = 5; static string t = "a"; static float f = 0.5; n = n + v; n += 2; ++n; f = n; f += 1; t = "b"; t += "c"; if (t.size() == 2 && v > 2) { t = "long"; } out += `${n} ${t} ${f};`; return n; }
				int caught(int v) { try { throw v; } catch (e) { e = "text"; out += `${e}`; e = 5; e += v; ++e; out += ` ${e};`; } return 0; }
				int pairs(int v) { auto [a, b] = [v, v + 1]; a = a + 10; b += 5; ++a; out += `${a} ${b};`; array<int> xs = [v, v]; out += `${xs};`; return a; }
				int loops(int v) { array<function<int()>> fs = []; for (int i = 0; i < 3; ++i) { int k = i; k = k * 2; k += v; fs.push([&k]() { k = k + 1; return k; }); k = k + 100; out += `${k};`; } for (auto f : fs) { out += `${f()} ${f()};`; } array<int> zs = [1, 2]; for (auto& x : zs) { x = 5; x += 1; } out += `${zs};`; for (int x : [1, 2]) { x = x + 5; x += 1; out += `${x};`; } return 0; }
				void through(int& r, string& s, var& w) { r = r + 1; r += 2; ++r; s = "s"; s += "t"; w = 1.5; w += 1; w = "w"; }
				int refs(int v) { int a = v; string s = "x"; var w = 0; through(a, s, w); array<int> xs = [v]; array<string> ss = ["y"]; through(xs[0], ss[0], w); out += `${a} ${s} ${w} ${xs} ${ss};`; return a; }
				for (int v = 0; v < 5; ++v) { calls(v); caught(v); pairs(v); loops(v); refs(v); }
				out;
			)JAI", {"STORE_V", "STEP_V"});
		});

		test("a_write_that_converts_or_fails_answers_as_the_general_form", [this]() {
			same(R"JAI(
				enum Mode { off, on }
				int big = 9223372036854775807; int low = -9223372036854775807 - 1; int z = 5; Mode m = Mode::off; array<int> xs = [1]; bool flag = true; string s = "s"; float f = 1.0; char c = 'a';
				class A { int v = 0; } class B { int w = 0; } shared_ptr<A> pa = make_shared<A>(); A va; var any(int k) { if (k == 0) { return "text"; } if (k == 1) { return 1.5; } if (k == 2) { return [1.5]; } if (k == 3) { return make_shared<B>(); } if (k == 4) { return null; } if (k == 5) { return 7; } if (k == 6) { return true; } return 'c'; }
				void known() {}
				void e0() { big += 1; } void e1() { big++; } void e2() { ++big; } void e3() { low -= 1; } void e4() { --low; } void e5() { big *= 2; } void e6(int d) { z /= d; } void e7(int d) { z %= d; } void e8(int d) { z <<= d; }
				void e9(int k) { z = any(k); } void e10(int k) { m = any(k); } void e11(int k) { xs = any(k); } void e12(int k) { flag = any(k); } void e13(int k) { s = any(k); } void e14(int k) { f = any(k); } void e15(int k) { pa = any(k); } void e16(int k) { va = any(k); } void e17(int k) { c = any(k); }
				void e18(int k) { z += any(k); } void e19(int k) { s += any(k); } void e20(int k) { f += any(k); } void e21(int k) { flag += any(k); } var vb = true; var vs = "s"; var vm = Mode::on; var vc = 'c'; void e22() { vb++; } void e23() { vs++; } void e24() { vm++; } void e25() { vc++; } void e26(int k) { m += any(k); } void e27(int k) { c += any(k); } void e28(int k) { xs += any(k); } var vx = [1]; void e29() { vx++; }
				string shown() { return `${big} ${low} ${z} ${m} ${xs} ${flag} ${s} ${f} ${pa == null} ${va.v} ${c}`; }
				string out = "";
				void attempt(function<void()> f, string n) { for (int i = 0; i < 2; ++i) { try { f(); out += `${n} ok ${shown()}\n`; } catch (e) { out += `${n} ${e} ${shown()}\n`; } } }
				attempt(e0, "e0"); attempt(e1, "e1"); attempt(e2, "e2"); attempt(e3, "e3"); attempt(e4, "e4"); attempt(e5, "e5"); attempt([]() { e6(0); }, "e6"); attempt([]() { e7(0); }, "e7"); attempt([]() { e8(70); }, "e8"); attempt([]() { e8(-1); }, "e8"); attempt(e22, "e22"); attempt(e23, "e23"); attempt(e24, "e24"); attempt(e25, "e25"); attempt(e29, "e29");
				for (int k = 0; k < 8; ++k) { attempt([k]() { e9(k); }, `e9 ${k}`); attempt([k]() { e10(k); }, `e10 ${k}`); attempt([k]() { e11(k); }, `e11 ${k}`); attempt([k]() { e12(k); }, `e12 ${k}`); attempt([k]() { e13(k); }, `e13 ${k}`); attempt([k]() { e14(k); }, `e14 ${k}`); attempt([k]() { e15(k); }, `e15 ${k}`); attempt([k]() { e16(k); }, `e16 ${k}`); attempt([k]() { e17(k); }, `e17 ${k}`);
					attempt([k]() { e18(k); }, `e18 ${k}`); attempt([k]() { e19(k); }, `e19 ${k}`); attempt([k]() { e20(k); }, `e20 ${k}`); attempt([k]() { e21(k); }, `e21 ${k}`); attempt([k]() { e26(k); }, `e26 ${k}`); attempt([k]() { e27(k); }, `e27 ${k}`); attempt([k]() { e28(k); }, `e28 ${k}`); }
				out;
			)JAI", {"'big' COMPOUND_STORE", "'z' STORE", "'m' STORE", "'xs' STORE", "'pa' STORE", "'va' STORE"});
		});

		test("the_old_value_goes_after_the_write_and_its_destructor_may_write_the_same_variable", [this]() {
			same(R"JAI(
				string log = "";
				class V { int n = 0; V() {} V(int a) { n = a; } V(const V& o) { n = o.n; log += `copy${n} `; } V& operator=(const V& o) { n = o.n + 100; log += `assign${o.n} `; return this; } V& operator+=(int d) { n += d; log += `plus${d} `; return this; } ~V() { log += `~${n} `; } }
				class Q { int n = 0; Q(int a) { n = a; } ~Q() { log += `~q${n} `; } }
				V v = V(1); V w = V(2); Q q = Q(1); shared_ptr<Q> h = make_shared<Q>(10); var d = null;
				void one(int k) { v = w; v += k; v = V(k); q = Q(k); h = make_shared<Q>(k); d = h; d = null; d = make_shared<Q>(k * 10); d = 5; }
				for (int i = 3; i < 6; ++i) { one(i); log += `[${v.n} ${q.n} ${h->n} ${d}] `; }
				class T { int n = 0; T(int a) { n = a; } ~T() { count = count + n; last = null; last = make_shared<T2>(n); text = `${text}~${n}`; } }
				class T2 { int m = 0; T2(int a) { m = a; } ~T2() { count += 1000; } }
				int count = 0; shared_ptr<T2> last = null; string text = ""; shared_ptr<T> held = make_shared<T>(1);
				void swap_in(int k) { held = make_shared<T>(k); count += 1; if (k % 2 == 0) { held = null; } }
				for (int i = 2; i < 8; ++i) { swap_in(i); log += `(${count} ${last == null ? -1 : last->m} ${text}) `; }
				class S { int n = 0; S(int a) { n = a; } ~S() { if (n > 0) { n = 0; self = make_shared<S>(0); hits = hits + 1; } } }
				shared_ptr<S> self = make_shared<S>(1); int hits = 0;
				void replace(int k) { self = make_shared<S>(k); }
				for (int i = 1; i < 5; ++i) { replace(i); log += `{${self->n} ${hits}} `; }
				class W { int n = 0; W(int a) { n = a; } ~W() { if (n == 2) { throw "gone"; } } }
				shared_ptr<W> ww = make_shared<W>(1); void setw(int k) { ww = make_shared<W>(k); }
				for (int i = 2; i < 5; ++i) { try { setw(i); log += `w${ww->n} `; } catch (e) { log += `caught ${e} w${ww->n} `; } }
				log;
			)JAI", {"'v' STORE", "'h' STORE", "'held' STORE", "'self' STORE", "'ww' STORE", "'count' COMPOUND_STORE"});
		});

		test("a_member_takes_its_name_ahead_of_the_program", [this]() {
			same(R"JAI(
				int g = 0; int total = 0; string note = ""; int only = 0;
				class Base { int own = 1; static int made = 0; void m(int v) { g = v; g += 2; total = total + g; ++g; own = g; made++; made = made + 1; note = `${g}`; only = v; only++; } }
				class Child : Base { int g = 40; int only = 7; void n(int v) { g = v; g++; own += v; made = made + 1; total += g; } }
				class Late : Base { void m2(int v) { g = v; } int prop_ = 0; }
				class Acc { int hidden = 0; int get_v() { return hidden; } void m(int v) { hidden = v; total = v; } void inner(int v) { auto f = [this](int k) { hidden = k; total = total + k; hidden += 1; ++total; }; f(v); f(v + 1); } }
				string out = "";
				Base b; Child c; Late l; Acc a;
				for (int i = 0; i < 5; ++i) { b.m(i); c.m(i * 10); c.n(i); l.m(i); l.m2(i * 3); a.m(i); a.inner(i); out += `${g} ${total} ${note} ${only} ${b.own} ${c.g} ${c.only} ${c.own} ${Base::made} ${a.hidden}; `; }
				out;
			)JAI", {"'g' STORE", "'total' STORE"});
		});

		test("an_extern_variable_nothing_defined_is_the_same_error", [this]() {
			same(R"(
				extern int late;
				string f(int v) { try { late = v; } catch (e) { return `${e};`; } return "stored;"; }
				string h(int v) { try { late += v; } catch (e) { return `${e};`; } return "added;"; }
				string k() { try { ++late; } catch (e) { return `${e};`; } return "stepped;"; }
				string turn() { string r = ""; for (int i = 0; i < 3; ++i) { r += f(i); r += h(i); r += k(); } return r; }
				turn();
			)", {"'late' STORE", "'late' COMPOUND_STORE", "'late' INCDEC"});
		});

		test("a_variable_declared_again_with_another_type_is_written_as_it_now_stands", [this]() {
			drive([](engine& e) {
				std::string out;
				auto step = [&](const std::string& source) {
					try { out += e.execute(source).as_string() + ";"; } catch (const std::exception& error) { out += std::string(error.what()) + ";"; }
				};
				step("int g = 1; string s = \"a\"; void put(int v) { g = v; } void bump() { g += 1; ++g; } void say() { s = \"b\"; s += \"c\"; } string shown() { return `${g} ${s}`; }"
				     " string turn() { for (int i = 0; i < 4; ++i) { put(i); bump(); say(); } return shown(); } turn();");
				for (const char* const again : {"float g = 0.5;", "var g = \"x\";", "string g = \"x\";", "int g = 3; var s = 5;", "enum Mode { off, on } Mode g = Mode::off;", "string s = \"z\"; int g = 0;"}) {
					step(std::string(again) + " \"declared\";");
					step("turn();");
					step("turn();");
				}
				return out;
			}, {"'g' STORE", "'s' COMPOUND_STORE"});
		});

		test("a_row_answers_only_the_scope_it_was_kept_for_and_only_while_the_name_means_its_cell", [this]() {
			const std::string head = "var kept = []; string out = \"\"; void all() { for (auto& f : kept) { out += `${f()} `; } out += \"| \"; }";
			const std::string reads = "int s = 0; for (int i = 0; i < 3; ++i) { s += x; } return s;";
			const std::string writes = "for (int i = 0; i < 3; ++i) { x += 1; x = x + 1; ++x; } return x;";
			for (const std::string& body : { reads, writes }) {
				const bool read = body == reads;
				const auto after = [&](const std::string& what, const std::string& expected, std::vector<std::string> sources) {
					sources.insert(sources.begin(), head);
					drive([sources](engine& e) {
						for (const std::string& source : sources) { e.execute(source); }
						return e.execute("out;").as_string();
					}, {}, expected, what);
				};
				const std::string in_outer = "namespace A { namespace B { void mk() { kept.push([]() { " + body + " }); } } }\nA::B::mk();";
				const std::string in_own = "namespace N { void mk() { kept.push([]() { " + body + " }); } }\nN::mk();";
				const std::string grown = read ? "3 | 3 | 3 150 | 3 150 | " : "10 | 19 | 28 59 | 37 68 | ";
				after("past a namespace, declared twice after the code", read ? "3 150 " : "10 59 ",
				      { "extern int x; namespace N { int f() { " + body + " } }", "int x = 1;", "out += `${N::f()} `;", "int x = 50;", "out += `${N::f()} `;" });
				after("past a member body, declared twice after the code", read ? "3 150 " : "10 59 ",
				      { "extern int x; class K { int v = 1; int f() { " + body + " } } var k = K();", "int x = 1;", "out += `${k.f()} `;", "int x = 50;", "out += `${k.f()} `;" });
				after("past a static method's class, declared twice after the code", read ? "3 150 " : "10 59 ",
				      { "extern int x; class K { static int v = 1; static int f() { v = v + 0; " + body + " } }", "int x = 1;", "out += `${K::f()} `;", "int x = 50;", "out += `${K::f()} `;" });
				after("the namespace around it gains the name", grown, { "int x = 1;", in_outer, "all();", "namespace A { int x = 50; }", "all();", in_outer, "all(); all();" });
				after("its namespace gains the name", grown, { "int x = 1;", in_own, "all();", "namespace N { int x = 50; }", "all();", in_own, "all(); all();" });
				after("one text, two runs", read ? "3 150 | 3 150 | " : "10 59 | 19 68 | ",
				      { "int x = 1;", "kept.push([]() { " + body + " });", "int x = 50;", "kept.push([]() { " + body + " });", "all(); all();" });

				const auto write_file = [](const std::string& name, const std::string& text) {
					const std::filesystem::path path = jai::foundry::test_temp_directory() / name;
					std::ofstream(path) << text;
					return path.generic_string();
				};
				const std::string declares = write_file("row_declares.jai", "int x = 50;"), leaves = write_file("row_leaves.jai", "int unused = 0;");
				after("one lambda, one run, a block whose include declares the name in one pass", read ? "3 150 3 | 3 150 3 | " : "10 59 19 | 28 68 37 | ",
				      { "int x = 1;", "for (int p = 0; p < 3; ++p) { include (p == 1 ? \"" + declares + "\" : \"" + leaves + "\"); kept.push([&]() { " + body + " }); }", "all(); all();" });

				drive([&](engine& e) {
					e.execute(head);
					e.execute("int x = 1;");
					auto bite = e.jaibite("kept.push([]() { " + body + " });");
					e.execute(bite);
					e.execute("all(); int x = 50;");
					e.execute(bite);
					e.execute("all(); all();");
					return e.execute("out;").as_string();
				}, {}, read ? "3 | 3 150 | 3 150 | " : "10 | 19 59 | 28 68 | ", "a jaibite run twice");
				drive([&](engine& e) {
					e.execute(head);
					e.execute("int x = 1; int f() { " + body + " } kept.push(f); all();");
					const auto copy = e.clone([](engine& target) { stdlib::register_all(target); });
					std::string both;
					for (int i = 0; i < 2; ++i) {
						both += e.execute("x += 10; `${f()} `;").as_string();
						both += copy->execute("x += 100; `${f()} `;").as_string();
					}
					return both;
				}, {}, read ? "33 303 63 603 " : "29 119 48 228 ", "a clone and its source");
				drive([&](engine& e) {
					e.disable(jai::permissions::filesystem);
					const std::string path = "D:/virtual/rows/unit.jai";
					e.execute(head);
					e.execute_file_source(path, "int x = 1; int f() { " + body + " } kept.push(f);");
					e.execute("all(); int x = 50;");
					e.execute_file_source(path, "int x = 2; int f() { " + body + " } kept.push(f);");
					e.execute("all(); all();");
					return e.execute("out;").as_string();
				}, {}, read ? "3 | 6 6 | 6 6 | " : "10 | 11 20 | 29 38 | ", "a file loaded again");
			}
			drive([](engine& e) {
				e.add_function("declare", [&e](int64_t at) { if (at == 1) { e.execute("int x = 50;"); } });
				e.execute("extern int x; int f() { int s = 0; for (int i = 0; i < 3; ++i) { declare(i); s += x; } return s; } namespace N { int g() { int s = 0; for (int i = 0; i < 3; ++i) { s += x; declare(i + 5); } return s; } }");
				e.execute("int x = 1;");
				return e.execute("`${N::g()} ${f()} ${N::g()}`;").as_string();
			}, {}, "3 101 150", "another unit declares the name while the loop runs");
		});

		// What a call in the loop does to scopes of its own costs a name nothing: its row is filled at its first pass and stands
		test("a_name_is_looked_up_once_however_many_scopes_the_loop_makes", [this]() {
			auto eng = make_default_engine();
			jai::detail::engine_access::register_vm(*eng, true);
			jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never);
			stdlib::register_all(eng);
			eng->execute(R"(
				int unit = 2; int total = 0; array<int> table = [1, 2, 3, 4];
				int scoped(int a) { int k = a; auto f = [&]() { return k + 1; }; return f(); }
				int plain(int n) { for (int i = 0; i < n; ++i) { total += scoped(i) & 1; total += unit; total = total + table[i & 3]; } return total; }
				class K { int v = 1; int run(int n) { for (int i = 0; i < n; ++i) { v += scoped(i) & 1; v += unit; total += table[i & 3]; } return v; }
				          static int held = 0; static int each(int n) { for (int i = 0; i < n; ++i) { held += scoped(i) & 1; held += unit; total += table[i & 3]; } return held; } }
				namespace N { int own = 3; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += scoped(i) & 1; s += unit + own; total += table[i & 3]; } return s; } }
				int two() { return unit; }
				int quiet(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += scoped(i) & 1; } return s; }
				int leaf(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += scoped(i) & 1; s += two(); } return s; }
				int spelled(int n) { for (int i = 0; i < n; ++i) { K::held += scoped(i) & 1; K::held = K::held + N::own; ++N::own; total += K::held; } return K::held; }
				K k;
			)");
			const auto filled = [&eng]() { return jai::detail::engine_access::cells_counters(*eng).name_rows_filled; };
			const auto grows = [&](const std::string& call) {   // the lookups 200 passes make over what 2 make
				const auto fills_over = [&](const std::string& passes) {
					const auto before = filled();
					eng->execute(call + "(" + passes + ");");
					return filled() - before;
				};
				fills_over("40");
				const auto few = fills_over("2");
				return fills_over("200") - few;
			};
			const auto scopes_alone = grows("quiet");   // each call's lambda finds its own k
			for (const std::string call : { "plain", "k.run", "K::each", "N::run", "leaf", "spelled" }) { check_eq(scopes_alone, grows(call), call); }
		});

		// A call by any spelling of a name finds what the name means now, from every kind of body, beside a call that makes a scope of its own
		test("a_call_by_name_runs_what_the_name_means_now", [this]() {
			struct spelling { std::string call, declared, again; };
			const std::vector<spelling> spellings = {
				{ "f(i)", "int f(int a) { return a + 1; }", "int f(int a) { return a + 50; }" },
				{ "::f(i)", "int f(int a) { return a + 1; }", "int f(int a) { return a + 50; }" },
				{ "C::f(i)", "class C { static int f(int a) { return a + 1; } }", "class C { static int f(int a) { return a + 50; } }" },
				{ "N::C::f(i)", "namespace N { class C { static int f(int a) { return a + 1; } } }", "namespace N { class C { static int f(int a) { return a + 50; } } }" },
				{ "C(i).v", "class C { int v; C(int a) { v = a + 1; } }", "class C { int v; C(int a) { v = a + 50; } }" },
				{ "make_shared<C>(i)->v", "class C { int v; C(int a) { v = a + 1; } }", "class C { int v; C(int a) { v = a + 50; } }" },
				{ "N::cb(i)", "int a1(int a) { return a + 1; } int a50(int a) { return a + 50; } namespace N { var cb = a1; }", "namespace N { var cb = a50; }" },
			};
			const std::string head = "var kept = []; string out = \"\"; void all() { for (auto& f : kept) { out += `${f()} `; } out += \"| \"; } int scoped(int a) { int k = a; auto g = [&]() { return k; }; return g(); }";
			for (const auto& [call, declared, again] : spellings) {
				const std::string body = "int s = 0; for (int i = 0; i < 3; ++i) { s += scoped(0) + " + call + "; } return s;";
				const std::string pushed = "kept.push([]() { " + body + " });";
				const auto after = [&](const std::string& what, const std::string& expected, const std::vector<std::string>& sources) {
					drive([&head, sources](engine& e) {
						e.execute(head);
						for (const std::string& source : sources) { e.execute(source); }
						return e.execute("out;").as_string();
					}, {}, expected, call + ": " + what);
				};
				after("a lambda", "6 | 153 | 153 | ", { declared, pushed, "all();", again, "all(); all();" });
				after("one text, two runs", "6 | 153 | 153 153 | 153 153 | ", { declared, pushed, "all();", again, "all();", pushed, "all(); all();" });
				after("a namespace's function", "6 | 153 | 153 | ", { declared, "namespace M { int run() { " + body + " } } kept.push([]() { return M::run(); });", "all();", again, "all(); all();" });
				after("a method", "6 | 153 | 153 | ", { declared, "class U { int w = 0; int run() { " + body + " } } var u = U(); kept.push([]() { return u.run(); });", "all();", again, "all(); all();" });
				after("a static method", "6 | 153 | 153 | ", { declared, "class U { static int run() { " + body + " } } kept.push([]() { return U::run(); });", "all();", again, "all(); all();" });
				after("a body that shares a local", "9 | 156 | 156 | ", { declared, "int run() { int t = 0; auto g = [&]() { t += 1; return t; }; for (int i = 0; i < 3; ++i) { g(); t += " + call + "; } return t; } kept.push([]() { return run(); });", "all();", again, "all(); all();" });
			}
		});

		// What a call in the loop does to scopes of its own costs another call nothing: its row is filled in the first passes and stands
		test("a_call_by_name_keeps_its_function_however_many_scopes_the_loop_makes", [this]() {
			auto eng = make_default_engine();
			jai::detail::engine_access::register_vm(*eng, true);
			jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never);
			stdlib::register_all(eng);
			const std::string work = "{ int r = x; for (int j = 0; j < 2; ++j) { r += j; } return r; }";
			eng->execute("int scoped(int a) { int k = a; auto g = [&]() { return k; }; return g(); } int f(int x) " + work + " namespace N { int g(int x) " + work + " class H { int a = 0; H(int x) { for (int j = 0; j < 2; ++j) { a += x; } } } class A { int a = 0; int b = 1; } }"
			             "class K { int a = 0; K(int x) { for (int j = 0; j < 2; ++j) { a += x; } } static int sf(int x) " + work + " }");
			const std::vector<std::string> calls = { "0", "f(i)", "::f(i)", "N::g(i)", "K::sf(i)", "K(i).a", "make_shared<K>(i)->a", "N::H(i).a", "make_shared<N::H>(i)->a", "N::A{i, 2}.a" };
			std::string own, shared;
			for (size_t k = 0; k < calls.size(); ++k) {
				const std::string loop = std::to_string(k) + "(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += scoped(i); s += " + calls[k] + "; } return s; } ";
				own += "int run" + loop;
				shared += "static int all" + loop;
			}
			eng->execute(own + "class M { int w = 0; " + own + shared + " } namespace Q { " + own + " } M m;");
			const auto general = [&](const std::string& call, const std::string& passes) {
				const auto before = jai::detail::engine_access::cells_counters(*eng).general_named_calls;
				eng->execute(call + "(" + passes + ");");
				return jai::detail::engine_access::cells_counters(*eng).general_named_calls - before;
			};
			for (const std::string caller : { "run", "m.run", "M::all", "Q::run" }) {
				const auto grows = [&](size_t k) {   // the general calls 200 passes make over what 2 make
					const std::string call = caller + std::to_string(k);
					general(call, "40");
					const auto few = general(call, "2"), many = general(call, "200");
					return many > few ? many - few : 0;
				};
				const auto scopes_alone = grows(0);
				for (size_t k = 1; k < calls.size(); ++k) {
					const auto more = grows(k);
					check_true(more <= scopes_alone + 10, caller + ": " + calls[k] + " makes " + std::to_string(more) + " general calls");   // one call in 1024 takes the budget's poll
				}
			}
		});

		// A constructor runs in its class's scope whoever makes the object, and the caller's names mean what they did after it
		test("a_class_is_made_in_its_own_scope_from_any_other", [this]() {
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; } int g = 1; int f(int a) { return a + 100; } class P { int a = 0; P(int x) { for (int j = 0; j < 2; ++j) { a += f(x) + g; } } }"
			                         "namespace Q { int g = 1000; int f(int a) { return a + 5000; } class K { int a = 0; int b = g; K(int x) { for (int j = 0; j < 2; ++j) { a += f(x) + g; } } int m() { return f(a) + g; } }"
			                         "class S { int a = 0; int b = 0; S(int x) { a = x; b = 2; } } class A { int a = 0; int b = 1; } class D { int a = g + 1; } }"
			                         "namespace T { int g = 7; }";
			struct row { std::string what, expected; std::vector<std::string> sources; };
			const std::vector<row> rows = {
				{ "from a namespace's function", "39618 106236 3012 1 ", { "namespace Q { int mk(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += K(i).a + P(i).a + g; } return s; }"
				  "int mk2(int n) { int s = 0; for (int i = 0; i < n; ++i) { K k(i); P p(i); s += k.a + p.a + f(0) + make_shared<K>(i)->m() + make_shared<P>(i)->a; } return s; }"
				  "int ag(int n) { int s = 0; for (int i = 0; i < n; ++i) { A k{i, 2}; D d; s += k.a + k.b + d.a; } return s; } }", "say(Q::mk(3)); say(Q::mk2(3)); say(Q::ag(3)); say(g);" } },
				{ "from a namespace's method", "52844 52844 ", { "namespace Q { class M { int w = 3; int mk(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += K(i).a + P(i).a + w + g; } return s; } } }", "Q::M m; say(m.mk(4)); say(m.mk(4));" } },
				{ "from the program", "1 101 202 1002 2 1 1 101 204 1003 2 1 1 101 206 1004 2 1 ", { "void run() { for (int i = 0; i < 3; ++i) { Q::K k(i); say(g); say(f(1)); say(P(i).a); Q::A z{i, 2}; say(k.b + z.a + Q::S(2).a); say(z.b); say(g); } }", "run();" } },
				{ "a constructor that throws", "14 14 15 15 no 7 1 100 17 17 ", { "namespace T { class E { int a = 0; E(int x) { a = x; for (int j = 0; j < 2; ++j) { a += g; } if (x == 2) { throw `no ${g}`; } } } }"
				  "void run() { for (int i = 0; i < 4; ++i) { try { T::E e(i); say(e.a); say(T::E(i).a); } catch (e) { say(e); say(g); say(f(0)); } } }", "run();" } },
				{ "one that makes another namespace's", "12209 1 12213 1 12217 1 ", { "namespace T { class E { int a = 0; E(int x) { a = Q::K(x).a + P(x).a + g; } } } void run() { for (int i = 0; i < 3; ++i) { say(T::E(i).a); say(g); } }", "run();" } },
				{ "a base in another namespace", "12000 12014 18000 1 12002 12016 18002 1 12004 12018 18004 1 ", { "namespace T { class E : Q::K { int c = g; E(int x) : Q::K(x) { c += g + a; } } }"
				  "void run() { for (int i = 0; i < 3; ++i) { T::E e(i); say(e.a); say(e.c); say(e.m()); say(g); } }", "run();" } },
				{ "a default argument that names the namespace", "28 28 1 30 30 1 32 32 1 ", { "namespace T { class E { int a = 0; E(int x, int y = g * 2) { for (int j = 0; j < 2; ++j) { a += x + y; } } } }"
				  "void run() { for (int i = 0; i < 3; ++i) { say(T::E(i).a); T::E e(i); say(e.a); say(g); } }", "run();" } },
				{ "a destructor beside it", "17 ~17/7 1 18 ~18/7 1 19 ~19/7 1 ", { "namespace T { class E { int a = 0; E(int x) { a = x + g; } ~E() { o += `~${a}/${g} `; } } } void run() { for (int i = 0; i < 3; ++i) { { T::E e(i + 10); say(e.a); } say(g); } }", "run();" } },
				{ "a lambda it keeps", "1 1 1 7 8 9 ", { "namespace T { class E { var h = null; E(int x) { int k = x; h = [=]() { return k + g; }; } } } var kept = [];"
				  "void run() { for (int i = 0; i < 3; ++i) { T::E e(i); kept.push(e.h); say(g); } for (auto& h : kept) { say(h()); } }", "run();" } },
				{ "its class declared again", "0 2 1 2 2 2 0 9 10 9 20 9 ", { "void run() { for (int i = 0; i < 3; ++i) { say(Q::S(i).a); Q::S k(i); say(k.b); } }", "run();", "namespace Q { class S { int a = 0; int b = 0; int c = 9; S(int x) { a = x * 10; b = c; } } }", "run();" } },
				{ "a program class of its name", "6 6 153 6 ", { "namespace T { class S { int a = 0; S(int x) { a = x + 1; } } int run() { int s = 0; for (int i = 0; i < 3; ++i) { s += S(i).a; } return s; } } say(T::run());",
				  "class S { int a = 0; S(int x) { a = x + 50; } } int run() { int s = 0; for (int i = 0; i < 3; ++i) { s += S(i).a; } return s; }", "say(T::run()); say(run()); say(T::run());" } },
				{ "one through another", "0 1 1 1 2 1 3 1 ", { "namespace U { int g = 1; class E { int d = 0; E(int x) { if (x > 0) { d = E(x - 1).d + g; } } } } void run() { for (int i = 0; i < 4; ++i) { say(U::E(i).d); say(g); } }", "run();" } },
				{ "pushed", "0 1 2 3 0 1 2 3 12006 ", { "void run() { array<Q::S> xs; for (int i = 0; i < 4; ++i) { xs.push(Q::S(i)); } for (auto& s : xs) { say(s.a); } }"
				  "namespace Q { void run() { array<S> xs; array<K> ks; for (int i = 0; i < 4; ++i) { xs.push(S(i)); ks.push(K(i)); } for (auto& s : xs) { say(s.a); } say(ks[3].a); } }", "run(); Q::run();" } },
				{ "from a coroutine", "12202 1 12206 1 12202 1 12206 1 ", { "namespace Q { coroutine int co(int n) { for (int i = 0; i < n; ++i) { K k(i); yield k.a + P(i).a; } } } coroutine int cp(int n) { for (int i = 0; i < n; ++i) { Q::K k(i); yield k.a + P(i).a; } }",
				  "for (int v : Q::co(2)) { say(v); say(g); } for (int v : cp(2)) { say(v); say(g); }" } },
			};
			for (const row& r : rows) {
				drive([&](engine& e) {
					e.execute(head);
					for (const std::string& source : r.sources) { e.execute(source); }
					return e.execute("o;").as_string();
				}, {}, r.expected, r.what);
			}
			// a class of a run the host gave variables: its constructor stands in the program's scope, where those are not
			drive([](engine& e) {
				std::string result;
				e.execute("int g = 1;");
				for (const script_int k : { script_int(5), script_int(9) }) { result += e.execute("class R { int a = 0; R(int x) { for (int j = 0; j < 2; ++j) { a += x + g; } } } int s = 0; for (int i = 0; i < 3; ++i) { s += R(i).a * k; R r(i); s += r.a; } `${s} `;", {{"k", script_value(k, &e)}}).as_string(); }
				return result;
			}, {}, "72 120 ", "a class of a run the host gave variables");
		});

		// A coroutine runs where it was written, a method's as a method: each resume finds what its names mean by then
		test("a_coroutine_finds_its_names_at_every_resume", [this]() {
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; }";
			const std::string program = "int x = 7; int f(int a) { return a + 100; }";
			struct row { std::string what, expected; std::vector<std::string> sources; };
			const std::vector<row> rows = {
				{ "a field gained ahead of the others", "2 3 4 5 s 5 ", { "class K { int v = 1; coroutine int g() { for (int i = 0; i < 4; ++i) { v += 1; yield v; } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { string s = \"s\"; int v = 1; coroutine int g() { for (int i = 0; i < 4; ++i) { v += 1; yield v; } } }", "say(h.next()); say(h.next()); say(k.s); say(k.v);" } },
				{ "the class gains the program's names", "109 110 1002 1003 9 1002 ", { program, "class K { int v = 1; coroutine int g() { for (int i = 0; i < 6; ++i) { x += 1; yield x + f(v); } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { int v = 1; int x = 1000; int f(int a) { return a; } coroutine int g() { yield 0; } }", "say(h.next()); say(h.next()); say(x); say(k.x);" } },
				{ "a constant, its new value and the class's own", "3 3 3 3 7 3 ", { "const int C = 3; class K { int v = 1; coroutine int g() { for (int i = 0; i < 4; ++i) { yield v * C; } } } coroutine int h() { for (int i = 0; i < 4; ++i) { yield C; } } var a = K().g(); var b = h(); say(a.next()); say(b.next());",
				  "const int C = 5;", "say(a.next()); say(b.next());", "class K { int v = 1; int C = 7; coroutine int g() { yield 0; } }", "say(a.next()); say(b.next());" } },
				{ "a program variable declared again", "8 9 10 50 ", { program, "class K { coroutine int g() { for (int i = 0; i < 6; ++i) { x += 1; yield x; } } } var h = K().g(); say(h.next());", "int x = 50;", "say(h.next()); say(h.next()); say(x);" } },
				{ "a function declared later", "1 40 ", { "int G = 1; class K { coroutine int g() { yield G; yield late(); } } int late() { return 40; } var h = K().g(); say(h.next()); G = 5; say(h.next());" } },
				{ "a base's coroutine on two receivers", "22 29 33 39 44 49 ", { "class B { int v = 1; int m() { return v; } coroutine int g() { for (int i = 0; i < 3; ++i) { v += 1; yield v * 10 + m(); } } } class D : B { int d = 9; override int m() { return d; } }"
				  "var a = B(); var b = D(); var ha = a.g(); var hb = b.g(); for (int i = 0; i < 3; ++i) { say(ha.next()); say(hb.next()); }" } },
				{ "a derived class's field of the program's name", "8 501 9 502 10 503 10 ", { program, "class B { coroutine int g() { for (int i = 0; i < 3; ++i) { x += 1; yield x; } } } class D : B { int x = 500; } var ha = B().g(); var hb = D().g();"
				  "for (int i = 0; i < 3; ++i) { say(ha.next()); say(hb.next()); } say(x);" } },
				{ "private members, super:: and this", "5 23 9 ", { "class B { protected: int p = 2; public: int m() { return 1; } } class D : B { private: int q = 3; int sib(int a) { return a * q; } public: override int m() { return 7; }"
				  "coroutine int g() { yield p + q; q += 1; yield sib(p) + super::m() + this.m() + m(); this.q = 9; yield q; } } for (int v : D().g()) { say(v); }" } },
				{ "defaults that name fields", "5 13 <4> 1 9 x ", { "class K { int v = 4; coroutine int g(int a = v + 1, string s = `<${v}>`) { yield a; v = 8; yield a + v; say(s); } } for (int v : K().g()) { say(v); } for (int v : K().g(1, \"x\")) { say(v); }" } },
				{ "defaults and names of a namespace", "5005 105 107 101 ", { "namespace N { int v = 100; int f() { return v; } class K { int v = 4; coroutine int g(int a = v + 1) { v = 5; yield a * 1000 + v; yield f() + v; v += 1; ::N::v += 1; yield f() + v; } } } for (int v : N::K().g()) { say(v); } say(N::v);" } },
				{ "lambdas that outlive their resume", "10 10 1102 1002 2 11 1203 1003 3 1304 1005 4 1405 1107 5 ", { "var kept = []; class K { int v = 1; coroutine int g() { int n = 10; for (int i = 0; i < 3; ++i) { kept.push([&]() { n += 1; v += 1; return n * 100 + v; });"
				  "kept.push([=]() { return n * 100 + v + i; }); kept.push([this]() { return v; }); yield n; } } } var h = K().g(); say(h.next()); say(h.next()); say(kept[0]()); say(kept[1]()); say(kept[2]()); say(h.next()); h = null; for (auto& f : kept) { say(f()); }" } },
				{ "a coroutine in a function", "1008 1009 101 9 ", { program, "var mk() { int f(int a) { return a + 1000; } coroutine int g(int n) { for (int i = 0; i < n; ++i) { x += 1; yield f(x); } } return g(3); } var h = mk(); say(h.next()); say(h.next()); say(f(1)); say(x);" } },
				{ "a coroutine in a block, resumed where a block has its name", "6 7 50 7 ", { "int x = 5; { coroutine int g() { for (int i = 0; i < 3; ++i) { x += 1; yield x; } } var h = g(); say(h.next()); { int x = 50; say(h.next()); say(x); } } say(x);" } },
				{ "a coroutine in a block, its parameter named as the block's variable", "51 52 50 5 ", { "int x = 5; { int x = 50; coroutine int g(int x) { for (int i = 0; i < 3; ++i) { x += 1; yield x; } } var h = g(x); say(h.next()); say(h.next()); say(x); } say(x);" } },
				{ "a namespace's class and coroutine", "43 43 45 45 44 9 ", { program, "namespace N { int x = 40; int f(int a) { return a + 1; } class K { int v = 1; coroutine int g() { for (int i = 0; i < 3; ++i) { x += 1; yield f(x) + v; } } }"
				  "coroutine int c() { for (int i = 0; i < 3; ++i) { x += 1; yield f(x); } } } var h = N::K().g(); var c = N::c(); say(h.next()); say(c.next());", "namespace N { int y = 0; }", "int x = 9;", "say(h.next()); say(c.next()); say(N::x); say(x);" } },
				{ "a static gained while a static coroutine waits", "108 901 902 8 902 ", { program, "class K { static int y = 1; static coroutine int g() { for (int i = 0; i < 4; ++i) { x += y; yield f(x); } } } var h = K::g(); say(h.next());",
				  "class K { static int y = 1; static int x = 900; static int f(int a) { return a; } static coroutine int g() { yield 0; } }", "say(h.next()); say(h.next()); say(x); say(K::x);" } },
				{ "a throw caught across a yield", "1 20 t2 2 30 t3 3 40 t4 ~K end ", { "class K { int v = 1; void bad() { v += 1; throw `t${v}`; } coroutine int g() { for (int i = 0; i < 3; ++i) { try { yield v; bad(); } catch (e) { yield v * 10; say(e); } } } ~K() { say(\"~K\"); } }"
				  "for (int v : K().g()) { say(v); } say(\"end\");" } },
				{ "an uncaught throw and the receiver's end", "1 t2 true ~K2 end ", { "class K { int v = 1; coroutine int g() { yield v; v += 1; throw `t${v}`; } ~K() { say(`~K${v}`); } } { var h = K().g(); say(h.next()); try { h.next(); } catch (e) { say(e); } say(h.done()); } say(\"end\");" } },
				{ "objects a dropped and a finished one held", "| ~2 ~1 ~K ~9 | ~2 ~1 | ~K ~9 ", { "class D { int i = 0; D(int a) { i = a; } ~D() { say(`~${i}`); } } class K { D f = D(9); coroutine int g() { D a(1); yield a.i; { D b(2); yield b.i + a.i; } yield f.i; } ~K() { say(\"~K\"); } }",
				  "{ var h = K().g(); h.next(); h.next(); say(\"|\"); } say(\"|\"); { var h = K().g(); while (!h.done()) { h.next(); } say(\"|\"); }" } },
				{ "one that runs its class's others", "4 6 2 3 8 ", { "class T { int v = 1; coroutine int in(int n) { for (int i = 0; i < n; ++i) { v += 1; yield v; } } coroutine int out() { for (int a : in(2)) { yield a * 2; } T t; for (int a : t.in(2)) { v += a; yield a; } yield v; } } for (int v : T().out()) { say(v); }" } },
				{ "container fields between resumes", "3 4 9 20 36 58 012345 [17, 6, 1, 1, 1, 1] ", { "class K { array<int> a = [1, 2, 3]; map<string, int> m = {\"k\": 1}; string s = \"\"; coroutine int g() { for (int i = 0; i < 6; ++i) { a[i % a.size()] += i; m[\"k\"] += a[0]; s += `${i}`; if (i == 2) { a = [5, 6]; }"
				  "yield a[0] + m[\"k\"]; } } } var k = K(); for (int v : k.g()) { say(v); k.a.push(1); } say(k.s); say(k.a);" } },
				{ "a field's type changes", "4 6 8.0 6.5 3.25 ", { "class K { int v = 1; coroutine auto g() { for (int i = 0; i < 6; ++i) { v += 1; yield v * 2; } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { float v = 1.5; coroutine int g() { yield 0; } }", "say(h.next()); k.v = 2.25; say(h.next()); say(k.v);" } },
				{ "a field dropped", "2 3 Undefined variable 'v' (not a field of 'this') true ", { "class K { int v = 1; coroutine int g() { for (int i = 0; i < 6; ++i) { v += 1; yield v; } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { int w = 3; coroutine int g() { yield 0; } }", "try { say(h.next()); } catch (e) { say(e); } say(h.done());" } },
				{ "a field dropped, the program's left", "2 3 71 72 72 ", { "int v = 70;", "class K { int v = 1; coroutine int g() { for (int i = 0; i < 6; ++i) { v += 1; yield v; } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { int w = 3; coroutine int g() { yield 0; } }", "say(h.next()); say(h.next()); say(v);" } },
				{ "a method defined anew, then dropped", "1 2 200 -3 ", { "int s(int a) { return -a; }", "class K { int v = 1; int s(int a) { return a + v; } coroutine int g() { for (int i = 0; i < 6; ++i) { yield s(i); } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());",
				  "class K { int v = 1; int s(int a) { return a * 100; } coroutine int g() { yield 0; } }", "say(h.next());", "class K { int v = 1; coroutine int g() { yield 0; } }", "say(h.next());" } },
				{ "a function defined anew, then taken by the class", "1 1 1007 7300 7400 ", { "int s(int a) { return -a; } int u(int a) { for (int j = 0; j < 2; ++j) { a += j; } return a; }",
				  "class K { int v = 1; coroutine int g() { for (int i = 0; i < 9; ++i) { yield s(i) + u(i); } } } var k = K(); var h = k.g(); say(h.next()); say(h.next());", "int s(int a) { return 1000; } int u(int a) { return 7; }", "say(h.next());",
				  "class K { int v = 1; int s(int a) { return a * 100; } int u(int a) { return 7000; } coroutine int g() { yield 0; } }", "say(h.next()); say(h.next());" } },
				{ "saved while it waits", "2 3 | 4 5 | 4 5 7 ", { "int G = 1; class K { int v = 1; coroutine int g() { for (int i = 0; i < 4; ++i) { v += G; yield v; } } } var h = K().g(); say(h.next()); say(h.next()); say(\"|\"); auto bytes = to_binary(h); say(h.next()); say(h.next()); say(\"|\");"
				  "auto again = from_binary(bytes); say(again.next()); say(again.next()); G = 2; again = from_binary(bytes); again.next(); say(again.next());" } },
			};
			for (const auto& [what, expected, sources] : rows) {
				drive([&head, &sources](engine& e) {
					e.execute(head);
					for (const std::string& source : sources) { e.execute(source); }
					return e.execute("o;").as_string();
				}, {}, expected, what);
			}
		});

		test("a_coroutine_methods_calls_find_their_functions_once", [this]() {
			auto eng = make_default_engine();
			jai::detail::engine_access::register_vm(*eng, true);
			jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never);
			stdlib::register_all(eng);
			const std::string work = "{ int r = x; for (int j = 0; j < 2; ++j) { r += j; } return r; }";
			const std::string loop = "(int n) { for (int i = 0; i < n; ++i) { G += 1; yield f(i) + G; } } ";
			eng->execute("int G = 0; int f(int x) " + work + " coroutine int alone" + loop + " class K { int v = 0; int sib(int x) " + work + " coroutine int g(int n) { for (int i = 0; i < n; ++i) { v += G; yield f(i) + sib(i); } } }"
			             "int free(int n) { int s = 0; for (int a : alone(n)) { s += a; } return s; } int method(int n) { K k; int s = 0; for (int a : k.g(n)) { s += a; } return s; }");
			for (const std::string caller : { "free", "method" }) {
				const auto general = [&](const std::string& passes) {
					const auto before = jai::detail::engine_access::cells_counters(*eng).general_named_calls;
					eng->execute(caller + "(" + passes + ");");
					return jai::detail::engine_access::cells_counters(*eng).general_named_calls - before;
				};
				general("40");
				const auto few = general("2");
				check_eq(few, general("200"), caller + ": a pass makes no general call");
			}
		});

		test("a_rolled_back_sandbox_leaves_no_cell_behind", [this]() {
			drive([](engine& e) {
				e.execute("int g = 1; void put(int v) { g = v; ++g; } for (int i = 0; i < 4; ++i) { put(i); }");
				auto before = e.snapshot();
				std::string out = e.execute("put(50); int fresh = 7; void other(int v) { fresh = v; g += v; } other(3); other(4); `${g} ${fresh}`;").as_string();
				before.rollback();
				out += e.execute("`|${g}`;").as_string();
				return out;
			}, {});
		});

		test("a_host_variable_is_written_through_to_the_host", [this]() {
			drive([](engine& e) {
				auto count = std::make_shared<int64_t>(5);
				auto scale = std::make_shared<double>(1.5);
				e.add_global_ref("host_count", *count);
				e.add_global_ref("host_scale", *scale);
				std::string out = e.execute("extern int host_count; extern float host_scale; void put(int v) { host_count = v; host_count += 2; ++host_count; host_scale = v; host_scale *= 0.5; host_scale++; }"
				                            " for (int i = 0; i < 5; ++i) { put(i); } `${host_count} ${host_scale}`;").as_string();
				*count = 100;
				out += e.execute("host_count += 1; `|${host_count}`;").as_string();
				return out + "|" + std::to_string(*count) + "|" + std::to_string(*scale);
			}, {"'host_count' STORE", "'host_scale' COMPOUND_STORE", "'host_count' INCDEC"});
		});

		test("a_parallel_body_writes_no_program_variable_and_its_own_by_the_same_rules", [this]() {
			same(R"(
				int hits = 0; int unit = 2;
				int seen(int v) { hits = hits + v; hits += 1; ++hits; return hits; }
				int own(int n) { int k = 0; for (int i = 0; i < n; ++i) { k += i * unit; } return k; }
				string out = `${seen(1)} `;
				array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
				try { parallel_for (auto& v : xs) { v = seen(v); } } catch (e) { out += `${e} `; }
				out += `${hits} ${seen(1)} `;
				parallel_for (auto& v : xs) { v = own(v); }
				unit = 3; seen(5);
				parallel_for (auto& v : xs) { v += own(v % 5); }
				out + `${xs} ${hits}`;
			)", {"'hits' STORE", "'hits' COMPOUND_STORE", "'hits' INCDEC"});
		});

		test("a_text_grown_past_the_memory_cap_is_the_same_error", [this]() {
			drive([](engine& e) {
				e.memory_cap(size_t(1) << 20);
				return e.execute("string text = \"0123456789abcdef\"; void grow() { text += text; } string out = \"\"; try { for (int i = 0; i < 30; ++i) { grow(); } } catch (e) { out = `${e}`; } text = \"\"; out;").as_string();
			}, {"'text' COMPOUND_STORE"});
		});

		test("a_coroutine_and_a_block_scope_write_what_they_name", [this]() {
			same(R"(
				int g = 0; string trail = "";
				coroutine int walk(int n) { for (int i = 0; i < n; ++i) { g = i * 10; g += 1; yield g; ++g; trail += `${g},`; } }
				auto a = walk(4); auto b = walk(6);
				for (int i = 0; i < 4; ++i) { int x = a.next(); int y = b.next(); trail += `${x}/${y};`; }
				void scoped(int v) { int g2 = v; { int g = 5; auto f = [&g]() { g = g + 1; g += 1; return ++g; }; g2 += f() + f(); } g = g2; }
				for (int i = 0; i < 4; ++i) { scoped(i); trail += `${g} `; }
				trail;
			)", {"'g' STORE", "'trail' COMPOUND_STORE"});
		});

		// C::n, ns::n and ns::C::n: a name row keeps the cell, and every read and write answers as the bare name's
		test("a_qualified_name_reads_and_writes_as_a_bare_one", [this]() {
			const std::string variables = "int gi = 1; float gf = 1.5; bool gb = false; char gc = 'a'; string gs = \"s\"; Mode gm = Mode::off; var gv = 0; utf8_string gu = \"u\"; shared_ptr<Node> gh = make_shared<Node>(1); var gd = null; "
			                              "array<int> ga = [1, 2]; map<string, int> gt = {\"a\": 1}; array<float> fa = [0.5, 1.5]; Node node = Node(4);";
			const std::string body = R"JAI(
				void ints(int v) { $gi = v; $gi += 2; $gi -= 1; $gi *= 3; $gi /= 2; $gi %= 1000; $gi &= 511; $gi |= 1024; $gi ^= 3; $gi <<= 2; $gi >>= 1; ++$gi; $gi--; $gi = $gi + 1; }
				void floats(float v) { $gf = v; $gf += 2; $gf -= 0.5; $gf *= 3; $gf /= 2; $gf %= 100; ++$gf; $gf--; $gf = 3; $gf = $gf + $gi; $gf += $gi; }
				void rest(int v) { $gb = v > 3; $gc = 'b'; $gs = "t"; $gs += "u"; $gs += 'c'; $gs = $gs + "x"; $gm = v % 2 == 0 ? Mode::on : Mode::idle; $gu = $gu; $gu += "v"; }
				void handles(int v) { $gh = make_shared<Node>(v); if (v % 3 == 0) { $gh = null; } $gd = $gh; if (v % 4 == 0) { $gd = null; } $ga = [v, v + 1]; $gt = {"b": v}; $ga.push(v); $ga[0] = v + 7; $ga[1] += v; $fa[v % 2] += 0.5; $node = Node(v); $node.n += 1; }
				string vars(int v) { string r = ""; $gv = v; r += `${$gv} `; $gv = 2.5; r += `${$gv} `; $gv += 1; r += `${$gv} `; $gv = "text"; $gv += "!"; r += `${$gv} `; $gv = true; r += `${$gv} `; $gv = Mode::on; r += `${$gv} `; $gv = null; r += `${$gv} `; $gv = [v]; r += `${$gv} `; $gv = v; $gv++; --$gv; r += `${$gv}`; return r; }
				string values(int v) {
					int a = ($gi = v); float f = ($gf = v); int b = ($gi += 3); int c = $gi++; int d = ++$gi; int e = $gi--; int g = --$gi; string s = ($gs = "q"); string t = ($gs += "r"); float h = $gf++; float i = --$gf;
					bool k = ($gb = !$gb); var w = ($gv = "z"); var y = ($gv = null); shared_ptr<Node> n = ($gh = make_shared<Node>(v)); array<int> q = ($ga = [v]); q.push(9);
					float chain = ($gf = ($gi = 7)); int own = ($gi = 5) + ($gi += $gi++) + $gi;
					return `${a} ${f} ${b} ${c} ${d} ${e} ${g} ${s} ${t} ${h} ${i} ${k} ${w} ${y} ${n->n} ${q} ${$ga} ${chain} ${own} ${$gi} ${$gf}`;
				}
				float reads(int n) { float t = 0; for (int i = 0; i < n; ++i) { t += $gi + $gf * 2 + $ga[i % $ga.size()] + $ga[0] + $ga.size() + $fa[i & 1] + $gs.size(); if ($gb && $gm != Mode::off && $gi < 1000) { t += $ga.back(); } if ($gc == 'b') { t += $node.n; } if ($gh != null) { t += $gh->n; } } return t; }
				string out = "";
				for (int i = 0; i < 6; ++i) { ints(i * 7); floats(i * 1.25); rest(i); handles(i); out += `${$gi} ${$gf} ${$gb} ${$gc} ${$gs} ${$gm} ${$gu} ${$gh == null ? -1 : $gh->n} ${$gd == null ? -1 : $gd->n} ${$ga} ${$fa} ${$node.n} ${$gt["b"]} ${reads(9)} ${vars(i)} | ${values(i)} ${reads(3)}\n`; }
				out;
			)JAI";
			std::string statics = "static " + variables;
			for (size_t at = 0; (at = statics.find("; ", at)) != std::string::npos; at += 2) { statics.insert(at + 2, "static "); }
			const std::string head = "enum Mode { off, on, idle } class Node { int n = 0; Node(int a) { n = a; } }";
			for (const auto& [declared, prefix] : std::vector<std::pair<std::string, std::string>>{ { variables, "" }, { "class S { " + statics + " }", "S::" }, { "namespace N { " + variables + " }", "N::" }, { "namespace N { class S { " + statics + " } }", "N::S::" } }) {
				std::vector<std::string> sites;
				for (const char* name : { "gi", "gf", "gs", "gv" }) { sites.push_back("'" + prefix + name + "' " + (prefix.empty() ? "STORE" : "SET_STATIC")); }
				for (const char* name : { "gi", "gf", "gs" }) { sites.push_back("'" + prefix + name + "' " + (prefix.empty() ? "COMPOUND_STORE" : "MEMBER_COMPOUND")); }
				same(head + declared + spelled(body, prefix), sites);
			}
		});

		test("a_qualified_name_keeps_its_order_its_access_and_its_errors", [this]() {
			same(R"JAI(
				string told = "";
				class P { private: static int hid = 3; static string htext = "h"; protected: static int mid = 4; public: static int open = 5; static int grab() { P::hid += 1; ++P::hid; P::hid = P::hid + 1; P::htext += "x"; return P::hid + P::mid + P::htext.size(); } int inst() { P::hid += 2; return P::hid; } }
				class Q : P { static int up() { Q::mid += 2; P::mid = P::mid + 1; Q::open += 1; return Q::mid + Q::open; } int own() { ++Q::mid; return Q::mid; } }
				string out = "";
				for (int i = 0; i < 5; ++i) { P p; Q q; out += `${P::grab()} ${p.inst()} ${Q::up()} ${q.own()} ${P::open} ${Q::open};`; }
				told += `${out}\n`;
				int bump(int by) { P::open = P::open * 2 + by; return by; }
				int order(int n) { int t = 0; for (int i = 0; i < n; ++i) { P::open = 1; P::open += bump(i); t = t * 3 + P::open; P::open = P::open + bump(i); t += P::open; P::open += P::open++ + ++P::open; t += P::open; t += P::open-- - --P::open; int k = P::open++; t += k; } return t; }
				told += `${order(6)}\n`;
				void tries(int v, function<void()> f) { try { f(); out += "ok;"; } catch (e) { out += `${e};`; } }
				out = "";
				for (int i = 0; i < 3; ++i) {
					P::open = 9223372036854775806;
					tries(0, []() { P::open += 5; }); out += `${P::open} `;
					tries(0, []() { ++P::open; ++P::open; }); out += `${P::open} `;
					tries(0, []() { int z = 0; P::open /= z; }); out += `${P::open} `;
					tries(0, []() { int z = 0; P::open = P::open % z; }); out += `${P::open} `;
					tries(0, []() { P::open -= 3; P::open *= 9; }); out += `${P::open} `;
				}
				told += `${out}\n`;
				told;
			)JAI", {"'P::open' MEMBER_COMPOUND", "'P::hid' SET_STATIC"});
		});

		test("a_qualified_name_in_scopes_references_containers_coroutines_and_a_parallel_body", [this]() {
			same(R"JAI(
				string told = "";
				namespace N { int n = 1; var v = 0; array<int> xs = [1, 2, 3]; map<string, int> m = {"a": 1}; string s = "abc"; function<int(int)> f = [](int a) { return a + n; }; const int K = 7; class C { static int n = 5; static const float F = 2.5; static array<string> names = ["p", "q"]; static map<int, int> tab = {1: 2}; } namespace M { int n = 100; int up() { N::M::n += 1; M::n += 1; return N::n + n; } } }
				class C { static int n = 50; static var v = "t"; static N::C held = N::C(); }
				string out = "";
				int shared_all(int n) { int k = 0; auto up = [&]() { k += N::n; N::n += 1; C::n -= 1; return k; }; for (int i = 0; i < n; ++i) { up(); k += C::n; } return k; }
				coroutine int walk(int n) { for (int i = 0; i < n; ++i) { N::n = i; N::C::n += i; yield N::n + N::C::n + N::K; ++N::n; C::n += N::n; } }
				auto a = walk(5); auto b = walk(5);
				for (int i = 0; i < 5; ++i) { int x = a.next(); int y = b.next(); out += `${x} ${y} ${shared_all(3)} ${N::M::up()};`; }
				told += `${out}\n`; out = "";
				void refs(int i) { int& r = N::n; r += 1; N::n += 1; int& q = C::n; q = q + 1; ++C::n; var& w = N::v; w = i; N::v = `${i}x`; out += `${r} ${N::n} ${q} ${C::n} ${w} ${N::v};`; auto g = [&r]() { return r + N::n; }; out += `${g()};`; }
				for (int i = 0; i < 4; ++i) { refs(i); }
				told += `${out}\n`; out = "";
				float box(int n) { float t = 0; for (int i = 0; i < n; ++i) { N::xs[i % 3] = i; N::xs[i % 3] += 2; t += N::xs[(i + 1) % 3] + N::xs.size(); N::m["a"] += i; N::m["b"] = i; t += N::m["a"] + N::m.size(); if (N::m.contains("b")) { t += N::m["b"]; } N::C::names[i & 1] += "z"; t += N::C::names[0].size(); N::C::tab[i] = i; t += N::C::tab.size() + N::C::F * N::K; t += N::f(i); if (N::s[i % 3] == 'b') { t += 1; } N::xs.push(i); N::xs.pop(); for (auto& x : N::xs) { x += 1; } } return t; }
				told += `${box(9)} ${N::xs} ${N::m} ${N::C::names} ${N::C::tab}` + "\n";
				int deep(int n) { if (n == 0) { return 0; } N::n += 1; int r = deep(n - 1); C::v = n; return r + N::n; }
				told += `${deep(6)} ${C::v}` + "\n";
				array<int> par = [1, 2, 3, 4, 5, 6, 7, 8]; N::n = 3; C::n = 4;
				parallel_for (auto& x : par) { x = x * N::n + C::n + N::K + N::xs[x % 3] + N::xs.size() + N::C::n; }
				told += `${par}\n`;
				int late(int n) { int t = 0; for (int i = 0; i < n; ++i) { if (i % 2 == 0) { t += N::n; } else { N::n = t; } while (N::n > 40) { N::n -= 7; } switch (N::n) { case 3: t += 1; break; case 5: t += 2; break; default: t += 3; } } return t; }
				told += `${late(20)}\n`;
				told;
			)JAI", {"'N::n' MEMBER_COMPOUND", "'N::M::n' MEMBER_COMPOUND", "'N::C::n' MEMBER_COMPOUND"});
		});

		// The number stands in a field, an entry or an element, no cell of its own: the store, the step and the postfix are told by the qualified op's own fields
		test("a_qualified_reference_to_a_field_an_entry_or_an_element_is_written_as_a_bare_one", [this]() {
			std::string source = R"JAI(
				class Pod { int i = 1; float f = 1.5; string s = "s"; static int k = 1; } string told = ""; int count = 1;
				namespace N {
					Pod pod; map<string, int> m = {"k": 1}; map<string, float> mf = {"k": 1.5}; array<int> xs = [1, 2]; array<float> fs = [1.5, 2.5]; var v = [1, 2.5]; int n = 1; float g = 1.5;
					int& field = pod.i; auto& afield = pod.i; float& ffield = pod.f; int& entry = m["k"]; auto& aentry = m["k"]; auto& fentry = mf["k"]; int& element = xs[1]; auto& aelement = xs[0]; float& felement = fs[1];
					auto& open = v[1]; int& plain = n; float& fplain = g; auto& outer = count; auto& shared = Pod::k; auto& text = pod.s; var c = 1; int& r = c;
				}
			)JAI";
			std::vector<std::string> sites;
			std::string calls;
			for (const std::string name : { "field", "afield", "entry", "aentry", "element", "aelement", "open", "plain", "outer", "shared", "ffield", "fentry", "felement", "fplain" }) {
				source += spelled("string w" + name + "(int v) { string r = \"\"; $ = v; r += `${$} `; $ += 2; r += `${$} `; $ -= 5; $ *= 3; ++$; r += `${$} `; $--; r += `${$} `; "
				                  "var a = ($ = v + 4); var b = ($ += 3); var c = $++; var d = ++$; var e = $--; var g = --$; return `${r}${a} ${b} ${c} ${d} ${e} ${g} ${$}\\n`; }\n", "N::" + name);
				calls += "told += `" + name + " ${w" + name + "(i)}`; ";
				sites.push_back("'N::" + name + "' SET_STATIC");
				sites.push_back("'N::" + name + "' MEMBER_COMPOUND");
			}
			source += "void texts(int v) { N::text = `${v}`; N::text += \"b\"; N::text += 'c'; told += N::text; } "
			          "void judged() { int w = 0; var v = [0.5]; float& z = v[0]; N::r += 1; } "   // z's slot says nothing of N::r
			          "for (int i = 0; i < 4; ++i) { " + calls + "texts(i); N::c = 2.5; try { judged(); told += \"wrote\"; } catch (e) { told += `${e}`; } told += `${N::c}`; } "
			          "told + `${N::pod.i} ${N::pod.f} ${N::m} ${N::mf} ${N::xs} ${N::fs} ${N::v} ${N::n} ${N::g} ${count} ${Pod::k}`;";
			same(source, sites);
			// the store's value is what the referent now holds
			drive([](engine& e) {
				return e.execute("class V { int n = 1; V(int a) { n = a; } } class Pod { float f = 1.5; V v = V(5); array<int> xs = [5]; } namespace N { Pod p; float& f = p.f; auto& v = p.v; auto& xs = p.xs; } "
				                 "string t() { var a = (N::f = 4); var b = (N::v = 7); var c = (N::xs = [1, 2]); b.n += 1; c.push(3); return `${a} ${N::p.f} ${b.n} ${N::p.v.n} ${c} ${N::p.xs}`; } t();").as_string();
			}, {}, "4.0 4.0 8 7 [1, 2, 3] [1, 2]", "the value of a store");
		});

		test("a_static_whose_type_a_reload_changes_takes_the_next_store_in_its_new_type", [this]() {
			const auto of = [](const std::string& type) {
				return "class C { static " + type + " n = 1; static var v = 2.5; static int put(int a) { n = a; v = a; return 0; } static string half() { return `${n / 2} ${v / 2}`; } }";
			};
			const std::string loop = "for (int i = 0; i < 3; ++i) { C::put(5 + 2 * i); out += `${C::half()}, `; C::n = 9; C::v = 7; out += `${C::half()}, `; C::n += 2; C::v += 0.5; out += `${C::half()}; `; }";
			drive([&](engine& e) {
				e.execute("string out = \"\"; " + of("int") + loop);
				e.execute(of("float"));
				e.execute(loop);
				return e.execute("out;").as_string();
			}, {}, "2 2, 4 3, 5 3.75; 3 3, 4 3, 5 3.75; 4 4, 4 3, 5 3.75; 2.5 2, 4.5 3, 5.5 3.75; 3.5 3, 4.5 3, 5.5 3.75; 4.5 4, 4.5 3, 5.5 3.75; ");
		});

		// The class or the namespace changes in one pass of the loop, between the reads and the writes of its variables
		test("a_qualified_name_means_what_is_declared_now", [this]() {
			const std::string body = "string go() { string r = \"\"; for (int i = 0; i < 9; ++i) { change(i); r += `${$n} `; $n += 1; ++$n; if (i % 3 == 0) { $n = i * 10; } $n = $n + change(i + 5) + 1; r += `${$n} ${$xs[0]} ${$xs.size()} ${$t};`; $t += \"z\"; $xs.push(i); } return r; }";
			struct change { std::string declared, again, prefix; };
			const std::string statics = "static int n = 1; static array<int> xs = [1]; static string t = \"a\";", others = "static int n = 100; static array<int> xs = [7, 8]; static string t = \"q\";";
			const std::string variables = "int n = 1; array<int> xs = [1]; string t = \"a\";", again = "int n = 100; array<int> xs = [7, 8]; string t = \"q\";";
			for (const change& c : std::vector<change>{
			         { "class C { " + statics + " }", "class C { " + others + " }", "C::" },
			         { "class B { " + statics + " } class C : B { }", "class C : B { " + others + " }", "C::" },
			         { "class B { " + statics + " } class C : B { }", "class B { " + others + " }", "C::" },
			         { "class B { " + statics + " } class C : B { " + others + " }", "class C : B { }", "C::" },
			         { "class C { " + statics + " }", "class Z { static int n = 2; }", "C::" },
			         { "class C { static var n = 1; static array<int> xs = [1]; static string t = \"a\"; }", "class C { static var n = 2.5; static array<int> xs = [4]; static string t = \"b\"; }", "C::" },
			         { "namespace N { " + variables + " }", "namespace N { " + again + " }", "N::" },
			         { "namespace N { " + variables + " }", "namespace N { int more = 1; }", "N::" },
			         { "namespace N { class C { " + statics + " } }", "namespace N { class C { " + others + " } }", "N::C::" },
			     }) {
				drive([&](engine& e) {
					int calls = 0;
					e.add_function("change", [&](int64_t) -> int64_t { if (++calls == 7 || calls == 10) { e.execute(c.again); } return 0; });
					e.execute(c.declared);
					e.execute(spelled(body, c.prefix));
					return e.execute(spelled("go() + go() + `${$n} ${$xs}`;", c.prefix)).as_string();
				}, { "'" + c.prefix + "n' MEMBER_COMPOUND", "'" + c.prefix + "n' SET_STATIC" }, "", c.declared + " then " + c.again);
			}
		});
	}

private:
	// $name as the variable is spelled: the prefix ahead of it (${ opens a splice)
	static std::string spelled(const std::string& text, const std::string& prefix) {
		std::string result;
		for (size_t i = 0; i < text.size(); ++i) {
			if (text[i] == '$' && i + 1 < text.size() && text[i + 1] != '{') { result += prefix; } else { result += text[i]; }
		}
		return result;
	}

	using program = std::function<std::string(engine&)>;

	std::string run(backend_type backend, int registers, const program& body, std::string* listing = nullptr) {
		auto eng = make_default_engine();
		eng->set_backend(backend);
		eng->import_recheck_interval(0);
		if (registers) { jai::detail::engine_access::register_vm(*eng, true); }
		if (registers == 2) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		stdlib::register_all(eng);
		if (listing) { eng->disassembly_sink([listing](const std::string& text, const std::string&) { *listing += text; }); }
		try { return body(*eng); } catch (const std::exception& error) { return std::string("raised: ") + error.what(); }
	}

	// one answer on the interpreter, the vm and the register form, its hot loops handed over or kept; sites: what its listing holds, a quoted name's SET_NAME
	void drive(const program& body, const std::vector<std::string>& sites, const std::string& stated = "", const std::string& what = "") {
		const std::string expected = run(backend_type::interpreter, 0, body);
		check_true(!expected.empty() && !expected.starts_with("raised: "), "the oracle runs the program to its value: " + expected);
		if (!stated.empty()) { check_eq(stated, expected, what + ": the interpreter"); }
		std::string listing;
		check_eq(expected, run(backend_type::vm, 0, body), what + " vm");
		check_eq(expected, run(backend_type::vm, 1, body), what + " register form");
		check_eq(expected, run(backend_type::vm, 2, body, &listing), what + " register form, loops in registers");
		for (const std::string& site : sites) {
			const std::string word = site.starts_with("'") ? "SET_NAME " + site : site;
			check_true(listing.find(word) != std::string::npos, "the listing holds " + word);
		}
	}

	void same(const std::string& source, const std::vector<std::string>& sites) {
		drive([&source](engine& e) { return e.execute(source).as_string(); }, sites);
	}
};
}

using register_global_store_tests = jai::foundry::tests::register_global_store_tests;
FOUNDRY_REGISTER(register_global_store_tests)
