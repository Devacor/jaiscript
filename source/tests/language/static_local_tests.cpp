// static locals (C++ [stmt.dcl]): one storage per function definition, initialized the first time control passes its declaration,
// alive until the engine ends and destroyed then in reverse construction order with the program's variables and class statics

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/testing/temporary_directory.hpp>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <optional>
#include <thread>

using namespace jai::foundry;

namespace jai::foundry::tests {

class static_local_tests : public suite {
public:
	static_local_tests() : suite("Static Locals") {}

	// One engine per program; its last expression's text, or the error it raised
	std::string run(const std::string& a_source) {
		auto eng = make_engine();
		jai::stdlib::register_all(eng);
		try {
			return eng->execute(a_source).to_string();
		} catch (const std::exception& e) {
			return std::string("ERROR: ") + e.what();
		}
	}

	// The programs in order on one engine (each later one a redefinition, as a reload runs it); the last one's text
	std::string run_each(const std::vector<std::string>& a_programs) {
		auto eng = make_engine();
		jai::stdlib::register_all(eng);
		std::string result;
		for (const auto& program : a_programs) {
			try {
				result = eng->execute(program).to_string();
			} catch (const std::exception& e) {
				result = std::string("ERROR: ") + e.what();
			}
		}
		return result;
	}

	void check_error(const std::string& a_source, const std::string& a_text) {
		const std::string got = run(a_source);
		check_true(got.rfind("ERROR: ", 0) == 0 && got.find(a_text) != std::string::npos, "expected '" + a_text + "', got: " + got);
	}

	// What note() received while the engine died
	std::string teardown_log(const std::vector<std::string>& a_programs) {
		std::string log;
		{
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			eng->add_function("note", [&log](std::string s) { log += s; });
			for (const auto& program : a_programs) { eng->execute(program); }
			log.clear();
		}
		return log;
	}

	static std::string saved_as(bool a_binary, const std::string& a_handle) { return a_binary ? "base64_encode(to_binary(" + a_handle + "))" : "to_json(" + a_handle + ")"; }
	static std::string loaded_from(bool a_binary, const std::string& a_text) { return a_binary ? "from_binary(base64_decode(" + a_text + "))" : "from_json(" + a_text + ")"; }

	// h saved by an engine that ran a_program then a_save, loaded as `loaded` by a fresh engine that ran a_program then a_before
	// (the save's text is `saved`); a_after's text, or the error the save, the load or a_after raised
	std::string across(const std::string& a_program, const std::string& a_save, const std::string& a_before, const std::string& a_after, bool a_binary) {
		auto saver = make_engine();
		jai::stdlib::register_all(saver);
		std::string saved;
		try {
			saver->execute(a_program);
			saver->execute(a_save);
			saved = saver->execute(saved_as(a_binary, "h") + ";").to_string();
		} catch (const std::exception& e) {
			return std::string("SAVE ERROR: ") + e.what();
		}
		auto loader = make_engine();
		jai::stdlib::register_all(loader);
		try {
			loader->execute(a_program);
			if (!a_before.empty()) { loader->execute(a_before); }
			loader->add_global("saved", saved);
			loader->execute("auto loaded = " + loaded_from(a_binary, "saved") + ";");
			return loader->execute(a_after).to_string();
		} catch (const std::exception& e) {
			return std::string("ERROR: ") + e.what();
		}
	}

	static std::string static_not_held(const std::string& a_name) {
		return "Cannot load coroutine 'gen': its static '" + a_name + "' is not initialized in this engine and the save could not hold its value; a call that reaches its declaration before the load initializes it";
	}

	void forge_tests() override {
		test("the_counter_idiom_returns_its_static_by_reference", [this]() {
			check_eq(std::string("6"), run(R"(
				int& counter() { static int x = 0; return x; }
				counter()++;
				counter() += 5;
				counter();
			)"));
		});

		test("the_initializer_runs_once_the_first_time_control_reaches_it", [this]() {
			check_eq(std::string("13|1"), run(R"(
				int made = 0;
				int make() { made += 1; return 10; }
				int next() { static int v = make(); v += 1; return v; }
				next(); next();
				to_string(next()) + "|" + to_string(made);
			)"));
			check_eq(std::string("00|36|45"), run(R"(
				int made = 0;
				int start() { made += 1; return 10; }
				int loops(bool go) {
					int total = 0;
					if (!go) { return total; }
					for (int i = 0; i < 3; i++) { static int n = start(); n += 1; total += n; }
					return total;
				}
				to_string(loops(false)) + to_string(made) + "|" + to_string(loops(true)) + "|" + to_string(loops(true));
			)"), "a static the call never reaches stays uninitialized; one in a loop initializes on the first pass alone");
		});

		test("a_throwing_initializer_leaves_the_static_uninitialized_and_the_next_pass_tries_again", [this]() {
			check_eq(std::string("not yet|not yet|7|7|3"), run(R"(
				int tries = 0;
				int risky() { tries += 1; if (tries < 3) { throw "not yet"; } return 7; }
				int value() { static int v = risky(); return v; }
				string attempt() { try { return to_string(value()); } catch (string e) { return e; } }
				attempt() + "|" + attempt() + "|" + attempt() + "|" + attempt() + "|" + to_string(tries);
			)"));
		});

		test("a_declaration_without_an_initializer_default_initializes_once", [this]() {
			check_eq(std::string("2|5"), run(R"(
				class P { int v = 3; }
				int plain() { static int n; n += 1; return n; }
				int held() { static P p; p.v += 1; return p.v; }
				plain(); held();
				to_string(plain()) + "|" + to_string(held());
			)"));
		});

		test("static_var_auto_and_const_declare_statics", [this]() {
			check_eq(std::string("3|4.5|t"), run(R"(
				string kinds() {
					static var v = 1;
					static auto a = 2.5;
					static const string tag = "t";
					v = v + 1;
					a = a + 1.0;
					return to_string(v) + "|" + to_string(a) + "|" + tag;
				}
				kinds();
				kinds();
			)"));
		});

		test("each_declaration_is_its_own_storage_and_a_namespace_function_has_its_own", [this]() {
			check_eq(std::string("2|102|1|2"), run(R"(
				int twins(bool left) {
					if (left) { static int n = 0; n += 1; return n; }
					static int n = 100;
					n += 1;
					return n;
				}
				namespace ids { int next() { static int id = 0; id += 1; return id; } }
				int f(int x) { static int n = 0; n += 1; return n; }
				int f(string s) { static int n = 0; n += 1; return n; }
				twins(true); twins(false);
				f(1); ids::next();
				to_string(twins(true)) + "|" + to_string(twins(false)) + "|" + to_string(f("s")) + "|" + to_string(ids::next());
			)"), "two blocks, a namespace and two overloads each hold their own");
		});

		test("a_methods_static_is_shared_by_every_instance", [this]() {
			check_eq(std::string("3|3"), run(R"(
				class C {
					int id = 0;
					C(int i) { id = i; }
					int bump() { static int calls = 0; calls += 1; return calls; }
					static int count() { static int made = 0; made += 1; return made; }
				}
				C a = C(1);
				C b = C(2);
				a.bump(); b.bump();
				C::count(); C::count();
				to_string(a.bump()) + "|" + to_string(C::count());
			)"));
		});

		test("each_lambda_expression_has_its_own_and_its_closures_share_it", [this]() {
			check_eq(std::string("2|10|3"), run(R"(
				var f = []() { static int n = 0; n += 1; return n; };
				var g = []() { static int n = 0; n += 10; return n; };
				array<var> made;
				for (int i = 0; i < 2; i++) { made.push([]() { static int k = 0; k += 1; return k; }); }
				f(); made[0](); made[1]();
				to_string(f()) + "|" + to_string(g()) + "|" + to_string(made[0]());
			)"));
		});

		test("each_generic_instance_has_its_own", [this]() {
			check_eq(std::string("3|2"), run(R"(
				int count<T>(T x) { static int n = 0; n += 1; return n; }
				count(1); count(2); count("a");
				to_string(count(3)) + "|" + to_string(count("b"));
			)"));
		});

		test("recursive_calls_share_it", [this]() {
			check_eq(std::string("5|6"), run(R"(
				int depth(int k) { static int calls = 0; calls += 1; if (k > 0) { depth(k - 1); } return calls; }
				to_string(depth(4)) + "|" + to_string(depth(0));
			)"));
		});

		test("coroutine_instances_share_it", [this]() {
			check_eq(std::string("1234"), run(R"(
				coroutine int gen() { static int total = 0; total += 1; yield total; total += 1; yield total; return 0; }
				auto a = gen();
				auto b = gen();
				to_string(a.next()) + to_string(b.next()) + to_string(a.next()) + to_string(b.next());
			)"));
		});

		test("a_saved_coroutine_loads_bound_to_the_one_static", [this]() {
			check_eq(std::string("11|21"), run(R"(
				coroutine int gen() { static int total = 0; total += 1; yield total; total += 10; yield total; return 0; }
				auto a = gen();
				a.next();
				auto b = from_json(to_json(a));
				to_string(b.next()) + "|" + to_string(a.next());
			)"), "the engine holds the static: the loaded coroutine reaches its storage");
		});

		const std::string gen_total = "coroutine int gen() { static int total = 0; total += 1; yield total; total += 10; yield total; return 0; }\n";

		test("a_fresh_engine_loads_the_static_a_save_carries_and_goes_on_with_it", [this, gen_total]() {
			for (bool binary : {false, true}) {
				check_eq(std::string("true|12|13"), across(gen_total, "auto h = gen(); h.next(); auto z = gen(); z.next();", "",
				                                           "string same = to_string(" + saved_as(binary, "loaded") + " == saved); string first = to_string(loaded.next()); auto c = gen(); same + \"|\" + first + \"|\" + to_string(c.next());", binary),
				         std::string(binary ? "binary" : "json") + ": the load fills the static with the saved 2 and writes the same save again; a later call finds it initialized");
			}
		});

		test("an_engine_whose_call_reached_the_declaration_keeps_its_own_static", [this, gen_total]() {
			for (bool binary : {false, true}) {
				check_eq(std::string("11|12"), across(gen_total, "auto h = gen(); h.next(); auto z = gen(); z.next();", "auto c = gen(); c.next();",
				                                      "to_string(loaded.next()) + \"|\" + to_string(gen().next());", binary),
				         std::string(binary ? "binary" : "json") + ": the loader's 1 stands over the saved 2");
			}
		});

		test("a_static_a_save_cannot_hold_is_left_out_and_only_an_engine_that_reached_it_loads", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{"coroutine int gen() { static var step = [](int x) { return x + 1; }; static int total = 0; total = step(total); yield total; yield step(total); return 0; }", "step"},
				{"coroutine int gen() { static array<var> steps = [[](int x) { return x + 1; }]; yield steps[0](1); yield steps[0](2); return 0; }", "steps"},
				{"coroutine int tick() { yield 1; yield 2; return 3; } coroutine int gen() { static auto t = tick(); yield t.next(); yield t.next(); return 0; }", "t"},
				{"int g = 5; coroutine int gen() { static int& r = g; r += 1; yield r; yield r; return 0; }", "r"},
				{"class Npc { int hp = 3; coroutine int think() { yield hp; return 0; } } coroutine int gen() { static Npc boss; boss.hp += 1; yield boss.hp; yield boss.hp; return 0; }", "boss"},
				{"coroutine int gen() { static time::stopwatch watch; yield 1; yield 2; return 0; }", "watch"},
			};
			for (const auto& [program, name] : cases) {
				for (bool binary : {false, true}) {
					const std::string what = std::string(binary ? "binary " : "json ") + name;
					check_eq("ERROR: " + static_not_held(name), across(program, "auto h = gen(); h.next();", "", "\"loaded\"", binary), what + ": the save leaves the static out");
					check_eq(std::string("loaded"), across(program, "auto h = gen(); h.next();", "auto c = gen(); c.next();", "\"loaded\"", binary), what + ": an engine that holds it loads");
				}
			}
		});

		test("a_static_of_a_class_type_and_of_a_container_rides_in_the_save", [this]() {
			const std::string program = R"(
				class Tally { int n = 0; array<string> seen; }
				coroutine string gen() {
					static Tally t;
					static map<string, array<int>> marks = {"k": []};
					static shared_ptr<Tally> held = make_shared<Tally>();
					t.n += 1;
					t.seen.push("s" + to_string(t.n));
					marks["k"].push(t.n);
					held->n += 2;
					yield "";
					t.n += 10;
					marks["k"].push(t.n);
					yield to_string(t.n) + " " + to_json(t.seen) + " " + to_json(marks) + " " + to_string(held->n);
					return "";
				}
			)";
			for (bool binary : {false, true}) {
				check_eq(std::string("true|12 [\"s1\",\"s2\"] {\"k\":[1,2,12]} 4"),
				         across(program, "auto h = gen(); h.next(); auto z = gen(); z.next();", "", "to_string(" + saved_as(binary, "loaded") + " == saved) + \"|\" + loaded.next();", binary),
				         std::string(binary ? "binary" : "json") + ": an instance by value, a typed map and a shared instance load as saved");
			}
		});

		test("two_saves_of_one_function_the_first_load_fills_and_the_second_keeps", [this, gen_total]() {
			for (bool binary : {false, true}) {
				auto saver = make_engine();
				jai::stdlib::register_all(saver);
				saver->execute(gen_total);
				const std::string first = saver->execute("auto a = gen(); a.next(); " + saved_as(binary, "a") + ";").to_string();
				const std::string second = saver->execute("auto b = gen(); b.next(); " + saved_as(binary, "b") + ";").to_string();
				const std::string both = saver->execute(saved_as(binary, "[a, b]") + ";").to_string();
				auto loader = make_engine();
				jai::stdlib::register_all(loader);
				loader->execute(gen_total);
				loader->add_global("first", first);
				loader->add_global("second", second);
				const std::string kind = binary ? "binary" : "json";
				check_eq(std::string("11|21"), loader->execute("auto x = " + loaded_from(binary, "first") + "; auto y = " + loaded_from(binary, "second") + "; to_string(y.next()) + \"|\" + to_string(x.next());").to_string(),
				         kind + ": the first load fills 1, the second's 2 gives way to it");
				auto one_load = make_engine();
				jai::stdlib::register_all(one_load);
				one_load->execute(gen_total);
				one_load->add_global("both", both);
				check_eq(std::string("12|22|23"), one_load->execute("var l = " + loaded_from(binary, "both") + "; to_string(l[1].next()) + \"|\" + to_string(l[0].next()) + \"|\" + to_string(gen().next());").to_string(),
				         kind + ": two records of one load bind one static");
			}
		});

		test("a_load_that_fails_leaves_the_static_as_it_was", [this, gen_total]() {
			auto saver = make_engine();
			jai::stdlib::register_all(saver);
			saver->execute(gen_total);
			const std::string saved = saver->execute("auto h = gen(); h.next(); auto z = gen(); z.next(); to_json(h);").to_string();
			auto loader = make_engine();
			jai::stdlib::register_all(loader);
			loader->execute(gen_total);
			loader->add_global("saved", saved);
			std::string refused;
			try {
				loader->execute(R"(
					string bad = "{\"$id\": 90, \"$type\": \"coroutine\", \"$val\": {\"function\": \"gen\", \"kind\": \"function\", \"code\": \"0\", \"state\": \"created\", \"args\": []}}";
					from_json("[" + saved + ", " + bad + "]");
				)");
			} catch (const std::exception& e) {
				refused = e.what();
			}
			check_true(refused.find("Cannot load coroutine 'gen': the program's function differs from the one that was saved") != std::string::npos, "the second record fails the load, got: " + refused);
			check_eq(std::string("1"), loader->execute("to_string(gen().next());").to_string(), "the static the first record carried is not the engine's: a call initializes it");
		});

		test("auto_var_and_const_statics_keep_their_declarations_through_a_save", [this]() {
			const std::string program = R"(
				enum Mood { calm, angry }
				coroutine string gen() {
					static auto mood = Mood::calm;
					static var bag = {"a": 1};
					static const int limit = 7;
					mood = Mood::angry;
					bag["b"] = 2;
					yield "";
					bag = "now text";
					yield (mood == Mood::angry ? "angry" : "calm") + " " + bag + " " + to_string(limit);
					return "";
				}
			)";
			for (bool binary : {false, true}) {
				check_eq(std::string("angry now text 7"), across(program, "auto h = gen(); h.next();", "", "loaded.next();", binary),
				         std::string(binary ? "binary" : "json") + ": an auto enum, a var that takes another kind after the load and a const");
			}
		});

		test("a_copy_of_an_object_binds_its_coroutines_static_to_the_engines", [this]() {
			check_eq(std::string("11|21"), run(R"(
				class Npc {
					var brain = null;
					coroutine int think() { static int seen = 0; seen += 1; yield seen; seen += 10; yield seen; return 0; }
				}
				Npc a;
				a.brain = a.think();
				a.brain.next();
				Npc b = a;
				to_string(b.brain.next()) + "|" + to_string(a.brain.next());
			)"), "a copy rebuilds the frame in the engine that holds the static");
		});

		test("a_coroutine_paused_before_the_declaration_carries_nothing_for_it", [this]() {
			const std::string program = "coroutine int gen() { yield 0; static int total = 5; total += 1; yield total; return 0; }";
			for (bool binary : {false, true}) {
				check_eq(std::string("6"), across(program, "auto h = gen(); h.next(); auto z = gen(); z.next(); z.next();", "", "to_string(loaded.next());", binary),
				         std::string(binary ? "binary" : "json") + ": the loaded coroutine runs the declaration itself");
			}
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			eng->execute(program);
			check_true(eng->execute("auto h = gen(); h.next(); to_json(h);").to_string().find("\"locals\":[]") != std::string::npos, "nothing in scope at the first yield");
		});

		test("a_redefinition_between_save_and_load_follows_the_placement_rules", [this, gen_total]() {
			for (bool binary : {false, true}) {
				const std::string kind = binary ? "binary" : "json";
				check_eq(std::string("12|13"), across(gen_total, "auto h = gen(); h.next(); auto z = gen(); z.next();", gen_total,
				                                      "to_string(loaded.next()) + \"|\" + to_string(gen().next());", binary),
				         kind + ": a redefinition run before the load: the load applies to the newest declaration, which a later call does not apply again");
				auto saver = make_engine();
				jai::stdlib::register_all(saver);
				saver->execute(gen_total);
				const std::string saved = saver->execute("auto h = gen(); h.next(); auto z = gen(); z.next(); " + saved_as(binary, "h") + ";").to_string();
				auto loader = make_engine();
				jai::stdlib::register_all(loader);
				loader->execute(gen_total);
				loader->add_global("saved", saved);
				loader->execute("auto loaded = " + loaded_from(binary, "saved") + ";");
				loader->execute(gen_total);
				check_eq(std::string("1|11"), loader->execute("to_string(gen().next()) + \"|\" + to_string(loaded.next());").to_string(),
				         kind + ": a redefinition run after the load runs the initializer again at its first reach, in place");
				const std::string changed = "coroutine int gen() { static int total = 100; total += 1; yield total; total += 10; yield total; return 0; }\n";
				check_eq("ERROR: Cannot load coroutine 'gen': the program's function differs from the one that was saved",
				         across(gen_total, "auto h = gen(); h.next();", changed, "\"loaded\"", binary), kind + ": a redefinition that changes the function refuses the load");
			}
		});

		test("coroutines_paused_inside_an_initializer_each_finish_it", [this]() {
			check_eq(std::string("10,20,11,21,22,23|24"), run(R"(
				int pick(var sent, int seed) { return seed; }
				coroutine int gen(int seed) { static int base = pick(yield seed, seed); base += 1; yield base; base += 1; yield base; return 0; }
				auto a = gen(10);
				auto b = gen(20);
				string seen = to_string(a.next()) + "," + to_string(b.next()) + "," + to_string(a.next()) + "," + to_string(b.next()) + "," + to_string(a.next()) + "," + to_string(b.next());
				auto c = gen(30);
				seen + "|" + to_string(c.next());
			)"), "each resumed declaration completes and writes the one storage; a later call binds it");
		});

		test("a_reference_to_it_outlives_the_call", [this]() {
			check_eq(std::string("42|42"), run(R"(
				int& counter() { static int x = 0; return x; }
				int& r = counter();
				r = 41;
				counter() += 1;
				int read() { int& inner = counter(); return inner; }
				to_string(r) + "|" + to_string(read());
			)"));
		});

		test("returning_a_reference_to_a_static_draws_no_warning", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			eng->execute("int& counter() { static int x = 0; return x; } class Ids { int& last() { static int id = 0; return id; } } counter() += 1; Ids().last() += 1;");
			std::string warned;
			for (const auto& d : eng->last_check_diagnostics().diagnostics) {
				if (d.severity == jai::check_diagnostic::level::warning) { warned += d.message + "\n"; }
			}
			check_true(warned.empty(), "a static outlives the call, so a reference to it is no reference to a local: " + warned);
		});

		test("a_static_reference_binds_once", [this]() {
			check_eq(std::string("9|9"), run(R"(
				int g = 5;
				int h = 7;
				int& alias(bool other) { static int& r = other ? h : g; return r; }
				alias(false) = 9;
				to_string(g) + "|" + to_string(alias(true));
			)"), "the second call binds no reference again: r still names g");
		});

		test("every_lambda_form_reaches_an_enclosing_static_without_a_copy", [this]() {
			check_eq(std::string("44|66|2"), run(R"(
				int f() {
					static int n = 0;
					auto inc = [=]() { n += 1; };
					auto get = []() { return n; };
					auto tens = () => n * 10;
					inc();
					inc();
					return get() + tens();
				}
				int g() {
					static int m = 0;
					auto outer = []() { auto inner = []() { m += 1; return m; }; return inner(); };
					return outer();
				}
				f(); g();
				to_string(f()) + "|" + to_string(f()) + "|" + to_string(g());
			)"));
		});

		test("an_explicit_capture_of_a_static_local_is_a_load_error", [this]() {
			check_error("int f() { static int n = 0; auto g = [n]() { return n; }; return g(); }",
			            "'n' is a static local: a lambda reaches it without capturing it; drop it from the capture list");
			check_error("int f() { static int n = 0; auto g = [&n]() { return n; }; return g(); }",
			            "'n' is a static local: a lambda reaches it without capturing it; drop it from the capture list");
			check_eq(std::string("1"), run("int f() { static int n = 0; auto g = [k = n]() { return k + 1; }; return g(); } f();"),
			         "an init capture makes a variable of its own");
		});

		test("a_static_outside_a_function_body_is_a_load_error", [this]() {
			const std::string placed = "static 'x' is declared at program scope: 'static' declares a variable of a function body; a program-scope variable already lives until the engine ends";
			check_error("static int x = 0;", placed);
			check_error("namespace ns { static int x = 0; }", placed);
			check_error("{ static int x = 0; }", placed);
			check_error("for (int i = 0; i < 2; i++) { static int x = 0; }", placed);
			const std::string variable = "'static' declares a variable: static T name = value;";
			check_error("void f() { static int g() { return 1; } }", variable);
			check_error("void f() { static auto [a, b] = [1, 2]; }", variable);
			check_error("void f() { static inline int a = 1; }", variable);
		});

		test("a_parallel_body_that_reaches_a_static_declaration_refuses_the_statement", [this]() {
			check_error(R"(
				int tag(int x) { static int calls = 0; return x + 1; }
				array<int> a = [1, 2, 3];
				parallel_for (auto& e : a) { e = tag(e); }
			)", "body writes enclosing state 'calls'");
			check_error(R"(
				array<int> a = [1, 2, 3];
				parallel_for (auto& e : a) { static int seen = 0; e = e + 1; }
			)", "body writes enclosing state 'seen'");
		});

		test("statics_die_at_teardown_in_reverse_construction_order_with_the_program", [this]() {
			check_eq(std::string("a2b1"), teardown_log({R"(
				class T { string n = ""; T(string s) { n = s; } ~T() { note(n); } }
				T G1 = T("1");
				T& first() { static T a = T("a"); return a; }
				T& second() { static T b = T("b"); return b; }
				T& never() { static T c = T("c"); return c; }
				second();
				T G2 = T("2");
				first();
			)"}), "a static never reached constructs nothing and destroys nothing");
		});

		// Reload (07-hot-reload.html, "State survives by declaration"): a redefined function's static follows the rule program-scope
		// variables follow, at the new body's first reach. A static is the same one when its function (name and parameter types), its
		// name and its place among the function's statics of that name are the same; a lambda's goes by the lambda's place
		test("a_redefinition_runs_a_statics_initializer_again_and_keeps_one_without", [this]() {
			check_eq(std::string("110|120"), run_each({
				"int counter() { static int n = 0; n += 1; return n; } counter(); counter();",
				"int counter() { static int n = 100; n += 10; return n; } to_string(counter()) + \"|\" + to_string(counter());",
			}), "an edited initializer takes effect once, at the new body's first reach");
			check_eq(std::string("12"), run_each({
				"int tally() { static int n; n += 1; return n; } tally(); tally();",
				"int tally() { static int n; n += 10; return n; } tally();",
			}), "a static without an initializer keeps its value");
			check_eq(std::string("ab"), run_each({
				"string probe() { static int n = 0; n += 1; return to_string(n); } probe(); probe();",
				"string probe() { static string n = \"a\"; n += \"b\"; return n; } probe();",
			}), "an initializer runs again whatever the type");
			check_eq(std::string("2"), run_each({
				"int k() { static const int K = 1; return K; } k();",
				"int k() { static const int K = 2; return K; } k();",
			}), "a static const has an initializer");
			check_eq(std::string("9"), run_each({
				"int& slot() { static int n = 1; return n; } int& held = slot(); held = 5;",
				"int& slot() { static int n = 9; return n; } slot(); held;",
			}), "the initializer writes the storage in place: a reference held to it sees the new value");
			check_eq(std::string("one|"), run_each({
				"string LOG = \"\"; class T { string n = \"\"; T(string s) { n = s; } ~T() { LOG += n; } } T& t() { static T a = T(\"one\"); return a; } t();",
				"T& t() { static T a = T(\"two\"); return a; } string before = LOG; t(); LOG + \"|\" + before;",
			}), "the value an initializer replaces dies at the reach that replaces it");
			check_eq(std::string("two"), run_each({
				"int dig(int n) { if (n == 0) { return 0; } return dig(n - 1) + 1; } class T { string n = \"\"; T(string s) { n = s; } ~T() { dig(60); } } string t() { static T a = T(\"one\"); return a.n; } t();",
				"string t() { static T a = T(\"two\"); return a.n; } t();",
			}), "the new value is read after the old one's destructor ran");
		});

		test("a_redefinition_converts_a_retyped_static_without_an_initializer_as_cast_does", [this]() {
			check_eq(std::string("6.0"), run_each({
				"string level() { static int n; n += 6; return to_string(n); } level();",
				"string level() { static float n; return to_string(n); } level();",
			}), "int 6 becomes float 6.0");
			check_eq(std::string("0"), run_each({
				"string kind() { static array<int> n; n.push(1); return to_string(n.size()); } kind();",
				"string kind() { static map<string, int> n; return to_string(n.size()); } kind();",
			}), "a value with no conversion to the new type leaves the type's default");
			check_eq(std::string("11"), run_each({
				"var v() { static var x; if (x == null) { x = 0; } x = x + 1; return x; } v();",
				"var v() { static var x; x = x + 10; return x; } v();",
			}), "a var static keeps what it holds");
		});

		test("a_redefinition_finds_its_statics_by_place", [this]() {
			check_eq(std::string("7|12"), run_each({
				"class C { int bump() { static int calls; calls += 1; return calls; } } C c; c.bump(); c.bump();",
				"class C { int bump() { static int calls; calls += 5; return calls; } } to_string(c.bump()) + \"|\" + to_string(C().bump());",
			}), "a method's static through a class reload");
			check_eq(std::string("4|11"), run_each({
				"int f(int x) { static int n; n += 1; return n; } int f(string s) { static int n; n += 11; return n; } f(1); f(2); f(\"s\");",
				"int f(int x) { static int n; n += 2; return n; } int f(string s) { static int n; return n; } to_string(f(1)) + \"|\" + to_string(f(\"s\"));",
			}), "each overload keeps its own");
			check_eq(std::string("4"), run_each({
				"int count<T>(T x) { static int n; n += 1; return n; } count(1); count(2);",
				"int count<T>(T x) { static int n; n += 2; return n; } count(3);",
			}), "a generic instance an edit remakes keeps its static");
			check_eq(std::string("2|51"), run_each({
				"int pick(bool a) { if (a) { static int n; n += 1; return n; } static int n; n += 51; return n; } pick(true); pick(true); pick(false);",
				"int pick(bool a) { if (a) { static int n; return n; } static int n; return n; } to_string(pick(true)) + \"|\" + to_string(pick(false));",
			}), "same-named statics go by their place in the function");
		});

		test("a_redefinition_that_never_ran_leaves_the_one_that_does_to_apply", [this]() {
			check_eq(std::string("110"), run_each({
				"int f() { static int n = 0; n += 1; return n; } f(); f();",
				"int f() { static int n = 100; n += 10; return n; }",
				"int f() { static int n = 500; return n + no_such_name; }",
				"to_string(f());",
			}), "the third text fails its check and defines nothing: the second's first reach still runs its initializer");
		});

		test("a_lambda_in_a_default_argument_keeps_its_static_through_a_redefinition", [this]() {
			check_eq(std::string("12"), run_each({
				"int d(int k = (() => { static int c; c += 1; return c; })()) { return k; } d(); d();",
				"int d(int k = (() => { static int c; c += 10; return c; })()) { return k; } to_string(d());",
			}));
		});

		test("a_reload_hands_lambda_statics_over_by_the_lambdas_place", [this]() {
			// both lambdas declare `static int n;`: after the edit swaps them, the first lambda in the function takes the storage the first
			// lambda had and the second the second's, so each continues from the other's count
			check_eq(std::string("201|102"), run_each({
				"array<int> both() { auto first = []() { static int n; n += 1; return n; }; auto second = []() { static int n; n += 100; return n; }; return [first(), second()]; } both(); both();",
				"array<int> both() { auto second = []() { static int n; n += 100; return n; }; auto first = []() { static int n; n += 1; return n; }; return [first(), second()]; } array<int> r = both(); to_string(r[0]) + \"|\" + to_string(r[1]);",
			}));
		});

		test("a_program_scope_variables_lambda_goes_by_the_variables_name", [this]() {
			check_eq(std::string("3 102"), run_each({
				"var f = []() { static int n = 0; n += 1; return n; }; f(); f();",
				"var g = []() { static int n = 100; n += 1; return n; }; g(); to_string(f()) + \" \" + to_string(g());",
			}), "two lambdas of two texts share nothing");
			check_eq(std::string("3|200"), run_each({
				"var first = []() { static int n; n += 1; return n; }; var second = []() { static int n; n += 100; return n; }; first(); first(); second();",
				"var second = []() { static int n; n += 100; return n; }; var first = []() { static int n; n += 1; return n; }; to_string(first()) + \"|\" + to_string(second());",
			}), "a reload that swaps two declarations keeps each lambda's static with its variable");
			check_eq(std::string("50|3"), run_each({
				"var tick = []() { static int n; n += 1; return n; }; tick(); tick();",
				"var added = []() { static int n; n += 50; return n; }; var tick = []() { static int n; n += 1; return n; }; to_string(added()) + \"|\" + to_string(tick());",
			}), "a reload that inserts a declaration above moves nothing");
			check_eq(std::string("3|20"), run_each({
				"var f = []() { static int n; n += 1; return n; }; namespace ns { var f = []() { static int n; n += 10; return n; }; } f(); f(); ns::f();",
				"namespace ns { var f = []() { static int n; n += 10; return n; }; } var f = []() { static int n; n += 1; return n; }; to_string(f()) + \"|\" + to_string(ns::f());",
			}), "a namespace's variable is named with its namespace");
		});

		test("a_redeclared_variables_lambda_uses_the_same_statics", [this]() {
			// the program-scope rule (int x = 5; auto& y = x; then int x = 6; leaves y reading 6) for the variable's lambda
			check_eq(std::string("111|121"), run_each({
				"var f = []() { static int n = 0; n += 1; return n; }; f(); f(); auto held = f;",
				"var f = []() { static int n = 100; n += 10; return n; }; f(); to_string(held()) + \"|\" + to_string(f());",
			}), "the new lambda's first reach runs its initializer in place: the old lambda's copy reads and writes that storage");
			check_eq(std::string("12|13"), run_each({
				"var f = []() { static int n; n += 1; return n; }; f(); f(); auto held = f;",
				"var f = []() { static int n; n += 10; return n; }; to_string(f()) + \"|\" + to_string(held());",
			}), "a static declared without an initializer keeps its value");
		});

		// A unit's run is the redefinition of what it declares, whether its text changed or not, as a re-run program-scope
		// declaration is: the result never depends on what the engine's source cache still holds
		test("running_a_text_again_redefines_its_statics", [this]() {
			const std::string text = "int f() { static int n = 0; n += 1; return n; } int kept() { static int n; n += 1; return n; } int g = 0; g += 5; f(); kept(); to_string(f()) + \"|\" + to_string(kept()) + \"|\" + to_string(g);";
			check_eq(std::string("2|4|5"), run_each({text, text}), "the initializer runs again, the static without one keeps, as g and a global without one do");
			std::vector<std::string> programs{text};
			for (int i = 0; i < 70; ++i) { programs.push_back("int filler" + std::to_string(i) + " = " + std::to_string(i) + ";"); }
			programs.push_back(text);
			check_eq(std::string("2|4|5"), run_each(programs), "the same with the text long out of the source cache");
		});

		test("running_a_text_again_stores_what_an_initializer_calling_a_function_makes_again", [this]() {
			const std::string text = "int calls; int via() { calls += 1; return calls; } int f() { static int n = via() * 10; return n; } f(); to_string(f()) + \"|\" + to_string(calls);";
			check_eq(std::string("20|2"), run_each({text, text}), "the call runs again and the static takes its result");
		});

		test("running_a_file_again_redefines_its_statics", [this]() {
			const auto file = test_temp_directory() / "static_local_rerun.jai";
			{ std::ofstream(file, std::ios::binary | std::ios::trunc) << "int f() { static int n = 0; n += 1; return n; }\nint g = 0;\ng += 5;\nf();\nf();\n"; }
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			eng->jaibite_cache(false);
			eng->execute_file(file.generic_string());
			eng->execute_file(file.generic_string());
			check_eq(std::string("3|5"), eng->execute("to_string(f()) + \"|\" + to_string(g);").to_string(), "an unchanged file run again: its static starts over as its global does");
			eng.reset();
			std::error_code ec;
			std::filesystem::remove(file, ec);
		});

		// Code outside every function and variable has no name: its lambdas belong to their unit, a file or one unnamed text. The
		// same text run again is the same script run again; another text is another script
		test("an_unnamed_texts_anonymous_lambda_belongs_to_that_text", [this]() {
			check_eq(std::string("3|102"), run_each({
				"array<var> held;",
				"held.push([]() { static int count = 0; count += 1; return count; }); held[0](); held[0]();",
				"held.push([]() { static int count = 100; count += 1; return count; }); held[1](); to_string(held[0]()) + \"|\" + to_string(held[1]());",
			}), "two texts' lambdas at the same position share nothing");
			const std::string again = "held.push([]() { static int count = 0; count += 1; return count; }); held[held.size() - 1]();";
			check_eq(std::string("2|3"), run_each({
				"array<var> held;",
				again,
				"held[0](); held[0]();",
				again,
				"to_string(held[0]()) + \"|\" + to_string(held[1]());",
			}), "the text run again is its lambda redefined: the first reach runs the initializer in place, and the callback the first run left sees it");
			const std::string keeps = "held.push([]() { static int count; count += 1; return count; }); held[held.size() - 1]();";
			check_eq(std::string("3|4"), run_each({
				"array<var> held;",
				keeps,
				keeps,
				"to_string(held[0]()) + \"|\" + to_string(held[1]());",
			}), "a static declared without an initializer keeps its value");
			check_eq(std::string("c2b1a"), teardown_log({
				"class T { string n = \"\"; T(string s) { n = s; } ~T() { note(n); } } array<var> held;",
				"held.push([]() { static T a = T(\"a\"); return 0; }); held[0]();",
				"T G1 = T(\"1\");",
				"held.push([]() { static T b = T(\"b\"); return 0; }); held[1]();",
				"T G2 = T(\"2\");",
				"held.push([]() { static T c = T(\"c\"); return 0; }); held[2](); held.clear();",
			}), "each lives until teardown, whoever still holds its lambda, and dies in reverse construction order with the program");
		});

		test("one_text_run_ten_thousand_times_holds_one_static", [this]() {
			const auto charged = [this](int a_runs, bool a_distinct) {
				auto eng = make_engine();
				jai::stdlib::register_all(eng);
				eng->memory_cap(size_t(1) << 32);
				jai::engine* raw = eng.get();
				eng->add_function("mem", [raw]() { return static_cast<int64_t>(jai::detail::engine_access::execution_limits(*raw).memory_used); });
				eng->execute("var last; int calls = 0;");
				const int64_t before = eng->execute("mem();").as_int();
				for (int i = 0; i < a_runs; ++i) {
					eng->execute("last = []() { static array<int> seen = [1, 2, 3, 4, 5, 6, 7, 8]; calls += 1; return seen.size(); }; last();" + (a_distinct ? " // " + std::to_string(i) : std::string()));
				}
				check_eq(static_cast<int64_t>(a_runs), eng->execute("calls;").as_int());
				return eng->execute("mem();").as_int() - before;
			};
			const int64_t ten = charged(10, false);
			check_eq(ten, charged(10000, false), "the same text run again is the same lambda: one static, whatever the count of runs");
			const int64_t distinct = charged(1000, true);
			check_true(distinct >= ten + 999 * 64, "each distinct text is another script whose static lives until teardown, and the cap's count shows it: " + std::to_string(distinct) + " against " + std::to_string(ten));
		});

		test("a_static_a_redefinition_drops_lives_on_for_its_holders_and_dies_at_teardown", [this]() {
			check_eq(std::string("5|7"), run_each({
				"int& slot() { static int n = 0; return n; } int& held = slot(); held = 5;",
				"int& slot() { static string other = \"\"; static int m = 7; return m; } to_string(held) + \"|\" + to_string(slot());",
			}), "the dropped static stays alive for the reference that holds it");
			check_eq(std::string("newold"), teardown_log({
				"class T { string n = \"\"; T(string s) { n = s; } ~T() { note(n); } }",
				"T& t() { static T a = T(\"old\"); return a; } t();",
				"T& t() { static T b = T(\"new\"); return b; } t();",
			}), "the reload destroys nothing; at teardown the last constructed dies first");
		});

		test("a_debugger_stop_reads_and_writes_a_static", [this]() {
			auto eng = make_engine();
			auto& dbg = eng->debugger();
			std::mutex m;
			std::condition_variable cv;
			int stops = 0;
			bool finished = false;
			std::string failure;
			dbg.set_on_stopped([&](const jai::debug::stop_info&) {
				std::lock_guard<std::mutex> lk(m);
				++stops;
				cv.notify_all();
			});
			dbg.set_breakpoints("<script>", {4});
			dbg.set_enabled(true);
			const std::string src =
				"function tick() -> int {\n"   // 1
				"    static int count = 40;\n"  // 2
				"    count += 1;\n"             // 3
				"    return count;\n"           // 4
				"}\n"
				"tick();\n"
				"auto r = tick();\n";
			std::thread script([&] {
				try { eng->execute(src); } catch (const std::exception& e) { failure = e.what(); }
				std::lock_guard<std::mutex> lk(m);
				finished = true;
				cv.notify_all();
			});
			std::vector<std::string> seen;
			for (int stop = 1; stop <= 2; ++stop) {
				{
					std::unique_lock<std::mutex> lk(m);
					if (!cv.wait_for(lk, std::chrono::minutes(10), [&] { return stops >= stop || finished; }) || stops < stop) { break; }
				}
				std::promise<std::string> read;
				auto answer = read.get_future();
				dbg.post_command([&] {
					std::string text;
					for (const auto& v : dbg.list_locals()) { if (v.name == "count") { text = v.value; } }
					if (stop == 1) { dbg.set_variable("count", eng->make_value(100)); }
					read.set_value(text);
				});
				seen.push_back(answer.wait_for(std::chrono::minutes(10)) == std::future_status::ready ? answer.get() : "no read");
				dbg.resume();
			}
			dbg.detach();
			script.join();
			check_eq(std::string("41,101"), seen.size() == 2 ? seen[0] + "," + seen[1] : "stops: " + std::to_string(seen.size()) + " " + failure);
			check_true(failure.empty(), failure);
			if (failure.empty()) { check_eq(static_cast<int64_t>(101), eng->get_variable("r").as_int(), "the store went to the static the next call reads"); }
		});
	}
};

}

using static_local_tests = jai::foundry::tests::static_local_tests;
FOUNDRY_REGISTER(static_local_tests)
