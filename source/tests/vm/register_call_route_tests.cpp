#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <array>
#include <fstream>
#include <map>
#include <string>
#include <utility>

// A call whose callee the program fixes costs the same however it is spelled: a namespace's function, a class's static by its qualified name or
// bare inside the class, inherited or not, is probed, called and inlined as a plain function is, and what moves the name's meaning is seen
namespace jai::foundry::tests {
class register_call_route_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_call_route_tests() : suite("Register Call Routes") {}

	void forge_tests() override {
		test("a_small_callee_is_inlined_in_every_spelling", [this]() {
			const std::string loop = "(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + CALL) % 100003; } return s; }";
			const auto spelled = [&](const std::string& a_place, const std::string& a_call, const std::string& a_run) {
				std::string text = "int mix(int a, int b) { return a * 10 + b; } namespace ns { int mix(int a, int b) { return a * 11 + b; } }\n"
				                   "class C { static int mix(int a, int b) { return a * 12 + b; } } class D : C { int pad = 1; }\n" + a_place + "\n" + a_run;
				text.replace(text.find("LOOP"), 4, loop);
				text.replace(text.find("CALL"), 4, a_call);
				const std::string listing = agree(text, "go");
				const std::string ahead = listing.substr(0, listing.find("kind exits:"));
				check_true(!listing.empty() && ahead.size() < listing.size(), a_call + " in " + a_place + " run by " + a_run + " has its call out of line: " + listing);
				for (const char* word : { "CALL_DIRECT", "PROBE_CALLEE", "CALL_VAL", "GET_STATIC" }) { check_true(ahead.find(word) == std::string::npos, a_call + " in " + a_place + " is inlined: " + listing); }
			};
			for (const char* call : { "mix(i, s)", "ns::mix(i, s)", "C::mix(i, s)", "D::mix(i, s)" }) { spelled("int goLOOP", call, "go(60);"); }
			for (const char* call : { "mix(i, s)", "E::mix(i, s)", "C::mix(i, s)" }) {
				for (const char* entered : { "E::go(60);", "int run() { return E::go(60); } run();", "var f = E::go; f(60);" }) { spelled("class E : D { static int goLOOP }", call, entered); }
				spelled("class E : D { int goLOOP }", call, "E e; e.go(60);");
			}
		});

		test("a_larger_callee_is_an_ordinary_direct_call", [this]() {
			const std::string listing = agree(R"(
				namespace ns { int sum(int n) { int t = 0; for (int k = 0; k < n; ++k) { t += k * n; } return t; } }
				class C { static int sum(int n) { int t = 0; for (int k = 0; k < n; ++k) { t += k + n; } return t; } }
				int go(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + ns::sum(i % 7) + C::sum(s % 5)) % 100003; } return s; }
				string run() { return `${go(60)} ${go(9)}`; }
				run();
			)", "go");
			check_true(listing.find("CALL_DIRECT") != std::string::npos && listing.find("CALL_VAL") == std::string::npos && listing.find("GET_STATIC") == std::string::npos, "no name is read: " + listing);
		});

		test("the_static_the_language_names_is_the_one_called", [this]() {
			agree(R"(
				class B { static int mix(int a, int b) { return a * 10 + b; } static int pick(int a) { return mix(a, 1); }
					int step(int a) { return mix(a, 2); } int both(int a) { return mix(a, 3) + B::mix(a, 4) + pick(a); } }
				class D : B { static int mix(int a, int b) { return a * 1000 + b; } int step2(int a) { return mix(a, 2); } }
				class F : B { int mix = 5; int step3(int a) { return B::mix(a, mix); } }
				class M : B { int mix(int a, int b) { return 0 - a - b; } int step4(int a) { return mix(a, 9); } }
				class S : B { int pad = 1; int step5(int a) { return mix(a, pad) + S::mix(a, pad) + pick(a); } }
				int walk(array<shared_ptr<B>>& all, int n) { int s = 0; for (int i = 0; i < n; ++i) { try { s = (s * 3 + all[i % all.size()].step(i)) % 100003; } catch (e) { s += 7; } } return s; }
				string bad(int w) { F f; M m; try { return w == 0 ? `${f.step(3)}` : `${m.step(3)} ${m.both(3)}`; } catch (e) { return `${e}`; } }
				string run() {
					string r = ""; B b; D d; F f; M m; S t;
					for (int i = 0; i < 40; ++i) { r += `${b.step(i)} ${d.step(i)} ${d.step2(i)} ${b.both(i)} ${d.both(i)} ${D::mix(i, 7)} ${D::pick(i)} ${f.step3(i)} ${m.step4(i)} ${t.step5(i)};`; }
					array<shared_ptr<B>> all = [make_shared<B>(), make_shared<D>(), make_shared<S>(), make_shared<M>(), make_shared<F>()];
					return r + `${walk(all, 100)} ${bad(0)} ${bad(1)}`;
				}
				run();
			)", "step");
		});

		// a local, a parameter or a field of a static's name, and a program variable or function under a namespace's
		test("a_nearer_name_answers_first", [this]() {
			agree(R"(
				int K = 100; int mix(int a) { return a + 5000; }
				namespace ns { int K = 5; int mix(int a) { return a * K; } int far(int a) { return mix(a) + ::mix(a) + K; } class C { static int f(int a) { return a * K + mix(a); } static int g(int a) { return f(a) + C::f(a) + ns::C::f(a); } int m(int a) { return f(a) + g(a); } } }
				class C { static int f(int a) { return a * K; } static int g(int a) { return f(a) + mix(a); }
					static int own(int a) { function f = [](int b) -> int { return b * 7; }; return f(a) + C::f(a); }
					static int par(function f, int a) { return f(a) + C::f(a); }
					static int num(int a) { int g = a + 1; return g + C::g(a); }
					int inst(int a) { function f = [](int b) -> int { return b * 9; }; return f(a) + C::f(a) + g(a); } }
				string run() {
					string r = ""; C c; ns::C n;
					for (int i = 0; i < 40; ++i) { r += `${ns::mix(i)} ${ns::far(i)} ${ns::C::f(i)} ${ns::C::g(i)} ${n.m(i)} ${C::f(i)} ${C::g(i)} ${C::own(i)} ${C::par([](int q) -> int { return q - 1; }, i)} ${C::num(i)} ${c.inst(i)};`; if (i == 20) { K = 3; ns::K = 4; } }
					return r;
				}
				run();
			)", "g");
		});

		test("a_private_static_is_its_classes_alone", [this]() {
			agree(R"(
				[[warn_mode]];
				class P { private: int secret = 3; static int hid(int a) { return a + 1; } P(int a) { secret = a; }
					public: static P make(int a) { return P(a); } static int peek(const P& p, int a) { return p.secret * a; } static int twice(int a) { return hid(a) + P::hid(a); }
					int inst(int a) { return hid(a) + P::hid(a) + secret; } }
				class Q : P { public: static int kid(int a) { return hid(a) * P::hid(a); } }
				namespace ns { class R { private: int secret = 4; static int hid(int a) { return a + 2; } public: static int open(int a) { R r; return r.secret + hid(a) + R::hid(a); } int inst(int a) { return hid(a) + open(a); } } }
				int outside(int a) { return P::hid(a); }
				int reader(const P& p) { return p.secret; }
				string tried(int way, int a) { try { return way == 0 ? `${outside(a)}` : way == 1 ? `${reader(P::make(a))}` : `${P::hid(a)}`; } catch (e) { return `${e}`; } }
				string run() {
					string r = ""; ns::R n;
					for (int i = 0; i < 30; ++i) { P p = P::make(i); r += `${P::peek(p, i)} ${P::twice(i)} ${p.inst(i)} ${Q::kid(i)} ${ns::R::open(i)} ${n.inst(i)} ${tried(i % 3, i)};`; }
					return r;
				}
				run();
			)", "twice");
		});

		test("overloads_defaults_references_coroutines_and_recursion", [this]() {
			agree(R"(
				int calls = 0; int bump(int a) { ++calls; return a; }
				class N { int v = 0; N(int a) { v = a; } N operator+(const N& o) { return N(v + o.v); } }
				namespace ns {
					int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + ns::fib(n - 2); }
					int more(int a, int b = 4) { return a * b; }
					int kind(int a) { return a + 1; } int kind(string a) { return a.size(); }
					var loose(var a, var b) { return a + b; }
					void add(int& to, int by) { to += by; }
					coroutine int up(int n) { for (int i = 0; i < n; ++i) { yield i; } }
				}
				class C {
					static int count = 0; static int next() { ++count; return count; } static int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + C::fib(n - 2); }
					static int more(int a, int b = 6) { return a * b; } static int kind(int a) { return a + 2; } static int kind(string a) { return a.size() * 2; }
					static var loose(var a, var b) { return a + b; } static void add(int& to, int by) { to += by; }
					static int lam(int a) { auto f = [a](int b) -> int { return a * b; }; return f(3); }
					static coroutine int up(int n) { for (int i = 0; i < n; ++i) { yield i * 2; } }
					static float half(int a) { return a * 0.5; } static string text(int a, string b) { return `${a}${b}`; }
					static int chain(int a) { return more(a) + kind(a) + kind("abc") + next() + lam(a); }
				}
				string run() {
					string r = `${ns::fib(15)} ${C::fib(15)} `;
					for (int i = 0; i < 30; ++i) {
						int x = i; ns::add(x, i); C::add(x, 1); int u = 0; for (int v : ns::up(3)) { u += v; } for (int v : C::up(3)) { u += v; }
						r += `${ns::more(i)} ${ns::more(i, 2)} ${ns::kind(i)} ${ns::kind("ab")} ${ns::loose(i, 0.5)} ${ns::loose("a", "b")} ${ns::loose(N(i), N(1)).v} ${x} ${u} `;
						r += `${C::more(i)} ${C::more(i, 2)} ${C::next()} ${C::kind(i)} ${C::loose(i, 1)} ${C::loose("a", "b")} ${C::lam(i)} ${C::half(i)} ${C::text(i, "z")} ${C::chain(bump(i))} ${ns::more(bump(i), bump(2))};`;
					}
					return r + `${calls}`;
				}
				run();
			)", "chain");
		});

		test("a_raise_is_traced_through_the_same_frames", [this]() {
			for (int way = 0; way < 3; ++way) {
				agree(R"(
				namespace ns { int div(int a, int b) { return a / b; } int deep(int a) { return div(10, a) + 1; } }
				class C { static int div(int a, int b) { return a / b; } static int deep(int a) { return div(10, a) + C::div(6, a); } int m(int a) { return deep(a); } }
				int go(int way) { int s = 0; C c; for (int i = 5; i >= 0; --i) { s += way == 0 ? ns::deep(i) : way == 1 ? C::deep(i) : c.m(i); } return s; }
				string run() { string r = ""; for (int w = 0; w < 3; ++w) { try { r += `${go(w)}`; } catch (e) { r += `${e};`; } } return r; }
				run();
				)" + ("go(" + std::to_string(way) + ");"), "go", true);
			}
		});

		// a function or a class changed between calls, inside the arguments of the call that names it, and under a subclass that did not change
		test("a_redefined_callee_is_reached", [this]() {
			const char* const changes[] = {
				"namespace ns { int f(int a) override { return a + 100; } }",
				"class B { static int g(int a) { return a + 200; } static int h(int a) { return g(a) * 2; } static int k(int a) { return h(a) + free(a); } }",
				"class B { static int g(int a) { return a + 300; } static int h(int a) { return g(a) * 2; } static int k(int a) { return h(a) + free(a); } static int free(int a) { return a * 1000; } static int K = 7; }",
				"class D : B { static int g(int a) { return 0 - a; } int m(int a) { return g(a) + B::h(a) + D::g(a); } static int q(int a) { return free(a) + g(a); } static int z(int a) { return a + K; } }",
				"class B { static int g(int a) { return a + 200; } static int g(string a) { return 7; } static int h(int a) { return g(a) * 2; } static int k(int a) { return h(a) + free(a); } }",
				"class D : B { int g = 4; int m(int a) { return g + B::h(a) + D::k(a); } static int q(int a) { return B::g(a); } static int z(int a) { return a; } }",
				"namespace ns { int f(string a) { return 9; } }",
				"class B { private: static int g(int a) { return a + 1; } public: static int h(int a) { return g(a) * 2; } static int k(int a) { return h(a) + free(a); } }",
			};
			for (size_t i = 0; i < std::size(changes); ++i) { std::ofstream(jai::foundry::test_temp_directory() / ("route_" + std::to_string(i + 1) + ".jai")) << changes[i]; }
			agree(R"(
				int K = 3; int free(int a) { return a * 5; }
				namespace ns { int f(int a) { return a + 1; } int g(int a) { return f(a) * 2; } }
				class B { static int g(int a) { return a + 2; } static int h(int a) { return g(a) * 2; } static int k(int a) { return h(a) + free(a); } }
				class D : B { int m(int a) { return g(a) + B::h(a) + D::g(a); } static int q(int a) { return free(a) + g(a); } static int z(int a) { return a + K; } }
				string go() { D d; int s = 0; int t = 0; int u = 0; int w = 0; int x = 0; for (int i = 0; i < 30; ++i) { s += ns::f(i) + ns::g(i); t += B::g(i) * 3 + B::h(i); u += d.m(i); w += B::k(i); x += D::q(i) * 2 + D::z(i); } return `${s} ${t} ${u} ${w} ${x}`; }
				int bring(int n) { run_file("route_" + to_string(n) + ".jai"); return 1; }
				string during() { string r = ""; for (int i = 0; i < 8; ++i) { r += `${ns::f(i == 3 ? bring(1) : i)} ${B::g(i == 5 ? bring(2) : i)} ${B::h(i)};`; } return r; }
				string run() { string r = go() + "|" + during() + "|" + go(); for (int n = 3; n < 9; ++n) { try { bring(n); r += "|" + go(); } catch (e) { r += `|${e}`; } } return r; }
				run();
			)", "go");
		});

		// a namespace of a class's name takes a static the code outside the class and C::m inside it call; a variable takes its function's name
		test("a_name_a_namespace_declares_again_is_the_one_called", [this]() {
			const char* const changes[] = {
				"namespace C { int m(int a) override { return a + 100; } }",
				"namespace D { int m(int a) override { return a + 200; } }",
				"namespace C { int m(int a) override { return a + 300; } var n = [](int a) { return a + 400; }; }",
				"namespace ns { var f = [](int a) { return a + 500; }; }",
			};
			for (size_t i = 0; i < std::size(changes); ++i) { std::ofstream(jai::foundry::test_temp_directory() / ("again_" + std::to_string(i + 1) + ".jai")) << changes[i]; }
			agree(R"(
				class C { static int m(int a) { return a + 1; } static int n(int a) { return a + 2; } int own() { return C::m(1) + C::n(1) * 1000; } int bare() { return m(1) + n(1) * 1000; } }
				class D : C { int own2() { return D::m(1); } }
				namespace ns { int f(int a) { return a + 3; } int g() { return f(1); } }
				int leaf() { return C::m(1); }
				string go() { return `${C::m(1)} ${C::n(1)} ${D::m(1)} ${leaf()} ${C().own()} ${C().bare()} ${D().own2()} ${ns::f(1)} ${ns::g()}`; }
				string run() { string r = go(); for (int n = 1; n < 5; ++n) { run_file("again_" + to_string(n) + ".jai"); r += "|" + go(); } return r; }
				run();
			)", "go");
		});

		// a static whose class an argument declares again is the one the class then has, whichever route its call takes: its frame needs the
		// class's scope or none, the class is a namespace's, the static a base's; a value that holds one keeps it
		test("a_static_whose_class_an_argument_changes_is_the_new_one", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "route_during.jai") <<
				"class B { static int n = 0; static int g(int a) { return a + 200; } static int h(int a) { n = n + 3; return g(a) * 2 + n; } static int g2(int a, int b) { return a - b; } }\n"
				"class D : B { static int own(int a) { return a + 900; } } namespace ns { class B { static int g(int a) { return a + 500; } } } class Q { static int other = 1; }";
			for (const char* call : { "B::g(i == 5 ? late() : i)", "B::h(i == 5 ? late() : i)", "B::g2(i, i == 5 ? late() : i)", "ns::B::g(i == 5 ? late() : i)", "D::g(i == 5 ? late() : i)", "D::h(i == 5 ? late() : i)",
			                          "D::own(i == 5 ? late() : i)", "Q::s(i == 5 ? late() : i)", "held(i == 5 ? late() : i)", "B::g(B::h(i == 5 ? late() : i))" }) {
				std::string text = R"(
					class B { static int n = 0; static int g(int a) { return a + 2; } static int h(int a) { n = n + 1; return g(a) * 2 + n; } static int g2(int a, int b) { return a + b; } }
					class D : B { static int own(int a) { return a + 9; } } namespace ns { class B { static int g(int a) { return a + 5; } } } class Q { static int s(int a) { return a; } }
					int late() { run_file("route_during.jai"); return 1; }
					string go() { string r = ""; auto held = B::g; for (int i = 0; i < 8; ++i) { try { r += `${CALL};`; } catch (e) { r += `<${e}>`; } } return r; }
					go();
				)";
				text.replace(text.find("CALL"), 4, call);
				agree(text, "go");
			}
		});

		// the same at a program's top level, whose code compiles before the program has declared the class: every callee written with a path
		test("a_static_called_where_its_class_is_declared_is_looked_up_at_the_call", [this]() {
			const char* const changes[] = {
				"class Q { static int s(int x) { return x + 500; } static int t(int x) { return s(x) * 3; } static var held = [](int x) { return x + 2; }; class Z { int z = 0; Z(int a) { z = a; } static int s(int x) { return x + 20; } } }",
				"class Q { static int s(int x) { return x + 700; } static int t(int x) { return s(x) * 4; } static var held = [](int x) { return x + 3; }; class Z { int z = 0; Z(int a) { z = a * 7; } static int s(int x) { return x + 60; } } }",
				"namespace N { class C { int x = 0; C(int a) { x = a * 3; } static int s(int x) { return x + 80; } } }",
				"namespace N { int f(int x) override { return x + 90; } }",
				"class Q { static int u = 1; }",
			};
			for (size_t i = 0; i < std::size(changes); ++i) { std::ofstream(jai::foundry::test_temp_directory() / ("level_" + std::to_string(i + 1) + ".jai")) << changes[i]; }
			agree_everywhere(R"(
				[[warn_mode]];
				class Q { static int s(int x) { return x + 10; } static int t(int x) { return s(x) * 2; } static var held = [](int x) { return x + 1; }; class Z { int z = 0; Z(int a) { z = a; } static int s(int x) { return x + 20; } } }
				namespace N { int f(int x) { return x + 30; } class C { int x = 0; C(int a) { x = a; } static int s(int x) { return x + 40; } } int k = 3; }
				class D : Q { int pad = 1; }
				int same(int n) { return n; } int load(int n) { run_file("level_" + to_string(n) + ".jai"); return 2; }
				string out = `${Q::s(same(1))} ${Q::t(same(1))} ${Q::held(same(1))} ${Q::Z(same(1)).z} ${Q::Z::s(same(1))} ${N::f(same(1))} ${N::C(same(1)).x} ${N::C::s(same(1))} ${D::s(same(1))}\n`;
				try { out += `${Nope::s(same(1))}`; } catch (e) { out += `${e}\n`; }
				try { out += `${Q::none(same(1))}`; } catch (e) { out += `${e}\n`; }
				try { out += `${N::none(same(1))}`; } catch (e) { out += `${e}\n`; }
				try { out += `${N::k(same(1))}`; } catch (e) { out += `${e}\n`; }
				out += `${Q::s(load(1))} ${Q::t(load(2))} ${Q::s(Q::t(load(1)))} ${Q::held(load(2))} ${Q::Z::s(load(1))} ${Q::Z(load(2)).z} ${N::C::s(load(3))} ${N::C(load(3)).x} ${N::f(load(4))} ${D::s(load(1))}\n`;
				for (int i = 0; i < 6; ++i) { out += `${Q::s(i % 2 == 0 ? load(1) : load(2))} ${Q::t(i % 3 == 0 ? load(2) : same(i))} `; }
				try { out += `${Q::s(load(5))}`; } catch (e) { out += `${e}\n`; }
				try { out += `${Q::s(load(1))}`; } catch (e) { out += `${e}\n`; }
				load(1); out + `${Q::s(load(2))}`;
			)");
		});

		// a warm call's callee waits for an argument that declares it again, calls the site once more, which keeps the new one, and makes other
		// functions: the one that waits is still the one the call found, or for a static the class's own now
		test("a_callee_outlives_its_reload_while_its_arguments_run", [this]() {
			for (int n = 1; n < 20; ++n) {
				const std::string k = std::to_string(n);
				std::ofstream(jai::foundry::test_temp_directory() / ("outlive_" + k + ".jai")) << "class Q { static int s(int x) { return x + " + k + "00; } static int t(int x) { return s(x) * " + k + "; } } int f(int x) { return x + " + k + "000; } class K { int k = 0; K(int a) { k = a * " + k + "; } }";
				std::ofstream spare(jai::foundry::test_temp_directory() / ("spare_" + k + ".jai"));
				for (int i = 0; i < 60; ++i) { spare << "int spare_" << k << "_" << i << "(int a) { return a + " << i << "; }\n"; }
			}
			agree_everywhere(R"(
				class Q { static int s(int x) { return x + 1; } static int t(int x) { return s(x) * 2; } } int f(int x) { return x + 5; } class K { int k = 0; K(int a) { k = a; } }
				int same(int n) { return n; }
				int swap(int n) { run_file(`outlive_${n}.jai`); if (n % 3 != 0) { go(0); } run_file(`spare_${n}.jai`); return n; }
				string go(int n) {
					string r = "";
					for (int i = 0; i < 6; ++i) { r += `${Q::s(i == 4 && n > 0 ? swap(n) : same(i))} ${Q::t(i == 3 && n > 0 ? swap(n + 1) : same(i))} ${f(i == 2 && n > 0 ? swap(n + 2) : same(i))} ${K(i == 1 && n > 0 ? swap(n + 3) : same(i)).k} `; }
					return r;
				}
				string out = go(0) + go(0); for (int n = 1; n < 12; ++n) { out += "\n" + go(n); } out;
			)");
		});

		// the same where the argument is a coroutine's yield, whose call waits while the program runs on, and where it resumes a coroutine that
		// declares the callee again: neither call stands among those of the code that then takes the site
		test("a_callee_that_waits_beside_a_coroutine_outlives_its_reload", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "beside.jai") << "int f(int x) { return x + 4000; }";
			std::ofstream spare(jai::foundry::test_temp_directory() / "beside_spare.jai");
			for (int i = 0; i < 200; ++i) { spare << "int beside_" << i << "(int a) { return a + " << i << "; }\n"; }
			spare.close();
			for (int way = -2; way < 4; ++way) {
				const auto e = make(way, nullptr);
				const auto told = [&](const char* a_text) { return e->execute(a_text).to_string(); };
				auto many = [&, round = 0]() mutable {   // enough programs for the vm to let go of the code nothing runs
					++round;
					for (int i = 0; i < 300; ++i) { e->execute("int many_" + std::to_string(round) + "_" + std::to_string(i) + "(int a) { return a; } many_" + std::to_string(round) + "_" + std::to_string(i) + "(1);"); }
				};
				const std::string label = "way " + std::to_string(way);
				e->execute("int f(int x) { return x + 10; }");
				e->execute("int at(var given, int i) { return i; } int g(var h) { return f(h.next()); } coroutine int calm() { while (true) { yield 1; } }");
				e->execute("coroutine int waits() { int got = 0; for (int i = 0; i < 9; ++i) { got = f(at(yield got, i)); } }");
				e->execute("var first = waits(); first.next(); first.next(); var held = waits(); held.next(); held.next();");
				e->execute("int f(int x) { return x + 1000; }");
				e->execute("var later = waits(); later.next(); later.next();");
				many();
				check_eq(std::string("11 1001 1002 1002"), told("`${held.next()} ${later.next()} ${held.next()} ${later.next()}`"), label);
				e->execute("first = 0; int f(int x) { return x + 20; }");
				many();
				e->execute("var told = 0; coroutine int swaps() { run_file(\"beside.jai\"); told = g(calm()); run_file(\"beside_spare.jai\"); yield 7; } g(calm()); g(calm());");
				check_eq(std::string("27 4001"), told("`${g(swaps())} ${told}`"), label);
			}
		});

		// a call that changes to its callee's scope and back, however the callee ends: one depth that alternates among more scopes than its
		// record keeps, every kind of result, an exception, a local's destructor that calls out, recursion between scopes, a reload under the call
		test("a_callee_of_another_scope_returns_to_its_callers", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "scope_again.jai") << "namespace A { int step(int a) override { k += 1; return a + k * 100; } } namespace C { int k = 7000; }";
			agree_everywhere(R"(
				string said = ""; int k = 1; int up(int a) { return a + k; }
				class Box { int v = 0; string n = ""; Box(int a, string b) { v = a; n = b; } ~Box() { said += `${A::step(0) % 10}${n}`; } }
				namespace A { int k = 10; int step(int a) { return a + k; } string name(int a) { return `a${a + k}`; } void bump(int a) { k += a % 2; } Box make(int a) { Box b = Box(a + k, "m"); return b; } shared_ptr<Box> hold(int a) { return make_shared<Box>(a + k, "h"); }
					int deep(int a) { if (a < 1) { return k; } return B::deep(a - 1) + k; } int fail(int a) { Box b = Box(a, "f"); if (a % 3 == 0) { throw `no ${a + k}`; } return a + k; } var any(int a) { if (a % 2 == 0) { return a + k; } return `v${k}`; } array<int> list(int a) { return [a, k]; }
					class P { int x = 0; P(int a) { x = a + k; } int get(int a) { return x + k + a; } static int s(int a) { return a + k; } } int mixed(int a) { return ::up(a) + C::step(a) + k; } float half(int a) { return (a + k) / 4.0; } bool odd(int a) { return (a + k) % 2 == 1; } }
				namespace B { int k = 20; int step(int a) { return a + k; } int deep(int a) { if (a < 1) { return k; } return A::deep(a - 1) + k + up(a); } }
				namespace C { int k = 30; int step(int a) { return a + k; } } namespace D { int k = 40; int step(int a) { return a + k; } namespace E { int k = 50; int step(int a) { return a + k + D::step(a); } } }
				int load(int n) { run_file("scope_again.jai"); return n; }
				string go(int turns) {
					string r = "";
					for (int i = 0; i < turns; ++i) {
						r += `${A::step(i)} ${B::step(i)} ${C::step(i)} ${D::step(i)} ${D::E::step(i)} ${up(i)} ${A::name(i)} ${A::any(i)} ${A::half(i)} ${A::odd(i)} ${A::list(i)[1]} ${A::deep(i % 7)} ${B::deep(i % 5)} ${A::mixed(i)} `;
						A::bump(i); Box b = A::make(i); auto h = A::hold(i); A::P p = A::P(i); r += `${b.v}${b.n} ${h.v} ${p.get(i)} ${A::P::s(i)} `;
						try { r += `${A::fail(i)} `; } catch (e) { r += `<${e}> `; }
						r += `${k} ${A::step(B::step(C::step(up(i))))};`;
					}
					return r;
				}
				string out = go(12); out += go(3) + `${A::step(load(2))} ${A::step(1)} `; out += go(6); out + said;
			)");
		});

		test("a_constructor_written_with_its_path_is_called_as_by_its_name", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "path_again.jai") << "namespace N { class C { int x = 0; C(int a, int b = 1) { x = a * 3 + b; } C(string t) { x = 7; } } } class Q { class S { int x = 0; S(int a) { x = a * 5; } } }";
			const std::string listing = agree(R"(
				[[warn_mode]];
				namespace N { int k = 3; class C { int x = 0; C(int a, int b = 4) { x = a + b + k; } C(const C& o) { x = o.x + 1000; } } class Base { int y = 1; Base(int a) { y = a; } } class D : Base { int z = 2; D(int a) : super(a + 1) { z = a; } }
					class Hid { int x = 0; private: Hid(int a) { x = a; } public: static Hid make(int a) { return N::Hid(a); } } namespace M { class C { int x = 0; C(int a) { x = a - k; } } } int count(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += N::C(i).x + M::C(i).x + N::M::C(i).x; } return t; } }
				class Q { class S { int x = 0; S(int a) { x = a; } } private: class P { int x = 9; P(int a) { x += a; } } public: static int inside(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += Q::P(i).x + Q::S(i).x; } return t; } } class R : Q { int pad = 0; }
				int load(int n) { run_file("path_again.jai"); return n; } int size(const N::C& c) { return c.x; }
				string made(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += Q::S(i).x + N::C(i).x * 2 + N::C(i, 1).x + N::M::C(i).x; N::D d = N::D(i); N::C c = N::C(i); N::C e = c; auto h = new N::C(i); s += d.y * 3 + d.z + size(N::C(i)) + e.x + h.x; } return `${s}`; }
				string refused(int i) { string r = ""; try { r += `${N::Hid(i).x}`; } catch (e) { r += `${e}|`; } return r; }
				string out = made(30) + ` ${N::count(20)} ${Q::inside(20)} ${N::Hid::make(4).x} `; for (int i = 0; i < 5; ++i) { out += refused(i); }
				for (int i = 0; i < 6; ++i) { out += ` ${Q::S(i == 3 ? load(i) : i).x} ${N::C(i == 4 ? load(i) : i).x}`; }
				out + made(10) + ` ${N::C("t").x}`;
			)", "made");
			check_true(listing.find("CALL_DIRECT") != std::string::npos && listing.find("GET_STATIC") == std::string::npos && listing.find("CALL_VAL") == std::string::npos, "each constructor is called directly: " + listing);
		});

		// a static's default names its class's statics, and its body hands one on: called with every argument, without the last, by its value, from
		// a derived class and a namespace's, before and after the class takes a name of the program's or gives one back
		test("a_static_whose_default_or_value_names_a_static", [this]() {
			for (const auto& [name, text] : std::initializer_list<std::pair<const char*, const char*>>{
				{ "gone", "class Base { static int n = 0; static int by(int a) { return a * 9; } static bool low(int a, int b) { return a > b; } }" },
				{ "more", "class Base { static int n = 0; static int G = 70; static int free(int a) { return a + 5000; } static int K = 6; static int by(int a) { ++n; return a * 4; } static bool low(int a, int b) { return a < b; } }" },
			}) { std::ofstream(jai::foundry::test_temp_directory() / (std::string("names_") + name + ".jai")) << text; }
			agree_everywhere(R"(
				[[warn_mode]];
				int G = 7; int K = 900; int free(int a) { return a + 50; } int by(int a) { return a * 1000; } int hid(int a) { return 0 - a; } int bring(string name) { run_file(`names_${name}.jai`); return 1; } int apply(function f, int a) { return f(a); }
				class Base { static int n = 0; static int K = 5; static int by(int a) { ++n; return a * 2; } static bool low(int a, int b) { return a < b; } }
				class C : Base { static int m = 2; private: static int hid(int a) { return a + 1; } public:
					static int field(int a, int b = K) { return a * 10 + b; } static int call(int a, int b = by(3) + hid(4)) { return a + b; } static int prog(int a, int b = G + free(1)) { return a + b; } static int two(int a, int b = m, int c = m + K) { return a * 100 + b * 10 + c; }
					static int late(int a, int x = bring("gone"), int b = K + by(1)) { return a + b * x; } static int back(int a, int x = bring("more"), int b = K + G) { return a + b * x; } static int own(int a, int b = throws(n)) { return a + b; } static int throws(int a) { ++n; if (a % 2 == 0) { throw `even ${a}`; } return a; }
					static int value(int a) { return apply(by, a) + apply(hid, a) + apply(free, a); } static string sorted(int a) { array<int> xs = [a, 3, a + 5, 1]; xs.sort(low); xs.map(by); return `${xs}`; } static function pick(int a) { return a % 2 == 0 ? by : hid; } static int held(int a) { function f = by; auto g = hid; return f(a) + g(a) + K; } }
				namespace N { int w = 3; int up(int a) { return a + w; } class D { static int k = 8; static int f(int a, int b = k + up(1)) { return a * b; } static int g(int a) { return apply(f, a) + ::apply(sq, a); } static int sq(int a) { return a * a; } } }
				string one(function f) { try { return `${f()}`; } catch (e) { return `<${e}>`; } }
				string go(int n) {
					string r = "";
					for (int i = 0; i < n; ++i) {
						r += one([&]() -> string { return `${C::field(i)} ${C::field(i, 1)} ${C::call(i)} ${C::call(i, 1)} ${C::prog(i)} ${C::prog(i, 1)} ${C::two(i)} ${C::two(i, 1)} ${C::two(i, 1, 1)}`; }) + one([&]() -> int { return C::own(i); }) + one([&]() -> int { return C::own(i, 1); });
						r += one([&]() -> string { return ` ${C::value(i)} ${C::sorted(i)} ${C::pick(i)(i)} ${C::held(i)}`; }) + one([&]() -> string { return ` ${N::D::f(i)} ${N::D::f(i, 2)} ${N::D::g(i)} ${apply(C::field, i)} ${apply(N::D::f, i)} ${Base::n};`; });
					}
					return r;
				}
				string run() { string r = go(9) + "\n"; r += one([&]() -> int { return C::late(1); }) + "\n" + go(3) + "\n" + one([&]() -> int { return C::back(1); }) + "\n" + go(3); return r; }
				run() + "\n" + one([&]() -> int { return C::late(2); }) + go(2);
			)");
		});

		// the same parsed text of a class declared again over a base that took a name of its bodies, or gave it back
		test("a_class_declared_again_reads_its_names_over_the_base_it_finds", [this]() {
			const auto written = [](const char* a_name, const char* a_text) { std::ofstream(jai::foundry::test_temp_directory() / a_name) << a_text; };
			written("again_d.jai", "class D : B { static int z(int a) { return g(a) + 1; } static int w(int a) { return a + K; } }");
			written("again_b1.jai", "class B { static int g(int a) { return a * 100; } }");
			written("again_b2.jai", "class B { static int K = 50; }");
			agree(R"(
				int K = 5; int g(int a) { return a * 10; } class B {} void bring(string p) { run_file(p + ".jai"); }
				import "again_d.jai";
				function go(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + D::z(i) * 3 + D::w(i); } return s; }
				string run() { string r = `${go(40)}`; for (string p : ["again_d", "again_b1", "again_d", "again_b2", "again_d", "again_b1", "again_d"]) { bring(p); r += ` ${go(40)}`; } return r; }
				run();
			)", "go");
		});

		// a base gains a static of each name the body reads as the program's while the static runs, its loop warm: a read, a call, a subscript, a write, an enum
		test("a_static_that_runs_reads_the_static_its_base_gains", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "route_late.jai") << "class B { static int K = 7; static int f(int a) { return a + 7; } static array<int> xs = [40, 50]; static Held E = Held(7); }";
			std::ofstream(jai::foundry::test_temp_directory() / "route_none.jai") << "class B {}";
			agree(R"(
				int K = 3; array<int> xs = [4, 5]; int f(int a) { return a + 3; } void bring(string p) { run_file(p + ".jai"); } int late() { bring("route_late"); return 1; }
				enum E { A = 3, C = 5 }
				class Held { int A = 0; Held(int a) { A = a; } }
				class B {}
				class D : B {
					static int reads(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 50) { bring("route_late"); } s = (s * 3 + K) % 100003; } return s; }
					static int calls(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 50) { bring("route_late"); } s = (s * 3 + f(i)) % 100003; } return s; }
					static int picks(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 50) { bring("route_late"); } s = (s * 3 + xs[i % 2]) % 100003; } return s; }
					static int writes(int n) { for (int i = 0; i < n; ++i) { if (i == 50) { bring("route_late"); } K = K + 1; } return K; }
					static int values(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 50) { bring("route_late"); } s = (s * 3 + cast<int>(E.A)) % 100003; } return s; }
					static int below(int n) { return n == 0 ? K : below(n - 1) * 2 + K; }
					static int named(int a) { return a * 100 + K; }
				}
				int go(int way) { return way == 0 ? D::reads(90) : way == 1 ? D::calls(90) : way == 2 ? D::picks(90) : way == 3 ? D::writes(90) : way == 4 ? D::values(90) : way == 5 ? D::below(5) : D::named(late()); }
				string run() { string r = ""; for (int w = 0; w < 7; ++w) { r += `${go(w)} ${go(w)} ${K};`; bring("route_none"); r += `${go(5)};`; } return r; }
				run();
			)", "reads");
		});

		// a base gains a static of one name the loop calls: that call finds it from then on, whatever else the pass calls, a name of the program's that stands,
		// a constructor or a host function (code that rests on what the name returned is its function's no more: chunk::outgrown)
		test("a_static_that_runs_keeps_its_scope_across_its_other_calls", [this]() {
			const std::array<std::array<const char*, 2>, 7> calls{ {
				{ "f(i)", "static int f(int a) { return a + 7000; }" }, { "leaf(i)", "static int leaf(int a) { return a + 9000; }" }, { "g(one(i))", "static int g(int a) { return a + 8000; }" },
				{ "r(t)", "static int r(int& a) { a += 70; return a; }" }, { "part(i)", "static int part(int a, int b = 5) { return a + b + 5000; }" },
				{ "Held(i).a", "static Held Held(int b) { auto h = ::Held(b); h.a += 700; return h; }" }, { "to_char(65 + i % 3)", "static char to_char(int a) { return 'z'; }" } } };
			std::ofstream(jai::foundry::test_temp_directory() / "keeps_none.jai") << "class B {}";
			for (const auto& hidden : calls) {
				std::ofstream(jai::foundry::test_temp_directory() / "keeps_late.jai") << "class B { " << hidden[1] << " }";
				for (const auto& beside : calls) {
					const std::string pass = "`" + std::string("${") + beside[0] + "} ${" + hidden[0] + "},`";
					agree(R"(
						class Held { int a = 0; Held(int b) { for (int k = 0; k < 2; ++k) { a += b; } } } int leaf(int a) { return a + 3; } int one(int a) { for (int k = 0; k < 1; ++k) { a += 1; } return a; }
						int f(int a) { int s = 0; for (int k = 0; k < 2; ++k) { s += a; } return s; } int g(int a) { int s = 0; for (int k = 0; k < 2; ++k) { s += a; } return s * 3; }
						int r(int& a) { for (int k = 0; k < 2; ++k) { a += 1; } return a; } int part(int a, int b = 5) { for (int k = 0; k < 1; ++k) { a += b; } return a; }
						int bring(string p) { run_file(p + ".jai"); return 1; }
						class B {}
						class D : B {
							static string loop(int n) { string s = ""; int t = 0; for (int i = 0; i < n; ++i) { if (i == n - 5) { bring("keeps_late"); } s += )" + pass + R"(; } return s; }
							static string tail(int i, string s) { int t = i; if (i == 0) { return s; } return tail(i == 5 ? i - bring("keeps_late") : i - 1, s + )" + pass + R"(); }
						}
						string run() { string r = D::loop(40) + D::loop(6); bring("keeps_none"); r += D::tail(9, "") + D::tail(6, ""); bring("keeps_none"); return r + D::loop(9); }
						run();
					)", "loop");
				}
			}
		});

		// a name read ahead of a call that writes it gives the value it had, whatever a reference made of its storage: each kind of variable in
		// each place a later operand can write it, before a reference to it was made, after one was passed and while one is held
		test("a_variable_a_reference_reached_is_read_before_a_later_operand", [this]() {
			struct place { const char* opens; const char* how; const char* name; const char* closes; const char* receiver; const char* outside; };
			for (const place& at : { place{ "int g = 1;", "", "g", "", "", "g" }, place{ "class C { static int n = 1;", "static ", "n", "}", "C::", "C::n" },
			                         place{ "class C { static int n = 1;", "static ", "C::n", "}", "C::", "C::n" }, place{ "class C { static int n = 1;", "", "n", "} C c;", "c.", "C::n" },
			                         place{ "class C { int f = 1;", "", "f", "} C c;", "c.", "c.f" }, place{ "class C { int f = 1;", "", "this.f", "} C c;", "c.", "c.f" },
			                         place{ "namespace ns { int n = 1;", "", "n", "}", "ns::", "ns::n" }, place{ "namespace ns { int n = 1;", "", "ns::n", "}", "ns::", "ns::n" } }) {
				const std::string how = at.how, receiver = at.receiver, outside = at.outside;
				std::string text = "void bump(int& a) { a += 0; } int pair(int a, int b) { return a * 1000 + b; }\n" + std::string(at.opens) + "\n" + how + "int up() { NAME += 10; return NAME; }\n";
				std::string all = "string all() { string r = \"\";\n";
				int count = 0;
				for (const auto& [type, body] : std::vector<std::pair<std::string, std::string>>{
						{ "int", "return NAME + up();" }, { "int", "return NAME * up() + NAME;" }, { "bool", "return NAME == up();" }, { "int", "int a = 1; a += NAME + up(); return a;" }, { "int", "int a = NAME; a += up(); return a;" },
						{ "int", "return NAME < up() ? 1 : 2;" }, { "int", "return NAME == 1 ? NAME + up() : 0;" }, { "int", "return pair(NAME, up());" }, { "array<int>", "return [NAME, up()];" },
						{ "map<string, int>", "return {\"a\": NAME, \"b\": up()};" }, { "string", "return `${NAME} ${up()}`;" }, { "int", "int a = NAME; up(); return a;" }, { "int", "auto a = NAME; up(); return a;" },
						{ "var", "var a = NAME; up(); return a;" }, { "int", "int a = 0; a = NAME; up(); return a;" }, { "int", "array<int> a = [0]; a[0] = NAME; up(); return a[0];" },
						{ "int", "int s = 0; for (int i = 0; i < 30; ++i) { NAME = 1; s = (s * 3 + NAME + up()) % 1009; } return s;" }, { "int", "return NAME;" } }) {
					const std::string row = "r" + std::to_string(count++) + "()";
					text += how + type + " " + row + " { " + body + " }\n";
					all += outside + " = 1; r += `${" + receiver + row + "} `;\n";
				}
				for (size_t name = text.find("NAME"); name != std::string::npos; name = text.find("NAME")) { text.replace(name, 4, at.name); }
				text += std::string(at.closes) + "\n" + all + outside + " = 1; r += `${" + receiver + "r" + std::to_string(count - 1) + "() + " + receiver + "up()}`; return r; }\n";
				agree(text + "string run() { string r = all(); bump(" + outside + "); r += all(); int& held = " + outside + "; return r + all() + all(); }\nrun();", "run");
			}
		});
		// a class's method under a name a string, an array or a map has too: a call where the receiver is declared or known to be of the class (of_), and in
		// registers where only the run knows (in_)
		test("a_method_a_container_names_too_is_a_method_call", [this]() {
			const std::string source = R"(
				class Bag { int k = 3; int NAME(PARAMS) { BODY } }
				class Box { Bag held; shared_ptr<Bag> handle = make_shared<Bag>(); Bag give() { return held; } shared_ptr<Bag> lend() { return handle; } }
				int of_ref(Bag& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int of_const(const Bag& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int of_field(Box& x, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + x.held.NAME(ARGS)) % 1009; } return s; }
				int of_handle_field(const Box& x, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + x.handle.NAME(ARGS)) % 1009; } return s; }
				int of_element(array<Bag>& bs, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + bs[i % 3].NAME(ARGS)) % 1009; } return s; }
				int of_range(array<Bag>& bs, int n) { int s = 0; for (int i = 0; i < n; ++i) { for (auto& b : bs) { s = (s * 3 + b.NAME(ARGS)) % 1009; } for (const Bag& b : bs) { s = (s * 3 + b.NAME(ARGS)) % 1009; } } return s; }
				int of_local(Bag& c, int n) { int s = 0; auto& b = c; Bag& d = b; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS) + d.NAME(ARGS)) % 1009; } return s; }
				int of_handle(shared_ptr<Bag> b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int of_handle_ref(shared_ptr<Bag>& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int in_var(var b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int in_var_ref(var& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + b.NAME(ARGS)) % 1009; } return s; }
				int in_result(Box& x, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + x.give().NAME(ARGS) + x.lend().NAME(ARGS)) % 1009; } return s; }
				var LOOSE = Bag(); int in_name(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + LOOSE.NAME(ARGS)) % 1009; } return s; }
				array<var> MANY = [Bag(), make_shared<Bag>()]; int in_element(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + MANY[i % 2].NAME(ARGS)) % 1009; } return s; }
				string run() {
					Bag b; Box x; array<Bag> bs = [Bag(), Bag(), Bag()]; shared_ptr<Bag> h = make_shared<Bag>(); var v = Bag(); var w = h; b.k = 5; bs[1].k = 8; string r = "";
					for (int n : [2, 60]) { r += `${of_ref(b, n)} ${of_const(b, n)} ${of_field(x, n)} ${of_handle_field(x, n)} ${of_element(bs, n)} ${of_range(bs, n)} ${of_local(b, n)} ${of_handle(h, n)} ${of_handle_ref(h, n)} `;
						r += `${in_var(b, n)} ${in_var(h, n)} ${in_var_ref(v, n)} ${in_var_ref(w, n)} ${in_result(x, n)} ${in_name(n)} ${in_element(n)};`; }
					return r;
				}
				run();
			)";
			for (const auto& [name, parameters, arguments] : std::vector<std::array<std::string, 3>>{ { "tally", "", "" }, { "count", "", "" }, { "size", "", "" }, { "length", "", "" }, { "first", "", "" }, { "get", "int a", "i" },
			                                                                                          { "find", "int a", "i" }, { "contains", "int a", "i" }, { "at", "int a", "i" }, { "substr", "int a, int b, int c", "i, s, 2" } }) {
				std::string text = source;
				for (const auto& [mark, written] : { std::pair<std::string, std::string>{ "NAME", name }, { "PARAMS", parameters }, { "ARGS", arguments }, { "BODY", arguments.empty() ? "return k + 1;" : arguments == "i" ? "return k + a * 2;" : "return k + a * b + c;" } }) {
					for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + written.size())) { text.replace(at, mark.size(), written); }
				}
				size_t closed = 0, open = 0;
				for (const auto& [function, listing] : agree_everywhere(text)) {
					if (function.find("of_") == 0) { ++closed; } else if (function.find("in_") == 0) { ++open; } else { continue; }
					check_true(listing.find("EXTENDED stack CALL") == std::string::npos && listing.find("CALL_METHOD") != std::string::npos, "." + name + "() stays in registers: " + listing);
					check_eq(function[0] == 'i' && name != "tally", listing.find("CALL_BUILTIN") != std::string::npos, "." + name + "() is a container's only where one may stand: " + listing);
				}
				check_true(closed == 9 && open == 5, "every spelling is listed");
			}
		});

		// the kinds a var may hold in turn at one call: objects with the method, without it, with it private or under a callable field, containers, scalars, null
		test("an_open_receiver_answers_as_what_it_holds", [this]() {
			agree(R"(
				string trace = "";
				int note(int a) { trace += `n${a} `; return a; }
				class Bag { int k = 3; int calls = 0;
					int size() { ++calls; return k; } void get(int& out) { out += k; } int find(int a, int b = 5) { return a * b + k; } int contains(int a) { return a; } int contains(string a) { return a.size() + 100; }
					int push(int a) { k += a; return k; } string count() { return `c${k}`; } float length() { return k * 0.5; } bool empty() { return k > 4; } Bag filter(int a) { Bag b; b.k = k + a; return b; } void first(array<int>& xs) { xs.push(k); } }
				class Other { int size() { return 77; } string find(int a) { return `o${a}`; } int push(int a) { return 0 - a; } int count() { return 5; } int length() { return 6; } var empty() { return "e"; } }
				class Bare { int z = 1; }
				class Hidden { private: int size() { return 9; } public: int own() { return size(); } }
				class Field { function count = [](int a) -> int { return a * 11; }; function size = []() -> int { return 12; }; }
				class Late { var held = 0; ~Late() { trace += "~L "; } int size() { trace += "s "; return 4; } int push(int a) { trace += `p${a} `; return a; } }
				Late made() { return Late(); } shared_ptr<Late> made_handle() { return make_shared<Late>(); } var made_var() { return Late(); }
				string tried(var b, int way) {
					try {
						switch (way) {
							case 0: return `${b.size()}`; case 1: return `${b.find(note(1), note(2))}`; case 2: return `${b.push(note(3))}`; case 3: { int x = 10; b.get(x); x = x + 1; return `${x}`; }
							case 4: return `${b.contains(1)} ${b.contains("abc")}`; case 5: return `${b.count()} ${b.length()} ${b.empty()}`; case 6: return `${b.count(note(4))}`; case 7: return `${b.find(note(5))}`;
							case 8: return `${b.filter(note(6)).filter(2).size()}`; case 9: { array<int> xs = [1]; b.first(xs); return `${xs}`; } default: return `${b.size(1)}`;
						}
					} catch (e) { return `<${e}>`; }
					return "";
				}
				int typed(Bag& b, int n) { int s = 0; int x = 0; for (int i = 0; i < n; ++i) { b.get(x); s = (s * 3 + x + b.find(i) + b.find(i, 2) + b.push(note(1)) + b.size()) % 1009; if (b.empty()) { b.k = 1; } s += b.filter(i).size() + b.contains("ab"); } return s * 1000 + x % 1000; }
				int loose(var b, int n) { int s = 0; int x = 0; for (int i = 0; i < n; ++i) { b.get(x); s = (s * 3 + x + b.find(i) + b.find(i, 2) + b.push(note(1)) + b.size()) % 1009; if (b.empty()) { b.k = 1; } s += b.filter(i).size() + b.contains("ab"); } return s * 1000 + x % 1000; }
				string kinds(int n) { string r = ""; array<var> all = [Bag(), Other(), [1, 2], "text", Other(), Bag(), {1: 2}, make_shared<Other>()]; for (int i = 0; i < n; ++i) { var one = all[i % 8]; r += `${one.size()} `; if (i % 8 < 2 || i % 8 == 4) { r += `${one.count()} ${one.length()} ${one.empty()} ${one.find(i)};`; } } return r; }
				string temporaries(int n) { trace = ""; int s = 0; for (int i = 0; i < n; ++i) { s += made().size() + made_handle().size() + made_var().size() + made_var().push(i); made_var().push(7); } return `${s} ${trace}`; }
				string run() {
					string r = "";
					array<var> all = [Bag(), Other(), Bare(), Hidden(), Field(), make_shared<Bag>(), [4, 5], "word", {"a": 1}, null, 7, 2.5, true];
					shared_ptr<Bag> none = null;
					for (int pass = 0; pass < 3; ++pass) { for (var one : all) { for (int way = 0; way < 11; ++way) { trace = ""; r += `${tried(one, way)} ${trace}|`; } } r += tried(none, pass) + "\n"; }
					Bag b; var v = Bag(); r += `${typed(b, 40)} ${loose(v, 40)} ${b.k} ${v.k}\n${kinds(40)}\n${temporaries(3)}`;
					return r;
				}
				run();
			)", "loose");
			const std::string listing = agree(R"(
				class Bag {
					int k = 3; string log = "";
					void push(int a) { k = (k * 7 + a) % 1009; } void append(int a) { k = (k * 5 + a) % 1009; } void replace(int a, int b, int c) { k = (k * 3 + a * 2 + b + c) % 1009; }
					void clear() { k = 0; } void insert(int a, int b) { k = k + a * b; } void reverse() { k = 1009 - k; } void reserve(int a) { k = k + a; } int remove(int a) { k = k + a; return k; }
					void sort(int a, int b, int c, int d) { k = (k + a * b * c * d) % 1009; } void resize(int a) { log += `${a};`; } void trim() { k = k + 1; } void erase(int a) { k = k - a; }
				}
				void by_ref(Bag& b, int i) { b.push(i); b.append(i); b.replace(i, 1, 2); b.insert(i, 2); b.reverse(); b.reserve(i); b.remove(i); b.sort(i, 1, 2, 3); b.resize(i); b.trim(); b.erase(i); if (i % 9 == 8) { b.clear(); } }
				void by_var(var b, int i) { b.push(i); b.append(i); b.replace(i, 1, 2); b.insert(i, 2); b.reverse(); b.reserve(i); b.remove(i); b.sort(i, 1, 2, 3); b.resize(i); b.trim(); b.erase(i); if (i % 9 == 8) { b.clear(); } }
				void by_var_ref(var& b, int i) { b.push(i); b.append(i); b.replace(i, 1, 2); b.insert(i, 2); b.reverse(); b.reserve(i); b.remove(i); b.sort(i, 1, 2, 3); b.resize(i); b.trim(); b.erase(i); if (i % 9 == 8) { b.clear(); } }
				// strings and arrays through the same words
				string text(var t, int n) { for (int i = 0; i < n; ++i) { t.append("ab"); t.replace("ba", "c"); t.insert(1, "xy"); t.trim(); t.reverse(); if (t.size() > 40) { t.erase(3, 20); } if (i % 17 == 16) { t = "q"; t.append("rs"); } } return t; }
				string list(var t, int n) { for (int i = 0; i < n; ++i) { t.push(i); t.append([i, 1]); t.insert(0, i * 2); t.reverse(); t.remove(1); if (t.size() > 40) { t.resize(7); } if (i % 17 == 16) { t.clear(); t.push(9); } } return `${t}`; }
				string mixed(var a, var b, var c, int n) {   // one site, an object, an array and a string in turn
					string r = "";
					for (int i = 0; i < n; ++i) { var& x = i % 3 == 0 ? a : i % 3 == 1 ? b : c; var y = x; y.reverse(); y.append(i % 3 == 0 ? 4 : i % 3 == 1 ? [i] : "z"); r += `${y.size()} `; if (r.size() > 400) { r = r.substr(200); } }
					return r;
				}
				class Ring { int n = 4; int size() { return n; } void reverse() { n = 0 - n; } void append(var a) { n += 3; } }
				string run() {
					Bag b; var v = Bag(); var h = make_shared<Bag>(); Bag c; string r = "";
					for (int i = 0; i < 60; ++i) { by_ref(b, i); by_var(h, i); by_var(v, i); by_var_ref(v, i); by_var_ref(h, i); if (i % 6 == 0) { r += `${b.k} ${h.k} ${v.k};`; } }
					r += `${b.log.size()} ${h.log.size()} ${v.log.size()} ${text("start", 60)} ${list([1, 2, 3], 60)}`;
					try { r += mixed(Ring(), [1, 2], "abc", 60); } catch (e) { r += `${e}`; }
					return r;
				}
				run();
			)", "by_var");
			check_true(listing.find("EXTENDED stack CALL_BUILTIN") == std::string::npos, "no call leaves the registers: " + listing);
		});

		// a string's method that writes the variable it is called on: a parameter, a var that holds one in turn, a reference, a captured one, one whose text another shares
		test("a_string_method_writes_its_variable", [this]() {
			const std::string listing = agree(R"(
				class Tag { string t = "ab"; void put(string s) { t = s; t.replace("a", "b"); } }
				string typed(string t, int n) { string kept = t; for (int i = 0; i < n; ++i) { t.replace("a", "ba"); t.trim(); if (t.size() > 50) { kept = t; t = " a "; } } return `${t}/${kept}`; }
				string loose(var t, int n) { var kept = t; for (int i = 0; i < n; ++i) { t.replace("a", "ba"); t.trim(); if (t.size() > 50) { kept = t; t = " a "; } } return `${t}/${kept}`; }
				string lent(string& t, int n) { string own = t; for (int i = 0; i < n; ++i) { own.replace("a", "ca"); t.replace("a", "da"); t.trim(); } return `${own}/${t}`; }
				string held(string t, int n) { auto f = [&]() -> int { t.replace("b", "xx"); return t.size(); }; int s = 0; for (int i = 0; i < n; ++i) { t.replace("a", "b"); s += f(); t += "a"; } return `${t} ${s}`; }
				string turns(var t, int n) { string r = ""; for (int i = 0; i < n; ++i) { try { t.replace("a", "aa"); t.trim(); r += `${t.size()} `; } catch (e) { r += `[${e}] `; } t = i % 4 == 0 ? " ab " : i % 4 == 1 ? i : i % 4 == 2 ? null : [i]; } return r; }
				string run() { string a = " xaya "; string b = a; Tag g; g.put(a); return `${typed(a, 40)}|${loose(a, 40)}|${lent(b, 6)}|${held(a, 9)}|${turns("a", 12)}|${a}|${b}|${g.t}`; }
				run();
			)", "typed");
			check_true(listing.find("CALL_BUILTIN") != std::string::npos && listing.find("EXTENDED stack") == std::string::npos, "in registers: " + listing);
		});

		// a size() that writes the containers its loop reads, or grows its own
		test("a_size_of_its_own_runs_at_every_pass", [this]() {
			agree(R"(
				array<int> H = [1, 2, 3, 4, 5, 6, 7, 8]; map<int, int> M = {1: 5};
				class Ring { int n = 6; int calls = 0; int size() { ++calls; H = [n, n * 2, n * 3, n * 4, n * 5, n * 6, n * 7]; return n; } bool empty() { ++calls; return calls % 9 == 0; } int length() { for (int i = 0; i < 30; ++i) { H.push(i); } return 5; } }
				class Holder { array<int> xs = [3, 1, 4, 1, 5, 9]; Ring ring; int at(int i) { return xs[i % xs.size()]; } int size() { xs.push(xs.size()); return xs.size() > 20 ? 4 : 8; }
					int own() { int s = 0; for (int i = 0; i < size(); ++i) { s = s * 3 + xs[i] + at(i); } return s; } int inner() { int s = 0; for (int i = 0; i < ring.size(); ++i) { s = s * 3 + H[i] + xs[i]; } return s; } }
				int walk(Ring& r) { int s = 0; for (int i = 0; i < r.size(); ++i) { s = s * 3 + H[i]; } return s; }
				int walk_const(Holder& h) { int s = 0; for (int i = 0; i < h.ring.size(); ++i) { s = s * 3 + H[i] + h.xs[i]; } return s; }
				int walk_var(var r) { int s = 0; for (int i = 0; i < r.size(); ++i) { s = s * 3 + H[i % H.size()]; } return s; }
				int grows(var r) { int s = 0; for (int i = 0; i < r.length(); ++i) { s = s * 3 + H[i] + H[H.size() - 1]; } return s; }
				int waits(Ring& r, var v) { int s = 0; while (!r.empty()) { s = s + H[s % 5]; if (s > 400) { break; } } while (!v.empty()) { ++s; if (s > 900) { break; } } return s; }
				int held(var& r) { int s = 0; for (int i = 0; i < 5; ++i) { for (int j = 0; j < r.size(); ++j) { s = (s * 3 + H[j]) % 10007; } H = [i, 2, 3, 4, 5, 6, 7, 8, 9]; } return s; }
				string run() {
					string r = ""; Ring a; Holder h; var v = Ring(); var w = Holder(); var xs = [1, 2, 3];
					for (int i = 0; i < 12; ++i) { r += `${walk(a)} ${walk_const(h)} ${walk_var(v)} ${walk_var(xs)} ${walk_var("four")} ${walk_var(M)} ${grows(v)} ${grows(xs)} ${waits(a, v)} ${held(v)} ${held(xs)} ${h.own()} ${h.inner()} ${walk_var(w)};`; a.n = 3 + i % 4; H = [9, 8, 7, 6, 5, 4, 3, 2, 1]; }
					return r;
				}
				run();
			)", "held");
		});

		test("a_reload_gives_such_a_method_or_takes_it_away", [this]() {
			const char* const changes[] = {
				"class Bag { int k = 3; int size() { return k + 10; } int find(int a) { return a + 100; } int count() { return 1; } }",
				"class Bag { int k = 3; int find(int a) { return a + 200; } int size() { return k + 20; } }",
				"class Bag { int k = 3; int size() { return k + 30; } }",
				"class Bag { int k = 3; function size = []() -> int { return 40; }; int find(int a) { return a + 300; } float count() { return 2.5; } }",
				"class Bag { int k = 3; int size() { return k; } int find(int a) { return a; } }",
			};
			for (size_t i = 0; i < std::size(changes); ++i) { std::ofstream(jai::foundry::test_temp_directory() / ("named_" + std::to_string(i + 1) + ".jai")) << changes[i]; }
			agree(R"(
				class Bag { int k = 3; int size() { return k; } int find(int a) { return a; } }
				class Sub : Bag { int find(int a) override { return 0 - a; } }
				int bring(int n) { run_file("named_" + to_string(n) + ".jai"); return n; }
				int by_ref(Bag& b, int n) { int s = 0; for (int i = 0; i < b.size() + n; ++i) { s = (s * 3 + b.find(i)) % 1009; } return s; }
				int by_var(var b, int n) { int s = 0; for (int i = 0; i < b.size() + n; ++i) { s = (s * 3 + b.find(i)) % 1009; } return s; }
				string counted(var b, int n) { var s = 0; for (int i = 0; i < n; ++i) { s = s + b.count(); } return `${s}`; }
				int during(var b, int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i % 20 == 19) { bring(i / 20 % 3 == 0 ? 1 : i / 20 % 3 == 1 ? 2 : 5); } s = (s * 3 + b.find(i) + b.size()) % 1009; } return s; }
				string tried(function f) { try { return `${f()}`; } catch (e) { return `<${e}>`; } }
				string go(Bag& b, Sub& c, shared_ptr<Bag> h) {
					return tried([&]() -> int { return by_ref(b, 40); }) + " " + tried([&]() -> int { return by_ref(c, 40); }) + " " + tried([&]() -> int { return by_ref(h, 40); }) + " " + tried([&]() -> int { return by_var(b, 40); }) + " " +
					       tried([&]() -> int { return by_var(c, 40); }) + " " + tried([&]() -> int { return by_var(h, 40); }) + " " + tried([&]() -> string { return counted(b, 5); }) + " " + tried([&]() -> string { return counted(c, 5); });
				}
				string run() {
					Bag b; Sub c; shared_ptr<Bag> h = make_shared<Bag>(); string r = go(b, c, h);
					for (int n = 1; n < 6; ++n) { try { bring(n); } catch (e) { r += `\nrefused ${n}: ${e}`; } r += `\n${n}: ` + go(b, c, h) + " " + go(b, c, h); }
					return r + `\n${during(b, 100)} ${during(c, 100)} ${during(h, 100)}`;
				}
				run();
			)", "by_ref");
		});

		// a variable a T& names may come to hold another kind, a container of the method's name too: the reference raises
		test("a_reference_whose_variable_holds_another_kind_raises", [this]() {
			agree(R"(
				class Bag { int k = 3; int count() { return k + 1; } int size() { return k * 100; } int tally() { return k; } }
				int f(Bag& b, function g) { int s = b.count() + b.size(); g(); s = s * 1000 + b.size(); return s; }
				int f2(Bag& b, function g) { int s = b.count(); g(); s = s * 1000 + b.count(); return s; }
				int f3(Bag& b, function g) { int s = b.tally(); g(); s = s * 1000 + b.tally(); return s; }
				var v = Bag();
				string t(int w, var to) { v = Bag(); try { return w == 0 ? `${f(v, [&]() { v = to; })}` : w == 1 ? `${f2(v, [&]() { v = to; })}` : `${f3(v, [&]() { v = to; })}`; } catch (e) { return `${e}`; } }
				string run() { string r = ""; for (int w = 0; w < 3; ++w) { r += t(w, [1, 2, 3]) + t(w, "abcd") + t(w, 5) + t(w, Bag()); } return r; }
				run();
			)", "f");
		});

		// a static method that names its class's fields bare is the function a program function over the program's variables is
		test("a_static_over_its_own_fields_is_an_ordinary_callee", [this]() {
			listings bodies = agree_everywhere(R"(
				int bias = 3; int shift(int a) { return a + bias; }
				class C { static int bias = 4; static float rate = 0.5; static array<int> xs = [1, 2, 3]; static int n = 0; static int shift(int a) { return a + bias; } static float scale(int a) { return a * rate; } static int at(int a) { return xs[a % 3]; } static int many() { return xs.size(); } static void tick(int a) { n += a; } static bool less(int a, int b) { ++n; return a < b; } }
				class D : C { static int base(int a) { return a + bias; } }
				int plain(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + shift(i)) & 65535; } return s; }
				int reads(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + C::shift(i)) & 65535; } return s; }
				int inherits(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + D::base(i)) & 65535; } return s; }
				float floats(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s = s + C::scale(i); } return s; }
				int element(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + C::at(i)) & 65535; } return s; }
				int size(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + C::many()) & 65535; } return s; }
				int writes(int n) { for (int i = 0; i < n; ++i) { C::tick(i); } return C::n; }
				`${plain(50)} ${reads(50)} ${inherits(50)} ${floats(50)} ${element(50)} ${size(50)} ${writes(50)}`;
			)");
			for (const char* caller : { "plain", "reads", "inherits", "floats" }) {
				const std::string& listing = bodies[caller];
				check_true(listing.substr(0, listing.find("kind exits:")).find("CALL_DIRECT") == std::string::npos, std::string(caller) + " runs its callee in place: " + listing);
			}
			agree(R"(
				int g = 5; enum Hue { red, green, blue }
				class Rng { static int state = 12345; static int next() { state = (state * 1103 + 12345) % 1000003; return state; } static void seed(int s) { state = s; } }
				class N { private: static int hits = 0; static const int LIMIT = 40; public: static float load = 0.5; static string log = ""; static bool on = false; static char mark = 'a'; static Hue hue = Hue::red;
					static array<int> xs = [1, 2, 3]; static var any = 1;
					static int next() { return ++hits; } static int past() { return hits++; } static int back() { hits -= 2; return hits; } static void weigh(int a) { load = a; load += 1.5; load *= 2; }
					static void note(int a) { log += `${a},`; } static void flip() { on = !on; mark = on ? 'b' : 'c'; hue = on ? Hue::blue : Hue::green; } static int limit() { return hits < LIMIT ? hits : LIMIT; }
					static void grow(int a) { xs.push(a); xs[0] = xs[1] + a; xs[1] += 2; } static int sum() { int s = 0; for (int i = 0; i < xs.size(); ++i) { s += xs[i]; } return s + g; }
					static void change(int a) { any = a % 2 == 0 ? a : `t${a}`; } static void swap_in(array<int> a) { xs = a; } static string show() { return `${hits} ${load} ${log} ${on} ${mark} ${cast<int>(hue)} ${xs} ${any}`; } }
				class S : N { static int more() { load += 0.25; return N::next() + limit(); } static int own = 3; static int both(int a) { own += a; return own + sum(); } }
				class H : N { static float load = 100.0; static float mine() { load += 1; return load; } static float theirs() { return N::load; } }
				int loop(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + Rng::next() + N::next() + N::past()) % 100003; } return s; }
				string run() {
					string r = "";
					for (int i = 0; i < 25; ++i) { N::weigh(i); N::note(i); N::flip(); N::grow(i); N::change(i); r += `${N::back()} ${N::sum()} ${N::limit()} ${S::more()} ${S::both(i)} ${H::mine()} ${H::theirs()} ${N::show()};`; if (i == 12) { N::swap_in([i, i + 1]); Rng::seed(9); g = 50; } }
					return r + `${loop(60)} ${loop(7)}`;
				}
				run();
			)", "loop");
			agree(R"(
				int n = 100; class C { static int n = 1; static int f(int a) { ::n += a; n += 1; ++::n; ::n = ::n + n; return ::n * 1000 + n; } }
				int go(int k) { int s = 0; for (int i = 0; i < k; ++i) { s = C::f(i) % 1000003; } return s; }
				`${go(10)} ${n} ${C::n}`;
			)", "go");
			agree(R"(
				void bump(int& a) { a += 5; } void twice(string& s) { s += s; } class Pt { int x = 1; Pt(int a) { x = a; } int get() { return x; } } class Held { int v = 0; Held(int a) { v = a; } ~Held() { ends += `${v},`; } } string ends = "";
				class C { static int n = 1; static string s = "a"; static Pt p = Pt(3); static shared_ptr<Pt> h = make_shared<Pt>(4); static Held w = Held(1);
					static int by_ref() { bump(n); int& r = n; r += 2; return n; } static int text() { if (s.size() < 60) { twice(s); } return s.size(); } static int part() { p.x += 2; p = Pt(p.x + 1); h->x += 3; return p.get() + h->x; }
					static void put(int a) { w = Held(a); } static int shadow(int n) { n += 1; return n; } static int inner() { int t = 0; { int n = 7; t = n; } return t + n; } static int fib(int k) { ++n; return k < 2 ? k : fib(k - 1) + fib(k - 2); }
					static int caught() { try { n += 1; throw "x"; } catch (e) { n += 10; } return n; } static int lam(int a) { auto f = [&]() -> int { return n + a; }; return f(); } static int more(int a = 4) { n += a; return n; }
					int inst(int a) { n += a; return n + by_ref(); } static coroutine int up(int k) { for (int i = 0; i < k; ++i) { ++n; yield n; } } }
				string run() { string r = ""; C c; for (int i = 0; i < 20; ++i) { C::put(i); r += `${C::by_ref()} ${C::text()} ${C::part()} ${C::shadow(i)} ${C::inner()} ${C::fib(5)} ${C::caught()} ${C::lam(i)} ${C::more()} ${c.inst(i)} ${C::n} ${C::w.v};`; for (int v : C::up(3)) { r += `${v} `; } int& out = C::n; out += 1; C::n %= 1000; } return r + ends; }
				run();
			)", "run");
		});

		test("a_raise_in_a_static_over_its_own_fields", [this]() {
			agree(R"(
				class P { private: static int secret = 1; static int open() { return ++secret; } }
				class C { static const int K = 3; static int n = 0; static array<int> xs = [1, 2]; static var v = 1; static int deep(int a) { n += a; return a == 0 ? n / (a * n) : deep(a - 1) + n; }
					static int at(int i) { n += 1; return xs[i]; } static int over() { n = 9223372036854775807; n += 1; return n; } static int kind(int a) { v = a == 0 ? "s" : a; n = v; return n; } static int cut(int a) { n = a / (a - 3); return n; } }
				int go(int way, int a) { return way == 0 ? C::deep(a) : way == 1 ? C::at(a) : way == 2 ? C::over() : way == 3 ? C::kind(a) : C::cut(a); }
				string run() { string r = ""; for (int w = 0; w < 5; ++w) { for (int a = 4; a >= 0; --a) { try { r += `${go(w, a)} `; } catch (e) { r += `[${e}] `; } r += `${C::n};`; C::n = 0; } } return r; }
				run();
			)", "go");
		});

		// its class's statics come, go and change their types and constness, before a call of it and while it runs
		test("a_reload_changes_the_statics_a_static_names", [this]() {
			for (const auto& [name, text] : std::initializer_list<std::pair<const char*, const char*>>{
				{ "f1", "class B { static int n = 100; static float rate = 9.5; static string tag = \"t\"; }" },
				{ "f2", "class B { static float n = 0.5; static int rate = 2; }" },
				{ "f3", "class B { static const int n = 7; static int rate = 1; }" },
				{ "f4", "class B { static int rate = 3; }" },
				{ "f5", "class B { static int n = 1; static Held rate = Held(4); }" },
				{ "k1", "class B { static int z = 1; static int K = 50; }" },
			}) { std::ofstream(jai::foundry::test_temp_directory() / (std::string("statics_") + name + ".jai")) << text; }
			agree(R"(
				int n = 40; int rate = 6; string ends = ""; class Held { int v = 0; Held(int a) { v = a; } ~Held() { ends += `${v}/${n},`; } } void bring(int k) { run_file(`statics_f${k}.jai`); }
				class B { static int n = 1; static int rate = 2; }
				class D : B {
					static int step(int count, int k) { int s = 0; for (int i = 0; i < count; ++i) { if (i == 20) { bring(k); } n += 1; s = (s * 3 + cast<int>(n)) % 100003; } return s; }
					static int read(int count, int k) { int s = 0; for (int i = 0; i < count; ++i) { if (i == 20) { bring(k); } s = (s * 3 + n) % 100003; } return s; }
					static string both() { return `${n} ${rate}`; }
					static int below(int k, int at) { if (at == 0) { bring(k); } return at < 0 ? n : below(k, at - 1) + n; }
				}
				string go(int k) { string r = ""; for (int w = 0; w < 4; ++w) { try { r += w == 0 ? `${D::step(40, k)}` : w == 1 ? `${D::read(40, k)}` : w == 2 ? D::both() : `${D::below(k, 3)}`; } catch (e) { r += `[${e}]`; } r += ` ${n};`; } return r; }
				string run() { string r = go(1); for (int k : [1, 2, 1, 3, 4, 5, 4, 1]) { try { r += "|" + go(k); } catch (e) { r += `|${e}`; } } return r + ends; }
				run();
			)", "go");
			agree(R"(
				const int K = 3; void bring(int k) { run_file(`statics_k${k}.jai`); }
				class B { static int z = 1; }
				class D : B { static int f(int a) { return a * K; } static int g(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += K; if (i == 5) { bring(1); } } return s; } }
				int go(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += D::f(i); } return s; }
				string run() { string r = `${go(30)}`; r += ` ${D::g(20)}`; r += ` ${go(30)}`; r += ` ${D::g(3)}`; return r + ` ${K}`; }
				run();
			)", "go");
		});

		// a static a builtin or a script calls through its value: sort, map, filter and for_each, with a raise, a wrong count of parameters, a default,
		// and a class declared again while the builtin runs
		test("a_static_handed_to_a_builtin", [this]() {
			for (const auto& [name, text] : std::initializer_list<std::pair<const char*, const char*>>{
				{ "h1", "class Base { static int seen = 100; static bool less(int a, int b) { return a > b; } static int twice(int a) { return a * 5; } }" },
				{ "h2", "class Base { static int seen = 0; static bool less(int a, int b) { ++seen; return a < b; } static int twice(int a) { seen += 2; return a * 2; } }" },
				{ "h3", "class Base { static int bias = 7; static int seen = 0; static bool less(int a, int b) { ++seen; return a < b; } static int twice(int a) { seen += 2; return a * 2; } }" },
			}) { std::ofstream(jai::foundry::test_temp_directory() / (std::string("statics_") + name + ".jai")) << text; }
			agree(R"(
				int calls = 0; int bias = 1; string where = ""; void bring(int k) { run_file(`statics_h${k}.jai`); }
				class Base { static int seen = 0; static bool less(int a, int b) { ++seen; return a < b; } static int twice(int a) { seen += 2; return a * 2; } }
				class Hand : Base { static int seen = 50; static float share = 0.5; private: static int quiet(int a) { ++calls; return a + seen; } public:
					static bool more(int a, int b) { ++seen; ++calls; return a > b; } static int mapped(int a) { share += 0.5; return a + bias; } static float shared(int a) { return a * share; } static bool odd(int a) { seen += a; return a % 2 == 1; }
					static bool stops(int a, int b) { ++calls; if (calls % 11 == 0) { throw `stop ${calls}`; } return a < b; } static int one(int a) { return a; } static int pair(int a, int b) { return a * 10 + b; } static int filled(int a, int b = 3) { return a * b + seen; }
					static int brings(int a) { ++calls; if (calls % 7 == 3) { bring(calls % 3 + 1); } return a + bias; } static int hides(int a) { return a + quiet(a); } static void each(int a) { where += `${a}`; seen += a; } static array<int> through(array<int> xs) { xs.map(quiet); return xs; } }
				string text(array<int> xs) { string r = ""; for (int x : xs) { r += `${x},`; } return r; }
				string tried(function f) { try { return `${f()}`; } catch (e) { return `<${e}>`; } }
				int apply(function f, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + f(i)) % 10007; } return s; }
				string go(int n) {
					array<int> base = []; for (int i = 0; i < n; ++i) { base.push((i * 7919) % 101); }
					string r = tried([&]() -> string { array<int> xs = base; xs.sort(Base::less); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.sort(Hand::more); return text(xs); });
					r += tried([&]() -> string { array<int> xs = base; xs.sort(Hand::less); xs.map(Base::twice); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.map(Hand::mapped); return text(xs); });
					r += tried([&]() -> string { array<int> xs = base; xs.sort(Hand::stops); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.filter(Hand::odd); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.for_each(Hand::each); return where; });
					r += tried([&]() -> string { array<int> xs = base; xs.sort(Hand::one); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.map(Hand::pair); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.map(Hand::filled); return text(xs); });
					r += tried([&]() -> string { array<int> xs = base; xs.map(Hand::brings); return text(xs); }) + tried([&]() -> string { array<int> xs = base; xs.map(Hand::hides); return text(xs); }) + tried([&]() -> string { return text(Hand::through(base)); });
					where = ""; return r + `${apply(Hand::one, n)} ${apply(Hand::hides, n)} ${apply(Hand::filled, n)} ${Base::seen} ${Hand::seen} ${Hand::share} ${calls};`;
				}
				string run() { string r = ""; for (int n : [3, 12, 40, 5]) { r += go(n) + "\n"; } return r; }
				run();
			)", "apply");
		});

		// a reference, a return or a cast that names a static or a field bare reaches it, whatever variable of the program shares its name
		test("a_bare_member_a_reference_names_is_the_members_own", [this]() {
			agree_everywhere(R"JAI(
				int g = 100; int K = 9; string t = "prog"; class Base { static int g = 1; static string t = "base"; int k = 0; Base(int a) { k = a; } } class Sub : Base { Sub(int a) : Base(a) {} }
				Base o = Base(100); shared_ptr<Base> h = make_shared<Base>(100); void bump(int& a) { a += 5; }
				class C : Base {
					private: static int hid = 3; public: static shared_ptr<Base> h = make_shared<Sub>(4); static Sub o = Sub(6); C() : Base(1) {}
					static int decl() { int& r = g; r += 2; int& q = hid; q += 1; auto& u = t; u += "!"; return g * 100 + hid; }
					static int& whole() { return g; }
					static int& pick(bool a) { return a ? g : hid; }
					static int arm(bool a) { int& r = a ? g : hid; r += 10; return g * 100 + hid; }
					static int casts() { Base& x = dynamic_cast<Base&>(o); x.k += 1; Base& y = o; y.k += 1; auto& p = h; p->k += 1; return o.k * 100 + h->k; }
					static int passed() { bump(g); bump(hid); return g * 100 + hid; }
					static int lambda() { auto f = [&]() -> int { int& r = g; r += 1; return r; }; return f() + f(); }
					static int program() { int& r = K; r += 1; int& s = ::g; s += 1; return K * 1000 + ::g; }
				}
				class F { int g = 1; int K = 2; Sub o = Sub(6); int& whole() { return g; } int& pick(bool a) { return a ? g : K; } int decl() { int& r = g; r += 1; Base& x = dynamic_cast<Base&>(o); x.k += 1; return g * 100 + o.k; } }
				string go() {
					F f; int& a = C::whole(); a += 3; int& b = C::pick(true); b += 1; int& c = C::pick(false); c += 1; int& d = f.whole(); d += 10; int& e = f.pick(false); e += 10;
					return `${C::decl()} ${C::g} ${C::arm(true)} ${C::arm(false)} ${C::casts()} ${C::passed()} ${C::lambda()} ${C::program()} ${C::t} ${f.decl()} ${f.g} ${f.K} ${g} ${K} ${t} ${o.k} ${h->k};`;
				}
				go() + go();
			)JAI", false, "705 7 1705 1715 805 2220 47 10101 base! 1207 12 12 101 10 prog 100 100;3022 30 4022 4032 1006 4537 93 11102 base!! 1207 12 12 102 11 prog 100 100;");
		});

		test("a_const_static_refuses_a_write_whatever_shares_its_name", [this]() {
			const std::string source = R"JAI(
				class P { int v = 1; array<int> xs = [1, 2]; P(int a) { v = a; } void set(int a) { v = a; } }
				class C { static const var arr = [1, 2, 3]; static const var obj = P(3); static const var m = {"a": 1}; static const shared_ptr<P> h = make_shared<P>(2);
					static void w1() { arr[0] = 5; } static void w2() { arr.push(5); } static void w3() { obj.v = 5; } static void w4() { obj.set(5); } static void w5() { m["a"] = 5; } static void w6() { obj.xs.push(3); }
					static void w7() { h->v += 1; h->set(h->v + 1); } static void w8() { obj.xs[0] += 3; } static void w9() { ++obj.v; } static string show() { return `${arr} ${obj.v} ${obj.xs} ${m} ${h->v}`; } }
				void go(int k) { switch (k) { case 1: C::w1(); break; case 2: C::w2(); break; case 3: C::w3(); break; case 4: C::w4(); break; case 5: C::w5(); break; case 6: C::w6(); break; case 7: C::w7(); break; case 8: C::w8(); break; default: C::w9(); } }
				string run() { string r = ""; for (int k = 1; k < 19; ++k) { try { go((k - 1) % 9 + 1); r += "ok;"; } catch (e) { r += `${e};`; } } return r + C::show(); }
				run();
			)JAI";
			const std::string refused = "Cannot assign to 'arr[0]': it is read-only ('arr' is const);Cannot call 'push' on 'arr': 'arr' is const and 'push' changes it;Cannot assign to 'obj.v': it is read-only ('obj' is const);"
			                            "Cannot call 'set' on 'obj': 'obj' is const and 'set' writes its receiver (line 2);Cannot assign to 'm[...]': it is read-only ('m' is const);Cannot call 'push' on 'obj.xs': 'obj' is const and 'push' changes it;"
			                            "ok;Cannot assign to 'obj.xs[0]': it is read-only ('obj' is const);Cannot assign to 'obj.v': it is read-only ('obj' is const);";
			for (const char* shared : { "", "var arr = [9]; var obj = 1; var m = 2; " }) { agree_everywhere(shared + source, false, refused + refused + "[1, 2, 3] 3 [1, 2] {\"a\": 1} 6"); }
		});

		// every kind of static, read and written bare in every form a body has, with a variable of the program under each name and without
		test("a_static_uses_its_own_fields_in_every_form", [this]() {
			const std::string scalars = R"JAI(int n = 1000; float f = 1000.5; bool b = true; string s = "PROG"; char ch = 'P'; array<int> xs = [1000]; map<string, int> m = {"P": 1000}; var v = 1000; var va = [1000]; array<array<int>> g2 = [[1000]]; map<int, array<int>> mm = {1000: [1000]};)JAI";
			const std::string objects = R"JAI(shared_ptr<P> h = make_shared<P>(1000); weak_ptr<P> w; P o = P(1000); Mode e = Mode.Off; math::vec3 q = math::vec3(1000.0, 0.0, 0.0); array<P> ps = [P(1000)]; array<shared_ptr<P>> hs = [make_shared<P>(1000)];)JAI";
			const std::string types = R"JAI(
				class P { int v = 1; string s = "ps"; array<int> xs = [1, 2]; math::vec3 p = math::vec3(1.0, 2.0, 3.0); P(int a) { v = a; } void set(int a) { v = a; } int get() { return v; } P next() { return P(v + 1); } }
				void bump(int& a) { a += 5; } void grow(array<int>& a) { a.push(a.size()); } void tag(string& a) { a += "#"; } int sum(const array<int>& a) { int t = 0; for (int x : a) { t += x; } return t; } void swp(P& a) { a.v *= 2; } void any1(var& a) { a = "any"; }
				enum Mode { Off, On, Auto }
			)JAI";
			const std::string source = R"JAI(
				class C {
					static int n = 1; static float f = 1.5; static bool b = false; static string s = "Ab"; static char ch = 'q'; static array<int> xs = [3, 1, 2]; static map<string, int> m = {"a": 1, "b": 2}; static P o = P(3); static shared_ptr<P> h = make_shared<P>(4); static weak_ptr<P> w; static var v = 5; static var va = [1, "x"]; static Mode e = Mode.On; static math::vec3 q = math::vec3(1.0, 2.0, 3.0); static array<P> ps = [P(1), P(2)]; static array<shared_ptr<P>> hs = [make_shared<P>(1)]; static array<array<int>> g2 = [[1, 2], [3]]; static map<int, array<int>> mm = {1: [1]};
					static string t1() { s.to_upper(); s += "z"; s = s + ch; s[0] = 'k'; s.replace("B", "bb"); return s + `${s.size()} ${s:>6} ${n:03d} ${f:.2f}`; }
					static string t2() { xs.push(7); xs[0] += 2; xs[1]++; --xs[2]; xs.sort(); xs.reverse(); grow(xs); bump(xs[1]); int last = xs.pop(); return `${xs} ${last} ${xs.size()} ${sum(xs)} ${xs.contains(7)} ${xs.index_of(4)}`; }
					static string t3() { m["c"] = 3; m["a"] += 4; ++m["b"]; m.erase("zz"); string r = ""; for (auto [k, x] : m) { r += `${k}${x}`; } for (auto& [k, x] : m) { x += 1; } return r + `${m} ${m.size()} ${m.contains("a")} ${m.get("q", 9)}`; }
					static string t4() { o.v += 1; o.set(o.get() * 2); o.s += "!"; o.xs.push(4); o.xs[0] = 9; o.p.x += 1.0; o.p = o.p * 2.0; o = o.next(); swp(o); bump(o.v); return `${o.v} ${o.s} ${o.xs} ${o.p.x}`; }
					static string t5() { h->v += 1; h->set(h->get() + 1); w = h; auto l = w.lock(); l->v += 3; h = make_shared<P>(h->v); bump(h.v); bool same = l == h; hs.push(h); hs[0]->v++; hs[1]->xs.push(3); return `${h->v} ${same} ${hs.size()} ${hs[1]->xs} ${h != null}`; }
					static string t6() { v += 1; v = v * 2; any1(v); string r = `${v}`; v = [1, 2]; v.push(3); v[0] = 9; r += `${v} ${v.size()}`; v = 5; va[1] = "y"; va.push(2.5); return r + `${va}`; }
					static string t7() { e = Mode.Auto; string r = ""; switch (e) { case Mode.Auto: r = "auto"; break; default: r = "other"; } e = Mode.On; b = !b; if (b && n > 0 || e == Mode.Off) { r += "b"; } r += b ? `${n}` : `${f}`; return r + `${e}`; }
					static string t8() { q.x += 1.0; q.y = q.x * 2.0; q = q + math::vec3(1.0, 1.0, 1.0); q *= 2.0; return `${q.x} ${q.y} ${q.z} ${q.length() > 1.0}`; }
					static string t9() { ps[0].v += 1; ps[1] = P(7); ps.push(P(3)); ps[0].xs[1] = 5; for (P& p : ps) { p.v += 1; } int pt = 0; for (auto x : ps) { x.v += 100; pt += x.v; } g2[0][1] += 3; g2.push([4]); g2[1].push(8); mm[1].push(2); mm[2] = [5]; return `${pt} ${ps[0].v} ${ps[1].v} ${ps.size()} ${ps[0].xs} ${g2} ${mm}`; }
					static string t10() { n++; ++n; n--; n += 2; n -= 1; n *= 3; n /= 2; n %= 50; n |= 1; n &= 63; n ^= 2; n <<= 1; n >>= 1; f += n; f *= 0.5; f = f > 100.0 ? 1.0 : f; ch = 'r'; int k = n++ + ++n; return `${n} ${f:.3f} ${ch} ${k}`; }
					static string t11() { int t = 0; while (n < 60) { n += 7; t++; if (t > 5) { break; } } for (; n > 10; n -= 9) { t += n; } do { n += 1; } while (n < 5); for (int i = 0; i < xs.size(); ++i) { t += xs[i] * n; } for (int x : xs) { t += x; } return `${n} ${t}`; }
					static string t12() { auto c1 = xs; c1.push(100); auto c2 = o; c2.v = -1; auto c3 = h; c3->v += 1; auto c4 = m; c4["z"] = 1; return `${c4.size()} ${xs.size()} ${o.v} ${h->v} ${m.size()} ${c1.size()} ${c2.v}`; }
					static string t13() { string r = ""; try { r += `${xs[99]}`; } catch (x) { r += `${x}`; } try { int z = 0; n = n / z; } catch (x) { r += `${x}`; } try { shared_ptr<P> k; h = k; r += `${h->v}`; } catch (x) { r += `${x}`; } h = make_shared<P>(4); return r; }
					static string t14() { var j = to_json(m); xs = from_json<array<int>>("[4, 5, 6]"); return `${j} ${xs}`; }
					static string t15() { xs.clear(); xs = [5, 4]; int a = math::min(n, 3) + math::max(xs[0], n) + math::abs(-n); auto s2 = s.substr(1, 2); auto parts = s.split("b"); return `${a} ${s2} ${parts.size()} ${s.starts_with("k")} ${to_string(n)} ${s == "zz"} ${s < "zz"} ${cast<float>(n) / 2.0}`; }
					static string t16() { int& a = xs[0]; a += 1; auto& b1 = o.v; b1 += 1; P& c1 = ps[0]; c1.v += 1; auto& d = m["a"]; d += 1; auto& e1 = h.xs; e1.push(1); auto& g = q; g.x += 1.0; string& z = s; z += "."; tag(s); P& i = h; i.v += 1; return `${xs} ${o.v} ${ps[0].v} ${m["a"]} ${h->xs} ${q.x} ${s} ${h->v}`; }
					static string t17() { if (xs.empty() || !h || w.expired()) { return "e"; } return h ? "h" : "n"; }
					static string t18(int n) { n += 1; int f = 3; { int b = n; f += b; } string s = "loc"; s += "x"; return `${n} ${f} ${s} ${C::n} ${C::s}`; }
					static string form(int k) { switch (k) { case 1: return t1(); case 2: return t2(); case 3: return t3(); case 4: return t4(); case 5: return t5(); case 6: return t6(); case 7: return t7(); case 8: return t8(); case 9: return t9(); case 10: return t10(); case 11: return t11(); case 12: return t12(); case 13: return t13(); case 14: return t14(); case 15: return t15(); case 16: return t16(); case 17: return t17(); default: return t18(4); } }
					static string all() { string r = ""; for (int k = 1; k < 19; ++k) { try { r += form(k) + "\n"; } catch (x) { r += `${x}\n`; } } return r; }
				}
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += C::all(); } return r; }
				run();
			)JAI";
			agree_everywhere(types + source);
			agree_everywhere(scalars + types + objects + source);
		});

		// the class changes between the callee's lookup and its first compile
		test("a_static_whose_argument_gives_its_base_a_name_reads_the_static", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "route_first.jai") << "class B { static const int K = 7; static int V = 70; static int f(int a) { return a + 700; } static int add(int& a) { a += 5; return 0; } static array<int> xs = [40, 50]; static Held E = Held(7); }";
			const std::string source = R"JAI(
				const int K = 3; int V = 1; int f(int a) { return a + 3; } int add(int a) { return a; } array<int> xs = [4, 5]; enum E { A = 3, C = 5 }
				void bring(string p) { run_file(p + ".jai"); } int late() { bring("route_first"); return 1; }
				class Held { int A = 0; Held(int a) { A = a; } }
				class B {}
				class D : B { static int a(int a) { return a * 1000 + K; } static int b(int a) { return a * 1000 + f(a); } static int c(int a) { return a * 1000 + xs[1]; } static int d(int a) { return a * 1000 + cast<int>(E.A); }
					static int e(int a) { V += a; return V; } static int g(int a) { int& r = V; r += 1; return r; } static int h(int a) { int s = 0; for (int i = 0; i < 40; ++i) { s = s * 2 % 1000 + f(i) + K + V; } return s; }
					static int i(int a) { return b(a) + f(f(a)); } static int j(int a) { return h(a) > 900 ? b(a) : f(a); } static int k(int a) { int x = a; add(x); return x; } }
			)JAI";
			const std::array<std::pair<const char*, const char*>, 10> calls{ { { "a", "1007 1007" }, { "b", "1701 1701" }, { "c", "1050 1050" }, { "d", "1007 1007" }, { "e", "71 72" }, { "g", "71 72" }, { "h", "910 910" }, { "i", "3102 3102" }, { "j", "1701 1701" }, { "k", "6 6" } } };
			for (const auto& [name, expected] : calls) { const std::string call = std::string("D::") + name + "(late())"; agree_everywhere(source + "string go() { return `${" + call + "}`; } go() + \" \" + go();", false, expected); }
		});

		// a call that leaves arguments out enters its callee with their defaults as the first locals: the work of the call that gives them
		test("a_call_that_leaves_an_argument_out_is_an_ordinary_call", [this]() {
			for (const char* call : { "mix(i)", "ns::mix(i)", "C::mix(i)", "E::mix(i)", "e.at(i)", "mix(i, 4)", "C::mix(i, 4)", "e.at(i, 4)" }) {
				const std::string listing = agree(std::string("int mix(int a, int b = 7) { return a * 10 + b; } namespace ns { int mix(int a, int b = 8) { return a * 11 + b; } }\n"
				                                              "class C { static int mix(int a, int b = 9) { return a * 12 + b; } } class E : C { int k = 2; int at(int a, int b = 6) { return a * k + b; } }\n"
				                                              "int go(E& e, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + ") + call + ") % 100003; } return s; } int run() { E e; return go(e, 60) + go(e, 9); } run();", "go");
				const std::string ahead = listing.substr(0, listing.find("kind exits:"));
				for (const char* word : { "CALL_DIRECT", "PROBE_CALLEE", "CALL_VAL", "GET_STATIC" }) { check_true(!ahead.empty() && ahead.find(word) == std::string::npos, std::string(call) + " is inlined: " + listing); }
			}
		});

		test("a_default_is_evaluated_and_held_as_its_argument", [this]() {
			agree_everywhere(R"JAI(
				string said = "";
				class V { int n = 0; V(int a) { n = a; said += `V${a} `; } V(const V& o) { n = o.n; said += `copy${n} `; } ~V() { said += `~V${n} `; } }
				V origin = V(100); V made(int a) { V v = V(a); return v; }
				int seq = 0; int next(string who) { seq += 1; said += `${who}${seq} `; return seq; } int moved() { origin.n += 1; return origin.n; }
				int f(int a, int b = next("b"), int c = next("c")) { said += "body "; return a * 100 + b * 10 + c; }
				int g(V a, V b = V(2), V c = origin, V d = made(3)) { V e = V(4); said += "in "; return a.n + b.n + c.n + d.n + e.n; }
				V back(V v = V(9)) { return v; } int late(V a, int b = moved()) { return a.n * 1000 + b; }
				int by(int& x, int step = 2) { x += step; return x; } int kept(const V& v, V w = v0()) { return v.n + w.n; } V v0() { return V(5); }
				int esc(int a, int b = 5) { auto l = [&]() { b += a; return b; }; l(); return l(); } int byref(int a, int b = 5) { int& r = b; r += a; return b; }
				string once() {
					string r = "";
					for (int i = 0; i < 6; ++i) {
						int x = i;
						r += `${f(next("a"))} ${f(next("a"), 1)} ${f(1, 2, 3)} ${g(V(1))} ${g(V(1), V(7))} ${g(origin, origin)} ${back().n} ${back(V(6)).n} ${late(origin)} ${by(x)} ${by(x, 5)} ${kept(origin)} ${esc(i)} ${byref(i)};`;
					}
					return r;
				}
				once() + said;
			)JAI");
			agree_everywhere(R"JAI(
				enum Mode { slow = 4, fast = 7 } class P { int v = 3; } P one = P(); int gi = 3;
				int xs(int n, array<int> a = [], map<string, int> m = {}) { a.push(n); m["k"] = n; return a.size() * 10 + m.size(); }
				string all(int a, var b = 3, auto c = 1.5, d = "x") { string r = `${b}${c}${d}`; b = "now"; c = 2; d = 4; return r + `${b}${c}${d}`; }
				int half(int a, float b = 3) { return cast<int>(b / 2 * 10) + a; } int mode(int a, Mode m = Mode::fast) { return a + cast<int>(m); } string text(int a, string s = "abc") { s += to_string(a); return s; }
				string ch(int a, char c = 'q') { return `${c}${a}`; } bool no(int a, bool b = true) { b = !b; return b; } int han(int a, shared_ptr<P> p = null) { if (p == null) { p = make_shared<P>(); } p.v += a; return p.v; }
				int han2(int a, shared_ptr<P> p = make_shared<P>()) { p.v += a; return p.v; } int val(int a, P p = one) { p.v += a; return p.v; } int widen(int a, int b = -4, int c = 2 + 3 * 4) { return a * b + c; }
				var any(var v) { return v; } string follows(auto a, int b = 2, auto c = 7) { string r = `${b}`; try { a = any("s"); r += "var "; } catch (e) { r += "locked "; } try { c = any("s"); r += "var"; } catch (e) { r += "locked"; } return r; }
				string locks(int a, auto x = 5) { try { x = "s"; } catch (e) { return `${e}`; } return `${x}`; } int gl(int a, var b = gi) { b += a; return b; } int wk(int a, weak_ptr<P> w = null) { return w == null ? a : 0 - a; }
				int call(int a, function g = [](int v) -> int { return v + 1; }) { return g(a); } coroutine int up(int n, int by = 2) { for (int i = 0; i < n; ++i) { yield i * by; } }
				int loop(int n, int step = 1) { if (n <= 0) { return 0; } return step + loop(n - 1); } int tail(int n, int acc = 0) { if (n == 0) { return acc; } return tail(n - 1, acc + n); } int tail2(int n, int acc = 7) { if (n <= 0) { return acc; } return tail2(n - 1); }
				string once() {
					string r = "";
					for (int i = 0; i < 30; ++i) {
						int u = 0; for (int v : up(3)) { u += v; } auto held = half; var w = i;
						r += `${follows(i)} ${follows(w)} ${follows(i, 3)} ${follows(i, 3, w)} ${follows(w, 3, i)} `;
						r += `${xs(i)} ${xs(i, [1, 2])} ${all(i)} ${all(i, "y")} ${all(i, 2, 3.5)} ${half(i)} ${half(i, 4)} ${mode(i)} ${mode(i, Mode::slow)} ${text(i)} ${text(i, "z")} ${ch(i)} ${no(i)} ${han(i)} ${han2(i)} ${val(i)} `;
						r += `${widen(i)} ${widen(i, 2)} ${locks(i)} ${gl(i)} ${wk(i)} ${call(i)} ${u} ${loop(i % 7)} ${tail(i)} ${tail2(i)} ${held(i)};`;
					}
					return r + `${one.v}`;
				}
				once() + once();
			)JAI");
			agree_everywhere(R"JAI(
				int g = 1; int def(int a, int b = g) { return a * 100 + b; } int small(int a, int b = 3) { return a * 10 + b; }
				class A { int k = 2; int m(int a, int b = 3) { return a + b * k; } int own(int a, int b = k) { return a - b; } int far(int a, int b = twice()) { return a * b; } int twice() { return k * 2; } int me(int a, int b = this.k) { return a + b; } int call(int a) { return m(a) + this.m(a) + own(a); } }
				class B : A { int m(int a, int b = 5) override { return a - b * k; } }
				class H { static int n = 9; static int s(int a, int b = n) { return a + b; } static int t(int a, int b = 4) { return a + b; } static int u(int a, int b = t(1)) { return a + b; } static int v(int a) { return t(a) + s(a) + p(a); } static int via(int a) { return p(a); } private: static int p(int a, int b = 6) { return a * b; } static int q() { return 8; } public: static int w(int a, int b = q()) { return a + b; } }
				class H2 : H { int pad = 1; int in(int a) { return t(a) + s(a); } }
				namespace ns { int n = 20; int f(int a, int b = n) { return a + b; } int lit(int a, int b = 2) { return a * b; } int g2(int a) { return f(a) + lit(a); } }
				int over(int a) { return 1; } int over(int a, int b, int c = 4) { return 2 + c; } int over(string s, int b = 9) { return b; } class O { int f(int a) { return 1; } int f(int a, int b, int c = 4) { return b + c; } int f(string s, int b = 9) { return b; } }
				string once() {
					int s = 0; int g = 1000; string r = ""; A a; H2 h; O o; array<shared_ptr<A>> xs = [make_shared<A>(), make_shared<B>()];
					for (int i = 0; i < 40; ++i) {
						r += `${def(i)} ${small(i)} ${small(i, 4)} ${a.m(i)} ${a.own(i)} ${a.far(i)} ${a.me(i)} ${a.call(i)} ${xs[i % 2].m(i)} ${xs[i % 2].call(i)} ${H::s(i)} ${H::t(i)} ${H::u(i)} ${H::v(i)} ${H::via(i)} ${H::w(i)} ${H2::t(i)} ${h.in(i)} `;
						r += `${ns::f(i)} ${ns::lit(i)} ${ns::g2(i)} ${over(i)} ${over(i, 2)} ${over("a")} ${o.f(i)} ${o.f(i, 3)} ${o.f("b")};`;
						if (i == 20) { ::g = 50; H::n = 70; ns::n = 90; a.k = 11; }
					}
					return r;
				}
				once() + once();
			)JAI");
			agree_everywhere(R"JAI(
				string said = ""; int seq = 0; int next(string who) { seq += 1; said += `${who}${seq} `; return seq; }
				class K { int x = 0; int y = 11; K(int a, int b = 8) { x = a * b; } }
				class L : K { int z = next("z"); L(int a, int b = 3) : super(a, b) { z += b; } }
				class M { int a = next("a"); int b = 2; M(int p, int q = next("q")) { a += p; b = q; } }
				class N { int a; int b; string s = "s"; N(int p, int q = 5, string t = "t") : a(p), b(q), s(t) { } } class D { int a = 1; D(int p, int q, int r) { a = p + q + r; } D(int p, int q = 7) : this(p, q, 1) { a *= 2; } }
				class Q { int v = 0; Q(int p, const int q = 6) : v(p + q) { v += q; } } class R { int v = 0; private: R(int p, int q = 2) { v = p + q; } public: static int make(int p) { R r = R(p); return r.v; } }
				class T : K { T() : super(4) { } } class U { int n = 1; U(int p = 3) { n = p; } U(const U& o) { n = o.n + 100; } } class W { U u; int k = 0; W(U a, U b = U(8)) { u = a; k = b.n; } }
				string once() {
					string r = "";
					for (int i = 0; i < 30; ++i) {
						K k = K(i); L l = L(i); auto p = new K(i); auto h = make_shared<L>(i); M m = M(i); N n = N(i); N n2 = N(i, 1); D d = D(i); Q q = Q(i); T t = T(); U u; U u2 = U(); W w = W(u2);
						r += `${k.x}${k.y} ${l.x} ${l.z} ${p.x} ${h.x} ${h.z} ${m.a} ${m.b} ${n.a}${n.b}${n.s} ${n2.b}${n2.s} ${d.a} ${q.v} ${R::make(i)} ${t.x} ${u.n} ${u2.n} ${w.u.n} ${w.k};`;
					}
					return r + said;
				}
				once() + once();
			)JAI");
		});

		// a const T& whose default is a constant holds a value of its own, as a by-value parameter does; one whose default names storage is bound to it
		test("a_constant_a_const_reference_defaults_to_is_a_local_of_the_body", [this]() {
			for (const char* call : { "mix(i)", "C::mix(i)", "c.at(i)" }) {
				const std::string listing = agree(std::string("int mix(int a, const int& b = 7) { return a * 10 + b; } class C { int k = 2; static int mix(int a, const int& b = 9) { return a * 12 + b; } int at(int a, const int& b = 6) { return a * k + b; } }\n"
				                                              "int go(C& c, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + ") + call + ") % 100003; } return s; } int run() { C c; return go(c, 60) + go(c, 9); } run();", "go");
				const std::string ahead = listing.substr(0, listing.find("kind exits:"));
				for (const char* word : { "CALL_DIRECT", "PROBE_CALLEE", "CALL_VAL", "GET_STATIC" }) { check_true(!ahead.empty() && ahead.find(word) == std::string::npos, std::string(call) + " is inlined: " + listing); }
			}
			agree_everywhere(R"JAI(
				class Q { int v = 1; } string home = "h"; const string fixed = "fixed"; int held = 3;
				float half(const float& p = 2) { return p / 4; } string joined(const string& t = "abc") { auto u = t; u += "x"; return t + u; } string several(int a, const string& t = "abc", const int& n = 7) { return `${a}${t}${n}`; }
				string back(const string& t = "abc") { return t; } string caught(const string& t = "abc") { auto g = [&]() { return t; }; auto h = [=]() { return t + "!"; }; return g() + h() + t; } int sized(const string& t = "abc") { return t.size(); }
				string kinds(const char& c = 'x', const bool& b = true, const var& v = "q", const auto& w = 4) { return `${c}${b}${v}${w}`; } string passes(const string& t = "abc") { return joined(t) + several(1, t); }
				string handle(const shared_ptr<Q>& h = null) { return h == null ? "null" : `${h.v}`; } int many(int a, const array<int>& xs = [], const array<string>& names = []) { return a + xs.size() * 10 + names.size() * 100; }
				string stored(const string& t = home, const string& u = fixed) { home += "+"; return t + u; } string after(int& n, const string& t = "abc") { n += 1; return `${n}${t}`; } string mixed(const string& t = "abc", string u = "d") { u += t; return u; }
				string walk(const string& t = "hey") { string r = ""; for (char c : t) { r += `${c}.`; } for (int i = 0; i < t.size(); ++i) { if (t[i] == 'y') { r += "y"; } } return r; }
				class K { int z = 1; K(const string& n = "k") { z = n.size(); } string m(const string& t = "abc") { z += t.size(); return t + `${z}`; } static string sm(const string& t = "st") { return t + t; } } class L : K { L(int a, const string& n = "four") : super(n) { z += a; } }
				string thrower(int a, const string& t = "abc") { if (a > 2) { throw t; } return t; }
				string once() {
					K k; string r = ""; int n = 0;
					for (int i = 0; i < 20; ++i) {
						r += `${half()} ${half(1.5)} ${joined()} ${joined("u")} ${several(i)} ${several(i, "w")} ${several(i, "w", i)} ${back()} ${caught()} ${sized()} ${kinds()} ${kinds('z', false)} ${passes()} ${handle()} ${handle(make_shared<Q>())} `;
						r += `${many(i)} ${many(i, [1, 2])} ${stored()} ${after(n)} ${mixed()} ${mixed("e")} ${walk()} ${k.m()} ${k.m("q")} ${K::sm()} ${K("ab").z} ${K().z} ${L(i).z} `;
						try { r += thrower(i % 4); } catch (e) { r += `<${e}>`; }
					}
					return r + home;
				}
				once() + once();
			)JAI");
			// a constant the parameter's type refuses is refused by the bind of the reference, which names the T&
			agree_everywhere(R"JAI(
				[[warn_mode]]
				class Q { int v = 0; explicit Q(int a) { v = a; } }
				int i(int a, const int& q = "s") { return a; } int s(int a, const string& q = 5) { return a; } int o(int a, const Q& q = 5) { return a; } int h(int a, const shared_ptr<Q>& q = "x") { return a; } int n(int a, const array<int>& q = 4) { return a; }
				int e(int a, const int& q = []) { return a; } int m(int a, const map<string, int>& q = []) { return a; } int z(int a, const array<int>& q = null) { return q == null ? 1 : 0; } int w(int a, const Q& q = null) { return q == null ? 1 : 0; }
				string go() {
					string r = "";
					for (int k = 0; k < 3; ++k) {
						try { r += i(k); } catch (e) { r += `${e} `; } try { r += s(k); } catch (e) { r += `${e} `; } try { r += o(k); } catch (e) { r += `${e} `; } try { r += h(k); } catch (e) { r += `${e} `; } try { r += n(k); } catch (e) { r += `${e} `; }
						try { r += e(k); } catch (x) { r += `${x} `; } try { r += m(k); } catch (e) { r += `${e} `; } r += `${z(k)}${w(k)} `;
					}
					return r;
				}
				go();
			)JAI");
			agree_everywhere(R"JAI(
				[[warn_mode]]
				void put(int& x) { x = 9; } int a(int i, const int& q = 5) { q = 3; return q; } int b(int i, const int& q = 5) { ++q; return q; } int c(int i, const int& q = 5) { put(q); return q; } int d(int i, const int& q = 5) { auto l = [&]() { q = 7; }; l(); return q; }
				string s(int i, const string& t = "abc") { t[0] = 'd'; return t; } int n(int i, const array<int>& t = []) { t.push(1); return t.size(); }
				string go() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						try { r += `${a(i)}`; } catch (e) { r += `${e} `; } try { r += `${b(i)}`; } catch (e) { r += `${e} `; } try { r += `${c(i)}`; } catch (e) { r += `${e} `; } try { r += `${d(i)}`; } catch (e) { r += `${e} `; }
						try { r += s(i); } catch (e) { r += `${e} `; } try { r += `${n(i)}`; } catch (e) { r += `${e} `; }
					}
					return r;
				}
				go();
			)JAI");
			agree_everywhere(R"JAI(string f(int a, const string& t = "abc") { if (a > 1) { array<int> xs = [1]; return `${xs[a]}`; } return t; } string run() { string r = ""; for (int i = 0; i < 4; ++i) { r += f(i); } return r; } run();)JAI", true);
		});

		// the programs of Lexical Access's a_default_argument_has_the_names_and_the_access_of_its_function, each call made again and after a reload
		test("a_default_has_the_names_and_the_access_of_the_body_it_starts", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "access_again.jai") << R"JAI(class K { private: int q = 30; static int p() { return 40; } public: int w = 0; K(int a = K::p() - this.q) { w = a; } int own(int a = this.q * 2) { return a; } int stat(int a = K::p() + 1) { return a; } static int s(int a = K::p() * 2) { return a; } int operator()(int a = this.q + 1) { return a; } int step(int n, int a = this.q) { q += n; return a; } int lam(int a = [&]() { q += 1; return q; }()) { return a * 10 + q; } })JAI";
			agree_everywhere(R"JAI(
				string path = "access_again.jai";
				class K { private: int q = 3; static int p() { return 4; } public: int w = 0; K(int a = this.q + K::p()) { w = a; } int own(int a = this.q) { return a; } int stat(int a = K::p()) { return a; } static int s(int a = p() + K::p()) { return a; } int operator()(int a = this.q) { return a; } int step(int n, int a = this.q) { q += n; return a; } int lam(int a = [&]() { q += 1; return q; }()) { return a * 10 + q; } }
				class B { int v = 4; int m() { return 1; } } class D : B { override int m() { return 7; } int up(int n, int a = super::m() * 10 + m()) { return a + n; } }
				namespace N { int v = 100; int f() { return 100; } class A { int v = 4; } class Sub : A { int g(int a = v + 1) { return a * 1000 + v; } }
					class F { int v = 4; int w = 0; private: int z = 2; public: F(int a = v + 1) { w = a * 1000 + v; } int f() { return 4; } int g(int a = v + 1) { v += 1; return a * 1000 + v; } int h(int a = f() + 1) { return a * 1000 + f(); } int y(int a = v + this.z) { return a * 10 + z; } } }
				string once() {
					string r = ""; K k; D d; N::Sub u; N::F f;
					for (int i = 0; i < 9; ++i) { r += `${K().w} ${K(i).w} ${k.own()} ${k.own(i)} ${k.stat()} ${K::s()} ${k()} ${k.step(i)} ${k.lam()} ${d.up(i)} ${u.g()} ${N::F().w} ${f.g()} ${f.h()} ${f.y()} ${N::v};`; }
					return r;
				}
				int plain() { int t = 0; K k; D d; N::F f; for (int i = 0; i < 40; ++i) { K made = K(); t += made.w + k.own() * 2 + k.stat() * 3 + K::s() * 5 + k.step(1) + d.up(i) + f.g() + f.h() + f.y(); } return t; }
				string run() { string r = once() + `${plain()} `; import(path); return r + once() + `${plain()}`; }
				run();
			)JAI");
		});

		test("a_wrong_count_reads_the_same_in_every_spelling", [this]() {
			agree_everywhere(R"JAI(
				[[warn_mode]];
				int f(int a, int b = 1) { return a + b; } class C { static int f(int a, int b = 1) { return a + b; } int in(int w) { return w == 0 ? f() : f(1, 2, 3); } } namespace ns { int f(int a, int b = 1) { return a + b; } class C { static int f(int a, int b = 1) { return a + b; } } }
				string t(function g) { try { return `${g()}`; } catch (e) { return `<${e}>`; } }
				string run() { string r = ""; C c; for (int i = 0; i < 3; ++i) { r += t([]() -> int { return f(); }) + t([]() -> int { return f(1, 2, 3); }) + t([]() -> int { return C::f(); }) + t([]() -> int { return C::f(1, 2, 3); }) + t([&]() -> int { return c.in(0); }) + t([&]() -> int { return c.in(1); }) + t([]() -> int { return ns::f(); }) + t([]() -> int { return ns::C::f(); }) + t([]() -> int { return ns::C::f(1, 2, 3); }) + t([]() -> int { return C::f("x"); }) + t([]() -> int { return f("x"); }); } return r; }
				run();
			)JAI");
		});

		// each callee's calls have run warm before the one whose default raises
		test("a_raise_in_a_default_is_traced_as_its_binds", [this]() {
			const std::string source = R"JAI(
				string said = ""; int big = 1; var sv = 1; bool bad = false; int zero = 1; var turned = 1;
				class V { int n = 0; V(int a) { n = a; said += `V${a} `; } V(const V& o) { n = o.n; said += `copy${n} `; } ~V() { said += `~V${n} `; } }
				int boom() { if (bad) { throw "boom"; } return 1; } int turn() { if (bad) { turned = "text"; } return 1; }
				int f(int a,
					int b = boom(),
					int c = 2) { return a + b + c; }
				int o(int a,
					int b = big + 1) { return a + b; }
				int cv(int a,
					int b = sv) { return a + b; }
				int held(V a, V b = V(2), int c = boom(), V d = V(4)) { V e = V(5); return a.n + b.n + c + d.n + e.n; }
				int in(int a, int b = 5) { return a / (zero * b); } int refd(int& x, int b = turn()) { return x + b; }
				class C { int k = 1;
					int m(int a,
						int b = big + 1) { return a + b + k; }
					static int s(int a,
						int b = sv) { return a + b; } }
				class D { int x = 0; V v = V(6);
					D(int a,
						int b = big + 1) { x = a + b; } }
				int one(int way, int i) { C c; switch (way) { case 0: return f(i); case 1: return o(i); case 2: return cv(i); case 3: return held(V(1)); case 4: return in(i); case 5: return refd(turned); case 6: return c.m(i); case 7: return C::s(i); default: { D d = D(i); return d.x; } } }
				void turn_bad(bool to) { bad = to; big = to ? 9223372036854775807 : 1; if (to) { sv = "text"; } else { sv = 1; turned = 1; } zero = to ? 0 : 1; }
				string go(int way) { string r = ""; for (int i = 0; i < 12; ++i) { turn_bad(i % 6 == 5); try { r += `${one(way, i)} `; } catch (e) { r += `<${e}> `; } } turn_bad(false); return r + said; }
			)JAI";
			agree_everywhere(source + "string run() { string r = \"\"; for (int w = 0; w < 9; ++w) { r += go(w); said = \"\"; } return r; } run();");
			for (int way = 0; way < 9; ++way) { agree_everywhere(source + "go(" + std::to_string(way) + "); turn_bad(true); one(" + std::to_string(way) + ", 3);", true); }
		});

		test("a_default_that_changes_is_the_one_evaluated", [this]() {
			const char* const changes[] = {
				"int f(int a, int b = 50) { return a + b * 2; }",
				"class B { static int s(int a, int b = K) { return a * b; } static int K = 9; int m(int a, int b = 60) { return a - b; } }",
				"class B { static int s(int a, int b = K) { return a * b; } int m(int a, int b, int c = 1) { return a - b - c; } int m(int a) { return a * 1000; } }",
				"class K2 { int x = 0; K2(int a, int b = 70) { x = a * b; } }",
				"namespace ns { int f(int a, int b = 80) override { return a + b; } }",
				"class B { static int s(int a, int b) { return a * b; } int m(int a, int b = 3) { return a - b; } }",
				"namespace ns { int f(int a, int b = 90) override { return a + b; } }",
			};
			for (size_t i = 0; i < std::size(changes); ++i) { std::ofstream(jai::foundry::test_temp_directory() / ("left_" + std::to_string(i + 1) + ".jai")) << changes[i]; }
			agree_everywhere(R"JAI(
				[[warn_mode]];
				const int K = 3; int f(int a, int b = 5) { return a + b; } namespace ns { int f(int a, int b = 8) { return a + b; } }
				class B { static int s(int a, int b = K) { return a * b; } int m(int a, int b = 6) { return a - b; } }
				class D : B { int pad = 1; int q(int a) { return m(a) + s(a); } } class K2 { int x = 0; K2(int a, int b = 7) { x = a + b; } }
				int bring(int n) { import("left_" + to_string(n) + ".jai"); return n; }
				string part(function g) { try { return `${g()}`; } catch (e) { return `<${e}>`; } }
				string go() {
					string r = ""; B b; D d;
					for (int i = 0; i < 12; ++i) { r += part([&]() -> int { return f(i) + ns::f(i); }) + " " + part([&]() -> int { return B::s(i); }) + " " + part([&]() -> int { return b.m(i); }) + " " + part([&]() -> int { return d.q(i) + D::s(i); }) + " "; }
					return r;
				}
				int plain() { int t = 0; B b; D d; for (int i = 0; i < 12; ++i) { t += f(i) + ns::f(i) + B::s(i) * 3 + D::s(i) + b.m(i) * 7 + d.m(i); K2 k = K2(i); t += k.x; } return t; }
				string during() { string r = ""; for (int i = 0; i < 8; ++i) { r += `${f(i == 3 ? bring(1) : i)} ${ns::f(i == 5 ? bring(5) : i)} ${B::s(i)};`; } return r; }
				string run() { string r = go() + `${plain()} ` + during() + go() + `${plain()}`; for (int n = 2; n < 8; ++n) { r += `\n${n}: `; try { bring(n); } catch (e) { r += `refused ${e} `; } r += go(); try { r += `${plain()}`; } catch (e) { r += `<${e}>`; } } return r; }
				run();
			)JAI");
		});
	}

private:
	using listings = std::map<std::string, std::string>;   // a function's name -> its register body, as the last translation left it
	static std::string run(const std::string& a_source, int a_way, listings* a_listings) {
		const auto e = make(a_way, a_listings);
		try { return e->execute(a_source).to_string(); }
		catch (const std::exception& error) { return std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
	}
	static std::shared_ptr<engine> make(int a_way, listings* a_listings) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way == 3) { e->vm_reference_mode(true); }
		if (a_way >= 0 && a_way < 3) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->add_include_path(jai::foundry::test_temp_directory().string());
		e->add_function("run_file", [raw = e.get()](const std::string& a_path) { raw->execute("include \"" + a_path + "\";"); });   // at program scope, whatever runs
		if (a_listings) {
			e->disassembly_sink([a_listings](const std::string& a_text, const std::string&) { if (a_text.find("== reg ") == 0) { (*a_listings)[a_text.substr(7, a_text.find(" (") - 7)] = a_text; } });
		}
		return e;
	}

	// the same answer on the interpreter, the shipped VM, each way a register body's loops run and the reference VM; the listings with the loops in registers
	listings agree_everywhere(const std::string& a_source, bool a_raises = false, const std::string& a_expected = {}) {
		const std::string expected = run(a_source, -2, nullptr);
		check_true((expected.rfind("raised: ", 0) == 0) == a_raises, "the program runs as meant: " + expected);
		if (!a_expected.empty()) { check_eq(a_expected, expected, "the interpreter: " + a_source); }
		listings result;
		for (int way = -1; way < 4; ++way) { check_eq(expected, run(a_source, way, way == static_cast<int>(loops::never) ? &result : nullptr), "way " + std::to_string(way) + ": " + a_source); }
		return result;
	}
	std::string agree(const std::string& a_source, const std::string& a_function, bool a_raises = false) { return agree_everywhere(a_source, a_raises)[a_function]; }
};
}
using register_call_route_tests = jai::foundry::tests::register_call_route_tests;
FOUNDRY_REGISTER(register_call_route_tests)
