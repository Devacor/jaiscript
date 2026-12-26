#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

// The kind a call's result is predicted to have where no declaration proves it: a call through a value, or of what another unit declares.
// A right prediction keeps the caller in registers; a wrong one costs its activation the register form and never the answer
namespace jai::foundry::tests {
class register_call_kind_tests : public suite {
	using loops = jai::detail::engine_access::loops;
	using files = std::vector<std::pair<std::string, std::string>>;

public:
	register_call_kind_tests() : suite("Register Call Kinds") {}

	void forge_tests() override {
		test("a_call_through_a_value_carries_the_kind_its_signature_or_its_lambda_states", [this]() {
			const outcome ran = agree({R"(
				enum Mood { calm = 3, wild = 7 }
				class H {
					function<int(int, int)> cb = [](int a, int b) { return a + b; }; int n = 4;
					int bare(int x) { int s = 0; s += cb(x, 1); return s; }
					int mine(int x) { int s = 0; auto f = [this](int a) { return a + n; }; s += f(x); return s; }
				}
				int plus(int a, int b) { return a + b; }
				int declared(int n) { int s = 0; auto f = [](int a, int b) -> int { return a + b; }; s += f(n, 1); return s; }
				int deduced(int n) { int s = 0; auto f = [](int a, int b) { if (a > b) { return a; } return b; }; s += f(n, 1); return s; }
				int by_value(int n) { int s = 0; int k = 2; auto f = [k](int a) { return a + k; }; s += f(n); return s; }
				int by_reference(int n) { int s = 0; int k = 2; auto f = [&k](int a) { k += a; return k; }; s += f(n); return s; }
				int arrow(int n) { int s = 0; auto f = (int a) => a + 1; s += f(n); return s; }
				int in_var(int n) { int s = 0; var f = [](int a) { return a * 3; }; s += f(n); return s; }
				int calls(int n) { int s = 0; auto f = [](int a) { return plus(a, 2); }; s += f(n); return s; }
				int slot(int n) { int s = 0; function<int(int, int)> f = [](int a, int b) { return a + b; }; s += f(n, 1); return s; }
				int parameter(function<int(int, int)> f, int n) { int s = 0; s += f(n, 1); return s; }
				int named(function<int(int, int)>& f, int n) { int s = 0; s += f(n, 1); return s; }
				int borrowed(const function<int(int, int)>& f, int n) { int s = 0; s += f(n, 1); return s; }
				int element(int n) { int s = 0; array<function<int(int, int)>> fs = [plus]; s += fs[0](n, 1); return s; }
				int element_named(array<function<int(int, int)>>& fs, int n) { int s = 0; s += fs[0](n, 1); return s; }
				int field(H& h, int n) { int s = 0; s += h.cb(n, 1); return s; }
				function<int(int, int)> held = plus;
				int global(int n) { int s = 0; s += held(n, 1); return s; }
				float floats(float x) { float s = 0.0; auto f = [](float a) { return a * 2.0; }; s += f(x); return s; }
				bool bools(int n) { auto f = [](int a) { return a > 2; }; bool b = f(n); return b; }
				bool chars(string t) { function<char(string)> f = [](string s) -> char { return s[0]; }; return f(t) == 'x'; }
				int enums(int n) { auto f = [](int a) -> Mood { return a > 2 ? Mood::wild : Mood::calm; }; Mood m = f(n); return m == Mood::wild ? 1 : 0; }
				int fib(int n) { function<int(int)> f; f = [&f](int a) -> int { if (a < 2) { return a; } return f(a - 1) + f(a - 2); }; int s = 0; s += f(n); return s; }
				H h;
				string all() {
					array<function<int(int, int)>> fs = [plus];
					return `${declared(1)} ${deduced(5)} ${by_value(1)} ${by_reference(1)} ${arrow(1)} ${in_var(1)} ${calls(1)} ${slot(1)} ${parameter(plus, 1)} ` +
						`${named(held, 1)} ${borrowed(held, 1)} ${element(1)} ${field(h, 1)} ${h.bare(1)} ${h.mine(1)} ${global(1)} ${floats(1.5)} ${bools(3)} ` +
						`${chars("xy")} ${enums(3)} ${fib(10)} ${element_named(fs, 1)}`;
				}
				all();
			)"});
			for (const char* function : {"declared", "deduced", "by_value", "by_reference", "arrow", "in_var", "calls", "slot", "parameter", "named", "borrowed",
			                             "element", "element_named", "field", "bare", "mine", "global", "fib"}) {
				predicts(ran, function, "kind 1");
			}
			predicts(ran, "floats", "kind 2");
			predicts(ran, "bools", "kind 5");
			predicts(ran, "enums", "kind 6");
			check_true(ran.listings.at("chars").find("C2I ") != std::string::npos, "a char result is compared with a char literal as one: " + ran.listings.at("chars"));
			check_eq(0ull, ran.exits, "every prediction was right");
		});

		test("a_call_of_another_units_function_carries_the_kind_its_declaration_states", [this]() {
			const outcome ran = agree({R"(
				import("kinds.jai");
				int function_of(int n) { int s = 0; s += doubled(n); return s; }
				int method_of(Counter& c, int n) { int s = 0; s += c.add(n); return s; }
				int value_of(Counter c, int n) { int s = 0; s += c.add(n); return s; }
				int handle_of(shared_ptr<Counter> c, int n) { int s = 0; s += c.add(n); return s; }
				int static_of(int n) { int s = 0; s += Counter::twice(n); return s; }
				int field_of(Counter& c, int n) { int s = 0; s += c.each(n); return s; }
				int space_of(int n) { int s = 0; s += tools::tripled(n); return s; }
				float half_of(Counter& c) { float s = 0.0; s += c.half(); return s; }
				Counter c;
				`${function_of(2)} ${method_of(c, 2)} ${value_of(c, 2)} ${handle_of(new Counter(), 2)} ${static_of(2)} ${field_of(c, 2)} ${space_of(2)} ${half_of(c)}`;
			)"}, {{"kinds.jai", R"(
				int doubled(int a) { int t = a; for (int i = 0; i < 2; ++i) { t += i; } return t * 2; }
				class Counter {
					int v = 1; function<int(int)> each = [](int a) { return a; };
					int add(int a) { for (int i = 0; i < 2; ++i) { v += a; } return v; }
					float half() { float t = v; for (int i = 0; i < 2; ++i) { t *= 0.5; } return t; }
					static int twice(int a) { int t = a; for (int i = 0; i < 2; ++i) { t += i; } return t * 2; }
				}
				namespace tools { int tripled(int a) { int t = a; for (int i = 0; i < 2; ++i) { t += i; } return t * 3; } }
			)"}});
			for (const char* function : {"function_of", "method_of", "value_of", "handle_of", "static_of", "field_of", "space_of"}) { predicts(ran, function, "kind 1"); }
			predicts(ran, "half_of", "kind 2");
			check_eq(0ull, ran.exits, "every prediction was right");
		});

		test("a_call_no_declaration_states_the_kind_of_carries_none", [this]() {
			const outcome ran = agree({std::string(told()) + R"(
				string two_kinds(int n) { auto f = [](int a) { if (a > 1) { return 1; } return 2.5; }; string r = ""; for (int i = 0; i < n; ++i) { var v = f(i); r += tell(v); } return r; }
				string unknown_first(int n) { auto f = [](int a, var b) { if (a > 1) { return b; } return 1; }; string r = ""; for (int i = 0; i < n; ++i) { var v = f(i, "b"); r += tell(v); } return r; }
				string assigned(int n) { var h = [](int a) { return a; }; string r = ""; for (int i = 0; i < n; ++i) { if (i == 1) { h = [](int a) { return `s${a}`; }; } var v = h(i); r += tell(v); } return r; }
				string untyped(int n) { auto f = [](var a) { return a; }; var v = f(n); var w = f("x"); return `${v}${w}`; }
				string end(int n) { auto f = [](int a) { if (a > 1) { return 1; } }; string r = ""; for (int i = 0; i < n; ++i) { var v = f(i); r += tell(v); } return r; }
				string through(int n) { array<int> xs = [n, 2]; auto f = [](array<int>& a) -> int& { return a[0]; }; f(xs) += 5; int s = 0; s += f(xs); return `${s} ${xs}`; }
				string maybe(shared_ptr<H> h) { var v = h?.cb(1); return tell(v); }
				`${two_kinds(3)} ${unknown_first(3)} ${assigned(3)} ${untyped(1)} ${end(3)} ${through(1)} ${maybe(new H())} ${maybe(null)}`;
			)"});
			for (const char* function : {"two_kinds", "unknown_first", "assigned", "untyped", "end", "through"}) { predicts(ran, function, nullptr); }
			check_eq(0ull, ran.exits, "nothing was predicted, so nothing was wrong");
		});

		test("a_lambda_held_by_a_variable_keeps_its_kind_until_something_may_store_another_there", [this]() {
			const outcome ran = agree({std::string(told()) + R"(
				int each(function<int(int)> f, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; }
				void put_named(var& h) { h = [](int a) { return a + 0.5; }; }
				var g_kept = [](int a) { return a + 1; }; var g_set = [](int a) { return a + 1; }; var g_put = [](int a) { return a + 1; };
				string handed(int n) { auto f = [](int a) { return a + 1; }; int s = f(n); array<int> xs = [1, 2]; s += each(f, n); xs.for_each(f); auto again = f; auto held = [f, &again](int a) { return f(a) + again(a); }; return `${s + held(1)}`; }
				string other_name(int n) { auto g = [](int a) { return a + 1; }; int s = g(n); return `${s}`; }
				string kept(int n) { int s = g_kept(n); return `${s}`; }
				string through_a_lambda(int n) { var g = [](int a) { return a; }; auto put = [](var& h) { h = [](int a) { return a + 0.5; }; }; string r = ""; for (int i = 0; i < n; ++i) { var v = g(i); r += tell(v); put(g); } return r; }
				string through_a_function(int n) { var g = [](int a) { return a; }; string r = ""; for (int i = 0; i < n; ++i) { var v = g(i); r += tell(v); put_named(g); } return r; }
				string through_a_reference(int n) { var g = [](int a) { return a; }; string r = ""; for (int i = 0; i < n; ++i) { var v = g(i); r += tell(v); var& h = g; h = [](int a) { return `s${a}`; }; } return r; }
				string through_a_capture(int n) { var g = [](int a) { return a; }; string r = ""; for (int i = 0; i < n; ++i) { var v = g(i); r += tell(v); auto set = [&g]() { g = [](int a) { return a > 1; }; }; set(); } return r; }
				string global_set(int n) { string r = ""; for (int i = 0; i < n; ++i) { var v = g_set(i); r += tell(v); g_set = [](int a) { return `s${a}`; }; } return r; }
				string global_put(int n) { string r = ""; for (int i = 0; i < n; ++i) { var v = g_put(i); r += tell(v); put_named(g_put); } return r; }
				`${handed(2)} ${other_name(2)} ${kept(2)} ${through_a_lambda(3)} ${through_a_function(3)} ${through_a_reference(3)} ${through_a_capture(3)} ${global_set(3)} ${global_put(3)}`;
			)"});
			for (const char* function : {"handed", "other_name", "kept"}) { predicts(ran, function, "kind 1"); }
			for (const char* function : {"through_a_lambda", "through_a_function", "through_a_reference", "through_a_capture", "global_set", "global_put"}) { predicts(ran, function, nullptr); }
			check_eq(0ull, ran.exits, "no variable something stores another function into was predicted");
		});

		test("a_result_of_another_kind_than_predicted_leaves_the_register_form_with_the_right_answer", [this]() {
			const std::vector<std::string> wrong {
				// a slot keeps the function it was given, whatever that returns
				R"(string run(int n) { var g = [](int a) { return "text"; }; function<int(int)> f = g; string r = ""; for (int i = 0; i < n; ++i) { var v = f(i); r += tell(v); } return r; } run(3);)",
				R"(string run(int n) { var g = [](int a) { return a + 0.75; }; function<int(int)> f = g; int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return `${s}`; } string r = ""; try { r = run(3); } catch (e) { r = `${e} ${e.line}`; } r;)",
				// a derived class's method gives another kind
				R"(class A { int n = 1; int m() { return n; } } class B : A { string m() override { return "b"; } }
					string run(A& a, int n) { string r = ""; for (int i = 0; i < n; ++i) { var v = a.m(); r += tell(v); } return r; } A a; B b; run(a, 2) + run(b, 2) + run(a, 2);)"};
			agree({R"(string run(int n) { var g = [](int a) { return "x"; }; function<char(int)> f = g; string r = ""; for (int i = 0; i < n; ++i) { r += f(i) == 'x' ? "y" : "n"; } return r; } run(3);)"});
			for (const std::string& source : wrong) { check_true(agree({told() + source}).exits > 0, "left the register form: " + source); }

			const outcome reloaded = agree({
				told() + std::string(R"(class M { int n = 5; int get() { return n; } } M m = M(); string run(M& x, int n) { string r = ""; for (int i = 0; i < n; ++i) { var v = x.get(); r += tell(v); } return r; } run(m, 2);)"),
				R"(class M { int n = 5; string get() { return "s"; } } run(m, 2);)",
				R"(class M { int n = 5; float get() { return 1.5; } } run(m, 2);)",
				R"(class M { int n = 5; int get() { return n + 1; } } run(m, 2);)"});
			check_true(reloaded.exits > 0, "the reloaded method's results left the register form");
		});
	}

private:
	struct outcome {
		std::vector<std::string> answers;   // each step's value or error
		std::map<std::string, std::string> listings;
		unsigned long long exits = 0;
	};

	static const char* told() {
		return R"(
			class H { function<int(int)> cb = [](int a) { return a + 1; }; }
			string tell(var v) { return `<${v}>`; }
		)";
	}

	static outcome run(const std::vector<std::string>& a_steps, const files& a_files, int a_way) {
		const std::filesystem::path dir = test_temp_directory() / "register_call_kinds";
		std::filesystem::remove_all(dir);
		std::filesystem::create_directories(dir);
		for (const auto& [name, text] : a_files) { std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << text; }
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->add_include_path(dir.string());
		outcome result;
		e->disassembly_sink([&](const std::string& a_text, const std::string&) {
			if (a_text.rfind("== reg ", 0) == 0) { result.listings[a_text.substr(7, a_text.find(" (") - 7)] = a_text; }
		});
		for (const std::string& step : a_steps) {
			try { result.answers.push_back(e->execute(step).to_string()); }
			catch (const std::exception& error) { result.answers.push_back(std::string("raised: ") + error.what()); }
		}
		if (a_way >= 0) { result.exits = jai::detail::engine_access::cells_counters(*e).kind_exits; }
		std::error_code ignored;
		std::filesystem::remove_all(dir, ignored);
		return result;
	}

	// the same answers on the interpreter, the shipped VM and each way a register body's loops run; what the way with its loops in registers did
	outcome agree(const std::vector<std::string>& a_steps, const files& a_files = {}) {
		const outcome expected = run(a_steps, a_files, -2);
		for (const std::string& answer : expected.answers) { check_true(answer.rfind("raised: ", 0) != 0, "the program runs: " + answer); }
		outcome result;
		for (int way = -1; way < 3; ++way) {
			outcome ran = run(a_steps, a_files, way);
			for (size_t i = 0; i < a_steps.size(); ++i) { check_eq(expected.answers[i], ran.answers[i], "way " + std::to_string(way) + ", step " + std::to_string(i) + ": " + a_steps[i]); }
			if (way == static_cast<int>(loops::never)) { result = std::move(ran); }
		}
		return result;
	}

	// the first call a_function makes lands a result of a_kind ("kind 1"), or of no predicted kind (null)
	void predicts(const outcome& a_ran, const std::string& a_function, const char* a_kind) {
		const auto found = a_ran.listings.find(a_function);
		check_true(found != a_ran.listings.end(), a_function + " runs in register form");
		if (found == a_ran.listings.end()) { return; }
		const std::string& listing = found->second;
		const size_t call = std::min({listing.find("\tCALL_DIRECT "), listing.find("\tCALL_VAL "), listing.find("\tCALL_METHOD ")});
		check_true(call != std::string::npos, a_function + " makes a call: " + listing);
		if (call == std::string::npos) { return; }
		const std::string line = listing.substr(call, listing.find('\n', call) - call);
		check_true(a_kind ? line.find(a_kind) != std::string::npos : line.find(" kind ") == std::string::npos, a_function + " predicts " + (a_kind ? a_kind : "nothing") + ": " + line);
	}
};
}
using register_call_kind_tests = jai::foundry::tests::register_call_kind_tests;
FOUNDRY_REGISTER(register_call_kind_tests)
