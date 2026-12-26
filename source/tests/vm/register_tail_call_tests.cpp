#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// `return f(args);` that calls the running body again, in register form: the frame is the next activation (vm_backend::reg_self_tail_call).
// The shipped VM's answer decides: it keeps the same promise through the general call's splice, which the interpreter does not make.
class register_tail_call_tests : public suite {
public:
	register_tail_call_tests() : suite("Register Tail Calls") {}

	void forge_tests() override {
		// the frame goes on inside the register loop: every level but the few its site is warmed by, and none of what is a call
		test("the_levels_go_on_in_registers", [this]() {
			for (const auto& [levels, source] : std::vector<std::pair<unsigned long long, std::string>>{
						{1000, "int f(int n, int acc) { if (n == 0) { return acc; } return f(n - 1, acc + n); } `${f(1000, 0)}`;"},
						{1000, "float f(int n, float x) { if (n == 0) { return x; } float y = x * 0.5; return f(n - 1, y + 1.0); } `${f(1000, 0.0)}`;"},
						{1000, "string f(int n, string s, bool b) { if (n == 0) { return s; } return f(n - 1, s, !b); } f(1000, \"s\", true);"},
						{1000, "class N { int v = 0; } int f(int n, shared_ptr<N> held) { if (n == 0) { return held.v; } auto here = make_shared<N>(); here.v = n; return f(n - 1, here); } `${f(1000, null)}`;"},
						{1000, "int f(array<int>& xs, int i, var last) { if (i == xs.size()) { return last; } return f(xs, i + 1, xs[i]); } array<int> xs; for (int i = 0; i < 1000; ++i) { xs.push(i); } `${f(xs, 0, 0)}`;"},
						{1000, "int f(array<int>& xs, int n, int last) { if (n == 0) { return last; } return f(xs, n - 1, xs[n % 8]); } array<int> xs = [3, 1, 4, 1, 5, 9, 2, 6]; `${f(xs, 1000, 0)}`;"},
						{1000, "int f(array<int>& xs, int n, int last) { if (n == 0) { return last; } return f(xs, n - 1, n % xs.size()); } array<int> xs = [3, 1, 4, 1, 5, 9, 2, 6]; `${f(xs, 1000, 0)}`;"},
						{1000, "int f(array<int>& xs, int n, int last) { if (n == 0) { return last; } int e = xs[n % 8]; return f(xs, n - 1, e); } array<int> xs = [3, 1, 4, 1, 5, 9, 2, 6]; `${f(xs, 1000, 0)}`;"},
						{1000, "array<int> xs = [3, 1, 4, 1, 5, 9, 2, 6]; int f(int n, float last) { if (n == 0) { return cast<int>(last); } return f(n - 1, xs[n % 8] + 0.5); } `${f(1000, 0.0)}`;"},
						{1000, "string f(array<string>& ts, int n, string last) { if (n == 0) { return last; } return f(ts, n - 1, ts[n % 2]); } array<string> ts = [\"a\", \"bb\"]; f(ts, 1000, \"\");"},
						{1000, "class N { int v = 0; } int f(array<shared_ptr<N>>& hs, int n, shared_ptr<N> last) { if (n == 0) { return last.v; } return f(hs, n - 1, hs[n % 2]); } array<shared_ptr<N>> hs = [make_shared<N>(), make_shared<N>()]; hs[1].v = 7; `${f(hs, 1000, null)}`;"},
						{1000, "int less(int n) { int r = n; while (r > n - 1) { r -= 1; } return r; } int f(int n, int acc) { if (n == 0) { return acc; } return f(less(n), acc + 1); } `${f(1000, 0)}`;"},
						{0, "bool even(int n) { if (n == 0) { return true; } return odd(n - 1); } bool odd(int n) { if (n == 0) { return false; } return even(n - 1); } `${even(1000)}`;"},
						{0, "class W { int go(int n) { if (n == 0) { return 1; } return go(n - 1); } } W w = W(); `${w.go(1000)}`;"},
						{0, "int f(int n) { if (n == 0) { return 0; } return 1 + f(n - 1); } `${f(1000)}`;"}}) {
				auto eng = engine_for(way::loops_in_registers);
				eng->execute(source);
				const unsigned long long went_on = jai::detail::engine_access::cells_counters(*eng).reg_tail_calls;
				check_true(levels ? went_on + 8 >= levels && went_on <= levels : went_on == 0, std::to_string(went_on) + " of " + std::to_string(levels) + ": " + source);
			}
		});

		// every argument is computed before any parameter takes one, and takes its parameter's declared type
		test("the_arguments_read_the_parameters_they_replace", [this]() {
			agrees("int f(int a, int b, int n) { if (n == 0) { return a * 100 + b; } return f(b, a, n - 1); } `${f(1, 2, 5)} ${f(1, 2, 3000)}`;", "201 102");
			agrees("int gcd(int a, int b) { if (b == 0) { return a; } return gcd(b, a % b); } int s = 0; for (int i = 1; i < 300; ++i) { s += gcd(i, 1071) * i + gcd(462, i); } `${s}`;", "309360");
			agrees("int f(int n, int acc) { if (n <= 1) { return acc; } return f(n - 1, acc * n % 1000007); } `${f(10, 1)} ${f(2500, 1)}`;", "");
			agrees("float f(float x, int n) { if (n == 0) { return x; } return f(n, n - 1); } `${f(0.5, 3)} ${f(0.5, 0)}`;", "1.0 0.5");
			agrees("var f(var x, int n) { if (n == 0) { return x; } if (n % 2 == 0) { return f(n * 1.5, n - 1); } return f(\"t\" + to_string(n), n - 1); } `${f(true, 4)} ${f(true, 5)} ${f(true, 0)}`;", "t1 t1 true");
			agrees("string f(string s, int n, char c) { if (n == 0) { return s; } return f(s + c, n - 1, s[0]); } `${f(\"ab\", 5, 'z')}`;", "abzaaaa");
			agrees("enum E { A, B, C }\nint f(E e, int n) { if (n == 0) { return cast<int>(e); } return f(e == E::A ? E::B : E::C, n - 1); } `${f(E::A, 1)} ${f(E::A, 9)}`;", "1 2");
			agrees("bool f(function<bool(int)> t, int n) { if (n == 0) { return t(1); } return f(n % 2 == 0 ? [](int x) -> bool { return x > 0; } : t, n - 1); } `${f([](int x) -> bool { return x < 0; }, 4)}`;", "true");
			agrees("float ends(int n, int a) { if (n == 0) { return a; } return ends(n - 1, a + 1); } `${ends(5, 1)}`;", "6.0");
			agrees("void f(int n) { if (n == 0) { return; } hits += n; return f(n - 1); } int hits = 0; f(4000); `${hits}`;", "8002000");
		});

		// an argument that calls: the callee is fixed before it, and what the call does to the parameters is read by the arguments after it
		test("an_argument_that_calls", [this]() {
			agrees("int half(int n) { int r = 0; while (r * 2 < n - 1) { r += 1; } return r; } int f(int n, int acc) { if (n <= 1) { return acc; } return f(half(n), acc + half(n + acc % 3)); } `${f(3000, 0)} ${f(9, 4)}`;", "");
			agrees("int take(int& n) { n -= 1; return n; } int f(int n, int acc) { if (n <= 0) { return acc; } return f(take(n), acc * 7 % 1000003 + n); } `${f(500, 1)}`;", "");
			agrees("int f(int n, int acc) { if (n <= 0) { return acc; } if (n % 5 == 0) { return f(n - 1, f(n / 5, acc)); } return f(n - 1, acc + 1); } `${f(60, 0)}`;", "");
			agrees("function<int(int, int)> hop; int swap_it(int n) { if (n == 4) { hop = [](int p, int q) -> int { return -q; }; } return n - 1; } hop = [](int n, int a) -> int { if (n == 0) { return a; } return hop(swap_it(n), a + n); }; `${hop(9, 0)}`;", "");
			agrees("int bad(int n) { if (n == 3) { throw \"at three\"; } return n - 1; }\nint f(int n, int acc) {\n\tif (n == 0) { return acc; }\n\treturn f(bad(n), acc + 1);\n}\nf(9, 0);", "");
		});

		// an element passed to a by-value parameter is its value when it is evaluated, and a T& parameter's is still the element
		test("an_element_as_an_argument", [this]() {
			agrees("int f(int last, int n) { if (n == 0) { return last; } return f(xs[n % 3], n - 1); } array<int> xs = [4, 5, 6]; `${f(0, 9)} ${f(0, 1000)}`;", "5 5");
			agrees("int bump(int n) { xs[n % 3] += 100; return n - 1; } int f(int last, int n) { if (n <= 0) { return last; } return f(xs[n % 3], bump(n)); } array<int> xs = [4, 5, 6]; `${f(0, 30)} ${xs}`;", "905 [1004, 1005, 1006]");
			agrees("int f(int& at, array<int>& xs, int n) { at += n; if (n == 0) { return at; } return f(xs[n % 3], xs, n - 1); } array<int> xs = [4, 5, 6]; int z = 0; `${f(z, xs, 20)} ${xs} ${z}`;", "");
			agrees("int f(string s, array<string>& ts, int n) { s += \"!\"; if (n == 0) { return s.size(); } return f(ts[n % 2], ts, n - 1); } array<string> ts = [\"a\", \"bb\"]; `${f(\"\", ts, 20)} ${ts}`;", "");
			agrees("class N { int v = 1; } int f(var o, array<N>& ns, int n) { o.v += 1; if (n == 0) { return o.v; } return f(ns[n % 2], ns, n - 1); } array<N> ns = [N(), N()]; `${f(N(), ns, 20)} ${ns[0].v} ${ns[1].v}`;", "");
			agrees("class N { int v = 1; } int f(shared_ptr<N> o, array<shared_ptr<N>>& hs, int n) { o.v += 1; if (n == 0) { return o.v; } return f(hs[n % 2], hs, n - 1); } array<shared_ptr<N>> hs = [make_shared<N>(), make_shared<N>()]; `${f(hs[0], hs, 20)} ${hs[0].v} ${hs[1].v} ${hs[1].use_count()}`;", "");
			agrees("int f(var o, array<var>& vs, int n) { if (n == 0) { return vs.size(); } return f(vs[n % 4], vs, n - 1); } array<var> vs = [1, \"two\", [3], null]; `${f(0, vs, 40)} ${vs}`;", "");
			agrees("float f(float x, array<int>& xs, int n) { if (n == 0) { return x / 2; } return f(xs[n % 3], xs, n - 1); } array<int> xs = [4, 5, 6]; `${f(0.0, xs, 9)}`;", "2.5");
			agrees("int f(int last, array<int>& xs, int n) {\n\tif (n < 0) { return last; }\n\treturn f(xs[n], xs, n + 1);\n}\narray<int> xs = [4, 5, 6, 7, 8, 9]; f(0, xs, 0);", "");
			agrees("int f(int last, array<var>& xs, int n) {\n\tif (n < 0) { return last; }\n\treturn f(xs[n], xs, n + 1);\n}\narray<var> xs = [4, 5, 6, 7, 8, \"text\"]; f(0, xs, 0);", "");
			agrees("int by_value(int x) { x += 1; return x; } int by_name(int& x) { x += 1; return x; } int run(function<int(int)> g, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += by_value(xs[i % 3]) + by_name(xs[i % 3]) + g(xs[i % 3]); } return s; } array<int> xs = [4, 5, 6]; `${run(by_value, 30)} ${xs}`;", "975 [14, 15, 16]");
			agrees("class A { int m(int x) { x += 1; return x; } } class B : A { int m(int x) override { x += 2; return x; } } class C { int m(int& x) { x += 3; return x; } int all(array<int>& xs, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += m(xs[i % 3]); } return s; } }\n"
			       "array<int> xs = [4, 5, 6]; array<shared_ptr<A>> os = [make_shared<A>(), make_shared<B>()]; int run(int n) { int s = 0; C c = C(); for (int i = 0; i < n; ++i) { s += os[i % 2].m(xs[i % 3]) + c.m(xs[i % 3]); } return s + c.all(xs, n); } `${run(30)} ${xs}`;", "2790 [64, 65, 66]");
			agrees("int g(int x) { x += 1; return x; } int run(array<array<int>>& grid, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s * 3 % 1009 + g(grid[i % 2][i % 3]) + g([i, 2, 3][i % 3]); } return s; } array<array<int>> grid = [[4, 5, 6], [7, 8, 9]]; `${run(grid, 30)} ${grid}`;", "756 [[4, 5, 6], [7, 8, 9]]");
			agrees("string log = \"\"; class D { int id = 0; D(int a) { id = a; } ~D() { log += to_string(id); } } array<shared_ptr<D>> two(int n) { return [make_shared<D>(n), make_shared<D>(n + 1)]; } int g(shared_ptr<D> d) { log += \"<\"; int r = d.id; log += \">\"; return r; } "
			       "int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += g(two(i * 2)[0]); log += \";\"; } return s; } `${run(4)} ${log}`;", "");
			agrees("int pick(int x) { return 1; } int pick(string x) { return 2; } int pick(float x) { return 3; } int run(array<var>& vs, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 7 + pick(vs[i % 3])) % 100003; } return s; } array<var> vs = [1, \"two\", 2.5]; `${run(vs, 30)}`;", "39181");
		});

		// an omitted argument, another overload and another function are calls of their own
		test("a_call_of_anything_but_the_running_body_is_a_call", [this]() {
			agrees("int f(int n, int step = 2, int acc = 0) { if (n <= 0) { return acc; } if (n % 3 == 0) { return f(n - 1); } return f(n - step, step, acc + 1); } `${f(20)} ${f(20, 1)} ${f(20, 7)}`;", "");
			agrees("int f(int n) { if (n <= 0) { return 7; } return f(n - 1, 2); } int f(int n, int k) { if (n <= 0) { return k; } if (n % 2 == 1) { return f(n - 1); } return f(n - k, k + 1); } `${f(20)} ${f(21, 1)}`;", "7 7");
			agrees("bool even(int n) { if (n == 0) { return true; } return odd(n - 1); } bool odd(int n) { if (n == 0) { return false; } return even(n - 1); } `${even(50)} ${odd(50)}`;", "true false");
			agrees("class W { int seen = 0; int go(int n) { seen += 1; if (n == 0) { return seen; } return go(n - 1); } int on(int n) { seen += 1; if (n == 0) { return seen; } return this.on(n - 1); } "
			       "static int st(int n, int a) { if (n == 0) { return a; } return st(n - 1, a + 2); } }\nW w = W(); `${w.go(9)} ${w.on(9)} ${W::st(9, 0)}`;", "10 20 18");
			agrees("int f(int n) { try { if (n == 0) { throw \"bottom\"; } return f(n - 1); } catch (e) { return n; } } `${f(5)}`;", "0");
			agrees("int f(int n) { try { if (n % 2 == 0) { throw \"e\"; } } catch (e) { if (n == 0) { return -1; } } return f(n - 1); } `${f(9)}`;", "-1");
			agrees("class P { int v = 0; P(int a) { v = a; } }\nP f(P a, int n) { if (n == 0) { return a; } a.v += n; return f(a, n - 1); } P o = P(1); `${f(o, 5).v} ${o.v}`;", "16 1");
			agrees("array<int> f(array<int> acc, int n) { if (n == 0) { return acc; } acc.push(n); return f(acc, n - 1); } array<int> xs = [9]; `${f(xs, 3)} ${xs}`;", "[9, 3, 2, 1] [9]");
		});

		// a level's locals are its own: a closure or a reference made there keeps them, and the next level begins with none of them
		test("a_level_leaves_its_locals_to_what_names_them", [this]() {
			agrees("array<function<int()>> made; int f(int n, int acc) { int mine = n * 10; made.push([&mine, n]() { mine += 1; return mine * 100 + n; }); if (n == 0) { return acc; } return f(n - 1, acc + mine); }\n"
			       "string s = to_string(f(4, 0)); for (auto& g : made) { s += \" \" + to_string(g()) + \",\" + to_string(g()); } s;", "100 4104,4204 3103,3203 2102,2202 1101,1201 100,200");
			agrees("array<function<int()>> made; int f(int n, int acc) { made.push([&n, &acc]() { n += 1; acc += 2; return n * 1000 + acc; }); if (n == 0) { return acc; } return f(n - 1, acc + n); }\n"
			       "string s = to_string(f(4, 0)); for (auto& g : made) { s += \" \" + to_string(g()) + \",\" + to_string(g()); } s;", "10 5002,6004 4006,5008 3009,4011 2011,3013 1012,2014");
			agrees("array<function<int()>> made; int f(int n, int acc) { if (n % 40 == 7) { made.push([&acc]() { acc += 1; return acc; }); } if (n == 0) { return acc; } return f(n - 1, acc + 1); }\n"
			       "string s = to_string(f(100, 0)); for (auto& g : made) { s += \" \" + to_string(g()) + \",\" + to_string(g()); } s;", "100 14,15 54,55 94,95");
			agrees("int f(int n) { int z; string s; var v; if (n % 2 == 0) { z = n; s = \"x\"; v = n; } if (n == 0) { return 5; } if (n % 2 == 1 && (z != 0 || s != \"\" || v != null)) { return -100; } return f(n - 1); } `${f(9)}`;", "5");
			agrees("int f(int n) { static int calls = 0; calls += 1; if (n == 0) { return calls; } return f(n - 1); } `${f(5)} ${f(5)}`;", "6 12");
			agrees("int f(array<int> xs, int n) { auto& first = xs[0]; first += n; if (n == 0) { return first; } return f([first, 1], n - 1); } `${f([1], 6)}`;", "22");
			agrees("class P { int v = 0; P(int a) { v = a; } }\narray<P> ps = [P(1), P(2), P(3)]; int f(int i, int acc) { if (i >= ps.size()) { return acc; } const P& p = ps[i]; return f(i + 1, acc * 10 + p.v); }\n"
			       "string s = to_string(f(0, 0)); ps.push(P(4)); s += \" \" + to_string(f(0, 0)); ps.clear(); s + \" \" + to_string(f(0, 0)) + \" \" + to_string(ps.size());", "123 1234 0 0");
		});

		// a level that holds an object with a destructor is an ordinary call: what it held dies after the deeper call returns, as on the interpreter
		test("a_levels_objects_die_after_the_deeper_call", [this]() {
			const std::string d = "string log = \"\"; class D { string n = \"\"; D() {} D(string a) { n = a; log += \"+\" + n; } ~D() { log += \"-\" + n; } }\n";
			agrees(d + "int f(int n, shared_ptr<D> held) { log += \"[\" + to_string(n); auto here = make_shared<D>(\"h\" + to_string(n)); D value = D(\"v\" + to_string(n)); if (n == 0) { return 1; } return f(n - 1, here); } f(3, null); log;",
			       "[3+h3+v3[2+h2+v2[1+h1+v1[0+h0+v0-v0-h0-v1-h1-v2-h2-v3-h3");
			agrees(d + "int f(int n) { log += \"[\" + to_string(n); if (n == 0) { return 1; } { D a = D(\"a\" + to_string(n)); D b = D(\"b\" + to_string(n)); if (n == 2) { return f(n - 1); } }\n"
			           "for (int i = 0; i < 3; ++i) { D c = D(\"c\" + to_string(i)); if (i == 1) { return f(n - 1); } } return 0; } f(4); log;",
			       "[4+a4+b4-b4-a4+c0-c0+c1[3+a3+b3-b3-a3+c0-c0+c1[2+a2+b2[1+a1+b1-b1-a1+c0-c0+c1[0-c1-b2-a2-c1-c1");
			agrees(d + "int f(int n, int acc) { array<shared_ptr<D>> xs; xs.push(make_shared<D>(\"x\" + to_string(n))); xs.push(make_shared<D>(\"y\" + to_string(n))); if (n == 0) { return acc; } for (auto& x : xs) { return f(n - 1, acc + 1); } return -1; }\n"
			           "`${f(3, 0)}` + log;", "3+x3+y3+x2+y2+x1+y1+x0+y0-y0-x0-y1-x1-y2-x2-y3-x3");
			agrees(d + "int f(int n, string s) { switch (s) { case \"a\": { D q = D(\"q\" + to_string(n)); if (n > 0) { return f(n - 1, \"b\"); } break; } case \"b\": if (n > 0) { return f(n - 1, \"a\"); } break; } return n; } `${f(5, \"a\")}` + log;",
			       "0+q5+q3+q1-q1-q3-q5");
			agrees(d + "class N { int v = 0; shared_ptr<N> next; shared_ptr<D> d; }\nint f(shared_ptr<N> at, int acc) { if (at == null) { return acc; } log += to_string(at.use_count()); auto next = at.next; at.next = null; return f(next, acc + at.v); }\n"
			           "shared_ptr<N> head; for (int i = 0; i < 4; ++i) { auto m = make_shared<N>(); m.v = i; m.d = make_shared<D>(to_string(i)); m.next = head; head = m; } auto h = head; head = null; string s = to_string(f(h, 0)); h = null; s + log;", "6+0+1+2+32222-0-1-2-3");
			// a destructor that calls the function itself, and one that raises where the call lets it go
			agrees(d + "class R { int k = 0; R(int a) { k = a; } ~R() { if (k > 0) { log += to_string(f(k - 1, null)); } } }\nint f(int n, shared_ptr<R> r) { if (n == 0) { return 0; } auto here = make_shared<R>(n - 1); return f(n - 1, here); }\n`${f(4, null)}` + log;", "00000");
			agrees("class T { int k = 0; T(int a) { k = a; } ~T() { if (k == 2) { throw \"from \" + to_string(k); } } }\nint f(int n) { T t = T(n); if (n == 0) { return 9; } return f(n - 1); }\nstring s = \"\"; try { s = to_string(f(4)); } catch (e) { s = \"caught \" + to_string(e); } s;", "caught from 2");
		});

		// T& parameters: passed on under their own names, exchanged, over a local of the frame, an element, a field
		test("a_reference_parameter_goes_on_naming_what_it_names", [this]() {
			agrees("void f(array<int>& xs, int i) { if (i >= xs.size()) { return; } xs[i] += i; return f(xs, i + 1); } array<int> xs = [1, 2, 3, 4, 5]; f(xs, 0); `${xs}`;", "[1, 3, 5, 7, 9]");
			agrees("int f(int& t, int n) { if (n == 0) { return t; } t += n; return f(t, n - 1); } int t = 0; `${f(t, 3000)} ${t}`;", "4501500 4501500");
			agrees("int f(int& a, int& b, int n) { if (n == 0) { return a * 1000 + b; } a += 1; return f(b, a, n - 1); } int a = 1; int b = 2; `${f(a, b, 5)} ${a} ${b}`;", "4004 4 4");
			agrees("int f(int& a, int n) { if (n == 0) { return a; } int mine = a + n; mine += 1; return f(mine, n - 1); } int a = 4; `${f(a, 4)} ${a}`;", "18 4");
			agrees("int f(array<int>& xs, int& x, int i) { x += 100; if (i + 1 >= xs.size()) { return xs[0]; } return f(xs, xs[i + 1], i + 1); } array<int> xs = [1, 3, 5]; `${f(xs, xs[0], 0)} ${xs}`;", "101 [101, 103, 105]");
			agrees("class P { int v = 0; P(int a) { v = a; } }\nint f(const P& p, P& q, int n) { if (n == 0) { return p.v + q.v; } q.v += p.v; return f(p, q, n - 1); } P p = P(3); P q = P(4); `${f(p, q, 5)} ${p.v} ${q.v}`;", "22 3 19");
			agrees("int f(int& a, int n) { if (n == 0) { return a; } a += 1; return f(a, a > 5 ? 0 : n - 1); } int a = 1; `${f(a, 100)} ${a}`;", "6 6");
			agrees("int f(const array<int>& xs, int want, int i) { if (i >= xs.size()) { return -1; } if (xs[i] == want) { return i; } return f(xs, want, i + 1); } class H { array<int> held = [4, 5, 6]; int at(int w) { return f(held, w, 0); } }\n"
			       "H h = H(); `${f([7, 8, 9], 9, 0)} ${h.at(5)} ${h.at(1)}`;", "2 1 -1");
			agrees("int f(string& s, int n) { if (n == 0) { return s.size(); } s += \"x\"; return f(s, n - 1); } string s = \"\"; `${f(s, 40)} ${s.size()}`;", "40 40");
			agrees("int g(int n) { int own = n; return f(own, n); } int f(int& a, int n) { a += n; if (n == 0) { return a; } return f(a, n - 1); } `${g(4)} ${g(100)}`;", "14 5150");
		});

		// the name is read at each call: a variable given another function, a reload, a function that is replaced from the host
		test("the_name_is_read_at_each_call", [this]() {
			agrees("function<int(int, int)> hop; hop = [](int n, int a) -> int { if (n == 0) { return a; } return hop(n - 1, a + n); }; `${hop(10, 0)} ${hop(3000, 0)}`;", "55 4501500");
			agrees("int stop_at = 3; function<int(int, int)> hop; hop = [](int n, int a) -> int { if (n == stop_at) { hop = [](int p, int q) -> int { return -q; }; } if (n == 0) { return a; } return hop(n - 1, a + n); }; `${hop(10, 0)}`;", "-52");
			agrees("function<int(int, int)> hop; hop = [](int n, int a) -> int { if (n == 0) { return a; } if (n == 3) { hop = null; } return hop(n - 1, a + n); }; string s = \"\"; try { s = to_string(hop(6, 0)); } catch (e) { s = to_string(e); } s;", "");
			agrees("int f(int n, int a) { if (n == 0) { return a; } if (n == 5) { reload(\"int f(int n, int a) { if (n == 0) { return a * 2; } return f(n - 1, a + 100); }\"); } return f(n - 1, a + 1); } `${f(8, 0)} ${f(3, 0)}`;", "");
			agrees("int f(int n, int a) { if (n == 0) { return a; } if (n == 5) { reload(\"int f(int n, int a) { if (n == 0) { return a; } return f(n - 1, a + 1); }\"); } return f(n - 1, a + 1); } `${f(2000, 0)}`;", "2000");
		});

		// an error deep in a tail recursion reads as before: its text, and one frame of the function in the trace
		test("an_error_deep_in_the_recursion_keeps_its_text_and_trace", [this]() {
			agrees("int f(int n, int a) {\n\tif (n == 0) {\n\t\tthrow \"deep\";\n\t}\n\treturn f(n - 1, a + n);\n}\nint mid(int n) {\n\tint r = f(n, 0);\n\treturn r + 1;\n}\nmid(3000);", "");
			agrees("int f(int n, int d) {\n\tif (n == 0) { return 100 / d; }\n\treturn f(n - 1, d - 1);\n}\nf(5, 5);", "");
			agrees("int f(int n, int a) {\n\treturn f(n - 1,\n\t\ta * 3 + n);\n}\nf(10, 1);", "");
			agrees("var pick(int n) { if (n == 0) { return \"word\"; } return n; }\nint f(int n, int a) {\n\tif (n == 0) { return a; }\n\treturn f(n - 1, pick(n - 1));\n}\nf(3, 1);", "");
			agrees("int f(int& a, int n) { if (n == 0) { return a; } return f(a, n - 1); }\n`${f(3 + 4, 2)}`;", "7");
		});

		// each level is one check of the budget: a runaway stops after the levels it ran before, and the engine goes on
		test("the_budget_stops_a_runaway_at_the_same_level", [this]() {
			for (uint64_t steps : { 1u, 2u, 5u }) {
				for (const char* f : { "int f(int n) { HITS += 1; return f(n + 1); }", "int f(int n, float x, string s) { HITS += 1; return f(n + 1, x + 1.0, s); }" }) {
					const std::string call = std::string(f).find("float") == std::string::npos ? "f(0);" : "f(0, 0.5, \"s\");";
					std::string hits[2];
					for (int reg : { 0, 1 }) {
						auto eng = engine_for(reg ? way::loops_in_registers : way::shipped);
						eng->execution_step_budget(steps);
						eng->execution_budget(30.0);
						std::string raised;
						try { eng->execute(std::string("int HITS = 0; ") + f + " " + call); } catch (const std::exception& e) { raised = e.what(); }
						check_true(raised.find("Script execution budget exceeded") != std::string::npos, raised);
						eng->execution_step_budget(0);
						hits[reg] = eng->execute("`${HITS}`;").as_string();
					}
					check_eq(hits[0], hits[1], std::string("the levels before the stop: ") + f);
				}
			}
		});

		test("the_memory_cap_raises_in_the_recursion", [this]() {
			for (const char* source : { "string f(int n, string s) { if (n == 0) { return s; } return f(n - 1, s + s); } string r = \"\"; try { r = `${f(20, \"abcdefgh\").size()}`; } catch (e) { r = to_string(e); } r;",
			                            "int f(int n, array<int>& xs) { if (n == 0) { return xs.size(); } xs.push(n); return f(n - 1, xs); } array<int> xs; string r = \"\"; try { r = `${f(1000000, xs)}`; } catch (e) { r = to_string(e); } r;" }) {
				std::string got[2];
				for (int reg : { 0, 1 }) {
					auto eng = engine_for(reg ? way::loops_in_registers : way::shipped);
					eng->memory_cap(400000);
					try { got[reg] = eng->execute(source).as_string(); } catch (const std::exception& e) { got[reg] = e.what(); }   // a run's second raise is no script's to catch
				}
				check_true(got[0].find("Script memory cap exceeded") != std::string::npos, got[0]);
				check_eq(got[0], got[1]);
			}
		});

		// a coroutine's body, a callback of a builtin, an operator and the lanes of a parallel region call it as any caller does
		test("every_caller_enters_it", [this]() {
			const std::string f = "int f(int n, int a) { if (n == 0) { return a; } return f(n - 1, a + n); }\n";
			agrees(f + "coroutine int gen(int n) { for (int i = 0; i < n; ++i) { yield f(i * 100, i); } } int s = 0; for (int x : gen(20)) { s = s * 3 % 1000003 + x; } `${s}`;", "");
			agrees("array<int> xs = [5, 3, 9, 1]; int f(int n) { if (n <= 1) { return n; } return f(n - 2); } `${array::map(xs, f)} ${array::filter(xs, [](int x) -> bool { return f(x) == 1; })}`;", "[1, 1, 1, 1] [5, 3, 9, 1]");
			agrees(f + "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i * 50); } array<int> out = parallel_transform(xs, [](int x) -> int { return f(x, 1); }); int s = 0; for (int v : out) { s += v; } `${s}`;", "");
			agrees("int f(int n) { if (n <= 1) { return n; } return f(n - 2); } array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); } `${parallel_transform(xs, f)}`;", "");
			agrees(f + "class V { int v = 0; V(int a) { v = a; } int operator+(const V& o) { return f(v, o.v); } }\n`${V(10) + V(3)}`;", "58");
			agrees("namespace ns { int f(int n, int a) { if (n == 0) { return a; } return f(n - 1, a + n); } }\nclass C { int go(int n) { return ns::f(n, 0); } int up(int n) { return top(n, 0); } } int top(int n, int a) { if (n == 0) { return a; } return top(n - 1, a + n); }\nC c = C(); `${ns::f(9, 1)} ${c.go(9)} ${c.up(9)}`;", "46 45 45");
		});

		// a body handed to its loop's own chunk and back
		test("a_body_with_a_hot_loop_goes_on_as_the_next_level", [this]() {
			agrees("int f(int n, int acc) { for (int i = 0; i < 200; ++i) { acc = (acc * 31 + i) % 1000003; } if (n == 0) { return acc; } return f(n - 1, acc + n); } string s = \"\"; for (int k = 0; k < 6; ++k) { s += to_string(f(40, k)) + \" \"; } s;", "");
			agrees("int f(array<int>& xs, int n) { int s = 0; for (int x : xs) { s += x; if (s > 90000) { return f(xs, n - 1); } } if (n <= 0) { return s; } for (int i = 0; i < xs.size(); ++i) { xs[i] += 1; } return f(xs, n - 1); }\n"
			       "array<int> xs; for (int i = 0; i < 300; ++i) { xs.push(i); } string s = \"\"; for (int k = 0; k < 5; ++k) { s += to_string(f(xs, 30)) + \" \"; } s;", "");
		});

		// a breakpoint stops at each level over one frame of the function, and the run goes on in registers behind it
		test("the_debugger_sees_each_level_in_one_frame", [this]() {
			std::string seen[2];
			for (int reg : { 0, 1 }) {
				auto eng = engine_for(reg ? way::loops_in_registers : way::shipped);
				eng->execute("int f(int n, int a) {\n\tint twice = a * 2;\n\tif (n == 0) { return twice; }\n\treturn f(n - 1, a + n);\n}\n`${f(3000, 0)}`;");
				auto& dbg = eng->debugger();
				std::mutex m;
				std::condition_variable cv;
				int stops = 0;
				jai::debug::stop_info last;
				dbg.set_on_stopped([&](const jai::debug::stop_info& si) {
					std::lock_guard<std::mutex> held(m);
					last = si;
					++stops;
					cv.notify_all();
				});
				dbg.set_breakpoints("<script>", {4});
				dbg.set_enabled(true);
				std::string answer;
				std::thread run([&] { answer = eng->execute("`${f(3, 0)}`;").as_string(); });
				bool stopped = true;
				for (int stop = 1; stop <= 3 && stopped; ++stop) {
					std::unique_lock<std::mutex> held(m);
					stopped = cv.wait_for(held, std::chrono::seconds(5), [&] { return stops >= stop; });
					seen[reg] += last.reason + " " + std::to_string(last.line) + " frames";
					for (const auto& fr : dbg.list_frames()) { seen[reg] += " " + fr.name + ":" + std::to_string(fr.line); }
					seen[reg] += "; ";
					held.unlock();
					dbg.resume();
				}
				if (!stopped) {
					dbg.set_breakpoints("<script>", {});
					dbg.resume();
				}
				run.join();
				dbg.set_enabled(false);
				check_true(stopped, "each level stops");
				check_eq(std::string("12"), answer);
				seen[reg] += eng->execute("`${f(2000, 0)}`;").as_string();
			}
			check_eq(seen[0], seen[1]);
		});
	}

private:
	enum class way { shipped, registers, loops_in_registers };

	static std::shared_ptr<engine> engine_for(way w) {
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		if (w != way::shipped) { jai::detail::engine_access::register_vm(*eng, true); }   // the VM reads it when it is made
		stdlib::register_all(*eng);
		if (w == way::loops_in_registers) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		engine* const self = eng.get();
		eng->add_function("reload", [self](const std::string& source) { self->execute(source); });
		return eng;
	}

	// source's answer (its value, or its error and trace) in register form is the shipped VM's; expected: what that is, empty for whatever it is
	void agrees(const std::string& source, const std::string& expected) {
		auto answer = [&source](engine& eng) -> std::string {
			try {
				return eng.execute(source).as_string();
			} catch (const std::exception& error) {
				return std::string("raised: ") + error.what() + "\n" + eng.format_stack_trace();
			}
		};
		const std::string shipped = answer(*engine_for(way::shipped));
		if (!expected.empty()) { check_eq(expected, shipped, "the shipped vm: " + source); }
		else { check_true(shipped.find("static check failed") == std::string::npos && shipped.find("parse failed") == std::string::npos, shipped); }
		check_eq(shipped, answer(*engine_for(way::registers)), "registers: " + source);
		check_eq(shipped, answer(*engine_for(way::loops_in_registers)), "loops in registers: " + source);
	}
};

}
using register_tail_call_tests = jai::foundry::tests::register_tail_call_tests;
FOUNDRY_REGISTER(register_tail_call_tests)
