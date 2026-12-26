// A const number, bool or char and an enum's value that hold their value as a function's code is compiled are constants of that code
//Each case holds the VM (proofs on and off, the reference mode, injected misses) to the interpreter's text:
// which const a name reads, what stays an enum's value, and what a declaration that runs again gives the next call.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <algorithm>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
	// What a register form runs under: when a loop's form is chosen, and how many of a body's variables stand in registers (0: all that fit)
	struct setting {
		detail::engine_access::loops loops = detail::engine_access::loops::when_hot;
		uint32_t slots = 0;
	};
}

class held_const_tests : public suite {
public:
	held_const_tests() : suite("Held Constants") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	using step = std::pair<std::string, std::string>;   // a unit's name ("" for a text of its own) and its text

	static std::string run_on(form a_form, const std::vector<step>& a_steps, uint32_t a_miss_every = 0, setting a_setting = {}, const std::vector<std::string>& a_reloads = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		auto number = std::make_shared<int64_t>(0);
		e->add_function("next_number", [number]() -> int64_t { return ++*number; });
		if (a_form != form::interpreter) {
			detail::engine_access::register_loops(*e, a_setting.loops);
			detail::engine_access::register_slot_limit(*e, a_setting.slots);
		}
		engine* const eng = e.get();
		e->add_function("tune", [eng, a_reloads](int64_t n) -> int64_t {   // tune.jai runs again, inside the call: with n, or as the n-th of a_reloads
			(void)eng->execute_file_source("D:/virtual/held_const/tune.jai", a_reloads.empty() ? tuned(n) : a_reloads.at(static_cast<size_t>(n)));
			return n;
		});
		std::string result;
		for (const auto& [unit, text] : a_steps) {
			try { result += (unit.empty() ? e->execute(text) : e->execute_file_source("D:/virtual/held_const/" + unit, text)).to_string(); }
			catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
			result += "|";
		}
		return result;
	}

	static std::string tuned(int64_t n) {
		const std::string v = std::to_string(n);
		return "namespace tune { const int drag = " + v + "; const float slow = " + v + ".5; enum Kind { off, on = " + v + " } }\nconst int top = " + v +
		       ";\nenum Mode { idle = " + v + ", run = 50 }\nclass Ball { public: static const int size = " + v + "; };\n0;";
	}

	// A program whose functions declare tune.jai again while they run
	void agrees_while_running(const std::string& a_program, const std::string& a_expected, const std::string& a_what, const std::vector<std::string>& a_reloads = {}) {
		using loops = detail::engine_access::loops;
		const std::vector<step> steps = { { "tune.jai", a_reloads.empty() ? tuned(1) : a_reloads.front() }, { "user.jai", a_program } };
		const std::string interp = run_on(form::interpreter, steps, 0, {}, a_reloads);
		const std::string expected = "0|" + a_expected + "|";
		check_eq(expected, interp, a_what + ": the interpreter");
		for (const auto& [way, name] : { std::pair{form::vm, "the vm"}, std::pair{form::vm_unproven, "the vm without proofs"}, std::pair{form::vm_reference, "the vm's reference mode"} }) {
			check_eq(interp, run_on(way, steps, 0, {}, a_reloads), a_what + ": " + name);
		}
		for (const loops chosen : { loops::never, loops::at_once, loops::watched }) { check_eq(interp, run_on(form::vm, steps, 0, { chosen, 0 }, a_reloads), a_what + ": loops " + std::to_string(static_cast<int>(chosen))); }
		for (uint32_t slots = 1; slots <= 8; ++slots) { check_eq(interp, run_on(form::vm, steps, 0, { loops::when_hot, slots }, a_reloads), a_what + ": " + std::to_string(slots) + " slots in registers"); }
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 5u }) { check_eq(interp, run_on(form::vm, steps, every, {}, a_reloads), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	void agrees(const std::vector<step>& a_steps, const std::string& a_expected, const std::string& a_what) {
		const std::string interp = run_on(form::interpreter, a_steps);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, run_on(form::vm, a_steps), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_steps), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_steps), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 5u }) { check_eq(interp, run_on(form::vm, a_steps, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_name_reads_the_const_its_scope_gives_it", [this]() {
			agrees({ { "", R"JAI(
class C { public: static const int K = 1; static const float F = 1.5; };
enum E { a = 10, b = 20 }
namespace inner { const int K = 100; }
const int G = 7;
const bool Flag = true;
const char Mark = 'x';
int plain = 3;
namespace ns {
	class C { public: static const int K = 2; };
	enum E { a = 11, b = 21 }
	const int G = 8;
	namespace inner { const int K = 200; int up() { return G + K; } }
	int cls() { int s = 0; for (int i = 0; i < 3; ++i) { s += C::K; } return s; }
	int en() { int s = 0; for (int i = 0; i < 3; ++i) { s += E::a; } return s; }
	int dot() { int s = 0; for (int i = 0; i < 3; ++i) { s += E.a; } return s; }
	int con() { int s = 0; for (int i = 0; i < 3; ++i) { s += G; } return s; }
	int glo() { int s = 0; for (int i = 0; i < 3; ++i) { s += ::G; } return s; }
	int spa() { int s = 0; for (int i = 0; i < 3; ++i) { s += inner::K; } return s; }
	int genum() { return ::E::a; }
	int free_name() { return plain + G; }
	class User { public: int m() { return C::K + E::a + G; } int g() { return ::G; } };
}
class D : C { public: int m() { return K + D::K; } };
class Hide { public: int G = 70; int m() { return G; } int g() { return ::G; } };
class HideE { public: int E = 5; int m() { return E; } int n() { return E::b; } };
class Q { public: enum Z { u = 3, v = 4 } static const int N = 9; int m() { return Z::v + Q::Z::u + N; } };
class Own { static const int own = 31; public: int m() { return own; } int n() { int own = 1; return own; } };
class Base { public: int m() { return G; } };
class Took : Base { public: int G = 71; };
int outer(int x) { return Q::Z::v + x; }
int local() { enum E { a = 99 } return E::a; }
int both() { int r = E::b; { enum E { b = 98 } r += E::b; } return r + E::b; }
int shadow() { int G = 1; return G; }
int param(int G) { return G; }
auto lam() { return [](int x) { return G + E::a + C::K + x; }; }
int capture() { int G = 3; auto f = [G]() { return G; }; return f(); }
string marks() { string s = ""; for (int i = 0; i < 3; ++i) { if (Flag) { s += Mark; } } return s; }
ns::User u; D d; Hide h; HideE he; Q q; Own own; Base base; Took took;
string first = `${ns::cls()} ${ns::en()} ${ns::dot()} ${ns::con()} ${ns::glo()} ${ns::spa()} ${ns::genum()} ${ns::free_name()} ${ns::inner::up()}, ${u.m()} ${u.g()}, ${d.m()}, ${h.m()} ${h.g()}, `;
first + `${he.m()} ${he.n()}, ${q.m()} ${outer(1)}, ${own.m()} ${own.n()}, ${base.m()} ${took.m()}, ${local()} ${both()} ${shadow()} ${param(4)} ${lam()(1)} ${capture()}, ${marks()} ${C::F * 2.0}`;)JAI" } },
			"6 33 33 24 21 600 10 11 208, 21 7, 2, 70 7, 5 20, 16 5, 31 1, 7 71, 99 138 1 4 19 3, xxx 3.0|", "scopes");
		});

		// A local, a parameter, a capture or a member of the class a function runs for takes a const's name or an enum's: the dot reads that one
		test("what_takes_the_name_ahead_of_the_const_is_read", [this]() {
			const std::string program = R"JAI(
enum Op { a, b, c, d } const int K = 5;
class Shadow { int d = 40; }
class B { public:
	int dot() { int inner() { return Op.d; } return inner(); }
	int own() { return Op.d; }
	int scoped() { int inner() { return Op::d; } return inner(); }
	int lam() { auto l = [this]() { return Op.d + K; }; return l(); }
	int k() { int inner() { int s = 0; for (int i = 0; i < 3; ++i) { s += K; } return s; } return inner(); }
}
int param(Shadow Op) { return Op.d; }
int place(Shadow& Op) { return Op.d; }
int local() { Shadow Op; return Op.d; }
int block() { int r = Op.d; { Shadow Op; r = r * 100 + Op.d; } return r * 100 + Op.d; }
int copied() { Shadow Op; auto l = [=]() { auto k = [=]() { return Op.d; }; return k(); }; return l(); }
int held() { var Op = Shadow(); auto l = [&]() { return Op.d; }; return l() + Op.d; }
int table() { map<string, int> Op = {"d": 41}; auto l = [&Op]() { return Op["d"] + cast<int>(Op::d); }; return l(); }
int number() { float K = 2.0; auto l = [K]() { return cast<int>(K * 3.0); }; return l() + cast<int>(K); }
B b; Shadow s;
string plain() { return `${param(s)} ${place(s)} ${local()} ${block()} ${copied()} ${held()} ${table()} ${number()}`; }
string row(B& o) { return `${o.dot()} ${o.own()} ${o.scoped()} ${o.lam()} ${o.k()}, `; }
)JAI";
			const std::string derived = "class D : B { public: Shadow Op; int K = 50; }\nD d;\n";
			agrees({ { "", program + "plain() + plain();" } }, "40 40 40 34003 40 80 44 840 40 40 34003 40 80 44 8|", "a local's name");
			agrees({ { "", program + derived + "row(b) + row(d) + row(b) + row(d);" } }, "3 3 3 8 15, 40 40 3 90 150, 3 3 3 8 15, 40 40 3 90 150, |", "a member's name");
			agrees({ { "", program + derived + "row(d) + row(b) + row(d) + row(b);" } }, "40 40 3 90 150, 3 3 3 8 15, 40 40 3 90 150, 3 3 3 8 15, |", "the derived class first");
			agrees({ { "", program + "row(b) + row(b);" }, { "", derived + "row(d) + row(b);" } }, "3 3 3 8 15, 3 3 3 8 15, |40 40 3 90 150, 3 3 3 8 15, |", "a class declared later");
		});
		// a const T& is no constant: what it names may change
		test("a_const_reference_reads_what_it_names", [this]() {
			const std::string program = R"JAI(
int x = 1; float y = 1.0; bool z = true; char c = 'a';
const int& ri = x; const float& rf = y; const bool& rb = z; const char& rc = c; const auto& ra = x;
class K { public: static int n = 1; static const int fixed = 9; }
namespace ns { int v = 1; const int& r = v; const int& up = ::x; }
enum E { one = 1, two }
E e = E::one; const E& re = e;
array<int> xs = [1, 2]; const int& el = xs[0]; const int& fi = K::n; const int& kk = K::fixed;
string all() { return `${ri} ${rf} ${rb} ${rc} ${ra} ${ns::r} ${ns::up} ${re} ${el} ${fi} ${kk}`; }
int sum() { int s = ri; if (ri == 5) { s += 100; } switch (x) { case 5: s += 1000; } for (int i = 0; i < ri; ++i) { s += 1; } return s + ns::r * 2; }
)JAI";
			const std::string change = "x = 5; y = 2.5; z = false; c = 'b'; ns::v = 6; K::n = 8; e = E::two; xs[0] = 11;\n";
			const std::string before = "1 1.0 true a 1 1 1 one 1 1 9 4|", after = "5 2.5 false b 5 6 5 two 11 8 9 1122|";
			const std::string both = "`${all()} ${sum()}`;";
			agrees({ { "", program + both }, { "", change + both } }, before + after, "two texts");
			agrees({ { "", program + "string s = `${all()} ${sum()}|`;\n" + change + "s + all() + ` ${sum()}`;" } }, before + after, "one text");
		});
		test("a_form_holds_the_consts_it_names", [this]() {
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			std::string held;
			e->disassembly_sink([&held](const std::string& text, const std::string&) { if (text.rfind("== reg read ", 0) == 0) { held = text; } });
			(void)e->execute(R"JAI(
				namespace tune { const float drag = 0.5; enum Kind { off, on = 3 } class C { public: static const int K = 2; }; } const int top = 7;
				float read(float x) { for (int i = 0; i < 3; ++i) { x = x * tune::drag + top + tune::C::K + math::pi; if (x > tune::Kind::on) { x -= 1.0; } } return x; }
				for (int k = 0; k < 40; ++k) { read(1.0); }
			)JAI");
			check_true(held.find("holds consts") != std::string::npos && held.find("GET_NAME") == std::string::npos && held.find("EXTENDED") == std::string::npos, held);
		});

		test("an_enums_value_stays_one_where_its_type_shows", [this]() {
			agrees({ { "", R"JAI(
enum E { a = 10, b = 20 }
enum_flags M { r, w, x }
const E Kept = E::b;
class W { public: E mode = E::a; float scale(float f) { return f * E::a; } void set() { mode = E::b; } bool is() { return mode == E::b; } };
var ev() { return E::a; }
auto ea() { auto x = E::b; return x; }
E pick(int i) { E e = E::a; if (i > 0) { e = E::b; } return e; }
int over(int x) { return 1; }
int over(E x) { return 2; }
int which() { return over(E::a) * 10 + over(3); }
void bump(E& e) { e = E::b; }
string swapped() { E e = E::a; bump(e); var v = E::a; string s = `${e} ${v}`; v = 3.5; return s + ` ${v}`; }
int sw(E e) { switch (e) { case E::a: return 1; case E::b: return 2; default: return 3; } return 0; }
string maps() { map<E, int> m; m[E::a] = 1; m[E::b] = 2; string s = ""; for (auto [k, v] : m) { s += `${k}${v}`; } return s; }
string arith() { var s = E::a + 1; var p = E::a * 0.5; var m = -E::a; var d = E::b - E::a; return `${s} ${p} ${m} ${d} ${E::a < 11} ${E::a == 10} ${E::a == E::b}`; }
string flags() { M m = M::r | M::w; m |= M::x; return `${m} ${m & M::w} ${(m & M::w) != 0}`; }
string kept() { return `${Kept} ${Kept + 1}`; }
array<float> w = [0.5, 1.5];
enum At { first, second }
float at() { return w[At::second] + w[At::first]; }
W o; o.set();
`${ev()} ${ea()} ${pick(0)} ${pick(1)} ${which()}, ${swapped()}, ${sw(E::a)}${sw(E::b)}, ${maps()}, ${arith()}, ${flags()}, ${kept()}, ${at()} ${o.mode} ${o.is()} ${o.scale(0.5)}`;)JAI" } },
			"a b a b 21, b a 3.5, 12, a1b2, 11 5.0 -10 10 true true false, r|w|x w true, b 21, 2.0 b true 5.0|", "enum values");
		});

		test("a_const_declared_again_gives_the_next_call_its_value", [this]() {
			const auto tune = [](const std::string& a_drag, const std::string& a_top, const std::string& a_enum, const std::string& a_static) {
				return "namespace tune { const float drag = " + a_drag + "; enum Kind { off, on = " + a_enum + " } float own() { return drag; } }\nconst int top = " + a_top +
				       ";\nenum Mode { idle = " + a_enum + ", run = 9 }\nclass Ball { public: static const int size = " + a_static + "; int bare() { return size * 2; } };\n0;";
			};
			const std::string user = R"JAI(Ball ball;
string all() { return `${tune::drag} ${tune::own()} ${top} ${Mode::idle + 0} ${tune::Kind::on + 0} ${Ball::size} ${ball.bare()}`; }
string lambda() { auto f = []() { return `${tune::drag} ${top} ${Mode::idle + 0} ${Ball::size}`; }; return f(); }
0;)JAI";
			const std::string both = "all() + \" / \" + lambda();";
			agrees({ { "tune.jai", tune("0.5", "3", "4", "6") }, { "user.jai", user }, { "", both }, { "tune.jai", tune("0.25", "5", "7", "8") }, { "", both }, { "tune.jai", tune("0.25", "5", "7", "8") }, { "", both } },
			       "0|0|0.5 0.5 3 4 4 6 12 / 0.5 3 4 6|0|0.25 0.25 5 7 7 8 16 / 0.25 5 7 8|0|0.25 0.25 5 7 7 8 16 / 0.25 5 7 8|", "a reload");
		});

		test("a_const_whose_same_text_gives_another_value_gives_the_next_call_its_value", [this]() {
			const std::string unit = "const int top = next_number();\nnamespace tune { const int drag = next_number(); }\nclass Ball { public: static const int size = next_number(); int bare() { return size; } };\nBall ball;\n"
			                         "string all() { return `${top} ${tune::drag} ${Ball::size} ${ball.bare()}`; }\nall() + \", \" + all();";
			agrees({ { "tune.jai", unit }, { "tune.jai", unit }, { "", "all();" } }, "1 2 3 3, 1 2 3 3|4 5 6 6, 4 5 6 6|4 5 6 6|", "the same text again");
		});

		test("a_const_that_becomes_a_variable_is_read_as_one", [this]() {
			agrees({ { "tune.jai", "namespace tune { const int drag = 1; }\nconst int top = 2;\nclass Ball { public: static const int size = 3; };\n0;" },
			         { "user.jai", "string all() { return `${tune::drag} ${top} ${Ball::size}`; }\nall();" },
			         { "tune.jai", "namespace tune { int drag = 1; }\nint top = 2;\nclass Ball { public: static int size = 3; };\n0;" },
			         { "", "all();" },
			         { "tune2.jai", "tune::drag = 10; top = 20; Ball::size = 30; 0;" },
			         { "", "all();" } },
			       "0|1 2 3|0|1 2 3|0|10 20 30|", "const taken away");
		});

		test("a_name_declared_later_is_read_where_its_unit_reads_it", [this]() {
			agrees({ { "a.jai", "const int G = 1;\nenum E { a = 5 }\nint fa() { return G; }\nnamespace ns { int f() { return G; } int e() { return E::a; } }\n`${fa()} ${ns::f()} ${ns::e()}`;" },
			         { "b.jai", "const int G = 2;\nint fb() { return G; }\n`${fb()}`;" },
			         { "c.jai", "namespace ns { const int G = 3; int g() { return G; } }\n`${ns::g()}`;" },
			         { "", "`${fa()} ${fb()} ${ns::f()} ${ns::g()} ${ns::e()}`;" } },
			       "1 1 5|2|3|1 2 1 3 5|", "names of several units");
		});

		test("a_running_function_reads_what_the_name_holds_now", [this]() {
			agrees_while_running(R"JAI(int again(int v) { return tune(v); }
int sum(int a, int b, int c, int d) { return a * 1000 + b * 100 + c * 10 + d; }
string after() { tune(1); string s = `${top}`; tune(2); s += ` ${top} ${tune::drag} ${Mode::idle + 0} ${Ball::size} ${tune::Kind::on + 0} ${tune::slow}`; return s; }
string args() { tune(1); return `${sum(top, tune(2), top, tune::drag)} ${top + tune(3) + top} ${sum(again(4), top, again(5), Mode::idle + 0)} ${top * again(6) - Ball::size}`; }
after() + ", " + args();)JAI", "1 2 2 2 2 2 2.5, 1222 8 4455 24", "straight code");
			agrees_while_running(R"JAI(int again(int v) { return tune(v); }
string loop() { tune(1); string s = ""; for (int i = 0; i < 6; ++i) { s += `${top * 2 + tune::drag}`; if (i == 1) { tune(2); } if (i == 3) { again(3); } s += "."; } return s; }
int limit() { tune(3); int n = 0; for (int i = 0; i < top; ++i) { ++n; if (i == 1) { again(6); } } while (n < tune::drag * 2) { n += 1; if (n == 8) { tune(5); } } return n; }
float slope(int n) { tune(1); float s = 0.0; for (int i = 0; i < n; ++i) { s += tune::slow * 2.0; if (i == 2) { tune(4); } } return s; }
int nested() { tune(1); int n = 0; for (int i = 0; i < 3; ++i) { for (int k = 0; k < top; ++k) { n = n * 10 + top; if (k == 0) { tune(i + 2); } } } return n; }
string held() { tune(1); int a = 5; int b = a * top; int c = b + tune(2) * top + a; return `${a} ${b} ${c}`; }
`${loop()} ${limit()} ${slope(5)} ${nested()} ${held()}`;)JAI", "3.3.6.6.9.9. 10 27.0 122333444 5 5 14", "loops");
		});

		test("every_frame_that_stands_at_a_reload_reads_what_the_name_holds_now", [this]() {
			agrees_while_running(R"JAI(int keep(int v) { return v; }
string rec(int n) { string s = `${top}`; if (n > 0) { s += rec(n - 1); } else { tune(7); } return s + `${top}`; }
int deep(int n) { int r = 0; if (n > 0) { r = deep(n - 1); } else { tune(8); } return r * 10 + keep(top); }
int both(int n) { int r = 0; if (n > 0) { r = both(n - 1) + keep(top); } else { r = tune(6) + keep(top); } r = r * 10 + top; return r; }
int small() { return top * 2; }
int user() { tune(1); int s = 0; for (int i = 0; i < 4; ++i) { s = s * 100 + small(); if (i == 1) { tune(5); } } return s; }
int turn(int v) { return tune(v) * 2; }
int through() { tune(1); int x = 3; int s = x * turn(4) + top; s += x + turn(2) * top; return s; }
tune(1);
string s = rec(3);
s += ` ${deep(3)} ${both(2)} ${user()} ${through()}`;
s;)JAI", "11117777 8888 13326 2021010 39", "recursion, an inlined callee and the callers of a call that reloads");
			agrees_while_running(R"JAI(class Door {
	public: int v = 0; Door(int x) { v = x; }
	int operator*(int k) { tune(v); return k; }
	bool operator<(const Door& o) { tune(6); return v < o.v; }
	string to_string() { tune(v); return "d"; }
	int by(int k) { tune(k); return k + top; }
};
class Shut { public: int v = 0; Shut(int x) { v = x; } ~Shut() { tune(v); } };
int ends(int v) { Shut held(v); return top; }
class Made { public: int a = tune(2) + top; int b = 0; Made() { b = top; tune(3); b = b * 10 + top; } };
string words() {
	tune(1); Door d(4); string s = `${d * 3 + top} ${top}`;
	s += ` ${d}${top}`; bool b = d < Door(5); s += ` ${b} ${top} ${d.by(2) * top}`;
	{ Shut e(8); s += ` ${top}`; } s += ` ${top}`;
	array<int> xs = [3, 1, 2]; xs.sort([](int a, int b) { tune(9); return a < b; }); s += ` ${xs[0]}${top}`;
	Made m; s += ` ${m.a} ${m.b} ${top}`;
	int k = 3; Shut held(5); held = Shut(7); s += ` ${k * top}`;
	for (int i = 2; i < 5; ++i) { s += ` ${ends(i)}${top}`; }
	return s;
}
words();)JAI", "7 4 d4 true 6 8 2 8 19 4 23 3 21 72 23 34", "operators, methods, destructors, comparers and constructors");
			agrees_while_running(R"JAI(coroutine int gen(int n) { for (int i = 0; i < n; ++i) { yield top; } yield tune::drag * 100; }
coroutine int late() { yield tune(4) + top; yield top; }
string all() {
	tune(1); auto g = gen(3); auto h = gen(1); string s = `${g.next()}`; tune(2); s += ` ${g.next()} ${h.next()}`; tune(3); s += ` ${g.next()} ${g.next()} ${h.next()}`;
	auto l = late(); s += ` ${l.next()}`; tune(5); return s + ` ${l.next()} ${top}`;
}
all();)JAI", "1 2 2 3 300 300 8 5 5", "suspended coroutines");
			agrees_while_running(R"JAI(string all() {
	tune(1); string s = "";
	try { s += `${top}`; tune(3); s += `${top}`; throw "x"; } catch (e) { s += e + `${top}`; tune(4); }
	s += `${top}`;
	Mode m = Mode::run; int seen = 0;
	for (int i = 0; i < 3; ++i) { switch (i + 4) { case 4: seen = seen * 10 + top; tune(6); break; case Mode::idle: seen = seen * 10 + 1; break; default: seen = seen * 10 + 2; } }
	s += ` ${seen} ${m == Mode::run} ${m < Mode::idle}`;
	auto f = []() { int a = top; tune(7); return a * 10 + top; };
	s += ` ${f()}`;
	var v = 0; for (int i = 0; i < 3000; ++i) { v = v + top; if (i == 2989) { tune(1); } }
	return s + ` ${v}`;
}
all();)JAI", "13x34 421 true false 67 20940", "a try, a switch, a lambda and a var");
		});

		test("a_running_function_follows_a_const_to_another_type", [this]() {
			const std::vector<std::string> kinds = { "const int top = 1; 0;", "const float top = 2.5; 0;", "const bool top = true; 0;", "const string top = \"t\"; 0;", "int top = 5; 0;", "const char top = 'c'; 0;", "const int top = 70000; 0;" };
			agrees_while_running("string all() { string s = \"\"; for (int i = 0; i < 7; ++i) { s += `${top} `; tune(i < 6 ? i + 1 : 0); s += `${top},`; } return s; }\nall();",
			                     "1 2.5,2.5 true,true t,t 5,5 c,c 70000,70000 1,", "a const of each kind", kinds);
			const std::vector<std::string> pis = { "0;", "namespace math { float pi = 3.0; } 0;", "math::pi = 4.0; 0;" };
			agrees_while_running("string all() { string s = \"\"; for (int i = 0; i < 3; ++i) { s += `${math::pi > 3.1} ${math::pi * 2.0 < 6.5},`; if (i < 2) { tune(i + 1); } } return s; }\nall();",
			                     "true true,false true,true false,", "math::pi declared by a script", pis);
		});

		test("an_enums_value_beside_a_number_is_its_number", [this]() {
			agrees({ { "", R"JAI(
enum E { zero, a = 97, b = 3, big = 70000, neg = -2 }
enum F { z, q = 97 }
enum_flags G { r, w }
class V { public: float x = 1.0; V operator*(E e) { V n; n.x = 50.0; return n; } V operator*(float f) { V n; n.x = f; return n; } bool operator==(E e) { return true; } };
int i = 7; float f = 7.5; E held = E::b; var any = 7;
string ints() { int n = i; string s = `${n + E::b} ${E::b - n} ${n * E::neg} ${n / E::b} ${n % E::b} ${n & E::b} ${n | E::a} ${n ^ E::b} ${n << E::b} ${E::a >> E::b} ${n + E::big}`; n += E::b; n -= E::neg; n *= E::b; s += ` ${n}`; n /= E::b; n %= E::b; return s + ` ${n}`; }
string floats() { float n = f; string s = `${n + E::b} ${E::b - n} ${n * E::neg} ${n / E::b} ${n % E::b}`; n += E::b; n -= E::neg; n *= E::b; n /= E::neg; return s + ` ${n}`; }
string tests() { int n = i; float g = f; return `${n < E::a} ${E::b < n} ${n == E::b} ${g > E::b} ${E::a == F::q} ${E::b != F::q} ${E::a == 'a'} ${'b' > E::a} ${held == E::b} ${E::b == held} ${any > E::b}`; }
string mixed() { V v; int n = i; return `${(v * E::a).x} ${(v * 2.0).x} ${v == E::b} ${any + E::b} ${any * E::neg} ${E::b + 's'} ${G::r | G::w} ${G::w + n} ${math::max(E::b, 1)} ${math::clamp(n, E::zero, E::b)}`; }
string kinds() { int n = i; var s = E::b; var t = E::b + n; auto u = E::b; auto w = -E::b; return `${reflect::type_name(s)} ${reflect::type_name(t)} ${reflect::type_name(u)} ${reflect::type_name(w)} ${reflect::type_name(E::b * 0.5)}`; }
string truth() { string s = ""; if (E::b) { s += "b"; } if (E::zero) { s += "z"; } if (!E::zero) { s += "n"; } int n = 3; while (n > E::zero) { --n; s += "."; } return s + (E::zero ? "y" : "x"); }
string faults() { string s = ""; int n = i; try { n = n / E::zero; } catch (e) { s += e + ","; } try { n = n % E::zero; } catch (e) { s += e + ","; } try { n = n << E::a; } catch (e) { s += e + ","; } try { n = 9223372036854775807; n += E::b; } catch (e) { s += e; } return `${s} ${n}`; }
`${ints()}|${floats()}|${tests()}|${mixed()}|${kinds()}|${truth()}|${faults()}`;)JAI" } },
			"10 -4 -14 2 1 3 103 4 56 12 70007 36 0|10.5 -4.5 -15.0 2.5 1.5 -18.75|true true false true true true true true true true true|50.0 2.0 true 10 -14 118 r|w 9 3 3|E int E int float|bn...x|"
			"Division by zero,Modulo by zero,Shift amount must be between 0 and 63,Integer overflow in '+=' 9223372036854775807|", "an enum's value and numbers");
		});

		// A path takes its index from the const's number, and what its rows do not answer runs from the source, which reads the const by its name: each form of
		// path, as a read, a store and a compound, gives what it gives with the number written there, ahead of a reload and behind it
		test("a_const_is_the_index_or_the_key_of_every_path", [this]() {
			const std::string data = R"JAI(
class Box { public: math::vec3 p = math::vec3(0.0, 0.0, 0.0); int n = 0; array<float> fs = [0.5, 1.5, 2.5]; array<math::vec3> at = [math::vec3(1.0, 2.0, 3.0), math::vec3(4.0, 5.0, 6.0), math::vec3(7.0, 8.0, 9.0)]; string s = "abc"; float len() { return p.x + n; } }
class Rack { public: array<Box> held = [Box(), Box(), Box()]; Box& operator[](int i) { return held[i]; } }
class Node { public: Box one; array<Box> many = [Box(), Box(), Box()]; map<int, Box> keyed = {0: Box(), 1: Box(), 2: Box()}; Rack shelf;
	float own() { return many[$].p.x + keyed[$].n + one.at[$].y; } void put(float v) { many[$].p.y = v; keyed[$].p.z = v; one.at[$].x += v; } }
array<Box> bs; array<shared_ptr<Box>> hs; map<int, Box> by; array<math::vec3> vs; array<int> xs; array<array<Box>> grid; array<array<int>> ints; map<int, math::vec3> mv; map<string, array<Box>> named; array<var> vars; Rack rack; Node o; array<Node> ns;
void fill() {
	bs = []; hs = []; by = {}; vs = []; xs = []; grid = []; ints = []; mv = {}; vars = []; ns = []; named = {}; rack = Rack(); o = Node();
	for (int i = 0; i < 3; ++i) {
		Box b; b.p = math::vec3(i + 0.5, i + 1.5, i + 2.5); b.n = i * 10; b.fs = [i + 0.25, i + 1.25, i + 2.25]; b.s = `t${i}x`;
		bs.push(b); hs.push(make_shared<Box>(b)); by[i] = b; vs.push(b.p); xs.push(i * 3); grid.push([b, bs[0], b]); ints.push([i, i + 1, i + 2]); mv[i] = b.p; vars.push(b); rack.held[i] = b; o.many[i] = b; o.keyed[i] = b; o.shelf.held[i] = b;
	}
	o.one = bs[1]; named["k"] = bs; for (int i = 0; i < 3; ++i) { Node node = o; node.one.p.x = i * 100.0; node.many[1].p.y = i * 7.0; ns.push(node); }
}
string box(const Box& b) { return `${b.p}${b.n}${b.fs}${b.at}`; }
string state() {
	string s = box(o.one);
	for (int i = 0; i < 3; ++i) { s += `${box(bs[i])}${box(hs[i])}${box(by[i])}${vs[i]}${xs[i]}${box(grid[i][1])}${box(grid[i][2])}${ints[i]}${mv[i]}${box(named["k"][i])}${box(rack.held[i])}${box(o.many[i])}${box(o.keyed[i])}${box(o.shelf.held[i])}${box(ns[i].one)}${box(ns[i].many[1])}${box(ns[i].many[2])}`; }
	return s;
}
string same(string form, float a, string left, float b, string wanted) { return a == b && left == wanted ? "" : `${form} gives ${a} for ${b}${left == wanted ? "" : " and leaves another state"}\n`; }
)JAI";
			std::vector<std::string> forms;   // the reads first: they leave the state alone
			for (const char* const read : { "bs[$].p.x", "bs[$].n", "bs[$].fs[$]", "bs[$].at[$].y", "bs[$].len()", "bs[$].p.length()", "bs[$].s.size()", "hs[$].p.y", "hs[$].fs[$]", "by[$].p.x", "by[$].n", "by[$].fs[$]", "vs[$].x", "xs[$]", "grid[$][$].p.x",
			                                "grid[0][$].p.y", "ints[$][$]", "mv[$].x", "named['k'][$].p.x", "rack[$].p.x", "rack[$].fs[$]", "vars[$].p.x", "vars[$].n", "o.one.at[$].y", "o.many[$].p.x", "o.keyed[$].p.y", "o.shelf[$].p.x", "o.own()", "ns[$].one.p.x",
			                                "ns[$].many[$].p.y", "ns[$].many[$].fs[$]", "ns[$].keyed[$].p.y", "ns[$].shelf[$].p.z", "ns[$].own()", "bs[$].at[2 - $].y", "bs[xs[$] / 3].p.x", "(true ? bs : named['k'])[$].p.x", "bs[$].p.x * bs[$].n + bs[$].p.y" }) {
				forms.push_back("{ return " + std::string(read) + "; }");
				forms.push_back("{ float s = 0.0; for (int t = 0; t < 5; ++t) { s += " + std::string(read) + "; } return s; }");
			}
			const size_t reads = forms.size();
			for (const char* const place : { "bs[$].p.x", "bs[$].fs[$]", "bs[$].at[$].y", "hs[$].p.y", "by[$].p.x", "vs[$].x", "grid[$][$].p.x", "grid[0][$].p.y", "mv[$].x", "named['k'][$].p.x", "rack.held[$].p.x", "vars[$].p.x", "o.one.at[$].y", "o.many[$].p.x", "o.keyed[$].p.y",
			                                 "ns[$].one.p.x", "ns[$].many[$].p.y", "ns[$].many[$].fs[$]" }) {
				const std::string p = place;
				forms.push_back("{ " + p + " = 2.25; return 0.0; }");
				forms.push_back("{ " + p + " = 3; " + p + " += 1.5; " + p + " *= $; return " + p + "; }");
				forms.push_back("{ for (int t = 0; t < 5; ++t) { " + p + " += t * 0.5; " + p + " -= $; } return " + p + "; }");
			}
			for (const char* const place : { "bs[$].n", "by[$].n", "xs[$]", "ints[$][$]", "o.many[$].n", "rack[$].n", "ns[$].many[$].n" }) {
				const std::string p = place;
				forms.push_back("{ " + p + " = 9; ++" + p + "; " + p + " += $; int k = " + p + "++; return k + " + p + "; }");
			}
			for (const char* const body : { "{ Box& b = bs[$]; b.p.x += 1.5; b.fs[$] = 4.5; return b.p.x + b.at[$].y; }", "{ array<Box>& r = bs; r[$].p.x = 6.5; return r[$].p.x + r[$].n; }", "{ array<Box> r = bs; r[$].p.x = 7.5; return r[$].p.x + r[$].p.y; }",
			                                "{ map<int, Box>& m = by; m[$].p.x += 2.0; return m[$].p.x + m[$].fs[$]; }", "{ math::vec3& v = bs[$].p; v.x = 8.5; return bs[$].p.x + v.y; }", "{ bs[$].p = math::vec3($, 1, $); bs[$].p += bs[2 - $].p; return bs[$].p.z; }",
			                                "{ o.put(2.5); ns[$].put(3.5); return o.own() + ns[$].own(); }", "{ auto f = [](int k) { return bs[$].p.x + k; }; return f(2); }", "{ Box b = bs[$]; math::vec3 w = o.many[$].at[$]; return b.p.x + w.y; }",
			                                "{ float s = 0.0; for (float f : bs[$].fs) { s += f; } for (int i = $; i < 3; ++i) { s += bs[i].p.x; } return s; }", "{ switch (xs[$]) { case 3: return bs[$].p.x; case 6: return bs[$].p.y; default: return 0.0; } }",
			                                "{ array<Box> few; try { return few[$].p.x; } catch (e) { return e == 'Array index $ out of range (size: 0)' ? 1.0 : 2.0; } }", "{ array<Box> few; try { few[$].p.x = 1.0; } catch (e) { return e == 'Array index $ out of range (size: 0)' ? 1.0 : 2.0; } return 0.0; }" }) {
				forms.push_back(body);
			}
			const auto written = [](std::string a_text, const std::string& a_index) {   // $ is the index, ' a quote
				std::string result;
				for (size_t i = 0; i < a_text.size(); ++i) { result += a_text[i] == '\'' ? "\"" : a_text[i] == '$' && (i + 1 == a_text.size() || a_text[i + 1] != '{') ? a_index : std::string(1, a_text[i]); }
				return result;
			};
			for (const char* const name : { "top", "tune::drag", "Ball::size", "Mode::idle" }) {
				std::string program = written(data, name), checks[2] = { "\tfill();\n", "\tfill();\n" };
				for (size_t i = 0; i < forms.size(); ++i) {
					const std::string at = std::to_string(i);
					program += "float held" + at + "() " + written(forms[i], name) + "\n";
					for (const std::string number : { "1", "2" }) {
						program += "float as" + number + "_" + at + "() " + written(forms[i], number) + "\n";
						const std::string fresh = i < reads ? "" : "fill(); ", state = i < reads ? "''" : "state()";
						checks[number == "2"] += "\tfor (int k = 0; k < 2; ++k) { " + fresh + "float a = held" + at + "(); string left = " + written(state, "") + "; " + fresh + "bad += same('" + at + " " + forms[i] + "', a, left, as" + number + "_" + at + "(), " + written(state, "") + "); }\n";
					}
				}
				for (std::string& check : checks) { for (size_t at = 0; (at = check.find("same('", at)) != std::string::npos;) {
					const size_t end = check.find("', a, left", at);
					std::string text = check.substr(at + 6, end - at - 6);
					std::replace(text.begin(), text.end(), '\'', '`');
					check.replace(at, end - at + 1, "same(\"" + text + "\"");
					at += text.size();
				} }
				program += "string ones() { string bad = \"\";\n" + checks[0] + "\treturn bad; }\nstring twos() { string bad = \"\";\n" + checks[1] + "\treturn bad; }\nstring all = ones(); tune(2); all += twos(); tune(1); all + ones();";
				const std::vector<step> steps = { { "tune.jai", tuned(1) }, { "user.jai", program } };
				check_eq(std::string("0||"), run_on(form::interpreter, steps), std::string(name) + ": the interpreter");
				check_eq(std::string("0||"), run_on(form::vm, steps), std::string(name) + ": the vm");
				if (name != std::string_view("top")) { continue; }
				check_eq(std::string("0||"), run_on(form::vm_unproven, steps), std::string(name) + ": the vm without proofs");
				check_eq(std::string("0||"), run_on(form::vm_reference, steps), std::string(name) + ": the vm's reference mode");
				check_eq(std::string("0||"), run_on(form::vm, steps, 0, { detail::engine_access::loops::at_once, 2 }), std::string(name) + ": loops at once, two slots in registers");
				if (engine::miss_injection_available()) { check_eq(std::string("0||"), run_on(form::vm, steps, 2), std::string(name) + ": a miss every 2"); }
			}
		});

		// The places that hold a const some other way than an expression's operand: a default argument, a case label, a condition, a field's first value, a
		// coroutine between two turns, a lambda made before the reload, two parallel loops of one call
		test("a_const_that_moves_moves_everywhere_a_program_wrote_it", [this]() {
			const auto tune = [](int n) {
				const std::string v = std::to_string(n);
				return "const int top = " + v + "; const bool even = " + (n % 2 == 0 ? "true" : "false") + "; const float half = " + v + ".5; const char mark = '" + std::string(1, static_cast<char>('a' + n)) +
				       "';\nenum Mode { idle = " + v + ", run = 50 }\nnamespace tune { const int drag = " + v + "; const bool on = " + (n % 2 == 0 ? "true" : "false") + "; }\nclass Ball { public: static const int size = " + v + "; };\n0;";
			};
			const std::vector<std::string> reloads = { tune(1), tune(1), tune(2), tune(3), tune(4) };
			// every way of running it gives the interpreter's text, whose first call is the one written here
			const auto as_interpreted = [&](const std::string& a_what, const std::string& a_program, const std::string& a_first) {
				const std::string interp = run_on(form::interpreter, { { "tune.jai", reloads.front() }, { "user.jai", a_program } }, 0, {}, reloads);
				check_true(interp.starts_with("0|" + a_first) && interp.find("throw:") == std::string::npos, a_what + ": " + interp);
				agrees_while_running(a_program, interp.substr(2, interp.size() - 3), a_what, reloads);
			};
			check_each(std::vector<std::tuple<std::string, std::string, std::string>>{
				{ "a default argument", "int f(int x = top, int y = tune::drag * 2) { return x * 10 + y; } class D { public: int m(int x = Mode::idle, int y = Ball::size) { return x * 10 + y; } static int s(int x = top) { return x; } } D d;"
				  "auto l = [](int x = top) { return x; }; string all() { return `${f()} ${f(7)} ${d.m()} ${d.m(7)} ${D::s()} ${l()};`; }", "12 72 11 71 1 1;" },
				{ "a case label", "string pick(int v) { switch (v) { case top: return \"t\"; case 9: return \"n\"; default: return \"-\"; } } string kind(int v) { switch (v) { case Mode::idle: return \"i\"; case Mode::run: return \"r\"; default: return \"-\"; } }"
				  "string letter(char c) { switch (c) { case mark: return \"m\"; default: return \"-\"; } } string all() { string s = \"\"; for (int i = 0; i < 5; ++i) { s += pick(i) + kind(i) + letter(\"abcde\"[i]); } return s + pick(9) + kind(50) + \";\"; }", "---tim---------nr;" },
				{ "a condition", "string f(int n) { string s = \"\"; for (int i = 0; i < n; ++i) { if (even) { s += \"e\"; } else { s += \"o\"; } s += tune::on ? \"y\" : \"n\"; if (even && i > 0) { s += \"&\"; } if (even || i > 0) { s += \"|\"; } if (!tune::on) { s += \"!\"; } } while (even) { s += \"w\"; break; } return s; }"
				  "string all() { return f(2) + \";\"; }", "on!on|!;" },
				{ "a field's first value", "class F { public: int a = top; int b = Mode::idle; float c = half; array<int> d = [top, tune::drag]; int e; F() : e(Ball::size) { } F(int x) : e(x + top) { a += x; } } class G : F { public: int g = top * 3; }"
				  "string all() { F f; F h = F(5); G g; return `${f.a}${f.b}${f.c}${f.d}${f.e} ${h.a}${h.e} ${g.a}${g.g};`; }", "111.5[1, 1]1 66 13;" },
				{ "a coroutine between two turns", "coroutine int turns() { int own = top; for (int i = 0; i < 40; ++i) { yield top * 100 + tune::drag * 10 + own; if (even) { yield 7; } } return Mode::idle; } auto c = turns(); c.next();"
				  "string all() { string s = \"\"; for (int i = 0; i < 3; ++i) { s += `${c.next()},`; } return s + \";\"; }", "" },
				{ "a lambda made before", "auto plain = []() { return top * 10 + Ball::size; }; auto named = [&]() { return top * 10 + tune::drag; }; int kept = top; auto copied = [=]() { return kept * 10 + top; }; array<function<int()>> all_of = [plain, named, copied];"
				  "string all() { string s = \"\"; for (auto& f : all_of) { for (int i = 0; i < 3; ++i) { s += `${f()},`; } } array<int> xs = [3, 1, 2]; xs.sort([](int a, int b) { return even ? a < b : a > b; }); return s + `${xs} ${array::map(xs, [](int x) { return x * top; })};`; }", "" },
				{ "a local const and a static", "int f() { const int own = top; static int first = top; int s = 0; for (int i = 0; i < 3; ++i) { s = s * 10 + own; } return s * 10 + first; } string all() { return `${f()};`; }", "1111;" },
				{ "a generic", "T g<T>(T x) { T s = x; for (int i = 0; i < 3; ++i) { s += top; } return s; } class Of<T> { public: T v = top; T get() { return v + top; } } string all() { Of<int> o; Of<float> p; return `${g(1)} ${g(0.5)} ${o.get()} ${p.get()};`; }", "4 3.5 2 2.0;" },
				{ "a text and a container", "string all() { map<int, string> m; m[top] = \"a\"; m[9] = \"b\"; array<int> xs = [top, 2 + top, Mode::idle]; int s = 0; for (int x : [top, 5]) { s = s * 10 + x; } return `${m} ${xs} ${s} ${xs.contains(top)} ${m[top]} ${top:03d} ${mark} ${xs[top % 3]};`; }", "" },
				{ "a chain of calls copied into each other", "int a(int x) { return x + top; } int b(int x) { return a(x) * tune::drag; } int c(int x) { return b(x) + Ball::size; } string all() { int s = 0; for (int i = 0; i < 40; ++i) { s += c(i); } return `${s};`; }", "860;" },
			}, [&](const auto& r) {
				const auto& [what, declared, first] = r;
				// each reload between two calls, then inside a call that stands in a loop
				const std::string program = declared + "\nstring out = all(); out += all(); tune(2); out += all(); out += all(); tune(4); out += all(); tune(1); out += all();\n"
					"string inside() { string s = \"\"; for (int i = 1; i < 5; ++i) { s += all(); tune(i); s += all(); } return s; } out += inside(); tune(1); out;";
				as_interpreted(what, program, first);
			});
			as_interpreted("two parallel loops of one call", "int work(int i) { return i * tune::drag + top + Mode::idle; } int all() { array<int> r; r.resize(64); int s = 0;\n"
				"for (int k = 1; k < 5; ++k) { parallel_for (int i = 0; i < 64; ++i) { r[i] = work(i) + Ball::size + (even ? 1 : 0); } for (int v : r) { s += v; } tune(k); s *= 2; parallel_for (int& v : r) { v = top; } for (int v : r) { s += v; } } return s; }\n"
				"string out = `${all()}`; tune(3); out + ` ${all()}`;", "");
		});

		test("a_parallel_body_reads_the_consts_as_they_stand", [this]() {
			const auto tune = [](const std::string& a_value) { return "namespace tune { const int drag = " + a_value + "; }\nconst int top = " + a_value + ";\nenum Mode { idle = " + a_value + " }\n0;"; };
			const std::string user = R"JAI(int work(int i) { return i * tune::drag + top + Mode::idle; }
int all() { array<int> r; r.resize(64); for (int i = 0; i < 64; ++i) { r[i] = i; } parallel_for (int& v : r) { v = work(v) + tune::drag + Mode::idle; } int s = 0; for (int v : r) { s += v; } return s; }
all();)JAI";
			agrees({ { "tune.jai", tune("1") }, { "user.jai", user }, { "tune.jai", tune("2") }, { "", "all();" } }, "0|2272|0|4544|", "a parallel body");
		});
	}
};

} // namespace jai::foundry::tests
using held_const_tests = jai::foundry::tests::held_const_tests;
FOUNDRY_REGISTER(held_const_tests)
