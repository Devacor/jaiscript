// A range-for's const reference takes an element of another type as a declaration's const reference takes such a value: converted,
// and held for the pass (docs/site/guide/05-control-flow.html "Range-for"). An element of the declared type is bound itself.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class range_for_const_reference_tests : public suite {
public:
	range_for_const_reference_tests() : suite("Range For Const References") {}

	static std::string run(const std::string& script, bool proofs = true, uint32_t miss_every = 0) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->type_proofs(proofs);
		if (miss_every != 0) { e->cells_miss_every(miss_every); }
		try { return e->execute(script).to_string(); }
		catch (const static_check_error& err) { return std::string(err.what()); }
		catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
	}

	// The script's value at the top level and in a function, with the checker's proofs and without, and under the lever where built
	void gives(const std::string& expected, const std::string& declarations, const std::string& body) {
		const std::string top = declarations + "\nstring out = \"\";\n" + body + "\nout;";
		const std::string in_function = declarations + "\nfunction drive() -> string {\nstring out = \"\";\n" + body + "\nreturn out;\n}\ndrive();";
		for (const std::string& script : {top, in_function}) {
			check_eq(expected, run(script), script);
			check_eq(expected, run(script, false), "no proofs: " + script);
			if (engine::miss_injection_available()) { check_eq(expected, run(script, true, 1), "miss 1: " + script); }
		}
	}

	void forge_tests() override {
		test("a_const_reference_converts_an_element_as_a_declaration_does", [this]() {
			// each loop's text beside what the declaration `const T& r = element;` gives for the same elements
			gives("float float same", "function declared(int i) -> string { const float& r = i; return reflect::type_of(r) + to_string(r); }",
			      "array<int> a = [1, 2]; string looped = \"\"; for (const float& x : a) { looped += reflect::type_of(x) + to_string(x); out += reflect::type_of(x) + \" \"; }\n"
			      "out += looped == declared(1) + declared(2) ? \"same\" : \"DIFFERS \" + looped;");
			gives("string string same", "function declared(char c) -> string { const string& r = c; return reflect::type_of(r) + r; }",
			      "array<char> cs = ['a', 'b']; string looped = \"\"; for (const string& s : cs) { looped += reflect::type_of(s) + s; out += reflect::type_of(s) + \" \"; }\n"
			      "out += looped == declared('a') + declared('b') ? \"same\" : \"DIFFERS \" + looped;");
			gives("float float same", "function declared(var v) -> string { const float& r = v; return reflect::type_of(r) + to_string(r); }",
			      "array<var> vs = [1, 2.5]; string looped = \"\"; for (const float& x : vs) { looped += reflect::type_of(x) + to_string(x); out += reflect::type_of(x) + \" \"; }\n"
			      "out += looped == declared(1) + declared(2.5) ? \"same\" : \"DIFFERS \" + looped;");
			// the converted element is the pass's own: the array keeps what it held
			gives("int int [1, 2]", "", "array<int> a = [1, 2]; for (const float& x : a) { out += reflect::type_of(a[0]) + \" \"; } out += to_string(a);");
		});

		test("an_element_of_the_declared_type_is_bound_itself", [this]() {
			gives("9.5 2.5 ", "", "array<float> fs = [1.5, 2.5]; for (const float& x : fs) { fs[0] = 9.5; out += to_string(x) + \" \"; fs[0] = 2.5; }");
			gives("Derived7 Derived7 ", "class Base { int v = 1; }\nclass Derived : Base { }",
			      "array<Derived> ds = [Derived(), Derived()]; for (const Base& b : ds) { ds[0].v = 7; ds[1].v = 7; out += reflect::type_of(b) + to_string(b.v) + \" \"; }");
			gives("a1b2", "", "map<string, int> m = {\"a\": 1, \"b\": 2}; for (const auto& [k, v] : m) { out += k + to_string(v); }");
		});

		test("what_no_declaration_takes_no_loop_takes", [this]() {
			for (const bool proofs : {true, false}) {
				check_true(run("array<int> a = [1]; string out = \"\"; for (float& x : a) { out += to_string(x); } out;", proofs).find("cannot bind 'int' to 'x' declared 'float&'") != std::string::npos, "a non-const reference binds its own type only");
				check_true(run("array<string> a = [\"s\"]; string out = \"\"; for (const float& x : a) { out += to_string(x); } out;", proofs).find("x") != std::string::npos, "a string converts to no float");
				check_eq(std::string("raised: Cannot initialize 'x' (declared float) with string"), run("array<var> a = [1, \"s\"]; string out = \"\"; for (const float& x : a) { out += to_string(x); } out;", proofs));
				check_eq(std::string("raised: Cannot initialize 'x' (declared float) with int"), run("array<var> a = [2.5, 1]; string out = \"\"; for (float& x : a) { out += to_string(x); } out;", proofs));
			}
		});
	}
};

}

using range_for_const_reference_tests = jai::foundry::tests::range_for_const_reference_tests;
FOUNDRY_REGISTER(range_for_const_reference_tests)
