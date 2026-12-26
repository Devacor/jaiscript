// engine::make(jai::strict_parallel): a parallel body calls only the host bindings marked jai::parallel. Every route into host code is
// refused before the native code runs, on every backend and with one worker too; the library's own bindings keep their marks
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
using call_count = std::shared_ptr<std::atomic<int64_t>>;

struct strict_meter {
	int64_t v = 0;
	std::function<int64_t(int64_t)> hook;
};
struct strict_sub_meter : strict_meter {};
struct strict_sealed { int64_t v = 0; };
struct strict_yard { int64_t v = 0; };
struct strict_copied {
	explicit strict_copied(call_count a_calls = {}) : calls(std::move(a_calls)) {}
	strict_copied(const strict_copied& a_other) : calls(a_other.calls) { if (calls) { ++*calls; } }
	call_count calls;
};
struct strict_unbound { int64_t v = 0; };

// Where a host class's own code runs: off the calling thread, or on it. meet() holds a thread at its first element until another has come
struct thread_watch {
	std::thread::id caller = std::this_thread::get_id();
	std::atomic<int64_t> copies_there{0}, deaths_there{0}, deaths_here{0};
	std::mutex lock;
	std::set<std::thread::id> met;
	bool there() const { return std::this_thread::get_id() != caller; }
	void meet() {
		const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		for (;;) {
			{
				std::lock_guard<std::mutex> held(lock);
				met.insert(std::this_thread::get_id());
				if (met.size() > 1) { return; }
			}
			if (std::chrono::steady_clock::now() > give_up) { return; }
			std::this_thread::yield();
		}
	}
};
struct watched_part {
	thread_watch* watch = nullptr;   // null: a temporary the host made and moved from
	int64_t v = 1;
	explicit watched_part(thread_watch* a_watch = nullptr) : watch(a_watch) {}
	watched_part(const watched_part& a_other) : watch(a_other.watch), v(a_other.v) { if (watch && watch->there()) { ++watch->copies_there; } }
	~watched_part() { if (watch) { ++(watch->there() ? watch->deaths_there : watch->deaths_here); } }
};
struct watched_wide : watched_part { using watched_part::watched_part; };
struct part_shelf {
	std::shared_ptr<watched_part> kept;
	watched_part& part() const { return *kept; }
	std::shared_ptr<watched_part> made() const { return std::make_shared<watched_part>(kept->watch); }
};

// The copy of a callable that runs `act`, counted from 0; -1: none does
struct copy_watch {
	int left = -1;
	std::function<void()> act;
};
struct watched_callable {   // its moves are copies
	watched_callable(call_count a_calls, std::shared_ptr<copy_watch> a_watch) : calls(std::move(a_calls)), watch(std::move(a_watch)) {}
	watched_callable(const watched_callable& a_other) : calls(a_other.calls), watch(a_other.watch) {
		if (watch->left >= 0 && watch->left-- == 0) { watch->act(); }
	}
	call_count calls;
	std::shared_ptr<copy_watch> watch;
};
struct watched_typed : watched_callable {
	using watched_callable::watched_callable;
	std::string operator()() const { ++*calls; return "typed"; }
};
struct watched_variadic : watched_callable {
	using watched_callable::watched_callable;
	int64_t operator()(jai::engine&, std::span<const script_value>) const { ++*calls; return 1; }
};
struct watched_vector : watched_callable {
	using watched_callable::watched_callable;
	checked_result<script_value> operator()(const std::vector<script_value>&) const { ++*calls; return script_value(std::monostate{}, nullptr); }
};
struct watched_echo : watched_callable {
	using watched_callable::watched_callable;
	int64_t operator()(int64_t a) const { ++*calls; return a; }
};
struct watched_method : watched_callable {
	using watched_callable::watched_callable;
	int64_t operator()(const strict_meter&, int64_t a) const { ++*calls; return a; }
};
struct watched_getter : watched_callable {
	using watched_callable::watched_callable;
	int64_t operator()(const strict_meter& m) const { ++*calls; return m.v; }
};
}

class strict_parallel_tests : public suite {
public:
	strict_parallel_tests() : suite("Strict Parallel") {}

	enum class which { interp, vm, vm_reference };
	static constexpr which backends[] = { which::interp, which::vm, which::vm_reference };

	static std::string tag(which w, size_t workers = 0) {
		return std::string(w == which::interp ? ": interpreter" : w == which::vm ? ": vm" : ": vm-reference") + (workers ? ", " + std::to_string(workers) + " workers" : "");
	}

	static std::shared_ptr<engine> make_for(which w, bool strict, size_t workers = 8) {
		auto e = strict ? engine::make(strict_parallel) : engine::make();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(workers);
		return e;
	}

	static std::string outcome(engine& e, const std::string& program) {
		try { return e.execute(program).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}
	// the body over 0 .. 63, then their sum
	static std::string over(const std::string& body) {
		return "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }\nparallel_for (auto& x : xs) { " + body + " }\nint sum = 0; for (int x : xs) { sum += x; } sum;";
	}
	static std::string summed(const std::string& body) {
		return "int run_it() { array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }\nparallel_for (auto& x : xs) { " + body + " }\nint sum = 0; for (int x : xs) { sum += x; } return sum; }\nrun_it();";
	}
	void refused(engine& e, const std::string& program, const std::string& text, const std::string& what) {
		const std::string got = outcome(e, program);
		check_true(got.rfind("throw:", 0) == 0 && got.find(text) != std::string::npos, what + " (" + got + ")");
	}

	enum class route { typed, variadic, vector_form };
	static constexpr route routes[] = { route::typed, route::variadic, route::vector_form };
	static std::string tag(route r, bool strict, int copy) {
		return std::string(r == route::typed ? ", typed" : r == route::variadic ? ", variadic" : ", vector form") + (strict ? ", strict" : ", default") + ", copy " + std::to_string(copy);
	}
	template<typename... Options>
	static void add_watched(engine& e, route r, const std::string& name, const call_count& calls, const std::shared_ptr<copy_watch>& watch, Options... options) {
		if (r == route::typed) {
			watched_typed fn(calls, watch);
			e.add_function(name, fn, options...);
		} else if (r == route::variadic) {
			watched_variadic fn(calls, watch);
			e.add_variadic_function(name, fn, options...);
		} else {
			watched_vector fn(calls, watch);
			e.add_variadic_function(name, fn, options...);
		}
	}
	// false: the copy that throws ended it
	static bool finished(const std::function<void()>& registration, copy_watch& watch) {
		bool result = true;
		try { registration(); } catch (const std::exception& error) {
			if (std::string(error.what()) != "copy stopped") { throw; }
			result = false;
		}
		watch.left = -1;
		return result;
	}

	// one binding of every kind, none of them marked but the constructors of Meter and Sub, without which a body has no object to call
	static void bind_unmarked(engine& e, const call_count& calls) {
		e.add_function("record", [calls](int64_t a) -> int64_t { ++*calls; return a; });
		e.add_function("tick", [calls]() -> int64_t { ++*calls; return 1; });
		e.add_function("tools::record", [calls](int64_t a) -> int64_t { ++*calls; return a; });
		e.add_variadic_function("gather", [calls](jai::engine&, std::span<const script_value>) -> int64_t { ++*calls; return 1; });
		e.add_variadic_function("gather_raw", [calls, raw = &e](const std::vector<script_value>&) -> script_value { ++*calls; return script_value(int64_t(1), raw); });
		dynamic_binder<strict_meter>(e, "Meter").constructor<>(jai::parallel)
			.method("read", [calls](const strict_meter& m) -> int64_t { ++*calls; return m.v; })
			.method("bump", [calls](strict_meter& m) { ++*calls; ++m.v; })
			.method("+", [calls](const strict_meter& m, int64_t a) -> int64_t { ++*calls; return m.v + a; })
			.method("to_string", [calls](const strict_meter&) -> std::string { ++*calls; return "meter"; })
			.static_method("fresh", [calls](int64_t a) -> int64_t { ++*calls; return a; })
			.property("level", [calls](const strict_meter& m) -> int64_t { ++*calls; return m.v; }, [calls](strict_meter& m, int64_t a) { ++*calls; m.v = a; })
			.property("v", &strict_meter::v)
			.property("hook", &strict_meter::hook)
			.build();
		dynamic_binder<strict_sub_meter>(e, "Sub").constructor<>(jai::parallel).base_class<strict_meter>().build();
		dynamic_binder<strict_sealed>(e, "Sealed").constructor<>().property("v", &strict_sealed::v).build();
		dynamic_binder<strict_yard>(e, "yard::Sealed").constructor<>().build();
	}

	static constexpr const char* fresh = "Part fresh() { Part p; p = shelf.part(); return p; }\n";   // an object of the script's own that names the watch
	static constexpr const char* filled = "array<array<Part>> rows; array<Part> parts; void fill() { for (int i = 0; i < 64; ++i) { array<Part> r; r.push(fresh()); rows.push(r); parts.push(fresh()); } } fill();";
	static void bind_shelf(engine& e, thread_watch& watch) {
		e.add_function("meet", [&watch]() { watch.meet(); }, jai::parallel);
		dynamic_binder<part_shelf>(e, "Shelf").method("part", &part_shelf::part, jai::parallel).method("made", &part_shelf::made, jai::parallel).build();
		e.add_global("shelf", e.make_object<part_shelf>(part_shelf{ std::make_shared<watched_part>(&watch) }));
	}
	// Part: no mark in a strict engine, a jai::serial constructor in the default one
	static void bind_watched(engine& e, thread_watch& watch, bool strict) {
		if (strict) {
			dynamic_binder<watched_part>(e, "Part").constructor<>().property("v", &watched_part::v).build();
		} else {
			dynamic_binder<watched_part>(e, "Part").constructor<>(jai::serial).property("v", &watched_part::v).build();
		}
		bind_shelf(e, watch);
	}

	void forge_tests() override {
		test("the_default_mode_runs_what_nobody_marked", [this]() {
			for (which w : backends) {
				auto calls = std::make_shared<std::atomic<int64_t>>(0);
				auto e = make_for(w, false);
				bind_unmarked(*e, calls);
				check_eq(std::string("2272"), outcome(*e, summed("Meter m; m.v = record(x); x = m.read() + tick() - tick() + (m + 0) - m.level + Sub().read() + Sealed().v + Meter::fresh(4);")), "unmarked" + tag(w));
				check_eq(int64_t(64 * 8), calls->load(), "native calls" + tag(w));
				e->add_function("marked", [](int64_t a) -> int64_t { return a; }, jai::parallel);
				check_eq(std::string("2016"), outcome(*e, over("x = marked(x);")), "jai::parallel changes nothing" + tag(w));
			}
		});

		test("a_strict_engine_refuses_every_unmarked_route", [this]() {
			struct form { const char* name; const char* body; const char* text; };
			static const form forms[] = {
				{ "a free function", "x = record(x);", "host function 'record' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "one with no parameters", "x = tick();", "host function 'tick' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a variadic function", "x = gather(x, 1);", "host function 'gather' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a raw function", "x = gather_raw(x, 1);", "host function 'gather_raw' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a namespaced function", "x = tools::record(x);", "host function 'tools::record' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a const method", "Meter m; x = m.read();", "C++ method 'read' of 'Meter' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a non-const method", "Meter m; m.bump();", "C++ method 'bump' of 'Meter' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "an inherited method", "Sub s; x = s.read();", "C++ method 'read' of 'Sub' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "an operator", "Meter m; x = m + x;", "C++ method '+' of 'Meter' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "to_string", "Meter m; x = to_string(m).size();", "not marked jai::parallel" },
				{ "a static method", "x = Meter::fresh(x);", "C++ static method 'Meter::fresh' is not marked jai::parallel and cannot be called in a parallel body of a strict_parallel engine" },
				{ "a property's getter", "Meter m; x = m.level;", "C++ property 'level' of 'Meter' is not marked jai::parallel and cannot be used in a parallel body of a strict_parallel engine" },
				{ "a property's setter", "Meter m; m.level = x;", "C++ property 'level' of 'Meter' is not marked jai::parallel and cannot be used in a parallel body of a strict_parallel engine" },
				{ "a member that holds a callable", "Meter m; var h = m.hook;", "C++ property 'hook' of 'Meter' is not marked jai::parallel and cannot be used in a parallel body of a strict_parallel engine" },
				{ "a constructor", "Sealed s; x = 1;", "C++ class 'Sealed' has a constructor not marked jai::parallel and cannot be constructed in a parallel body of a strict_parallel engine" },
				{ "a namespaced class's constructor", "var s = yard::Sealed(); x = 1;", "C++ class 'yard::Sealed' has a constructor not marked jai::parallel and cannot be constructed in a parallel body of a strict_parallel engine" },
				{ "a script class over the C++ class", "Over o; x = 1;", "class 'Over' has a C++ base 'Sealed' with a constructor not marked jai::parallel and cannot be constructed in a parallel body of a strict_parallel engine" },
				{ "a function a variable holds", "x = held(x);", "" },
				{ "a function passed as a value", "array<int> two = [2, 1]; two.sort(record); x = two[0];", "" },
			};
			for (const form& f : forms) {
				for (which w : backends) {
					for (size_t workers : { size_t(1), size_t(8) }) {
						auto calls = std::make_shared<std::atomic<int64_t>>(0);
						auto e = make_for(w, true, workers);
						bind_unmarked(*e, calls);
						e->execute("class Over : Sealed { int w = 1; Over() : super() {} }\nfunction held = record;");
						refused(*e, over(f.body), f.text, f.name + tag(w, workers));
						check_eq(int64_t(0), calls->load(), std::string(f.name) + ": the native code did not run" + tag(w, workers));
					}
				}
			}
		});

		test("a_strict_engine_runs_what_is_marked", [this]() {
			for (which w : backends) {
				for (size_t workers : { size_t(1), size_t(8) }) {
					auto calls = std::make_shared<std::atomic<int64_t>>(0);
					auto e = make_for(w, true, workers);
					e->add_function("record", [calls](int64_t a) -> int64_t { ++*calls; return a; }, jai::parallel);
					e->add_function("tools::record", [calls](int64_t a) -> int64_t { ++*calls; return a; }, jai::parallel);
					e->add_variadic_function("gather", [calls](jai::engine&, std::span<const script_value>) -> int64_t { ++*calls; return 1; }, jai::parallel);
					dynamic_binder<strict_meter>(*e, "Meter").constructor<>(jai::parallel)
						.method("read", [calls](const strict_meter& m) -> int64_t { ++*calls; return m.v; }, jai::parallel)
						.method("bump", [calls](strict_meter& m) { ++*calls; ++m.v; }, jai::parallel)
						.static_method("fresh", [calls](int64_t a) -> int64_t { ++*calls; return a; }, jai::parallel)
						.property("level", [calls](const strict_meter& m) -> int64_t { ++*calls; return m.v; }, [calls](strict_meter& m, int64_t a) { ++*calls; m.v = a; }, jai::parallel)
						.property("v", &strict_meter::v)
						.build();
					check_eq(std::string("2080"), outcome(*e, over("Meter m; m.v = record(x); m.bump(); m.level = m.level + gather(1, 2) - tools::record(1); x = Meter::fresh(m.read());")), "marked" + tag(w, workers));
					check_eq(int64_t(64 * 8), calls->load(), "native calls" + tag(w, workers));
				}
			}
		});

		test("serial_is_refused_in_both_modes", [this]() {
			for (which w : backends) {
				for (bool strict : { false, true }) {
					auto calls = std::make_shared<std::atomic<int64_t>>(0);
					auto e = make_for(w, strict);
					e->add_function("record", [calls](int64_t a) -> int64_t { ++*calls; return a; }, jai::serial);
					dynamic_binder<strict_meter>(*e, "Meter").constructor<>(jai::parallel)
						.method("read", [calls](const strict_meter& m) -> int64_t { ++*calls; return m.v; }, jai::serial).static_method("fresh", [calls]() -> int64_t { ++*calls; return 1; }, jai::serial).build();
					dynamic_binder<strict_sub_meter>(*e, "Sub").constructor<>(jai::parallel).base_class<strict_meter>().build();
					dynamic_binder<strict_sealed>(*e, "Sealed").constructor<>(jai::serial).build();
					const std::string mode = (strict ? " strict" : " default") + tag(w);
					refused(*e, over("x = record(x);"), "host function 'record' is marked jai::serial and cannot be called in a parallel body", "a function" + mode);
					refused(*e, over("Meter m; x = m.read();"), "C++ method 'read' of 'Meter' is marked jai::serial and cannot be called in a parallel body", "a method" + mode);
					refused(*e, over("x = Meter::fresh();"), "C++ static method 'Meter::fresh' is marked jai::serial and cannot be called in a parallel body", "a static method" + mode);
					refused(*e, over("x = Sub::fresh();"), "C++ static method 'Sub::fresh' is marked jai::serial and cannot be called in a parallel body", "an inherited static method" + mode);
					refused(*e, over("Sealed s; x = 1;"), "C++ class 'Sealed' has a constructor marked jai::serial and cannot be constructed in a parallel body", "a constructor" + mode);
					check_eq(int64_t(0), calls->load(), "native calls" + mode);
				}
			}
		});

		test("a_name_is_parallel_when_every_overload_of_it_is", [this]() {
			for (which w : backends) {
				for (int marked = 0; marked < 4; ++marked) {   // bit 0: the first registration is marked, bit 1: the second
					auto calls = std::make_shared<std::atomic<int64_t>>(0);
					auto e = make_for(w, true);
					const auto one = [calls](int64_t a) -> int64_t { ++*calls; return a; };
					const auto two = [calls](int64_t a, int64_t b) -> int64_t { ++*calls; return a + b; };
					if (marked & 1) { e->add_function("mix", one, jai::parallel); } else { e->add_function("mix", one); }
					if (marked & 2) { e->add_function("mix", two, jai::parallel); } else { e->add_function("mix", two); }
					const std::string what = "marks " + std::to_string(marked) + tag(w);
					if (marked == 3) {
						check_eq(std::string("2016"), outcome(*e, over("x = mix(mix(x), 0);")), what);
					} else {
						refused(*e, over("x = mix(x);"), "host function 'mix' is not marked jai::parallel", "one argument, " + what);
						refused(*e, over("x = mix(x, 0);"), "host function 'mix' is not marked jai::parallel", "two arguments, " + what);
						check_eq(int64_t(0), calls->load(), "native calls, " + what);
					}
				}
			}
		});

		test("a_method_overload_never_lets_an_unmarked_sibling_through", [this]() {
			for (which w : backends) {
				for (bool marked_first : { true, false }) {
					auto calls = std::make_shared<std::atomic<int64_t>>(0);
					auto e = make_for(w, true);
					dynamic_binder<strict_meter> binder(*e, "Meter");
					binder.constructor<>(jai::parallel);
					const auto marked = [&]() {
						binder.method("at", [](const strict_meter&, int64_t a) -> int64_t { return a; }, jai::parallel);
						binder.method("pick", [](const strict_meter&, int64_t a) -> int64_t { return a; }, jai::parallel);
						binder.method("level", [](const strict_meter& m) -> int64_t { return m.v; }, jai::parallel);
						binder.method("mixed", [](const strict_meter&, int64_t a) -> int64_t { return a; }, jai::parallel);
					};
					const auto unmarked = [&]() {
						binder.method("at", [calls](const strict_meter&, const std::string&) -> int64_t { ++*calls; return 0; });
						binder.method("pick", [calls](const strict_meter&, int64_t a, int64_t) -> int64_t { ++*calls; return a; });
						binder.method("level", [calls](strict_meter& m, int64_t a) { ++*calls; m.v = a; });
						binder.method("mixed", [calls](strict_meter&, const std::string&) -> int64_t { ++*calls; return 0; });
					};
					if (marked_first) { marked(); unmarked(); } else { unmarked(); marked(); }
					binder.build();
					const std::string what = (marked_first ? ", marked first" : ", unmarked first") + tag(w);
					refused(*e, over("Meter m; x = m.at(x);"), "C++ method 'at' of 'Meter' is not marked jai::parallel", "const overloads of one argument count, the marked one's type" + what);
					refused(*e, over("Meter m; x = m.at(\"a\");"), "C++ method 'at' of 'Meter' is not marked jai::parallel", "const overloads of one argument count, the unmarked one's type" + what);
					check_eq(std::string("2016"), outcome(*e, over("Meter m; x = m.pick(x);")), "another argument count, marked" + what);
					refused(*e, over("Meter m; x = m.pick(x, 1);"), "C++ method 'pick' of 'Meter' is not marked jai::parallel", "another argument count, unmarked" + what);
					check_eq(std::string("0"), outcome(*e, over("Meter m; x = m.level();")), "const beside non-const, marked" + what);
					refused(*e, over("Meter m; m.level(3);"), "C++ method 'level' of 'Meter' is not marked jai::parallel", "const beside non-const, unmarked" + what);
					refused(*e, over("Meter m; x = m.mixed(x);"), "C++ method 'mixed' of 'Meter' is not marked jai::parallel", "const beside non-const of one argument count" + what);
					check_eq(int64_t(0), calls->load(), "native calls" + what);
				}
			}
		});

		test("an_override_answers_for_itself", [this]() {
			for (which w : backends) {
				auto e = make_for(w, true);
				dynamic_binder<strict_meter>(*e, "Meter").constructor<>(jai::parallel)
					.method("opened", [](const strict_meter&) -> int64_t { return 1; }).method("closed", [](const strict_meter&) -> int64_t { return 1; }, jai::parallel).build();
				dynamic_binder<strict_sub_meter>(*e, "Sub").constructor<>(jai::parallel).base_class<strict_meter>()
					.method("opened", [](const strict_sub_meter&) -> int64_t { return 2; }, jai::parallel).method("closed", [](const strict_sub_meter&) -> int64_t { return 2; }).build();
				check_eq(std::string("128"), outcome(*e, over("Sub s; x = s.opened();")), "marked over unmarked" + tag(w));
				refused(*e, over("Meter m; x = m.opened();"), "C++ method 'opened' of 'Meter' is not marked jai::parallel", "the unmarked base" + tag(w));
				refused(*e, over("Sub s; x = s.closed();"), "C++ method 'closed' of 'Sub' is not marked jai::parallel", "unmarked over marked" + tag(w));
				check_eq(std::string("64"), outcome(*e, over("Meter m; x = m.closed();")), "the marked base" + tag(w));
			}
		});

		test("registering_again_replaces_the_mark", [this]() {
			for (which w : backends) {
				auto e = make_for(w, true);
				const auto one = [](int64_t a) -> int64_t { return a; };
				e->add_function("again", one, jai::parallel);
				check_eq(std::string("2016"), outcome(*e, summed("x = again(x);")), "marked" + tag(w));
				e->execute("function old = again;");
				e->add_function("again", one);
				refused(*e, "run_it();", "host function 'again' is not marked jai::parallel", "marked, then not: the loop admitted before asks again" + tag(w));
				refused(*e, over("x = old(x);"), "", "a variable that holds the old callable" + tag(w));
				e->add_function("again", one, jai::serial);
				refused(*e, "run_it();", "host function 'again' is marked jai::serial", "then serial" + tag(w));
				e->add_function("again", one, jai::parallel);
				check_eq(std::string("2016"), outcome(*e, "run_it();"), "then marked" + tag(w));

				dynamic_binder<strict_meter>(*e, "Meter").constructor<>().constructor<>(jai::parallel)
					.method("gained", [](const strict_meter&) -> int64_t { return 1; }).method("gained", [](const strict_meter&) -> int64_t { return 2; }, jai::parallel)
					.method("lost", [](const strict_meter&) -> int64_t { return 1; }, jai::parallel).method("lost", [](const strict_meter&) -> int64_t { return 2; }).build();
				check_eq(std::string("128"), outcome(*e, over("Meter m; x = m.gained();")), "a method marked the second time" + tag(w));
				refused(*e, over("Meter m; x = m.lost();"), "C++ method 'lost' of 'Meter' is not marked jai::parallel", "a method marked the first time" + tag(w));
				dynamic_binder<strict_sealed>(*e, "Sealed").constructor<>(jai::parallel).constructor<>().build();
				refused(*e, over("Sealed s; x = 1;"), "C++ class 'Sealed' has a constructor not marked jai::parallel", "a constructor marked the first time" + tag(w));

				auto lax = make_for(w, false);
				lax->add_function("again", one, jai::serial);
				refused(*lax, summed("x = again(x);"), "host function 'again' is marked jai::serial", "default mode, serial" + tag(w));
				lax->add_function("again", one);
				check_eq(std::string("2016"), outcome(*lax, "run_it();"), "default mode, no longer serial" + tag(w));
			}
		});

		test("a_registration_that_fails_leaves_nothing_for_the_next", [this]() {
			for (which w : { which::interp, which::vm }) {
				for (route r : routes) {
					for (bool strict : { true, false }) {
						for (int copy = -1; copy < 3; ++copy) {
							auto calls = std::make_shared<std::atomic<int64_t>>(0);
							auto watch = std::make_shared<copy_watch>(copy_watch{ copy, []() { throw std::runtime_error("copy stopped"); } });
							auto e = make_for(w, strict, 1);
							const bool made = finished([&]() {
								if (strict) { add_watched(*e, r, "never", calls, watch, jai::parallel); } else { add_watched(*e, r, "never", calls, watch, jai::serial); }
							}, *watch);
							const std::string what = tag(r, strict, copy) + tag(w);
							if (copy < 1) { check_eq(copy < 0, made, "the copy stops the registration" + what); }
							e->add_function_with_arity("next_binding", [calls, raw = e.get()](const std::vector<script_value>&) -> script_value { ++*calls; return script_value(int64_t(7), raw); }, 0);
							if (strict) {
								refused(*e, over("x = next_binding();"), "host function 'next_binding' is not marked jai::parallel", "the next one" + what);
							} else {
								check_eq(std::string("448"), outcome(*e, over("x = next_binding();")), "the next one" + what);
							}
							check_eq(int64_t(strict ? 0 : 64), calls->load(), "native calls" + what);
							check_eq(std::string("7"), outcome(*e, "int n = next_binding(); n;"), "the next one's result is its own" + what);
						}
					}
				}
			}
		});

		test("a_callable_that_registers_another_while_it_is_copied", [this]() {
			for (which w : { which::interp, which::vm }) {
				for (route r : routes) {
					for (bool strict : { true, false }) {
						for (bool outer_marked : { true, false }) {
							for (int copy = 0; copy < 3; ++copy) {
								auto outer_calls = std::make_shared<std::atomic<int64_t>>(0);
								auto inner_calls = std::make_shared<std::atomic<int64_t>>(0);
								auto e = make_for(w, strict);
								bool inner_made = false;
								auto watch = std::make_shared<copy_watch>(copy_watch{ copy, [&]() {
									inner_made = true;
									const auto inner = [inner_calls]() -> int64_t { ++*inner_calls; return 1; };
									if (outer_marked) { e->add_function("inner", inner); } else if (strict) { e->add_function("inner", inner, jai::parallel); } else { e->add_function("inner", inner, jai::serial); }
								} });
								if (!outer_marked) { add_watched(*e, r, "outer", outer_calls, watch); } else if (strict) { add_watched(*e, r, "outer", outer_calls, watch, jai::parallel); } else { add_watched(*e, r, "outer", outer_calls, watch, jai::serial); }
								watch->left = -1;
								const std::string what = (outer_marked ? ", the outer one marked" : ", the inner one marked") + tag(r, strict, copy) + tag(w);
								if (copy == 0) { check_true(inner_made, "the first copy registers" + what); }
								const auto judged = [&](const std::string& name, bool marked, const call_count& calls) {
									const bool runs = marked == strict;
									if (runs) {
										check_eq(std::string("2016"), outcome(*e, over(name + "();")), name + what);
									} else {
										refused(*e, over(name + "();"), "host function '" + name + (strict ? "' is not marked jai::parallel" : "' is marked jai::serial"), name + what);
									}
									check_eq(int64_t(runs ? 64 : 0), calls->load(), name + ", native calls" + what);
								};
								judged("outer", outer_marked, outer_calls);
								if (inner_made) { judged("inner", !outer_marked, inner_calls); }
							}
						}
					}
				}
			}
		});

		test("a_replacement_that_fails_leaves_the_old_binding_its_mark", [this]() {
			for (which w : { which::interp, which::vm }) {
				for (int copy = -1; copy < 5; ++copy) {
					auto old_calls = std::make_shared<std::atomic<int64_t>>(0);
					auto new_calls = std::make_shared<std::atomic<int64_t>>(0);
					auto watch = std::make_shared<copy_watch>(copy_watch{ -1, []() { throw std::runtime_error("copy stopped"); } });
					auto e = make_for(w, true);
					const auto replaced = [&](const auto& registration) {
						watch->left = copy;
						return finished(registration, *watch);
					};
					e->add_function("again", [old_calls](int64_t a) -> int64_t { ++*old_calls; return a; });
					watched_echo echo(new_calls, watch);
					watched_method read(new_calls, watch);
					watched_getter level(new_calls, watch);
					const auto store = [](strict_meter& m, int64_t a) { m.v = a; };
					const bool function_made = replaced([&]() { e->add_function("again", echo, jai::parallel); });
					dynamic_binder<strict_meter> binder(*e, "Meter");
					binder.constructor<>(jai::parallel)
						.static_method("fresh", [old_calls](int64_t a) -> int64_t { ++*old_calls; return a; })
						.method("read", [old_calls](const strict_meter&, int64_t a) -> int64_t { ++*old_calls; return a; })
						.property("level", [old_calls](const strict_meter& m) -> int64_t { ++*old_calls; return m.v; }, store)
						.property("v", &strict_meter::v);
					const bool static_made = replaced([&]() { binder.static_method("fresh", echo, jai::parallel); });
					const bool method_made = replaced([&]() { binder.method("read", read, jai::parallel); });
					const bool property_made = replaced([&]() { binder.property("level", level, store, jai::parallel); });
					binder.build();
					const auto judged = [&](bool made, const std::string& body, const std::string& name) {
						const std::string what = name + ", copy " + std::to_string(copy) + tag(w);
						if (copy < 1) { check_eq(copy < 0, made, "the copy stops the replacement: " + what); }
						if (made) {
							check_eq(std::string("2016"), outcome(*e, over(body)), what);
						} else {
							refused(*e, over(body), "not marked jai::parallel", what);
						}
					};
					judged(function_made, "x = again(x);", "a function");
					judged(static_made, "x = Meter::fresh(x);", "a static method");
					judged(method_made, "Meter m; x = m.read(x);", "a method");
					judged(property_made, "Meter m; m.v = x; x = m.level;", "a property");
					check_eq(int64_t(0), old_calls->load(), "the old, unmarked code never ran, copy " + std::to_string(copy) + tag(w));
				}
			}
		});

		test("copies_and_conversions_are_host_code_too", [this]() {
			for (which w : backends) {
				for (bool marked : { false, true }) {
					auto calls = std::make_shared<std::atomic<int64_t>>(0);
					auto e = make_for(w, true);
					const auto from = [calls](const script_value& a) -> strict_unbound { ++*calls; return strict_unbound{ a.as_int() }; };
					const auto to = [calls, raw = e.get()](const strict_unbound& a) -> script_value { ++*calls; return script_value(a.v, raw); };
					if (marked) { e->add_custom_conversion<strict_unbound>(from, to, jai::parallel); } else { e->add_custom_conversion<strict_unbound>(from, to); }
					e->add_function("made", [](int64_t a) -> strict_unbound { return strict_unbound{ a }; }, jai::parallel);
					if (marked) {
						check_eq(std::string("2016"), outcome(*e, over("var y = made(x);")), "a marked conversion" + tag(w));
						check_eq(int64_t(64), calls->load(), "conversions" + tag(w));
					} else {
						refused(*e, over("var y = made(x);"), "a custom conversion not marked jai::parallel cannot run in a parallel body of a strict_parallel engine", "an unmarked conversion" + tag(w));
						check_eq(int64_t(0), calls->load(), "no conversion ran" + tag(w));
					}
				}
				auto calls = std::make_shared<std::atomic<int64_t>>(0);
				auto e = make_for(w, true);
				dynamic_binder<strict_copied>(*e, "Copied").constructor<>().build();
				e->add_function("shared_one", [calls]() { return std::make_shared<strict_copied>(calls); }, jai::parallel);
				refused(*e, over("auto a = shared_one(); Copied b = a; x = 1;"), "", "a copy constructor" + tag(w));
				check_eq(int64_t(0), calls->load(), "no copy ran" + tag(w));
			}
		});

		test("an_object_of_a_class_a_body_may_not_construct_dies_on_the_calling_thread", [this]() {
			struct drop { const char* name; const char* rows; const char* body; int64_t deaths; };
			static const drop drops[] = {
				{ "an array cleared", "array<Part> r; r.push(fresh());", "row.clear();", 64 },
				{ "an array popped", "array<Part> r; r.push(fresh()); r.push(fresh());", "row.pop();", 64 },
				{ "an array given an empty one", "array<Part> r; r.push(fresh());", "row = [];", 64 },
				{ "a map cleared", "map<string, Part> r; r[\"a\"] = fresh();", "row.clear();", 64 },
				{ "script objects that hold one", "array<Held> r; Held h; h.p = shelf.part(); r.push(h);", "row.clear();", 64 },
				{ "a handle a call made", "array<int> r;", "auto s = shelf.made(); row.push(s.v);", 64 },
				{ "handles in a list of the body's own", "array<int> r;", "array<shared_ptr<Part>> a; a.push(shelf.made()); a.push(shelf.made());", 128 },
				{ "one thrown and caught", "array<int> r;", "try { throw shelf.made(); } catch (var e) { }", 64 },
			};
			for (const drop& d : drops) {
				for (which w : backends) {
					for (bool strict : { true, false }) {
						const std::string where = d.name + tag(w) + (strict ? ", strict" : ", serial");
						thread_watch watch;
						auto e = make_for(w, strict);
						bind_watched(*e, watch, strict);
						const std::string rows = d.rows;
						const std::string type = rows.substr(0, rows.find(" r;"));
						e->execute(std::string(fresh) + "class Held { Part p; int k = 0; } array<" + type + "> rows; void fill() { for (int i = 0; i < 64; ++i) { " + rows + " rows.push(r); } } fill();");
						watch.deaths_here = 0;
						check_eq(std::string("0"), outcome(*e, std::string("parallel_for (auto& row : rows) { meet(); ") + d.body + " } 0;"), where);
						check_eq(int64_t(0), watch.deaths_there.load(), "died on a worker: " + where);
						check_eq(d.deaths, watch.deaths_here.load(), "died on the calling thread: " + where);
					}
				}
			}
		});

		test("a_constructor_a_body_may_not_call_covers_the_copy", [this]() {
			struct copied { const char* name; const char* loop; };
			static const copied copies[] = {
				{ "an element read by value", "parallel_for (auto& row : rows) { meet(); auto p = row[0]; }" },
				{ "an element pushed again", "parallel_for (auto& row : rows) { meet(); row.push(row[0]); }" },
				{ "a by-value loop variable", "parallel_for (auto p : parts) { meet(); int n = p.v; }" },
				{ "a T& result in an auto", "parallel_for (auto& row : rows) { meet(); auto p = shelf.part(); }" },
				{ "a T& result in a var", "parallel_for (auto& row : rows) { meet(); var p = shelf.part(); }" },
				{ "a T& result pushed into a list of the body's own", "parallel_for (auto& row : rows) { meet(); array<Part> a; a.push(shelf.part()); }" },
				{ "a T& result pushed into the element", "parallel_for (auto& row : rows) { meet(); row.push(shelf.part()); }" },
			};
			for (const copied& c : copies) {
				for (which w : backends) {
					for (bool strict : { true, false }) {
						const std::string where = c.name + tag(w) + (strict ? ", strict" : ", serial");
						thread_watch watch;
						auto e = make_for(w, strict);
						bind_watched(*e, watch, strict);
						e->execute(std::string(fresh) + filled);
						refused(*e, c.loop, strict ? "C++ class 'Part' has a constructor not marked jai::parallel and cannot be copied in a parallel body of a strict_parallel engine"
						                           : "C++ class 'Part' has a constructor marked jai::serial and cannot be copied in a parallel body", where);
						check_eq(int64_t(0), watch.copies_there.load(), "copied on a worker: " + where);
						check_eq(int64_t(0), watch.deaths_there.load(), "died on a worker: " + where);
						check_eq(std::string("1"), outcome(*e, "auto kept = rows[0][0]; auto other = shelf.part(); kept.v;"), "outside a body: " + where);
					}
				}
			}
		});

		test("a_class_nobody_refuses_copies_on_a_worker", [this]() {
			for (which w : backends) {
				thread_watch watch;
				auto e = make_for(w, false);
				bind_shelf(*e, watch);
				dynamic_binder<watched_part>(*e, "Part").property("v", &watched_part::v).build();
				e->execute(std::string(fresh) + filled);
				check_eq(std::string("0"), outcome(*e, "parallel_for (auto& row : rows) { meet(); auto p = shelf.part(); row.push(row[0]); } 0;"), "copies" + tag(w));
				check_true(watch.met.size() < 2 || watch.copies_there.load() > 0, "a worker copied" + tag(w));
			}
		});

		// The mark may come after the class: a constructor bound later, a base bound after the class over it
		test("a_copy_asks_the_mark_wherever_it_was_set", [this]() {
			enum class order { base_first, base_last, marked_later };
			for (order o : { order::base_first, order::base_last, order::marked_later }) {
				for (which w : backends) {
					const std::string where = std::string(o == order::base_first ? "the base first" : o == order::base_last ? "the base last" : "marked later") + tag(w);
					thread_watch watch;
					auto e = make_for(w, false);
					const auto base = [&] { dynamic_binder<watched_part>(*e, "Part").constructor<>(jai::serial).property("v", &watched_part::v).build(); };
					const auto wide = [&] { dynamic_binder<watched_wide>(*e, "Wide").constructor<>().base_class<watched_part>().build(); };
					if (o == order::base_first) { base(); wide(); }
					if (o == order::base_last) { wide(); base(); }
					if (o == order::marked_later) {
						dynamic_binder<watched_part>(*e, "Part").constructor<>().property("v", &watched_part::v).build();
						wide();
						base();
					}
					auto kept = std::make_shared<watched_wide>(&watch);
					e->add_function("wide", [kept]() -> watched_wide& { return *kept; });
					const std::string loop = "Wide w; w = wide(); array<Wide> ws; ws.push(w); ws.push(w); parallel_for (auto p : ws) { int n = 1; }";
					refused(*e, loop, "class 'Wide' has a C++ base 'Part' with a constructor marked jai::serial and cannot be copied in a parallel body", where);
					check_eq(int64_t(0), watch.copies_there.load(), "copied on a worker: " + where);
				}
			}
			for (which w : backends) {
				auto e = make_for(w, false);
				dynamic_binder<watched_part>(*e, "Part").constructor<>(jai::serial).build();
				e->execute("class Own : Part { int k = 2; } array<Own> own; own.push(Own()); own.push(Own());");
				refused(*e, "parallel_for (auto p : own) { int n = p.k; }", "C++ class 'Part' has a constructor marked jai::serial and cannot be copied in a parallel body", "a script class over it" + tag(w));
				check_eq(std::string("2"), outcome(*e, "auto one = own[0]; one.k;"), "outside a body" + tag(w));
			}
		});

		test("the_library_keeps_its_marks", [this]() {
			for (which w : backends) {
				auto e = make_for(w, true);
				check_eq(std::string("128"), outcome(*e, over("x = string::repeat(\"a\", 2).size();")), "a library function" + tag(w));
				check_eq(std::string("192"), outcome(*e, over("x = file_name(\"a/b.t\").size();")), "a builtin" + tag(w));
				check_eq(std::string("2016"), outcome(*e, over("random r = random(1); int n = r.next_int(0, 0); pair p = pair(x, 1); x = p.first;")), "library classes" + tag(w));
				refused(*e, over("sleep(0);"), "'sleep' cannot be called in a parallel body", "a serial builtin" + tag(w));
				e->add_function("file_name", [](int64_t a) -> int64_t { return a; });
				refused(*e, over("x = file_name(x);"), "host function 'file_name' is not marked jai::parallel", "the host's function of a builtin's name" + tag(w));
			}
		});

		test("a_clone_and_a_neighbour_keep_their_own_mode", [this]() {
			for (which w : backends) {
				const auto bind = [](engine& a_engine) {
					stdlib::register_all(a_engine);
					a_engine.add_function("record", [](int64_t a) -> int64_t { return a; });
					a_engine.add_function("marked", [](int64_t a) -> int64_t { return a; }, jai::parallel);
				};
				auto strict = make_for(w, true);
				auto lax = make_for(w, false);
				bind(*strict);
				bind(*lax);
				auto strict_clone = strict->clone(bind);
				auto lax_clone = lax->clone(bind);
				for (const auto& e : { strict, strict_clone }) {
					refused(*e, over("x = record(x);"), "host function 'record' is not marked jai::parallel", (e == strict ? "strict" : "strict's clone") + tag(w));
					check_eq(std::string("2016"), outcome(*e, over("x = marked(x);")), (e == strict ? "strict, marked" : "strict's clone, marked") + tag(w));
				}
				for (const auto& e : { lax, lax_clone }) {
					check_eq(std::string("2016"), outcome(*e, over("x = record(x);")), (e == lax ? "default" : "default's clone") + tag(w));
				}
			}
		});
	}
};

}

using strict_parallel_tests = jai::foundry::tests::strict_parallel_tests;
FOUNDRY_REGISTER(strict_parallel_tests)
