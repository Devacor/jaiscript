#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/vm/reg_chunk.hpp>

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace jai::foundry::tests {

// A variable given to a T& parameter by its name: what the call binds is the variable that name reaches then, whatever word loaded it and whatever kept the last answer
class register_named_argument_tests : public suite {
public:
	register_named_argument_tests() : suite("Register Named Argument") {}

	void forge_tests() override {
		// mid's rare way calls what takes a T&. Its own frame has placed that call's arguments; a copy of mid in its caller loads them, and leaves at the call
		test("a_copied_function_that_leaves_at_a_call_gives_its_reference_parameters_the_variables", [this]() {
			const std::string source = R"(
				class P { int v = 3; P(int a) { v = a; } void up(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; v += by; } } }
				class Two { int sum = 0; Two(int& a, P& b) { for (int i = 0; i < 1; ++i) { a += 1; b.v += 1; } sum = a + b.v; } }
				void bump(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } }
				void raise(P& p, int by) { for (int i = 0; i < 1; ++i) { p.v += by; } }
				void put(shared_ptr<P>& h, int by) { for (int i = 0; i < 1; ++i) { h = make_shared<P>(by); } }
				void grow(P& p, string& s, var& v) { for (int i = 0; i < 1; ++i) { p.v += 1; s += "x"; v = v + 1; } }
				void both(int& a, int& b) { for (int i = 0; i < 1; ++i) { a += 1; b += 10; } }
				class Q { int f = 0; P own = P(0); array<int> xs = [0, 0, 0];
					int field(int k) { if (k % 4 != 0) { return f; } bump(f, 1); return f; }
					int object(int k) { if (k % 4 != 0) { return own.v; } raise(own, 1); return own.v; }
					int element(int k) { if (k % 4 != 0) { return xs[1]; } bump(xs[1], 1); return xs[1]; }
					int local(int k) { int n = k; if (k % 4 != 0) { return n; } bump(n, 1); return n; }
				}
				int one(int k) { int n = k; if (k % 4 != 0) { return n; } bump(n, 1); return n; }
				int two(int k) { int n = k; int m = 1; if (k % 4 != 0) { return n; } both(n, m); return n + m; }
				int handle(int k) { shared_ptr<P> h = null; if (k % 4 != 0) { return k; } put(h, k); return h ? h.v : -1000; }
				int pointed(shared_ptr<P>& h, int k) { if (k % 4 != 0) { return h.v; } raise(h, 1); return h.v; }
				int value(int k) { P p = P(k); string s = "a"; var v = k; if (k % 4 != 0) { return p.v; } grow(p, s, v); return p.v * 100 + s.size() * 10 + int(v); }
				int method(P& p, int k) { int n = k; if (k % 4 != 0) { return n; } p.up(n, 2); return n; }
				int made(int k) { int n = k; P p = P(k); if (k % 4 != 0) { return n; } Two t = Two(n, p); return n + p.v + t.sum; }
				int passed(int& r, int k) { int n = k; if (k % 4 != 0) { return n; } both(n, r); return n + r; }
				int later(P& p, int k) { int n = k; if (k % 4 != 0) { return n; } bump(n, p.v); return n; }
				int item(array<int>& a, int k) { if (k % 4 != 0) { return a[0]; } bump(a[0], 1); return a[0]; }
				int inner(int k) { if (k % 2 != 0) { return one(k) + 1; } return one(k) + two(k); }
				int looped(int k) { int n = k; for (int i = 0; i < 6; ++i) { if (i == 4) { bump(n, i); } } return n; }
				string of(int c) {
					P p = P(1); int g = 0; Q a = Q(); Q b = Q(); array<int> xs = [0, 5]; shared_ptr<P> h = make_shared<P>(1);
					array<int> r = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
					for (int i = 0; i < c; ++i) {
						Q& q = i % 3 == 0 ? a : b;
						r[0] += one(i); r[1] += two(i); r[2] += handle(i); r[3] += pointed(h, i); r[4] += value(i); r[5] += method(p, i); r[6] += made(i); r[7] += passed(g, i);
						r[8] += later(p, i); r[9] += item(xs, i); r[10] += inner(i); r[11] += looped(i); r[12] += q.field(i); r[13] += q.object(i); r[14] += q.element(i); r[15] += q.local(i);
					}
					return `${r} ${p.v} ${g} ${h.v} ${a.f} ${b.own.v} ${b.xs}; `;
				}
				int always(int c) { int r = 0; for (int i = 0; i < c; ++i) { r += one(i * 4); } return r; }
				int often(int c) { int r = 0; for (int i = 0; i < c; ++i) { r += one(i); } return r; }
				string run() { string s = ""; for (int c = 1; c < 70; c += 17) { s += of(c); } return s + `${always(600)} ${often(600)} ${always(4)}`; }
				run();
			)";
			agree({source, "run();"});
			check_true(listing(source, "often").find("LEAF_EXIT") != std::string::npos, "often holds a copy of one, which leaves at its call");
		});

		// set's copy asks for its receiver first, then for the Color its argument names: where that is something else the call itself binds or refuses it, and what
		// run reads behind the call are its own object's fields
		test("a_method_whose_copy_refuses_its_argument_leaves_the_caller_its_own_object", [this]() {
			const std::string source = R"(
				class Color { float r = 0.0; float g = 0.0; Color() { } Color(float v) : r(v) { } }
				class Strip {
					float light = 0.0; Color c; string s = "strip"; int n = 77;
					void set(const Color& k) { c = k; }
					void look(const Color& k) { light = k.r; }
					void take(Color& k) { light = k.r; k.g = 1.0; }
				}
				class City {
					float a = 1.0; float b = 2.0; string name = "city"; int n = 5; array<var> vs; array<shared_ptr<Color>> cs;
					City() { for (int i = 0; i < 40; ++i) { if (i % 8 == 5) { vs.push(i); cs.push(null); } else { vs.push(Color(i * 1.0)); cs.push(make_shared<Color>(i * 1.0)); } } }
					string sets(Strip& s) { int seen = 0; for (var& v : vs) { try { s.set(v); } catch (e) { seen += 1; } seen += n; } return `${seen} ${name} ${n}; `; }
					string looks(Strip& s) { int seen = 0; for (var& v : vs) { try { s.look(v); } catch (e) { seen += 1; } seen += n; } return `${seen} ${name} ${n}; `; }
					string takes(Strip& s) { int seen = 0; for (var& v : vs) { try { s.take(v); } catch (e) { seen += 1; } seen += n; } return `${seen} ${name} ${n}; `; }
					string points(Strip& s) { int seen = 0; for (shared_ptr<Color>& c : cs) { try { s.set(c); } catch (e) { seen += 1; } seen += n; } return `${seen} ${name} ${n}; `; }
				}
				string run() { City city; Strip s; return city.sets(s) + city.looks(s) + city.takes(s) + city.points(s) + `${s.n} ${s.s} ${s.c.r} ${s.light}`; }
				run();
			)";
			agree({source, "run();"});
		});

		test("a_programs_variable_is_shared_by_its_own_word_once_the_call_has_bound_it", [this]() {
			const std::string source = k_takers + R"(
				P p = P(3); int n = 1; string s = "ab"; var v = P(5); shared_ptr<P> h = make_shared<P>(7);
				int all() { int r = 0; for (int i = 0; i < 4; ++i) { bump(n, i); r += read(p, s) + p.plus(n, i) + any(v) + held(h); } return r; }
				int bare() { int r = 0; for (int i = 0; i < 4; ++i) { r += read(h, s); } return r; }
				int inside() { P own = P(2); auto grow = [&own]() { own.v += 1; return own.v; }; int r = 0; for (int i = 0; i < 4; ++i) { r += read(own, s) + grow(); } return r; }
				int passed(P& q) { int r = 0; for (int i = 0; i < 4; ++i) { r += read(q, s); q.v += 1; } return r; }
				string run() { return `${all()} ${n} ${bare()} ${inside()} ${passed(p)} ${p.v} ${passed(v)} ${v.v}`; }
				run();
			)";
			agree({source});
			check_eq(size_t(6), placed_words(source, "all"));
			check_eq(size_t(0), placed_words(source, "bare"), "a handle given to a class's reference names its object");
			check_eq(size_t(2), placed_words(source, "inside"));
			check_eq(size_t(2), placed_words(source, "passed"));
		});

		test("a_variable_declared_again_is_the_one_the_next_call_binds", [this]() {
			const std::string run = "string run() { string r = \"\"; for (int i = 0; i < 3; ++i) { bump(n, 1); r += `${n} ${read(p, s)};`; } return r; }";
			agree({k_takers + "P p = P(1); int n = 1; string s = \"a\"; " + run + " run();", "run();", "P p = P(10); int n = 100; run();", "run();", "string s = \"longer\"; p = P(20); run();", "var p = P(30); run();", "run();"});
			agree({k_takers + "P p = P(1); int n = 1; string s = \"a\"; " + run + " run();", "again(\"P p = P(50); int n = 7;\"); run();",
				"int inside(P& q, int k) { int r = 0; for (int i = 0; i < 1; ++i) { r += q.v; } if (k == 2) { again(\"P p = P(900);\"); } for (int i = 0; i < 1; ++i) { r += q.v; } return r; } string over() { string r = \"\"; for (int i = 0; i < 5; ++i) { r += `${inside(p, i)} ${p.v};`; } return r; } over();"});
		});

		test("a_reference_declared_at_program_level_hands_on_what_it_names", [this]() {
			agree({k_takers + R"(
				P p = P(3); auto& g = p; array<P> xs = [P(4), P(5)]; auto& e = xs[1]; P& f = g; map<string, P> m = {"k": P(6)}; auto& en = m["k"]; int n = 2; int& c = n; string s = "abc";
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += `${read(g, s)} ${read(e, s)} ${read(f, s)} ${read(en, s)};`; bump(c, 1); f.v += 1; e.v += 1; en.v += 1; } return r + `${p.v} ${xs[1].v} ${n}`; }
				run();
			)", "xs.insert(0, P(100)); run();", "xs.erase(2); xs.push(P(70)); try { run(); } catch (var x) { print(\"\"); } `${xs.size()}`;"});
		});

		test("a_member_or_a_nearer_scope_takes_the_name_ahead_of_the_program", [this]() {
			agree({k_takers + R"(
				P p = P(1); string s = "ab";
				class Uses { int of() { int r = 0; for (int i = 0; i < 3; ++i) { r += read(p, s); p.v += 1; } return r; } }
				class Holds : Uses { P p = P(1000); int own() { int r = 0; for (int i = 0; i < 3; ++i) { r += read(p, s); p.v += 1; } return r; } }
				class Late : Uses { int extra = 0; }
				namespace ns { P p = P(50); int of() { int r = 0; for (int i = 0; i < 3; ++i) { r += read(p, s) + read(::p, s); p.v += 1; } return r; } }
				array<Uses> all = [Uses(), Holds(), Late(), Uses()];
				string run() { string r = ""; for (auto& u : all) { r += `${u.of()} `; } Holds h = Holds(); r += `${h.own()} ${h.of()} ${ns::of()} ${p.v} ${ns::p.v} ${h.p.v}`; { P p = P(9); r += ` ${read(p, s)}`; } return r; }
				run();
			)", "run();"});
		});

		test("a_variable_of_another_kind_or_class_than_the_last_is_judged_again", [this]() {
			agree({k_takers + R"(
				class D : P { D(int a) : P(a) {} int get() override { return v * 100; } }
				var v = P(5); string s = "ab";
				string ask(int i) { try { return `${read(v, s)}`; } catch (var e) { return `${e}`; } }
				string run() { string r = ""; for (int i = 0; i < 8; ++i) { if (i == 2) { v = D(6); } if (i == 4) { v = make_shared<P>(7); } if (i == 5) { v = 12; } if (i == 6) { v = null; } if (i == 7) { v = P(8); } r += ask(i) + "|"; } return r; }
				run();
			)", "run();"});
			agree({k_takers + R"(
				shared_ptr<P> h = make_shared<P>(7); string s = "ab";
				string run() { string r = ""; for (int i = 0; i < 5; ++i) { if (i == 3) { h = null; } try { r += `${read(h, s)}|`; } catch (var e) { r += `${e}|`; } } h = make_shared<P>(9); return r + `${h.use_count()}`; }
				run();
			)", "run();"});
		});

		test("a_callee_that_ends_or_captures_the_variable_and_one_that_takes_it_by_value", [this]() {
			agree({k_takers + R"(
				string log = "";
				class N { int v = 0; N(int a) { v = a; } ~N() { log += `~${v}`; } }
				shared_ptr<N> h = make_shared<N>(1); N own = N(2); array<function<int()>> kept;
				string swaps(shared_ptr<N>& q, int i) { string r = ""; for (int k = 0; k < 1; ++k) { r += `${q.use_count()}`; } h = make_shared<N>(10 + i); return r + `${q.v}:${q.use_count()} `; }
				string by_value(shared_ptr<N> q, int i) { string r = ""; for (int k = 0; k < 1; ++k) { r += `${q.use_count()}`; } return r + " "; }
				string keeps(N& q) { for (int k = 0; k < 1; ++k) { kept.push([&q]() { q.v += 1; return q.v; }); } return `${q.v} `; }
				string over(int i) { return i % 2 == 0 ? "swaps" : "by_value"; }
				string run() {
					string r = "";
					for (int i = 0; i < 4; ++i) { r += swaps(h, i) + by_value(h, i) + keeps(own); r += `${kept[i]()} `; var f = i % 2 == 0 ? swaps : by_value; r += f(h, i); }
					return r + `${own.v} ${log}`;
				}
				run();
			)"});
		});

		test("a_variable_that_comes_to_hold_a_function_is_still_one", [this]() {
			agree({R"(
				int plain() { return 4; }
				string takes(var& f) { string r = ""; for (int k = 0; k < 1; ++k) { r += "taken"; } return r; }
				var f = 3;
				string run() { string r = ""; for (int i = 0; i < 3; ++i) { r += takes(f); if (i == 1) { f = plain; } r += takes(f); } return r; }
				run();
			)", "f = plain; run();"});
		});

		test("a_const_a_static_a_qualified_name_and_one_a_method_has_too", [this]() {
			agree({k_takers + R"(
				const P fixed = P(4); const int limit = 7; int bump_count = 0; string s = "ab"; P p = P(3);
				int look(const P& a, const int& b) { int r = 0; for (int i = 0; i < 1; ++i) { r += a.v * b; } return r; }
				class S { static P kept = P(20); static int hits = 0; int p() { return 1; } int all() { int r = 0; for (int i = 0; i < 4; ++i) { r += read(kept, s) + read(S::kept, s) + read(::p, s); bump(hits, 1); kept.v += 1; } return r + hits; } }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += `${look(fixed, limit)} ${look(p, bump_count)} ${read(::p, s)} ${read(S::kept, s)};`; bump(bump_count, 2); p.v += 1; } return r + `${S().all()} ${S::hits} ${bump_count} ${fixed.v}`; }
				run();
			)", "run();", "const P fixed = P(5); const int limit = 8; run();", "P fixed = P(6); int limit = 9; run();", "bump(limit, 1); run();"});
		});

		test("a_later_argument_that_declares_or_writes_the_variable", [this]() {
			agree({k_takers + R"(
				P p = P(3); int n = 1; string s = "ab";
				int moved(int i) { p = P(i * 10); n += 5; return i; }
				int two(P& a, int k) { int r = 0; for (int i = 0; i < 1; ++i) { r += a.v + k; } a.v += 1; return r; }
				int deep(P& a, int d) { if (d == 0) { return a.v; } int r = deep(p, d - 1); a.v += 1; return r + a.v; }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += `${two(p, i)} ${two(p, moved(i))} ${two(p, n = i)} ${deep(p, 3)} ${n};`; } return r; }
				run();
			)", "run();"});
		});

		test("a_coroutine_a_worker_and_a_throw_past_the_call", [this]() {
			agree({k_takers + R"(
				P p = P(3); int n = 1; string s = "ab";
				coroutine int steps() { for (int i = 0; i < 4; ++i) { bump(n, 1); yield read(p, s); p.v += 1; } }
				int fails(P& a, int k) { for (int i = 0; i < 1; ++i) { a.v += 1; } if (k == 2) { throw "stop"; } return a.v; }
				string run() {
					string r = ""; auto c = steps(); int got = 0; while (c.advance(got)) { r += `${got} `; bump(n, 10); }
					for (int i = 0; i < 4; ++i) { try { r += `${fails(p, i)} `; } catch (string e) { r += e + " "; } }
					array<int> xs = [1, 2, 3, 4]; array<int> ys = array::map(xs, x => read(p, s) + x); for (int y : ys) { r += `${y} `; }
					return r + `${p.v} ${n}`;
				}
				run();
			)", "run();"});
		});

		// a function that only reads fields would do as well on the handle: one that copies the object, stores over it, asks what it is or hands it on would not
		test("a_handle_given_to_a_class_reference_of_a_copied_function_is_its_object", [this]() {
			const std::string takers = R"(
				class V { int x = 1; V(int a) { x = a; } bool to_bool() { return x > 100; } bool operator<(const V& o) { return x <= o.x; } int mine() { var q = this; q.x = 5; return x + copies(this, this); } }
				class Box { shared_ptr<V> h; var w; V v = V(4); Box(shared_ptr<V> a) { h = a; w = a; } shared_ptr<V>& handle() { return h; } auto& any() { return w; } V& object() { return h; } int inner() { return copies(h, h) + copies(w, w); } }
				var last = null; array<var> kept = [0];
				int value(V p) { p.x += 10; return p.x; }
				int through(V& p) { var q = p; q.x = 7; return p.x; }
				int copies(const V& a, const V& b) { var q = a; q.x = 5; auto r = b; r.x = 6; return a.x; }
				int fields(const V& a, const V& b) { return a.x + b.x; }
				bool same(const V& a, const V& b) { return a == b; }
				bool less(const V& a, const V& b) { return a < b; }
				bool none(const V& a, const V& b) { return a == null; }
				int truth(const V& a, const V& b) { if (a) { return 1; } return 0; }
				int passes(const V& a, const V& b) { return value(a) + a.x; }
				int keeps(const V& a, const V& b) { last = a; last.x = 9; kept[0] = b; kept[0].x = 8; return a.x; }
				string text(const V& a, const V& b) { return `${a}`; }
				int hands_on(V& a, V& b) { return through(a) + a.x; }
				int stores(V& a, V& b) { a = V(3); return b.x; }
				int any_copies(auto& a, auto& b) { V q = a; q.x = 5; return a.x + through(b); }
			)";
			const auto uses = [](const std::string& given, bool writes) {
				std::string text = "s += `";
				for (const char* const function : {"copies", "fields", "same", "less", "none", "truth", "passes", "keeps", "text", "any_copies", "hands_on", "stores", "copies"}) {
					if (writes || std::string_view("hands_on stores any_copies").find(function) == std::string_view::npos) { text += "${" + std::string(function) + "(" + given + ", " + given + ")} "; }
				}
				return text + "| `;";
			};
			const std::string body = uses("a", true);
			const std::pair<const char*, std::string> sources[] = {
				{"a V& loop name", "for (V& a : hs) { " + body + " }"}, {"a const V& loop name", "for (const V& a : hs) { " + uses("a", false) + " }"},
				{"an auto& loop name", "for (auto& a : hs) { " + body + " }"}, {"a var& loop name", "for (var& a : hs) { " + body + " }"}, {"an auto loop name", "for (auto a : hs) { " + body + " }"},
				{"a V& loop name over vars", "for (V& a : vars) { " + body + " }"}, {"an auto& loop name over vars", "for (auto& a : vars) { " + body + " }"},
				{"a map's structured names", "for (auto& [n, a] : named) { " + body + " }"}, {"copies of a map's halves", "for (auto [n, a] : named) { " + body + " }"},
				{"an auto local", "auto a = hs[0]; " + body}, {"an auto& local", "auto& a = hs[0]; " + body}, {"a V& local", "V& a = hs[0]; " + body}, {"a var local", "var a = hs[0]; " + body},
				{"a name captured by reference", "auto a = hs[0]; auto f = [&]() { " + body + " }; f();"}, {"a name captured by value", "auto a = hs[0]; auto f = [a, &s]() { " + body + " }; f();"},
				{"this", "s += `${hs[0].mine()} ${hs[0].x}`;"}, {"a field by its bare name", "s += `${box.inner()} ${hs[0].x}`;"},
				{"an element", uses("hs[0]", true)}, {"a var's element", uses("vars[0]", true)}, {"an entry", uses("named[\"a\"]", true)}, {"a field", uses("box.h", true)}, {"a var field", uses("box.w", true)},
				{"what a shared_ptr<V>& getter returns", uses("box.handle()", true)}, {"what an auto& getter returns", uses("box.any()", true)}, {"what a V& getter returns", uses("box.object()", true)},
				{"a conditional's sides", uses("(k % 2 == 0 ? hs[0] : hs[1])", true)}, {"a class value", uses("own", true)}, {"a class value's field", uses("box.v", true)}, {"an array's class value", uses("owns[0]", true)}};
			for (const auto& [name, text] : sources) {
				agree({takers + R"(
					string run() {
						string s = "";
						for (int k = 0; k < 3; ++k) {
							array<shared_ptr<V>> hs = [make_shared<V>(1), make_shared<V>(2)]; array<var> vars = [hs[0], hs[1]]; map<string, shared_ptr<V>> named = {"a": hs[0], "b": hs[1]};
							Box box = Box(hs[0]); V own = V(6); array<V> owns = [V(7)];
							)" + text + " s += `${hs[0].x} ${hs[1].x}; `;\n} return s; } /* " + name + " */ run();", "run();"});
			}
			for (const std::string_view reference : {"V&", "auto&"}) {   // what the interpreter answers too is what the language says
				auto eng = engine_for(2);
				check_eq(std::string("1 2 true true 1 2 true true 1 2 true true "), answer(*eng, takers + "string run() { string s = \"\"; array<shared_ptr<V>> hs = [make_shared<V>(1), make_shared<V>(2)]; for (int k = 0; k < 3; ++k) { for (" +
					std::string(reference) + " a : hs) { s += `${copies(a, a)} `; } for (" + std::string(reference) + " a : hs) { s += `${same(a, a)} `; } } return s; } run();"));
			}
		});

		// ... and one that asks its parameter for nothing but members stands over the handle, its own exits' frames over the object
		test("a_loop_variable_or_a_parameter_handed_on_names_its_element_or_the_object_of_its_handle", [this]() {
			agree({ R"(
				string out = "";
				class U { int v = 0; int hits = 0; U(int x) { v = x; } ~U() { out += `~${v} `; } }
				class V : U { int w = 5; V(int x) : super(x) {} }
				class P { int v = 0; P(int x) { v = x; } P(const P& o) { v = o.v + 100; } }
				array<shared_ptr<U>> pool;
				void change(int how) {
					if (how == 0) { pool.clear(); } else if (how == 1) { pool[0] = make_shared<U>(77); } else if (how == 2) { pool.insert(0, make_shared<U>(88)); } else if (how == 3) { pool.erase(0); }
					out += "changed ";
				}
				class A {
					int o(const U& u) { return u.v; }
					int m(U& u) { u.hits += 1; return u.hits; }
					int h(const shared_ptr<U>& u) { return u.v + u.use_count() * 1000; }
					int r(shared_ptr<U>& u, int x) { u = make_shared<U>(x); return u.v; }
					int two(const U& a, const shared_ptr<U>& b, int k) { return a.v * 100 + b.v * 10 + k; }
					int on(const U& u) { return o(u) + 1; }
					int hn(const shared_ptr<U>& u) { return h(u) + o(u); }
					int any(const auto& u) { return u.v; }
					int s(const P& p) { return p.v; }
					int w(P& p) { p.v += 1; return p.v; }
					int c(P p) { p.v += 1; return p.v; }
					int sn(P& p) { return s(p) + w(p) + c(p); }
					int e(const int& x) { return x; }
					int en(int& x) { x += 1; return e(x); }
					int gone(const U& u, int how) { change(how); return u.v; }
					int goneh(const shared_ptr<U>& u, int how) { change(how); return u.v; }
				}
				class B : A { int o(const U& u) override { return -u.v; } int h(const shared_ptr<U>& u) override { return -u.v; } int m(U& u) override { u.hits += 10; return u.hits; } int s(const P& p) override { return -p.v; } int e(const int& x) override { return -x; } }
				int walk(array<shared_ptr<U>>& us, array<shared_ptr<A>>& as, int times) {
					int s = 0;
					for (int k = 0; k < times; ++k) {
						for (auto& a : as) {
							for (auto& u : us) { s += a.o(u); s += a.m(u); s += a.h(u); s += a.on(u); s += a.hn(u); s += a.any(u); s += a.two(u, u, k); }
							for (const auto& u : us) { s += a.o(u) + a.h(u) + a.hn(u); }
							for (shared_ptr<U> u : us) { s += a.o(u) + a.m(u) + a.h(u) + a.hn(u) + a.two(u, u, 1); }
							for (int i = 0; i < us.size(); ++i) { auto& u = us[i]; s += a.o(u) + a.h(u); s += a.two(u, us[0], i); }
						}
					}
					return s;
				}
				int values(array<P>& ps, array<int>& is, map<string, P>& pm, array<var>& vs, array<shared_ptr<A>>& as, int times) {
					int s = 0;
					for (int k = 0; k < times; ++k) {
						for (auto& a : as) {
							for (auto& p : ps) { s += a.s(p) + a.w(p) + a.c(p) + a.sn(p); }
							for (auto& x : is) { s += a.e(x) + a.en(x); }
							for (auto& [key, p] : pm) { s += a.s(p) + a.w(p) + a.sn(p); }
							for (auto& p : vs) { s += a.s(p) + a.w(p) + a.sn(p); }
						}
					}
					return s;
				}
				string text_of(shared_ptr<A>& a, shared_ptr<U>& u, bool object) { try { return to_string(object ? a.on(u) : a.hn(u)) + " "; } catch (e) { return string(e) + " "; } }
				string all() {
					out = "";
					array<shared_ptr<U>> us = [make_shared<U>(1), make_shared<V>(2), make_shared<U>(3)];
					array<shared_ptr<A>> one = [make_shared<A>()];
					array<shared_ptr<A>> both = [make_shared<A>(), make_shared<B>(), make_shared<A>()];
					out += `${walk(us, one, 20)} ${walk(us, both, 20)} ${walk(us, one, 3)} ${us[0].hits} ${us[1].use_count()} `;
					array<P> ps = [P(1), P(2)]; array<int> is = [1, 2]; map<string, P> pm; pm["a"] = P(7); array<var> vs = [P(4), P(5)];
					out += `${values(ps, is, pm, vs, one, 20)} ${values(ps, is, pm, vs, both, 20)} ${ps[1].v} ${is} ${pm["a"].v} ${vs[0].v} `;
					shared_ptr<A> a = both[0];
					int n = 0;
					for (int k = 0; k < 30; ++k) { for (auto& u : us) { if (k == 28 && u.v == 2) { a = both[1]; } n += a.o(u) + a.h(u); } }
					for (int k = 0; k < 4; ++k) { for (auto& u : us) { n += a.r(u, 40 + k) + u.v; } }
					out += `${n} `;
					us = [make_shared<U>(4), null, make_shared<U>(5)];
					for (int k = 0; k < 3; ++k) {
						for (auto& u : us) { try { out += `${a.o(u)} `; } catch (e) { out += string(e) + " "; } try { out += `${a.h(u)} `; } catch (e) { out += string(e) + " "; } }
						for (shared_ptr<U> u : us) { try { out += `${a.o(u)} `; } catch (e) { out += string(e) + " "; } out += text_of(a, u, true) + text_of(a, u, false); }
					}
					for (int how = 0; how < 4; ++how) {
						for (int k = 0; k < 4; ++k) {
							const int now = k < 3 ? 9 : how;
							pool = [make_shared<U>(10 + k), make_shared<U>(20 + k), make_shared<U>(30 + k)];
							for (auto& u : pool) { try { out += `o${a.gone(u, now)} `; } catch (e) { out += string(e) + " "; } if (k == 3) { break; } }
							pool = [make_shared<U>(110 + k), make_shared<U>(120 + k), make_shared<U>(130 + k)];
							for (auto& u : pool) { try { out += `h${a.goneh(u, now)} `; } catch (e) { out += string(e) + " "; } if (k == 3) { break; } }
							pool = [make_shared<U>(210 + k), make_shared<U>(220 + k)];
							for (shared_ptr<U> u : pool) { try { out += `l${a.gone(u, now)} `; } catch (e) { out += string(e) + " "; } if (k == 3) { break; } }
						}
					}
					pool.clear();
					return out;
				}
				all();
			)", R"(
				class A { int o(const U& u) { return u.v * 3; } int h(const shared_ptr<U>& u) { return u.v * 5; } int s(const P& p) { return p.v * 7; } int hits = 0;
					int m(U& u) { return ++hits + u.v; } int r(shared_ptr<U>& u, int x) { u = make_shared<U>(x); return u.v; } int two(const U& a, const shared_ptr<U>& b, int k) { return a.v + b.v + k; }
					int on(const U& u) { return o(u); } int hn(const shared_ptr<U>& u) { return h(u); } int any(const auto& u) { return u.v; } int w(P& p) { p.v += 3; return p.v; } int c(P p) { return p.v; }
					int sn(P& p) { return s(p) + c(p); } int e(const int& x) { return x; } int en(int& x) { return e(x); } int gone(const U& u, int how) { change(how); return u.v; } int goneh(const shared_ptr<U>& u, int how) { change(how); return u.v; } }
				all();
			)", "class U { int extra = 1; int v = 0; int hits = 0; U(int x) { v = x; } } all();" });
			const std::string source = R"(
				class U { int v = 1; }
				class P { int v = 1; }
				class A { int o(const U& u) { int r = 0; for (int i = 0; i < 1; ++i) { r += u.v; } return r; } int h(const shared_ptr<U>& u) { int r = 0; for (int i = 0; i < 1; ++i) { r += u.v; } return r; } int s(const P& p) { int r = 0; for (int i = 0; i < 1; ++i) { r += p.v; } return r; } }
				int element_object(array<shared_ptr<U>>& us, A& a) { int s = 0; for (auto& u : us) { s += a.o(u); } return s; }
				int element_handle(array<shared_ptr<U>>& us, A& a) { int s = 0; for (auto& u : us) { s += a.h(u); } return s; }
				int element_value(array<P>& ps, A& a) { int s = 0; for (auto& p : ps) { s += a.s(p); } return s; }
				int local_object(array<shared_ptr<U>>& us, A& a) { shared_ptr<U> u = us[0]; int s = 0; for (int i = 0; i < 4; ++i) { s += a.o(u); } return s; }
				int object_on(const U& u, A& a) { int s = 0; for (int i = 0; i < 4; ++i) { s += a.o(u); } return s; }
				array<shared_ptr<U>> us = [make_shared<U>(), make_shared<U>(), make_shared<U>()]; array<P> ps = [P(), P(), P()]; A a;
				string of() { return `${element_object(us, a)} ${element_handle(us, a)} ${element_value(ps, a)} ${local_object(us, a)} ${object_on(us[0], a)}`; }
				of(); of();
			)";
			for (const char* const function : { "element_object", "element_handle", "element_value", "local_object", "object_on" }) {
				check_eq(size_t{1}, placed_words(source, function), function);
			}
			// a clock poll, one tick in 1024, falls on the range's step, the call, or the call a parameter is handed on by: the variable stays the place it names its element by
			const std::string long_walks = R"(
				class P { int v = 1; }
				int taken(const P& p) { int r = 0; for (int i = 0; i < 1; ++i) { r += p.v; } return r; }
				int handed(const P& p) { int r = 0; for (int i = 0; i < 1; ++i) { r += taken(p); } return r; }
				class T { int n = 0; T(const P& p) { for (int i = 0; i < 1; ++i) { n += p.v; } } int m(const P& p) { int r = 0; for (int i = 0; i < 1; ++i) { r += p.v; } return r; } }
				int by_name(array<P>& ps) { int s = 0; for (auto& p : ps) { s += taken(p); } return s; }
				int by_method(array<P>& ps, T& t) { int s = 0; for (auto& p : ps) { s += t.m(p); } return s; }
				int by_two(array<P>& ps) { int s = 0; for (auto& p : ps) { s += handed(p); } return s; }
				int by_new(array<P>& ps, T& t) { int s = 0; for (auto& p : ps) { T made(p); s += t.m(p) + made.n; } return s; }
				int by_value(array<P>& ps, T& t) { auto f = taken; int s = 0; for (auto& p : ps) { s += t.m(p) + f(p); } return s; }
				array<P> ps; for (int i = 0; i < 3000; ++i) { ps.push(P()); }
				string of() { T t(ps[0]); return `${by_name(ps)} ${by_method(ps, t)} ${by_two(ps)} ${by_new(ps, t)} ${by_value(ps, t)}`; }
				of(); of();
			)";
			for (const char* const function : { "by_name", "by_method", "by_two", "by_new", "by_value" }) {
				check(placed_words(long_walks, function) >= 1, function);
			}
		});
		// A method that stores into an array<int>& it is given: an array another call returned by value, or an element of one, is no place
		test("an_array_a_call_returned_by_value_is_no_place_for_a_method_that_writes_it", [this]() {
			const char* const source = R"(
				class H { array<int> c = [1, 2]; array<array<int>> rows = [[1, 2], [3, 4]]; array<int> get() { return c; } array<int>& ref() { return c; } array<array<int>> all() { return rows; } }
				class F { void set(array<int>& c) { c[1] = 70; } int peek(array<int>& c) { return c[1]; } int look(const array<int>& c) { return c[1]; } }
				array<int> made() { return [5, 6]; }
				string got() { H w; F f; [[warn_mode]] f.set(w.get()); return `${w.c}`; }
				string element() { H w; F f; [[warn_mode]] f.set(w.all()[1]); return `${w.rows}`; }
				string places() { H a; H b; H c; F f; f.set(a.ref()); f.set(b.c); f.set(c.rows[1]); return `${a.c} ${b.c} ${c.rows}`; }
				string reads() { H w; F f; var v = {"k": [7, 8]}; return `${f.peek(w.get())} ${f.look(w.get())} ${f.look(made())} ${f.look(v["k"])} ${f.look(w.all()[1])}`; }
				string twice(function<string()> f) { string r; for (int i = 0; i < 2; ++i) { try { r += f() + "; "; } catch (e) { r += e.message + "; "; } } return r; }
			)";
			auto e = make_engine();
			e->execute(source);
			const std::string refused = "Cannot pass non-lvalue to reference parameter 'c' of 'set'; ";
			check_eq(refused + refused, e->execute("twice(got)").as_string());
			check_eq(refused + refused, e->execute("twice(element)").as_string());
			check_eq(std::string("[1, 70] [1, 70] [[1, 2], [3, 70]]; [1, 70] [1, 70] [[1, 2], [3, 70]]; "), e->execute("twice(places)").as_string());
			check_eq(std::string("2 2 6 8 4; 2 2 6 8 4; "), e->execute("twice(reads)").as_string());
		});
		test("a_copied_function_that_asks_a_class_reference_for_members_alone_reads_them_through_a_handle", [this]() {
			const std::string takers = R"(
				class In { float z = 1.5; int k = 2; }
				class V { int x = 1; float f = 0.5; int n = 0; string s = "a"; In in = In(); array<int> xs = [1, 2]; shared_ptr<V> next; V(int a) { x = a; } int get() { return x + 1; } int use_count() { return 77; } int seen(const V& o) { return x * 100 + o.x; } }
				class D : V { int own = 9; D(int a) : super(a) { own = a + 40; } int get() override { return own; } }
				class Plain { int x = 3; Plain(int a) { x = a; } }
				shared_ptr<V> other = make_shared<V>(50); array<int> tally = [0];
				int value(const V& v) { return v.x; }
				float deep(const V& v) { return v.in.z + v.xs[1] + v.f; }
				int derived(const D& d) { return d.own + d.x; }
				int put(V& v, int by) { v.x += by; v.f = 2.5; v.in.k = by; v.xs[0] = v.x; v.s = "b"; return v.x + v.in.k; }
				int cold(V& v, int by) { v.x += 1; if (by == 2) { v.n %= 7; v.x *= 2; v.n -= 1; } return v.x + v.n; }
				int asked(V& v) { v.n += 1; return v.get() + v.n; }
				int nested(const V& v, int by) { return value(other) + v.x * by; }
				int pair(V& a, const V& b) { a.x += 1; return b.x * 10 + a.x; }
				int tallied(V& v) { tally[0] = tally[0] + v.x; v.x = tally[0]; return v.x; }
				int chained(V& v) { v.next = other; return v.next.x + v.x; }
				string text(const V& v) { return v.s + "."; }
				int both(V& v, int by) { if (by < 0) { V q = v; q.x = 5; return q.x; } v.x += 1; return v.x; }
				int hands(const V& v) { return value(v) + v.x; }
				int counts(const V& v) { return v.use_count() + v.x; }
				bool tested(const V& v) { return v.x > 0 && v == other; }
			)";
			const std::string every = " s += `${value(h)} ${deep(h)} ${put(h, k)} ${cold(h, k)} ${asked(h)} ${nested(h, k)} ${pair(h, h)} ${tallied(h)} ${chained(h)} ${text(h)} ${both(h, k - 1)} ${hands(h)} ${counts(h)} ${tested(h)} ${h.seen(h)} ${h.x}| `; ";
			const std::string reads = " s += `${value(h)} ${deep(h)} ${nested(h, k)} ${text(h)} ${hands(h)} ${counts(h)} ${tested(h)}| `; ";
			const std::pair<const char*, std::string> names[] = {
				{"an auto& loop name", "for (auto& h : hs) {" + every + "}"}, {"a const auto& loop name", "for (const auto& h : hs) {" + reads + "}"}, {"a V& loop name", "for (V& h : hs) {" + every + "}"},
				{"an auto loop name", "for (auto h : hs) {" + every + "}"}, {"a map's names", "for (auto& [n, h] : named) {" + every + "}"}, {"an auto& loop name over vars", "for (auto& h : vars) {" + every + "}"},
				{"a declared handle", "shared_ptr<V> h = hs[1];" + every}, {"an auto handle", "auto h = hs[1];" + every}, {"a name of a field", "auto& h = box.h;" + every}, {"a name of an entry", "auto& h = named[\"b\"];" + every},
				{"a handle a closure shares", "shared_ptr<V> h = hs[0]; auto f = [&]() {" + every + "}; f();"}, {"a handle of the derived class", "shared_ptr<D> h = make_shared<D>(3); s += `${derived(h)} `;" + every},
				{"a name that is derived", "for (auto& h : ds) { s += `${derived(h)} `;" + every + "}"}, {"class values", "for (auto& h : owns) {" + every + "}"}};
			for (const auto& [name, text] : names) {
				agree({takers + R"(
					class Box { shared_ptr<V> h; Box(shared_ptr<V> a) { h = a; } }
					string run() {
						string s = "";
						for (int k = 0; k < 4; ++k) {
							array<shared_ptr<V>> hs = [make_shared<V>(1), make_shared<D>(2)]; map<string, shared_ptr<V>> named = {"a": hs[0], "b": hs[1]}; array<var> vars = [hs[0], hs[1]];
							array<shared_ptr<D>> ds = [make_shared<D>(6)]; array<V> owns = [V(7), V(8)]; Box box = Box(hs[1]);
							)" + text + " s += `${hs[0].x} ${hs[1].x}; `;\n} return s; } /* " + name + " */ run();", "run();"});
			}

			// ... and a field, a program's variable or its handle, which no slot of the caller holds: a function that only stores numbers reads it where it is too
			const auto over = [](std::string text, std::string_view place) {
				for (size_t at = text.find('h'); at != std::string::npos; at = text.find('h', at + 1)) {
					if ((at && (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_')) || std::isalnum(static_cast<unsigned char>(text[at + 1]))) { continue; }
					text.replace(at, 1, place);
					at += place.size();
				}
				return text;
			};
			const std::string program = R"(
				class Box { V v = V(4); shared_ptr<V> h = make_shared<V>(5); V spare = V(6); void renew(int k) { v = V(k); h = make_shared<D>(k + 1); }
					string own(int k) { string s = "";)" + over(every, "v") + over(every, "h") + over(every, "this.spare") + R"( return s; } }
				class Outer { Box box; shared_ptr<Box> far = make_shared<Box>(); }
				V gv = V(7); shared_ptr<V> gh = make_shared<D>(8); Box gbox; Outer outer; var any = V(9); var anyh = make_shared<V>(10);
				void renew(int k) { gv = V(k); gh = make_shared<V>(k + 1); any = V(k + 2); anyh = make_shared<D>(k + 3); gbox.renew(k + 4); outer.box.renew(k + 5); outer.far.renew(k + 6); }
				int later(int k) { renew(k * 10); return k; }
				int first(const V& v, int k) { return v.x; }
				class One { int z = 1; int first(const V& v, int k) { return v.x + z; } }
			)";
			for (const char* const place : {"box.v", "box.h", "box.spare", "gv", "gh", "gbox.v", "gbox.h", "outer.box.v", "outer.box.h", "outer.far.v", "outer.far.h", "boxes[k % 2].v", "boxes[1].h", "any", "anyh", "unmade"}) {
				agree({takers + program + R"(
					string run() {
						string s = ""; Box box; One one; array<Box> boxes = [Box(), Box()];
						for (int k = 0; k < 4; ++k) {)" + over(every, place) + " s += `${first(" + place + ", later(k))} ${one.first(" + place + ", later(k + 1))} ${nested(" + place + ", later(k))} ${both(" + place + ", later(k))} ${" + place + ".x} ${box.own(k)}; `;" + R"(
							if (k == 2) { renew(k); box.renew(k); } }
						return s + `${gv.x} ${gh.x} ${gbox.v.x} ${outer.box.h.x} ${outer.far.v.x} ${boxes[1].h.x}`;
					}
					V unmade = V(3);
					run(); /* )" + place + " */", "run();"});
			}

			// a null handle, one that becomes null, another class's object: what the call says
			agree({takers + R"(
				int named(auto& p, V& v) { p = other; v.x += 1; return v.x; }
				int emptied(auto& p, V& v) { p = null; v.x += 1; return v.x; }
				string tries(auto run) { try { return `${run()} `; } catch (e) { return `${e} `; } }
				string run() {
					string s = "";
					for (int k = 0; k < 3; ++k) {
						array<shared_ptr<V>> hs = [make_shared<V>(1), null, make_shared<D>(2), make_shared<V>(3)]; array<var> vars = [hs[0], null, make_shared<Plain>(4), 5]; shared_ptr<V> none = null;
						for (auto& h : hs) { try { s += `${value(h)} `; } catch (e) { s += `${e} `; } try { s += `${put(h, k)} `; } catch (e) { s += `${e} `; } try { s += `${derived(h)} `; } catch (e) { s += `${e} `; } }
						for (auto& h : vars) { try { s += `${value(h)} `; } catch (e) { s += `${e} `; } }
						s += tries([&]() { return value(none); }); try { s += `${cold(none, k)} `; } catch (e) { s += `${e} `; }
						auto keep = hs[0]; auto& a = hs[0]; s += `${named(a, a)} ${keep.x} ${hs[0].x} `; auto last = hs[3]; auto lasting = last; s += `${emptied(last, last)} ${lasting.x} ${last == null} `;
						other.x = 50;
					}
					return s;
				} run();)", "run();"});

			const auto left = [&](const std::string& call) {   // a leaf with an exit at its every word leaves one exactly where it stood over the name
				auto eng = engine_for(4);
				(void)answer(*eng, takers + "void run() { array<shared_ptr<V>> hs = [make_shared<D>(1), make_shared<D>(2)]; for (int k = 0; k < 3; ++k) { for (auto& h : hs) { " + call + " } } } run();");
				return jai::detail::engine_access::cells_counters(*eng).leaf_exits;
			};
			for (const char* const call : {"value(h);", "deep(h);", "derived(h);", "put(h, k);", "cold(h, k);", "pair(h, h);", "tallied(h);", "chained(h);"}) { check_eq(6ull, left(call), call); }
			for (const char* const call : {"tested(h);", "both(h, k);"}) { check_eq(0ull, left(call), call); }
		});
	}

private:
	inline static const std::string k_takers = R"(
		class P { int v = 3; P(int a) { v = a; } int get() { return v; } int plus(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } return n + v; } }
		void bump(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } }
		int read(P& p, const string& s) { int r = 0; for (int i = 0; i < 1; ++i) { r += p.get(); } return r + s.size(); }
		int any(auto& a) { int r = 0; for (int i = 0; i < 1; ++i) { r += a.v; } return r; }
		int held(shared_ptr<P>& h) { int r = 0; for (int i = 0; i < 1; ++i) { r += h.v; } return r; }
	)";

	static constexpr const char* k_ways[] = {"interpreter", "vm", "registers", "every call a call", "each word leaves its leaf", "each third word", "each seventh word"};
	static std::shared_ptr<engine> engine_for(size_t way) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way > 0) { jai::detail::engine_access::register_vm(*eng, way >= 2); }
		if (way == 3) {
			jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never);
			jai::detail::engine_access::inline_forms(*eng, 1);
		}
		if (way >= 4) {   // a function of any size is copied
			eng->inline_word_cutoff(1000000);
			jai::detail::engine_access::leaf_exit_every(*eng, way == 4 ? 1 : way == 5 ? 3 : 7);
		}
		eng->add_function("again", [host = eng.get()](const std::string& text) { host->execute(text); });
		return eng;
	}
	static std::string answer(engine& eng, const std::string& source) {
		try {
			const script_value result = eng.execute(source);
			return result.is_string() ? result.as_string() : std::string("no text");
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng.format_stack_trace();
		}
	}

	// each step run in the engine the ones before it left answers as the interpreter does
	void agree(const std::vector<std::string>& steps) {
		std::vector<std::string> oracle;
		auto interpreted = engine_for(0);
		for (const std::string& step : steps) {
			oracle.push_back(answer(*interpreted, step));
			check_true(oracle.back().find("parse failed") == std::string::npos && oracle.back().find("static check failed") == std::string::npos, oracle.back());
		}
		for (size_t way = 1; way < std::size(k_ways); ++way) {
			auto eng = engine_for(way);
			for (size_t i = 0; i < steps.size(); ++i) { check_eq(oracle[i], answer(*eng, steps[i]), std::string(k_ways[way]) + ", step " + std::to_string(i)); }
		}
	}

	static std::string listing(const std::string& source, const std::string& function, size_t way = 2) {
		auto eng = engine_for(way);
		(void)answer(*eng, source);
		const script_value named = eng->execute(function);
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		const auto* body = thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		return body && body->reg_body ? jai::vm::disassemble(*body->reg_body, jai::detail::engine_access::get_symbolizer(*eng)) : std::string();
	}
	static size_t placed_words(const std::string& source, const std::string& function) {
		const std::string text = listing(source, function, 3);
		size_t found = 0;
		for (size_t at = text.find("\tPLACE_ARG "); at != std::string::npos; at = text.find("\tPLACE_ARG ", at + 1)) { ++found; }
		return found;
	}
};

} // namespace jai::foundry::tests

using register_named_argument_tests = jai::foundry::tests::register_named_argument_tests;
FOUNDRY_REGISTER(register_named_argument_tests)
