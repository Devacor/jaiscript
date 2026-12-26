#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <string>

namespace jai::foundry::tests {

class override_passing_mode_tests : public suite {
public:
	override_passing_mode_tests() : suite("Override Passing Mode") {}

	static std::shared_ptr<engine> fresh() {
		auto e = make_engine();
		stdlib::register_all(*e);
		return e;
	}
	// the value, a load error ("load: ...") or a raise ("raise: ...")
	static std::string outcome(engine& e, const std::string& src) {
		try { return e.execute(src).to_string(); }
		catch (const static_check_error& ex) { return std::string("load: ") + ex.what(); }
		catch (const std::exception& ex) { return std::string("raise: ") + ex.what(); }
	}
	void expect_contains(const std::string& got, const std::string& text, const std::string& what) {
		check_true(got.find(text) != std::string::npos, what + ": expected \"" + text + "\", got: " + got);
	}

	void forge_tests() override {
		static const std::string base = "class Base { int m(int x) { return x + 1; } int c(const string& s) { return s.size(); } }\n";

		test("an_override_that_changes_a_parameters_passing_mode_is_a_load_error", [this]() {
			auto e = fresh();
			const std::string got = outcome(*e, base + "class Der : Base { int m(int& x) override { x = 101; return x; } }\nshared_ptr<Base> b = new Der(); int local = 1; b.m(local);");
			check_true(got.starts_with("load: static check failed"), "a load error: " + got);
			expect_contains(got, "override 'int m(int& x)' changes how 'x' is passed: 'Base' declares 'int m(int x)'; an override keeps each parameter's passing mode", "by value to by reference");
			expect_contains(outcome(*fresh(), base + "class Der : Base { int m(const int& x) override { return x; } }"),
			                "override 'int m(const int& x)' changes how 'x' is passed: 'Base' declares 'int m(int x)'", "by value to by const reference");
			expect_contains(outcome(*fresh(), base + "class Der : Base { int c(string s) override { return 0; } }"),
			                "override 'int c(string s)' changes how 's' is passed: 'Base' declares 'int c(const string& s)'", "by const reference to by value");
		});

		test("an_override_that_keeps_every_mode_loads", [this]() {
			check_eq(std::string("3 3"), outcome(*fresh(), base + "class Der : Base { int m(int x) override { return x + 2; } int c(const string& s) override { return s.size(); } }\n"
			                                                       "shared_ptr<Base> b = new Der(); to_string(b.m(1)) + \" \" + to_string(b.c(\"abc\"));"), "same modes");
			check_eq(std::string("7"), outcome(*fresh(), "class B { int m(int& x) { return x; } }\nclass D : B { int m(int& y) override { y = 7; return y; } }\nD d; int v = 1; d.m(v); v;"),
			         "a reference parameter under another name");
			check_eq(std::string("4"), outcome(*fresh(), "class B { int m(int& x) { x = 9; return x; } }\nclass D : B { int m(const int& x) override { return x + 3; } }\nD d; int v = 1; d.m(v);"),
			         "const is no part of a signature");
		});

		test("the_base_an_earlier_run_declared_is_judged_too", [this]() {
			auto e = fresh();
			check_eq(std::string("2"), outcome(*e, base + "Base b; b.m(1);"), "the base");
			expect_contains(outcome(*e, "class Der : Base { int m(int& x) override { return x; } }"),
			                "override 'int m(int& x)' changes how 'x' is passed: 'Base' declares 'int m(int x)'", "a later run's override");
		});

		test("a_warn_region_raises_it_where_the_class_is_declared", [this]() {
			expect_contains(outcome(*fresh(), "[[warn_mode]]; " + base + "class Der : Base { int m(int& x) override { return x; } }\n0;"),
			                "raise: Override 'int m(int& x)' changes how 'x' is passed: 'Base' declares 'int m(int x)'; an override keeps each parameter's passing mode",
			                "the class declaration");
		});
	}
};

}
using override_passing_mode_tests = jai::foundry::tests::override_passing_mode_tests;
FOUNDRY_REGISTER(override_passing_mode_tests)
