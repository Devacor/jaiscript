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

// A converted closure's captures as every way into its body binds them (the vm's tail splice, its pushes, a builtin's callback door):
// each gives the interpreter's result, copied captures keep their writes between calls, shared ones reach their variable, and captured
// objects die when their closure does
class closure_capture_push_tests : public suite {
public:
	closure_capture_push_tests() : suite("Closure Capture Push") {}

	struct outcome { std::string text; };

	outcome run(const std::string& source) {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		outcome o;
		try { o.text = eng->execute(source).to_string(); } catch (const std::exception& e) { o.text = std::string("throw:") + e.what(); }
		return o;
	}

	void forge_tests() override {
		test("a_tail_call_into_another_closure_of_the_same_body_binds_that_closures_captures", [this]() {
			auto eng = make_engine();
			stdlib::register_all(*eng);
			eng->execution_step_budget(200000);   // the spliced frame that kept the caller's captures called itself without end
			std::string text;
			try {
				text = eng->execute(R"(
					function<int(int)> add(int k) { return [k](int x) -> int { return x + k; }; }
					function<int(int)> compose(function<int(int)> f, function<int(int)> g) { return [f, g](int x) -> int { return g(f(x)); }; }
					auto h = compose(add(1), compose(add(2), add(3)));
					auto twice = compose(compose(add(10), add(20)), compose(add(30), add(40)));
					array<int> xs = [7];
					array<int> ys = array::map(xs, h);
					to_string(h(7)) + ":" + to_string(ys[0]) + ":" + to_string(twice(0));
				)").to_string();
			} catch (const std::exception& e) { text = std::string("throw:") + e.what(); }
			check_eq(std::string("13:13:100"), text);
		});
		test("a_counter_closure_keeps_its_copied_capture_through_every_way_in", [this]() {
			const outcome o = run(R"(
				function<int(int)> make_counter(int step) {
					int total = 0;
					return [=](int x) -> int { total = total + step + x; return total; };
				}
				int through_local(int n) {
					auto c = make_counter(2);
					int last = 0;
					for (int i = 0; i < n; ++i) { last = c(i); }
					return last;
				}
				array<function<int(int)>> hs = [make_counter(1), make_counter(10)];
				int e = 0;
				for (int i = 0; i < 6; ++i) { e = hs[i % 2](i); }
				array<int> xs = [1, 2, 3];
				auto m = make_counter(100);
				array<int> ys = array::map(xs, m);
				to_string(through_local(5)) + ":" + to_string(e) + ":" + to_string(ys[2]) + ":" + to_string(m(0));
			)");
			check_eq(std::string("20:39:306:406"), o.text);
		});
		test("a_shared_capture_reaches_its_variable_and_a_read_only_one_reads_its_copy", [this]() {
			check_eq(std::string("5:-3:abc"), run(R"(
				int sum_with(array<int> xs, int bias) {
					int acc = 0;
					string tag = "abc";
					auto add = [&acc, bias, tag](int x) -> int { acc += x + bias; return tag.size(); };
					for (int x : xs) { add(x); }
					array<int> lens = array::map(xs, add);
					return acc * 100 + lens[0];
				}
				int r = sum_with([1, 2], 2);
				to_string(r / 100 - 9) + ":" + to_string(r / 100 - 17) + ":" + "abc";
			)").text);
		});
		test("captured_objects_die_with_their_closure", [this]() {
			check_eq(std::string("0:1:1"), run(R"(
				int gone = 0;
				class Tracked { int v = 4; ~Tracked() { gone += 1; } }
				function<int()> make() {
					Tracked t;
					return [t]() -> int { return t.v; };
				}
				int during = 0;
				int seen = 0;
				{
					auto f = make();
					int base = gone;
					for (int i = 0; i < 3; ++i) { seen = f(); }
					during = gone - base;
				}
				to_string(during) + ":" + to_string(gone - 1) + ":" + to_string(seen / 4);
			)").text);
		});
		test("a_throw_inside_a_closure_body_unwinds_past_its_bound_captures", [this]() {
			check_eq(std::string("bad:3"), run(R"(
				function<int(int)> checker(int limit) {
					int calls = 0;
					return [=](int x) -> int { calls += 1; if (x > limit) { throw "bad"; } return calls; };
				}
				auto c = checker(2);
				string caught = "";
				int n = 0;
				try { for (int i = 0; i < 5; ++i) { n = c(i); } } catch (string e) { caught = e; }
				caught + ":" + to_string(n);
			)").text);
		});
		// the body a converted closure runs is a copy that keeps what the checker stamped on the lambda's own: its const verdicts (a write
		// through a by-reference capture of a const raises as the environment form's does) and its proofs (a captured int's arithmetic
		// and the parameters' compares run typed)
		test("a_converted_body_keeps_the_checkers_const_verdicts", [this]() {
			check_eq(std::string("Cannot assign to 'k': it is read-only|Cannot call 'push' on 'a': 'a' is const and 'push' changes it|7"), run(R"(
				[[warn_mode]]
				function f() -> string { const int k = 1; int bias = 2; var g = [&]() -> int { k = 2; return k + bias; }; return to_string(g()); }
				function h() -> string { const array<int> a = [1, 2]; var g = [&]() -> int { a.push(3); return a.size(); }; return to_string(g()); }
				function r() -> int { const int k = 5; int bias = 2; var g = [&]() -> int { return k + bias; }; return g(); }
				string out = "";
				try { out += f(); } catch (e) { out += e; }
				out += "|";
				try { out += h(); } catch (e) { out += e; }
				out + "|" + to_string(r());
			)").text);
		});
		test("a_converted_body_keeps_the_checkers_proofs", [this]() {
			const std::string source = R"(
				int f(array<int> v, int m) {
					array<int> r = array::map(v, [&](int x) -> int { return x % m + x * 2; });
					array<int> s = array::sort(v, [m](int a, int b) -> bool { return a % m != b % m ? a % m < b % m : a < b; });
					return r[0] + r[1] + s[0] * 100;
				}
				f([7, 12, 30], 5);
			)";
			check_eq(std::string("3042"), run(source).text);
		});
	}
};

}

using closure_capture_push_tests = jai::foundry::tests::closure_capture_push_tests;
FOUNDRY_REGISTER(closure_capture_push_tests)
