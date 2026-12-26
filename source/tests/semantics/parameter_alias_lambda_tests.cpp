#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <exception>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// The read-only by-value parameter alias for a capture-free lambda and for a var parameter by its
// argument's class: a proven parameter binds the argument's object, and nothing a program prints tells it from the copy
class parameter_alias_lambda_tests : public suite {
public:
	parameter_alias_lambda_tests() : suite("Parameter Alias Lambdas") {}

	struct outcome { std::string text; uint64_t aliases = 0; bool aliasing = false; };

	outcome run(const std::string& source, bool alias = true) {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		eng->parameter_alias(alias);
		outcome o;
		o.aliasing = eng->parameter_alias();   // vm-reference binds every parameter with its copy
		const uint64_t before = detail::engine_access::parameter_alias_binds(*eng);
		try { o.text = eng->execute(source).to_string(); } catch (const std::exception& e) { o.text = std::string("throw:") + e.what(); }
		o.aliases = detail::engine_access::parameter_alias_binds(*eng) - before;
		return o;
	}

	// the program prints the same with the alias and without it, and binds `aliased` parameters by alias (or none: false)
	void same_either_way(const std::string& name, const std::string& expected, bool aliased, const std::string& source) {
		const outcome on = run(source, true), off = run(source, false);
		check_eq(expected, on.text, name + " (alias on)");
		check_eq(expected, off.text, name + " (alias off)");
		check_eq(uint64_t(0), off.aliases, name + ": the switch turns it off");
		check_true(aliased && on.aliasing ? on.aliases > 0 : on.aliases == 0, name + ": " + std::to_string(on.aliases) + " alias binds");
	}

	const char* entity_class() {
		return R"(
			class Entity {
				int kind = 0;
				int hp = 0;
				string tag = "e";
				Entity(int k, int h) { kind = k; hp = h; }
			}
			array<Entity> es;
			for (int i = 0; i < 40; ++i) { es.push(Entity(i % 3, i % 7)); }
		)";
	}

	void forge_tests() override {
		test("an_untyped_predicate_reading_scalar_fields_binds_the_element", [this]() {
			same_either_way("remove_if", "34:34", true, std::string(entity_class()) + R"(
				int dead = es.remove_if(e => e.hp == 0 || e.tag == "x");
				to_string(es.size()) + ":" + to_string(40 - dead);
			)");
			same_either_way("sort and filter", "0 13", true, std::string(entity_class()) + R"(
				array<Entity> sorted = array::sort(es, (a, b) => a.kind != b.kind ? a.kind < b.kind : a.hp < b.hp);
				to_string(sorted[0].kind) + " " + to_string(array::filter(es, e => e.kind == 1).size());
			)");
			same_either_way("a named function's var parameter", "6", true, std::string(entity_class()) + R"(
				bool deadly(var e) { return e.hp == 0; }
				int n = 0;
				for (Entity& e : es) { if (deadly(e)) { n += 1; } }
				to_string(n);
			)");
		});
		// a var parameter's proof types every var parameter of the call by its argument (an instance by its class, a scalar or string by
		// its kind): a comparator over two elements and a fold over an int and an element prove as one parameter does, and an argument
		// whose class runs code on the operation keeps the copy
		test("every_var_parameter_proves_with_the_calls_argument_types", [this]() {
			same_either_way("an untyped comparator", "0 5", true, std::string(entity_class()) + R"(
				array<Entity> sorted = array::sort(es, (a, b) => a.kind != b.kind ? a.kind < b.kind : a.hp < b.hp);
				to_string(sorted[0].kind) + " " + to_string(sorted[0].hp == 0 ? 5 : sorted[0].hp);
			)");
			same_either_way("a fold", "115", true, std::string(entity_class()) + R"(
				to_string(es.reduce((total, e) => total + e.hp, 0));
			)");
			same_either_way("a named function", "5", true, std::string(entity_class()) + R"(
				bool same_hp(var a, var b) { return a.hp == b.hp; }
				int n = 0;
				for (int i = 0; i + 7 < es.size(); ++i) { if (same_hp(es[i], es[i + 7]) && es[i].hp == 0) { n += 1; } }
				to_string(n);
			)");
			same_either_way("an accumulator whose + writes the array", "6:40", false, std::string(entity_class()) + R"(
				class Tally {
					int n = 0;
					Tally operator+(int hp) { es[0].hp = 0; Tally t; t.n = n + (hp == 0 ? 1 : 0); return t; }
				}
				Tally t = es.reduce((acc, e) => acc + e.hp, Tally());
				to_string(t.n) + ":" + to_string(es.size());
			)");
		});
		test("a_body_that_writes_program_state_keeps_the_copy", [this]() {
			same_either_way("store to the array", "34", false, std::string(entity_class()) + R"(
				int dead = es.remove_if(e => { es[0].hp = 5; return e.hp == 0; });
				to_string(es.size());
			)");
			same_either_way("a call that writes", "6", false, std::string(entity_class()) + R"(
				int writes = 0;
				void bump() { writes += 1; }
				int n = array::filter(es, e => { bump(); return e.hp == 0; }).size();
				to_string(n);
			)");
		});
		test("a_whole_value_use_or_a_method_keeps_the_copy", [this]() {
			same_either_way("passed whole", "6", false, std::string(entity_class()) + R"(
				int hp_of(Entity e) { e.hp += 0; return e.hp; }
				to_string(array::filter(es, e => hp_of(e) == 0).size());
			)");
			same_either_way("returned", "Entity", false, std::string(entity_class()) + R"(
				array<var> back = array::map(es, e => e);
				reflect::type_of(back[0]);
			)");
		});
		test("a_class_whose_copy_runs_code_keeps_the_copy", [this]() {
			same_either_way("copy constructor", "3:3", false, R"(
				int copies = 0;
				class Counted {
					int hp = 1;
					Counted() {}
					Counted(const Counted& o) { hp = o.hp; copies += 1; }
				}
				array<Counted> cs = [Counted(), Counted(), Counted()];
				copies = 0;
				int n = array::filter(cs, c => c.hp == 1).size();
				to_string(n) + ":" + to_string(copies >= 3 ? 3 : copies);
			)");
		});
		test("each_class_of_a_base_typed_array_proves_alone", [this]() {
			same_either_way("a base and its subclass", "2", true, R"(
				class Base { int hp = 0; Base(int h) { hp = h; } }
				class Mid : Base { int extra = 4; Mid(int h) : Base(h) {} }
				array<Base> bs = [Base(0), Base(3)];
				bs.push(Mid(0));
				to_string(array::filter(bs, b => b.hp == 0).size());
			)");
			// a destructor anywhere in the class's family refuses the proof for each member of it (value_tree_runs_destructor)
			same_either_way("subclass with a destructor", "2:1", false, R"(
				int deaths = 0;
				class Base { int hp = 0; Base(int h) { hp = h; } }
				class Loud : Base { Loud(int h) : Base(h) {} ~Loud() { deaths += 1; } }
				array<Base> bs = [Base(0), Base(3)];
				bs.push(Loud(0));
				deaths = 0;
				int n = array::filter(bs, b => b.hp == 0).size();
				to_string(n) + ":" + to_string(deaths > 0 ? 1 : 0);
			)");
		});
		test("a_lambda_that_captures_or_lives_in_class_code_keeps_the_copy", [this]() {
			same_either_way("captures a local", "6", false, std::string(entity_class()) + R"(
				int count_dead(array<Entity> list, int limit) { return array::filter(list, e => e.hp <= limit).size(); }
				to_string(count_dead(es, 0));
			)");
			same_either_way("in a method", "6", false, std::string(entity_class()) + R"(
				class Census { int dead(array<Entity> list) { return array::filter(list, e => e.hp == 0).size(); } }
				to_string(Census().dead(es));
			)");
		});
		test("each_run_proves_again_under_its_definitions", [this]() {
			auto eng = make_engine();
			stdlib::register_all(*eng);
			eng->execute(std::string(entity_class()) + "auto dead = e => e.hp == 0;");
			const bool aliasing = eng->parameter_alias();   // vm-reference binds every parameter with its copy
			uint64_t before = detail::engine_access::parameter_alias_binds(*eng);
			check_eq(std::string("6"), eng->execute("to_string(array::filter(es, dead).size());").to_string());
			check_true(!aliasing || detail::engine_access::parameter_alias_binds(*eng) > before, "the first run binds by alias");
			before = detail::engine_access::parameter_alias_binds(*eng);
			check_eq(std::string("6"), eng->execute("to_string(array::filter(es, dead).size());").to_string());
			check_true(!aliasing || detail::engine_access::parameter_alias_binds(*eng) > before, "a later run proves again and binds by alias");
		});
	}
};

}

using parameter_alias_lambda_tests = jai::foundry::tests::parameter_alias_lambda_tests;
FOUNDRY_REGISTER(parameter_alias_lambda_tests)
