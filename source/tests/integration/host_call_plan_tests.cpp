#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
	struct crate {
		int64_t weight = 0;
	};
	struct gauge {
		int64_t level = 3;
		float fine = 0.5f;
		int32_t small = 1;
		std::string label = "g";
		std::shared_ptr<crate> load = std::make_shared<crate>();
		int64_t take(int64_t by) { level -= by; return level; }
		int64_t left() const { return level; }
		void fail() { throw std::runtime_error("the gauge failed"); }
		std::string named(const std::string& a_end) const { return label + a_end; }
	};
	struct dial {
		std::string level = "high";
		int64_t left() const { return 1000; }
	};

	std::string failure_of(const std::function<void()>& a_call) {
		try {
			a_call();
		} catch (const std::exception& e) {
			return e.what();
		}
		return "no error";
	}
}

// A script function C++ calls, entered by its plan where the plan takes the arguments and by the general entry where it does not: a call gives the
// same either way, and as the interpreter
class host_call_plan_tests : public suite {
public:
	host_call_plan_tests() : suite("Host Call Plan") {}

	std::shared_ptr<engine> host_engine() {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		dynamic_binder<crate>(*eng, "Crate").constructor<>().property("weight", &crate::weight).build();
		return eng;
	}

	void forge_tests() override {
		test("typed_calls_pass_and_return_every_kind", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				int add(int a, int b) { return a + b; }
				float half(float x) { return x / 2.0; }
				string greet(string who) { return "hello " + who; }
				bool both(bool a, bool b) { return a && b; }
				int total(array<int> xs) { int sum = 0; for (int x : xs) { sum += x; } return sum; }
				int heavier(Crate c, int by) { c.weight += by; return c.weight; }
				int calls = 0;
				void note() { calls += 1; }
			)");
			auto add = convert_script_function<int64_t(int64_t, int64_t)>(eng->get_variable("add"));
			auto half = convert_script_function<double(double)>(eng->get_variable("half"));
			auto greet = convert_script_function<std::string(std::string)>(eng->get_variable("greet"));
			auto both = convert_script_function<bool(bool, bool)>(eng->get_variable("both"));
			auto total = convert_script_function<int64_t(std::vector<int64_t>)>(eng->get_variable("total"));
			auto heavier = convert_script_function<int64_t(std::shared_ptr<crate>, int64_t)>(eng->get_variable("heavier"));
			auto note = convert_script_function<void()>(eng->get_variable("note"));
			auto box = std::make_shared<crate>();
			box->weight = 5;
			for (int64_t i = 0; i < 100; ++i) {
				check_eq(i + 7, add(i, 7));
				check_eq(1.25, half(2.5));
				check_eq(std::string("hello otter"), greet("otter"));
				check_true(both(true, true) && !both(true, false));
				check_eq(i + 3, total({i, 1, 2}));
				check_eq((int64_t)8, heavier(box, 3), "a by-value parameter is the function's own copy");
				note();
			}
			check_eq((int64_t)5, box->weight);
			check_eq((int64_t)100, eng->get_variable("calls").as_int());
		});
		test("an_int_for_a_float_parameter_converts_and_a_text_is_refused", [this]() {
			auto eng = host_engine();
			eng->execute("float half(float x) { return x / 2.0; } int same(int n) { return n; }");
			auto half = convert_script_function<double(int64_t)>(eng->get_variable("half"));
			auto same = convert_script_function<int64_t(std::string)>(eng->get_variable("same"));
			for (int i = 0; i < 3; ++i) {
				check_eq(3.5, half(7));
				check_true(failure_of([&]() { same("seven"); }).find("no error") == std::string::npos);
			}
			check_eq(3.5, half(7), "a refused call leaves the next one right");
		});
		test("an_auto_parameter_keeps_the_type_cpp_passed_and_a_var_does_not", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				string locked(auto v) { try { v = 2.75; } catch (e) { return "refused"; } return to_string(v); }
				string open(var v) { v = 2.75; return to_string(v); }
			)");
			auto locked = convert_script_function<std::string(int64_t)>(eng->get_variable("locked"));
			auto open = convert_script_function<std::string(int64_t)>(eng->get_variable("open"));
			for (int i = 0; i < 3; ++i) {
				check_eq(std::string("refused"), locked(1));
				check_eq(std::string("2.75"), open(1));
			}
		});
		test("a_reference_parameter_binds_the_callers_value", [this]() {
			auto eng = host_engine();
			eng->execute("void grow(int& n) { n += 10; } int seen(const int& n) { return n * 2; } void load(Crate& c) { c.weight += 4; }");
			const auto grow = eng->get_variable("grow").as_function();
			std::vector<script_value> passed{eng->make_value(int64_t{1})};
			const auto grown = grow(passed);
			check_eq(std::string("Cannot pass non-lvalue to reference parameter 'n' of 'grow'"), failure_of([&]() { jai::detail::throw_script_callback_failure(eng.get(), grown); }));
			auto seen = convert_script_function<int64_t(int64_t)>(eng->get_variable("seen"));
			auto load = convert_script_function<void(std::shared_ptr<crate>)>(eng->get_variable("load"));
			auto box = std::make_shared<crate>();
			for (int i = 0; i < 3; ++i) {
				check_eq((int64_t)42, seen(21));
				load(box);
			}
			check_eq((int64_t)12, box->weight);
		});
		test("a_reference_parameter_copies_hands_on_and_returns_the_object_as_a_variable_of_the_class", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				var kept = null;
				int copied(Crate& c) { Crate own = c; own.weight += 100; return c.weight; }
				Crate handed_back(Crate& c) { return c; }
				void add(Crate& c, int by) { c.weight += by; }
				int passed_on(Crate& c) { add(c, 2); add(c, 3); return c.weight; }
				int by_value(Crate c) { c.weight += 1000; return c.weight; }
				int gives(Crate& c) { return by_value(c) + c.weight; }
				void keep_copy(Crate& c) { kept = [c]() { return c.weight; }; }
				int through(Crate& c) { Crate& same = c; same.weight += 7; auto also = c; also.weight = 0; return c.weight; }
				int in_array(Crate& c) { array<Crate> all; all.push(c); all[0].weight += 1; return all[0].weight * 100 + c.weight; }
			)");
			const auto fn = [&eng](const char* name) { return eng->get_variable(name); };
			auto number = [&](const char* name) { return convert_script_function<int64_t(std::shared_ptr<crate>)>(fn(name)); };
			auto copied = number("copied"), passed_on = number("passed_on"), gives = number("gives"), through = number("through"), in_array = number("in_array");
			auto keep_copy = convert_script_function<void(std::shared_ptr<crate>)>(fn("keep_copy"));
			for (int round = 0; round < 3; ++round) {
				auto box = std::make_shared<crate>();
				box->weight = 1;
				check_eq((int64_t)1, copied(box));
				check_eq((int64_t)6, passed_on(box));
				check_eq((int64_t)1012, gives(box));
				check_eq((int64_t)6, box->weight);
				check_eq((int64_t)13, through(box));
				check_eq((int64_t)1413, in_array(box));
				keep_copy(box);
				box->weight = 0;
				check_eq((int64_t)13, eng->execute("kept();").as_int());
				std::vector<script_value> args{eng->make_object(box)};
				script_value back = fn("handed_back").as_function()(args).value();
				eng->execute("back.weight = 77;", {{"back", back}});
				check_eq((int64_t)0, box->weight, "a function that gives its Crate back gives a copy");
			}
		});

		test("a_reference_parameter_names_the_object_or_a_text_of_its_own", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				var later = null;
				void replace(Crate& c) { c = Crate(); c.weight = 9; }
				int peek(const Crate& c) { return c.weight + 1; }
				void keep(Crate& c) { later = [&c]() { c.weight += 1; return c.weight; }; }
				void swap_in(shared_ptr<Crate>& h) { h = make_shared<Crate>(); h->weight = 50; }
				int grow(string& s) { s += "!!"; return s.size(); }
				int size_of(const string& s) { return s.size(); }
				void keep_text(const string& s) { later = [&s]() { return s + "?"; }; }
				float half(const float& x) { return x / 2.0; }
				int total(const array<int>& all) { int sum = 0; for (int n : all) { sum += n; } return sum; }
				class Box { int n = 1; }
				Box shared_box = Box();
				int fill(Box& b) { b.n += 5; return b.n; }
				int renew(Box& b) { b = Box(); b.n = 70; return b.n; }
			)");
			const auto fn = [&eng](const char* name) { return eng->get_variable(name); };
			auto replace = convert_script_function<void(std::shared_ptr<crate>)>(fn("replace"));
			auto peek = convert_script_function<int64_t(std::shared_ptr<crate>)>(fn("peek"));
			auto keep = convert_script_function<void(std::shared_ptr<crate>)>(fn("keep"));
			auto swap_in = convert_script_function<void(std::shared_ptr<crate>)>(fn("swap_in"));
			auto grow = convert_script_function<int64_t(std::string)>(fn("grow"));
			auto size_of = convert_script_function<int64_t(const std::string&)>(fn("size_of"));
			auto keep_text = convert_script_function<void(const std::string&)>(fn("keep_text"));
			auto half = convert_script_function<double(double)>(fn("half"));
			auto total = convert_script_function<int64_t(std::vector<int64_t>)>(fn("total"));
			for (int64_t round = 0; round < 3; ++round) {
				auto box = std::make_shared<crate>();
				crate* const at = box.get();
				box->weight = 20 + round;
				check_eq(21 + round, peek(box));
				replace(box);
				check_eq((int64_t)9, at->weight, "an assignment through the reference writes the host's object");
				check_eq((int64_t)10, peek(box));
				swap_in(box);
				check_eq((int64_t)9, at->weight);
				check_eq((int64_t)4, grow("ab"));
				check_eq(int64_t{30} + round, size_of(std::string(static_cast<size_t>(30 + round), 'x')));
				check_eq(0.75, half(1.5));
				check_eq((int64_t)6, total({1, 2, 3}));
				keep(box);
				check_eq((int64_t)10, eng->execute("later();").as_int());
				check_eq((int64_t)10, at->weight);
				keep_text("kept by a closure after the call");
				check_eq(std::string("kept by a closure after the call?"), eng->execute("later();").as_string());
				eng->execute("later = null;");
				check_eq((int64_t)1, static_cast<int64_t>(std::weak_ptr<crate>(box).use_count()), "script lets the host's object go");
			}
			// what C++ passes stays as it was, and an object it passes is the one the script holds
			std::vector<script_value> text{eng->make_value(std::string("ab"))};
			const auto grow_value = fn("grow").as_function();
			check_eq((int64_t)4, grow_value(text).value().as_int());
			check_eq((int64_t)4, grow_value(text).value().as_int());
			check_eq(std::string("ab"), text[0].as_string());
			std::vector<script_value> handle{eng->make_object(std::make_shared<crate>())};
			check_true(fn("swap_in").as_function()(handle).has_value());
			check_eq((int64_t)1, peek(handle[0].as<std::shared_ptr<crate>>()));
			std::vector<script_value> boxed{fn("shared_box")};
			check_eq((int64_t)6, fn("fill").as_function()(boxed).value().as_int());
			check_eq((int64_t)11, fn("fill").as_function()(boxed).value().as_int());
			check_eq((int64_t)70, fn("renew").as_function()(boxed).value().as_int());
			check_eq((int64_t)75, fn("fill").as_function()(boxed).value().as_int());
		});
		test("defaults_overloads_and_wrong_counts", [this]() {
			auto eng = host_engine();
			eng->execute("int scaled(int n, int by = 3) { return n * by; } int pick(int a) { return 1; } int pick(string a) { return 2; }");
			const auto scaled = eng->get_variable("scaled").as_function();
			const auto pick = eng->get_variable("pick").as_function();
			for (int i = 0; i < 3; ++i) {
				check_eq((int64_t)12, scaled({eng->make_value(int64_t{4})}).value().as_int());
				check_eq((int64_t)8, scaled({eng->make_value(int64_t{4}), eng->make_value(int64_t{2})}).value().as_int());
				check_eq((int64_t)1, pick({eng->make_value(int64_t{4})}).value().as_int());
				check_eq((int64_t)2, pick({eng->make_value(std::string("x"))}).value().as_int());
				auto none = scaled({});
				check_true(!none.has_value());
			}
		});
		test("closures_reach_what_they_captured", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				class Meter {
					int reads = 0;
					function<int(int)> reader() { return [this](int by) { reads += by; return reads; }; }
				}
				Meter meter = Meter();
				var by_this = meter.reader();
				var counter = 0;
				var kept = [counter](int n) { counter += n; return counter; };
				var shared = [&counter](int n) { counter += n; return counter; };
			)");
			auto by_this = convert_script_function<int64_t(int64_t)>(eng->get_variable("by_this"));
			auto kept = convert_script_function<int64_t(int64_t)>(eng->get_variable("kept"));
			auto shared = convert_script_function<int64_t(int64_t)>(eng->get_variable("shared"));
			for (int64_t i = 1; i <= 4; ++i) {
				check_eq(i * 2, by_this(2));
				check_eq(i, kept(1));
				check_eq(i * 5, shared(5));
			}
			check_eq((int64_t)20, eng->get_variable("counter").as_int());
		});
		test("a_failure_names_its_place_and_the_next_call_runs", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				int inner(int n) { if (n == 2) { throw "two"; } return 10 / n; }
				int outer(int n) { return inner(n) + 1; }
			)");
			auto outer = convert_script_function<int64_t(int64_t)>(eng->get_variable("outer"));
			for (int i = 0; i < 3; ++i) {
				check_eq((int64_t)11, outer(1));
				const std::string divided = failure_of([&]() { outer(0); });
				check_true(divided.find("zero") != std::string::npos, divided);
				const std::string trace = eng->format_stack_trace();
				check_true(trace.find("inner") != std::string::npos && trace.find("outer") != std::string::npos, trace);
				const std::string thrown = failure_of([&]() { outer(2); });
				check_true(thrown.find("two") != std::string::npos, thrown);
			}
			check_eq((int64_t)4, outer(3));
		});
		test("a_call_from_a_host_function_the_script_called", [this]() {
			auto eng = host_engine();
			std::function<int64_t(int64_t)> kept;
			eng->add_function("keep", [&kept](std::function<int64_t(int64_t)> f) { kept = std::move(f); });
			eng->add_function("run_kept", [&kept](int64_t n) { return kept(n); });
			eng->add_function("drop_kept", [&kept]() { kept = nullptr; });
			check_eq((int64_t)306, eng->execute(R"(
				int seen = 0;
				keep([&seen](int n) { seen += n; if (n > 0) { return run_kept(n - 1) + 100; } return seen; });
				run_kept(3);
			)").as_int());
			check_eq((int64_t)8, eng->execute(R"(
				string text = "kept text";
				keep([text](int n) { drop_kept(); return text.size() - 1; });
				run_kept(1);
			)").as_int(), "the function outlives the host's hold for the call's length");
			check_true(!kept);
			check_eq(std::string("caught: deep"), eng->execute(R"(
				keep([](int n) { if (n == 0) { throw "deep"; } return run_kept(n - 1); });
				string out = "";
				try { run_kept(3); } catch (string e) { out = "caught: " + e; }
				out;
			)").as_string());
		});
		test("arguments_and_locals_die_as_the_call_ends", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				string log = "";
				class Noisy { string name = ""; Noisy(string n) { name = n; } ~Noisy() { log += name; } }
				var make(string n) { return make_shared<Noisy>(n); }
				void take(var a, var b) { Noisy local = Noisy("l"); log += "("; }
			)");
			const auto make = eng->get_variable("make").as_function();
			const auto take = eng->get_variable("take").as_function();
			for (int i = 0; i < 2; ++i) {
				eng->execute("log = \"\";");
				{
					std::vector<script_value> args{make({eng->make_value(std::string("a"))}).value(), make({eng->make_value(std::string("b"))}).value()};
					check_true(take(args).has_value());
					check_eq(std::string("(l"), eng->get_variable("log").as_string(), "the caller's list still holds both");
					args.erase(args.begin());   // one at a time: a vector's own order of destruction differs between libraries
					check_eq(std::string("(la"), eng->get_variable("log").as_string(), "nothing else holds the first");
				}
				check_eq(std::string("(lab"), eng->get_variable("log").as_string());
			}
		});
		test("each_call_has_a_fresh_budget_and_an_overrun_ends_it", [this]() {
			auto eng = host_engine();
			eng->add_function("nap", [](int64_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); });
			eng->execute("int nap_then(int ms) { nap(ms); return ms; } int spin() { while (true) {} return 1; }");
			auto nap_then = convert_script_function<int64_t(int64_t)>(eng->get_variable("nap_then"));
			auto spin = convert_script_function<int64_t()>(eng->get_variable("spin"));
			for (double budget : {0.001, 0.025}) {   // under and over what the coarse clock may lag
				eng->execution_budget(budget);
				const std::string late = failure_of([&]() { nap_then(60); });
				check_true(late.find("execution budget exceeded") != std::string::npos, late);
				const std::string stuck = failure_of([&]() { spin(); });
				check_true(stuck.find("execution budget exceeded") != std::string::npos, stuck);
			}
			eng->execution_budget(1000.0);
			for (int i = 0; i < 3; ++i) { check_eq((int64_t)1, nap_then(1)); }
			eng->execution_step_budget(2);
			check_true(failure_of([&]() { spin(); }).find("execution_step_budget") != std::string::npos);
			check_eq((int64_t)1, nap_then(1), "the next call has its own steps");
		});
		test("recursion_and_the_memory_cap_end_a_call_and_leave_the_next_one_right", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				int down(int n) { return down(n + 1) + 1; }
				int fill() { array<string> all = []; while (true) { all.push("a text of some length, kept by the array " + to_string(all.size())); } return 1; }
				int plain(int n) { return n + 1; }
			)");
			auto down = convert_script_function<int64_t(int64_t)>(eng->get_variable("down"));
			auto fill = convert_script_function<int64_t()>(eng->get_variable("fill"));
			auto plain = convert_script_function<int64_t(int64_t)>(eng->get_variable("plain"));
			eng->memory_cap(size_t(4) << 20);
			for (int i = 0; i < 2; ++i) {
				check_true(failure_of([&]() { down(0); }) != "no error");
				check_eq((int64_t)2, plain(1));
				const std::string full = failure_of([&]() { fill(); });
				check_true(full.find("memory cap exceeded") != std::string::npos, full);
				check_eq((int64_t)3, plain(2));
			}
		});
		test("coroutines_and_functions_that_name_modules_enter_as_they_did", [this]() {
			auto eng = host_engine();
			eng->execute(R"(
				coroutine int count(int n) { for (int i = 0; i < n; ++i) { yield i; } }
				namespace tally { int all = 0; int add(int n) { all += n; return all; } }
			)");
			const auto count = eng->get_variable("count").as_function();
			auto steps = count({eng->make_value(int64_t{3})});
			check_true(steps.has_value(), "a coroutine's call gives the coroutine");
			check_eq((int64_t)7, eng->execute("tally::add(7);").as_int());
		});
		test("a_function_defined_again_between_calls_keeps_the_body_that_was_looked_up", [this]() {
			auto eng = host_engine();
			eng->execute("int step() { return 1; } int through() { return step(); }");
			auto step = convert_script_function<int64_t()>(eng->get_variable("step"));
			auto through = convert_script_function<int64_t()>(eng->get_variable("through"));
			check_eq((int64_t)1, step() * through());
			eng->execute("int step() { return 2; }");
			check_eq((int64_t)1, step());
			check_eq((int64_t)2, through());
		});
		test("a_bound_field_or_method_is_reached_the_same_way_every_round", [this]() {
			auto eng = host_engine();
			dynamic_binder<gauge>(*eng, "Gauge").constructor<>().property("level", &gauge::level).property("fine", &gauge::fine).property("small", &gauge::small)
				.property("label", &gauge::label).property("load", &gauge::load).method("take", &gauge::take).method("left", &gauge::left).method("fail", &gauge::fail).method("named", &gauge::named);
			dynamic_binder<dial>(*eng, "Dial").constructor<>().property("level", &dial::level).method("left", &dial::left);
			const auto told = [&eng](const char* source) { return eng->execute(std::string("string told = \"\"; ") + source + " told;").as_string(); };
			check_eq(std::string("4 6 8 |8"), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { g.level = 4 + i * 2; told += `${g.level} `; } told += `|${g.level}`; }"));
			check_eq(std::string("true true true "), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { float got = (g.fine = 0.1); told += `${got == g.fine} `; } }"), "a store's result is what the field holds");
			check_eq(std::string("2 1 0 "), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { g.take(1); told += `${g.left()} `; } }"));
			check_eq(std::string("g0g1g2"), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { told += g.named(`${i}`); } }"));
			check_eq(std::string("3 high 3 high 3 high "), told("{ array<var> all = [Gauge(), Dial()]; for (int i = 0; i < 6; ++i) { told += `${all[i % 2].level} `; } }"), "two classes at one place");
			check_eq(std::string("3 1000 3 1000 3 1000 "), told("{ array<var> all = [Gauge(), Dial()]; for (int i = 0; i < 6; ++i) { told += `${all[i % 2].left()} `; } }"));
			eng->execute("void raise_level(Gauge& a) { a.level += 10; }");
			check_eq(std::string("13 23 33 "), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { raise_level(g); told += `${g.level} `; } }"));
			check_eq(std::string("5 6 7 "), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { g.load.weight = 5 + i; told += `${g.load.weight} `; } }"));
			check_eq(std::string("33333"), told("{ for (int i = 0; i < 5; ++i) { told += `${Gauge().level}`; } }"), "a temporary's field");
			check_eq(std::string("22222"), told("{ for (int i = 0; i < 5; ++i) { told += `${Gauge().take(1)}`; } }"));
			check_eq(std::string("the gauge failed;the gauge failed;the gauge failed;"), told("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { try { g.fail(); } catch (e) { told += e.message + \";\"; } } }"));
			eng->execute("class Loud : Gauge { int left() override { return level * 100; } } int left_of(Gauge& g) { return g.left(); } int level_of(Gauge& g) { return g.level; }");
			check_eq(std::string("3 3 300 3 3 300 "), told("{ Gauge g = Gauge(); Loud l = Loud(); for (int i = 0; i < 2; ++i) { told += `${left_of(g)} ${level_of(l)} ${left_of(l)} `; } }"));
			const std::string refused = failure_of([&]() { eng->execute("{ Gauge g = Gauge(); for (int i = 0; i < 3; ++i) { g.small = 2147483647 + i; } }"); });
			check_eq(refused, failure_of([&]() { eng->execute("{ Gauge g = Gauge(); g.small = 2147483648; }"); }), "a number the field cannot hold is refused in a loop as it is alone");
			check_eq(std::string("3 3 7 7 "), told(R"({ array<shared_ptr<Gauge>> all = [make_shared<Gauge>(), make_shared<Gauge>()]; for (auto& g : all) { told += `${g->level} `; g->level = 7; } for (auto& g : all) { told += `${g->level} `; } })"));
		});
		test("a_text_that_declares_nothing_leaves_nothing_behind", [this]() {
			auto eng = host_engine();
			eng->execute("int seen = 0; int step() { static int calls = 0; calls += 1; return calls; }");
			const std::string counts = "[]() { static int here; here += 1; return here; }();";
			check_eq((int64_t)1, eng->execute(counts).as_int());
			const std::string twice = "seen += 1000; seen * 2;";
			check_eq((int64_t)2000, eng->execute(twice).as_int());
			const auto run = [&](int from, int count) { for (int i = from; i < from + count; ++i) { eng->execute("{ int by = " + std::to_string(i) + "; seen += by - by + 1; }"); } };
			run(0, 200);
			const size_t kept = jai::detail::engine_access::numbered_texts(*eng);
			run(200, 500);
			check_eq(kept, jai::detail::engine_access::numbered_texts(*eng), "the table stands still, however many texts ran");
			check_eq((int64_t)1700, eng->execute("seen;").as_int());
			check_eq((int64_t)5400, eng->execute(twice).as_int(), "a text the engine let go runs again as it did");
			check_eq((int64_t)2, eng->execute(counts).as_int(), "a static without an initializer keeps its value across the text's runs, cached or not");
			check_eq((int64_t)1, eng->execute("step();").as_int());
			for (int i = 0; i < 100; ++i) { eng->execute("int late" + std::to_string(i % 3) + " = " + std::to_string(i) + ";"); }
			check_eq((int64_t)(99 + 97 + 98), eng->execute("late0 + late1 + late2;").as_int(), "a text that declares a variable keeps it");
		});
		test("a_text_under_a_path_with_no_folder_leaves_no_cache_behind", [this]() {
			const auto here = std::filesystem::temp_directory_path() / "jai_no_folder_here";
			std::filesystem::remove(here);
			auto eng = host_engine();
			check_eq((int64_t)3, eng->execute_file_source((here / "made_up.jai").string(), "1 + 2;").as_int());
			check_true(!std::filesystem::exists(here), "no folder is made for a source that is no file");
		});
		test("a_host_function_without_parameters_is_called_at_its_site", [this]() {
			auto eng = host_engine();
			int64_t calls = 0;
			eng->add_function("tick", [&calls]() { ++calls; });
			eng->add_function("ticks", [&calls]() { return calls; });
			eng->add_function("fails", []() -> int64_t { throw std::runtime_error("no luck"); });
			eng->add_function("again", [e = eng.get()]() { return e->execute("ticks();").as_int(); });
			check_eq((int64_t)100, eng->execute("for (int i = 0; i < 100; ++i) { tick(); } ticks();").as_int());
			check_eq((int64_t)300, eng->execute("int sum = 0; for (int i = 0; i < 3; ++i) { sum += again(); } sum;").as_int());
			check_eq(std::string("no luckno luckno luck"), eng->execute(R"(
				string told = "";
				for (int i = 0; i < 3; ++i) { try { fails(); } catch (e) { told += e.message; } }
				told;
			)").as_string());
			eng->execute("var kept = ticks; int read() { return ticks(); } int read_kept() { return kept(); }");
			check_eq((int64_t)100, eng->execute("read();").as_int());
			eng->add_function("ticks", [&calls]() { return -calls; });   // registered again: the name's next call reaches the new one
			check_eq((int64_t)-100, eng->execute("read();").as_int());
			check_eq((int64_t)100, eng->execute("read_kept();").as_int());
			eng->execute("int ticks() { return 7; }");
			check_eq((int64_t)7, eng->execute("read();").as_int());
		});
		test("a_text_run_again_with_variables_is_checked_for_their_names_and_the_program_as_it_stands", [this]() {
			auto eng = host_engine();
			const auto number = [&eng](int64_t n) { return eng->make_value(n); };
			const std::string sum = "a + b";
			std::string without_b;
			for (int64_t i = 0; i < 4; ++i) {
				check_eq(i + 2, eng->execute(sum, {{"a", number(i)}, {"b", number(2)}}).as_int());
				check_eq(i + 5, eng->execute(sum, {{"b", number(5)}, {"a", number(i)}, {"c", number(9)}}).as_int());
				const std::string refused = failure_of([&]() { eng->execute(sum, {{"a", number(i)}}); });
				check_true(refused.find('b') != std::string::npos && refused != "no error", refused);
				if (i > 0) { check_eq(without_b, refused); }
				without_b = refused;
			}
			// more sets of names than the check keeps
			for (int round = 0; round < 2; ++round) {
				for (int64_t i = 0; i < 20; ++i) {
					check_eq((int64_t)3, eng->execute(sum, {{"a", number(1)}, {"b", number(2)}, {"extra" + std::to_string(i), number(i)}}).as_int());
				}
			}
			const std::string rated = "int total = rate(); total + x";
			const auto run = [&](engine& e) { return failure_of([&]() { e.execute(rated, {{"x", e.make_value(int64_t{1})}}); }); };
			eng->execute("int rate() { return 2; }");
			check_eq(std::string("no error"), run(*eng));
			check_eq(std::string("no error"), run(*eng));
			eng->execute("string rate() { return \"two\"; }");
			auto fresh = host_engine();
			fresh->execute("string rate() { return \"two\"; }");
			const std::string changed = run(*fresh);
			check_true(changed != "no error", changed);
			check_eq(changed, run(*eng));
			check_eq(changed, run(*eng));
			eng->execute("int rate() { return 40; }");
			check_eq((int64_t)41, eng->execute(rated, {{"x", number(1)}}).as_int());
		});
		test("a_plain_call_enters_by_the_plan", [this]() {
			auto eng = jai::foundry::make_default_engine();
			eng->execute("int add(int a, int b) { return a + b; }");
			auto add = convert_script_function<int64_t(int64_t, int64_t)>(eng->get_variable("add"));
			const auto raw = eng->get_variable("add").as_function();
			const std::vector<script_value> args{eng->make_value(int64_t{1}), eng->make_value(int64_t{2})};
			const auto before = jai::detail::engine_access::cells_counters(*eng).planned_host_calls;
			for (int i = 0; i < 10; ++i) {
				check_eq((int64_t)3, add(1, 2));
				check_eq((int64_t)3, raw(args).value().as_int());
			}
			check_eq(20ull, jai::detail::engine_access::cells_counters(*eng).planned_host_calls - before);
		});
	}
};

}

using host_call_plan_tests = jai::foundry::tests::host_call_plan_tests;
FOUNDRY_REGISTER(host_call_plan_tests)
