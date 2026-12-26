// What a reload leaves alive: each version a reload replaces is freed once nothing can run it (no frame, paused coroutine, suspended
// run, function value or lambda), however the reloads arrive (a host loop whose tick imports a file, executed strings, a sleeping
// run between them), and what can still run it keeps it and runs its old code. Every case runs on the interpreter, the vm and
// the vm-reference backend; a version's liveness is read through weak pointers to its method declarations.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/script_class.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class reload_retention_tests : public suite {
public:
	reload_retention_tests() : suite("Reload Retention") {}

	enum class which { interp, vm, vm_reference };
	static constexpr which k_backends[] = { which::interp, which::vm, which::vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->import_recheck_interval(0);
		e->jaibite_cache(false);   // every reload is a new text: its cache file would be written each time and never read
		return e;
	}
	static std::string label_of(which w) { return w == which::interp ? " (interpreter)" : w == which::vm ? " (vm)" : " (vm-reference)"; }

	struct module_file {
		std::filesystem::path path;
		module_file(const engine& e, const std::string& tag) :
			path(std::filesystem::temp_directory_path() / ("jai_reload_retention_" + tag + "_" + std::to_string(reinterpret_cast<uintptr_t>(&e)) + ".jai")) {
		}
		~module_file() {
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		}
		// two writes inside one clock tick with texts of one length leave the file's time and size as they were, and the import sees no change
		void write(const std::string& text) const {
			{
				std::ofstream out(path, std::ios::binary | std::ios::trunc);
				out << text;
			}
			std::error_code ignored;
			std::filesystem::last_write_time(path, first_write + std::chrono::seconds(2 * ++writes), ignored);
		}
		std::string spelled() const { return path.generic_string(); }

	private:
		std::filesystem::file_time_type first_write {std::filesystem::file_time_type::clock::now()};
		mutable int writes {0};
	};

	// a version: the method declarations class `name` holds right after it was declared
	using version = std::vector<std::weak_ptr<function_decl>>;
	static version methods_of(engine& e, const std::string& name) {
		version result;
		if (const auto cd = detail::engine_access::get_class_definition(e, name)) {
			for (const auto& [id, overloads] : cd->script_method_overloads()) {
				for (const auto& decl : overloads) { result.push_back(decl); }
			}
		}
		return result;
	}
	static std::weak_ptr<function_decl> method_named(engine& e, const std::string& cls, std::string_view name) {
		if (const auto cd = detail::engine_access::get_class_definition(e, cls)) {
			for (const auto& [id, overloads] : cd->script_method_overloads()) {
				for (const auto& decl : overloads) { if (decl->name == name) { return decl; } }
			}
		}
		return {};
	}
	static std::weak_ptr<function_decl> constructor_of(engine& e, const std::string& cls) {
		const auto cd = std::dynamic_pointer_cast<script_class_definition>(detail::engine_access::get_class_definition(e, cls));
		return cd && !cd->get_constructor_asts().empty() ? std::weak_ptr<function_decl>(cd->get_constructor_asts().front()) : std::weak_ptr<function_decl>{};
	}
	// an engine whose runs sleep on a clock the test moves
	struct sleeping_host {
		std::shared_ptr<engine> e;
		std::chrono::nanoseconds now = std::chrono::seconds(10);
		explicit sleeping_host(which w) : e(make_for(w)) {
			e->execution_budget(0);
			stdlib::register_all(*e);
			e->time().source([this] { return now; }, [this] { return std::chrono::nanoseconds(1700000000000000000LL) + now; },
			                 [this](std::chrono::nanoseconds d) { now += d; });
		}
		void wake(script_run& run) {
			now = run.wake_at();
			run.resume();
		}
	};
	static size_t alive_in(const std::vector<version>& versions, size_t from, size_t to) {
		size_t result = 0;
		for (size_t i = from; i < to && i < versions.size(); ++i) {
			for (const auto& decl : versions[i]) { if (!decl.expired()) { ++result; } }
		}
		return result;
	}

	void forge_tests() override {
		test("a_host_loop_frees_the_versions_its_tick_imports_replaced", [this]() {
			// the host loop of the hot-reload chapter: C++ calls tick every frame, tick imports a file that changed; after 300 frames no
			// version of the first 150 is held (the parse cache keeps the last 64 texts)
			for (const which w : k_backends) {
				auto e = make_for(w);
				module_file rules(*e, "tick");
				auto write = [&](int step) {
					const std::string s = std::to_string(step);
					rules.write("class K { int f(int n) { return n + " + s + "; } int g() { return " + s + "; } }\nint drive() { K k = K(); return k.f(1) + k.g(); }\n");
				};
				write(0);
				e->execute("import \"" + rules.spelled() + "\";\nint tick() { import(\"" + rules.spelled() + "\"); return drive(); }");
				const script_value tick = e->execute("tick");
				std::vector<version> versions;
				std::string wrong;
				for (int step = 1; step <= 300; ++step) {
					write(step);
					const auto result = tick.as_function()({});
					if (!result || result.value().as_int() != 2 * step + 1) { wrong += " frame " + std::to_string(step); }
					versions.push_back(methods_of(*e, "K"));
				}
				check_eq(std::string(), wrong, "every frame runs the version it imported" + label_of(w));
				check_eq((size_t)0, alive_in(versions, 0, 150), "the first 150 versions are freed" + label_of(w));
				check_eq((size_t)2, alive_in(versions, 299, 300), "the last version stands" + label_of(w));
			}
		});

		test("a_sleeping_run_keeps_the_version_it_stands_in_and_frees_the_rest", [this]() {
			// a run sleeps inside a method, a function or a constructor of the file's first version while the file reloads 300 times; each
			// wake runs that frame's old code (its constants) and calls the newest methods, no version but the frame's own is held, and a run
			// destroyed while it sleeps lets that version go too
			for (const which w : k_backends) {
				for (const char* where : { "method", "function", "constructor" }) {
					sleeping_host h(w);
					engine& e = *h.e;
					module_file m(e, "sleeper");
					auto load = [&](int step) {   // the host hands the file's text over: a new file at each reload costs its opening, not the engine's
						const std::string s = std::to_string(step);
						e.execute_file_source(m.spelled(), "string trace;\n"
						        "class K { int f(int n) { return n + " + s + "; } int g() { return " + s + "; }\n"
						        "    void idle() { while (true) { trace += to_string(" + s + ") + \":\" + to_string(f(0)) + \" \"; sleep(1.0); } } }\n"
						        "class W { int v = 0; W() { trace += \"W\" + to_string(" + s + ") + \" \"; sleep(1.0); v = " + s + " + g_of(); } int g_of() { return K().g(); } }\n"
						        "void napper() { while (true) { trace += to_string(" + s + ") + \":\" + to_string(K().f(0)) + \" \"; sleep(1.0); } }\n"
						        "int drive() { K k = K(); return k.f(1) + k.g(); }\nint last = drive();\n");
					};
					load(0);
					const auto stands = where == std::string("method") ? method_named(e, "K", "idle") : where == std::string("constructor") ? constructor_of(e, "W") : std::weak_ptr<function_decl>{};
					const std::string body = where == std::string("method") ? "K sleeper = K(); sleeper.idle();" : where == std::string("function") ? "napper();"
					                       : "W built = W(); trace += \"built:\" + to_string(built.v) + \" \";";
					std::optional<script_run> run;
					run.emplace(e.start(body));
					std::vector<version> versions;
					std::string expected = where == std::string("constructor") ? "W0 " : "0:0 ";
					for (int step = 1; step <= 300; ++step) {
						load(step);
						versions.push_back(methods_of(e, "K"));
						if (step % 10 == 0 && where != std::string("constructor")) {
							h.wake(*run);
							expected += "0:" + std::to_string(step) + " ";
						}
					}
					const std::string label = std::string(" (") + where + ")" + label_of(w);
					check_eq((size_t)0, alive_in(versions, 0, 150), "versions 1 to 150 are freed" + label);
					if (where != std::string("function")) { check_true(!stands.expired(), "the sleeping frame's own declaration is held" + label); }
					if (where == std::string("constructor")) {   // the constructor finishes its old body: its own constant and the newest K
						h.wake(*run);
						expected += "built:300 ";
						check_true(run->done(), "the constructed run finishes" + label);
					}
					check_eq(expected, e.execute("trace").to_string(), "each wake runs the old frame against the newest methods" + label);
					check_eq((int64_t)601, e.execute("drive()").as_int(), "the last version runs" + label);
					run.reset();   // a sleeping run is destroyed without resuming; the constructor's has finished
					for (int step = 301; step <= 400; ++step) {
						load(step);
					}
					check_true(stands.expired(), "once the run is gone its version goes" + label);
				}
			}
		});

		test("what_runs_an_old_version_keeps_it_and_runs_its_old_code", [this]() {
			// a paused method coroutine, a lambda an old method made, a function value of an old function and a live instance, across 300
			// reloads: each runs the code it was made from (the instance the newest methods), and no version they do not run is held
			for (const which w : k_backends) {
				auto e = make_for(w);
				stdlib::register_all(*e);
				module_file m(*e, "kept");
				auto write = [&](int step) {
					const std::string s = std::to_string(step);
					m.write("class K { int f(int n) { return n + " + s + "; }\n"
					        "    coroutine int count() { int i = " + s + " * 1000; while (true) { yield i; i += 1; } return 0; }\n"
					        "    function<int(int)> maker() { return [](int a) { return a + " + s + " * 10; }; } }\n"
					        "int helper(int a) { return a + " + s + " * 100; }\n"
					        "int drive() { K k = K(); return k.f(1) + helper(0) / 100 + k.maker()(0) / 10; }\nint last = drive();\n");
				};
				write(0);
				e->execute_file(m.spelled());
				e->execute("K holder = K(); var co = holder.count(); co.next(); var lam = holder.maker(); var fv = helper;");
				std::vector<version> versions;
				for (int step = 1; step <= 300; ++step) {
					write(step);
					e->execute_file(m.spelled());
					versions.push_back(methods_of(*e, "K"));
				}
				const std::string label = label_of(w);
				check_eq((int64_t)1, e->execute("co.next()").as_int(), "the paused coroutine resumes its old body" + label);
				check_eq((int64_t)1, e->execute("lam(1)").as_int(), "the old method's lambda runs its old body" + label);
				check_eq((int64_t)1, e->execute("fv(1)").as_int(), "the old function's value runs its old body" + label);
				check_eq((int64_t)301, e->execute("holder.f(1)").as_int(), "the live instance calls the newest method" + label);
				check_eq((int64_t)300000, e->execute("K().count().next()").as_int(), "a new coroutine runs the newest body" + label);
				check_eq((int64_t)901, e->execute("drive()").as_int(), "the last version runs" + label);
				check_eq((size_t)0, alive_in(versions, 0, 150), "versions 1 to 150 are freed" + label);
			}
		});

		test("a_class_redefined_by_executed_strings_frees_its_old_versions", [this]() {
			// each string is its own unit; one whose declarations later strings all declared again is no longer a loaded unit, so after
			// 160 strings no version of the first 60 is held (the parse cache keeps the last 64 texts, the vm frees in batches). The live
			// instance is declared by a string of its own, which stays loaded and holds no version.
			for (const which w : k_backends) {
				for (const char* shape : { "plain", "instance", "call" }) {
					auto e = make_for(w);
					const std::string label = std::string(" (") + shape + ")" + label_of(w);
					std::vector<version> versions;
					std::string wrong;
					for (int step = 0; step < 160; ++step) {
						const std::string s = std::to_string(step);
						std::string text = "class K { int f(int n) { return n + " + s + "; } int g() { return " + s + "; } }\n";
						if (shape == std::string("call")) { text += "int drive() { K k = K(); return k.f(1) + k.g(); }\ndrive();\n"; }
						const script_value result = e->execute(text);
						if (shape == std::string("call") && result.as_int() != 2 * step + 1) { wrong += " string " + s; }
						versions.push_back(methods_of(*e, "K"));
						if (shape == std::string("instance") && step == 0) { e->execute("K kept = K();"); }
					}
					if (shape == std::string("instance")) { check_eq((int64_t)160, e->execute("kept.f(1)").as_int(), "the live instance runs the last version" + label); }
					check_eq(std::string(), wrong, "every string runs its own version" + label);
					check_eq((size_t)0, alive_in(versions, 0, 60), "the first 60 versions are freed" + label);
					check_eq((size_t)2, alive_in(versions, 159, 160), "the last version stands" + label);
				}
			}
		});

		test("a_version_the_normal_form_rewrote_is_freed_like_one_it_left_alone", [this]() {
			// f's body is rewritten (its `if (true)` is its arm), g's is not; a compiled chunk owns what it rewrote and only names what the
			// program wrote, so after 160 strings no version of the first 60 is held either way
			for (const which w : k_backends) {
				auto e = make_for(w);
				std::vector<version> versions;
				std::string wrong;
				for (int step = 0; step < 160; ++step) {
					const std::string s = std::to_string(step);
					const script_value result = e->execute("class K { int f(int n) { if (true) { return n + " + s + "; } return 0; } int g() { return " + s + "; } }\n"
					                                       "int drive() { K k = K(); return k.f(1) + k.g(); }\ndrive();\n");
					if (result.as_int() != 2 * step + 1) { wrong += " string " + s; }
					versions.push_back(methods_of(*e, "K"));
				}
				check_eq(std::string(), wrong, "every string runs its own version" + label_of(w));
				check_eq((size_t)0, alive_in(versions, 0, 60), "the first 60 versions are freed" + label_of(w));
				check_eq((size_t)2, alive_in(versions, 159, 160), "the last version stands" + label_of(w));
			}
		});

		test("methods_that_take_each_other_in_are_freed_with_their_version", [this]() {
			// each one's loop is translated again over the kinds it holds, where the other's code stands ready to come in
			auto e = make_for(which::vm);
			detail::engine_access::register_vm(*e, true);
			detail::engine_access::register_loops(*e, detail::engine_access::loops::watched);
			std::vector<version> versions;
			std::string wrong;
			for (int step = 0; step < 160; ++step) {
				const std::string s = std::to_string(step);
				const script_value result = e->execute(R"(class K {
					int walk(var n) { if (n <= 0) { return 0; } var t = 0; for (int i = 0; i < 30; ++i) { if (i == 3) { t += down(n - 1); } else { t += i; } } return t; }
					int down(var n) { if (n <= 0) { return )" + s + R"(; } var t = 0; for (int i = 0; i < 30; ++i) { if (i == 3) { t += walk(n - 1); } else { t += i; } } return t; }
				}
				int drive() { K k = K(); return k.walk(3) + k.down(4); }
				drive();)");
				if (result.as_int() != 7 * 432 + 2 * step) { wrong += " string " + s + ": " + std::to_string(result.as_int()); }
				versions.push_back(methods_of(*e, "K"));
			}
			check_eq(std::string(), wrong, "every string runs its own version");
			check_true(detail::engine_access::cells_counters(*e).observed_forms > 0, "a loop was translated again");
			check_eq((size_t)0, alive_in(versions, 0, 60), "the first 60 versions are freed");
			check_eq((size_t)2, alive_in(versions, 159, 160), "the last version stands");
		});

		test("a_class_body_a_later_string_replaced_no_longer_rejects_a_reload", [this]() {
			// a string's class calls g(int); a file then changes g's parameters. While that class is current its call rejects the
			// reload; once a later string declared the class again (or the file's text itself), the dead body checks against nothing.
			// A function another string overloads under other parameters is still current and still rejects it.
			for (const which w : k_backends) {
				for (int replaced = 0; replaced < 3; ++replaced) {
					auto e = make_for(w);
					module_file m(*e, "callee");
					m.write("int g(int a) { return a; }\n");
					e->execute_file(m.spelled());
					if (replaced == 2) {
						e->execute("int h(int a) { return g(a); }");
						e->execute("int h(string s) { return 2; }");
					} else {
						e->execute("class K { int f() { return g(1); } }");
						if (replaced == 1) { e->execute("class K { int f() { return 7; } }"); }
					}
					m.write("int g(int a, int b) { return a + b; }\n");
					std::string verdict = "accepted";
					try { e->execute_file(m.spelled()); } catch (const std::exception& ex) { verdict = ex.what(); }
					const std::string label = (replaced == 0 ? " (current class)" : replaced == 1 ? " (replaced class)" : " (overloaded function)") + label_of(w);
					if (replaced == 1) {
						check_eq(std::string("accepted"), verdict, "the reload" + label);
						check_eq((int64_t)12, e->execute("g(5, 7) + 0 * K().f()").as_int(), "the reloaded file and the live class run" + label);
					} else {
						check_true(verdict.find("'g' expects 2 argument(s), got 1") != std::string::npos, "the reload is rejected" + label + ": " + verdict);
						check_eq((int64_t)5, e->execute("g(5)").as_int(), "the old g still runs" + label);
					}
				}
			}
		});
	}
};

}

using reload_retention_tests = jai::foundry::tests::reload_retention_tests;
FOUNDRY_REGISTER(reload_retention_tests)
