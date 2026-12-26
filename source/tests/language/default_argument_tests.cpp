#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include "../case_table.hpp"
#include <string>

namespace jai::foundry::tests {

// C++ [dcl.fct.default]: a default argument names no parameter, no capture and no local of the function around it
class default_argument_tests : public suite {
public:
	default_argument_tests() : suite("Default Arguments") {}

	static void check_refused(const std::vector<std::pair<std::string, std::string>>& cases) {
		for (const char* mode : {"", "[[warn_mode]]; "}) { check_outputs(cases, mode, true); }
	}

	void forge_tests() override {
		test("a_default_that_names_a_local_is_refused_in_every_mode", [this]() {
			const std::string z = "ERROR default value of 'b' names local 'z': a default cannot read a local of the surrounding function";
			check_refused({
				{"void t() { int z = 2; auto f = [z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [&z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [=](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; int f(int a, int b = z) { return a * 10 + b; } print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = function(int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = (int a, int b = z) => a * 10 + b; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, int b = 1 + z * 2) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, string b = `${z}`) { return b; }; print(f(1)); } t();", z},
				{"void t() { array<int> z = [2]; auto f = [](int a, int b = z[0]) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [z](int a, int& b = z) { b += 1; }; f(1); print(z); } t();", z},
				{"void t(int z) { auto f = [z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t(2);", z},
				{"void t() { auto [y, z] = [1, 2]; auto f = [z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { for (int z : [2]) { auto f = [z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } } t();", z},
				{"void t() { try { throw 2; } catch (z) { auto f = [z](int a, var b = z) { return b; }; print(f(1)); } } t();", z},
				{"class C { void t() { int z = 2; auto f = [this, z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } } C().t();", z},
				{"int z = 50; void t() { int z = 2; auto f = [z](int a, int b = z) { return a * 10 + b; }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto g = [&]() { auto f = [&](int a, int b = z) { return a * 10 + b; }; return f(1); }; print(g()); } t();", z},
				{"int z = 9; void t() { auto g = [z]() { auto f = [](int a, int b = z) { return a * 10 + b; }; return f(1); }; print(g()); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, function<int()> b = [z]() { return z; }) { return b(); }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, function<int()> b = [=]() { return z; }) { return b(); }; print(f(1)); } t();", z},
				{"void t() { int z = 2; auto f = [](int a, function<int()> b = () => z) { return b(); }; print(f(1)); } t();", z},
				{"void t() { static int z = 2; int f(int a, int b = z) { return a * 10 + b; } print(f(1)); } t();", z},   // nor does its body reach one
				{"void t() { int z = 2; auto f = [](function<int()> q = [](int b = z) { return b; }) { return q(); }; print(f()); } t();", z},
			});
			const std::string h = "ERROR default value of 'b' names local function 'h': a default cannot read a local of the surrounding function";
			check_refused({
				{"void t() { int h() { return 2; } int f(int a, int b = h()) { return a * 10 + b; } print(f(1)); } t();", h},
				{"void t() { int h() { return 2; } auto f = [](int a, int b = h()) { return a * 10 + b; }; print(f(1)); } t();", h},
				{"void t() { int h() { return 2; } auto f = [&](function<int()> b = h) { return b(); }; print(f()); } t();", h},
				{"void t() { int h() { return 2; } { auto g = [&]() { return [](int b = h()) { return b; }(); }; print(g()); } } t();", h},
				{"int h() { return 9; } void t() { int h() { return 2; } auto f = [](int b = h()) { return b; }; print(f()); } t();", h},
				{"class C { void t() { int h() { return 2; } auto f = [this](int b = h()) { return b; }; print(f()); } } C().t();", h},
			});
		});

		test("a_default_that_names_a_parameter_or_a_capture_is_refused_in_every_mode", [this]() {
			const std::string a = "ERROR default value of 'b' names parameter 'a': a default cannot read a parameter";
			const std::string w = "ERROR default value of 'b' names capture 'w': a default cannot read a capture";
			check_refused({
				{"int f(int a, int b = a * 2) { return b; } print(f(1));", a},
				{"int a = 7; int f(int a, int b = a) { return b; } print(f(1));", a},
				{"int f(int a, int c = 1, int b = c + a) { return b; } print(f(1));", "ERROR default value of 'b' names parameter 'c': a default cannot read a parameter"},
				{"int b = 7; int f(int b = b) { return b; } print(f());", "ERROR default value of 'b' names parameter 'b': a default cannot read a parameter"},
				{"class C { int a = 6; int f(int a, int b = a) { return b; } } print(C().f(1));", a},
				{"class C { int v = 0; C(int a, int b = a) { v = b; } } print(C(1).v);", a},
				{"void t() { int a = 2; auto f = [](int a, int b = a) { return b; }; print(f(1)); } t();", a},
				{"int f(int a, function<int()> b = [a]() { return a; }) { return b(); } print(f(1));", a},
				{"int f(int a, function<int()> b = () => a) { return b(); } print(f(1));", a},
				{"int f(int a, function<int()> q = [](int b = a) { return b; }) { return q(); } print(f(1));", a},
				{"auto f = [w = 3](int a, int b = w) { return b; }; print(f(1));", w},
				{"int w = 9; auto f = [w = 3](int a, int b = w) { return b; }; print(f(1));", w},
				{"void t() { auto f = [w = 3](int a, function<int()> b = [w]() { return w; }) { return b(); }; print(f(1)); } t();", w},
			});
		});

		test("a_default_reads_what_is_not_the_calls", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"int z = 7; void t() { auto f = [](int a, int b = z) { return a * 10 + b; }; print(f(1)); z = 8; print(f(1)); } t();", "17\n18"},
				{"int z = 7; void t() { int z = 2; auto f = [z](int a, int b = ::z) { return a * 10 + b + z; }; print(f(1)); } t();", "19"},
				{"namespace N { int z = 7; int f(int a, int b = z) { return a * 10 + b; } } void t() { int z = 2; auto f = [](int b = N::z) { return b; }; print(N::f(1) + f() + z); } t();", "26"},
				{"void t() { enum K { a, b, c } auto f = [](int a, int b = K::c) { return a * 10 + b; }; print(f(1)); int g(K k = K::b) { return k; } print(g()); } t();", "12\n1"},
				{"class C { int n = 3; static int s = 4; void t() { auto f = [this](int a, int b = n) { return a * 10 + b; }; auto g = [](int b = C::s) { return b; }; print(f(1) + g()); } } C().t();", "17"},
				{"class C { int a = 6; int f(int a, int b = this.a) { return a * 10 + b; } } print(C().f(1));", "16"},
				{"void t() { int z = 2; auto f = [](function<int(int)> b = [](int q) { int z = q; return z; }) { return b(5); }; print(f() + z); } t();", "7"},
				{"void t() { int z = 2; auto f = [](function<int(int)> b = [](int z) { return z; }) { return b(5); }; print(f() + z); } t();", "7"},
				{"void t() { int z = 2; auto f = [](var b = {z: 1}) { return b[\"z\"]; }; print(f() + z); } t();", "3"},
				{"void t() { int math = 3; auto f = [](int math, int b = math::abs(-4)) { return b; }; print(f(1) + math); } t();", "7"},
				{"void t() { { int z = 2; print(z); } auto f = [](int b = z) { return b; }; print(f()); } int z = 7; t();", "2\n7"},
				{"int h() { return 9; } void t() { { int h() { return 2; } print(h()); } auto f = [](int b = h()) { return b; }; print(f()); } t();", "2\n9"},
				{"int h() { return 9; } void t() { auto f = [](int b = ::h()) { return b; }; int h() { return 2; } print(f() + h()); } t();", "11"},
				{"void t() { auto f = [](function<int()> b = []() { int h() { return 2; } return h(); }) { return b(); }; print(f()); } t();", "2"},
				// a parameter declared after it is not yet in scope
				{"int b = 7; int f(int a = b, int b = 1) { return a * 10 + b; } print(f()); print(f(2)); print(f(2, 3));", "71\n21\n23"},
				{"void t() { auto f = [](int n = [](int m) { return m * 2; }(4)) { return n; }; print(f()); } t();", "8"},
			}, {}, true);
		});

		// C++ names a static local without capturing it, in a default as in the body
		test("a_lambdas_default_reads_a_static_local", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"void t() { static int z = 2; auto f = [](int a, int b = z) { return a * 10 + b; }; print(f(1)); z = 5; print(f(1)); } t();", "12\n15"},
				{"void t() { static int z = 2; auto f = [&](int a, int b = z) { return a * 10 + b; }; print(f(1)); z = 5; print(f(1)); } t();", "12\n15"},
				{"void t() { static int z = 2; auto f = [=](int a, int b = z) { return a * 10 + b; }; z = 5; print(f(1)); } t();", "15"},
				{"void t() { static int z = 2; auto f = [](int a, int b = z) { return a * 10 + b + z; }; print(f(1)); } t();", "14"},
				{"void t() { static int z = 2; auto f = [&](int a, int b = z) { z += 1; return a * 10 + b + z; }; print(f(1)); print(z); } t();", "15\n3"},
				{"void t() { static int z = 2; auto f = [](int& b = z) { b += 1; }; f(); f(); print(z); } t();", "4"},
				{"void t() { static int z = 2; auto f = [](function<int()> b = []() { return z; }) { return b(); }; print(f()); z = 5; print(f()); } t();", "2\n5"},
				{"void t() { static int z = 2; auto g = []() { auto f = [](int b = z) { return b; }; return f(); }; print(g()); z = 5; print(g()); } t();", "2\n5"},
				{"void t() { static int z = 2; auto g = []() { auto f = [](function<int()> q = [](int b = z) { return b; }) { return q(); }; return f(); }; print(g()); } t();", "2"},
				{"function<int()> t() { static int z = 2; z += 1; return [](int b = z) { return b; }; } auto f = t(); auto g = t(); print(f() + g());", "8"},
				{"coroutine void t() { static int z = 2; auto f = [](int a, int b = z) { return a * 10 + b; }; yield f(1); z = 5; yield f(1); } for (auto v : t()) { print(v); }", "12\n15"},
				{"class C { int k = 4; int m() { static int z = 2; auto f = [this](int a, int b = z) { return a * 10 + b + k; }; z = 5; return f(1); } } print(C().m());", "19"},
				{"void t() { static int z = 2; auto g = []() { auto f = [](int a, int b = z) { return a * 10 + b + z; }; return f(1); }; print(g()); z = 5; print(g()); } t();", "14\n20"},
				{"int run(function<int(int)> h) { return h(1); } void t() { static int z = 2; auto f = [](int a, int b = z) { return a * 10 + b; }; print(run(f)); z = 5; print(run(f)); } t();", "12\n15"},
			}, {}, true);
		});
	}
};

}
using default_argument_tests = jai::foundry::tests::default_argument_tests;
FOUNDRY_REGISTER(default_argument_tests)
