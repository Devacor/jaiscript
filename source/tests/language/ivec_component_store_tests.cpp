#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <string>

namespace jai::foundry::tests {

// An ivec component is an int slot: a float store is a load error where the checker sees it and a raise through a var; cast<int> converts
class ivec_component_store_tests : public suite {
public:
	ivec_component_store_tests() : suite("Ivec Component Stores") {}

	static std::string outcome(const std::string& src) {
		auto e = make_engine();
		stdlib::register_all(*e);
		try { return e->execute(src).to_string(); }
		catch (const static_check_error& ex) { return std::string("load: ") + ex.what(); }
		catch (const std::exception& ex) { return std::string("raise: ") + ex.what(); }
	}
	void expect_load_error(const std::string& src, const std::string& text, const std::string& what) {
		const std::string got = outcome(src);
		check_true(got.starts_with("load: static check failed") && got.find(text) != std::string::npos, what + ": expected a load error with \"" + text + "\", got: " + got);
	}

	void forge_tests() override {
		test("a_float_into_an_ivec_component_is_a_load_error", [this]() {
			expect_load_error("math::ivec2 q; q.x = 1.5; q;", "cannot assign 'float' to component 'x' of 'math::ivec2' declared 'int': cast<int>(x) truncates toward zero", "a store");
			expect_load_error("math::ivec3 q; float f = 2.5; q.depth = f; q;", "cannot assign 'float' to component 'depth' of 'math::ivec3' declared 'int'", "a float variable");
			expect_load_error("math::ivec2 q; q.y += 0.5; q;", "cannot assign 'float' to component 'y' of 'math::ivec2' declared 'int'", "a compound");
			expect_load_error("class H { math::ivec2 cell; } H h; h.cell.x = 1.5; h;", "cannot assign 'float' to component 'x' of 'math::ivec2' declared 'int'", "a field's component");
		});

		test("a_float_reaching_an_ivec_component_through_a_var_raises", [this]() {
			const std::string text = "raise: Cannot store a float in a math::ivec2 component: cast<int>(x) truncates toward zero";
			check_eq(text, outcome("math::ivec2 q; var v = 2.5; q.x = v; q;"), "a var value");
			check_eq(text, outcome("var q = math::ivec2(1, 2); q.x = 1.5; q;"), "a var receiver");
			check_eq(text, outcome("var q = math::ivec2(1, 2); q.x *= 1.5; q;"), "a var receiver's compound");
			check_eq(std::string("raise: Cannot store a float in a math::ivec3 component: cast<int>(x) truncates toward zero"),
			         outcome("function put(var c, var x) { c.z = x; } math::ivec3 q; put(q, 0.5); q;"), "a parameter");
		});

		test("a_vector_stored_in_a_programs_variable_is_a_value_of_its_own", [this]() {
			check_eq(std::string("(3.0, 6.0) (1.0, 2.0)"), outcome(R"(
				math::vec2 sum; math::vec2 step = math::vec2(1.0, 2.0);
				for (int i = 0; i < 3; ++i) { sum = sum + step; }
				`${sum} ${step}`;)"));
			check_eq(std::string("(9.0, 2.0) (1.0, 2.0) (1.0, 7.0)"), outcome(R"(
				math::vec2 a = math::vec2(1.0, 2.0); math::vec2 b; math::vec2 c;
				for (int i = 0; i < 3; ++i) { b = a; c = b; b.x = 9.0; c.y = 7.0; }
				`${b} ${a} ${c}`;)"), "a write to one leaves the variable it came from");
			check_eq(std::string("(4.0, 8.0) (4.0, 8.0)"), outcome(R"(
				math::vec2 at = math::vec2(1.0, 2.0); math::vec2& same = at;
				math::vec2 read() { return at; }
				for (int i = 0; i < 2; ++i) { at = at * 2.0; at = at; }
				`${read()} ${same}`;)"), "a function and a reference see the store");
			check_eq(std::string("(2, 4) (0.0, 0.0, 6.0)"), outcome(R"(
				math::ivec2 cell; math::vec3 up; var any = math::vec2(1.0, 1.0);
				for (int i = 0; i < 3; ++i) { cell = math::ivec2(i, i * 2); up = up + math::vec3(0.0, 0.0, 2.0); any = up; }
				`${cell} ${any}`;)"), "every kind, and a var");
		});

		test("ints_and_casts_store_as_before", [this]() {
			check_eq(std::string("(3, 7)"), outcome("math::ivec2 q; q.x = cast<int>(3.9); q.y = 5; q.y += 2; to_string(q);"), "a cast, an int, a compound");
			check_eq(std::string("(4, 0)"), outcome("var q = math::ivec2(); q.x = 2; q.x *= 2; to_string(q);"), "through a var");
			check_eq(std::string("(1.5, 0.0)"), outcome("math::vec2 v; v.x = 1.5; to_string(v);"), "a float vec takes a float");
		});
	}
};

}
using ivec_component_store_tests = jai::foundry::tests::ivec_component_store_tests;
FOUNDRY_REGISTER(ivec_component_store_tests)
