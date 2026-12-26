#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

#include <string>
#include <utility>
#include <vector>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A throw out of an operator, a conversion or a call an expression runs ends the statement there: the thrown value is what
// the catch receives, whatever the statement would have written keeps its value, and nothing reaches the script error
// handler. Every expected text is the site's rule (the right side before every part of the target), never a backend's output.
class operator_unwind_tests : public suite {
public:
	operator_unwind_tests() : suite("Operator Unwind") {}

	static constexpr const char* k_prelude = R"jai(
		string LOG = "";
		class Token { string name = ""; Token(string a) { name = a; } ~Token() { LOG += name; } }
		int deep(int o) { if (o > 0) { return deep(o - 1); } throw "deep"; }
		class C {
			int n = 7;
			C() {}
			C(int a) { n = a; }
			auto operator+(int o) { throw "boom"; }
			auto operator+(C o) { throw "boom2"; }
			auto operator-(int o) { return deep(o); }
			auto operator*(int o) { Token t = Token("t"); throw "star"; }
			auto operator/(int o) { array<int> xs; return xs[o]; }
			auto operator%(int o) { throw "mod"; }
			auto operator<(int o) { throw "less"; }
			auto operator==(int o) { throw "eq"; }
			auto operator-() { throw "neg"; }
			auto operator[](int i) { throw "index"; }
			auto operator()(int a) { throw "call"; }
		}
		class D { int k = 1; }
		class T { string to_string() { throw "ts"; } }
		class B { bool to_bool() { throw "tobool"; } }
		class P { int n = 7; P() {} P(int a) { n = a; } auto operator+=(int o) { throw "pluseq"; } auto operator++() { throw "inc"; } auto operator++(int) { throw "postinc"; } }
		class K { int n = 1; K() {} K(int a) { throw "conv"; } }
		class Q { int n = 0; Q(int a) { n = a; } bool operator<(Q o) { throw "qless"; } }
		class G {
			int x = 5;
			int y = 6;
			var items = [1, 2, 3];
			int _get_x() { throw "getx"; }
			void _set_y(int v) { throw "sety"; }
			var _get_items() { throw "getitems"; }
			int raw_y() { return y; }
		}
		class G2 { int z = 5; int _get_z() { return z; } void _set_z(int v) { throw "setz"; } int raw_z() { return z; } }
		class K2 { int n = 1; K2() {} K2(int a) { n = 50; throw "conv"; } ~K2() { LOG += `~${n};`; } }
		class HK2 { K2 k; }
		class SK2 { static K2 s; }
		int thrower(int i) { if (i == 1) { throw "T"; } return i + 10; }
		float fthrower(int i) { if (i == 1) { throw "T"; } return i + 0.5; }
		class TI { int to_int() { throw "ti"; } float to_float() { throw "tf"; } string to_string() { throw "ts"; } bool to_bool() { throw "tb"; } char to_char() { throw "tc"; } }
		class TN { int to_int() { return deep(3); } float to_float() { return deep(2) + 0.5; } string to_string() { return `${deep(1)}`; } }
		class TD { int n = 3; ~TD() { LOG += `~${n};`; } int to_int() { n = 4; throw "td"; } string to_string() { n = 4; throw "tds"; } }
		class HI { int n = 5; string s = "a"; bool b = false; float f = 1.5; char c = 'q'; }
		class SI { static int n = 5; static string s = "a"; static float f = 1.5; static bool b = false; }
		class CC { string n = ""; CC(string s) { n = s; } CC(const CC& o) { n = "half"; throw "copy"; } ~CC() { LOG += `~${n};`; } }
		class KM { Token t = Token("m"); int n = 1; KM() {} KM(int a) { n = 50; throw "conv"; } ~KM() { LOG += "~KM;"; } }
		class CB { string n = ""; CB(string s) { n = s; } CB(const CB& o) { if (o.n == "bad") { throw "copy"; } n = o.n + "'"; } ~CB() { LOG += `~${n};`; } }
		int boom() { throw "boom"; }
	)jai";

	// Each {code, expected} runs after the prelude as the runner's backend builds it, and with proofs off: expected is what it prints, or "ERROR <text>" for the error that leaves execute
	template<typename Cases>
	void expect_printed(const Cases& a_cases) {
		check_each(a_cases, [](const auto& c) {
			for (int variant = 0; variant < 2; ++variant) {
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				if (variant >= 1) { eng->type_proofs(false); }
				std::string reported;
				eng->set_script_error_handler([&reported](const std::string& text) { reported += text; });
				const char* label = variant == 0 ? "as built" : "proofs off";
				check_eq(std::string(c.second), printed_output(*eng, std::string(k_prelude) + c.first), label);
				check_eq(std::string(), reported, label);
			}
		});
	}

	// Each session gives one engine the prelude and then its inputs in turn, as a REPL does: {input, expected} is what the input
	// prints, or "ERROR <text>" for an error leaving execute whose message holds <text>; the three variants of expect_printed
	using session = std::vector<std::pair<const char*, const char*>>;
	void expect_sessions(const std::vector<session>& a_sessions) {
		std::string failures;
		for (const session& inputs : a_sessions) {
			for (int variant = 0; variant < 2; ++variant) {
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				if (variant >= 1) { eng->type_proofs(false); }
				std::string reported;
				eng->set_script_error_handler([&reported](const std::string& text) { reported += text; });
				const char* label = variant == 0 ? "as built" : "proofs off";
				printed_output(*eng, k_prelude);
				for (const auto& [code, expected] : inputs) {
					const std::string got = printed_output(*eng, code);
					const std::string want = expected;
					const bool error_case = want.rfind("ERROR ", 0) == 0;
					const bool ok = error_case ? got.rfind("ERROR ", 0) == 0 && got.find(want.substr(6)) != std::string::npos : got == want;
					if (!ok) { failures += std::string(inputs.front().first) + " ... " + code + " (" + label + ")\n  want: " + want + "\n  got: " + got + "\n"; }
				}
				if (!reported.empty()) { failures += std::string(inputs.front().first) + " (" + label + ")\n  reported: " + reported + "\n"; }
			}
		}
		check_true(failures.empty(), failures);
	}

	void forge_tests() override {
		test("a_throwing_operator_leaves_the_assigned_variable_untouched", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); try { e = e + 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { var e = C(5); try { e = e + 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(C e = C(5); try { e = e + 3; } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(var e = C(5); try { e = e + 3; } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(function f() { C e = C(5); C o = C(1); try { e = e + o; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom2 5"},
				{R"jai(function f() { C e = C(5); try { e = e + C(3); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom2 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e + 3; } catch (x) { print(x, " ", r); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); int r = 4; try { r = e + 3; } catch (x) { print(x, " ", r); } } f();)jai", "boom 4"},
				{R"jai(function f() { C e = C(5); D d; try { d = e + 3; } catch (x) { print(x, " ", d.k); } } f();)jai", "boom 1"},
				{R"jai(C e = C(5); D d; try { d = e + 3; } catch (x) { print(x, " ", d.k); })jai", "boom 1"},
				{R"jai(C e = C(5); var r = 5; try { r = e + 3; } catch (x) { print(x, " ", r); })jai", "boom 5"},
				{R"jai(function f() { C e = C(5); int i = 0; try { while (i < 3) { e = e + i; i += 1; } } catch (x) { print(x, " ", e.n, " ", i); } } f();)jai", "boom 5 0"},
				{R"jai(function f() { C e = C(5); try { for (int i = 0; i < 3; ++i) { e = e + i; } } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); int s = 0; for (int i = 0; i < 4; ++i) { try { s = e + i; } catch (x) { s += 1; } } print(s); } f();)jai", "4"},
			};
			expect_printed(cases);
		});

		test("a_throwing_operator_leaves_a_field_an_element_and_a_referent_untouched", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(class H { C c = C(5); void go() { try { c = c + 3; } catch (x) { print(x, " ", c.n); } } } H h; h.go();)jai", "boom 5"},
				{R"jai(class H { var c = C(5); void go() { try { c = c + 3; } catch (x) { print(x, " ", c.n); } } } H h; h.go();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); void go(C e) { try { c = e + 3; } catch (x) { print(x, " ", c.n); } } } H h; h.go(C(9));)jai", "boom 5"},
				{R"jai(function f() { array<C> a = [C(5)]; try { for (auto& e : a) { e = e + 3; } } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(array<C> a = [C(5)]; try { for (auto& e : a) { e = e + 3; } } catch (x) { print(x, " ", a[0].n); })jai", "boom 5"},
				{R"jai(function f() { var a = [C(5)]; try { for (auto& e : a) { e = e + 3; } } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); C& r = e; try { r = r + 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(void bump(C& r) { r = r + 3; } function f() { C e = C(5); try { bump(e); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); var g = [&]() { e = e + 3; }; try { g(); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { array<C> a = [C(5)]; try { a[0] = a[0] + 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { array<C> a = [C(5)]; C e = C(9); try { a[0] = e + 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { var a = [C(5)]; C e = C(9); int i = 0; try { a[i] = e + 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { map<string, C> m = {"k": C(5)}; C e = C(9); try { m["k"] = e + 3; } catch (x) { print(x, " ", m["k"].n); } } f();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); var v = C(5); } function f() { H h; C e = C(9); try { h.c = e + 3; } catch (x) { print(x, " ", h.c.n); } } f();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); var v = C(5); } function f() { H h; try { h.v = h.v + 3; } catch (x) { print(x, " ", h.v.n); } } f();)jai", "boom 5"},
				{R"jai(class S { static C s = C(5); } function f() { try { S::s = S::s + 3; } catch (x) { print(x, " ", S::s.n); } } f();)jai", "boom 5"},
				{R"jai(namespace ns { C v = C(5); } function f() { try { ns::v = ns::v + 3; } catch (x) { print(x, " ", ns::v.n); } } f();)jai", "boom 5"},
			};
			expect_printed(cases);
		});

		test("a_throwing_operator_declares_nothing", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); try { C r = e + 3; print("stored ", r.n); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { int r = e + 3; print("stored ", r); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { D r = e + 3; print("stored ", r.k); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { var r = e + 3; print("stored ", r); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { auto r = e - 3; print("stored ", r); } catch (x) { print(x, " ", e.n); } } f();)jai", "deep 5"},
				{R"jai(C e = C(5); try { C r = e + 3; print("stored ", r.n); } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(C e = C(5); try { int r = e + 3; print("stored ", r); } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { bool b = e == 3; print("stored ", b); } catch (x) { print(x); } } f();)jai", "eq"},
				{R"jai(function f() { C e = C(5); try { bool b = e < 3; print("stored ", b); } catch (x) { print(x); } } f();)jai", "less"},
				{R"jai(function f() { C e = C(5); try { var b = e == 3; print("stored ", b); } catch (x) { print(x); } } f();)jai", "eq"},
				{R"jai(function f() { T t; try { string s = "b" + t; print("stored ", s); } catch (x) { print(x); } } f();)jai", "ts"},
				{R"jai(function f() { T t; try { var s = "b" + t; print("stored ", s); } catch (x) { print(x); } } f();)jai", "ts"},
			};
			expect_printed(cases);
		});

		test("an_uncaught_operator_throw_is_the_error_that_leaves_execute", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); e = e + 3; } f();)jai", "ERROR boom"},
				{R"jai(C e = C(5); e = e + 3;)jai", "ERROR boom"},
				{R"jai(C e = C(5); D d; d = e + 3;)jai", "ERROR boom"},
				{R"jai(function f() { C e = C(5); C r = e + 3; } f();)jai", "ERROR boom"},
				{R"jai(C e = C(5); int r = e + 3;)jai", "ERROR boom"},
				{R"jai(function f() { C e = C(5); e += 3; } f();)jai", "ERROR boom"},
				{R"jai(function f() { array<C> a = [C(9)]; for (auto& e : a) { e = e + 3; } print(a[0].n); } f();)jai", "ERROR boom"},
			};
			expect_printed(cases);
		});

		// the operator's own locals and the try block's die before the catch runs, and a throw from a call the operator makes is the operator's
		test("a_throw_from_a_nested_call_and_past_a_destructor_reaches_the_catch", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); try { e = e - 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "deep 5"},
				{R"jai(C e = C(5); try { e = e - 3; } catch (x) { print(x, " ", e.n); })jai", "deep 5"},
				{R"jai(function f() { C e = C(5); try { e = e * 3; } catch (x) { print(x, " ", e.n, " ", LOG); } } f();)jai", "star 5 t"},
				{R"jai(function f() { C e = C(5); try { C r = e * 3; print("stored ", r.n); } catch (x) { print(x, " ", e.n, " ", LOG); } } f();)jai", "star 5 t"},
				{R"jai(function f() { C e = C(5); try { Token k = Token("k"); e = e + 3; } catch (x) { print(x, " ", e.n, " ", LOG); } } f();)jai", "boom 5 k"},
				{R"jai(function f() { C e = C(5); try { e = e % 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "mod 5"},
				{R"jai(function f() { C e = C(5); try { e *= 3; } catch (x) { print(x, " ", e.n, " ", LOG); } } f();)jai", "star 5 t"},
				{R"jai(function f() { C e = C(5); try { e -= 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "deep 5"},
			};
			expect_printed(cases);
		});

		// a comparison's or a text join's result is the right side too: no bool and no partial text is stored
		test("a_throwing_comparison_or_text_conversion_stores_nothing", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); bool b = true; try { b = e < 3; } catch (x) { print(x, " ", b); } } f();)jai", "less true"},
				{R"jai(function f() { C e = C(5); var b = 5; try { b = e < 3; } catch (x) { print(x, " ", b); } } f();)jai", "less 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { b = e == 3; } catch (x) { print(x, " ", b); } } f();)jai", "eq 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { b = e != 3; } catch (x) { print(x, " ", b); } } f();)jai", "eq 5"},
				{R"jai(function f() { C e = C(5); bool b = true; try { b = e == 3; } catch (x) { print(x, " ", b); } } f();)jai", "eq true"},
				{R"jai(C e = C(5); var b = 5; try { b = e == 3; } catch (x) { print(x, " ", b); })jai", "eq 5"},
				{R"jai(function f() { T t; string s = "a"; try { s = "b" + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; var s = "a"; try { s = "b" + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(T t; var s = "a"; try { s = "b" + t; } catch (x) { print(x, " ", s); })jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = s + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; var s = "a"; try { s = s + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = `${t}`; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = s + t + "c"; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = s + "c" + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = s + "c" + t + "d"; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; var s = "a"; try { s = s + "c" + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(T t; string s = "a"; try { s = s + "c" + t; } catch (x) { print(x, " ", s); })jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s = "x" + t + "c"; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s += "c" + t; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { T t; string s = "a"; try { s += "c" + t + "d"; } catch (x) { print(x, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { C e = C(5); string s = "a"; try { s = s + "c" + (e + 3); } catch (x) { print(x, " ", s); } } f();)jai", "boom a"},
				{R"jai(function f() { T t; try { print("a" + t + "c"); } catch (x) { print(x); } } f();)jai", "ts"},
				{R"jai(function f() { T t; try { print(t); } catch (x) { print(x); } } f();)jai", "ts"},
				{R"jai(function f() { B t; var b = 5; try { b = !t; } catch (x) { print(x, " ", b); } } f();)jai", "tobool 5"},
				{R"jai(function f() { B t; bool b = true; try { b = !t; } catch (x) { print(x, " ", b); } } f();)jai", "tobool true"},
				{R"jai(function f() { B t; var b = 5; try { if (t) { b = 6; } else { b = 7; } } catch (x) { print(x, " ", b); } } f();)jai", "tobool 5"},
				{R"jai(function f() { B t; var b = 5; try { b = t ? 6 : 7; } catch (x) { print(x, " ", b); } } f();)jai", "tobool 5"},
			};
			expect_printed(cases);
		});

		// an operand the expression reads through a throwing operator[] ends it before the operator it feeds runs
		test("a_throwing_operand_ends_the_expression_it_feeds", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e[0] + 3; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); int r = 5; try { r = 3 + e[0]; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); try { int r = e[0] + 3; print("stored ", r); } catch (x) { print(x); } } f();)jai", "index"},
				{R"jai(function f() { C e = C(5); int i = 0; var r = 5; try { r = e[i] * 2; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(C e = C(5); var r = 5; try { r = e[0] + 3; } catch (x) { print(x, " ", r); })jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { if (e[0] < 3) { r = 6; } r = 7; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { while (e[0] < 3) { r = 6; break; } r = 7; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; try { a[e[0] + 1] = 9; } catch (x) { print(x, " ", a); } } f();)jai", "index [1, 2]"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; var r = 5; try { r = a[e[0] + 1]; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; var r = 5; try { r = a[(e + 3) + 1]; } catch (x) { print(x, " ", r); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; try { a[e[0]] = 9; } catch (x) { print(x, " ", a); } } f();)jai", "index [1, 2]"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; try { a[e[0]] += 9; } catch (x) { print(x, " ", a); } } f();)jai", "index [1, 2]"},
				{R"jai(function f() { C e = C(5); int n = 2; try { n += e[0] + 1; } catch (x) { print(x, " ", n); } } f();)jai", "index 2"},
				{R"jai(function f() { C e = C(5); int n = 2; try { n += e[0]; } catch (x) { print(x, " ", n); } } f();)jai", "index 2"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e[0] + thrower(0); } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = math::abs(e[0]); } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = math::max(e[0], 1); } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = math::max(1, e[0]); } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = (-e[0]) * 2; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = -e[0]; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(class H { var v = 5; } function f() { C e = C(5); H h; try { h.v = e[0]; } catch (x) { print(x, " ", h.v); } } f();)jai", "index 5"},
				{R"jai(class H { var v = 5; } function f() { C e = C(5); H h; try { h.v = e[0] + 1; } catch (x) { print(x, " ", h.v); } } f();)jai", "index 5"},
				{R"jai(class H { int n = 5; } function f() { C e = C(5); array<H> hs = [H()]; try { hs[0].n = e[0] + 1; } catch (x) { print(x, " ", hs[0].n); } } f();)jai", "index 5"},
				{R"jai(function g() { C e = C(5); return e[0] + 1; } try { g(); } catch (x) { print(x); })jai", "index"},
				{R"jai(function take(a, int b) { return b; } function f() { C e = C(5); int r = 1; try { r = take(e[0], 2); } catch (x) { print(x, " ", r); } } f();)jai", "index 1"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e[0]; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); try { int r = e[0]; print("stored ", r); } catch (x) { print(x); } } f();)jai", "index"},
				{R"jai(function f() { var e = C(5); try { e[0] = 9; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); int i = 0; try { e[i] = 9; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(var e = C(5); try { e[0] = 9; } catch (x) { print(x, " ", e.n); })jai", "index 5"},
				{R"jai(function f() { var e = C(5); try { e[0] += 9; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); int i = 0; try { e[i] += 9; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); try { e[0]++; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); try { e[0].n = 9; } catch (x) { print(x, " ", e.n); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); var r = 5; try { r = e[0].n; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); var r = 5; try { r = e[0].n + 1; } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { var e = C(5); var a = [1]; try { a.push(e[0]); } catch (x) { print(x, " ", a.size()); } } f();)jai", "index 1"},
				{R"jai(function f() { var e = C(5); var r = 5; try { r = cast<int>(e[0]); } catch (x) { print(x, " ", r); } } f();)jai", "index 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e(1); } catch (x) { print(x, " ", r); } } f();)jai", "call 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = e(1) + 1; } catch (x) { print(x, " ", r); } } f();)jai", "call 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = (e + 3) + 1; } catch (x) { print(x, " ", r); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); var r = 5; try { r = 1 + (e + 3); } catch (x) { print(x, " ", r); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); C o = C(6); var r = 5; try { r = (e + 3) + (o + 4); } catch (x) { print(x, " ", r); } } f();)jai", "boom 5"},
				{R"jai(function f() { int r = 5; try { r = thrower(1) + 1; } catch (x) { print(x, " ", r); } } f();)jai", "T 5"},
				{R"jai(function f() { int r = 5; try { r = r + thrower(1); } catch (x) { print(x, " ", r); } } f();)jai", "T 5"},
				{R"jai(function f() { try { int r = thrower(1) + thrower(0); print("stored ", r); } catch (x) { print(x); } } f();)jai", "T"},
				{R"jai(function f() { array<int> a = [1, 2]; try { print(1, a[thrower(1)] + thrower(0)); } catch (x) { print(x); } } f();)jai", "T"},
				{R"jai(class M { int m() { throw "m"; } } function f() { M m; try { print([1, m.m() + thrower(0)]); } catch (x) { print(x); } } f();)jai", "m"},
				{R"jai([[warn_mode]]; class M { int n = 0; } function f() { var m = M(); try { print([1, m.missing + thrower(0)]); } catch (x) { print(x); } } f();)jai", "M has no member 'missing'"},
			};
			expect_printed(cases);
		});

		// `a op= b` without an in-place operator is `a = a op b` through the binary operator: its throw is the right side's
		test("a_compound_assignment_through_a_throwing_binary_operator_stores_nothing", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); try { e += 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { var e = C(5); try { e += 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(C e = C(5); try { e += 3; } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(var e = C(5); try { e += 3; } catch (x) { print(x, " ", e.n); })jai", "boom 5"},
				{R"jai(function f() { array<C> a = [C(5)]; try { a[0] += 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { var a = [C(5)]; try { a[0] += 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { map<string, C> m = {"k": C(5)}; try { m["k"] += 3; } catch (x) { print(x, " ", m["k"].n); } } f();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); var v = C(5); } function f() { H h; try { h.c += 3; } catch (x) { print(x, " ", h.c.n); } } f();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); var v = C(5); } function f() { H h; try { h.v += 3; } catch (x) { print(x, " ", h.v.n); } } f();)jai", "boom 5"},
				{R"jai(class H { C c = C(5); void go() { try { c += 3; } catch (x) { print(x, " ", c.n); } } } H h; h.go();)jai", "boom 5"},
				{R"jai(class H { var v = C(5); void go() { try { v += 3; } catch (x) { print(x, " ", v.n); } } } H h; h.go();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); C& r = e; try { r += 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(void bump(C& r) { r += 3; } function f() { C e = C(5); try { bump(e); } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { array<C> a = [C(5)]; try { for (auto& e : a) { e += 3; } } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(class S { static C s = C(5); } function f() { try { S::s += 3; } catch (x) { print(x, " ", S::s.n); } } f();)jai", "boom 5"},
				{R"jai(namespace ns { C v = C(5); } function f() { try { ns::v += 3; } catch (x) { print(x, " ", ns::v.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = (e += 3); } catch (x) { print(x, " ", r, " ", e.n); } } f();)jai", "boom 1 5"},
				{R"jai(function f() { C e = C(5); int n = 2; try { n += e + 3; } catch (x) { print(x, " ", n); } } f();)jai", "boom 2"},
			};
			expect_printed(cases);
		});

		// an in-place operator, an increment, a converting constructor and a builtin's comparison that throw
		test("a_throwing_in_place_operator_conversion_or_builtin_comparison_reaches_the_catch", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { P p = P(5); try { p += 3; } catch (x) { print(x, " ", p.n); } } f();)jai", "pluseq 5"},
				{R"jai(function f() { P p = P(5); try { ++p; } catch (x) { print(x, " ", p.n); } } f();)jai", "inc 5"},
				{R"jai(function f() { P p = P(5); try { p++; } catch (x) { print(x, " ", p.n); } } f();)jai", "postinc 5"},
				{R"jai(function f() { array<P> a = [P(5)]; try { a[0] += 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "pluseq 5"},
				{R"jai(function f() { K k; try { k = 3; } catch (x) { print(x, " ", k.n); } } f();)jai", "conv 1"},
				{R"jai(function f() { try { K k = 3; print("stored"); } catch (x) { print(x); } } f();)jai", "conv"},
				{R"jai(class HK { K k; } function f() { HK h; try { h.k = 3; } catch (x) { print(x, " ", h.k.n); } } f();)jai", "conv 1"},
				{R"jai(function g() -> K { return 3; } function f() { K k; try { k = g(); } catch (x) { print(x, " ", k.n); } } f();)jai", "conv 1"},
				{R"jai(function take(K k) { return 1; } function f() { int r = 0; try { r = take(3); } catch (x) { print(x, " ", r); } } f();)jai", "conv 0"},
				{R"jai(function f() { var a = [C(5)]; var r = 5; try { r = a.has(3); } catch (x) { print(x, " ", r); } } f();)jai", "eq 5"},
				{R"jai(function f() { var a = [Q(2), Q(1)]; try { a.sort(); } catch (x) { print(x, " ", a[0].n + a[1].n); } } f();)jai", "qless 3"},
			};
			expect_printed(cases);
		});

		// the statement forms whose consumer never sees the value of a throwing operand
		test("a_throwing_operator_ends_a_return_an_argument_a_condition_and_a_literal", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { C e = C(5); try { e = e / 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "Array index 3 out of bounds for array of size 0 5"},
				{R"jai(function g(C e) -> C { return e + 3; } try { g(C(5)); } catch (x) { print(x); })jai", "boom"},
				{R"jai(function g(e) { try { return e + 3; } catch (x) { return "caught " + x; } } print(g(C(5)));)jai", "caught boom"},
				{R"jai(function f() { C e = C(5); try { e = -e; } catch (x) { print(x, " ", e.n); } } f();)jai", "neg 5"},
				{R"jai(function f() { C e = C(5); string s = "a"; try { s = s + (e + 3); } catch (x) { print(x, " ", s); } } f();)jai", "boom a"},
				{R"jai(function f() { C e = C(5); string s = "a"; try { s = `${e + 3}`; } catch (x) { print(x, " ", s); } } f();)jai", "boom a"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = (e + 3) ?? 2; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function take(C a, int b) { return b; } function f() { C e = C(5); int r = 1; try { r = take(e + 3, 2); } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = [e + 3]; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = {"k": e + 3}; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); int r = 1; try { r = (e < 3) ? 2 : 3; } catch (x) { print(x, " ", r); } } f();)jai", "less 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = r > 0 ? e + 3 : 0; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = (e + 3).n; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = -(e + 3); } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { r = !(e == 3); } catch (x) { print(x, " ", r); } } f();)jai", "eq 1"},
				{R"jai(function f() { C e = C(5); var r = 1; try { for (auto x : e + 3) { r = 2; } } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); try { print(e + 3); } catch (x) { print(x); } } f();)jai", "boom"},
				{R"jai(class W { var v = 1; W(a) { v = a; } } function f() { C e = C(5); var r = 1; try { r = W(e + 3); } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(class F { var v = C(5) + 3; } function f() { var r = 1; try { r = F(); } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function g(C e) { return () => e + 3; } function f() { var r = 1; try { r = g(C(5))(); } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(coroutine int gen(C e) { yield 1; int r = e + 3; yield r; } function f() { int s = 0; try { for (int v : gen(C(5))) { s += v; } } catch (x) { print(x, " ", s); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); var b = 5; try { if (e == 3) { b = 6; } else { b = 7; } } catch (x) { print(x, " ", b); } } f();)jai", "eq 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { if (e == 3 && b == 5) { b = 6; } else { b = 7; } } catch (x) { print(x, " ", b); } } f();)jai", "eq 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { while (e < 3) { b = 6; break; } b = 7; } catch (x) { print(x, " ", b); } } f();)jai", "less 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { for (int i = 0; e < 3; ++i) { b = 6; } b = 7; } catch (x) { print(x, " ", b); } } f();)jai", "less 5"},
				{R"jai(function f() { C e = C(5); var b = 5; try { switch (e) { case 3: b = 6; break; default: b = 7; } } catch (x) { print(x, " ", b); } } f();)jai", "eq 5"},
			};
			expect_printed(cases);
		});

		// obj.x through _get_x and _set_x: a getter that throws ends the expression that reads it, a setter that throws stores nothing
		test("a_throwing_accessor_ends_the_read_the_store_and_the_compound_through_it", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { G g; var r = 5; try { r = g.x; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; var r = 5; try { r = g.x + 1; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; int r = 5; try { r = 1 + g.x; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; try { int r = g.x + 1; print("stored ", r); } catch (x) { print(x); } } f();)jai", "getx"},
				{R"jai(function f() { G g; var r = 5; try { if (g.x > 1) { r = 6; } r = 7; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; var r = 5; try { r = g.x == 5; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; var r = 5; try { r = -g.x; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; var r = 5; try { r = math::abs(g.x); } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; string s = "a"; try { s = `${g.x}`; } catch (x) { print(x, " ", s); } } f();)jai", "getx a"},
				{R"jai(function f() { G g; var a = [1]; try { a.push(g.x); } catch (x) { print(x, " ", a.size()); } } f();)jai", "getx 1"},
				{R"jai(function f() { G g; array<int> a = [1, 2, 3, 4, 5, 6]; try { a[g.x] = 9; } catch (x) { print(x, " ", a); } } f();)jai", "getx [1, 2, 3, 4, 5, 6]"},
				{R"jai(function f() { G g; array<int> a = [1, 2, 3, 4, 5, 6]; var r = 5; try { r = a[g.x]; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function h() { G g; return g.x + 1; } function f() { var r = 5; try { r = h(); } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; try { g.x += 1; } catch (x) { print(x); } } f();)jai", "getx"},
				{R"jai(function f() { G g; try { g.y = 9; } catch (x) { print(x, " ", g.raw_y()); } } f();)jai", "sety 6"},
				{R"jai(function f() { G g; try { g.y += 1; } catch (x) { print(x, " ", g.raw_y()); } } f();)jai", "sety 6"},
				{R"jai(function f() { G2 g; try { g.z = 7; } catch (x) { print(x, " ", g.raw_z()); } } f();)jai", "setz 5"},
				{R"jai(function f() { G2 g; try { g.z += 1; } catch (x) { print(x, " ", g.raw_z()); } } f();)jai", "setz 5"},
				{R"jai(function f() { G2 g; try { g.z++; } catch (x) { print(x, " ", g.raw_z()); } } f();)jai", "setz 5"},
				{R"jai(function f() { G2 g; var r = 5; try { r = (g.z = 7); } catch (x) { print(x, " ", r, " ", g.raw_z()); } } f();)jai", "setz 5 5"},
				{R"jai(function f() { G g; var r = 5; try { r = g.items[0]; } catch (x) { print(x, " ", r); } } f();)jai", "getitems 5"},
				{R"jai(function f() { G g; var r = 5; try { r = g.items[0] + 1; } catch (x) { print(x, " ", r); } } f();)jai", "getitems 5"},
				{R"jai(function f() { G g; try { g.items[0] = 9; } catch (x) { print(x); } } f();)jai", "getitems"},
				{R"jai(function f() { G g; try { g.items[0] += 9; } catch (x) { print(x); } } f();)jai", "getitems"},
				{R"jai(function f() { G g; try { g.items.push(4); } catch (x) { print(x); } } f();)jai", "getitems"},
				{R"jai(function f() { G g; var r = 5; try { for (auto v : g.items) { r = v; } } catch (x) { print(x, " ", r); } } f();)jai", "getitems 5"},
				{R"jai(function f() { G g; var o = [g]; var r = 5; try { r = o[0].x + 1; } catch (x) { print(x, " ", r); } } f();)jai", "getx 5"},
				{R"jai(function f() { G g; var o = [g]; try { o[0].y = 9; } catch (x) { print(x, " ", g.raw_y()); } } f();)jai", "sety 6"},
				{R"jai(G g; var r = 5; try { r = g.x + 1; } catch (x) { print(x, " ", r); })jai", "getx 5"},
				{R"jai(G g; try { g.y += 1; } catch (x) { print(x, " ", g.raw_y()); })jai", "sety 6"},
				{R"jai(function f() { G g; int s = 0; for (int i = 0; i < 3; ++i) { try { s = s + g.x; } catch (x) { s += 1; } } print(s); } f();)jai", "3"},
			};
			expect_printed(cases);
		});

		// the same right sides and operands under a handle, a reference cast, a text or map index and a member of another object
		test("a_throwing_operator_under_a_handle_a_cast_and_an_index_reaches_the_catch", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { shared_ptr<C> p = new C(5); var r = 1; try { r = p + 3; } catch (x) { print(x, " ", r, " ", p.n); } } f();)jai", "boom 1 5"},
				{R"jai(function f() { var p = new C(5); try { p = p + 3; } catch (x) { print(x, " ", p.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { array<shared_ptr<C>> a = [new C(5)]; try { a[0] += 3; } catch (x) { print(x, " ", a[0].n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { cast<C&>(e) += 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { C e = C(5); try { cast<C&>(e) = e + 3; } catch (x) { print(x, " ", e.n); } } f();)jai", "boom 5"},
				{R"jai(function f() { string s = "abc"; C e = C(5); try { s[e[0]] = 'z'; } catch (x) { print(x, " ", s); } } f();)jai", "index abc"},
				{R"jai(function f() { string s = "abc"; C e = C(5); var r = 'q'; try { r = s[e[0]]; } catch (x) { print(x, " ", r); } } f();)jai", "index q"},
				{R"jai(function f() { map<string, int> m = {"a": 1}; T t; var r = 5; try { r = m["a" + t]; } catch (x) { print(x, " ", r); } } f();)jai", "ts 5"},
				{R"jai(function f() { C e = C(5); var r = 1; try { var [a, b] = [e + 3, 2]; r = b; } catch (x) { print(x, " ", r); } } f();)jai", "boom 1"},
				{R"jai(function f() { C e = C(5); int r = 1; try { r += (e < 3) ? 1 : 2; } catch (x) { print(x, " ", r); } } f();)jai", "less 1"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; try { a[0] += e[0]; } catch (x) { print(x, " ", a); } } f();)jai", "index [1, 2]"},
				{R"jai(function f() { C e = C(5); array<int> a = [1, 2]; try { a[0] = a[1] + e[0]; } catch (x) { print(x, " ", a); } } f();)jai", "index [1, 2]"},
				{R"jai(class HH { int n = 5; } function f() { C e = C(5); HH h; try { h.n += e[0]; } catch (x) { print(x, " ", h.n); } } f();)jai", "index 5"},
				{R"jai(class HH { int n = 5; } function f() { C e = C(5); HH h; try { h.n = h.n + e[0]; } catch (x) { print(x, " ", h.n); } } f();)jai", "index 5"},
				{R"jai(class HH { int n = 5; void go(C e) { try { n += e[0]; } catch (x) { print(x, " ", n); } } } HH h; h.go(C(5));)jai", "index 5"},
				{R"jai(class HH { int n = 5; void go(C e) { try { n = n + e[0]; } catch (x) { print(x, " ", n); } } } HH h; h.go(C(5));)jai", "index 5"},
				{R"jai(function f() { C e = C(5); float r = 1.5; try { r = r * e[0]; } catch (x) { print(x, " ", r); } } f();)jai", "index 1.5"},
				{R"jai(function f() { C e = C(5); int r = 1; try { r = r << e[0]; } catch (x) { print(x, " ", r); } } f();)jai", "index 1"},
				{R"jai(function f() { C e = C(5); bool b = true; try { b = b && (e == 3); } catch (x) { print(x, " ", b); } } f();)jai", "eq true"},
				{R"jai(function f() { C e = C(5); var a = [1, 2]; try { a.push(e + 3); } catch (x) { print(x, " ", a.size()); } } f();)jai", "boom 2"},
				{R"jai(function f() { C e = C(5); array<C> a = [C(1)]; try { a[0] = e + 3; a.push(e + 3); } catch (x) { print(x, " ", a.size(), " ", a[0].n); } } f();)jai", "boom 1 1"},
			};
			expect_printed(cases);
		});

		// the site: "A constructor that throws leaves the assignment target with its old value"; K2(int) marks its object (n = 50) before
		// it throws, so a target that took the half-built object shows 50, and the half-built object's destructor body never runs
		test("a_throwing_converting_constructor_leaves_the_assignment_target_with_its_old_value", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { K2 k; k.n = 9; try { k = 3; } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv 9 []\n[~9;]"},
				{R"jai(K2 k; k.n = 9; try { k = 3; } catch (x) { print(x, " ", k.n, " [", LOG, "]"); })jai", "conv 9 []"},
				{R"jai(function f() { HK2 h; h.k.n = 9; try { h.k = 3; } catch (x) { print(x, " ", h.k.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(class M2 { K2 k; void go() { k.n = 9; try { k = 3; } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } } function f() { M2 m; m.go(); } f();)jai", "conv 9 []"},
				{R"jai(function f() { SK2::s.n = 9; try { SK2::s = 3; } catch (x) { print(x, " ", SK2::s.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(function f() { K2 k; k.n = 9; K2& r = k; try { r = 3; } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(void put(K2& r) { r = 3; } function f() { K2 k; k.n = 9; try { put(k); } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(function gk() -> K2 { return 3; } function f() { K2 k; k.n = 9; try { k = gk(); } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(function takek(K2 k) { return 1; } function f() { int r = 0; try { r = takek(3); } catch (x) { print(x, " ", r, " [", LOG, "]"); } } f();)jai", "conv 0 []"},
				{R"jai(function f() { K2 k; k.n = 9; try { k = K2(3); } catch (x) { print(x, " ", k.n, " [", LOG, "]"); } } f();)jai", "conv 9 []"},
				{R"jai(function f() { var r = 5; try { K2 k = 3; r = k.n; } catch (x) { print(x, " ", r, " [", LOG, "]"); } } f();)jai", "conv 5 []"},
			};
			expect_printed(cases);
		});

		// the site: "a converting constructor or a to_X() method runs ... one that throws shows its own error"; the conversion is the
		// right side's last step, so the catch gets what to_X() threw and the target keeps its value and its declared type
		test("a_throwing_to_x_conversion_leaves_the_assigned_variable_with_its_old_value", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { int x = 5; try { x = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(int x = 5; try { x = TI(); } catch (e) { print(e, " ", x); })jai", "ti 5"},
				{R"jai(int g = 5; function f() { try { g = TI(); } catch (e) { print(e, " ", g); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; var t = TI(); try { x = t; } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; bool c = true; try { x = c ? TI() : 3; } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; int y = 6; try { y = (x = TI()); } catch (e) { print(e, " ", x, " ", y); } } f();)jai", "ti 5 6"},
				{R"jai(function f() { int x = 5; var g = [&]() { x = TI(); }; try { g(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; var g = [&x]() { x = TI(); }; try { g(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { float x = 1.5; try { x = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "tf 1.5"},
				{R"jai(float x = 1.5; try { x = TI(); } catch (e) { print(e, " ", x); })jai", "tf 1.5"},
				{R"jai(function f() { string s = "a"; try { s = TI(); } catch (e) { print(e, " ", s); } } f();)jai", "ts a"},
				{R"jai(string s = "a"; try { s = TI(); } catch (e) { print(e, " ", s); })jai", "ts a"},
				{R"jai(function f() { char c = 'q'; try { c = TI(); } catch (e) { print(e, " ", c); } } f();)jai", "tc q"},
				{R"jai(function f() { bool b = false; try { b = TI(); } catch (e) { print(e, " ", b); } } f();)jai", "tb false"},
				{R"jai(function f() { bool b = true; try { b = TI(); } catch (e) { print(e, " ", b); } } f();)jai", "tb true"},
				{R"jai(bool b = false; try { b = TI(); } catch (e) { print(e, " ", b); })jai", "tb false"},
				{R"jai(function f() { bool b = false; var t = TI(); try { b = t; } catch (e) { print(e, " ", b); } } f();)jai", "tb false"},
				{R"jai(function f() { int x = 5; try { for (int i = 0; i < 2; ++i) { x = TI(); } } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; int s = 0; for (int i = 0; i < 3; ++i) { try { x = TI(); } catch (e) { s += 1; } } print(s, " ", x); } f();)jai", "3 5"},
				{R"jai(function f() { int x = 5; try { x = TI(); } catch (e) { x = true; } print(x); } f();)jai", "1"},
				{R"jai(int x = 5; try { x = TI(); } catch (e) { x = true; } print(x);)jai", "1"},
				{R"jai(coroutine int gen() { int x = 5; try { x = TI(); } catch (e) { yield x; } } function f() { for (int v : gen()) { print(v); } } f();)jai", "5"},
				{R"jai(function f() { utf8_string u = "a"; try { u = TI(); } catch (e) { print(e, " ", u); } } f();)jai", "ts a"},
				{R"jai(class A { A operator+(int o) { return this; } int to_int() { throw "ai"; } } function f() { int x = 5; var a = A(); try { x = a + 1; } catch (e) { print(e, " ", x); } } f();)jai", "ai 5"},
				{R"jai(function f() { int x = 5; x = TI(); } f();)jai", "ERROR ti"},
				{R"jai(int x = 5; x = TI();)jai", "ERROR ti"},
				{R"jai(string s = "a"; s = TI();)jai", "ERROR ts"},
			};
			expect_printed(cases);
		});

		test("a_throwing_to_x_conversion_leaves_a_field_a_static_and_a_namespace_variable_with_its_old_value", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { HI h; try { h.n = TI(); } catch (e) { print(e, " ", h.n); } } f();)jai", "ti 5"},
				{R"jai(HI h; try { h.n = TI(); } catch (e) { print(e, " ", h.n); })jai", "ti 5"},
				{R"jai(function f() { HI h; try { h.f = TI(); } catch (e) { print(e, " ", h.f); } } f();)jai", "tf 1.5"},
				{R"jai(function f() { HI h; try { h.s = TI(); } catch (e) { print(e, " ", h.s); } } f();)jai", "ts a"},
				{R"jai(function f() { HI h; try { h.b = TI(); } catch (e) { print(e, " ", h.b); } } f();)jai", "tb false"},
				{R"jai(function f() { HI h; try { h.c = TI(); } catch (e) { print(e, " ", h.c); } } f();)jai", "tc q"},
				{R"jai(function f() { HI h; var t = TI(); int s = 0; for (int i = 0; i < 3; ++i) { try { h.n = t; } catch (e) { s += h.n; } } print(s); } f();)jai", "15"},
				{R"jai(function f() { array<HI> hs = [HI()]; try { hs[0].n = TI(); } catch (e) { print(e, " ", hs[0].n); } } f();)jai", "ti 5"},
				{R"jai(function f() { var p = new HI(); try { p.n = TI(); } catch (e) { print(e, " ", p.n); } } f();)jai", "ti 5"},
				{R"jai(class O { HI inner; } function f() { O o; try { o.inner.n = TI(); } catch (e) { print(e, " ", o.inner.n); } } f();)jai", "ti 5"},
				{R"jai(class M { int n = 5; void go() { try { n = TI(); } catch (e) { print(e, " ", n); } } } M m; m.go();)jai", "ti 5"},
				{R"jai(class M { int n = 5; void go() { int s = 0; for (int i = 0; i < 3; ++i) { try { n = TI(); } catch (e) { s += n; } } print(s); } } function f() { M m; m.go(); } f();)jai", "15"},
				{R"jai(class M { int n = 5; void go() { try { this.n = TI(); } catch (e) { print(e, " ", n); } } } M m; m.go();)jai", "ti 5"},
				{R"jai(class M { string s = "a"; void go() { try { s = TI(); } catch (e) { print(e, " ", s); } } } M m; m.go();)jai", "ts a"},
				{R"jai(class M { bool b = false; void go() { try { b = TI(); } catch (e) { print(e, " ", b); } } } M m; m.go();)jai", "tb false"},
				{R"jai(class M { int n = 5; void go() { var g = [&]() { n = TI(); }; try { g(); } catch (e) { print(e, " ", n); } } } M m; m.go();)jai", "ti 5"},
				{R"jai(function f() { try { SI::n = TI(); } catch (e) { print(e, " ", SI::n); } } f();)jai", "ti 5"},
				{R"jai(function f() { try { SI::s = TI(); } catch (e) { print(e, " ", SI::s); } } f();)jai", "ts a"},
				{R"jai(function f() { try { SI::f = TI(); } catch (e) { print(e, " ", SI::f); } } f();)jai", "tf 1.5"},
				{R"jai(function f() { try { SI::b = TI(); } catch (e) { print(e, " ", SI::b); } } f();)jai", "tb false"},
				{R"jai(class M { static int k = 5; static void go() { try { k = TI(); } catch (e) { print(e, " ", k); } } } M::go();)jai", "ti 5"},
				{R"jai(class M { static int k = 5; void go() { try { k = TI(); } catch (e) { print(e, " ", k); } } } M m; m.go();)jai", "ti 5"},
				{R"jai(namespace nv { int n = 5; } function f() { try { nv::n = TI(); } catch (e) { print(e, " ", nv::n); } } f();)jai", "ti 5"},
				{R"jai(namespace nv { string s = "a"; } function f() { try { nv::s = TI(); } catch (e) { print(e, " ", nv::s); } } f();)jai", "ts a"},
				{R"jai(function f() { HI h; try { reflect::set(h, "n", TI()); } catch (e) { print(e, " ", h.n); } } f();)jai", "ti 5"},
				{R"jai(class A { A operator+(int o) { return this; } int to_int() { throw "ai"; } } function f() { HI h; var a = A(); try { h.n = a + 1; } catch (e) { print(e, " ", h.n); } } f();)jai", "ai 5"},
				{R"jai(function f() { HI h; h.n = TI(); } f();)jai", "ERROR ti"},
				{R"jai(SI::n = TI();)jai", "ERROR ti"},
			};
			expect_printed(cases);
		});

		// a store through a reference converts by the referent's declared type, or by the reference's own over a var
		test("a_throwing_to_x_conversion_leaves_a_referent_with_its_old_value", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { int x = 5; int& r = x; try { r = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(int x = 5; int& r = x; try { r = TI(); } catch (e) { print(e, " ", x); })jai", "ti 5"},
				{R"jai(void put(int& r) { r = TI(); } function f() { int x = 5; try { put(x); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; int& r = x; var t = TI(); try { r = t; } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int x = 5; try { cast<int&>(x) = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { float x = 1.5; float& r = x; try { r = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "tf 1.5"},
				{R"jai(function f() { string s = "a"; string& r = s; try { r = TI(); } catch (e) { print(e, " ", s); } } f();)jai", "ts a"},
				{R"jai(function f() { bool b = false; bool& r = b; try { r = TI(); } catch (e) { print(e, " ", b); } } f();)jai", "tb false"},
				{R"jai(function f() { HI h; int& r = h.n; try { r = TI(); } catch (e) { print(e, " ", h.n); } } f();)jai", "ti 5"},
				{R"jai(function f() { HI h; auto& r = h.n; try { r = TI(); } catch (e) { print(e, " ", h.n); } } f();)jai", "ti 5"},
				{R"jai(function f() { HI h; string& r = h.s; try { r = TI(); } catch (e) { print(e, " ", h.s); } } f();)jai", "ts a"},
				{R"jai(void put(int& r) { r = TI(); } function f() { HI h; try { put(h.n); } catch (e) { print(e, " ", h.n); } } f();)jai", "ti 5"},
				{R"jai(function f() { var x = 5; int& r = x; try { r = TI(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { var a = [5]; int& r = a[0]; try { r = TI(); } catch (e) { print(e, " ", a); } } f();)jai", "ti [5]"},
				{R"jai(function f() { var a = [5]; try { cast<int&>(a[0]) = TI(); } catch (e) { print(e, " ", a); } } f();)jai", "ti [5]"},
				{R"jai(function f() { int x = 5; int& r = x; r = TI(); } f();)jai", "ERROR ti"},
			};
			expect_printed(cases);
		});

		// the target is the typed slot it was: a second to_X() throws again, a value of another kind is refused with the slot's text
		// and a value the table converts is converted
		test("a_target_still_converts_and_still_refuses_after_a_to_x_conversion_threw", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { int x = 5; var bad = "str"; int n = 0; try { x = TI(); } catch (e) { n += 1; } try { x = TI(); } catch (e) { n += 1; } try { x = bad; } catch (e) { print(e); } print(n, " ", x); x = true; print(x); } f();)jai",
				 "Cannot assign string to 'x' (declared int)\n2 5\n1"},
				{R"jai(int x = 5; var bad = "str"; int n = 0; try { x = TI(); } catch (e) { n += 1; } try { x = TI(); } catch (e) { n += 1; } try { x = bad; } catch (e) { print(e); } print(n, " ", x); x = true; print(x);)jai",
				 "Cannot assign string to 'x' (declared int)\n2 5\n1"},
				{R"jai(int g = 5; function f() { var bad = "str"; int n = 0; try { g = TI(); } catch (e) { n += 1; } try { g = TI(); } catch (e) { n += 1; } try { g = bad; } catch (e) { print(e); } print(n, " ", g); g = true; print(g); } f();)jai",
				 "Cannot assign string to 'g' (declared int)\n2 5\n1"},
				{R"jai(function f() { int x = 5; var bad = "str"; int n = 0; var g = [&]() { x = TI(); }; try { g(); } catch (e) { n += 1; } try { g(); } catch (e) { n += 1; } try { x = bad; } catch (e) { print(e); } print(n, " ", x); x = true; print(x); } f();)jai",
				 "Cannot assign string to 'x' (declared int)\n2 5\n1"},
				{R"jai(function f() { float x = 1.5; var bad = "str"; int n = 0; try { x = TI(); } catch (e) { n += 1; } try { x = TI(); } catch (e) { n += 1; } try { x = bad; } catch (e) { print(e); } print(n, " ", x); x = 2; print(x); } f();)jai",
				 "Cannot assign string to 'x' (declared float)\n2 1.5\n2.0"},
				{R"jai(function f() { string s = "a"; var bad = 5; int n = 0; try { s = TI(); } catch (e) { n += 1; } try { s = TI(); } catch (e) { n += 1; } try { s = bad; } catch (e) { print(e); } print(n, " ", s); s = 'c'; print(s); } f();)jai",
				 "Cannot assign int to 's' (declared string)\n2 a\nc"},
				{R"jai(function f() { char c = 'q'; var bad = 5; int n = 0; try { c = TI(); } catch (e) { n += 1; } try { c = TI(); } catch (e) { n += 1; } try { c = bad; } catch (e) { print(e); } print(n, " ", c); c = "z"; print(c); } f();)jai",
				 "Cannot assign int to 'c' (declared char)\n2 q\nz"},
				{R"jai(function f() { bool b = false; var seven = 7; int n = 0; try { b = TI(); } catch (e) { n += 1; } try { b = TI(); } catch (e) { n += 1; } print(n, " ", b); b = seven; print(b); } f();)jai",
				 "2 false\ntrue"},
				{R"jai(function f() { HI h; var bad = "str"; int n = 0; try { h.n = TI(); } catch (e) { n += 1; } try { h.n = TI(); } catch (e) { n += 1; } try { h.n = bad; } catch (e) { print(e); } print(n, " ", h.n); h.n = true; print(h.n); } f();)jai",
				 "Cannot assign string to field 'n' of HI (declared int)\n2 5\n1"},
				{R"jai(function f() { HI h; var bad = 5; int n = 0; try { h.s = TI(); } catch (e) { n += 1; } try { h.s = TI(); } catch (e) { n += 1; } try { h.s = bad; } catch (e) { print(e); } print(n, " ", h.s); h.s = 'c'; print(h.s); } f();)jai",
				 "Cannot assign int to field 's' of HI (declared string)\n2 a\nc"},
				{R"jai(function f() { HI h; var seven = 7; int n = 0; try { h.b = TI(); } catch (e) { n += 1; } try { h.f = TI(); } catch (e) { n += 1; } print(n, " ", h.b, " ", h.f); h.b = seven; h.f = 2; print(h.b, " ", h.f); } f();)jai",
				 "2 false 1.5\ntrue 2.0"},
				{R"jai(class M { int n = 5; void go() { var bad = "str"; int k = 0; try { n = TI(); } catch (e) { k += 1; } try { n = TI(); } catch (e) { k += 1; } try { n = bad; } catch (e) { print(e); } print(k, " ", n); n = true; print(n); } } M m; m.go();)jai",
				 "Cannot assign string to field 'n' of M (declared int)\n2 5\n1"},
				{R"jai(class M { int n = 5; void go() { var bad = "str"; int k = 0; try { this.n = TI(); } catch (e) { k += 1; } try { this.n = TI(); } catch (e) { k += 1; } try { this.n = bad; } catch (e) { print(e); } print(k, " ", n); this.n = true; print(n); } } M m; m.go();)jai",
				 "Cannot assign string to field 'n' of M (declared int)\n2 5\n1"},
				{R"jai(function f() { var bad = "str"; int n = 0; try { SI::n = TI(); } catch (e) { n += 1; } try { SI::n = TI(); } catch (e) { n += 1; } try { SI::n = bad; } catch (e) { print(e); } print(n, " ", SI::n); SI::n = true; print(SI::n); } f();)jai",
				 "Cannot assign string to static 'n' of SI (declared int)\n2 5\n1"},
				{R"jai(class M { static int k = 5; static void go() { var bad = "str"; int n = 0; try { k = TI(); } catch (e) { n += 1; } try { k = TI(); } catch (e) { n += 1; } try { k = bad; } catch (e) { print(e); } print(n, " ", k); k = true; print(k); } } M::go();)jai",
				 "Cannot assign string to static 'k' of M (declared int)\n2 5\n1"},
				{R"jai(namespace nv { int n = 5; } function f() { var bad = "str"; int k = 0; try { nv::n = TI(); } catch (e) { k += 1; } try { nv::n = TI(); } catch (e) { k += 1; } try { nv::n = bad; } catch (e) { print(e); } print(k, " ", nv::n); nv::n = true; print(nv::n); } f();)jai",
				 "Cannot assign string to 'n' (declared int)\n2 5\n1"},
				{R"jai(function f() { int x = 5; int& r = x; var bad = "str"; int n = 0; try { r = TI(); } catch (e) { n += 1; } try { r = TI(); } catch (e) { n += 1; } try { r = bad; } catch (e) { print(e); } print(n, " ", x); r = true; print(x); x = true; print(x); } f();)jai",
				 "Cannot assign string to 'r' (declared int&)\n2 5\n1\n1"},
				{R"jai(void put(int& r, v) { r = v; } function f() { int x = 5; int n = 0; try { put(x, TI()); } catch (e) { n += 1; } try { put(x, TI()); } catch (e) { n += 1; } try { put(x, "str"); } catch (e) { print(e); } print(n, " ", x); put(x, true); print(x); } f();)jai",
				 "Cannot assign string to 'r' (declared int&)\n2 5\n1"},
				{R"jai(function f() { HI h; int& r = h.n; var bad = "str"; int n = 0; try { r = TI(); } catch (e) { n += 1; } try { r = TI(); } catch (e) { n += 1; } try { r = bad; } catch (e) { print(e); } print(n, " ", h.n); r = true; print(h.n); } f();)jai",
				 "Cannot assign string to field 'n' of HI (declared int)\n2 5\n1"},
				{R"jai(function f() { HI h; auto& r = h.n; var bad = "str"; int n = 0; try { r = TI(); } catch (e) { n += 1; } try { r = TI(); } catch (e) { n += 1; } try { r = bad; } catch (e) { print(e); } print(n, " ", h.n); r = true; print(h.n); } f();)jai",
				 "Cannot assign string to field 'n' of HI (declared int)\n2 5\n1"},
			};
			expect_printed(cases);
		});

		// to_X() that throws from a call it makes, and beside a destructor: TD marks its object (n = 4) before it throws, a temporary
		// source dies once before the catch runs and a named one at its scope's end
		test("a_to_x_conversion_that_throws_from_a_nested_call_or_beside_a_destructor_stores_nothing", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { int x = 5; try { x = TN(); } catch (e) { print(e, " ", x); } } f();)jai", "deep 5"},
				{R"jai(function f() { HI h; try { h.f = TN(); } catch (e) { print(e, " ", h.f); } } f();)jai", "deep 1.5"},
				{R"jai(function f() { string s = "a"; string& r = s; try { r = TN(); } catch (e) { print(e, " ", s); } } f();)jai", "deep a"},
				{R"jai(function f() { try { SI::n = TN(); } catch (e) { print(e, " ", SI::n); } } f();)jai", "deep 5"},
				{R"jai(function f() { int x = 5; try { x = TD(); } catch (e) { print(e, " ", x, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "td 5 [~4;]\n[~4;]"},
				{R"jai(function f() { int x = 5; TD t; try { x = t; } catch (e) { print(e, " ", x, " ", t.n, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "td 5 4 []\n[~4;]"},
				{R"jai(int x = 5; try { x = TD(); } catch (e) { print(e, " ", x, " [", LOG, "]"); } print("[", LOG, "]");)jai", "td 5 [~4;]\n[~4;]"},
				{R"jai(function f() { HI h; try { h.s = TD(); } catch (e) { print(e, " ", h.s, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "tds a [~4;]\n[~4;]"},
				{R"jai(function f() { HI h; TD t; try { h.n = t; } catch (e) { print(e, " ", h.n, " ", t.n, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "td 5 4 []\n[~4;]"},
				{R"jai(function f() { try { SI::n = TD(); } catch (e) { print(e, " ", SI::n, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "td 5 [~4;]\n[~4;]"},
				{R"jai(class M { int n = 5; void go() { try { n = TD(); } catch (e) { print(e, " ", n, " [", LOG, "]"); } } } function f() { M m; m.go(); } f(); print("[", LOG, "]");)jai", "td 5 [~4;]\n[~4;]"},
			};
			expect_printed(cases);
		});

		// the boundaries whose slot dies with the throw, and the element boundary, which runs no to_X()
		test("a_throwing_to_x_conversion_ends_a_declaration_a_parameter_a_return_and_a_loop_variable", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { var r = 5; try { int x = TI(); r = x; } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(var r = 5; try { int x = TI(); r = x; } catch (e) { print(e, " ", r); })jai", "ti 5"},
				{R"jai(function f() { var r = 5; try { bool x = TI(); r = x; } catch (e) { print(e, " ", r); } } f();)jai", "tb 5"},
				{R"jai(function f() { var r = 5; try { string x = TI(); r = x; } catch (e) { print(e, " ", r); } } f();)jai", "ts 5"},
				{R"jai(int x = TI(); print("declared");)jai", "ERROR ti"},
				{R"jai(function gi() -> int { return TI(); } function f() { int x = 5; try { x = gi(); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function gb() -> bool { return TI(); } function f() { var r = 5; try { r = gb(); } catch (e) { print(e, " ", r); } } f();)jai", "tb 5"},
				{R"jai(class W { int get() { return TI(); } } function f() { W w; int r = 5; try { r = w.get(); } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(function takei(int k) { return k; } function f() { int x = 5; try { x = takei(TI()); } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function takeb(bool k) { return k; } function f() { var r = 5; try { r = takeb(TI()); } catch (e) { print(e, " ", r); } } f();)jai", "tb 5"},
				{R"jai(class W { int n = 5; W(int a) { n = a; } } function f() { var r = 5; try { W w = W(TI()); r = w.n; } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(class W { int n = 5; void set(int a) { n = a; } } function f() { W w; try { w.set(TI()); } catch (e) { print(e, " ", w.n); } } f();)jai", "ti 5"},
				{R"jai(function f() { var g = (int a) => a + 1; int r = 5; try { r = g(TI()); } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(function d(int a = TI()) { return a; } function f() { int r = 5; try { r = d(); } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(class W { int y = 6; void _set_y(int v) { y = v; } int raw_y() { return y; } } function f() { W g; try { g.y = TI(); } catch (e) { print(e, " ", g.raw_y()); } } f();)jai", "ti 6"},
				{R"jai(coroutine int gen() { yield 1; yield TI(); yield 3; } function f() { int s = 0; try { for (int v : gen()) { s += v; } } catch (e) { print(e, " ", s); } } f();)jai", "ti 1"},
				{R"jai(function f() { var a = [TI()]; var r = 5; try { for (int x : a) { r = 6; } } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(function f() { var a = [TI()]; var r = 5; try { for (bool x : a) { r = 6; } } catch (e) { print(e, " ", r); } } f();)jai", "tb 5"},
				{R"jai(function f() { var a = [TI()]; var r = 5; try { for (string x : a) { r = 6; } } catch (e) { print(e, " ", r); } } f();)jai", "ts 5"},
				{R"jai(function f() { int r = 5; try { r = cast<int>(TI()); } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(function f() { var r = 5; try { r = cast<bool>(TI()); } catch (e) { print(e, " ", r); } } f();)jai", "tb 5"},
				{R"jai(function f() { var r = 5; try { r = cast<string>(TI()); } catch (e) { print(e, " ", r); } } f();)jai", "ts 5"},
				{R"jai(function f() { var r = 5; try { HI h = HI{TI(), "a", false, 1.5, 'q'}; r = h.n; } catch (e) { print(e, " ", r); } } f();)jai", "ti 5"},
				{R"jai(class L { static int k = TI(); } print("declared");)jai", "ERROR ti"},
				{R"jai(namespace nq { int v = TI(); } print("declared");)jai", "ERROR ti"},
				{R"jai(function f() { array<int> a = [5]; var t = TI(); try { a[0] = t; } catch (e) { print(e, " ", a); } } f();)jai", "Cannot assign 'TI' to element of type 'int' [5]"},
				{R"jai(function f() { array<int> a = [5]; int& r = a[0]; var t = TI(); try { r = t; } catch (e) { print(e, " ", a); } } f();)jai", "Cannot assign 'TI' to element of type 'int' [5]"},
				{R"jai(function f() { map<string, int> m = {"k": 5}; var t = TI(); try { m["k"] = t; } catch (e) { print(e, " ", m["k"]); } } f();)jai", "Cannot assign 'TI' to element of type 'int' 5"},
				{R"jai(function f() { array<int> a = [5]; var t = TI(); try { a.push(t); } catch (e) { print(e, " ", a); } } f();)jai", "Cannot push 'TI' to array<int> [5]"},
			};
			expect_printed(cases);
		});

		// a declaration whose initializer or conversion throws declares nothing: the next input finds no such name, a name the
		// program held keeps its variable, and no destructor body runs for the object that was never declared
		test("a_declaration_whose_conversion_throws_declares_nothing_at_program_scope", [this]() {
			expect_sessions({
				{{"K2 k = 3;", "ERROR conv"}, {"print(k.n);", "ERROR use of undeclared identifier 'k'"}, {"print(\"[\", LOG, \"]\");", "[]"}, {"int k = 4; print(k);", "4"}},
				{{"const K2 k = 3;", "ERROR conv"}, {"print(k.n);", "ERROR use of undeclared identifier 'k'"}},
				{{"const K2& k = 3;", "ERROR conv"}, {"print(k.n);", "ERROR use of undeclared identifier 'k'"}},
				{{"KM k = 3;", "ERROR conv"}, {"print(k.n);", "ERROR use of undeclared identifier 'k'"}, {"print(\"[\", LOG, \"]\");", "[m]"}},
				{{"int x = TI();", "ERROR ti"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}},
				{{"float x = TI();", "ERROR tf"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}},
				{{"string x = TI();", "ERROR ts"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}},
				{{"bool x = TI();", "ERROR tb"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}},
				{{"char x = TI();", "ERROR tc"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}},
				{{"var t = TI();", ""}, {"int x = t;", "ERROR ti"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}, {"string s = t;", "ERROR ts"}, {"print(s);", "ERROR use of undeclared identifier 's'"}},
				{{"CC a = CC(\"a\");", ""}, {"CC b = a;", "ERROR copy"}, {"print(b.n);", "ERROR use of undeclared identifier 'b'"}, {"auto c = a;", "ERROR copy"},
				 {"print(c.n);", "ERROR use of undeclared identifier 'c'"}, {"var d = a;", "ERROR copy"}, {"print(d.n);", "ERROR use of undeclared identifier 'd'"},
				 {"print(a.n, \" [\", LOG, \"]\");", "a []"}},
				{{"int x = boom();", "ERROR boom"}, {"print(x);", "ERROR use of undeclared identifier 'x'"}, {"auto y = boom();", "ERROR boom"},
				 {"print(y);", "ERROR use of undeclared identifier 'y'"}, {"var z = boom();", "ERROR boom"}, {"print(z);", "ERROR use of undeclared identifier 'z'"},
				 {"K2 k = K2(3);", "ERROR conv"}, {"print(k.n);", "ERROR use of undeclared identifier 'k'"}, {"shared_ptr<K2> p = new K2(3);", "ERROR conv"},
				 {"print(p.n);", "ERROR use of undeclared identifier 'p'"}, {"print(\"[\", LOG, \"]\");", "[]"}},
				{{"int x = 5;", ""}, {"int x = TI();", "ERROR ti"}, {"print(x);", "5"}, {"string x = TI();", "ERROR ts"}, {"x = 6; print(x);", "6"}, {"K2 x = 3;", "ERROR conv"},
				 {"x += 1; print(x);", "7"}},
				{{"K2 k; k.n = 9;", ""}, {"K2 k = 3;", "ERROR conv"}, {"print(k.n, \" [\", LOG, \"]\");", "9 []"}},
				{{"inline int q = TI();", "ERROR ti"}, {"print(q);", "ERROR use of undeclared identifier 'q'"}, {"inline int q = 7; print(q);", "7"}},
				{{"namespace nq { int v = TI(); int w = 4; }", "ERROR ti"}, {"print(nq::v);", "ERROR no member 'v' in namespace 'nq'"}, {"namespace nq { K2 k = 3; }", "ERROR conv"},
				 {"print(nq::k.n);", "ERROR no member 'k' in namespace 'nq'"}, {"namespace nq { int v = 8; } print(nq::v);", "8"}},
				{{"namespace nq { int v = 5; }", ""}, {"namespace nq { int v = TI(); }", "ERROR ti"}, {"print(nq::v);", "5"}},
				{{"var parts = [CB(\"good\"), CB(\"bad\")];", ""}, {"var [a, b] = parts;", "ERROR copy"}, {"print(a.n);", "ERROR use of undeclared identifier 'a'"},
				 {"print(b);", "ERROR use of undeclared identifier 'b'"}, {"print(\"[\", LOG, \"]\");", "[~good';]"}, {"int a = 4;", ""}, {"auto [a, b] = parts;", "ERROR copy"}, {"print(a);", "4"}},
			});
		});

		// in a function the scope dies with the throw: the half-built object's finished members die at the throw, before any
		// local declared ahead of it, its own destructor body never runs, and nothing more dies when the frame ends
		test("a_declaration_whose_conversion_throws_in_a_function_destroys_only_what_finished", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function f() { var r = 5; try { K2 k = 3; r = k.n; } catch (x) { print(x, " ", r, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv 5 []\n[]"},
				{R"jai(function f() { try { KM k = 3; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv [m]\n[m]"},
				{R"jai(function f() { for (int i = 0; i < 2; ++i) { try { KM k; k.n = i; if (i == 1) { KM j = 3; } } catch (e) { print(e, " [", LOG, "]"); } } } f(); print("[", LOG, "]");)jai", "conv [~KM;mm~KM;m]\n[~KM;mm~KM;m]"},
				{R"jai(function f() { CC a = CC("a"); try { CC b = a; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "copy []\n[~a;]"},
				{R"jai(function f() { CC a = CC("a"); try { auto b = a; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "copy []\n[~a;]"},
				{R"jai(function f() { int x = 5; try { if (x == 5) { int x = TI(); print("made"); } } catch (e) { print(e, " ", x); } } f();)jai", "ti 5"},
				{R"jai(function f() { int s = 0; for (int i = 0; i < 3; ++i) { try { K2 k = i; s += 1; } catch (e) { s += 10; } } print(s, " [", LOG, "]"); } f();)jai", "30 []"},
				{R"jai(coroutine int gen() { try { K2 k = 3; yield 1; } catch (e) { yield 2; } yield 3; } function f() { int s = 0; for (int v : gen()) { s = s * 10 + v; } print(s, " [", LOG, "]"); } f();)jai", "23 []"},
				{R"jai(try { K2 k = 3; print("made"); } catch (e) { print(e, " [", LOG, "]"); })jai", "conv []"},
				{R"jai(function f() { var parts = [CB("good"), CB("fine"), CB("bad")]; try { var [a, b, c] = parts; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "copy [~fine';~good';]"},
			};
			expect_printed(cases);
		});

		// a static's initializer runs where its class is declared: its throw is the declaration's, whatever type the static declares
		test("a_throwing_static_initializer_ends_the_class_declaration", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(class S { static C s = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(C make() { throw "made"; } class L { static C s = make(); } print("declared");)jai", "ERROR made"},
				{R"jai(class S { static const C s = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(enum E { a = 1 } class S { static E e = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(class S { static var s = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(class S { static int k = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(namespace ns { C v = C(5) + 3; } print("declared");)jai", "ERROR boom"},
				{R"jai(namespace ns { var w = C(5) + 3; } print("declared");)jai", "ERROR boom"},
			};
			expect_printed(cases);
		});

		// a field initializer's value lands as a declaration's does: a to_X() or a converting constructor that throws there ends the
		// construction as a throw out of the initializer does: the fields above are destroyed, no later initializer, constructor
		// body or destructor of the object runs
		test("a_throwing_conversion_in_a_field_initializer_ends_the_construction", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { int n = TI(); int m = noisy(); ~W() { LOG += "~W;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "ti []\n[]"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { Token t = Token("t"); int n = TI(); int m = noisy(); W() { LOG += "body;"; } ~W() { LOG += "~W;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "ti [t]\n[t]"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { K2 k = 3; int m = noisy(); ~W() { LOG += "~W;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv []\n[]"},
				{R"jai(class W { K2 k = 3; int m = 4; ~W() { LOG += "~W;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv []\n[]"},
				{R"jai(class Loud { int n = 0; Loud(int a) { n = a; LOG += "loud;"; } } class W { K2 a = 3; Loud b = 4; W() { LOG += "body;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f(); print("[", LOG, "]");)jai", "conv []\n[]"},
				{R"jai(class W { string s = TI(); } function f() { try { W w; print("made"); } catch (e) { print(e); } } f();)jai", "ts"},
				{R"jai(class W { bool b = TI(); } function f() { try { W w; print("made"); } catch (e) { print(e); } } f();)jai", "tb"},
				{R"jai(class W { float x = TN(); } function f() { try { W w; print("made"); } catch (e) { print(e); } } f();)jai", "deep"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { int a = 1; int n = TI(); int m = noisy(); } function f() { try { W w{5}; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "ti []"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { int n = TI(); int m = noisy(); } function f() { try { var w = from_json<W>("{}"); print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "ti []"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { int n = TI(); int m = noisy(); } function f() { try { var w = new W(); print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "ti []"},
				{R"jai(int noisy() { LOG += "noisy;"; return 7; } class W { int n = 1; int m = noisy(); W() : n(TI()) { LOG += "body;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "ti []"},
				{R"jai(class Base { int n = TI(); } class W : Base { int m = 2; W() { LOG += "body;"; } } function f() { try { W w; print("made"); } catch (e) { print(e, " [", LOG, "]"); } } f();)jai", "ti []"},
				{R"jai(class W { int n = TI(); } W w; print("made");)jai", "ERROR ti"},
			};
			expect_printed(cases);
		});

		// a call that throws inside a counted loop leaves the loop's typed locals as the last finished statement wrote them
		test("a_throwing_call_in_a_counted_loop_leaves_its_locals_as_written", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{R"jai(function g() { int s = 0; try { for (int i = 0; i < 4; ++i) { s = s + thrower(i); } } catch (x) { print(x, " ", s); } } g();)jai", "T 10"},
				{R"jai(function g() { int s = 0; try { for (int i = 0; i < 4; ++i) { s += thrower(i); } } catch (x) { print(x, " ", s); } } g();)jai", "T 10"},
				{R"jai(function g() { int s = 0; try { for (int i = 0; i < 4; ++i) { int t = thrower(i) + s; s = t; } } catch (x) { print(x, " ", s); } } g();)jai", "T 10"},
				{R"jai(function g() { array<int> a = [1, 2, 3, 4]; try { for (int i = 0; i < 4; ++i) { a[i] = thrower(i); } } catch (x) { print(x, " ", a); } } g();)jai", "T [10, 2, 3, 4]"},
				{R"jai(function g() { array<int> a = [1, 2, 3, 4]; try { for (int i = 0; i < 4; ++i) { a[i] = a[i] + thrower(i); } } catch (x) { print(x, " ", a); } } g();)jai", "T [11, 2, 3, 4]"},
				{R"jai(function g() { array<int> a = [1, 2, 3, 4]; try { for (int i = 0; i < 4; ++i) { a[i] += thrower(i); } } catch (x) { print(x, " ", a); } } g();)jai", "T [11, 2, 3, 4]"},
				{R"jai(function g() { float s = 0.5; try { for (int i = 0; i < 4; ++i) { s = s * fthrower(i); } } catch (x) { print(x, " ", s); } } g();)jai", "T 0.25"},
				{R"jai(function g() { int s = 0; try { int i = 0; while (i < 4) { s = thrower(i); i += 1; } } catch (x) { print(x, " ", s); } } g();)jai", "T 10"},
				{R"jai(function g() { var s = 0; try { for (int i = 0; i < 4; ++i) { s = thrower(i); } } catch (x) { print(x, " ", s); } } g();)jai", "T 10"},
				{R"jai(function g() { int s = 0; try { for (int i = 0; i < 4; ++i) { s = thrower(i) < 5 ? 1 : 2; } } catch (x) { print(x, " ", s); } } g();)jai", "T 2"},
				{R"jai(function g() { int s = 0; for (int i = 0; i < 4; ++i) { try { s = s + thrower(i); } catch (x) { s += 100; } } print(s); } g();)jai", "135"},
				{R"jai(function g() { C e = C(5); int s = 0; for (int i = 0; i < 4; ++i) { try { s = s + (e + i); } catch (x) { s += 1; } } print(s); } g();)jai", "4"},
				{R"jai(class Acc { int total = 0; void run() { try { for (int i = 0; i < 4; ++i) { total = total + thrower(i); } } catch (x) { print(x, " ", total); } } } Acc a; a.run();)jai", "T 10"},
				{R"jai(class Acc { int total = 0; void run() { try { for (int i = 0; i < 4; ++i) { total += thrower(i); } } catch (x) { print(x, " ", total); } } } Acc a; a.run();)jai", "T 10"},
			};
			expect_printed(cases);
		});
	}
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::operator_unwind_tests)
