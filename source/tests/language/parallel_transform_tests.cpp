// parallel_transform.
// Determinism: same inputs => identical output at every thread count, both backends.
// Admission violations ERROR with location text - never silently serial.

#include <jaiscript/testing/foundry.hpp>
#include "../case_table.hpp"
#include <map>
#include <set>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/parallel_transform.hpp>   // parallel_capture_kind (classification pins)
#include <jaiscript/stdlib/stdlib.hpp>
#include "fuzz/fuzz_parallel_band.hpp"
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/stdlib/spider.hpp>
#include <jaiscript/stdlib/web_text.hpp>
#include <jaiscript/core/jaibite.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/thread_pool.hpp>
#include <jaiscript/detail/thread_pool_access.hpp>
#include <algorithm>
#include <cstring>
#include <sstream>
#include <new>
#include <thread>
#include <atomic>
#include <unordered_set>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// Host objects the hybrid test makes and destroys, from any worker
inline std::atomic<int64_t> parallel_hosts_made{0};
inline std::atomic<int64_t> parallel_hosts_died{0};
// C++ objects of the deferral test, in the order they die (one thread)
inline std::vector<int64_t> parallel_serial_deaths;

class parallel_transform_tests : public suite {
public:
	parallel_transform_tests() : suite("Parallel Transform") {}

	// Deep structural equality: script_value operator== compares container types by
	// held-pointer identity, so nested arrays/maps need an element-wise recursion.
	static bool deep_equal(const script_value& a, const script_value& b) {
		if (a.is_array() && b.is_array()) {
			const auto& av = a.as_array();
			const auto& bv = b.as_array();
			if (av.size() != bv.size()) { return false; }
			for (size_t i = 0; i < av.size(); ++i) {
				if (!deep_equal(av[i], bv[i])) { return false; }
			}
			return true;
		}
		if (a.is_map() && b.is_map()) {
			const auto& am = a.as_map();
			const auto& bm = b.as_map();
			if (am.size() != bm.size()) { return false; }
			auto bi = bm.begin();
			for (auto ai = am.begin(); ai != am.end(); ++ai, ++bi) {
				if (!deep_equal(ai->first, bi->first) || !deep_equal(ai->second, bi->second)) { return false; }
			}
			return true;
		}
		return a == b;
	}

	static bool arrays_equal(const script_value& a, const script_value& b) {
		return deep_equal(a, b);
	}

	// Runs `source` (which must return {parallel, serial} results as a two-element
	// array) at several worker counts and checks parallel == serial for each.
	void check_matches_serial_at(std::shared_ptr<engine> e, const std::string& source,
	                             std::initializer_list<size_t> worker_counts) {
		for (size_t workers : worker_counts) {
			e->parallel_thread_count(workers);
			auto r = e->execute(source);
			check_true(r.is_array());
			const auto& pair = r.as_array();
			check_eq((size_t)2, pair.size());
			check_true(arrays_equal(pair[0], pair[1]));
		}
	}

	void forge_tests() override {
		test("worker_global_reads_through_blocks_see_a_redefinition_between_regions", [this]() {
			// a worker's frames find their chunk's lookup rows once: globals read through cell blocks (entry cells, container sites)
			// and typed operands must see a captured global the caller rebinds between two regions
			auto e = make_engine();
			const std::string src = R"(
				array<float> G = [1.0, 2.0, 3.0, 4.0];
				float K = 2.0;
				int N = 4;
				function row(int y) -> float {
					float s = 0.0;
					for (int i = 0; i < N; ++i) { s += G[i] * K + y; }
					return s;
				}
				array<int> ys = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11];
				var pa = parallel_transform(ys, row);
				var sa = []; for (auto y : ys) { sa.push(row(y)); }
				K = 3.0;
				G = [10.0, 20.0, 30.0, 40.0];
				var pb = parallel_transform(ys, row);
				var sb = []; for (auto y : ys) { sb.push(row(y)); }
				[[pa, pb], [sa, sb]];
			)";
			check_matches_serial_at(e, src, {1, 2, 4});
			e->parallel_thread_count(2);
			check_true(e->execute(src + "pb[11] == 344.0;").as_bool(), "the second region reads the rebound globals");
		});
		// a class's static is program state as a global is: read as of the statement through its class or bare in the class's methods,
		// a write refused, in every parallel form and at every worker count
		test("a_class_static_reads_as_a_global_does_in_a_parallel_body", [this]() {
			const std::string prelude = R"(
				class Plain { static int made = 7; static string tag = "t"; static array<int> list = [1, 2, 3]; static float f = 1.5;
					int bare() { return made + list.size(); } }
				class Kid : Plain { }
				class Acc<T> { static T made = 9; }
				namespace ns { class In { static int k = 4; } int g = 6; }
				int via_fn() { return Plain::made; }
			)";
			const std::pair<const char*, const char*> cases[] = {
				{"array<int> xs = [0, 0, 0]; parallel_for (auto& x : xs) { x = Plain::made; } to_string(xs);", "[7, 7, 7]"},
				{"array<string> xs = [\"\", \"\"]; parallel_for (auto& x : xs) { x = Plain::tag + \"!\"; } to_string(xs);", "[\"t!\", \"t!\"]"},
				{"array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = Plain::list[1] + Plain::list.size(); } to_string(xs);", "[5, 5]"},
				{"array<float> xs = [0.0]; parallel_for (auto& x : xs) { x = Plain::f; } to_string(xs);", "[1.5]"},
				{"array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = Kid::made; } to_string(xs);", "[7, 7]"},
				{"array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = Acc<int>::made; } to_string(xs);", "[9, 9]"},
				{"array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = via_fn(); } to_string(xs);", "[7, 7]"},
				{"array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = ns::In::k + ns::g; } to_string(xs);", "[10, 10]"},
				{"string r = \"ran\"; try { array<int> xs = [0, 0]; parallel_for (auto& x : xs) { ns::g = x; } } catch (e) { r = e; } r;",
				 "parallel_for: body writes enclosing state 'ns::g' at 8:86"},
				{"array<Plain> ps = [Plain(), Plain()]; array<int> xs = [0, 0]; parallel_for (auto& p, auto& x : ps, xs) { x = p.bare(); } to_string(xs);", "[10, 10]"},
				{"to_string(parallel_transform([1, 2], [](int x) { return x + Plain::made; }));", "[8, 9]"},
				{"to_string(parallel_reduce([1, 2], 0, [](int a, int x) { return a + x + Plain::made; }, [](int a, int b) { return a + b; }));", "17"},
				{"Plain::made = 11; array<int> xs = [0, 0]; parallel_for (auto& x : xs) { x = Plain::made; } Plain::made = 7; to_string(xs);", "[11, 11]"},
				{"string r = \"ran\"; try { array<int> xs = [0, 0]; parallel_for (auto& x : xs) { Plain::made = x; } } catch (e) { r = e; } r;",
				 "parallel_for: body writes enclosing state 'Plain::made' at 8:89"},
				{"string r = \"ran\"; try { array<int> xs = [0, 0]; parallel_for (auto& x : xs) { Plain::list.push(1); } } catch (e) { r = e; } r;",
				 "parallel_for: method 'push' may mutate captured state 'Plain::list' at 8:94"},
				{"string r = \"ran\"; try { array<int> xs = [0, 0]; parallel_for (auto& x : xs) { for (auto& v : Plain::list) { v = 1; } } } catch (e) { r = e; } r;",
				 "parallel_for: cannot iterate captured state 'Plain::list' by reference in a parallel body (captured reads are read-only) at 8:82"},
				{"to_string(Plain::made) + to_string(Plain::list);", "7[1, 2, 3]"},
			};
			for (size_t workers : {size_t(1), size_t(2), size_t(4)}) {
				check_each(cases, [&](const auto& c) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					check_eq(std::string(c.second), e->execute(prelude + c.first).to_string());
				});
			}
		});
		// every body shape (strings, float math, nested containers, recursion, captured scalars, maps and read-only methods,
		// a weight fn) lands what the serial loop lands at every worker count
		test("parallel_transform_lands_what_the_serial_loop_lands", [this]() {
			struct serial_case { const char* code; std::vector<size_t> workers; bool stdlib = false; };
			const serial_case cases[] = {
				// each call pushes a frame of the other chunk: its first lookup has no rows yet, a reused record carries another chunk's
				{R"(
				array<float> G = [0.5, 1.5, 2.5];
				int N = 3;
				function fa(float x) -> float { float s = 0.0; for (int i = 0; i < N; ++i) { s += G[i] * x; } return s; }
				function fb(float x) -> float { float s = 1.0; for (int i = 0; i < N; ++i) { s += G[i] - x; } return s; }
				function row(int y) -> float {
					float t = 0.0;
					for (int k = 0; k < 6; ++k) { if (k % 2 == 0) { t += fa(t * 0.25 + y); } else { t += fb(t * 0.5 - y); } }
					return t;
				}
				array<int> ys = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9];
				var p = parallel_transform(ys, row);
				var s = []; for (auto y : ys) { s.push(row(y)); }
				[p, s];
				)", {1, 2, 4}},
				{R"(
				var a = [];
				for (var i = 0; i < 200; i++) { a.push(i); }
				int f(int x) { return x * 3 - 1; }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 2, 8}},
				{R"(
				var a = [];
				for (var i = 0; i < 64; i++) { a.push("item_" + to_string(i * 7)); }
				string f(string s) {
					var upper_len = s.size() * 2;
					return s.substr(0, 4) + "|" + to_string(upper_len);
				}
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 2, 8}, true},
				{R"(
				var a = [];
				for (var i = 0; i < 128; i++) { a.push(1.0 + i * 0.37); }
				float f(float x) { return math::sqrt(x) * 2.0 + math::pow(x, 0.25) - math::floor(x); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 2, 8}, true},
				{R"(
				var a = [];
				for (var i = 0; i < 40; i++) { a.push([i, i * 2, i * 3]); }
				int f(var row) {
					var total = 0;
					for (auto& v : row) { total += v; }
					return total;
				}
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
				{R"(
				var a = [];
				for (var i = 0; i < 32; i++) { a.push({"x": i, "y": i * i}); }
				int f(var m) { return m["x"] + m["y"]; }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
				{R"(
				int helper(int x) { return x % 7 + 1; }
				int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
				int f(int x) { return fib(helper(x)) * 10 + helper(x); }
				var a = [];
				for (var i = 0; i < 60; i++) { a.push(i); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
				{R"(
				var a = [];
				for (var i = 0; i < 24; i++) { a.push(i); }
				var f(int x) { return [x, x * x, "n" + to_string(x)]; }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}, true},
				{R"(
				var scale = 4;
				var bias = 0.5;
				var enabled = true;
				var tag = "v";
				string f(int x) {
					var v = enabled ? x * scale + bias : 0.0;
					return tag + to_string(v);
				}
				var a = [];
				for (var i = 0; i < 48; i++) { a.push(i); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 2, 8}, true},
				// Primitive-keyed primitive map -> borrow-eligible; string keys -> snapshot
				{R"(
				var lut = {};
				lut[1] = 10; lut[2] = 20; lut[3] = 30; lut[4] = 40;
				var names = {"a": 1, "b": 2};
				int f(int x) {
					var hit = lut[x % 4 + 1];
					return hit + names["a"] + names["b"];
				}
				var a = [];
				for (var i = 0; i < 40; i++) { a.push(i); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
				// Nested containers (array of arrays) and by-VALUE iteration over a captured
				// container: both provision as snapshots and match serial exactly
				{R"(
				var table = [[1, 2, 3], [4, 5, 6], [7, 8, 9]];
				int f(int x) {
					var total = table[x % 3][x % 2] * 100;
					for (auto row : table) {
						for (auto v : row) { total += v; }
					}
					return total + table.size();
				}
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(i); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
				// Read-only builtin methods on captured receivers are admitted (size/contains);
				// the weight fn runs at the barrier on the engine backend, so its enclosing
				// reads are plain global reads
				{R"(
				var pool = [5, 6, 7, 8];
				var heavy = 3.0;
				int f(int x) {
					if (pool.contains(x % 10)) { return x + pool.size(); }
					return x;
				}
				float w(int x) { return heavy; }
				var a = [];
				for (var i = 0; i < 40; i++) { a.push(i); }
				var pout = parallel_transform(a, f, w);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout];
				)", {1, 4}},
			};
			check_each(cases, [this](const serial_case& c) {
				auto e = make_engine();
				if (c.stdlib) { jai::stdlib::register_all(*e); }
				for (size_t workers : c.workers) { check_matches_serial_at(e, c.code, {workers}); }
			});
		});

		// A worker body that copies its element string and mutates the copy: the copy-on-write
		// gate unshares on the worker (plain make_strong, no pool) and the element stays intact
		test("string_copy_mutation_in_body_matches_serial", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				var a = [];
				for (var i = 0; i < 64; i++) { a.push("item_" + to_string(i)); }
				string f(string s) {
					string up = s;
					up.to_upper();
					up += "!";
					return s + "|" + up;
				}
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				return [pout, sout, a];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				e->parallel_thread_count(workers);
				auto r = e->execute(src);
				const auto& triple = r.as_array();
				check_eq((size_t)3, triple.size());
				check_true(arrays_equal(triple[0], triple[1]));
				check_eq(std::string("item_5|ITEM_5!"), triple[0].as_array()[5].as<std::string>());
				check_eq(std::string("item_5"), triple[2].as_array()[5].as<std::string>());
			}
		});

		test("byte_identical_across_thread_counts", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				var a = [];
				for (var i = 0; i < 100; i++) { a.push(0.1 + i * 1.7); }
				float f(float x) { return math::sqrt(x) / (x + 0.5) * 3.14159; }
				return parallel_transform(a, f);
			)";
			e->parallel_thread_count(1);
			auto r1 = e->execute(src);
			e->parallel_thread_count(2);
			auto r2 = e->execute(src);
			e->parallel_thread_count(8);
			auto r8 = e->execute(src);
			check_true(arrays_equal(r1, r2));
			check_true(arrays_equal(r1, r8));
		});

		test("thread_count_builtin", [this]() {
			auto e = make_engine();
			auto r = e->execute("return thread_count();");
			check_ge(r.as_int(), (int64_t)1);
			e->parallel_thread_count(3);
			check_eq((int64_t)3, e->execute("return thread_count();").as_int());
		});

		test("performance_cores_lie_within_the_hardware_threads_and_stay_stable", [this]() {
			const size_t hardware = std::max<size_t>(1, std::thread::hardware_concurrency());
			const size_t cores = jai::thread_pool::performance_core_count();
			check_ge(cores, (size_t)1);
			check_true(cores <= hardware);
			check_eq(cores, jai::thread_pool::performance_core_count());
		});

		test("auto_thread_count_is_the_performance_cores_below_the_hardware_threads", [this]() {
			const size_t hardware = std::max<size_t>(1, std::thread::hardware_concurrency());
			const size_t automatic = std::max<size_t>(1, std::min(jai::thread_pool::performance_core_count(), hardware - 1));
			auto e = make_engine();
			check_eq(automatic, e->parallel_thread_count());
			check_eq((int64_t)automatic, e->execute("return thread_count();").as_int());
			e->parallel_thread_count(automatic + 5);
			check_eq(automatic + 5, e->parallel_thread_count());
			check_eq((int64_t)(automatic + 5), e->execute("return thread_count();").as_int());
			e->parallel_thread_count(1);
			check_eq((size_t)1, e->parallel_thread_count());
			e->parallel_thread_count(0);
			check_eq(automatic, e->parallel_thread_count());
			check_eq((int64_t)automatic, e->execute("return thread_count();").as_int());
		});

		test("empty_and_small_arrays", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(8);
			auto r = e->execute(R"(
				int f(int x) { return x + 1; }
				var empty_out = parallel_transform([], f);
				var tiny_out = parallel_transform([1, 2, 3], f);
				return [empty_out.size(), tiny_out[0], tiny_out[2]];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)2, vals[1].as_int());
			check_eq((int64_t)4, vals[2].as_int());
		});

		// === Admission: contract A - violations ERROR (never silent-serial) ===

		// a body the region cannot admit is refused with its verdict (the run returns the caught error text)
		test("parallel_transform_refuses_what_it_cannot_admit_with_its_verdict", [this]() {
			struct verdict_case { const char* code; std::vector<const char*> verdict; };
			const verdict_case cases[] = {
				{R"(
				var g = 0;
				int f(int x) { g = x; return x; }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform: body writes enclosing state 'g'", " at "}},
				{R"(
				int f(int x) { sleep(0.0); return x; }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"host function 'sleep' is marked jai::serial and cannot be called in a parallel body"}},
				// a coroutine's minted value is not a plain script function payload
				{R"(
				coroutine int f(int x) { yield x; return x; }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform"}},
				{R"(
				int f(int x) {
					auto g = [](int y) { return y * 2; };
					return g(x);
				}
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"lambdas are not allowed in a parallel body"}},
				{R"(
				int f(int x) { var h = 5; return h(x); }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"call target 'h' is not statically resolvable"}},
				{R"(
				int g(int& x) { return x; }
				try { parallel_transform([1, 2, 3], g); } catch (e) { return e; }
				return "no-error";
				)", {"may not take its element by reference"}},
				{R"(
				int g(int y) { return y; }
				int f(int x) { parallel_transform([1], g); return x; }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"host function 'parallel_transform' is marked jai::serial and cannot be called in a parallel body"}},
				{R"(
				try { parallel_transform(5, thread_count); } catch (e) { return e; }
				return "no-error";
				)", {"first argument must be an array"}},
				{R"(
				try { parallel_transform([1, 2], 7); } catch (e) { return e; }
				return "no-error";
				)", {"fn must be a script-defined function"}},
				// of an overload set the members the call's argument count admits are held to the rules, whichever its types select; an
				// overloaded function with a coroutine among them and a class's static field that holds a function are refused by name
				{R"(
				int total = 0;
				int tally(int x) { return x; }
				int tally(int x, float by) { return x; }
				int tally(int x, int by) { total += by; return x; }
				int f(int x) { return tally(x, 1.5); }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform: body writes enclosing state 'total' at 5:"}},
				{R"(
				int total = 0;
				int raise(int& x) { x += 1; return x; }
				int raise(string s) { return s.size(); }
				int f(int x) { return raise(total); }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform: ", "'total'", " at 5:"}},
				{R"(
				namespace ns { int each(int x) { return x; } coroutine int each(string s) { yield 1; } }
				int f(int x) { return ns::each(x); }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform: call target 'ns::each' is not a plain function at 3:"}},
				{R"(
				class C { static function<int(int)> twice = [](int x) { return x * 2; }; }
				int f(int x) { return C::twice(x); }
				try { parallel_transform([1, 2, 3], f); } catch (e) { return e; }
				return "no-error";
				)", {"parallel_transform: call target 'C::twice' is not a function known at admission time at 3:"}},
			};
			check_each(cases, [](const verdict_case& c) {
				auto e = make_engine();
				const auto msg = e->execute(c.code).as<std::string>();
				for (const char* part : c.verdict) { check_true(msg.find(part) != std::string::npos, msg); }
			});
		});

		// === Captured reads (v0.5): enclosing state is READABLE, proven-read-only ===

		test("captured_grid_subscript_borrow", [this]() {
			auto e = make_engine();
			// The motivating shape: a flat all-primitive grid consumed by subscript reads.
			// On the vm this provisions as a BORROW (zero-copy raw reads); elsewhere as a
			// snapshot - semantics identical either way (pinned below).
			const std::string src = R"(
				var grid = [];
				for (var i = 0; i < 900; i++) { grid.push(i * 7 % 256); }
				var w = 30;
				int f(int row) {
					var total = 0;
					for (var x = 0; x < w; x++) { total += grid[row * w + x]; }
					return total * 2 + grid[row];
				}
				var rows = [];
				for (var r = 0; r < 30; r++) { rows.push(r); }
				var pout = parallel_transform(rows, f);
				var sout = [];
				for (auto r : rows) { sout.push(f(r)); }
				return [pout, sout];
			)";
			check_matches_serial_at(e, src, {1, 2, 8});
			// Classification pin: an all-primitive, subscript-only grid rides the borrow
			// tier (zero-copy raw reads) on BOTH backends; the scalar copies per worker
			const auto& caps = detail::engine_access::last_parallel_captures(*e);
			const uint64_t grid_id = detail::engine_access::symbolize(*e, "grid");
			const uint64_t w_id = detail::engine_access::symbolize(*e, "w");
			bool saw_grid = false, saw_w = false;
			for (const auto& [id, kind] : caps) {
				if (id == grid_id) {
					saw_grid = true;
					check_eq((int)detail::parallel_capture_kind::borrow, (int)kind);
				}
				if (id == w_id) {
					saw_w = true;
					check_eq((int)detail::parallel_capture_kind::scalar, (int)kind);
				}
			}
			check_true(saw_grid);
			check_true(saw_w);
		});

		test("captured_string_table_borrows", [this]() {
			// A string table touched only by subscript reads is a BORROW like a numeric one
			// (the glyph-palette workload): workers read the live root storage and a string
			// read mints the bytes, never the handle, so nothing is copied at the barrier.
			// Both the var table and the typed array<string> table take the tier
			for (const char* decl : {"var pal = [];", "array<string> pal = [];"}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				const std::string src = std::string(decl) + R"(
					for (var i = 0; i < 16; i++) { pal.push("c" + to_string(i * 3)); }
					string f(int x) { return pal[x % 16] + "|" + pal[(x * 5) % 16]; }
					var a = [];
					for (var i = 0; i < 64; i++) { a.push(i); }
					var pout = parallel_transform(a, f);
					var sout = [];
					for (auto x : a) { sout.push(f(x)); }
					return [pout, sout];
				)";
				check_matches_serial_at(e, src, {1, 2, 8});
				const auto& caps = detail::engine_access::last_parallel_captures(*e);
				const uint64_t pal_id = detail::engine_access::symbolize(*e, "pal");
				bool saw = false;
				for (const auto& [id, kind] : caps) {
					if (id == pal_id) {
						saw = true;
						check_eq((int)detail::parallel_capture_kind::borrow, (int)kind);
					}
				}
				check_true(saw);
			}
		});

		test("borrowed_string_cells_reread_across_rebuilt_tables", [this]() {
			// A worker serves repeated reads of one table cell from its own copy of the bytes.
			// The copy must stay the worker's own (a body that appends to its local never
			// reaches the table or the next read), and a table rebuilt between regions with
			// different text at the same cells must be read fresh; string literals evaluated
			// in the body come from the worker's per-chunk copy the same way.
			for (const char* decl : {"var pal = [];", "array<string> pal = [];"}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				const std::string src = std::string(decl) + R"(
					var a = [];
					for (var i = 0; i < 96; i++) { a.push(i); }
					string f(int x) {
						string s = pal[x % 8];
						s += "!";
						string t = pal[x % 8];
						string lit = "<";
						lit += pal[(x * 3) % 8];
						return s + t + lit + ">" + pal[x % 8];
					}
					var pout = [];
					var sout = [];
					for (int round = 0; round < 4; round++) {
						pal.clear();
						for (var i = 0; i < 8; i++) { pal.push("r" + to_string(round) + "c" + to_string(i)); }
						var p = parallel_transform(a, f);
						for (auto v : p) { pout.push(v); }
						for (auto x : a) { sout.push(f(x)); }
					}
					return [pout, sout];
				)";
				check_matches_serial_at(e, src, {1, 2, 8});
			}
		});

		test("published_worker_strings_are_not_touched_by_later_regions", [this]() {
			// A literal or a borrowed table cell returned from a region lands in the parent's
			// output as the worker's own node; the worker releases every cached handle at the
			// end of its chunk, so the main thread copying that node races nothing in a later
			// region. Bytes stay right under copy-on-write either way; this pins the values and
			// the sharing shape (the XTHREAD canary build pins the counts).
			for (size_t workers : {size_t(1), size_t(8)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					array<string> pal = ["p0", "p1", "p2", "p3"];
					var a = [];
					for (var i = 0; i < 64; i++) { a.push(i); }
					string lit(int x) { return "L"; }
					string cell(int x) { return pal[x % 4]; }
					var first = parallel_transform(a, lit);
					var cells = parallel_transform(a, cell);
					first[3] += "!";
					cells[5] += "?";
					var second = parallel_transform(a, lit);
					var cells2 = parallel_transform(a, cell);
					string held = first[7];
					var third = parallel_transform(a, lit);
					held += "#";
					return [first[3], first[4], second[3], cells[5], cells[6], cells2[5], held, third[7], pal[1]];
				)");
				const auto& out = r.as_array();
				check_eq(std::string("L!"), out[0].as_string());
				check_eq(std::string("L"), out[1].as_string());
				check_eq(std::string("L"), out[2].as_string());
				check_eq(std::string("p1?"), out[3].as_string());
				check_eq(std::string("p2"), out[4].as_string());
				check_eq(std::string("p1"), out[5].as_string());
				check_eq(std::string("L#"), out[6].as_string());
				check_eq(std::string("L"), out[7].as_string());
				check_eq(std::string("p1"), out[8].as_string());
			}
		});

		test("a_worker_reading_more_table_cells_than_its_cache_holds_reads_them_all", [this]() {
			// A worker keeps copies of up to 8192 borrowed cells and starts over past that: a region reading 20000 distinct cells, some
			// twice and some published, reads every one right, and so does the next region over the same table after a rebuild of half
			for (size_t workers : {size_t(2), size_t(8)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					array<string> cells = [];
					for (int i = 0; i < 20000; i++) { cells.push("c" + to_string(i)); }
					var a = [];
					for (int i = 0; i < 64; i++) { a.push(i); }
					string row(int x) {
						int n = 0;
						string last = "";
						for (int k = x; k < 20000; k += 64) {
							string s = cells[k];
							string t = cells[k];
							n += s.size() + t.size();
							last = s;
						}
						return last + ":" + to_string(n);
					}
					var first = parallel_transform(a, row);
					for (int i = 0; i < 20000; i += 2) { cells[i] = "d" + to_string(i); }
					var second = parallel_transform(a, row);
					var serial1 = [];
					var serial2 = [];
					for (int i = 0; i < 20000; i++) { cells[i] = "c" + to_string(i); }
					for (auto x : a) { serial1.push(row(x)); }
					for (int i = 0; i < 20000; i += 2) { cells[i] = "d" + to_string(i); }
					for (auto x : a) { serial2.push(row(x)); }
					return [first == serial1, second == serial2, first[0], second[1]];
				)");
				const auto& out = r.as_array();
				check_true(out[0].as<bool>(), "first region");
				check_true(out[1].as<bool>(), "second region");
				check_eq(std::string("c19968:"), out[2].as_string().substr(0, 7));
				check_eq(std::string("c19969:"), out[3].as_string().substr(0, 7));
			}
		});

		test("kept_worker_strings_published_by_a_later_region_are_released", [this]() {
			// A worker keeps its copy of a table cell across regions while no holder outlives the chunk; a later region that hands the same
			// copy out into the parent's output releases it at that chunk's end, and a region after it that only reads the cell again
			// never sees the published node. Values pinned here; the XTHREAD canary build pins the counts
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					array<string> pal = ["p0", "p1", "p2", "p3"];
					var a = [];
					for (var i = 0; i < 64; i++) { a.push(i); }
					int len(int x) { string s = pal[x % 4]; return s.size() + x; }
					string cell(int x) { return pal[x % 4]; }
					var sizes = parallel_transform(a, len);
					var cells = parallel_transform(a, cell);
					var sizes2 = parallel_transform(a, len);
					cells[1] += "!";
					cells[2] += "?";
					var cells2 = parallel_transform(a, cell);
					var sizes3 = parallel_transform(a, len);
					return [sizes[5], cells[1], cells[2], cells[5], sizes2[6], cells2[1], cells2[2], sizes3[7], pal[1], pal[2]];
				)");
				const auto& out = r.as_array();
				check_eq((int64_t)7, out[0].as_int());
				check_eq(std::string("p1!"), out[1].as_string());
				check_eq(std::string("p2?"), out[2].as_string());
				check_eq(std::string("p1"), out[3].as_string());
				check_eq((int64_t)8, out[4].as_int());
				check_eq(std::string("p1"), out[5].as_string());
				check_eq(std::string("p2"), out[6].as_string());
				check_eq((int64_t)9, out[7].as_int());
				check_eq(std::string("p1"), out[8].as_string());
				check_eq(std::string("p2"), out[9].as_string());
			}
		});

		test("a_pool_worker_that_never_starts_holds_no_region", [this]() {
			// The region's one pool worker is busy with a host task until the region has returned: the calling thread claims every
			// block itself, the join revokes the task that never started, and the task that runs once the worker is free touches
			// nothing. The watchdog only frees the worker if the region waited for it (it would wait forever otherwise)
			auto e = make_engine();
			e->parallel_thread_count(2);
			auto warm = e->execute(R"(
				var w = [];
				for (int i = 0; i < 64; i++) { w.push(i); }
				var ws = parallel_transform(w, [](int x) { return x + 1; });
				return ws[63];
			)");
			check_eq((int64_t)64, warm.as_int());
			jai::thread_pool* pool = detail::engine_access::parallel_state(*e).pool.get();
			check_true(pool != nullptr);
			std::atomic<bool> worker_busy{false}, release{false}, released_by_watchdog{false};
			pool->submit_to(0, [&worker_busy, &release] {
				worker_busy.store(true);
				while (!release.load()) { std::this_thread::yield(); }
			});
			while (!worker_busy.load()) { std::this_thread::yield(); }
			std::thread watchdog([&release, &released_by_watchdog] {
				for (int i = 0; i < 1000 && !release.load(); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
				if (!release.exchange(true)) { released_by_watchdog.store(true); }
			});
			auto r = e->execute(R"(
				var a = [];
				for (int i = 0; i < 64; i++) { a.push(i); }
				var out = parallel_transform(a, [](int x) { return x * 3; });
				int sum = 0;
				for (auto v : out) { sum += v; }
				return sum;
			)");
			const std::vector<size_t> bounds = detail::engine_access::last_parallel_chunk_bounds(*e);
			release.store(true);
			watchdog.join();
			check_false(released_by_watchdog.load());
			check_eq((int64_t)(3 * 63 * 64 / 2), r.as_int());
			check_eq((size_t)3, bounds.size());
			check_eq((size_t)64, bounds[1]);   // the calling thread ran every element
			auto again = e->execute(R"(
				var b = [];
				for (int i = 0; i < 64; i++) { b.push(i); }
				var o = parallel_transform(b, [](int x) { return x - 1; });
				return o[0] + o[63];
			)");
			check_eq((int64_t)61, again.as_int());
		});

		test("typed_decls_read_borrowed_tables_like_the_kernel", [this]() {
			// A worker reads a captured table through the borrow; `T x = tbl[i]` lands
			// on a raw scalar slot exactly as the
			// borrow kernel would mint it, strings stay the kernel's (bytes, never the main
			// thread's handle), and every miss (out of range, a mismatched kind) keeps the
			// kernel's text. The same body serial against the live arrays is the oracle.
			for (bool proofs : {true, false}) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->type_proofs(proofs);
					e->parallel_thread_count(workers);
					auto r = e->execute(R"(
						array<int> ints = [10, 20, 30, 40];
						array<float> fls = [0.5, 1.5, 2.5, 3.5];
						var het = [1, 2.5, true, 'c', "s"];
						array<string> strs = ["a", "b", "c", "d"];
						var mixed = ["x", 7];
						var idx = [];
						for (var i = 0; i < 16; i++) { idx.push(i); }
						string body(int i) {
							int a = ints[i % 4];
							int a2 = ints[(i + 1) % 4];
							float f = fls[i % 4];
							float w = ints[i % 4];
							int h0 = het[0];
							float h1 = het[1];
							bool h2 = het[2];
							char h3 = het[3];
							string h4 = het[4];
							string s = strs[i % 4];
							var v = ints[(i + 2) % 4];
							return `${to_string(a)},${to_string(a2)},${to_string(f)},${to_string(w)},${to_string(h0)},${to_string(h1)},${to_string(h2)},${h3},${h4},${s},${to_string(v)}`;
						}
						int oob(int i) { int a = ints[i + 4]; return a; }
						int wrong(int i) { int a = mixed[i % 2]; return a; }
						var serial = [];
						for (var i = 0; i < 16; i++) { serial.push(body(i)); }
						var out = parallel_transform(idx, body);
						bool same = out.size() == serial.size();
						for (var i = 0; i < 16; i++) { if (out[i] != serial[i]) { same = false; } }
						string oob_msg = ""; string wrong_msg = ""; string wrong_serial = "";
						try { parallel_transform(idx, oob); } catch (err) { oob_msg = err; }
						try { parallel_transform(idx, wrong); } catch (err) { wrong_msg = err; }
						try { wrong(0); } catch (err) { wrong_serial = err; }
						return [same, out[1], oob_msg, wrong_msg, wrong_serial, ints[1], het[0]];
					)");
					const auto& out = r.as_array();
					const std::string label = std::string(proofs ? "proofs" : "no-proofs") + " workers=" + std::to_string(workers);
					check_true(out[0].as<bool>(), label + ": the region matches the serial body");
					check_eq(std::string("20,30,1.5,20.0,1,2.5,true,c,s,b,40"), out[1].as_string(), label + ": row 1");
					check_true(out[2].as_string().find("reading a captured array in a parallel body") != std::string::npos, label + ": captured out-of-range text: " + out[2].as_string());
					check_eq(std::string("Cannot initialize 'a' (declared int) with string"), out[4].as_string(), label + ": the serial mismatch text");
					// a worker never interns the slot's name, so it raises the slot-less shape of the same text
					check_true(out[3].as_string().find("Cannot initialize a variable declared int with string") != std::string::npos, label + ": the region's mismatch text is the kernel's slot-less shape: " + out[3].as_string());
					check_eq((int64_t)20, out[5].as_int(), label + ": the table is untouched");
					check_eq((int64_t)1, out[6].as_int(), label + ": the hetero table is untouched");
				}
			}
		});

		test("shared_literal_strings_inside_elements_detach_before_workers_copy", [this]() {
			// Every Node built from one class holds the SAME string node for a literal-seeded
			// map key ("a"), a string field default ("leaf" inside the nested Leaf) and a typed
			// string buffer pushed from a literal; a worker that copies its element (a by-value
			// parameter the read-only proof cannot elide: f passes it whole to side) copies those
			// handles, so the barrier must have detached every one of them first (the counts are
			// not atomic; the XTHREAD canary build aborts at the racing touch). Pinned by the
			// post-region counts: each instance owns its strings alone.
			auto e = make_engine();
			e->parallel_thread_count(8);
			auto r = e->execute(R"(
				class Leaf { int v = 0; string tag = "leaf"; Leaf() {} Leaf(int n) { v = n; } }
				class Node {
					int id = 0; Leaf leaf = Leaf(0); array<string> names = []; map<string, int> counts = {};
					Node() {}
					Node(int n) { id = n; leaf = Leaf(n * 2); names.push("nm"); names.push("nm"); counts["a"] = n * 3; }
				}
				array<Node> nodes = [];
				for (int i = 0; i < 48; i++) { nodes.push(Node(i)); }
				int side(Node n) { return n.names.size(); }
				int f(Node n) { return n.id + n.leaf.v + n.counts["a"] + n.leaf.tag.size() + side(n); }
				var pout = parallel_transform(nodes, f);
				var sout = [];
				for (auto x : nodes) { sout.push(f(x)); }
				return [pout, sout];
			)");
			const auto& pair = r.as_array();
			check_true(arrays_equal(pair[0], pair[1]), "the region matches the serial loop");
			check_eq((int64_t)(5 + 10 + 15 + 4 + 2), pair[0].as_array()[5].as_int());
			script_value nodes = e->get_variable("nodes");
			const script_array* arr = nodes.deref().unchecked_array_node();
			check_true(arr && arr->is_typed() && arr->kind() == script_array::kind_t::obj, "typed object array");
			auto cd = detail::engine_access::get_class_registry(*e).find_script_class("Node");
			auto leaf_cd = detail::engine_access::get_class_registry(*e).find_script_class("Leaf");
			check_not_null(cd); check_not_null(leaf_cd);
			const uint32_t counts_slot = cd->field_slot(detail::engine_access::symbolize(*e, "counts"));
			const uint32_t names_slot = cd->field_slot(detail::engine_access::symbolize(*e, "names"));
			const uint32_t leaf_slot = cd->field_slot(detail::engine_access::symbolize(*e, "leaf"));
			const uint32_t tag_slot = leaf_cd->field_slot(detail::engine_access::symbolize(*e, "tag"));
			for (size_t i = 0; i < arr->size(); ++i) {
				auto* inst = static_cast<class_instance*>(arr->objs()[i].handle->object());
				const script_value* counts = inst->field_slot_value(counts_slot);
				check_true(counts && counts->is_map() && !counts->unchecked_as_map().empty(), "counts present");
				const script_value& key = counts->unchecked_as_map().begin()->first;
				check_eq((long)1, (long)const_cast<script_value&>(key).unchecked_get_string_storage().use_count(), "map key detached for element " + std::to_string(i));
				const script_value* names = inst->field_slot_value(names_slot);
				const script_array* nn = names ? names->unchecked_array_node() : nullptr;
				check_true(nn && nn->is_typed() && nn->kind() == script_array::kind_t::str && nn->size() == 2, "names is a string buffer");
				check_eq((long)1, (long)nn->strs()[0].use_count(), "string buffer slot 0 detached for element " + std::to_string(i));
				check_eq((long)1, (long)nn->strs()[1].use_count(), "string buffer slot 1 detached for element " + std::to_string(i));
				const script_value* leaf = inst->field_slot_value(leaf_slot);
				auto* leaf_inst = leaf ? static_cast<class_instance*>(leaf->get_object_holder()->object()) : nullptr;
				const script_value* tag = leaf_inst ? leaf_inst->field_slot_value(tag_slot) : nullptr;
				check_true(tag && tag->is_string(), "tag present");
				check_eq((long)1, (long)const_cast<script_value*>(tag)->unchecked_get_string_storage().use_count(), "nested string field detached for element " + std::to_string(i));
			}
		});

		test("string_input_sharing_one_literal_node_matches_serial", [this]() {
			// A transform over strings that all share one node (a literal pushed in a loop):
			// the by-value element copy in each worker touches that node's count, so the source
			// is never "exclusive by construction" and the barrier detaches the boxed range
			for (int round = 0; round < 6; ++round) {
				auto e = make_engine();
				e->parallel_thread_count(8);
				auto r = e->execute(R"(
					array<string> typed = [];
					var hetero = [];
					for (int i = 0; i < 400; i++) { typed.push("lit"); hetero.push("lit"); }
					string f(string s) { return s + "!"; }
					var p1 = parallel_transform(typed, f);
					var p2 = parallel_transform(hetero, f);
					var s1 = []; var s2 = [];
					for (auto x : typed) { s1.push(f(x)); }
					for (auto x : hetero) { s2.push(f(x)); }
					return [p1, s1, p2, s2, typed[7], hetero[7]];
				)");
				const auto& out = r.as_array();
				check_true(arrays_equal(out[0], out[1]), "typed string source");
				check_true(arrays_equal(out[2], out[3]), "hetero string source");
				check_eq(std::string("lit"), out[4].as_string());
				check_eq(std::string("lit"), out[5].as_string());
			}
		});

		test("a_spinup_window_keeps_every_region_in_it_finding_the_workers_awake", [this]() {
			// Counts, never times. With a zero spindown a worker parks right after its region; a spinup window wakes each parked worker
			// once, a call while every worker is awake wakes none, every region inside the window finds none parked, and once a short
			// window closes they park again (the loops below wait for that, bounded only by the suite's own deadline). Settled is an idle pool
			// too: a chunk the join revoked stays queued, and its worker counts as parked until it wakes to drop it
			const std::string region = R"(
				var a = [];
				for (int i = 0; i < 64; i++) { a.push(i); }
				var o = parallel_transform(a, [](int x) { return x * 2; });
				return o[63];
			)";
			const auto pool_of = [&](jai::engine& e) {
				check_eq((int64_t)126, e.execute(region).as_int());
				return detail::engine_access::parallel_state(e).pool.get();
			};
			const auto settled = [](jai::thread_pool& pool, size_t parked) {
				for (auto counts = detail::thread_pool_access::wakes(pool); counts.parked != parked || counts.outstanding != 0; counts = detail::thread_pool_access::wakes(pool)) {
					std::this_thread::yield();
				}
			};
			{
				auto e = make_engine();
				e->parallel_thread_count(4);
				e->parallel_spindown_us(0);
				jai::thread_pool* pool = pool_of(*e);
				check_true(pool != nullptr);
				const size_t workers = pool->worker_count();
				settled(*pool, workers);
				e->parallel_spinup_us(60u * 1000u * 1000u);
				const auto before = detail::thread_pool_access::wakes(*pool);
				e->parallel_spinup();
				check_eq(before.spinup_wakes + workers, detail::thread_pool_access::wakes(*pool).spinup_wakes, "each parked worker woken once");
				settled(*pool, 0);
				e->parallel_spinup();
				check_eq(before.spinup_wakes + workers, detail::thread_pool_access::wakes(*pool).spinup_wakes, "with every worker awake the call wakes none");
				const uint64_t submit_wakes = detail::thread_pool_access::wakes(*pool).submit_wakes;
				for (int k = 0; k < 4; ++k) {
					check_eq((int64_t)126, e->execute(region).as_int());
					check_eq(submit_wakes, detail::thread_pool_access::wakes(*pool).submit_wakes, "a region inside the window finds every worker awake");
				}
			}
			{
				auto e = make_engine();
				e->parallel_thread_count(4);
				e->parallel_spindown_us(0);
				jai::thread_pool* pool = pool_of(*e);
				const size_t workers = pool->worker_count();
				settled(*pool, workers);
				e->parallel_spinup_us(1000);
				const uint64_t woken = detail::thread_pool_access::wakes(*pool).spinup_wakes;
				e->parallel_spinup();
				check_eq(woken + workers, detail::thread_pool_access::wakes(*pool).spinup_wakes);
				settled(*pool, workers);   // no region came: the window closed and each parked again
				e->parallel_spinup_us(0);
				e->parallel_spinup();
				check_eq(woken + workers, detail::thread_pool_access::wakes(*pool).spinup_wakes, "a zero window makes the call do nothing");
			}
		});

		test("parallel_spinup_never_changes_a_result", [this]() {
			// The builtin from a script, before any pool exists, between regions and inside a body (where it does nothing): the
			// results are the serial loop's on both backends
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					parallel_spinup();
					var a = [];
					for (int i = 0; i < 200; i++) { a.push(i); }
					var o = parallel_transform(a, [](int x) { parallel_spinup(); return x * 3 + 1; });
					parallel_spinup();
					parallel_for (auto& v : a) { parallel_spinup(); v = v + 1; }
					int sum = 0;
					for (int i = 0; i < 200; i++) { sum += o[i] - a[i]; }
					return sum;
				)");
				check_eq((int64_t)(2 * 199 * 200 / 2), r.as_int());
			}
		});

		test("spindown_budget_changes_no_result", [this]() {
			// The pool's spin-before-park budget is a wake-latency knob: dense regions with the
			// default budget, the same regions with every wake through the kernel (0), and a
			// budget flipped between regions all produce the serial loop's results at 8 workers
			const char* src = R"(
				class P { int v = 0; float w = 0.0; }
				array<P> ps = [];
				for (int i = 0; i < 64; i++) { P p = P(); p.v = i; ps.push(p); }
				var acc = [];
				for (int round = 0; round < 12; round++) {
					parallel_for (auto& p : ps) { p.v = p.v * 3 + round; p.w = p.w + p.v * 0.5; }
					int f(P p) { return p.v * 2; }
					var t = parallel_transform(ps, f);
					acc.push(t[63]);
				}
				to_json([acc, ps[63].v, ps[63].w]);
			)";
			std::vector<std::string> outs;
			for (size_t budget : {size_t(1000), size_t(0), size_t(50)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(8);
				check_eq((size_t)1000, e->parallel_spindown_us(), "default budget");
				e->parallel_spindown_us(budget);
				check_eq(budget, e->parallel_spindown_us());
				outs.push_back(e->execute(src).as_string());
				if (budget == 50) { e->parallel_spindown_us(1000); check_eq(outs.back(), e->execute(src).as_string(), "budget flipped on a live pool"); }
			}
			auto s = make_engine();
			jai::stdlib::register_all(*s);
			s->parallel_thread_count(1);
			const std::string serial = s->execute(src).as_string();
			for (const auto& o : outs) { check_eq(serial, o); }
		});

		test("shared_block_partition_covers_every_element_once", [this]() {
			// Without a weight hint the elements go out in blocks of max(1, n / 8W), each worker's first block its own and every later
			// block to whichever worker finishes first. Every element is visited exactly once, the zip's arrays step together, a
			// by-value transform lands every result at its own index, the first failing element is still the lowest index, and the
			// published chunk counts cover the range (the blocks each worker took, whatever the timing)
			for (size_t workers : {size_t(1), size_t(2), size_t(3), size_t(7), size_t(8)}) {
				auto e = make_engine();
				e->execution_budget(0);   // timing-free: a loaded machine must not trip the default budget
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					array<int> xs = []; array<int> ys = []; var seen = [];
					for (int i = 0; i < 37; i++) { xs.push(i); ys.push(100 + i); seen.push(0); }
					parallel_for (auto& x : xs) { x = x * 3 + 1; }
					parallel_for (auto& x, auto& y : xs, ys) { y = y + x; }
					int f(int v) { return v - 1; }
					var t = parallel_transform(xs, f);
					var sx = []; var sy = []; var st = [];
					for (int i = 0; i < 37; i++) { sx.push(i * 3 + 1); sy.push(100 + i + i * 3 + 1); st.push(i * 3); }
					return [xs == sx, ys == sy, t == st];
				)");
				const auto& out = r.as_array();
				const std::string label = "workers=" + std::to_string(workers);
				check_true(out[0].as<bool>(), label + " in-place range");
				check_true(out[1].as<bool>(), label + " zip");
				check_true(out[2].as<bool>(), label + " transform");
				const auto& b = detail::engine_access::last_parallel_chunk_bounds(*e);
				check_eq(workers + 1, b.size(), label + " chunk count");
				check_eq((size_t)37, b.back(), label + " counts sum to n");
				for (size_t k = 0; k + 1 < b.size(); ++k) { check(b[k] <= b[k + 1], label + " counts are cumulative"); }
				auto failed = e->execute(R"(
					string msg = "";
					array<int> bad = []; for (int i = 0; i < 37; i++) { bad.push(i); }
					try { parallel_for (auto& b : bad) { if (b >= 5 && b % 2 == 1) { throw "odd " + to_string(b); } } } catch (err) { msg = err; }
					return msg;
				)");
				check_eq(std::string("odd 5"), failed.as_string(), label + " lowest failing element wins");
			}
			// many elements with uneven costs over many workers: every element once, and the lowest failing element still wins
			for (int round = 0; round < 10; ++round) {
				auto e = make_engine();
				e->execution_budget(0);   // the Debug interpreter's 3000-element passes outrun the default on a loaded machine
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(6);
				auto r = e->execute(R"(
					array<int> xs = []; array<int> ys = []; for (int i = 0; i < 3000; i++) { xs.push(i); ys.push(i); }
					parallel_for (auto& x : xs) { int s = 0; for (int k = 0; k < x % 97; k++) { s = s + k; } x = x * 2 + s % 2; }
					for (auto& y : ys) { int c = y % 97; y = y * 2 + (c * (c - 1) / 2) % 2; }
					array<int> zs = []; for (int i = 0; i < 3000; i++) { zs.push(i); }
					string msg = "";
					try { parallel_for (auto& z : zs) { if (z >= 2400 && z % 7 == 0) { throw "at " + to_string(z); } } } catch (err) { msg = err; }
					return to_string(xs == ys) + " " + msg;
				)");
				check_eq(std::string("true at 2401"), r.as_string(), "round " + std::to_string(round));
			}
		});

		test("captured_snapshot_result_never_aliases", [this]() {
			auto e = make_engine();
			// `return s` shares the worker's snapshot handle - the result path must
			// materialize it, or elements produced by ONE worker would alias each other
			// while elements from different workers don't (worker-count-visible!)
			for (size_t workers : {size_t(1), size_t(8)}) {
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					var s = [1, 2, 3];
					var f(int i) { return s; }
					var a = [];
					for (var i = 0; i < 24; i++) { a.push(i); }
					var pout = parallel_transform(a, f);
					pout[0].push(99);
					return [pout[0].size(), pout[1].size(), pout[23].size()];
				)");
				const auto& sizes = r.as_array();
				check_eq((int64_t)4, sizes[0].as_int());
				check_eq((int64_t)3, sizes[1].as_int());
				check_eq((int64_t)3, sizes[2].as_int());
			}
		});

		test("captured_snapshot_charges_memory_cap_borrow_does_not", [this]() {
			auto e = make_engine();
			e->execution_budget(0);   // Debug-interpreter array build outruns the 1s default
			e->execute(R"(
				var big = [];
				for (var i = 0; i < 8000; i++) { big.push(i); }
			)");
			e->memory_cap(32 * 1024);
			e->parallel_thread_count(4);
			// Whole-value read -> snapshot -> barrier detach charges the enclosing
			// execute's memory accounting -> catchable memory-cap raise at a back-edge
			auto r = e->execute(R"(
				var f(int i) { return big; }
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(i); }
				try {
					var pout = parallel_transform(a, f);
					for (var i = 0; i < 4; i++) { var nudge = i; }
					return "no-error";
				} catch (e) { return e; }
			)");
			check_true(r.as<std::string>().find("memory cap") != std::string::npos);

			// Borrow tier: subscript-only reads of the same container copy NOTHING, so
			// the same cap stays untouched (both backends)
			{
				auto e2 = make_engine();
				e2->execution_budget(0);
				e2->execute(R"(
					var big = [];
					for (var i = 0; i < 8000; i++) { big.push(i); }
				)");
				e2->memory_cap(32 * 1024);
				e2->parallel_thread_count(4);
				auto r2 = e2->execute(R"(
					int f(int i) { return big[i * 7 % 8000]; }
					var a = [];
					for (var i = 0; i < 64; i++) { a.push(i); }
					try {
						var pout = parallel_transform(a, f);
						for (var i = 0; i < 4; i++) { var nudge = i; }
						return pout[0];
					} catch (e) { return e; }
				)");
				check_true(r2.is_int());
			}
		});

		test("captured_write_rejection_matrix", [this]() {
			auto e = make_engine();
			auto expect_error = [&](const char* body_line, const char* fragment) {
				const std::string src = std::string(R"(
					var g = [1, 2, 3];
					int helper_ref(int& a) { return a; }
					int f(int x) { )") + body_line + R"( return x; }
					try { parallel_transform([1, 2, 3, 4], f); } catch (e) { return e; }
					return "no-error";
				)";
				auto r = e->execute(src);
				auto msg = r.as<std::string>();
				check_true(msg.find(fragment) != std::string::npos);
				check_true(msg.find(" at ") != std::string::npos);   // line:col position
			};
			expect_error("g = [9];", "body writes enclosing state 'g'");
			expect_error("g[0] = 5;", "body writes enclosing state 'g'");
			expect_error("g[0] += 1;", "body writes enclosing state 'g'");
			expect_error("g[0]++;", "body writes enclosing state 'g'");
			expect_error("g.push(4);", "method 'push' may mutate captured state 'g'");
			expect_error("g.sort();", "method 'sort' may mutate captured state 'g'");
			expect_error("var& r = g;", "reference declaration would alias enclosing state 'g'");
			expect_error("helper_ref(g[0]);", "argument passes enclosing state 'g' to reference parameter 'a' of 'helper_ref' (captured reads are read-only; 'helper_ref' only reads it: declare it const int& a)");
			expect_error("for (auto& v : g) { }", "cannot iterate captured state 'g' by reference");
			// ::g is the program's g whatever a local of the name says
			expect_error("var g = 0; ::g = [9];", "body writes enclosing state 'g'");
			expect_error("var g = [0]; ::g[0] = 5;", "body writes enclosing state 'g'");
			expect_error("array<int> mine = [1]; parallel_for (auto& v : mine) { v = 2; }", "a nested parallel_for is not allowed in a parallel body");
		});

		test("captured_reads_deterministic_1_2_8", [this]() {
			auto e = make_engine();
			// Grid-consumption determinism: byte-identical output at every worker count
			const std::string src = R"(
				var grid = [];
				for (var i = 0; i < 2048; i++) { grid.push((i * 76241) % 65536); }
				int f(int row) {
					var acc = 0;
					for (var x = 0; x < 64; x++) { acc = (acc * 31 + grid[row * 64 + x]) % 1000003; }
					return acc;
				}
				var rows = [];
				for (var r = 0; r < 32; r++) { rows.push(r); }
				return parallel_transform(rows, f);
			)";
			e->parallel_thread_count(1);
			auto r1 = e->execute(src);
			e->parallel_thread_count(2);
			auto r2 = e->execute(src);
			e->parallel_thread_count(8);
			auto r8 = e->execute(src);
			check_true(arrays_equal(r1, r2));
			check_true(arrays_equal(r1, r8));
			// a ::name reads the worker's copy of the program's variable or function, a local of the name notwithstanding
			const std::string qualified = R"(
				array<int> grid = [3, 5, 7];
				int sq(int v) { return v * v; }
				int K = 100;
				class W { int v = 0; int K = 1; void m() { v = ::K + K; } }
				array<W> ws = [W(), W()];
				array<int> idx = [];
				for (int i = 0; i < 64; ++i) { idx.push(i); }
				array<int> out = idx;
				parallel_for (int i : idx) { int sq = 1; int grid = 2; out[i] = ::sq(i) + ::grid[i % 3] + sq + grid; }
				parallel_for (auto& w : ws) { w.m(); }
				int scoped() { int K = 2; array<int> local = [0, 0]; parallel_for (int i : [0, 1]) { local[i] = ::K + i; } return local[0] + local[1]; }
				return to_json(out[0]) + " " + to_json(out[63]) + " " + to_json(ws[1].v) + " " + to_json(scoped());
			)";
			auto q = make_engine();
			jai::stdlib::register_all(*q);
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				q->parallel_thread_count(workers);
				check_eq(std::string("6 3975 101 201"), q->execute(qualified).as<std::string>(), "::name reads, workers " + std::to_string(workers));
			}
			auto conflict = q->execute("int K = 5; array<int> out = [0, 0]; var f() { int K = 2; try { parallel_for (int i : [0, 1]) { out[i] = ::K + K; } } catch (e) { return e; } return \"no-error\"; } f();");
			check_true(conflict.as<std::string>().rfind("parallel_for: '::K' names the program's 'K' and the body also reads a nearer 'K'", 0) == 0, conflict.as<std::string>());
			// a const reference to captured state reads the worker's own copy: a declaration, a by-reference loop, a field
			const std::string const_refs = R"(
				array<array<int>> grid = [[1, 2], [3, 4], [5, 6]];
				array<int> table = [10, 20, 30];
				class Cfg { array<int> items = [7, 8, 9]; }
				Cfg cfg;
				array<int> idx = [0, 1, 2, 3, 4, 5];
				array<int> out = [0, 0, 0, 0, 0, 0];
				parallel_for (int i : idx) {
					const auto& row = grid[i % 3]; const int& t = table[i % 3]; const auto& items = cfg.items;
					int s = 0;
					for (const auto& v : table) { s += v; }
					for (const auto& r : grid) { s += r[1]; }
					out[i] = row[0] + row[1] + t + items[i % 3] + s;
				}
				return to_json(out);
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				q->parallel_thread_count(workers);
				check_eq(std::string("[92,107,122,92,107,122]"), q->execute(const_refs).as<std::string>(), "const references, workers " + std::to_string(workers));
			}
			// a writing method through a const loop variable raises as the serial loop does, on every worker
			const std::string const_call = "class V { int a = 7; void bump() { a += 1; } } array<V> ws = [V(), V()]; try { parallel_for (const auto& w : ws) { w.bump(); } } catch (e) { return e; } return \"no-error\";";
			check_true(q->execute(const_call).as<std::string>().rfind("Cannot call 'bump' on 'w': 'w' is const and 'bump' writes its receiver", 0) == 0, q->execute(const_call).as<std::string>());
		});

		test("captured_snapshot_equals_barrier_content", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			// The region sees exactly the barrier-time content, every call (pin: content
			// changes BETWEEN calls are visible, content is frozen DURING one)
			auto r = e->execute(R"(
				var cfg = [10];
				int f(int x) { return cfg[0] + x; }
				var a = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
				var first = parallel_transform(a, f);
				cfg[0] = 20;
				var second = parallel_transform(a, f);
				return [first[0], second[0]];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)11, vals[0].as_int());
			check_eq((int64_t)21, vals[1].as_int());
		});

		// Elements must be value-semantic: a class with an open (var) field is not a flat
		// value class, and a shared_ptr element with a live alias would diverge from the
		// serial loop (the barrier may not clone it apart) - both name the offending leaf
		// parallel_reduce: chunks sized by the array's size alone fold in element order and combine in chunk order, so a float sum is
		// bit-identical at every worker count; an object or container accumulator starts from init's copy in every chunk; step is
		// admitted as a parallel_for body and its throws propagate; empty input yields init
		test("parallel_reduce_is_the_same_at_every_worker_count", [this]() {
			const std::string prelude = R"(
				array<float> xs = [];
				for (int i = 0; i < 10000; i++) { xs.push(1.0 / (i + 1) - 0.0001 * (i % 7)); }
				float add(float a, float b) { return a + b; }
				class Stats { int count = 0; float sum = 0.0; float hi = -1000.0; }
				Stats fold(Stats s, float x) { s.count += 1; s.sum += x; if (x > s.hi) { s.hi = x; } return s; }
				Stats merge(Stats a, Stats b) { a.count += b.count; a.sum += b.sum; if (b.hi > a.hi) { a.hi = b.hi; } return a; }
				array<int> tally(array<int> acc, float x) { acc[x > 0.01 ? 1 : 0] += 1; return acc; }
				array<int> both(array<int> a, array<int> b) { a[0] += b[0]; a[1] += b[1]; return a; }
				void fold_in(Stats& s, float x) { s.count += 1; s.sum += x; if (x > s.hi) { s.hi = x; } }
				Stats& grow(Stats& s, float x) { s.count += 1; s.sum += x; return s; }
				float scaled() { float k = 2.0; return parallel_reduce(xs, 0.0, [k](float a, float x) { return a + x * k; }, add); }
				int combines = 0;
				float counting_add(float a, float b) { combines++; return a + b; }
				int combine_calls() { array<float> few = []; for (int i = 0; i < 200; i++) { few.push(1.0); } parallel_reduce(few, 0.0, add, counting_add); return combines; }
			)";
			const std::string body = R"(
				Stats s = parallel_reduce(xs, Stats(), fold, merge);
				Stats t = parallel_reduce(xs, Stats(), fold_in, merge);
				Stats u = parallel_reduce(xs, Stats(), grow, merge);
				float lam = parallel_reduce(xs, 0.0, [](float a, float x) { return a + x; }, [](float a, float b) { return a + b; });
				return `${format("{:.17f}", parallel_reduce(xs, 0.0, add, add))} ${s.count} ${format("{:.17f}", s.sum)} ${to_json(parallel_reduce(xs, [0, 0], tally, both))} ${parallel_reduce([], 7, add, add)} ${format("{:.17f}", t.sum)} ${format("{:.17f}", u.sum)} ${format("{:.17f}", lam)} ${format("{:.17f}", scaled())} combines ${combine_calls()}`;
			)";
			std::string first;
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(2), size_t(3), size_t(8)}) {
					auto e = make_engine();
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					jai::stdlib::register_all(e);
					e->parallel_thread_count(workers);
					const std::string got = e->execute(prelude + body).to_string();
					if (first.empty()) { first = got; }
					check_eq(first, got, std::string(vm ? "vm " : "interp ") + std::to_string(workers) + " workers");
				}
			}
			check_true(first.find(" 10000 ") != std::string::npos && first.find("[9903,97] 7") != std::string::npos, first);
			check_true(first.find(" combines 12") != std::string::npos, first);   // combine is serial code after the join: it counts its calls

			const std::vector<std::pair<std::string, std::string>> errors {
				{"float total = 0.0; float bad(float a, float x) { total += x; return a; } try { parallel_reduce(xs, 0.0, bad, add); } catch (err) { return err; } return \"ran\";",
				 "parallel_reduce: body writes enclosing state 'total'"},
				{"float boom(float a, float x) { if (x < 0.001) { throw \"small\"; } return a + x; } try { parallel_reduce(xs, 0.0, boom, add); } catch (err) { return err; } return \"ran\";",
				 "small"},
				{"float one(float a) { return a; } try { parallel_reduce(xs, 0.0, one, add); } catch (err) { return err; } return \"ran\";",
				 "parallel_reduce: step must take two parameters (acc, x)"},
				{"float total2 = 0.0; try { parallel_reduce(xs, 0.0, [](float a, float x) { total2 += x; return a; }, add); } catch (err) { return err; } return \"ran\";",
				 "parallel_reduce: body writes enclosing state 'total2'"},
				{"try { return parallel_reduce(xs, 0.0, [](float a, float& x) { return a; }, add); } catch (err) { return err; } return \"ran\";",
				 "parallel_reduce: step takes its element by value"},
			};
			for (const auto& [src, expected] : errors) {
				for (bool vm : {false, true}) {
					auto e = make_engine();
					jai::stdlib::register_all(e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(4);
					const std::string got = e->execute("[[warn_mode]]; " + prelude + src).to_string();
					check_true(got.rfind(expected, 0) == 0, std::string(vm ? "vm: " : "interp: ") + src + " -> " + got);
				}
			}
			auto checked = make_engine();
			jai::stdlib::register_all(checked);
			auto has_error = [](const check_report& report, std::string_view text) {
				for (const auto& d : report.diagnostics) { if (d.severity == check_diagnostic::level::error && d.message.find(text) != std::string::npos) { return true; } }
				return false;
			};
			auto r = checked->check(prelude + "float one(float a) { return a; }\nvar v = parallel_reduce(xs, 0.0, one, add);\nvar w = parallel_reduce(xs, 0.0, add);");
			check_true(has_error(r, "argument 3 of 'parallel_reduce': step 'one' must take two parameters (acc, x)"), r.format());
			check_true(has_error(r, "'parallel_reduce' expects 4 argument(s), got 3"), r.format());
		});

		test("rejects_non_value_semantic_elements", [this]() {
			auto e = make_engine();
			auto r = e->execute(R"(
				class P { var x = 1; }
				int f(var v) { return 1; }
				var a = [];
				a.push(P());
				try { parallel_transform(a, f); } catch (e) { return e; }
				return "no-error";
			)");
			auto msg = r.as<std::string>();
			check_true(msg.find("parallel_transform: element 0: value is not value-semantic (object)") != std::string::npos, msg);

			auto r2 = e->execute(R"(
				class Q { int x = 1; }
				int g(var v) { return 1; }
				var q = new Q();
				var b = [1];
				b.push(q);
				b.push(q);
				try { parallel_transform(b, g); } catch (e) { return e; }
				return "no-error";
			)");
			auto msg2 = r2.as<std::string>();
			check_true(msg2.find("parallel_transform: elements 1 and 2 hold the same object") != std::string::npos, msg2);

			auto r3 = e->execute(R"(
				class R { var x = 1; }
				int h(var v) { return 1; }
				array<R> c = [];
				c.push(R());
				c.push(R());
				try { parallel_transform(c, h); } catch (e) { return e; }
				return "no-error";
			)");
			auto msg3 = r3.as<std::string>();
			check_true(msg3.find("parallel_transform: element 0: value is not value-semantic (object)") != std::string::npos, msg3);
		});

		// Member chains root at the element (the worker's private by-value copy), a local or a captured object (read only);
		// a store through a captured name, and a member of a captured value that is no object, are refused
		test("rejects_member_access_on_captured_name", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			auto r = e->execute(R"(
				class P { int a = 1; }
				var g = P();
				int f(int x) { return g.a + x; }
				return to_json(parallel_transform([1, 2, 3], f));
			)");
			check_eq(std::string("[2,3,4]"), r.as<std::string>());

			auto r2 = e->execute(R"(
				class P2 { int a = 1; }
				var g2 = P2();
				int f2(int x) { g2.a = x; return x; }
				try { parallel_transform([1, 2, 3], f2); } catch (e) { return e; }
				return "no-error";
			)");
			check_true(r2.as<std::string>().find("member store reaches captured state 'g2'") != std::string::npos, r2.as<std::string>());

			auto r3 = e->execute(R"(
				var m = {"k": 1};
				int f3(int x) { return m.k + x; }
				try { parallel_transform([1, 2, 3], f3); } catch (e) { return e; }
				return "no-error";
			)");
			check_true(r3.as<std::string>().find("parallel_transform: member access reaches captured state 'm' (captured reads are read-only, and only a captured object has members) at 3:") != std::string::npos, r3.as<std::string>());

			// a chain on a computed value: a call's result and a conditional read as any expression, and a store or a reference
			// through a conditional names the arm it picks; a call that may return a reference stays refused as a store root
			const std::string computed = R"(
				class V { int a = 1; }
				V g1; V g2; g2.a = 5;
				V& pick() { return g1; }
				V mk(int k) { V v; v.a = k; return v; }
				array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
				array<int> out = [0, 0, 0, 0, 0, 0, 0, 0];
				parallel_for (int i : idx) {
					V p; V q; int a = 0; int b = 0; array<int> s = [0]; array<int> t = [0];
					(i > 3 ? p : q).a = 4; (i > 3 ? a : b) = 5; (i > 3 ? s : t)[0] = 6; ++a = a + 1;
					auto& r = i > 5 ? a : b; r = r + 1;
					out[i] = mk(i).a + (i > 3 ? g1 : g2).a + pick().a + p.a * 10 + q.a * 100 + a * 1000 + b * 10000 + s[0] * 100000 + t[0] * 1000000;
				}
				to_json(out);
			)";
			for (size_t workers : {size_t(1), size_t(8)}) {
				e->parallel_thread_count(workers);
				check_eq(std::string("[6061416,6061417,6061418,6061419,616146,616147,607148,607149]"), e->execute(computed).as<std::string>(), "computed roots, workers " + std::to_string(workers));
			}
			const auto refused = [&](const char* body) {
				auto got = e->execute(std::string("class V { int a = 1; } V g1; V& pick() { return g1; } int ga = 0; array<int> idx = [0, 1]; try { parallel_for (int i : idx) { ") + body + " } } catch (e) { return e; } return \"no-error\";");
				return got.as<std::string>();
			};
			check_true(refused("pick().a = 9;").rfind("parallel_for: body writes enclosing state 'g1'", 0) == 0, refused("pick().a = 9;"));
			check_true(refused("int b = 0; (i > 0 ? ga : b) = 5;").rfind("parallel_for: body writes enclosing state 'ga'", 0) == 0, refused("int b = 0; (i > 0 ? ga : b) = 5;"));
			check_true(refused("int b = 0; auto& r = i > 0 ? ga : b; r = 7;").rfind("parallel_for: reference declaration would alias enclosing state 'ga'", 0) == 0,
			           refused("int b = 0; auto& r = i > 0 ? ga : b; r = 7;"));
			check_true(refused("++ga = 7;").rfind("parallel_for: body writes enclosing state 'ga'", 0) == 0, refused("++ga = 7;"));
		});

		// === Element members (transformmembers): a body reads members of its own element ===

		test("element_member_reads_field_nested_array_and_map", [this]() {
			auto e = make_engine();
			const std::string src = R"(
				class Leaf { int v = 0; string tag = "leaf"; Leaf() {} Leaf(int n) { v = n; } }
				class Node {
					int id = 0; Leaf leaf = Leaf(0); array<int> xs = []; map<string, int> counts = {};
					Node() {}
					Node(int n) { id = n; leaf = Leaf(n * 2); xs = [n, n + 1, n + 2]; counts["a"] = n * 3; }
				}
				array<Node> nodes = [];
				for (int i = 0; i < 48; i++) { nodes.push(Node(i)); }
				int side(Node n) { return n.xs[0]; }
				int f(Node n) { return n.id + n.leaf.v + n.xs[1] + n.counts["a"] + n.leaf.tag.size() + side(n); }
				var pout = parallel_transform(nodes, f);
				var sout = [];
				for (auto x : nodes) { sout.push(f(x)); }
				return [pout, sout];
			)";
			check_matches_serial_at(e, src, {1, 2, 8});
			check_eq((int64_t)(5 + 10 + 6 + 15 + 4 + 5), e->execute(src).as_array()[0].as_array()[5].as_int());

			// The same shape through an untyped array (per-element walk instead of the declared proof)
			const std::string hetero = R"(
				class Leaf2 { int v = 0; string tag = "leaf"; Leaf2() {} Leaf2(int n) { v = n; } }
				class Node2 { int id = 0; Leaf2 leaf = Leaf2(0); array<int> xs = []; Node2() {} Node2(int n) { id = n; leaf = Leaf2(n * 2); xs = [n, n + 1]; } }
				var nodes = [];
				for (int i = 0; i < 40; i++) { nodes.push(Node2(i)); }
				int g(var n) { return n.id + n.leaf.v + n.xs[1] + n.leaf.tag.size(); }
				var pout = parallel_transform(nodes, g);
				var sout = [];
				for (auto x : nodes) { sout.push(g(x)); }
				return [pout, sout];
			)";
			check_matches_serial_at(e, hetero, {1, 2, 8});
		});

		test("prewarm_classes_reached_through_typed_containers", [this]() {
			// A worker's first member touch on a class it only reaches through a typed container
			// (array<Leaf> field, array<Mid> -> array<Leaf>, map<string, array<Leaf>>) must find every
			// shape interned at the barrier; a fresh engine per run keeps the first region cold
			const std::string src = R"(
				class Leaf { int v = 3; }
				class Mid { array<Leaf> leaves = [Leaf(), Leaf()]; }
				class Node {
					Leaf leaf = Leaf(); array<int> xs = [1, 2]; array<Leaf> extras = [Leaf()];
					array<Mid> mids = [Mid()]; map<string, array<Leaf>> groups = {"a": [Leaf()]};
				}
				array<Node> nodes = [];
				for (int i = 0; i < 40; i++) { nodes.push(Node()); }
				int f(Node n) { return n.leaf.v + n.xs[0] + n.extras[0].v * 10 + n.mids[0].leaves[1].v * 100 + n.groups["a"][0].v * 1000; }
				var pout = parallel_transform(nodes, f);
				var sout = [];
				for (auto x : nodes) { sout.push(f(x)); }
				return [pout, sout];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				auto r = e->execute(src);
				const auto& pair = r.as_array();
				check_true(arrays_equal(pair[0], pair[1]));
				check_eq((int64_t)(3 + 1 + 30 + 300 + 3000), pair[0].as_array()[7].as_int());
			}
		});

		test("vec3_transform_returns_x_times_y_and_keeps_node_typed", [this]() {
			auto e = make_engine();
			const std::string src = R"(
				class Vec3 { float x = 0.0; float y = 0.0; float z = 0.0; Vec3() {} Vec3(float a) { x = a; y = a * 2.0; z = a * 3.0; } }
				array<Vec3> vecs = [];
				for (int i = 0; i < 64; i++) { vecs.push(Vec3(i)); }
				float f(Vec3 v) { return v.x * v.y; }
				var pout = parallel_transform(vecs, f);
				var sout = [];
				for (auto v : vecs) { sout.push(f(v)); }
				return [pout, sout, vecs];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				e->parallel_thread_count(workers);
				auto r = e->execute(src);
				const auto& triple = r.as_array();
				check_eq((size_t)3, triple.size());
				check_true(arrays_equal(triple[0], triple[1]));
				check_near(7.0 * 14.0, triple[0].as_array()[7].as<double>(), 1e-9);
				check_true(triple[2].unchecked_array_node()->is_typed(), "the copy carries the source's object kind");
			}
			auto vecs = e->execute("vecs");
			check_true(vecs.unchecked_array_node()->is_typed(), "source keeps its object kind");
			check_true(vecs.unchecked_array_node()->kind() == script_array::kind_t::obj, "kind obj");
			check_eq((uint32_t)0, vecs.unchecked_array_node()->live_elem_refs);
		});

		test("read_only_fn_binds_in_place_mutating_shapes_still_copy", [this]() {
			// A by-value fn parameter the body only reads binds the element in place on the worker
			// (unobservable, no copy); any write through it, a by-ref hand-off, a mutating field
			// method or a whole use keeps the private copy - the source never changes either way.
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class P { int a = 1; string s = "x"; array<int> xs = [1]; P() {} P(int v) { a = v; xs = [v]; } }
				array<P> ps = [];
				for (int i = 0; i < 200; i++) { ps.push(P(i)); }
				int reads(P p) { return p.a + p.xs[0] + p.s.size(); }
				int writes(P p) { p.a = p.a + 1000; p.s = "w"; return p.a; }
				void bump(P& q) { q.a = q.a + 5000; }
				int by_ref_helper(P p) { bump(p); return p.a; }
				int field_mutator(P p) { p.xs.push(9); return p.xs.size(); }
				int whole(P p) { var q = p; q.a = q.a + 1; return q.a; }   // a whole use keeps the copy
				var r1 = parallel_transform(ps, reads);
				var r2 = parallel_transform(ps, writes);
				var r3 = parallel_transform(ps, by_ref_helper);
				var r4 = parallel_transform(ps, field_mutator);
				var r5 = parallel_transform(ps, whole);
				int sum_a = 0; int sum_xs = 0;
				for (auto& p : ps) { sum_a = sum_a + p.a; sum_xs = sum_xs + p.xs.size(); }
				return [r1[7], r2[7], r3[7], r4[7], r5[7], sum_a, sum_xs, ps[3].a, ps[3].xs.size(), ps[7].s];
			)");
			const auto& v = r.as_array();
			check_eq((int64_t)(7 + 7 + 1), v[0].as_int());
			check_eq((int64_t)1007, v[1].as_int());
			check_eq((int64_t)5007, v[2].as_int());
			check_eq((int64_t)2, v[3].as_int());
			check_eq((int64_t)8, v[4].as_int());
			check_eq((int64_t)(199 * 200 / 2), v[5].as_int());
			check_eq((int64_t)200, v[6].as_int());
			check_eq((int64_t)3, v[7].as_int());
			check_eq((int64_t)1, v[8].as_int());
			check_eq(std::string("x"), v[9].as<std::string>());
		});

		test("worker_copied_instances_register_at_the_join", [this]() {
			// An instance a worker copies (a by-value store into a fresh array: a field holding an instance copy-assigns) stands in the
			// worker's list and joins the class registry after the region: a later hot reload must
			// still migrate it (the registry is how migration finds live instances)
			auto e = make_engine();
			e->parallel_thread_count(4);
			e->execute(R"(
				class Leaf { int v = 0; Leaf() {} Leaf(int n) { v = n; } }
				class Node { Leaf a = Leaf(0); array<Leaf> b = [Leaf(0)]; Node() {} Node(int n) { a = Leaf(n); b = [Leaf(-1)]; } }
				array<Node> nodes = [];
				for (int i = 0; i < 100; i++) { nodes.push(Node(i)); }
				parallel_for (auto& n : nodes) { n.b = [n.a]; }
			)");
			e->execute(R"(
				class Leaf { int v = 0; int extra = 7; Leaf() {} Leaf(int n) { v = n; } }
			)");
			auto r = e->execute("return [nodes[5].b[0].v, nodes[5].b[0].extra, nodes[99].b[0].extra, nodes[5].a.extra];");
			const auto& v = r.as_array();
			check_eq((int64_t)5, v[0].as_int());
			check_eq((int64_t)7, v[1].as_int());
			check_eq((int64_t)7, v[2].as_int());
			check_eq((int64_t)7, v[3].as_int());
		});

		test("what_a_body_makes_and_leaves_is_the_programs", [this]() {
			for (size_t workers : { size_t(1), size_t(4), size_t(8) }) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				const std::string at = std::to_string(workers) + " workers: ";
				// a field, a handle, a var's object, an array's element, a transform's result, and two objects that hold each other
				const std::string sum = R"(
					int sum = 0;
					for (Node& n : nodes) { sum += n.whole.id + n.spare.id + n.row[0].id; }
					for (var h : handles) { sum += h.id; }
					for (Leaf& p : made) { sum += p.id; }
					sum;
				)";
				const script_value first = e->execute(R"(
					class Leaf { public: int id = 0; Leaf(int i) : id(i) {} ~Leaf() { id = -1; } }
					class Ring { public: int id = 0; shared_ptr<Ring> other; }
					class Node { public: int id = 0; Leaf whole = Leaf(0); Leaf spare = Leaf(0); array<Leaf> row = []; Node(int i) : id(i) {} }
					array<Node> nodes = [];
					array<shared_ptr<Leaf>> handles = [];
					for (int i = 0; i < 24; ++i) { nodes.push(Node(i)); handles.push(make_shared<Leaf>(0)); }
					parallel_for (Node& n, shared_ptr<Leaf>& h : nodes, handles) {
						for (int i = 0; i < 20; ++i) { Leaf gone = Leaf(i); shared_ptr<Leaf> also = make_shared<Leaf>(i); also.id = gone.id; }
						shared_ptr<Ring> a = make_shared<Ring>();
						shared_ptr<Ring> b = make_shared<Ring>();
						a.other = b;
						b.other = a;
						n.whole = Leaf(n.id + 1000);
						h = make_shared<Leaf>(n.id + 2000);
						var any = Leaf(n.id + 3000);
						n.spare = any;
						n.row.push(Leaf(n.id + 4000));
					}
					array<int> ids = [];
					for (int i = 0; i < 24; ++i) { ids.push(i); }
					function make(int i) -> Leaf { Leaf gone = Leaf(1); return Leaf(i + 5000); }
					var made = parallel_transform(ids, make);
				)" + sum);
				check_eq(script_int(361380), first.as_int(), at + "every object that outlives the region is whole");
				auto leaf = detail::engine_access::get_class_registry(*e).find_script_class("Leaf");
				auto ring = detail::engine_access::get_class_registry(*e).find_script_class("Ring");
				check_eq(size_t(48), ring->live_instances().size(), at + "two objects that hold each other stay registered");
				// a reload finds each survivor, wherever the element that made it ran
				const script_value extra = e->execute(R"(
					class Leaf { public: int id = 0; int extra = 7; Leaf(int i) : id(i) {} ~Leaf() { id = -1; } }
					int more = 0;
					for (Node& n : nodes) { more += n.whole.extra + n.spare.extra + n.row[0].extra; }
					for (var h : handles) { more += h.extra; }
					for (Leaf& p : made) { more += p.extra; }
					more;
				)");
				check_eq(script_int(24 * 5 * 7), extra.as_int(), at + "a reload migrates each of them");
				check_eq(script_int(361380), e->execute(sum).as_int(), at + "and keeps what they hold");
				e->execute("nodes.clear(); handles.clear(); made.clear(); 0;");
				check_eq(size_t(0), leaf->live_instances().size(), at + "none is left once the program lets go");
			}
		});

		test("a_reload_between_regions_carries_every_object_a_body_left", [this]() {
			const std::string held = R"(
				function held() -> int {
					int ids = 0;
					for (Node& n : nodes) { ids += n.whole.id; for (Leaf& l : n.row) { ids += l.id; } }
					for (var h : handles) { ids += h.id; }
					for (var h : sometimes) { ids += h.id; }
					return ids;
				}
			)";
			// the sum of an int each object holds, read by `what`
			const auto each = [](const std::string& what) {
				return "int sum = 0; for (Node& n : nodes) { { Leaf& l = n.whole; sum += " + what + "; } for (Leaf& l : n.row) { sum += " + what + "; } } for (var l : handles) { sum += " + what +
				       "; } for (var l : sometimes) { sum += " + what + "; } sum;";
			};
			for (const std::string destructor : { "", "~Leaf() { id = -1; }" }) {
				for (size_t workers : { size_t(1), size_t(8) }) {
					auto e = make_engine();
					e->parallel_thread_count(workers);
					const std::string at = std::to_string(workers) + " workers" + (destructor.empty() ? ": " : ", a destructor: ");
					// the standalone objects and those an array keeps inline, which are on its class's list of arrays and counted where they lie
					const auto live = [&]() {
						const auto& leaf = detail::engine_access::get_class_registry(*e).find_script_class("Leaf");
						size_t result = leaf->live_instances().size();
						for (const script_array::class_record* r = leaf->element_arrays().head; r; r = script_array::next_record(r)) {
							if (script_array::record_node(r).is_inline()) { result += script_array::record_node(r).size(); }
						}
						return result;
					};
					e->execute("class Leaf { public: int id = 0; int gone = 9; int kept = 1; Leaf(int i) : id(i) {} " + destructor + " }" + R"(
						class Node { public: int id = 0; Leaf whole = Leaf(0); array<Leaf> row = []; Node(int i) : id(i) {} }
						array<Node> nodes = [];
						array<shared_ptr<Leaf>> handles = [];
						array<shared_ptr<Leaf>> sometimes = [];   // every other element makes its object anew: the rest are of earlier rounds
						for (int i = 0; i < 24; ++i) { nodes.push(Node(i)); handles.push(make_shared<Leaf>(0)); sometimes.push(make_shared<Leaf>(0)); }
						function round(int base) -> void {
							parallel_for (Node& n, shared_ptr<Leaf>& h, shared_ptr<Leaf>& s : nodes, handles, sometimes) {
								for (int i = 0; i < 20; ++i) { Leaf dead = Leaf(i); shared_ptr<Leaf> also = make_shared<Leaf>(dead.id); }
								n.whole = Leaf(n.id + base);
								h = make_shared<Leaf>(n.id + base * 2);
								n.row.push(Leaf(n.id + base * 3));
								if (n.id % 2 == 0) { s = make_shared<Leaf>(n.id + base * 4); }
							}
						}
					)" + held + "round(1000); handles[0].kept = 77; 0;");
					check_eq(size_t(96), live(), at + "the first region's, and none that died in a body");

					// a field gained, one lost and one with another default, right after the region
					e->execute("class Leaf { public: int id = 0; int kept = 5; int extra = 7; Leaf(int i) : id(i) {} " + destructor + " } 0;");
					check_eq(std::string("192960"), e->execute("held();").to_string(), at + "each keeps its id");
					check_eq(std::to_string(96 * 7), e->execute(each("l.extra")).to_string(), at + "each has the new field");
					check_eq(std::to_string(95 + 77), e->execute(each("l.kept")).to_string(), at + "none takes the changed default");
					check_throws([&]() { e->execute("handles[0].gone;"); }, at + "the field is lost");
					check_eq(size_t(96), live(), at + "as many after the reload");

					// a region lets objects go that an earlier one made
					e->execute("round(5000);");
					check_eq(size_t(120), live(), at + "the second region's");
					e->execute("class Leaf { public: int id = 0; int extra = 8; string name = \"leaf\"; Leaf(int i) : id(i) {} " + destructor + " } 0;");
					check_eq(std::string("1033236"), e->execute("held();").to_string(), at + "each keeps its id through both");
					check_eq(std::to_string(120 * 4), e->execute(each("l.name.size()")).to_string(), at + "each has the newest field");
					check_eq(std::to_string(120 * 7), e->execute(each("l.extra")).to_string(), at + "and the one before, as it was");
					e->execute("round(7000); nodes.clear(); handles.clear(); sometimes.clear(); 0;");
					check_eq(size_t(0), live(), at + "none is left once the program lets go");
				}
			}
		});

		// The class's list of arrays, which reflect::instances and a reload walk: a region's arrays stand in it as the loop's do
		static const std::string region_list_program = R"(
			class Box { array<Hit> hits; int id = 0; }
			array<array<Hit>> rows; rows.resize(256); array<array<Hit>> more; more.resize(256); array<Box> boxes; boxes.resize(256); array<array<Box>> trees; trees.resize(256);
			for (int i = 0; i < 256; ++i) { boxes[i].id = i; }
			int spin(int n) { int x = n; for (int k = 0; k < 200; ++k) { x = (x * 31 + k) % 1000003; } return x; }
			array<Hit> made(int i) { array<Hit> r; r.push(Hit(i)); return r; }
			string listed() {
				string seen = "";
				for (auto h : reflect::instances("Hit")) { seen += `${h.score} `; }
				seen += "| ";
				for (auto b : reflect::instances("Box")) { seen += `${b.id}:${b.hits.size()} `; }
				return seen;
			}
		)";
		static const std::string plain_hit = "class Hit { int score = 0; Hit(int s) { score = s; } }";
		static const std::string destructor_hit = "class Hit { int score = 0; Hit(int s) { score = s; } ~Hit() { score = -1; } }";
		const auto reflecting = [](size_t workers) {
			auto result = make_engine();
			stdlib::register_reflection_functions(*result);
			result->parallel_thread_count(workers);
			return result;
		};
		const auto lists_of = [](engine& e, const std::string& cls) {
			size_t result = 0;
			const auto& def = detail::engine_access::get_class_registry(e).find_script_class(cls);
			for (const script_array::class_record* r = def->element_arrays().head; r; r = script_array::next_record(r)) { ++result; }
			return result;
		};

		test("the_lists_a_region_leaves_stand_in_the_loops_order_at_every_worker_count", [this, reflecting, lists_of]() {
			struct shape { const char* name; const char* head; const char* body; };
			static const char* const counted = "(int i = 0; i < 256; ++i)";
			static const char* const walked = "(Box& box : boxes)";
			static const shape shapes[] = {
				{ "stored by index", counted, "array<Hit> r; r.push(Hit(i)); if (spin(i) >= 0) { rows[i] = r; }" },
				{ "returned", counted, "spin(i); rows[i] = made(i);" },
				{ "two, the second kept first", counted, "array<Hit> a; a.push(Hit(i)); array<Hit> b; b.push(Hit(i + 1000)); spin(i); more[i] = b; rows[i] = a;" },
				{ "all dead in their turn", counted, "array<Hit> r; r.push(Hit(i)); int n = spin(i) + r[0].score;" },
				{ "some dead in their turn", counted, "array<Hit> r; r.push(Hit(i)); if (spin(i) >= 0 && i % 3 == 0) { rows[i] = r; }" },
				{ "overwritten in their turn", counted, "rows[i] = made(i); spin(i); rows[i] = made(i + 1000);" },
				{ "a list in an object in a list", counted, "array<Box> t; Box b; b.id = i; b.hits.push(Hit(i)); b.hits.push(Hit(i + 1000)); t.push(b); spin(i); t.push(b); trees[i] = t;" },
				{ "stored into the element", walked, "array<Hit> r; r.push(Hit(box.id)); spin(box.id); box.hits = r;" },
				{ "the element's own, emptied and filled", walked, "box.hits = []; spin(box.id); box.hits.push(Hit(box.id));" },
			};
			// a worker's own copies of what the body reads: none of them stands in the list
			static const shape reading[] = {
				{ "a captured list copied", counted, "array<Hit> r = base; r.push(Hit(i)); spin(i); rows[i] = r;" },
				{ "a captured object copied", counted, "Box b = one; b.id = i; spin(i); array<Box> t; t.push(b); trees[i] = t;" },
				{ "a captured list read", walked, "box.id = base[box.id % 2].score + 0 * spin(box.id);" },
			};
			const auto left_by = [&](const std::string& statement, const std::string& before, size_t workers) {
				auto e = reflecting(workers);
				e->execute(before);
				e->execute(statement);
				return e->execute("listed();").to_string() + "| " + std::to_string(lists_of(*e, "Hit")) + " and " + std::to_string(lists_of(*e, "Box")) + " lists";
			};
			const auto as_the_loop = [&](const std::string& name, const std::string& loop, const std::string& region, const std::string& before) {
				const std::string wanted = left_by(loop, before, 1);
				for (size_t workers : { size_t(1), size_t(2), size_t(8) }) { check_eq(wanted, left_by(region, before, workers), name + ", " + std::to_string(workers) + " workers"); }
			};
			const auto same = [&](const shape& s, const std::string& hit, const std::string& before) {
				const std::string rest = std::string(s.head) + " { " + s.body + " }";
				as_the_loop(s.name, "for " + rest, "parallel_for " + rest, hit + region_list_program + before);
			};
			for (const shape& s : shapes) {
				for (const std::string& hit : { plain_hit, destructor_hit }) { same(s, hit, ""); }
			}
			for (const shape& s : reading) { same(s, plain_hit, "array<Hit> base; base.push(Hit(9001)); base.push(Hit(9002)); Box one; one.hits.push(Hit(7001));"); }
			as_the_loop("transformed", "array<array<Hit>> out; for (int i = 0; i < 256; ++i) { out.push(slowly(i)); }", "array<array<Hit>> out = parallel_transform(ids, slowly);",
			            plain_hit + region_list_program + "array<Hit> slowly(int i) { array<Hit> r; r.push(Hit(i)); if (spin(i) < 0) { r.push(Hit(0)); } return r; } array<int> ids; for (int i = 0; i < 256; ++i) { ids.push(i); }");
		});

		test("a_reload_after_a_region_takes_its_lists_in_the_loops_order", [this, reflecting]() {
			for (const char* statement : { "for ", "parallel_for " }) {
				for (size_t workers : { size_t(1), size_t(8) }) {
					auto e = reflecting(workers);
					e->execute("int stamps = 0; int stamp() { stamps += 1; return stamps; }" + destructor_hit + region_list_program);
					e->execute(std::string(statement) + "(int i = 0; i < 256; ++i) { array<Hit> r; r.push(Hit(i)); r.push(Hit(i + 1000)); spin(i); rows[i] = r; }");
					e->execute("class Hit { int score = 0; int seen = stamp(); Hit(int s) { score = s; } ~Hit() { score = -1; } }");
					check_eq(int64_t(0), e->execute("int late = 0; for (int i = 0; i < 256; ++i) { if (rows[i][0].seen != 2 * i + 1 || rows[i][1].seen != 2 * i + 2) { ++late; } } late;").as_int(),
					         statement + std::to_string(workers) + " workers");
				}
			}
		});

		test("a_region_that_ends_early_leaves_its_lists_in_element_order", [this, reflecting, lists_of]() {
			const std::string in_order = R"(
				string ragged() {
					int last = -1; int lists = 0;
					for (auto h : reflect::instances("Hit")) { if (h.score <= last) { return `${h.score} after ${last}`; } last = h.score; ++lists; }
					int kept = 0;
					for (int i = 0; i < 256; ++i) { kept += rows[i].size(); }
					return lists == kept ? "in order" : `${lists} listed, ${kept} kept`;
				}
			)";
			struct ending { const char* name; const char* at_100; double budget; const char* text; };
			for (const ending& end : { ending{ "raised", "throw \"stop\";", 0.0, "stop" }, ending{ "out of budget", "while (true) { }", 0.05, "budget" } }) {
				for (const std::string& hit : { plain_hit, destructor_hit }) {
					for (size_t workers : { size_t(1), size_t(8) }) {
						const std::string at = std::string(end.name) + ", " + std::to_string(workers) + " workers";
						auto e = reflecting(workers);
						e->execute(hit + region_list_program + in_order);
						const size_t standing = lists_of(*e, "Hit");
						e->execution_budget(end.budget);
						std::string raised;
						try {
							e->execute(std::string("parallel_for (int i = 0; i < 256; ++i) { array<Hit> r; r.push(Hit(i)); spin(i); rows[i] = r; array<Hit> scratch; scratch.push(Hit(i)); if (i == 100) { ") + end.at_100 + " } }");
						} catch (const std::exception& error) { raised = error.what(); }
						e->execution_budget(0.0);
						check_true(raised.find(end.text) != std::string::npos, at + " (" + raised + ")");
						check_eq(std::string("in order"), e->execute("ragged();").to_string(), at);
						check_true(e->execute("int first = 0; for (int i = 0; i <= 100; ++i) { first += rows[i].size(); } first;").as_int() == 101 || end.budget != 0.0, at + ": every element up to the failing one");
						// the next region takes the lists over
						e->execute("parallel_for (int i = 0; i < 256; ++i) { rows[i] = made(i); }");
						check_eq(std::string("in order"), e->execute("ragged();").to_string(), at + ", the next region");
						e->execute("rows.clear(); rows.resize(256);");
						check_eq(standing, lists_of(*e, "Hit"), at + ": none left over");
					}
				}
			}
		});

		test("an_object_that_dies_in_a_body_leaves_its_chunks_list", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				e->add_function("made_here", [host = e.get()](const script_value&) {
					const auto* chunk = detail::engine_access::parallel_state(*host).active_region->find_entry(std::this_thread::get_id());
					return static_cast<int64_t>(chunk->births->instances.size());
				});
				e->add_function("lists_here", [host = e.get()]() {
					return static_cast<int64_t>(detail::engine_access::parallel_state(*host).active_region->find_entry(std::this_thread::get_id())->births->arrays.size());
				});
				check_eq(std::string("[1, 1, 1, 1, 1, 1, 1, 1]"), e->execute(R"(
					class Leaf { public: int id = 0; Leaf(int i) : id(i) {} }
					array<int> xs = [0, 0, 0, 0, 0, 0, 0, 0];
					parallel_for (int& x : xs) {
						Leaf kept = Leaf(1);
						for (int i = 0; i < 100; ++i) { Leaf gone = Leaf(i); shared_ptr<Leaf> also = make_shared<Leaf>(gone.id); }
						x = made_here(kept);
					}
					`${xs}`;
				)").as<std::string>(), std::to_string(workers) + " workers: a hundred dead objects and the one still held");
				check_eq(std::string("[1, 1, 1, 1, 1, 1, 1, 1]"), e->execute(R"(
					parallel_for (int& x : xs) {
						array<Leaf> kept = []; kept.push(Leaf(1));
						for (int i = 0; i < 100; ++i) { array<Leaf> gone = []; gone.push(Leaf(i)); array<Leaf> also = gone; }
						x = lists_here();
					}
					`${xs}`;
				)").as<std::string>(), std::to_string(workers) + " workers: two hundred dead lists and the one still held");
			}
		});

		// No body a program may write makes a node keep the elements it borrows: a host function does it here
		test("a_node_that_keeps_what_it_borrowed_in_a_body_enters_its_chunks_list_once", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				e->execute("class Leaf { public: int id = 0; Leaf(int i) : id(i) {} } array<Leaf> base = [];");
				const script_value base = e->get_variable("base");
				e->add_function("lists_kept", [host = e.get(), source = base.deref().unchecked_array_node()]() {
					const auto& lists = detail::engine_access::parallel_state(*host).active_region->find_entry(std::this_thread::get_id())->births->arrays;
					const size_t before = lists.size();
					std::string result;
					{
						const script_value own = script_value::make_array(type_info_ptr(nullptr), host, 0);
						script_array& node = *own.unchecked_get_array_storage();
						node.borrow_elements(*source);
						result += std::to_string(lists.size() - before) + " borrowed, ";
						node.own_elements();
						node.own_elements();
						result += std::to_string(lists.size() - before) + " kept, ";
					}
					return result + std::to_string(lists.size() - before) + " gone";
				});
				check_eq(std::string("0 borrowed, 1 kept, 0 gone"), e->execute(R"(
					array<string> seen = ["", "", "", "", "", "", "", ""];
					parallel_for (string& s : seen) { s = lists_kept(); }
					string odd = seen[0];
					for (const string& s : seen) { if (s != seen[0]) { odd = s; } }
					odd;
				)").as_string(), std::to_string(workers) + " workers");
			}
		});

		test("transform_returns_struct_copies_and_typed_zip_out", [this]() {
			// parallel_transform IS the zip `o = fn(x)`: an object result is the ordinary store of a
			// call result (a temporary; the return-site rule copies anything fn could name), so
			// structs come out, independent of the source, on both backends
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class P { int a = 1; string s = "x"; array<int> xs = [1]; P() {} P(int v) { a = v; xs = [v, v]; } }
				array<P> ps = [];
				for (int i = 0; i < 200; i++) { ps.push(P(i)); }
				P identity(P p) { return p; }
				P doubled(P p) { p.a = p.a * 2; p.xs.push(9); return p; }
				var out1 = parallel_transform(ps, identity);
				var out2 = parallel_transform(ps, doubled);
				out1[3].a = -1; out1[3].xs.push(77); out1[3].s = "changed";
				int sum = 0; for (auto& p : ps) { sum = sum + p.a + p.xs.size(); }
				return [out1.size(), out1[7].a, out2[7].a, out2[7].xs.size(), ps[3].a, ps[3].xs.size(), ps[3].s, sum, out1[7].s];
			)");
			const auto& v = r.as_array();
			check_eq((int64_t)200, v[0].as_int());
			check_eq((int64_t)7, v[1].as_int());
			check_eq((int64_t)14, v[2].as_int());
			check_eq((int64_t)3, v[3].as_int());
			check_eq((int64_t)3, v[4].as_int());
			check_eq((int64_t)2, v[5].as_int());
			check_eq(std::string("x"), v[6].as<std::string>());
			check_eq((int64_t)(199 * 200 / 2 + 200 * 2), v[7].as_int());
			check_eq(std::string("x"), v[8].as<std::string>());
		});

		test("grafted_fn_body_keeps_return_conversion_and_early_returns", [this]() {
			// A read-only fn's body runs grafted into the chunk loop (no call per element): a
			// converting typed return still converts (float from an int expression widens, string
			// takes a utf8_string's bytes), a proven same-type return lands as is, `var` stays dynamic, an early
			// top-level return picks its value, a return inside a nested loop takes the call form
			auto e = make_engine();
			e->parallel_thread_count(3);
			auto r = e->execute(R"(
				class P { float a = 0.0; int n = 0; P() {} P(int v) { a = v * 0.5; n = v; } }
				array<P> ps = [];
				for (int i = 0; i < 90; i++) { ps.push(P(i)); }
				float widened(P p) { return p.n * 3; }
				float same(P p) { return p.a; }
				string text(P p) { utf8_string u = `${p.n}`; return u; }
				var dynamic(P p) { if (p.n % 2 == 0) { return p.n; } return p.a; }
				int early(P p) { if (p.n < 10) { return -1; } if (p.n < 20) { return -2; } return p.n; }
				int nested(P p) { for (int k = 0; k < 5; k++) { if (k == p.n % 5) { return k * 100 + p.n; } } return 0; }
				var t = parallel_transform(ps, widened);
				var s = parallel_transform(ps, same);
				var x = parallel_transform(ps, text);
				var d = parallel_transform(ps, dynamic);
				var y = parallel_transform(ps, early);
				var z = parallel_transform(ps, nested);
				return [t[7], s[7], x[7], d[6], d[7], y[5], y[15], y[25], z[13], z[89]];
			)");
			const auto& v = r.as_array();
			check_true(v[0].is_float()); check_near(21.0, v[0].as<double>(), 1e-12);
			check_true(v[1].is_float()); check_near(3.5, v[1].as<double>(), 1e-12);
			check_true(v[2].is_string()); check_eq(std::string("7"), v[2].as<std::string>());
			check_true(v[3].is_int()); check_eq((int64_t)6, v[3].as_int());
			check_true(v[4].is_float()); check_near(3.5, v[4].as<double>(), 1e-12);
			check_eq((int64_t)-1, v[5].as_int());
			check_eq((int64_t)-2, v[6].as_int());
			check_eq((int64_t)25, v[7].as_int());
			check_eq((int64_t)313, v[8].as_int());
			check_eq((int64_t)489, v[9].as_int());
			// a grafted return that cannot convert raises the function's return text, as the call form of the transform does, proofs on and
			// off (get of a missing key is null)
			for (const bool proofs : {true, false}) {
				auto m = make_engine();
				m->type_proofs(proofs);
				auto raised = [&](const char* fn) {
					std::string got = "no error";
					try { m->execute(std::string(R"(map<string, int> M = {"a": 1}; int pick(int x) { return M.get("k"); })"
					                             R"( int pick_call(int x) { for (int i = 0; i < 2; ++i) { if (i == 1) { return M.get("k"); } } return 0; })"
					                             " parallel_transform([0, 1, 2], ") + fn + ");"); }
					catch (const std::exception& ex) { got = ex.what(); }
					return got;
				};
				const std::string grafted = raised("pick");
				check_true(grafted.rfind("Cannot return null from ", 0) == 0, std::string(proofs ? "proofs on: " : "proofs off: ") + grafted);
				check_eq(raised("pick_call"), grafted, proofs ? "the graft raises the call form's text, proofs on" : "the graft raises the call form's text, proofs off");
			}
		});

		test("by_ref_loop_cursor_dies_with_its_loop", [this]() {
			// A slotted by-reference range-for used to leave its last element cursor in the loop
			// variable's slot until the frame returned; a parallel region over the same typed
			// object array then saw a live reference and refused the last element. The cursor
			// now dies with the loop on a normal exit, a break, and an unwind caught in the frame
			auto e = make_engine();
			e->parallel_thread_count(3);
			auto r = e->execute(R"(
				class C { int a = 0; array<int> xs = [1, 2]; C() {} }
				array<C> cs = [];
				for (int i = 0; i < 6; i++) { cs.push(new C()); }
				function step(var& t) -> void { t.a = t.a + 1; }
				function plain(int tick) -> int {
					for (auto& t : cs) { t.a = tick; }
					parallel_for (auto& t : cs) { step(t); }
					return cs[5].a;
				}
				function broken(int tick) -> int {
					for (auto& t : cs) { t.a = tick; if (t.a == tick) { break; } }
					parallel_for (auto& t : cs) { step(t); }
					return cs[0].a;
				}
				function thrown(int tick) -> int {
					try { for (auto& t : cs) { t.a = tick; throw "stop"; } } catch (err) { }
					parallel_for (auto& t : cs) { step(t); }
					return cs[0].a;
				}
				return [plain(1), plain(2), broken(10), thrown(20)];
			)");
			const auto& v = r.as_array();
			check_eq((int64_t)2, v[0].as_int());
			check_eq((int64_t)3, v[1].as_int());
			check_eq((int64_t)11, v[2].as_int());
			check_eq((int64_t)21, v[3].as_int());
		});

		test("typed_string_capture_detaches_every_string", [this]() {
			// A typed array<string> captured by a body is provisioned per worker through
			// parallel_detached_copy. The str buffer holds refcounted handles, so the copy must
			// own fresh strings (the buffer copy shared them across threads: GLOOM's palettes
			// rendered short rows under workers once they were declared array<string>)
			auto e = make_engine();
			e->execution_budget(0);
			e->parallel_thread_count(4);
			script_value table = e->execute(R"(
				array<string> PAL = [];
				PAL = [" "];
				for (int i = 1; i < 40; i++) { PAL.push(`[38;2;${i};${i * 2};${i * 3}m`); }
				return PAL;
			)");
			const script_array* src = table.deref().unchecked_array_node();
			check_true(src->is_typed());
			script_value copy = table.deref().parallel_detached_copy(e.get());
			const script_array* dst = copy.unchecked_array_node();
			check_true(dst->is_typed());
			check_eq(src->size(), dst->size());
			for (size_t i = 0; i < src->size(); ++i) {
				check_true(src->strs()[i].get() != dst->strs()[i].get());
				check_eq(*src->strs()[i], *dst->strs()[i]);
			}
			// and the GLOOM shape end to end: rows built from captured typed string tables
			// match the serial rows on every worker's chunk
			auto r = e->execute(R"(
				array<string> GLYPH = [" ", "â", "â", "â", "â"];
				array<int> PIXV = [];
				for (int i = 0; i < 32 * 40; i++) { PIXV.push((i * 7 + i / 32) % 40); }
				array<int> idx = [];
				for (int i = 0; i < 40; i++) { idx.push(i); }
				string row(int r) {
					var parts = [];
					int prev = -1;
					for (int cx = 0; cx < 32; ++cx) {
						int p = PIXV[r * 32 + cx];
						if (p != prev) { parts.push(PAL[p]); prev = p; }
						parts.push(GLYPH[(p + cx) % 5]);
					}
					parts.push("[0m");
					return parts.join("");
				}
				int bad = 0;
				for (int rep = 0; rep < 6; rep++) {
					var par = parallel_transform(idx, row);
					for (int i = 0; i < 40; i++) { if (par[i] != row(i)) { bad++; } }
				}
				return bad;
			)");
			check_eq((int64_t)0, r.as_int());
		});

		test("store_into_parameter_copy_leaves_source_unchanged", [this]() {
			auto e = make_engine();
			const std::string src = R"(
				class P { int a = 1; string s = "x"; P() {} P(int v) { a = v; } }
				array<P> ps = [];
				for (int i = 0; i < 40; i++) { ps.push(P(i)); }
				int f(P p) { p.a = p.a * 10; p.s = "changed"; p.a++; return p.a; }
				var pout = parallel_transform(ps, f);
				var total = 0;
				for (auto p : ps) { total += p.a; }
				return [pout[3], total, ps[3].s, pout.size()];
			)";
			for (size_t workers : {size_t(1), size_t(8)}) {
				e->parallel_thread_count(workers);
				auto r = e->execute(src);
				const auto& vals = r.as_array();
				check_eq((int64_t)31, vals[0].as_int());
				check_eq((int64_t)780, vals[1].as_int());
				check_eq(std::string("x"), vals[2].as<std::string>());
				check_eq((int64_t)40, vals[3].as_int());
			}
		});

		test("rejects_impure_weight_fn", [this]() {
			auto e = make_engine();
			auto r = e->execute(R"(
				var seen = 0;
				int f(int x) { return x; }
				float w(int x) { seen = seen + 1; return 1.0; }
				try { parallel_transform([1, 2, 3], f, w); } catch (e) { return e; }
				return "no-error";
			)");
			check_true(r.as<std::string>().find("body writes enclosing state 'seen'") != std::string::npos);
			// a weight runs at every worker count, so what it raises never depends on the count, and its own throw arrives intact
			for (size_t workers : {size_t(1), size_t(8)}) {
				e->parallel_thread_count(workers);
				auto got = e->execute(R"(
					int inc(int v) { return v + 1; }
					float neg(int v) { return -1.0; }
					float boom(int v) { if (v == 3) { throw "weight boom"; } return 1.0; }
					string named(int v) { return "x"; }
					float by_ref(int& v) { return 1.0; }
					var xs = [1, 2, 3, 4, 5];
					string out = "";
					try { parallel_transform(xs, inc, by_ref); } catch (e) { out += e + "|"; }
					try { parallel_transform(xs, inc, neg); } catch (e) { out += e + "|"; }
					try { parallel_transform(xs, inc, boom); } catch (e) { out += e + "|"; }
					try { parallel_transform(xs, inc, named); } catch (e) { out += e; }
					return out;
				)").as<std::string>();
				check_eq(std::string("parallel_transform: weight_fn must take exactly one parameter by value|"
				                     "parallel_transform: weight_fn must return a finite non-negative number (element 0)|weight boom|"
				                     "parallel_transform: weight_fn must return a number (element 0)"), got, std::to_string(workers) + " workers");
			}
		});

		// === Errors inside the region ===

		test("first_error_in_iteration_order_wins", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(8);
			auto r = e->execute(R"(
				int f(int x) {
					if (x == 90) { throw "boom90"; }
					if (x == 5) { throw "boom5"; }
					return x;
				}
				var a = [];
				for (var i = 0; i < 100; i++) { a.push(i); }
				try { parallel_transform(a, f); } catch (e) { return e; }
				return "no-error";
			)");
			auto msg = r.as<std::string>();
			check_true(msg.find("boom5") != std::string::npos);
			check_true(msg.find("boom90") == std::string::npos);
		});

		test("fn_internal_catch_keeps_region_alive", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				int f(int x) {
					try { if (x % 2 == 0) { throw "even"; } return x; }
					catch (e) { return -x; }
				}
				var a = [];
				for (var i = 0; i < 40; i++) { a.push(i); }
				var pout = parallel_transform(a, f);
				var sout = [];
				for (auto x : a) { sout.push(f(x)); }
				if (pout.size() != sout.size()) { return false; }
				for (var i = 0; i < pout.size(); i++) { if (pout[i] != sout[i]) { return false; } }
				return true;
			)");
			check_true(r.as<bool>());
		});

		test("worker_budget_overrun_is_terminal", [this]() {
			auto e = make_engine();
			e->execution_budget(0.05);
			e->parallel_thread_count(4);
			// One worker's infinite fn fails the whole call terminally: the script-level
			// catch must NOT swallow it (budget overruns latch the terminal rail).
			bool host_saw_failure = false;
			try {
				auto r = e->execute(R"(
					int f(int x) { while (true) { var y = x + 1; } return x; }
					var a = [];
					for (var i = 0; i < 32; i++) { a.push(i); }
					try { parallel_transform(a, f); } catch (e) { return "swallowed"; }
					return "done";
				)");
				host_saw_failure = r.is_null() || (r.is_string() && r.as<std::string>() != "swallowed" && r.as<std::string>() != "done");
			} catch (const std::exception&) {
				host_saw_failure = true;
			}
			check_true(host_saw_failure);
		});

		test("worker_memory_cap_fails_region", [this]() {
			auto e = make_engine();
			e->memory_cap(64 * 1024);
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				string f(int x) {
					var s = "block";
					for (var i = 0; i < 20; i++) { s = s + s; }
					return s;
				}
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(i); }
				try { parallel_transform(a, f); } catch (e) { return e; }
				return "no-error";
			)");
			check_true(r.as<std::string>().find("memory cap") != std::string::npos);
		});

		// === Weight hint (the builtin's third argument IS the hint - no new syntax) ===

		test("a_weighted_share_runs_however_late_its_worker_starts", [this]() {
			// A weight hint gives each thread a fixed share, so the join waits for a pool worker that has not started yet (where shared
			// blocks let the calling thread take its work and revoke it): its share is in the result
			auto e = make_engine();
			e->parallel_thread_count(2);
			auto warm = e->execute(R"(
				var w = [];
				for (int i = 0; i < 64; i++) { w.push(i); }
				var ws = parallel_transform(w, [](int x) { return x + 1; });
				return ws[63];
			)");
			check_eq((int64_t)64, warm.as_int());
			jai::thread_pool* pool = detail::engine_access::parallel_state(*e).pool.get();
			check_true(pool != nullptr);
			std::atomic<bool> worker_busy{false}, release{false};
			pool->submit_to(0, [&worker_busy, &release] {
				worker_busy.store(true);
				while (!release.load()) { std::this_thread::yield(); }
			});
			while (!worker_busy.load()) { std::this_thread::yield(); }
			std::thread releaser([&release] {
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
				release.store(true);
			});
			auto r = e->execute(R"(
				int f(int x) { return x * 2; }
				float w(int x) { return x < 32 ? 1.0 : 3.0; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				return parallel_transform(a, f, w);
			)");
			releaser.join();
			const auto& out = r.as_array();
			check_eq((size_t)64, out.size());
			bool complete = true;
			for (size_t i = 0; i < out.size(); ++i) { complete = complete && !out[i].is_null() && out[i].as_int() == (int64_t)(2 * i); }
			check_true(complete, "every share ran");
			const std::vector<size_t> bounds = detail::engine_access::last_parallel_chunk_bounds(*e);
			check_true(bounds.size() == 3 && bounds[1] > 0 && bounds[1] < 64, "two shares");
		});

		test("weight_hint_shifts_chunk_bounds_output_identical", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			const std::string flat_src = R"(
				int f(int x) { return x * 2; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				return parallel_transform(a, f);
			)";
			const std::string weighted_src = R"(
				int f(int x) { return x * 2; }
				float w(int x) { if (x < 8) { return 1000.0; } return 1.0; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				return parallel_transform(a, f, w);
			)";
			// adaptive fan-out is a performance hint the measured cost drives: without it the worker count is the engine's, and the
			// hint's bounds are the cumulative-weight split of the weights alone
			const auto without_measured_cost = [&] {
				auto& state = detail::engine_access::parallel_state(*e);
				state.worker_overhead_ns = 0.0;
				for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
			};
			without_measured_cost();
			auto flat = e->execute(flat_src);
			auto flat_bounds = detail::engine_access::last_parallel_chunk_bounds(*e);   // what each thread took: follows timing, so only its shape is asserted
			without_measured_cost();
			auto weighted = e->execute(weighted_src);
			auto weighted_bounds = detail::engine_access::last_parallel_chunk_bounds(*e);
			check_true(arrays_equal(flat, weighted), "observable output identical");
			check_eq((size_t)5, flat_bounds.size());
			check_eq((size_t)0, flat_bounds.front());
			check_eq((size_t)64, flat_bounds.back());
			check_true(std::is_sorted(flat_bounds.begin(), flat_bounds.end()), "each thread's count is non-negative");
			// weights 1000 x 8 then 1 x 56 (total 8056): each boundary is the first element whose prefix reaches k / 4 of the total,
			// all inside the heavy prefix where an even split would put the first at 16
			check_true(weighted_bounds == std::vector<size_t>{0, 3, 5, 7, 64}, "the weighted split is the weights' cumulative split");
			without_measured_cost();
			e->execute(weighted_src);
			check_true(weighted_bounds == detail::engine_access::last_parallel_chunk_bounds(*e), "the same region chooses the same bounds again");
		});

		// A worker remembers which function each of its call sites validated (vm_backend::worker_callee_memo_): rows hold raw node
		// addresses, written and read only by the worker's own thread, cleared before every region; a provisioned callee lives in
		// the worker's root for the whole region, so an address cannot name another function until the next clear. The shared
		// sites' caches stay main-thread. Inlined leaves and parked calls, many regions, and a redefinition between regions, with
		// one worker and several (the XTHREAD canary build checks that no worker touches a shared count).
		test("worker_callee_memo_follows_redefinitions_between_regions", [this]() {
			for (size_t workers : {size_t(1), size_t(4)}) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				e->execute(R"(
					int leaf(int x) { return x * 3 + 1; }
					int big(int x) { int s = 0; for (int i = 0; i < 3; ++i) { s += x + i; } return s; }
					int f(int x) { return leaf(x) + big(x) + leaf(x + 1); }
					var a = [];
					for (var i = 0; i < 64; i++) { a.push(i); }
				)");
				auto run = [&]() { return e->execute("var r = parallel_transform(a, f); return [r[0], r[5], r[63]];").as_array(); };
				for (int round = 0; round < 3; ++round) {
					auto r = run();
					check_eq((int64_t)(1 + 3 + 4), r[0].as_int(), "leaf + big + leaf at 0");
					check_eq((int64_t)(16 + 18 + 19), r[1].as_int(), "at 5");
					check_eq((int64_t)(190 + 192 + 193), r[2].as_int(), "at 63");
				}
				e->execute("int leaf(int x) { return x - 2; }");
				for (int round = 0; round < 2; ++round) {
					auto r = run();
					check_eq((int64_t)(-2 + 3 - 1), r[0].as_int(), "the redefined leaf at 0");
					check_eq((int64_t)(3 + 18 + 4), r[1].as_int(), "the redefined leaf at 5");
				}
				e->execute("int big(int x) { return 100; }");
				auto r = run();
				check_eq((int64_t)(-2 + 100 - 1), r[0].as_int(), "the redefined big at 0");
				check_eq((int64_t)(61 + 100 + 62), r[2].as_int(), "the redefined big at 63");
			}
		});

		test("admission_recheck_after_function_redefine", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(2);
			e->execute("int helper(int x) { return x + 1; }");
			auto r1 = e->execute(R"(
				int f(int x) { return helper(x); }
				return parallel_transform([10, 20, 30, 40, 50, 60, 70, 80,
				                           11, 21, 31, 41, 51, 61, 71, 81], f);
			)");
			check_eq((int64_t)11, r1.as_array()[0].as_int());
			// Hot-reload the transitive target: the cached admission graph must notice
			e->execute("int helper(int x) { return x + 5; }");
			auto r2 = e->execute(R"(
				int f2(int x) { return helper(x); }
				return parallel_transform([10, 20, 30, 40, 50, 60, 70, 80,
				                           11, 21, 31, 41, 51, 61, 71, 81], f2);
			)");
			check_eq((int64_t)15, r2.as_array()[0].as_int());
		});

		// Fuzz-style battery: seed-derived pure fns over int and string arrays, run at
		// one worker vs many, element-wise compared against each other AND a hand serial
		// map. Fully deterministic (constants derive from the seed, no wall clock).
		test("fuzz_pure_fns_1_vs_N", [this]() {
			auto e = make_engine();
			e->execution_budget(0);
			jai::stdlib::register_all(*e);
			auto mix = [](uint64_t z) {
				z ^= z >> 33; z *= 0xFF51AFD7ED558CCDULL;
				z ^= z >> 33; z *= 0xC4CEB9FE1A85EC53ULL;
				z ^= z >> 33; return z;
			};
			for (uint64_t seed = 1; seed <= 32; ++seed) {
				const uint64_t h = mix(seed);
				const int64_t k1 = static_cast<int64_t>(h % 13) + 2;
				const int64_t k2 = static_cast<int64_t>((h >> 8) % 29) - 14;
				const int64_t k3 = static_cast<int64_t>((h >> 16) % 7) + 1;
				const int shape = static_cast<int>((h >> 24) % 3);
				std::string body;
				switch (shape) {
				case 0:
					body = "var y = x * " + std::to_string(k1) + " + " + std::to_string(k2) + ";"
					       "var z = (x % " + std::to_string(k3) + ") - y;"
					       "return z * 2 + y % " + std::to_string(k1) + ";";
					break;
				case 1:
					body = "var y = x < " + std::to_string(k2) + " ? x + " + std::to_string(k1) + " : x - " + std::to_string(k1) + ";"
					       "var total = 0;"
					       "for (var j = 0; j < (x % 5 + 1); j++) { total += y + j; }"
					       "return total;";
					break;
				default:
					body = "var s = to_string(x * " + std::to_string(k1) + ");"
					       "return s.size() + x % " + std::to_string(k3) + ";";
					break;
				}
				const std::string src =
					"var a = [];"
					"for (var i = -20; i < 44; i++) { a.push(i * " + std::to_string(k3) + "); }"
					"int f(int x) { " + body + " }"
					"var pout = parallel_transform(a, f);"
					"var sout = [];"
					"for (auto x : a) { sout.push(f(x)); }"
					"return [pout, sout];";
				e->parallel_thread_count(1);
				auto r1 = e->execute(src);
				e->parallel_thread_count(7);
				auto rn = e->execute(src);
				check_true(r1.is_array());
				check_true(rn.is_array());
				check_true(deep_equal(r1.as_array()[0], r1.as_array()[1]));   // parallel == serial (1 worker)
				check_true(deep_equal(rn.as_array()[0], rn.as_array()[1]));   // parallel == serial (7 workers)
				check_true(deep_equal(r1.as_array()[0], rn.as_array()[0]));   // 1-vs-N byte parity
			}
			// String-array shapes
			for (uint64_t seed = 1; seed <= 8; ++seed) {
				const uint64_t h = mix(seed * 977);
				const int64_t k = static_cast<int64_t>(h % 5) + 2;
				const std::string src =
					"var a = [];"
					"for (var i = 0; i < 48; i++) { a.push(\"w\" + to_string(i * " + std::to_string(k) + ") + \"_tail\"); }"
					"string g(string s) {"
					"  var t = s + \"|\" + to_string(s.size() % " + std::to_string(k) + ");"
					"  return t.substr(0, t.size() % 9 + 3);"
					"}"
					"var pout = parallel_transform(a, g);"
					"var sout = [];"
					"for (auto x : a) { sout.push(g(x)); }"
					"return [pout, sout];";
				e->parallel_thread_count(1);
				auto r1 = e->execute(src);
				e->parallel_thread_count(6);
				auto rn = e->execute(src);
				check_true(deep_equal(r1.as_array()[0], r1.as_array()[1]));
				check_true(deep_equal(rn.as_array()[0], rn.as_array()[1]));
				check_true(deep_equal(r1.as_array()[0], rn.as_array()[0]));
			}
		});

		test("slot_reuse_across_calls_consistent", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			const std::string src = R"(
				int f(int x) { return x * 7 - 3; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				return parallel_transform(a, f);
			)";
			auto r1 = e->execute(src);
			auto r2 = e->execute(src);   // slots reused (same fingerprint)
			auto r3 = e->execute(src);
			check_true(arrays_equal(r1, r2));
			check_true(arrays_equal(r1, r3));
		});

		test("slot_reuse_after_error_is_pristine", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			// First call fails mid-chunk (residual unwinding state in some slot)
			auto r1 = e->execute(R"(
				int f(int x) { if (x == 40) { throw "mid"; } return x; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				try { parallel_transform(a, f); } catch (e) { return e; }
				return "no-error";
			)");
			check_true(r1.as<std::string>().find("mid") != std::string::npos);
			// Second call on the SAME engine reuses the slots and must run clean
			auto r2 = e->execute(R"(
				int g(int x) { return x + 1; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				var out = parallel_transform(a, g);
				return out[63];
			)");
			check_eq((int64_t)64, r2.as_int());
		});

	}
};

// parallel_for v1: the in-place fork-join statement.
// auto& mutates the owned element in place (no output array, no merge); plain auto is
// a side-effect-free worker copy. Elements must be value-closed (primitives, strings,
// value containers, flat classes); the barrier detaches shared string nodes instead of
// rejecting them. Determinism: identical results at every worker count.
class parallel_for_tests : public suite {
public:
	parallel_for_tests() : suite("Parallel For") {}

	// Runs `source` (returns [parallel_result, serial_expectation]) at several worker
	// counts and checks equality each time.
	void check_matches_serial_at(std::shared_ptr<engine> e, const std::string& source,
	                             std::initializer_list<size_t> worker_counts) {
		for (size_t workers : worker_counts) {
			e->parallel_thread_count(workers);
			auto r = e->execute(source);
			check_true(r.is_array());
			const auto& pair = r.as_array();
			check_eq((size_t)2, pair.size());
			check_true(parallel_transform_tests::deep_equal(pair[0], pair[1]));
		}
	}

	detail::parallel_capture_kind capture_kind(const std::shared_ptr<engine>& e, const char* name) {
		const uint64_t id = detail::engine_access::symbolize(*e, name);
		for (const auto& [seen, kind] : detail::engine_access::last_parallel_captures(*e)) {
			if (seen == id) { return kind; }
		}
		check_true(false, std::string("no capture named ") + name);
		return detail::parallel_capture_kind::written;
	}
	std::string error_of(const std::shared_ptr<engine>& e, const std::string& source) {
		std::string result = "no error";
		try { e->execute(source); } catch (const std::exception& ex) { result = ex.what(); }
		return result;
	}

	// The measured cost caps a cheap region's workers: without it every region takes them all, so what is built is the same on every machine
	static detail::parallel_engine_state& every_worker(engine& eng) {
		auto& state = detail::engine_access::parallel_state(eng);
		state.worker_overhead_ns = 0.0;
		for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
		return state;
	}
	static std::vector<const void*> worker_contexts(const detail::parallel_engine_state& state) {
		std::vector<const void*> result;
		for (const auto& worker : state.workers) { result.push_back(worker.get()); }
		return result;
	}

	static constexpr int k_rotated = 24;
	static constexpr int k_rotated_elements = 64;
	// k_rotated parallel statements by turns: over ints, over class elements (a method, an operator), a transform through a named
	// function and one through a closure, a reduction. Each has a constant of its own; what each prints joins `rotate()`'s text
	static std::string rotated_statements(int bias) {
		std::string source = R"(
			class Cell {
				int v = 0;
				Cell(int a) { v = a; }
				void gain(int k) { v += k; }
				int operator+(int k) { return v + k; }
			}
			array<int> xs = [];
			array<Cell> cells = [];
			int join(int a, int b) { return a + b; }
			void fill() {
				xs = []; cells = [];
				for (int i = 0; i < )" + std::to_string(k_rotated_elements) + R"(; i++) { xs.push(i); cells.push(Cell(i)); }
			}
		)";
		std::string rotate = "string rotate() { fill(); string out = \"\";\n";
		for (int s = 0; s < k_rotated; ++s) {
			const std::string n = std::to_string(s), k = std::to_string(s + bias);
			switch (s % 6) {
			case 0: source += "string turn" + n + "() { parallel_for (auto& x : xs) { x = x + " + k + "; } return `${xs[5]} `; }\n"; break;
			case 1: source += "string turn" + n + "() { parallel_for (auto& c : cells) { c.gain(" + k + "); } return `${cells[5].v} `; }\n"; break;
			case 2: source += "int step" + n + "(int x) { return x * " + k + "; }\nstring turn" + n + "() { return `${parallel_transform(xs, step" + n + ")[5]} `; }\n"; break;
			case 3: source += "string turn" + n + "() { int k = " + k + "; return `${parallel_transform(xs, [k](int x) { return x - k; })[5]} `; }\n"; break;
			case 4: source += "int fold" + n + "(int a, int x) { return a + x * " + k + "; }\nstring turn" + n + "() { return `${parallel_reduce(xs, 0, fold" + n + ", join)} `; }\n"; break;
			default: source += "string turn" + n + "() { parallel_for (Cell& c, int& x : cells, xs) { x = c + " + k + "; } return `${xs[5]} `; }\n"; break;
			}
			rotate += "out += turn" + n + "();\n";
		}
		return source + rotate + "return out; }\n";
	}
	static std::string rotated_expectation(int bias) {
		std::vector<int64_t> xs(k_rotated_elements), cells(k_rotated_elements);
		for (int i = 0; i < k_rotated_elements; ++i) { xs[i] = cells[i] = i; }
		std::string result;
		for (int s = 0; s < k_rotated; ++s) {
			const int64_t k = s + bias;
			int64_t shown = 0;
			switch (s % 6) {
			case 0: for (auto& x : xs) { x += k; } shown = xs[5]; break;
			case 1: for (auto& c : cells) { c += k; } shown = cells[5]; break;
			case 2: shown = xs[5] * k; break;
			case 3: shown = xs[5] - k; break;
			case 4: for (const int64_t x : xs) { shown += x * k; } break;
			default: for (size_t i = 0; i < xs.size(); ++i) { xs[i] = cells[i] + k; } shown = xs[5]; break;
			}
			result += std::to_string(shown) + " ";
		}
		return result;
	}

	void forge_tests() override {
		test("every_statement_runs_in_the_one_worker_set_and_is_bound_once", [this]() {
			for (const size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = " (" + std::to_string(workers) + " workers)";
				auto e = make_engine();
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				e->execute(rotated_statements(3));
				check_eq(rotated_expectation(3), e->execute("rotate();").to_string(), "the first turn" + tag);
				auto& state = every_worker(*e);
				check_eq(rotated_expectation(3), e->execute("rotate();").to_string(), "the second turn" + tag);
				check_eq((size_t)k_rotated, state.statements.size(), "a record per statement" + tag);
				check_eq(workers, state.workers.size(), "a context per worker" + tag);
				const uint64_t built = state.bindings_built;
				const std::vector<const void*> contexts = worker_contexts(state);
				check(built <= uint64_t(k_rotated) * workers, "a statement is bound to a worker at most once" + tag);
				for (int turn = 0; turn < 3; ++turn) {
					every_worker(*e);
					check_eq(rotated_expectation(3), e->execute("rotate();").to_string(), "a later turn" + tag);
				}
				check_eq(built, state.bindings_built, "later turns bind nothing" + tag);
				check(contexts == worker_contexts(state), "later turns run in the same contexts" + tag);
			}
		});

		test("two_statements_calling_one_function_keep_the_names_each_reads", [this]() {
			// shadowed's body has a scale of its own while apply reads the program's: its functions resolve apart from the body's names,
			// plain's do not, and the two alternate in the same contexts. own_only names nothing of the program itself
			auto e = make_engine();
			e->execution_budget(0);
			e->parallel_thread_count(4);
			e->execute(R"(
				int scale = 10;
				int apply(int x) { return x * scale; }
				array<int> xs = [];
				void fill() { xs = []; for (int i = 0; i < 64; i++) { xs.push(i); } }
				void plain() { parallel_for (auto& x : xs) { x = apply(x) + scale; } }
				void shadowed() { int scale = 3; parallel_for (auto& x : xs) { x = apply(x) + scale; } }
				void own_only() { int k = 1; parallel_for (auto& x : xs) { x = apply(x) + k; } }
				string alternate() {
					string out = "";
					for (int turn = 0; turn < 3; turn++) {
						fill(); plain(); out += `${xs[7]} `;
						fill(); shadowed(); out += `${xs[7]} `;
						fill(); own_only(); out += `${xs[7]} `;
						scale += 1;
					}
					scale = 10;
					return out;
				}
			)");
			const std::string expected = "80 73 71 88 80 78 96 87 85 ";
			check_eq(expected, e->execute("alternate();").to_string());
			auto& state = every_worker(*e);
			check_eq(expected, e->execute("alternate();").to_string());
			const uint64_t built = state.bindings_built;
			check_eq(expected, e->execute("alternate();").to_string());
			check_eq(built, state.bindings_built, "alternating statements keep their bindings");
		});

		// one statement runs over objects of many classes in turn: a class new to it after the reader, one whose record made room for others'
		// and one held in a field capture what their own code reads
		test("a_receivers_class_captures_what_its_own_code_reads", [this]() {
			for (const size_t workers : { size_t(1), size_t(4) }) {
				auto e = make_engine();
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				constexpr int k_others = 17;   // one more than the records a statement keeps
				std::string source = R"(
					class Page { int number = 1; }
					class Book { array<Page> pages = [Page(), Page()]; }
					Book BOOK;
					class Strip { float light = 0.0; }
					class Layer { void paint(Strip& s) {} }
					class Reader : Layer { void paint(Strip& s) override { s.light += BOOK.pages.size(); } }
					class Early : Layer { void paint(Strip& s) override { s.light += 1.0; } }
					class Late : Layer { void paint(Strip& s) override { s.light += 3.0; } }
					array<Strip> strips; strips.resize(8);
					void paint(const Layer& layer) { parallel_for (Strip& s : strips) { layer.paint(s); } }
					class Holder { shared_ptr<Layer> layer; void paint() { parallel_for (Strip& s : strips) { layer.paint(s); } } }
					Holder holder; Reader reader; Early early; Late late;
				)";
				std::string others;
				for (int k = 0; k < k_others; ++k) {
					const std::string name = "Other" + std::to_string(k);
					source += "class " + name + " : Layer { void paint(Strip& s) override { s.light += 0.5; } } " + name + " other" + std::to_string(k) + ";\n";
					others += "paint(other" + std::to_string(k) + "); ";
				}
				e->execute(source);
				const uint64_t book = detail::engine_access::symbolize(*e, "BOOK");
				const auto reads = [&](const std::string& call, bool expected) {
					e->execute(call);
					const auto& captures = detail::engine_access::last_parallel_captures(*e);
					check_eq(expected, std::any_of(captures.begin(), captures.end(), [&](const auto& seen) { return seen.first == book; }), call + " (" + std::to_string(workers) + " workers)");
				};
				reads("paint(early);", false);
				reads("paint(reader);", true);
				reads("paint(late);", false);
				reads(others, false);
				reads("paint(early);", false);
				reads("paint(reader);", true);
				reads("holder.layer = make_shared<Reader>(); holder.paint();", true);
				reads("holder.layer = make_shared<Early>(); holder.paint();", false);
				reads("holder.layer = make_shared<Late>(); holder.paint();", false);
				check_eq(23.5, e->execute("strips[5].light;").as_float());
				// a record stands until a text declares something: each of these does, so each builds its records once
				const auto built_by = [&](int turns) {
					const uint64_t before = detail::engine_access::parallel_state(*e).records_built;
					e->execute("int measured = 0; for (int turn = 0; turn < " + std::to_string(turns) + "; ++turn) { paint(early); paint(reader); }");
					return detail::engine_access::parallel_state(*e).records_built - before;
				};
				check_eq(built_by(1), built_by(20), "classes in turn keep their records");
			}
		});

		// what class code constructs stands with the record, in a method, an operator, and one tried for a member's name a library type has too
		test("a_statement_is_admitted_once_whatever_its_class_code_makes", [this]() {
			for (const std::string statement : { "parallel_for (int& one : ones) { if (one < 0) { one = tile.width; } }",
			                                     "parallel_for (int& one : ones) { if (one < 0) { one = tile.parts.size(); } }",
			                                     "parallel_for (Strip& s : strips) { s.makes(); }",
			                                     "parallel_for (Strip& s : strips) { s.light += (s.own + s.own).x; }",
			                                     "parallel_for (Strip& s : strips) { Amount made = s.own + s.own; s.light += made.x; }" }) {
				auto e = make_engine();
				e->execution_budget(0);
				e->parallel_thread_count(4);
				e->execute("class Amount { float x = 1.0; Amount operator+(const Amount& o) { Amount r; r.x = x + o.x; return r; } }\n"
				           "class Tile { int width = 0; array<int> parts; } class Strip { float light = 0.0; Amount own; void makes() { Amount r; light += r.x; } }\n"
				           "array<int> ones; ones.resize(8); array<Strip> strips; strips.resize(8); Tile tile; void step() { " + statement + " }");
				const auto built_by = [&](int steps) {   // by one text that declares something, which ends the records before it
					const uint64_t before = detail::engine_access::parallel_state(*e).records_built;
					e->execute("int measured = 0; for (int k = 0; k < " + std::to_string(steps) + "; ++k) { step(); }");
					return detail::engine_access::parallel_state(*e).records_built - before;
				};
				check_eq(built_by(1), built_by(200), statement);
			}
			// a class declared again is what the next region constructs
			auto e = make_engine();
			e->parallel_thread_count(4);
			e->execute("class Amount { float x = 1.0; } class Strip { float light = 0.0; void makes() { Amount r; light += r.x; } } array<Strip> strips; strips.resize(8);"
			           "void step() { parallel_for (Strip& s : strips) { s.makes(); } } step(); step();");
			e->execute("class Amount { float x = 5.0; }");
			check_eq(7.0, e->execute("step(); strips[5].light;").as_float());
		});

		test("a_body_calls_overloaded_functions_as_the_serial_loop_does", [this]() {
			const std::string source = R"(
				float high(int x, int y) { return x + y * 1.0; }
				float high(float x, float y, float per) { return (x + y) * per; }
				string high(string s) { return s + "!"; }
				string high(int n) { return n <= 0 ? high("end") : high(n - 1); }
				int raise(int& x) { x += 1; return x; }
				int raise(string s) { return s.size(); }
				int scale = 10;
				int scaled(int x) { return x * scale; }
				int scaled(int x, int more) { return scaled(x) + more; }
				namespace ns {
					int twice(int x) { return x * 2; }
					float twice(float x) { return x * 2.5; }
					float twice(float x, float y) { return x * y; }
					float four(float x) { return twice(twice(x)); }
				}
				class Cell {
					float v = 0.0;
					Cell(float a) { v = a; }
					void lift() { v = high(v, 1.0, 2.0) + ns::twice(v) + scaled(1); }
				}
				array<float> floats = []; array<int> ints = []; array<string> texts = []; array<Cell> cells = [];
				void fill() {
					floats = []; ints = []; texts = []; cells = [];
					for (int i = 0; i < 40; i++) { floats.push(i * 0.5); ints.push(i); texts.push(`t${i}`); cells.push(Cell(i * 1.0)); }
				}
				string shown() {
					array<float> held = [];
					for (auto& c : cells) { held.push(c.v); }
					return to_json(floats) + to_json(ints) + to_json(texts) + to_json(held);
				}
				string in_parallel() {
					fill();
					int scale = 3;   // the body's own: scaled reads the program's
					parallel_for (auto& c : floats) { c = high(c, 1.0, 2.0) + high(3, 4) + ns::four(c); }
					parallel_for (auto& x : ints) { raise(x); x = ns::twice(x) + scaled(x, 1) + scale; }
					parallel_for (auto& t : texts) { t = high(t) + high(2); }
					parallel_for (auto& c : cells) { c.lift(); c.v = ns::twice(c.v, 3.0) + high(3, 4) + scaled(2, 1) + scale; }   // other argument counts than the method's
					return shown();
				}
				string in_series() {
					fill();
					int scale = 3;
					for (auto& c : floats) { c = high(c, 1.0, 2.0) + high(3, 4) + ns::four(c); }
					for (auto& x : ints) { raise(x); x = ns::twice(x) + scaled(x, 1) + scale; }
					for (auto& t : texts) { t = high(t) + high(2); }
					for (auto& c : cells) { c.lift(); c.v = ns::twice(c.v, 3.0) + high(3, 4) + scaled(2, 1) + scale; }
					return shown();
				}
			)";
			for (const size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = " (" + std::to_string(workers) + " workers)";
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				e->execute(source);
				const std::string before = e->execute("in_series();").to_string();
				check_eq(before, e->execute("in_parallel();").to_string(), "each call selects the serial loop's member" + tag);
				e->execute("float high(float x, float y, float per) { return x - y - per; }");
				const std::string replaced = e->execute("in_series();").to_string();
				check(before != replaced, "the redefinition shows" + tag);
				every_worker(*e);
				check_eq(replaced, e->execute("in_parallel();").to_string(), "a member redefined between two regions" + tag);
				e->execute("float high(float x, int y, float per) { return 100.0; } int raise(float x) { return 0; }");
				every_worker(*e);
				check_eq(e->execute("in_series();").to_string(), e->execute("in_parallel();").to_string(), "a member joining the set between two regions" + tag);
			}
		});

		test("a_reloaded_statement_among_many_runs_its_new_body_and_the_dropped_ones_go", [this]() {
			const char* const path = "D:/virtual/one_worker_set/turns.jai";
			auto e = make_engine();
			e->execution_budget(0);
			e->parallel_thread_count(2);
			auto& state = detail::engine_access::parallel_state(*e);
			size_t most = 0;
			for (int reload = 0; reload < 60; ++reload) {
				const int bias = 3 + reload % 7;
				e->execute_file_source(path, rotated_statements(bias));
				check_eq(rotated_expectation(bias), e->execute("rotate();").to_string(), "after reload " + std::to_string(reload));
				most = std::max(most, state.statements.size());
			}
			check(most < size_t(60 * k_rotated) / 2, "records of dropped bodies stay bounded, " + std::to_string(most) + " at most");
			check_eq((size_t)2, state.workers.size());
		});

		test("the_worker_count_may_change_between_statements", [this]() {
			auto e = make_engine();
			e->execution_budget(0);
			e->execute(rotated_statements(5));
			auto& state = detail::engine_access::parallel_state(*e);
			size_t most = 0;
			std::vector<const void*> contexts;
			for (const size_t workers : { size_t(4), size_t(2), size_t(8), size_t(1), size_t(8), size_t(3) }) {
				const std::string tag = std::to_string(workers) + " workers";
				e->parallel_thread_count(workers);
				e->execute("fill();");
				for (int s = 0; s < k_rotated; ++s) {   // another count for every second statement
					every_worker(*e);
					e->parallel_thread_count(s % 2 ? workers : 1);
					e->execute("turn" + std::to_string(s) + "();");
				}
				every_worker(*e);
				e->parallel_thread_count(workers);
				check_eq(rotated_expectation(5), e->execute("rotate();").to_string(), tag);
				most = std::max(most, workers);
				check_eq(most, state.workers.size(), tag + ": a context per worker ever used");
				const std::vector<const void*> now = worker_contexts(state);
				check(std::equal(contexts.begin(), contexts.end(), now.begin()), tag + ": the contexts there were stay");
				contexts = now;
			}
		});

		test("const_ref_parameters_take_captured_state_as_a_captured_read", [this]() {
			// Enclosing state passed to a const T& parameter is read in place: a callee that only subscripts it (directly, through
			// another const T& parameter, recursively, or with the count builtins) keeps the borrow tier, so no worker copies it
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				array<int> grid = []; array<int> idx = []; array<int> out = []; array<int> serial = [];
				for (int i = 0; i < 1000; i++) { grid.push(i * 3 % 997); idx.push(i); out.push(0); serial.push(0); }
				map<string, int> weights = {"a": 2, "b": 5};
				string label = "abc";
				int at_c(const array<int>& g, int i) { return g[i] * 2; }
				int inner(const array<int>& h, int i) { return h[i] + 1; }
				int outer(const array<int>& g, int i) { return inner(g, i) * 2; }
				int rec(const array<int>& g, int i) { return i <= 0 ? g[0] : g[i] + rec(g, i - 1); }
				int last(const array<int>& g, int i) { return g.empty() ? -1 : g[g.size() - 1 - i % g.length()]; }
				int wt(const map<string, int>& m) { return m["a"] + m["b"] + m.size(); }
				int ln(const string& s) { return s.size(); }
				int el(const int& v) { return v * 10; }
				int f(int i) { return at_c(grid, i) + outer(grid, i) + rec(grid, i % 5) + last(grid, i) + wt(weights) + ln(label) + el(grid[i]); }
				parallel_for (int i : idx) { out[i] = f(i); }
				for (int i : idx) { serial[i] = f(i); }
				return [to_json(out), to_json(serial)];
			)";
			check_matches_serial_at(e, src, {1, 4, 8});
			check_eq((int)detail::parallel_capture_kind::borrow, (int)capture_kind(e, "grid"));
			check_eq((int)detail::parallel_capture_kind::borrow, (int)capture_kind(e, "weights"));
		});

		test("const_ref_parameters_used_whole_read_a_worker_copy", [this]() {
			// A callee that iterates its const T& parameter reads it whole: the capture is a per-worker snapshot, as a direct
			// whole-value read is, and the results match the serial loop
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				array<int> grid = []; array<int> idx = []; array<int> out = []; array<int> serial = [];
				for (int i = 0; i < 300; i++) { grid.push(i % 17); idx.push(i); out.push(0); serial.push(0); }
				int count_below(const array<int>& g, int limit) { int c = 0; for (int v : g) { if (v < limit) { c++; } } return c; }
				parallel_for (int i : idx) { out[i] = count_below(grid, i % 17); }
				for (int i : idx) { serial[i] = count_below(grid, i % 17); }
				return [to_json(out), to_json(serial)];
			)";
			check_matches_serial_at(e, src, {1, 4, 8});
			check_eq((int)detail::parallel_capture_kind::snapshot, (int)capture_kind(e, "grid"));
			// a whole use reached through mutual recursion (the forwarding call meets its target mid-walk) settles the same way
			const std::string mutual = R"(
				array<int> grid = []; array<int> idx = []; array<int> out = []; array<int> serial = [];
				for (int i = 0; i < 300; i++) { grid.push(i % 17); idx.push(i); out.push(0); serial.push(0); }
				int fwd(const array<int>& g, int i) { return i > 0 ? whole(g, i - 1) : g[0]; }
				int whole(const array<int>& x, int i) { if (i > 0) { return fwd(x, i - 1); } int c = 0; for (int v : x) { c += v; } return c; }
				parallel_for (int i : idx) { out[i] = fwd(grid, i % 4); }
				for (int i : idx) { serial[i] = fwd(grid, i % 4); }
				return [to_json(out), to_json(serial)];
			)";
			check_matches_serial_at(e, mutual, {1, 4, 8});
			check_eq((int)detail::parallel_capture_kind::snapshot, (int)capture_kind(e, "grid"));
		});

		test("const_ref_of_state_the_region_writes_is_refused", [this]() {
			// The index-written array and the range itself change during the region: a const T& of either would read slots
			// other elements write
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			const std::string prelude = "array<int> idx = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0]; int r(const array<int>& g, int i) { return g[i]; }\n";
			const std::string written = error_of(e, prelude + "parallel_for (int i : idx) { out[i] = r(out, i); }");
			check_true(written.rfind("parallel_for: array 'out' is written at 2:30 and read at 2:41 (a body touches only the slot it writes, out[i])", 0) == 0, written);
			const std::string range = error_of(e, prelude + "parallel_for (auto& x : idx) { x = r(idx, 0); }");
			check_true(range.rfind("parallel_for: array 'idx' is walked by 'x', which may write it, and read at 2:38 (a body reads only its own element of an array it writes: walk it by const T& where it writes none)", 0) == 0, range);
		});

		test("non_const_ref_parameters_refuse_captured_state_and_name_the_fix", [this]() {
			// A non-const T& parameter is a write channel: refused, with const T& suggested when the callee only reads it; a
			// script method's parameter alike (its receiver class is known at the statement)
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			const std::string prelude = R"(
				array<int> grid = [1, 2, 3]; array<int> idx = [0, 1, 2]; array<int> out = [0, 0, 0];
				int reads(array<int>& g, int i) { return g[i]; }
				int writes(array<int>& g, int i) { g[i] = 0; return i; }
				class W { int v = 0; void m(array<int>& g) { g.push(1); v = g.size(); } void n(const array<int>& g) { v = g[0] + g.size(); } }
				array<W> ws = [W(), W()];
			)";
			const std::string reads = error_of(e, prelude + "parallel_for (int i : idx) { out[i] = reads(grid, i); }");
			check_true(reads.rfind("parallel_for: argument passes enclosing state 'grid' to reference parameter 'g' of 'reads' (captured reads are read-only;"
			                       " 'reads' only reads it: declare it const array<int>& g) at 7:", 0) == 0, reads);
			const std::string writes = error_of(e, prelude + "parallel_for (int i : idx) { out[i] = writes(grid, i); }");
			check_true(writes.rfind("parallel_for: argument passes enclosing state 'grid' to reference parameter 'g' of 'writes', which writes it (captured reads"
			                        " are read-only; pass a copy, or take it as const T& where it is only read) at 7:", 0) == 0, writes);
			const std::string method = error_of(e, prelude + "parallel_for (auto& w : ws) { w.m(grid); }");
			check_true(method.rfind("parallel_for: argument passes enclosing state 'grid' to reference parameter 'g' of 'W::m', which writes it", 0) == 0, method);
			check_eq((int64_t)4, e->execute(prelude + "parallel_for (auto& w : ws) { w.n(grid); } return ws[0].v + ws[1].v - 4;").as_int());
			// a conditional's arms bind a reference only where the parameter is one: a by-value parameter reads the arm picked
			check_eq(std::string("[34,12,18]"), e->execute(prelude + "int twice(int v) { return v * 2; } int a0 = 5; int b0 = 7;"
			                                               " parallel_for (int i : idx) { int lo = i; int hi = i + 10; out[i] = twice(i > 0 ? lo : hi) + twice(i == 1 ? a0 : b0); }"
			                                               " return to_json(out);").as<std::string>());
			const std::string arm = error_of(e, prelude + "int bump(int& v) { v += 1; return v; } int a0 = 5;"
			                                    " parallel_for (int i : idx) { int mine = 0; out[i] = bump(i > 0 ? mine : a0); }");
			check_true(arm.rfind("parallel_for: argument passes enclosing state 'a0' to reference parameter 'v' of 'bump', which writes it", 0) == 0, arm);
			const std::string method_arm = error_of(e, prelude + "parallel_for (auto& w : ws) { array<int> mine = [1]; w.m(w.v > 0 ? mine : grid); }");
			check_true(method_arm.rfind("parallel_for: argument passes enclosing state 'grid' to reference parameter 'g' of 'W::m', which writes it", 0) == 0, method_arm);
			const std::string cast = error_of(e, prelude + "parallel_for (int i : idx) { out[i] = cast<int&>(grid[i]); }");
			check_true(cast.rfind("parallel_for: cast<T&> is not allowed in a parallel body at 7:", 0) == 0, cast);
			// a member of captured state is that state's storage: a writing T& bound to it, by an argument or a default, refuses
			const std::string objects = prelude + "int ga = 1; int gb = 2; class C { int f = 1; array<int> a = [1]; C(int& x = ga) {} } C gc;"
			                                      " void setf(int& x) { x = 9; } void setd(int& x = ga) { x = 9; } int readd(int& x = ga) { return x; }"
			                                      " class D { int v = 0; void m(int& x = gc.f) { x = 9; } } array<D> ds = [D(), D()];";
			const std::string member = error_of(e, objects + " parallel_for (int i : idx) { setf(gc.f); }");
			check_true(member.rfind("parallel_for: argument passes enclosing state 'gc' to reference parameter 'x' of 'setf', which writes it", 0) == 0, member);
			const std::string member_element = error_of(e, objects + " parallel_for (int i : idx) { setf(gc.a[0]); }");
			check_true(member_element.rfind("parallel_for: argument passes enclosing state 'gc' to reference parameter 'x' of 'setf', which writes it", 0) == 0, member_element);
			const std::string member_method = error_of(e, objects + " parallel_for (auto& w : ws) { w.m(gc.a); }");
			check_true(member_method.rfind("parallel_for: argument passes enclosing state 'gc' to reference parameter 'g' of 'W::m', which writes it", 0) == 0, member_method);
			const std::string nested = error_of(e, objects + " void outer() { setf(gc.f); } parallel_for (int i : idx) { outer(); }");
			check_true(nested.rfind("parallel_for: argument passes enclosing state 'gc' to reference parameter 'x' of 'setf', which writes it", 0) == 0, nested);
			const std::string defaulted = error_of(e, objects + " parallel_for (int i : idx) { setd(); }");
			check_true(defaulted.rfind("parallel_for: reference parameter 'x' of 'setd' defaults to enclosing state 'ga', which writes it", 0) == 0, defaulted);
			const std::string default_read = error_of(e, objects + " parallel_for (int i : idx) { out[i] = readd(); }");
			check_true(default_read.rfind("parallel_for: reference parameter 'x' of 'readd' defaults to enclosing state 'ga' (captured reads are read-only;"
			                              " 'readd' only reads it: declare it const int& x)", 0) == 0, default_read);
			const std::string default_member = error_of(e, objects + " parallel_for (auto& d : ds) { d.m(); }");
			check_true(default_member.rfind("parallel_for: reference parameter 'x' of 'D::m' defaults to enclosing state 'gc', which writes it", 0) == 0, default_member);
			const std::string default_arm = error_of(e, objects + " bool pick = true; void setc(int& x = pick ? ga : gb) { x = 9; } parallel_for (int i : idx) { setc(); }");
			check_true(default_arm.rfind("parallel_for: reference parameter 'x' of 'setc' defaults to enclosing state 'ga', which writes it", 0) == 0, default_arm);
			const std::string default_ctor = error_of(e, objects + " parallel_for (int i : idx) { C made(); }");
			check_true(default_ctor.rfind("parallel_for: reference parameter 'x' of 'C' defaults to enclosing state 'ga'", 0) == 0, default_ctor);
			// a default a call overrides binds nothing, and a const T& default is a read
			check_eq(std::string("[1,1,1]"), e->execute(objects + " int keepd(const int& x = ga) { return x; }"
			                                            " parallel_for (int i : idx) { int mine = 0; setd(mine); out[i] = mine / 9 * keepd(); } return to_json(out);").as<std::string>());
		});

		test("a_loop_variable_a_reference_parameter_writes_is_written", [this]() {
			// An index write's loop variable changed through a function's or a method's writing T& parameter would point
			// iterations at one slot; a T& the callee only reads leaves it alone
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			const std::string prelude = R"(
				void zero(int& x) { x = 0; }
				int peek(int& x) { return x; }
				class B { int v = 0; void reset(int& x) { x = 0; } }
				array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7]; array<int> out = [0, 0, 0, 0, 0, 0, 0, 0]; array<B> bs = [B(), B(), B(), B(), B(), B(), B(), B()];
			)";
			const std::string function = error_of(e, prelude + "parallel_for (int i : idx) { zero(i); out[i] = out[i] + 1; }");
			check_true(function.rfind("parallel_for: body writes enclosing state 'out' at an index the body changes at 6:", 0) == 0, function);
			const std::string method = error_of(e, prelude + "parallel_for (auto& b, int i : bs, idx) { b.reset(i); out[i] = 1; }");
			check_true(method.rfind("parallel_for: body writes enclosing state 'out' at an index the body changes at 6:", 0) == 0, method);
			const std::string arm = error_of(e, prelude + "parallel_for (int i : idx) { int other = 0; zero(i > 3 ? i : other); out[i] = out[i] + 1; }");
			check_true(arm.rfind("parallel_for: body writes enclosing state 'out' at an index the body changes at 6:", 0) == 0, arm);
			const std::string method_arm = error_of(e, prelude + "parallel_for (auto& b, int i : bs, idx) { int other = 0; b.reset(i > 3 ? i : other); out[i] = 1; }");
			check_true(method_arm.rfind("parallel_for: body writes enclosing state 'out' at an index the body changes at 6:", 0) == 0, method_arm);
			// a by-value element a conditional's arm hands a writing T& is the iteration's copy, never the array's slot
			check_eq(std::string("[1,2,3,4,5,6,7,8]"), e->execute(prelude + "array<int> vals = [1, 2, 3, 4, 5, 6, 7, 8];"
			                                                      " parallel_for (int v : vals) { int other = 0; zero(v > 2 ? v : other); } return to_json(vals);").as<std::string>());
			check_eq(std::string("[1,2,3,4,5,6,7,8]"), e->execute(prelude + "parallel_for (int i : idx) { out[i] = peek(i) + 1; } return to_json(out);").as<std::string>());
			// a callee's own variable of the loop variable's name is not the loop variable
			check_eq(std::string("[0,0,1,3,6,10,15,21]"), e->execute(prelude + "int sum_below(int x) { int s = 0; for (int i = 0; i < x; i++) { s += i; } return s; }"
			                                                          " parallel_for (int i : idx) { out[i] = sum_below(i); } return to_json(out);").as<std::string>());
		});

		test("a_part_of_a_conditional_is_a_part_of_the_arm_it_picks", [this]() {
			const std::string prelude = R"(
				class A { string s = "q"; string t = "q"; int k = 1; array<int> xs = [1]; void go() { k += 10; } int get() { return k; } }
				class M { A a; A b; int n = 1; } class B { int z = 0; void go() { } } class D : B { void go() override { z += 1; } }
				void add(string& t) { t += "x"; } void inc(int& k) { k += 5; } int seen(const int& k) { return k; } int copied(int k) { return k; }
				array<M> ms; array<int> idx; array<int> out; for (int i = 0; i < 64; ++i) { ms.push(M()); idx.push(i); out.push(0); }
				array<M> os = [M(), M()]; M m1; M m2; B b0; D d0; array<int> a1 = [1]; array<int> a2 = [2]; string word = "w";
			)";
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			// captured state a writing reference parameter, a reference or a writing method reaches through an arm refuses, whichever arm
			for (const char* body : { "add((x.n == 1 ? m1 : m2).a.s);", "add((x.n == 1 ? x : m2).a.s);", "inc((x.n == 1 ? os[0] : os[1]).a.k);", "string& r = (x.n == 1 ? os[0] : m1).a.s;",
			                          "(x.n == 1 ? m1 : m2).a.s.append(\"x\");", "(x.n == 1 ? x.a.s : m1.a.s).append(\"x\");", "(x.n == 1 ? m1 : m2).a.go();", "(x.n == 1 ? m1.a : x.a).go();", "(x.n == 1 ? x.a : m1.a).go();",
			                          "(x.n == 1 ? b0 : d0).go();", "(x.n == 1 ? a1 : a2).push(3);", "(x.n == 1 ? x.a.xs : a2).push(3);", "(x.n == 1 ? m1 : m2).a.xs.push(3);" }) {
				for (const char* loop : { "parallel_for (auto& x : ms) { ", "parallel_for (M x : ms) { " }) {
					check_true(error_of(e, prelude + loop + body + " }").rfind("parallel_for: ", 0) == 0, std::string(loop) + body);
				}
			}
			// reads through one run, and so do writes to the body's own
			check_eq(std::string("21,21"), e->execute(prelude + "parallel_for (auto& x, int i : ms, idx) { int got = seen((x.n == 1 ? m1 : x).a.k) + copied((x.n == 1 ? os[0] : m1).a.k) + (x.n == 1 ? m1.a : os[1].a).get() + (x.n == 1 ? a1 : a2).size();"
			                                         " const string& r = (x.n == 1 ? m1 : x).a.s; got += r.size(); string t = x.n == 1 ? word : \"cd\"; t.append(\"x\"); got += t.size();"
			                                         " M p; M q; add((x.n == 1 ? p : q).a.s); string& own = (x.n == 1 ? p : q).a.s; own += \"yz\"; (x.n == 1 ? p : q).a.s.append(\"!\"); (x.n == 1 ? p.a : q.a).go(); out[i] = got + p.a.s.size() + p.a.k - q.a.k - 1; } string(out[0]) + \",\" + string(out[63])").to_string());
			// a by-reference element is written; a by-value one is the iteration's copy, never the array's slot
			const std::string writes = "add((x.n == 1 ? x.a : x.b).s); (x.n == 1 ? x.a.t : x.b.t).append(\"y\"); (x.n == 1 ? x.a : x.b).t.to_upper(); (x.n == 1 ? x.a.xs : x.b.xs).push(2); (x.n == 1 ? x.a : x.b).go(); inc((x.n == 1 ? x.b : x.a).k); } "
			                           "int same = 0; for (const auto& m : ms) { if (m.a.s == ms[0].a.s && m.a.t == ms[0].a.t && m.a.xs == ms[0].a.xs && m.a.k == ms[0].a.k) { ++same; } } "
			                           "string(same) + ms[0].a.s + ms[0].a.t + to_json(ms[0].a.xs) + string(ms[0].a.k) + ms[0].b.s + ms[0].b.t + string(ms[0].b.k)";
			check_eq(std::string("64qxQY[1,2]11qq6"), e->execute(prelude + "parallel_for (auto& x : ms) { " + writes).to_string());
			check_eq(std::string("64qq[1]1qq1"), e->execute(prelude + "parallel_for (M x : ms) { " + writes).to_string());
			check_eq(std::string("64qq[1]1qq1"), e->execute(prelude + "parallel_for (M x : ms) { (x.n == 1 ? x.a.s : x.b.s).append(\"y\"); } parallel_for (M x : ms) { (x.n == 1 ? x.a.t : x.b.t).to_upper(); } parallel_for (M x : ms) { add((x.n == 1 ? x.a : x.b).s); " + writes.substr(writes.find("} "))).to_string());
		});

		test("counted_parallel_for_matches_the_serial_loop", [this]() {
			// parallel_for (int i = a; i < b; i++) visits the values the serial loop gives i: forward, backward, strided, <=, >=,
			// a step read from a variable, and none when the serial loop runs zero times
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				int n = 50; int stride = 3; int down = 7;
				array<int> out = []; array<int> serial = [];
				for (int k = 0; k < 64; k++) { out.push(-1); serial.push(-1); }
				int f(int i) { return i * i - 3 * i; }
				parallel_for (int i = 0; i < n; i++) { out[i] = f(i); }
				for (int i = 0; i < n; i++) { serial[i] = f(i); }
				parallel_for (int i = n; i > 40; i--) { out[i] = f(i) + 1; }
				for (int i = n; i > 40; i--) { serial[i] = f(i) + 1; }
				parallel_for (auto i = 1; i <= 61; i += stride) { out[i] = i; }
				for (auto i = 1; i <= 61; i += stride) { serial[i] = i; }
				parallel_for (int i = 63; i >= 0; i -= down) { out[i] = 2 * i; }
				for (int i = 63; i >= 0; i -= down) { serial[i] = 2 * i; }
				parallel_for (int i = 0; i <= 5; ++i) { out[i] = out[i] + 100; }
				for (int i = 0; i <= 5; ++i) { serial[i] = serial[i] + 100; }
				parallel_for (int i = 5; i < 5; i++) { out[i] = 0; }
				parallel_for (int i = 9; i < 2; i += stride) { out[i] = 0; }
				parallel_for (int i = 9; i < 2; i -= stride) { out[i] = 0; }
				return [to_json(out), to_json(serial)];
			)";
			check_matches_serial_at(e, src, {1, 4, 8});
			// the range is the sequence itself, never an index array: a loop the memory cap could never hold the indices of runs, and
			// a store past the written array raises the serial loop's first out-of-bounds text whichever end the sequence leaves by
			e->memory_cap(64 * 1024);
			const std::string bounds = R"(
				array<int> small = [0, 0, 0, 0];
				int ran = 0;
				parallel_for (int i = 0; i < 20000; i++) { int j = i; }
				string texts = "";
				try { parallel_for (int i = -2; i < 9; i++) { small[i] = i; } } catch (e) { texts += e + "|"; }
				try { parallel_for (int i = 0; i < 900; i += 3) { small[i] = i; } } catch (e) { texts += e + "|"; }
				try { parallel_for (int i = 6; i >= -30; i -= 3) { small[i] = i; } } catch (e) { texts += e; }
				texts;
			)";
			for (size_t workers : {size_t(1), size_t(8)}) {
				e->parallel_thread_count(workers);
				check_eq(std::string("Array index -2 out of bounds for array of size 4|Array index 6 out of bounds for array of size 4|"
				                     "Array index 6 out of bounds for array of size 4"), e->execute(bounds).as<std::string>(), std::to_string(workers) + " workers");
			}
		});

		test("counted_parallel_for_refuses_what_it_cannot_prove", [this]() {
			// Only one int variable stepped by a fixed amount toward a bound: every other shape is a load-time error, a step that
			// never ends the serial loop or overflows its last step is refused when the statement is reached, and the body may
			// not write the variable
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			const char* steps = "parallel_for: a counted loop must step its variable by a fixed amount toward a bound (write i++, i--, i += k or i -= k)";
			const char* compares = "parallel_for: a counted loop compares its variable with a bound (i < b, i <= b, i > b or i >= b)";
			const char* declares = "parallel_for: a counted loop declares one int variable (int i = a or auto i = a)";
			const char* toward = "parallel_for: a counted loop must step toward its bound (i < b and i <= b count up, i > b and i >= b count down)";
			struct refusal { const char* source; const char* text; };
			const refusal refusals[] = {
				{ "int n = 10; parallel_for (int i = 0; i < n; i *= 10) { }", steps },
				{ "int n = 10; parallel_for (int i = 0; i < n; i = i + 1) { }", steps },
				{ "int n = 10; int g(int x) { return x + 1; } parallel_for (int i = 0; i < n; i += g(1)) { }", steps },
				{ "int n = 10; int j = 0; parallel_for (int i = 0; j < n; i++) { }", compares },
				{ "int n = 10; parallel_for (int i = 0; ; i++) { }", compares },
				{ "int n = 10; parallel_for (int i = 0; i != n; i++) { }", compares },
				{ "int n = 10; parallel_for (int i = 0, j = 0; i < n; i++) { }", declares },
				{ "int n = 10; parallel_for (float i = 0; i < n; i++) { }", declares },
				{ "int n = 10; parallel_for (int i = 0; i < n; i--) { }", toward },
				{ "int n = 10; parallel_for (int i = n; i >= 0; i += 2) { }", toward },
				{ "int n = 10; parallel_for (int i = 0; i < n; i += -2) { }", toward },
				{ "int n = 10; parallel_for (int i = 0; i < n; i += 0) { }", "parallel_for: a counted loop's step must not be zero" },
				{ "int z = 0; parallel_for (int i = 0; i < 10; i += z) { }", "parallel_for: a counted loop's step of 0 never reaches its bound (the serial loop would not end)" },
				{ "int k = -2; parallel_for (int i = 0; i < 10; i += k) { }", "parallel_for: a counted loop's step of -2 never reaches its bound (the serial loop would not end)" },
				{ "parallel_for (int i = 9223372036854775800; i <= 9223372036854775807; i++) { }", "Integer overflow in '++'" },
				{ "parallel_for (int i = -9223372036854775807; i >= -9223372036854775807; i -= 5) { }", "Integer overflow in '-='" },
				{ "parallel_for (int i = 0; i < 4; i++) { int x = i; i += 1; x = i; }", "parallel_for: the body writes the counted loop's variable 'i' (the loop steps it; copy it into a local to change it) at 1:" },
				// a method of a captured object, of its base, of an element of a captured array, and one a sibling hands the variable on to
				{ "class Up { int k = 1; void bump(int& v) { v += 1; } void deep(int& v) { bump(v); } } class Upper : Up { int z = 2; } Up up; parallel_for (int i = 0; i < 4; i++) { up.bump(i); }", "the body writes the counted loop's variable 'i' (the loop steps it; copy it into a local to change it) at 1:" },
				{ "Up up; parallel_for (int i = 0; i < 4; i++) { up.deep(i); }", "the body writes the counted loop's variable 'i'" },
				{ "Upper upper; parallel_for (int i = 0; i < 4; i++) { upper.bump(i); }", "the body writes the counted loop's variable 'i'" },
				{ "array<Up> ups = [Up()]; parallel_for (int i = 0; i < 4; i++) { ups[0].bump(i); }", "the body writes the counted loop's variable 'i'" },
				{ "Up up; array<int> at = [0, 1, 2]; array<int> to = [0, 0, 0]; array<int> xs = [5, 6, 7]; parallel_for (int& x, int i : xs, at) { up.bump(i); to[i] = x; }", "body writes enclosing state 'to' at an index the body changes" },
				{ "float b = 3.5; parallel_for (int i = 0; i < b; i++) { }", "parallel_for: a counted loop's bound is float, not int" },
				{ "var b = 3.5; parallel_for (int i = 0; i < b; i++) { }", "parallel_for: a counted loop's bound is float, not int" },
			};
			for (const refusal& r : refusals) {
				const std::string got = error_of(e, r.source);
				check_true(got.find(r.text) != std::string::npos, std::string(r.source) + ": expected '" + r.text + "', got '" + got + "'");
			}
			// by value, by const T&, by a T& it only reads, and a copy the body made
			check_eq(std::string("[1, 6, 11, 16]"), e->execute("class Reads { int k = 1; int own(int v) { v += 1; return v; } int fixed(const int& v) { return v + k; } int peek(int& v) { return v; } void bump(int& v) { v += 1; } } Reads reads; array<int> got = [0, 0, 0, 0];"
			                                                   "parallel_for (int i = 0; i < 4; i++) { int j = i; reads.bump(j); got[i] = reads.own(i) + reads.fixed(i) + reads.peek(i) + j + i - 2; } return `${got}`;").as<std::string>());
		});

		test("captured_value_objects_read_through_fields_and_read_only_methods", [this]() {
			// A captured instance of a flat value class (nested ones and strings included) reads through its fields and through
			// methods that write no part of it; each worker reads its own view, so results match the serial loop
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				class Vec3 {
					float x = 0.0; float y = 0.0; float z = 0.0;
					Vec3() {}
					Vec3(float a, float b, float c) { x = a; y = b; z = c; }
					float dot(Vec3 o) { return x * o.x + y * o.y + z * o.z; }
					float len2() { return x * x + y * y + z * z; }
					float len2_twice() { return len2() * 2.0; }
				}
				class Ray { Vec3 origin; Vec3 dir; string tag = "ray"; array<int> weights = [1, 2, 3]; }
				Vec3 cam = Vec3(1.0, 2.0, 3.0);
				Ray ray; ray.origin = Vec3(0.5, 0.25, 0.125); ray.dir = Vec3(0.0, 1.0, 0.0);
				shared_ptr<Vec3> light = new Vec3(4.0, 5.0, 6.0);
				array<float> out = []; array<float> serial = [];
				for (int i = 0; i < 200; i++) { out.push(0.0); serial.push(0.0); }
				float shade(int i) {
					Vec3 p = Vec3(i * 0.5, i * 0.25, 1.0);
					return cam.dot(p) + cam.len2_twice() + ray.origin.y * i + ray.dir.len2() + ray.tag.size() + ray.weights[i % 3] + light.dot(p) + light.z;
				}
				parallel_for (int i = 0; i < 200; i++) { out[i] = shade(i); }
				for (int i = 0; i < 200; i++) { serial[i] = shade(i); }
				return [to_json(out), to_json(serial)];
			)";
			check_matches_serial_at(e, src, {1, 4, 8});
			check_eq((int)detail::parallel_capture_kind::object, (int)capture_kind(e, "cam"));
			check_eq((int)detail::parallel_capture_kind::object, (int)capture_kind(e, "ray"));
			check_eq((int)detail::parallel_capture_kind::object, (int)capture_kind(e, "light"));
			check_eq(std::string("1 2 3"), e->execute("return `${cam.x:.0f} ${cam.y:.0f} ${cam.z:.0f}`;").as<std::string>());   // never written
		});

		test("captured_objects_refuse_writes_and_aliases", [this]() {
			// A captured object is read-only: a field store, a method that writes its object and a container mutator on a field
			// are refused; a captured handle reads through members only; and no element may reach a captured object, since its
			// lane may write it while every worker reads its own view
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			const std::string prelude = R"(
				class C { int n = 0; array<int> seen = []; int bump() { n++; return n; } int peek() { return n; } void grow() { seen.push(n); } int by_default(int again = bump()) { return again == 9 ? by_default() : n; } }
				class Holder { C inner; int touch() { inner.bump(); return 0; } }
				class Bad { shared_ptr<C> link; }
				C c; Holder holder; Bad bad; bad.link = new C();
				shared_ptr<C> h = new C();
				array<shared_ptr<C>> hs = [new C(), h, new C()];
				array<int> idx = [0, 1, 2, 3]; array<int> out = [0, 0, 0, 0];
			)";
			struct refusal { const char* body; const char* text; };
			const refusal refusals[] = {
				{ "parallel_for (int i : idx) { out[i] = c.bump(); }", "parallel_for: method 'bump' of 'C' writes its object, and captured 'c' is read-only (write a local copy, or the element) at 9:" },
				{ "parallel_for (int i : idx) { out[i] = c.by_default(9); }", "parallel_for: method 'by_default' of 'C' writes its object, and captured 'c' is read-only" },
				{ "parallel_for (int i : idx) { c.grow(); }", "parallel_for: method 'grow' of 'C' writes its object, and captured 'c' is read-only" },
				{ "parallel_for (int i : idx) { out[i] = holder.touch(); }", "parallel_for: method 'touch' of 'Holder' writes its object, and captured 'holder' is read-only" },
				{ "parallel_for (int i : idx) { out[i] = holder.inner.bump(); }", "parallel_for: method 'bump' of 'C' writes its object, and captured 'holder' is read-only" },
				{ "parallel_for (int i : idx) { c.n = i; }", "parallel_for: member store reaches captured state 'c' (captured reads are read-only) at 9:" },
				{ "parallel_for (int i : idx) { c.seen.push(i); }", "parallel_for: method 'push' may mutate captured state 'c' at 9:" },
				{ "parallel_for (int i : idx) { for (auto& v : c.seen) { v += 1; } }", "parallel_for: cannot iterate captured state 'c' by reference in a parallel body (captured reads are read-only) at 9:" },
				{ "parallel_for (int i : idx) { auto& r = c.n; out[i] = r; }", "parallel_for: reference declaration would alias enclosing state 'c' (captured reads are read-only: a const reference reads it, and a loop that walks an array by reference writes its elements) at 9:" },
				{ "parallel_for (int i : idx) { out[i] = bad.link.n; }", "parallel_for: captured name 'bad' is not value-semantic (an object holding a handle, a function, a var field or a C++ object)" },
				{ "parallel_for (int i : idx) { shared_ptr<C> mine = h; out[i] = mine.n; }", "parallel_for: captured handle 'h' is read through its members and methods only (a worker reads its own view of the object) at 9:" },
				{ "parallel_for (auto& e : hs) { e.n = h.peek() + 1; }", "parallel_for: element 1 reaches the object captured as 'h' (a captured object is read-only, and an element's lane may write it)" },
			};
			for (const refusal& r : refusals) {
				const std::string got = error_of(e, prelude + r.body);
				check_true(got.rfind(r.text, 0) == 0, std::string(r.body) + ": expected '" + r.text + "', got '" + got + "'");
			}
			check_eq(std::string("[1,1,1,1]"), e->execute(prelude + "parallel_for (int i : idx) { out[i] = h.peek() + c.peek() + holder.inner.peek() + 1; } return to_json(out);").as<std::string>());
		});

		// A reduction's x takes its input's elements as a loop variable does: out[x] is one element's alone, the input is no target, and no captured name
		// reaches an element's object; a transform's element likewise
		test("a_reduction_writes_out_x_for_one_element_alone_and_reads_no_element_by_a_captured_name", [this]() {
			const std::string prelude = R"(
				class C { int n = 1; string s = "a text longer than the small buffer"; } class E { C c; }
				array<int> once; array<int> four; array<int> out; array<int> few = [0, 0, 0]; array<C> cs; array<E> es; array<shared_ptr<E>> hs; map<int, int> m; int number = 0; array<int> joins; array<array<int>> rows;
				for (int i = 0; i < 600; ++i) { once.push(i * 7 % 600); four.push(i % 4); out.push(0); cs.push(C()); es.push(E()); hs.push(new E()); } rows.push(four); rows.push(once);
				var plain = []; var loose = []; for (int i = 0; i < 600; ++i) { plain.push(E()); loose.push(hs[i]); } E& first = plain[3];   // of any type
				array<int>& again = once; array<int>& row = rows[1]; shared_ptr<E> q = hs[3]; C& part = hs[3].c; int& num = hs[3].c.n; shared_ptr<E> far = new E(); C& inside = es[3].c;
				string shown() { string s = `${out} ${once} ${few} ${m} ${number} ${row}`; for (const C& c : cs) { s += ` ${c.n} ${c.s.size()}`; } for (auto& h : hs) { s += ` ${h.c.n}`; } for (const E& e : es) { s += ` ${e.c.n}`; } for (const E& e : plain) { s += ` ${e.c.n}`; } return s; }
				int join(int a, int b) { return a + b; }
				int plain_fold(array<int>& from, array<int>& to) { int a = 0; for (int x : from) { to[x] += x; a += x; } return a; }
				int fold(array<int>& from, array<int>& to) { return parallel_reduce(from, 0, (int a, int x) => { to[x] += x; return a + x; }, join); }
			)";
			struct row { const char* input; const char* type; const char* step; const char* text = ""; };   // text: the refusal, none where the plain loop's result is right
			const row reduces[] = {
				{"once", "int", "out[x] = x + 1; return a + x;"}, {"once", "int", "out[x] += x; return a + out[x];"}, {"once", "int", "C made = C(); made.n = x; cs[x] = made; return a + 1;"},
				{"once", "int", "auto p = make_shared<E>(); p.c.n = x; hs[x] = p; return a + 1;"}, {"once", "int", "return a + once[x] + once.size() + again[0];"}, {"once", "int", "few[x] = 1; return a;"},
				{"rows[1]", "int", "out[x] = row[0]; return a + 1;"}, {"hs", "shared_ptr<E>", "x.c.n += 5; return a + x.c.n + far.c.n;"}, {"es", "E", "x.c.n += 5; return a + x.c.n + inside.n;"}, {"plain", "E", "x.c.n += 5; return a + x.c.n + first.c.n;"},
				{"four", "int", "out[x] += 1; return a + 1;", "elements 0 and 4 write 'out' at the same index 0"}, {"four", "int", "cs[x] = C(); return a + 1;", "elements 0 and 4 write 'cs' at the same index 0"},
				{"once", "int", "once[x] = 5; return a + 1;", "array 'once' is walked by 'x' and written at "}, {"once", "int", "again[x] = 5; return a + 1;", "array 'again' is walked by 'x' and written at "},
				{"again", "int", "once[x] = 5; return a + 1;", "array 'once' is walked by 'x' and written at "}, {"rows[1]", "int", "row[x] = 5; return a + 1;", "array 'row' is walked by 'x' and written at "},
				{"once", "int", "out[a] = x; return a + 1;", "body writes enclosing state 'out' at an index the body changes at "}, {"once", "int", "x = 0; out[x] = 1; return a;", "body writes enclosing state 'out' at an index the body changes at "},
				{"once", "int", "out[x + 1] = 1; return a;", "body writes enclosing state 'out' at "}, {"once", "int", "out[x % 2] = 1; return a;", "body writes enclosing state 'out' at "},
				{"once", "int", "int y = x; out[y] = 1; return a;", "body writes enclosing state 'out' at "}, {"once", "int", "number += 1; return a;", "body writes enclosing state 'number' at "},
				{"once", "int", "m[x] = 1; return a;", "captured name 'm' is written at an index but is not an array"}, {"hs", "shared_ptr<E>", "x.c.n += 5; return a + q.c.n;", "input element 3 reaches the object captured as 'q'"},
				{"hs", "shared_ptr<E>", "x.c.n += 5; return a + part.n;", "input element 3 reaches the object captured as 'part'"}, {"hs", "shared_ptr<E>", "x.c.n += 5; return a + num;", "input element 3 holds what 'num' names at "},
				{"hs", "shared_ptr<E>", "return a + x.c.n + q.c.n;", "input element 3 reaches the object captured as 'q'"}, {"loose", "shared_ptr<E>", "x.c.n += 5; return a + q.c.n;", "input element 3 reaches the object captured as 'q'"},
			};
			const row transforms[] = {
				{"hs", "shared_ptr<E>", "x.c.n += 5; return x.c.n + far.c.n;"}, {"es", "E", "x.c.n += 5; return x.c.n + inside.n;"}, {"once", "int", "return once[x] + again[0];"}, {"plain", "E", "x.c.n += 5; return x.c.n + first.c.n;"},
				{"loose", "shared_ptr<E>", "x.c.n += 5; return q.c.n;", "element 3 reaches the object captured as 'q'"},
				{"hs", "shared_ptr<E>", "x.c.n += 5; return q.c.n;", "element 3 reaches the object captured as 'q'"}, {"hs", "shared_ptr<E>", "x.c.n += 5; return part.n;", "element 3 reaches the object captured as 'part'"},
				{"hs", "shared_ptr<E>", "return x.c.n + q.c.n;", "element 3 reaches the object captured as 'q'"}, {"once", "int", "out[x] = 1; return x;", "body writes enclosing state 'out' at "},
			};
			std::string wrong;   // every row that fails, not the first
			const auto same = [&wrong](const std::string& expected, const std::string& got, const std::string& row) { if (expected != got) { wrong += "\n" + row + ": expected " + expected.substr(0, 160) + ", got " + got.substr(0, 160); } };
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				const auto ran = [&](const std::string& code) {   // the result, or the error, with all the program holds after it
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					e->execute(prelude);
					return e->execute("{ string got = \"\"; try { " + code + " } catch (err) { got = `${err}`; } return got + \"|\" + shown(); }").to_string();
				};
				const std::string untouched = ran("");
				const auto told = [&](const std::string& prefix, const row& r, const std::string& plain, const std::string& region) {
					const std::string got = ran(region), name = std::to_string(workers) + " workers: " + prefix + r.input + ": " + r.step;
					if (!*r.text) { same(ran(plain), got, name); return; }
					const std::string expected = prefix + ": " + r.text;
					same(expected, got.substr(0, expected.size()), name);
					same(untouched, got.substr(std::min(got.find('|'), got.size())), name + ", what the program holds");
				};
				for (const row& r : reduces) {
					const std::string step = std::string("(int a, ") + r.type + " x) => { " + r.step + " }";
					told("parallel_reduce", r, "auto step = " + step + "; int a = 0; for (auto& x : " + r.input + ") { a = step(a, x); } got = `${a}`;", std::string("got = `${parallel_reduce(") + r.input + ", 0, " + step + ", join)}`;");
				}
				for (const row& r : transforms) {
					const std::string fn = std::string("(") + r.type + " x) => { " + r.step + " }";
					told("parallel_transform", r, "auto fn = " + fn + "; array<int> all; for (auto& x : " + r.input + ") { all.push(fn(x)); } got = `${all}`;", std::string("got = `${parallel_transform(") + r.input + ", " + fn + ")}`;");
				}
				same(ran("for (int i : once) { E x = plain[i]; x.c.n += 5; out[i] = x.c.n + first.c.n; }"), ran("parallel_for (E x, int i : plain, once) { x.c.n += 5; out[i] = x.c.n + first.c.n; }"), "a loop by value over an array of any type");
				same(ran("got = `${plain_fold(once, out)}`;"), ran("got = `${fold(once, out)}`;"), "a reduction in a function");
				const std::string twice = ran("got = `${fold(four, out)}`;"), one = ran("got = `${fold(once, once)}`;");
				const std::string at_one = "parallel_reduce: elements 0 and 4 write 'to' at the same index 0", its_input = "parallel_reduce: array 'to' is walked by 'x' and written at ";
				same(at_one, twice.substr(0, at_one.size()), "a repeated index in a function");
				same(its_input, one.substr(0, its_input.size()), "the input in a function");
				// combine runs on the calling thread, chunk by chunk, and may write
				same("179700 7 true", ran("int all = parallel_reduce(once, 0, (int a, int x) => a + x, (int a, int b) => { joins.push(a); out[0] = 7; return a + b; }); got = `${all} ${out[0]} ${joins.size() > 0}`;").substr(0, 13), "combine writes");
			}
			check_eq(std::string(), wrong);
		});

		// A weak handle leads a lane to its object as a shared one does, so no captured name may reach it either, whatever the body does with it
		test("an_object_a_weak_handle_element_names_is_not_read_through_a_captured_name", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; } class C { K k; int n = 0; }
				array<shared_ptr<C>> hs; array<weak_ptr<C>> ws; array<weak_ptr<C>> taken; array<int> idx; array<int> out; map<K, int> by;
				for (int i = 0; i < 8; ++i) { hs.push(new C()); hs[i].k.a = i; ws.push(hs[i]); taken.push(hs[i]); idx.push(i); out.push(0); by[hs[i].k] = i; }
				K& r = hs[3].k; int& a = hs[3].k.a; shared_ptr<C> q = hs[3]; shared_ptr<C> far = new C(); K& apart = far.k;
				string shown() { string s = `${out}`; for (auto& h : hs) { s += ` ${h.k.a} ${h.n}`; } for (auto& w : taken) { s += w.lock() == null ? " gone" : " there"; } return s; }
			)";
			const std::string whole = "parallel_for: element 3 reaches the object captured as '", part = "parallel_for: element 3 holds what 'a' names at ", key = "Read of an array the parallel loop writes (a body reads only its own element of it)";
			const std::vector<std::pair<std::string, std::string>> refused {
				{"p.k.a += 100; out[i] = r.a;", whole + "r'"}, {"p.k.a += 100; out[i] = q.k.a;", whole + "q'"}, {"p.k.a += 100; out[i] = a;", part}, {"out[i] = p.n + r.a;", whole + "r'"}, {"out[i] = p.n + q.n;", whole + "q'"},
				{"p.k.a += 100; for (const auto& [k, v] : by) { out[i] += k.a; }", key},
			};
			const std::vector<std::string> runs { "p.k.a += 100; out[i] = far.k.a + apart.a;", "p.k.a += 100; out[i] = by[p.k] + by.size();", "p.n = i; out[i] = p.k.a;" };
			std::string wrong;   // every row that fails, not the first
			const auto same = [&wrong](const std::string& expected, const std::string& got, const std::string& row) { if (expected != got) { wrong += "\n" + row + ": expected " + expected.substr(0, 160) + ", got " + got.substr(0, 160); } };
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				const auto ran = [&](const std::string& code) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					e->execute(prelude);
					std::string result;
					try { e->execute(code); } catch (const std::exception& ex) { result = std::string(ex.what()) + "|"; }
					return result + e->execute("shown()").to_string();
				};
				const std::string untouched = ran("");
				for (const char* head : {"weak_ptr<C>& w, int i : ws, idx) { auto p = w.lock(); ", "const weak_ptr<C>& w, int i : ws, idx) { auto p = w.lock(); ", "shared_ptr<C>& p, int i : hs, idx) { "}) {
					for (const auto& [body, text] : refused) {
						const std::string got = ran("parallel_for (" + std::string(head) + body + " }");
						same(text, got.substr(0, text.size()), head + body);
						if (text != key) { same(untouched, got.substr(got.rfind('|') + 1), head + body + ", what the program holds"); }
					}
					for (const std::string& body : runs) { same(ran("for (int i : idx) { shared_ptr<C> p = hs[i]; " + body + " }"), ran("parallel_for (" + std::string(head) + body + " }"), std::to_string(workers) + " workers: " + head + body); }
				}
				// a store out[i] = p replaces the weak handle and leaves the object it named
				const std::string stores = "shared_ptr<C> made = new C(); taken[i] = made; out[i] = r.a; }";
				same(ran("for (int i : idx) { " + stores), ran("parallel_for (int i : idx) { " + stores), std::to_string(workers) + " workers: a weak handle replaced");
				for (const auto& [text, call] : {std::pair{"parallel_reduce: input element 3 reaches the object captured as 'q'", "auto all = parallel_reduce(ws, 0, (int t, weak_ptr<C> w) => { auto p = w.lock(); p.n += 5; return t + q.n; }, (int t, int u) => t + u);"},
				                                 std::pair{"parallel_transform: element 3 reaches the object captured as 'q'", "auto all = parallel_transform(ws, (weak_ptr<C> w) => { auto p = w.lock(); p.n += 5; return q.n; });"},
				                                 std::pair{"parallel_transform: element 3 reaches the object captured as 'q'", "auto all = parallel_transform(hs, (shared_ptr<C> p) => { p.n += 5; return q.n; });"}}) {
					same(text, ran(call).substr(0, std::string(text).size()), call);
				}
			}
			check_eq(std::string(), wrong);
		});

		// An array a captured object holds, at any depth, is only read: every way to write one is refused and leaves it as it was, and every way to read one
		// reads what a plain loop does. A Debug build also compares what the lanes only read at the fork and at the join
		test("no_write_reaches_an_array_inside_a_captured_object_and_every_read_does", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			e->execute(R"(
class Cell { float h = 1.0; float kept = 0.0; Cell() {} Cell(float a) { h = a; } void grow() { h += 1.0; } void deep() { grow(); } float cached() { if (kept == 0.0) { kept = h * 3.0; } return kept; } Cell& self() { return this; } }
class Row { array<Cell> cells; array<float> bits; Row() { for (int i = 0; i < 6; ++i) { cells.push(Cell(i)); bits.push(i); } }
	Cell& at(int i) { return cells[i]; } float& bit(int i) { return bits[i]; } void reset() { cells[0].h = 9.0; } void more() { bits.push(1.0); } }
class Field { array<Row> rows; Row own; Field() { for (int i = 0; i < 4; ++i) { rows.push(Row()); } } void reset() { rows[1].cells[0].h = 9.0; } }
class Tree { float x = 1.0; string name = "a name longer than the small buffer"; float height() { return x; } float outer() { return height() * 2.0; } }
class Pine : Tree { float height() override { x += 1.0; return x; } }
class Wood { array<Tree> trees; Wood() { trees.push(Tree()); trees.push(Pine()); } }
void write_it(Cell& c) { c.h = 5.0; } void write_number(float& f) { f = 5.0; } void write_all(array<Cell>& cs) { cs[0].h = 5.0; }
float total(const array<Cell>& cs) { float t = 0.0; for (const Cell& c : cs) { t += c.h; } return t; }
float one(const Cell& c) { return c.h * 2.0; }
float sum(const array<float>& fs) { float t = 0.0; for (float f : fs) { t += f; } return t; }
float tall(const Tree& t) { return t.height(); }
array<Cell> top = Row().cells; array<float> nums = [1.0, 2.0, 3.0]; Row row; array<Row> rows; Field field; array<Field> fields; map<string, Row> named; shared_ptr<Field> held = make_shared<Field>(); Wood wood; array<Wood> woods;
for (int i = 0; i < 4; ++i) { rows.push(Row()); fields.push(Field()); woods.push(Wood()); }
named["a"] = Row();
array<float> out; array<int> idx; for (int i = 0; i < 32; ++i) { out.push(0.0); idx.push(i); }
string all() { return `${to_json(top)}${to_json(nums)}${to_json(row)}${to_json(rows)}${to_json(field)}${to_json(fields)}${to_json(named)}${to_json(held->rows)}${to_json(wood)}${to_json(woods)}`; }
)");
			const std::vector<std::string> objects = { "top", "row.cells", "rows[2].cells", "field.rows[2].cells", "field.own.cells", "fields[1].rows[2].cells", "named[\"a\"].cells", "held->rows[1].cells" };
			const std::vector<std::string> numbers = { "nums", "row.bits", "rows[2].bits", "field.rows[2].bits", "field.own.bits", "fields[1].rows[2].bits", "named[\"a\"].bits", "held->rows[1].bits" };
			const std::vector<std::string> object_writes = {
				"@[3].h = 2.0;", "@[3].h += 1.0;", "@[3].h++;", "@[3].grow();", "@[3].deep();", "o = @[3].cached();", "write_it(@[3]);", "Cell& c = @[3]; c.h = 2.0;", "@[3] = Cell(2.0);",
				"@[3].self().h = 2.0;", "@[3].self().grow();", "@.push(Cell(2.0));", "@.pop();", "@.clear();", "@.erase(0);", "@.reverse();", "@.insert(0, Cell(1.0));", "@.first().h = 2.0;",
				"@.last().grow();", "for (Cell& c : @) { c.h = 2.0; }", "write_all(@);", "array<Cell>& cs = @; cs[0].h = 2.0;", "@ = [Cell()];", "float& f = @[3].h; f = 2.0;", "write_number(@[3].h);"
			};
			const std::vector<std::string> number_writes = {
				"@[0] = 2.0;", "@[0] += 2.0;", "@[0]++;", "float& f = @[0]; f = 2.0;", "write_number(@[0]);", "@.push(1.0);", "@.clear();", "@.pop();", "@.reverse();", "@.sort();",
				"for (float& f : @) { f = 2.0; }", "array<float>& fs = @; fs[0] = 2.0;", "@.erase(0);", "@.resize(2);"
			};
			const std::vector<std::string> object_reads = {
				"o = @[3].h;", "o = @[i % 6].kept + @.size();", "const Cell& c = @[3]; o = c.h;", "Cell c = @[3]; c.grow(); o = c.h;", "for (const Cell& c : @) { o += c.h; }",
				"array<Cell> own = @; own.push(Cell(7.0)); own[0].h = 3.0; o = own[0].h + own.size();", "o = @.first().h + @.last().h;", "o = total(@);", "o = one(@[2]);"
			};
			const std::vector<std::string> number_reads = {
				"o = @[1];", "o += @[i % 3] + @.size();", "for (float f : @) { o += f; }", "array<float> own = @; own.push(7.0); own[0] = 3.0; o = own[0] + own.size();", "const float& f = @[1]; o = f;",
				"o = @.first() + @.last();", "o = sum(@);"
			};
			std::vector<std::string> writes = {
				"row.at(1).h = 2.0;", "row.bit(1) = 2.0;", "rows[1].at(1).grow();", "rows[1].reset();", "row.more();", "field.reset();", "fields[1].reset();", "field.rows[1].reset();", "held->reset();",
				"o = wood.trees[1].height();", "o = woods[2].trees[1].height();", "o = wood.trees[1].outer();", "o = tall(woods[2].trees[1]);", "for (const Tree& t : wood.trees) { o += t.height(); }"
			};
			std::vector<std::string> reads = {
				"o = row.at(1).h;", "o = rows[1].bit(2);", "Row r = rows[2]; r.more(); r.reset(); o = r.bits.size() + r.cells[0].h;", "Field f = fields[1]; f.reset(); o = f.rows[1].cells[0].h;",
				"Field f = field; f.rows[0].cells.clear(); o = f.rows[0].cells.size();", "o = woods[1].trees[0].x + wood.trees[1].x;"
			};
			const auto spell = [](std::vector<std::string>& bodies, const std::vector<std::string>& arrays, const std::vector<std::string>& forms) {
				for (const std::string& array : arrays) {
					for (std::string form : forms) {
						for (size_t at = form.find('@'); at != std::string::npos; at = form.find('@', at + array.size())) { form.replace(at, 1, array); }
						bodies.push_back(std::move(form));
					}
				}
			};
			spell(writes, objects, object_writes);
			spell(writes, numbers, number_writes);
			spell(reads, objects, object_reads);
			spell(reads, numbers, number_reads);
			const std::string before = e->execute("all()").as_string();
			const std::string lanes = "parallel_for (float& o, int i : out, idx) { ";
			for (const std::string& body : writes) {
				const std::string got = error_of(e, lanes + body + " }");
				check_true(got.rfind("parallel_for: ", 0) == 0 && (got.find("read-only") != std::string::npos || got.find("may mutate captured state") != std::string::npos ||
				                                                    got.find("writes enclosing state") != std::string::npos), body + ": '" + got + "'");
			}
			check_eq(before, e->execute("all()").as_string(), "after the refused writes");
			for (const std::string& body : reads) {
				e->execute("for (int i = 0; i < 32; ++i) { out[i] = 0.0; } for (int i = 0; i < 32; ++i) { float& o = out[i]; " + body + " }");
				const std::string plain = e->execute("to_json(out)").as_string();
				e->execute("for (int i = 0; i < 32; ++i) { out[i] = 0.0; } " + lanes + body + " }");
				check_eq(plain, e->execute("to_json(out)").as_string(), body);
			}
			check_eq(before, e->execute("all()").as_string(), "after the reads");
		});

		// A captured object's arrays of numbers and of inline elements are the program's own while a region runs. What a body keeps of them is a copy, the next
		// region reads what the program changed since, and a region that ends by an error leaves the arrays the program's again
		test("what_a_region_reads_of_a_captured_objects_arrays_outlives_no_region", [this]() {
			const std::string program = R"JAI(using math::vec3;
class Cell { float h = 1.0; int n = 0; Cell() {} Cell(float a) { h = a; n = int(a) * 3; } }
class Strip {
	array<float> bits; array<int> marks; array<bool> flags; array<Cell> cells; array<vec3> points; array<string> names; string name = "a name longer than the small buffer";
	Strip() {}
	Strip(int count) { for (int i = 0; i < count; ++i) { bits.push(i * 0.5); marks.push(i); flags.push(i % 2 == 0); cells.push(Cell(i)); points.push(vec3(i, 1.0, 2.0)); names.push(`strip number ${i} of them all`); } }
	float sum() { float t = 0.0; for (float b : bits) { t += b; } for (int m : marks) { t += m; } for (bool f : flags) { t += f ? 1.0 : 0.0; } for (const Cell& c : cells) { t += c.h + c.n; } for (const vec3& p : points) { t += p.x + p.y; } return t; }
	Cell& at(int i) { return cells[i]; }
	void grow() { bits.push(7.0); marks.push(7); cells.push(Cell(7.0)); points.push(vec3(7.0, 7.0, 7.0)); bits[0] += 1.0; cells[0].h += 1.0; points[0].x += 1.0; }
}
class Field {
	array<Strip> strips; map<string, Strip> named; array<array<int>> deep = [[1, 2], [3, 4, 5]]; Strip own = Strip(3); array<Cell> row = [Cell(4.0), Cell(5.0)];
	Field() { for (int i = 0; i < 4; ++i) { strips.push(Strip(i + 3)); } named["a"] = Strip(5); }
	float sum() { float t = own.sum() + named["a"].sum(); for (const Strip& s : strips) { t += s.sum(); } for (const auto& d : deep) { for (int v : d) { t += v; } } for (const Cell& c : row) { t += c.h; } return t; }
	Strip& strip(int i) { return strips[i % strips.size()]; }
}
class Kept { int id = 0; float got = 0.0; Strip strip; Field whole; array<Cell> cells; array<float> bits; Kept() {} Kept(int i) { id = i; } }
Field field; array<Field> fields = [Field(), Field()]; array<Kept> kept;
void reset() { kept.clear(); for (int i = 0; i < 12; ++i) { kept.push(Kept(i)); } }
void change(int round) {
	if (round == 0) { field.strips[1].bits.push(9.0); field.strips[1].points[0].y = 6.0; field.row[1].h = 40.0; }
	if (round == 1) { field.strips[0].cells[2].h = 50.0; field.deep[1].clear(); field.strips.push(Strip(3)); fields[1].own.marks[0] = 12; }
	if (round == 2) { field.strips[2] = Strip(4); field.own.cells.clear(); field.named["a"].cells.push(Cell(8.0)); }
	if (round == 3) { for (int i = 0; i < 200; ++i) { field.own.bits.push(i); field.own.cells.push(Cell(i)); } fields[1] = field; }
}
class Last { static Strip strip = Strip(2); static array<Cell> cells = []; }
string held() { return to_json(field) + to_json(fields) + to_json(Last::strip) + to_json(Last::cells); }
)JAI";
			static const char* const bodies[] = {
				"k.got = field.sum();",
				"k.strip = field.strips[k.id % 4];",
				"k.strip = field.strips[k.id % 4]; k.strip.grow(); k.got = k.strip.sum();",
				"k.whole = field; k.whole.strips[1].grow(); k.got = k.whole.sum();",
				"k.whole = fields[1]; k.whole.own.bits.clear(); k.whole.own.cells.push(Cell(3.0)); k.got = k.whole.sum();",
				"k.cells = field.strips[1].cells; k.cells[0].h = 99.0; k.cells.push(Cell(2.0)); k.got = k.cells.size();",
				"k.bits = field.named[\"a\"].bits; k.bits[0] = 99.0; k.bits.push(1.0); k.got = k.bits.size();",
				"k.bits = field.own.bits; k.bits.sort(); k.got = k.bits.size() > 0 ? k.bits.first() : 0.0;",
				"k.strip.points = field.strips[1].points; k.strip.points[0].x = 9.0; k.strip.points.push(vec3(1.0, 1.0, 1.0)); k.got = k.strip.points.size();",
				"vec3 p = field.strips[1].points[0]; p.z += 1.0; const vec3& q = field.strips[k.id % 3].points[1]; k.got = p.z + q.x;",
				"var any = field.strips[2].marks; k.got = field.strip(k.id).sum() + any.size();",
				"Field own = field; own.strips[0].bits.clear(); own.strips[0].cells[1].h = 3.0; k.got = own.sum();",
				"Strip own = fields[1].strips[0]; own.grow(); k.strip = own;",
				"array<Cell> own = field.row; own.reverse(); k.got = own[0].h; k.cells = own;",
				"const Strip& s = field.strips[k.id % 3]; k.got = s.sum() + s.bits.size() + s.cells.last().h;",
				"for (const Strip& s : field.strips) { k.got += s.sum(); if (s.flags[0]) { k.got += 1.0; } }",
				"for (const auto& [name, s] : field.named) { k.got += s.sum() + name.size(); }",
				"for (Cell c : field.row) { c.h += 1.0; k.got += c.h; k.cells.push(c); }",
				"k.got = field.strips[1].cells == fields[0].strips[1].cells ? 1.0 : 2.0;",
				"k.got = field.strips[1].bits.index_of(1.0) + field.own.marks.size();",
				"Cell c = field.strips[1].at(1); c.h += 5.0; k.got = c.h; k.cells.push(field.strips[1].cells[1]);",
				"var any = field.row[0]; any.h += 1.0; k.got = any.h;",
				"var v = field.strips[1].bits; v.push(3.0); k.got = v.size();",
				"k.got = `${field.strips[1].bits.join(\",\")}${field.strips[1].marks.join(\",\")}`.size();"
			};
			static const std::pair<const char*, const char*> ends[] = {   // a body, and how what the region ends with begins
				{ "Last::strip = field.strips[0];", "parallel_for: body writes enclosing state 'Last::strip'" },
				{ "Last::cells = field.strips[0].cells;", "parallel_for: body writes enclosing state 'Last::cells'" },
				{ "if (k.id == 5) { throw field.strips[1]; } k.strip = field.strips[2];", "Strip{" },
				{ "if (k.id == 0) { throw field.strips[1].cells; }", "[Cell{" },
				{ "if (k.id == 0) { throw \"stop\"; } for (int i = 0; i < 200; ++i) { k.got += field.sum(); k.strip = field.strips[i % 4]; }", "stop" },
				{ "k.got = field.strips[1].bits[k.id * 10];", "Array index 10 out of bounds" },
				{ "try { throw field.strips[1]; } catch (e) { k.strip = field.strips[0]; k.got = k.strip.sum(); }", "ran" }
			};
			for (const size_t workers : { size_t{1}, size_t{4} }) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				e->execute(program);
				const std::string at = " (" + std::to_string(workers) + " workers)";
				for (const std::string body : bodies) {
					check_eq(std::string(), e->execute("using math::vec3; field = Field(); fields = [Field(), Field()]; string wrong = \"\"; for (int round = 0; round < 5; ++round) { reset(); for (Kept& k : kept) { " + body +
					         " } string plain = to_json(kept); string before = held(); reset(); parallel_for (Kept& k : kept) { " + body +
					         " } if (plain != to_json(kept)) { wrong += `round ${round} differs;`; } if (before != held()) { wrong += `round ${round} changed the program;`; } change(round); } wrong").as_string(), body + at);
				}
				for (const auto& [body, begins] : ends) {
					const std::string said = e->execute("reset(); string before = held(); string said = \"ran\"; try { parallel_for (Kept& k : kept) { " + std::string(body) +
					                                    " } } catch (e) { said = `${e}`; } before == held() ? said : \"changed the program\"").as_string();
					check_true(said.rfind(begins, 0) == 0, std::string(body) + at + ": '" + said + "'");
					check_true(e->execute("field.strips[1].cells[0].h += 1.0; field.strips[1].bits.push(1.0); field.row.push(Cell(3.0)); float plain = field.sum(); bool same = true;"
					                      "reset(); parallel_for (Kept& k : kept) { k.got = field.sum(); } for (const Kept& k : kept) { same = same && k.got == plain; } same").as_bool(), std::string("after ") + body + at);
				}
			}
		});

		test("a_captured_container_answers_alike_empty_and_filled", [this]() {
			// What stands where a method is called decides, so a body runs on however often its containers empty and its handles are reset:
			// where nothing stands nothing runs, as in the serial loop
			const std::string prelude = R"(
				class Gate { float open = 1.0; array<int> ids = [4]; float meet(float x) { return x + open; } }
				class Hoop : Gate { float meet(float x) override { return x * 2.0; } }
				class Yard {
					array<Gate> gates; array<array<Gate>> rows; map<string, Gate> named;
					float each(float x) { for (const auto& g : gates) { x = g.meet(x); } return x; }
				}
				array<Gate> A; array<array<Gate>> N; map<int, Gate> M; array<var> V; Yard Y;
				shared_ptr<Gate> H; shared_ptr<Yard> HY;
				void drain() { A = []; N = []; M.clear(); V = []; Y = Yard(); H = null; HY = null; }
				void fill() {
					drain();
					A = [Gate(), Hoop()]; N = [[Gate()], [], [Hoop()]]; M[0] = Gate(); M[7] = Hoop(); V = [Gate(), Hoop()];
					Y.gates = [Gate(), Hoop()]; Y.rows = [[Hoop()], [Gate()]]; Y.named["a"] = Gate();
					H = make_shared<Gate>(); HY = make_shared<Yard>(); HY.gates = [Gate(), Hoop()];
				}
				float each(const array<Gate>& gs, float x) { for (const Gate& g : gs) { x = g.meet(x); } return x; }
				float any(const auto& gs, float x) { for (int k = 0; k < gs.size(); ++k) { x = gs[k].meet(x) + gs[k].open; } return x; }
				array<float> out; array<string> got; array<string> want;
				void both(var region, var serial) {
					for (int round = 0; round < 5; ++round) {
						if (round == 1) { N = [[]]; Y.rows = [[]]; HY = make_shared<Yard>(); } else if (round % 2 == 0) { drain(); } else { fill(); }
						out = [1.0, 2.0, 3.0]; region(); got.push(to_json(out));
						out = [1.0, 2.0, 3.0]; serial(); want.push(to_json(out));
					}
				}
			)";
			const char* const bodies[] = {
				"for (int k = 0; k < A.size(); ++k) { o = A[k].meet(o) + A[k].open + A[k].ids[0] + A[k].ids.size(); }",
				"for (const Gate& g : A) { o = g.meet(o) + g.open; }",
				"o = each(A, o);",
				"o = any(A, o);",
				"for (int i = 0; i < N.size(); ++i) { for (int k = 0; k < N[i].size(); ++k) { o = N[i][k].meet(o) + N[i][k].open; } }",
				"for (const auto& row : N) { for (const auto& g : row) { o = g.meet(o); } }",
				"if (M.contains(7)) { o = M[7].meet(o) + M[7].open; }",
				"for (const auto& it : M) { o = it.second.meet(o); }",
				"for (int k = 0; k < V.size(); ++k) { o = V[k].meet(o) + V[k].open; }",
				"for (int k = 0; k < Y.gates.size(); ++k) { o = Y.gates[k].meet(o) + Y.gates[k].open; }",
				"for (const auto& row : Y.rows) { for (const auto& g : row) { o = g.meet(o); } }",
				"if (Y.named.contains(\"a\")) { o = Y.named[\"a\"].meet(o); }",
				"o = Y.each(o);",
				"if (H != null) { o = H.meet(o) + H.open; }",
				"if (null != HY) { for (int k = 0; k < HY.gates.size(); ++k) { o = HY.gates[k].meet(o); } o = HY.each(o); }",
			};
			for (const char* body : bodies) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				const std::string b = body;
				check_matches_serial_at(e, prelude + "both([]() { parallel_for (auto& o : out) { " + b + " } }, []() { for (auto& o : out) { " + b + " } });\n"
				                           "return [to_json(got), to_json(want)];", {1, 4});
			}
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			check_matches_serial_at(e, prelude + R"(
				float through(float o) { for (int k = 0; k < A.size(); ++k) { o = A[k].meet(o) + A[k].open; } return o; }
				both([]() { out = parallel_transform(out, [](float o) { for (int k = 0; k < A.size(); ++k) { o = A[k].meet(o) + A[k].open; } return o; }); },
				     []() { for (auto& o : out) { o = through(o); } });
				both([]() { out[0] = parallel_reduce(out, 0.0, [](float a, float o) { for (const Gate& g : A) { o = g.meet(o) + g.open; } return a + o; }, [](float a, float b) { return a + b; }); },
				     []() { float sum = 0.0; for (const auto& o : out) { sum += through(o); } out[0] = sum; });
				return [to_json(got), to_json(want)];
			)", {1, 4});
		});

		test("captured_methods_are_judged_by_the_objects_that_stand_there", [this]() {
			// One rule for a named container, a field's and a field's object: the refusal comes with the first object whose method writes it,
			// and a container's own writing builtin is refused at any size, though a class in it has a method of that name
			const std::string prelude = R"(
				class Gate { float open = 1.0; float tick(float x) { return x + open; } void clear() { } }
				class Hoop : Gate { float tick(float x) override { open += 1.0; return x + open; } }
				class Frame { Gate door; Gate spare; array<Gate> gates; float pass(float x) { return door.tick(x); }
				              float all(float x) { for (int k = 0; k < gates.size(); ++k) { x = gates[k].tick(x); } return x; } }
				class Base { float own(float x) { return x; } float sum(float x) { return own(x); } }
				class Count : Base { int n = 0; float own(float x) override { n += 1; return x + n; } }
				class Holder : Base { Base inner; float own(float x) override { return inner.sum(x); } }
				array<Gate> A; array<array<Gate>> N; map<int, Gate> M; Frame F; Holder W;
				array<float> out = [1.0, 2.0, 3.0, 4.0];
				string go(var region) { try { region(); return "ran"; } catch (e) { return "" + e; } }
			)";
			struct judged { const char* body; const char* gates; const char* writer; const char* captured; };
			const std::string tick = "parallel_for: method 'tick' of 'Hoop' writes its object, and captured '";
			const judged rows[] = {
				{ "for (int k = 0; k < A.size(); ++k) { o = A[k].tick(o); }", "A.push(Gate());", "A.push(Hoop());", "A" },
				{ "for (const auto& g : A) { o = g.tick(o); }", "A.push(Gate());", "A.push(Hoop());", "A" },
				{ "for (const auto& row : N) { for (const auto& g : row) { o = g.tick(o); } }", "N.push([Gate()]);", "N[0].push(Hoop());", "N" },
				{ "for (const auto& it : M) { o = it.second.tick(o); }", "M[0] = Gate();", "M[1] = Hoop();", "M" },
				{ "for (int k = 0; k < F.gates.size(); ++k) { o = F.gates[k].tick(o); }", "F.gates.push(Gate());", "F.gates.push(Hoop());", "F" },
				{ "o = F.door.tick(o);", "F.spare = Hoop();", "F.door = Hoop();", "F" },
			};
			for (const judged& row : rows) {
				for (const size_t workers : {size_t(1), size_t(4)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					const std::string got = e->execute(prelude + "void region() { parallel_for (auto& o : out) { " + row.body + " } }\n"
					                                   "string empty = go(region); " + row.gates + " string filled = go(region); " + row.writer + " string refused = go(region);\n"
					                                   "A = []; N = []; M.clear(); F = Frame(); return empty + \"|\" + filled + \"|\" + go(region) + \"|\" + refused;").as<std::string>();
					check_true(got.rfind("ran|ran|ran|" + tick + row.captured + "' is read-only", 0) == 0, std::string(row.body) + ": " + got);
				}
			}
			struct refusal { const char* setup; const char* body; const char* text; };
			const refusal refusals[] = {
				{ "F.door = Hoop();", "o = F.pass(o);", "parallel_for: method 'pass' of 'Frame' writes its object, and captured 'F' is read-only" },
				{ "F.gates = [Gate(), Hoop()];", "o = F.all(o);", "parallel_for: method 'all' of 'Frame' writes its object, and captured 'F' is read-only" },
				{ "W.inner = Count();", "o = W.sum(o);", "parallel_for: method 'sum' of 'Holder' writes its object, and captured 'W' is read-only" },
				{ "", "A.clear();", "parallel_for: method 'clear' may mutate captured state 'A'" },
				{ "A = [Gate()];", "A.clear();", "parallel_for: method 'clear' may mutate captured state 'A'" },
				{ "", "N[0].clear();", "parallel_for: method 'clear' may mutate captured state 'N'" },
				{ "N = [[Gate()]];", "N[0].clear();", "parallel_for: method 'clear' may mutate captured state 'N'" },
				{ "M[0] = Gate();", "M.clear();", "parallel_for: method 'clear' may mutate captured state 'M'" },
				{ "", "F.gates.clear();", "parallel_for: method 'clear' may mutate captured state 'F'" },
				{ "F.gates = [Gate()];", "F.gates.clear();", "parallel_for: method 'clear' may mutate captured state 'F'" },
				{ "var T = [\"ab\"];", "T[0].append(\"c\");", "parallel_for: method 'append' may mutate captured state 'T'" },
				{ "var L = [[1]];", "L[0].push(2);", "parallel_for: method 'push' may mutate captured state 'L'" },
			};
			for (const refusal& r : refusals) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(4);
				const std::string got = error_of(e, prelude + r.setup + " parallel_for (auto& o : out) { " + r.body + " }");
				check_true(got.rfind(r.text, 0) == 0, std::string(r.setup) + r.body + ": expected '" + r.text + "', got '" + got + "'");
			}
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			check_matches_serial_at(e, prelude + R"(
				F.gates = [Gate(), Gate()]; A = [Gate()]; array<float> serial = [1.0, 2.0, 3.0, 4.0];
				parallel_for (auto& o : out) { o = F.pass(o) + F.all(o) + W.sum(o); A[0].clear(); }
				for (auto& o : serial) { o = F.pass(o) + F.all(o) + W.sum(o); A[0].clear(); }
				return [to_json(out), to_json(serial)];
			)", {1, 4});
		});

		test("captured_cpp_objects_run_their_parallel_methods", [this]() {
			// A captured C++ object runs the methods its binding leaves parallel; a serial one raises the binder's text, and a
			// non-const one is refused on an object the body did not make
			struct gauge {
				double level = 0.0;
				void add(double amount) { level += amount; }
				double reading() const { return level; }
				void publish() const {}
			};
			const std::string src = "Gauge g; g.add(7.0);\n"
			                        "array<float> xs = [1.0, 2.0, 3.0, 4.0];\n"
			                        "parallel_for (auto& x : xs) { x = x * 10.0 + g.reading(); }\n"
			                        "print(to_json(xs));\n"
			                        "try { parallel_for (auto& x : xs) { g.publish(); } } catch (e) { print(e); }\n"
			                        "try { parallel_for (auto& x : xs) { g.add(x); } } catch (e) { print(e); }\n"
			                        "print(g.reading());\n";
			const std::string expected =
				"[17.0,27.0,37.0,47.0]\n"
				"C++ method 'publish' of 'Gauge' is marked jai::serial and cannot be called in a parallel body\n"
				"C++ method 'add' of 'Gauge' changes an object this parallel body did not make (only its const methods may run on it)\n"
				"7.0\n";
			for (size_t workers : {size_t(1), size_t(4), size_t(8)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				jai::dynamic_binder<gauge>(*e, "Gauge").constructor<>().method("add", &gauge::add).method("reading", &gauge::reading)
					.method("publish", &gauge::publish, jai::serial).build();
				e->parallel_thread_count(workers);
				try { e->execute(src); } catch (const std::exception& ex) { *out << "threw: " << ex.what(); }
				check_eq(expected, out->str(), std::to_string(workers));
				check_eq((int)detail::parallel_capture_kind::object, (int)capture_kind(e, "g"));
			}
		});

		test("captured_containers_answer_their_count_without_a_copy", [this]() {
			// size(), length() and empty() read a borrowed container's count, so a body (or a by-value lambda capture) bounding
			// its reads by the size keeps the borrow tier: no worker copies the container
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string src = R"(
				array<int> grid = []; array<int> xs = [];
				for (int i = 0; i < 500; i++) { grid.push(i * 7 % 101); }
				for (int i = 0; i < 64; i++) { xs.push(i * 9); }
				array<int> none = [];
				int f(int x) { int s = 0; for (int k = x % 7; k < grid.size(); k += 7) { s += grid[k]; } return s + (none.empty() ? 1 : 0) + grid.length(); }
				auto lam = [=](int x) { return x < grid.size() ? grid[x] : -1; };
				var serial_f = []; var serial_lam = [];
				for (int x : xs) { serial_f.push(f(x)); serial_lam.push(lam(x * 2)); }
				var doubled = parallel_transform(xs, [](int x) { return x * 2; });
				return [[parallel_transform(xs, f), parallel_transform(doubled, lam)], [serial_f, serial_lam]];
			)";
			check_matches_serial_at(e, src, {1, 4, 8});
			check_eq((int)detail::parallel_capture_kind::borrow, (int)capture_kind(e, "grid"));
			auto direct = e->execute(R"(
				var out = [0, 0];
				parallel_for (auto& o, int i : out, [0, 1]) { o = grid.size() + none.size() + i; }
				return out[1];
			)");
			check_eq((int64_t)501, direct.as_int());
			check_eq((int)detail::parallel_capture_kind::borrow, (int)capture_kind(e, "grid"));
		});

		// in-place element writes (rows, typed objects and their nested fields, subclasses in a base array, references to members
		// and map pairs) with captured reads, helper calls and grafted leaves land what the serial loop lands at every worker count
		test("parallel_for_lands_what_the_serial_loop_lands", [this]() {
			struct serial_case { const char* code; std::vector<size_t> workers; bool stdlib = false; };
			const serial_case cases[] = {
				// A leaf grafted into a parallel_for body runs in the workers too (the worker's copy of the callee closes over the
				// worker's root, which the guard accepts); the values match the serial loop at every worker count
				{R"(
				class P { int kind = 1; float x = 0.0; float vx = 0.1; int life = 10; }
				int CAP = 4;
				void step(var& p) { int kind = p.kind; if (kind == 0) { return; } float x = p.x; float vx = p.vx; int life = p.life; life = life - 1;
				  if (life <= 0) { p.kind = 0; p.x = 0.0; p.life = 0; return; } if (kind == 1) { vx = vx * 0.9; } else { vx = vx * 0.5; } x = x + vx * 0.5;
				  if (x > 2.0) { x = 2.0; if (kind == 1 || kind == 2) { life = life < CAP ? life : CAP; } } p.x = x; p.vx = vx; p.life = life; }
				array<P> a = []; array<P> b = [];
				for (int i = 0; i < 64; i++) { P p = P(); p.kind = i % 3; p.x = i * 0.3; a.push(p); P q = P(); q.kind = i % 3; q.x = i * 0.3; b.push(q); }
				for (int t = 0; t < 12; t++) { parallel_for (auto& p : a) { step(p); } }
				for (int t = 0; t < 12; t++) { for (auto& p : b) { step(p); } }
				var ra = []; var rb = [];
				for (auto& p : a) { ra.push(p.x); ra.push(p.life); ra.push(p.kind); }
				for (auto& p : b) { rb.push(p.x); rb.push(p.life); rb.push(p.kind); }
				return [ra, rb];
				)", {1, 2, 8}},
				{R"(
				var a = [];
				var b = [];
				for (var i = 0; i < 200; i++) { a.push([i, 0]); b.push([i, 0]); }
				parallel_for (auto& p : a) { p[1] = p[0] * 3 - 1; }
				for (auto& p : b) { p[1] = p[0] * 3 - 1; }
				return [a, b];
				)", {1, 2, 8}},
				// a reference bound to a member of the element or of a body local, a structured binding over the element's map and a
				// map pair's .second write through as the serial loop's do
				{R"(
				class P { float x = 0.0; }
				class B { P pos; array<int> hist; map<string, int> m = {"a": 1, "b": 2}; }
				array<B> par = []; array<B> ser = [];
				for (int k = 0; k < 40; k++) { par.push(B()); ser.push(B()); }
				parallel_for (auto& b : par) {
					auto& p = b.pos; p.x += 1.5;
					auto& h = b.hist; h.push(cast<int>(p.x));
					B local; auto& q = local.pos; q.x = 3.0; b.pos.x += q.x;
					for (auto& [k, v] : b.m) { v += 10; }
					for (auto& pr : b.m) { pr.second += 1; }
					map<string, int> mine = {"z": 1}; for (auto& pr : mine) { pr.second += 5; } b.hist.push(mine["z"]);
				}
				for (auto& b : ser) {
					auto& p = b.pos; p.x += 1.5;
					auto& h = b.hist; h.push(cast<int>(p.x));
					B local; auto& q = local.pos; q.x = 3.0; b.pos.x += q.x;
					for (auto& [k, v] : b.m) { v += 10; }
					for (auto& pr : b.m) { pr.second += 1; }
					map<string, int> mine = {"z": 1}; for (auto& pr : mine) { pr.second += 5; } b.hist.push(mine["z"]);
				}
				return [to_json(par), to_json(ser)];
				)", {1, 4, 16}, true},
				{R"(
				var scale = 7;
				var lut = [];
				for (var i = 0; i < 256; i++) { lut.push(i * 2); }
				var a = [];
				var b = [];
				for (var i = 0; i < 128; i++) { a.push([i, 0]); b.push([i, 0]); }
				parallel_for (auto& p : a) { p[1] = lut[p[0]] * scale; }
				for (auto& p : b) { p[1] = lut[p[0]] * scale; }
				return [a, b];
				)", {1, 2, 8}},
				{R"(
				int shape(int v) { return v * v - 3; }
				var a = [];
				var b = [];
				for (var i = 0; i < 96; i++) { a.push([i, 0]); b.push([i, 0]); }
				parallel_for (auto& p : a) { p[1] = shape(p[0]) + math::itrunc(math::sqrt(1.0 * p[0])); }
				for (auto& p : b) { p[1] = shape(p[0]) + math::itrunc(math::sqrt(1.0 * p[0])); }
				return [a, b];
				)", {1, 2, 8}},
				{R"(
				class K { int a = 1; int b = 0; K() {} K(int v) { a = v; } }
				array<K> ks = [];
				array<K> serial = [];
				for (int i = 0; i < 300; i++) { ks.push(K(i)); serial.push(K(i)); }
				parallel_for (auto k : ks) { k.a = 999; k.b = 999; }
				parallel_for (auto& k : ks) { k.b = k.a * 2; k.a = k.a + 1; }
				for (auto& k : serial) { k.b = k.a * 2; k.a = k.a + 1; }
				var p = []; var q = [];
				for (auto k : ks) { p.push(k.a); p.push(k.b); }
				for (auto k : serial) { q.push(k.a); q.push(k.b); }
				return [p, q];
				)", {1, 2, 8}},
				{R"(
				class Leaf { int v = 0; string tag = "leaf"; Leaf() {} Leaf(int n) { v = n; } }
				class Inner { Leaf a = Leaf(0); Leaf b = Leaf(0); array<int> xs = []; string name = "inner"; Inner() {} Inner(int n) { a = Leaf(n); b = Leaf(n + 1); xs = [n, n + 1, n + 2]; } }
				class Node { Inner first = Inner(0); array<Leaf> kids = []; map<string, int> counts = {}; Node() {} Node(int n) { first = Inner(n); kids = [Leaf(n), Leaf(n * 2)]; counts["a"] = n; } }
				array<Node> nodes = [];
				array<Node> serial = [];
				for (int i = 0; i < 100; i++) { nodes.push(Node(i)); serial.push(Node(i)); }
				parallel_for (auto& n : nodes) {
					n.first.a.v = n.first.a.v + 1;
					n.first.xs[0] = n.first.xs[0] * 3;
					n.kids[1].v = n.kids[1].v + 7;
					n.counts["a"] = n.counts["a"] + 100;
					n.first.b.v = n.first.a.v * 2;
				}
				for (auto& n : serial) {
					n.first.a.v = n.first.a.v + 1;
					n.first.xs[0] = n.first.xs[0] * 3;
					n.kids[1].v = n.kids[1].v + 7;
					n.counts["a"] = n.counts["a"] + 100;
					n.first.b.v = n.first.a.v * 2;
				}
				var p = []; var q = [];
				for (auto n : nodes) { p.push([n.first.a.v, n.first.b.v, n.first.xs[0], n.kids[1].v, n.counts["a"], n.first.b.tag]); }
				for (auto n : serial) { q.push([n.first.a.v, n.first.b.v, n.first.xs[0], n.kids[1].v, n.counts["a"], n.first.b.tag]); }
				return [p, q];
				)", {1, 2, 8}},
				{R"(
				class B { int a = 1; B() {} B(int v) { a = v; } }
				class D : B { int b = 2; string tag = "d"; D() {} D(int v) : super(v) { b = v * 2; } }
				array<B> bs = [];
				array<B> serial = [];
				for (int i = 0; i < 90; i++) {
					if (i % 3 == 0) { bs.push(D(i)); serial.push(D(i)); } else { bs.push(B(i)); serial.push(B(i)); }
				}
				parallel_for (auto& x : bs) { x.a = x.a + 10; }
				for (auto& x : serial) { x.a = x.a + 10; }
				var p = []; var q = [];
				for (auto x : bs) { p.push(x.a); p.push(reflect::type_of(x)); }
				for (auto x : serial) { q.push(x.a); q.push(reflect::type_of(x)); }
				p.push(cast<D>(bs[3]).b); p.push(cast<D>(bs[3]).tag);
				q.push(cast<D>(serial[3]).b); q.push(cast<D>(serial[3]).tag);
				return [p, q];
				)", {1, 2, 8}, true},
			};
			check_each(cases, [this](const serial_case& c) {
				auto e = make_engine();
				if (c.stdlib) { jai::stdlib::register_all(*e); }
				for (size_t workers : c.workers) { check_matches_serial_at(e, c.code, {workers}); }
			});
		});

		test("primitive_elements_mutate_in_place", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				var a = [];
				for (var i = 0; i < 100; i++) { a.push(i); }
				parallel_for (auto& x : a) { x = x * x; }
				return [a[0], a[7], a[99]];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)49, vals[1].as_int());
			check_eq((int64_t)9801, vals[2].as_int());
		});

		test("flat_object_elements_mutate_in_place", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class Particle { float x = 0.0; float vx = 0.0; int life = 0; }
				var pool = [];
				for (var i = 0; i < 64; i++) {
					auto p = Particle();
					p.x = 1.0 * i;
					p.vx = 0.5;
					p.life = i;
					pool.push(p);
				}
				parallel_for (auto& p : pool) {
					p.x = p.x + p.vx;
					p.life = p.life - 1;
				}
				return [pool[0].x, pool[10].x, pool[63].life];
			)");
			const auto& vals = r.as_array();
			check_near(0.5, vals[0].as_float(), 0.0001);
			check_near(10.5, vals[1].as_float(), 0.0001);
			check_eq((int64_t)62, vals[2].as_int());
		});

		// Strings are value-closed by ruling: fields AND elements. The shared-node case
		// (two elements assigned from one variable) must normalize at the barrier, not
		// error - and the mutation must not corrupt the sibling.
		test("string_fields_and_shared_nodes_normalize", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(e);
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class Row { int idx = 0; string out = ""; }
				var rows = [];
				string shared_seed = "seed";
				for (var i = 0; i < 32; i++) {
					auto rec = Row();
					rec.idx = i;
					rec.out = shared_seed;
					rows.push(rec);
				}
				parallel_for (auto& rec : rows) {
					rec.out = "row_" + to_string(rec.idx);
				}
				return [rows[0].out, rows[31].out, shared_seed];
			)");
			const auto& vals = r.as_array();
			check_eq(std::string("row_0"), vals[0].as<std::string>());
			check_eq(std::string("row_31"), vals[1].as<std::string>());
			check_eq(std::string("seed"), vals[2].as<std::string>());
		});

		test("by_value_element_is_side_effect_free", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				var a = [];
				for (var i = 0; i < 64; i++) { a.push([i, 0]); }
				parallel_for (auto p : a) { p[1] = 999; }
				return [a[0][1], a[63][1]];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)0, vals[1].as_int());
		});

		// The GLOOM shape: an in-place helper taking the OWNED ELEMENT by reference
		// (gloom_particle_step). Caught red by GLOOM tick 8 when worker invokers became
		// thunks: the in-loop call path must bind the by-ref param to the element
		// reference exactly like the opaque path did.
		test("by_ref_helper_mutates_element", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				void bump(var& q) { q[1] = q[0] * 5; }
				var a = [];
				for (var i = 0; i < 64; i++) { a.push([i, 0]); }
				parallel_for (auto& p : a) { bump(p); }
				return [a[0][1], a[63][1]];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)315, vals[1].as_int());
		});

		// === Contract A: violations ERROR ===
		// a body that writes enclosing or captured state, a container it mutates, an element it cannot prove exclusive, a shared
		// write inside a method, an overloaded method or a class-changing assignment is refused with its verdict
		test("parallel_for_refuses_what_it_cannot_admit_with_its_verdict", [this]() {
			struct verdict_case { const char* code; std::vector<const char*> verdict; size_t workers = 0; };
			const verdict_case cases[] = {
				{R"(
				var g = 0;
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(i); }
				try { parallel_for (auto& x : a) { g = x; } } catch (err) { return err; }
				return "no-error";
				)", {"parallel_for: body writes enclosing state 'g'"}},
				{R"(
				class World { int hits = 0; }
				var w = World();
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(i); }
				try { parallel_for (auto& x : a) { w.hits = x; } } catch (err) { return err; }
				return "no-error";
				)", {"captured state 'w'"}},
				{R"(
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				try { parallel_for (auto& x : a) { x = a[0] + x; } } catch (err) { return err; }
				return "no-error";
				)", {"array 'a' is walked by 'x', which may write it, and read at"}},
				{R"(
				class Node { var payload = 0; }
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(Node()); }
				try { parallel_for (auto& x : a) { x.payload = 1; } } catch (err) { return err; }
				return "no-error";
				)", {"element 0 (Node) cannot be proven exclusive: field 'payload' holds var (only value-semantic shapes are"}},
				{R"(
				var total = 0;
				class Cell { int v = 0; void sink() { total = total + v; } }
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(Cell()); }
				try { parallel_for (auto& c : a) { c.sink(); } } catch (err) { return err; }
				return "no-error";
				)", {"body writes enclosing state 'total'"}},
				{R"(
				class Cell {
					int v = 0;
					void set(int x) { v = x; }
					void set(int x, int y) { v = x + y; }
				}
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(Cell()); }
				try { parallel_for (auto& c : a) { c.set(1); } } catch (err) { return err; }
				return "no-error";
				)", {"only single-overload methods of the element's class or its bases"}},
				// An assignment of another class into a by-value slot re-classes the slot's object (no
				// slicing): its dropped levels' destructors and the class registry are not worker territory
				{R"(
				class Leaf { int v = 0; Leaf() {} }
				class Leaf2 : Leaf { int w = 1; Leaf2() {} }
				class Node { Leaf a = Leaf(); Leaf b = Leaf2(); Node() {} }
				array<Node> nodes = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); }
				try { parallel_for (auto& n : nodes) { n.a = n.b; } } catch (err) { return err; }
				return "no-error";
				)", {"an assignment that changes an object's class is not admitted in a parallel body"}, 4},
				{R"(
				class Node { var payload = 0; }
				array<Node> a = [];
				for (int i = 0; i < 32; i++) { a.push(Node()); }
				try { parallel_for (auto& x : a) { x.payload = 1; } } catch (err) { return err; }
				return "no-error";
				)", {"element 0 (Node) cannot be proven exclusive: field 'payload' holds var (only value-semantic shapes are"}},
			};
			check_each(cases, [](const verdict_case& c) {
				auto e = make_engine();
				if (c.workers) { e->parallel_thread_count(c.workers); }
				const auto msg = e->execute(c.code).as<std::string>();
				for (const char* part : c.verdict) { check_true(msg.find(part) != std::string::npos, msg); }
			});
		});

		// shared_ptr-tagged elements alias by script-visible design: one object at two elements could be touched by two workers,
		// and the barrier may not clone it apart; distinct objects are exactly the serial loop's in-place mutation
		test("aliased_shared_ptr_elements_rejected_unaliased_mutate_in_place", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class Q { int x = 0; }
				var q = new Q();
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(q); }
				try { parallel_for (auto& el : a) { el.x = el.x + 1; } } catch (err) { return err; }
				return "no-error";
			)");
			auto msg = r.as<std::string>();
			check_true(msg.find("parallel_for: elements 0 and 1 hold the same object (an object a body reaches through a handle element belongs to one element)") != std::string::npos, msg);

			auto r2 = e->execute(R"(
				class Q2 { int x = 0; }
				array<Q2> b = [];
				for (var i = 0; i < 32; i++) { b.push(new Q2()); }
				parallel_for (auto& el : b) { el.x = el.x + 5; }
				var total = 0;
				for (auto el : b) { total += el.x; }
				return total;
			)");
			check_eq((int64_t)160, r2.as_int());
		});

		// The distinctness check: handle elements run when no object appears at two elements (range and zipped arrays alike), whatever
		// else holds the objects; the same object at one element of several arrays is that element's worker alone. A handle nested
		// inside an element must still be its object's only holder
		test("handle_elements_run_when_their_objects_are_distinct", [this]() {
			const std::string prelude = R"(
				class C { int x = 0; }
				array<shared_ptr<C>> registry = [];
				array<shared_ptr<C>> hs = [];
				array<weak_ptr<C>> ws = [];
				for (int i = 0; i < 64; i++) { shared_ptr<C> h = new C(); registry.push(h); hs.push(h); ws.push(h); }
				int total() { int t = 0; for (auto h : registry) { t += h.x; } return t; }
			)";
			const std::vector<std::pair<std::string, std::string>> cases {
				{"parallel_for (auto& h : hs) { h.x = h.x + 1; } return total();", "64"},
				{"parallel_for (var w : ws) { var l = w.lock(); l.x = l.x + 2; } return total();", "128"},
				{"parallel_for (auto& h, auto& w : hs, ws) { h.x = h.x + 1; } return total();", "64"},
				{"array<shared_ptr<C>> other = hs; other[3] = hs[1]; try { parallel_for (auto& h, auto& o : hs, other) { h.x = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: elements 1 and 3 hold the same object (an object a body reaches through a handle element belongs to one element)"},
				// the repeat first in element order, whichever array the walk meets it in and whatever a larger region left
				{"hs[40] = hs[7]; hs[9] = hs[7]; try { parallel_for (auto& h : hs) { h.x = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: elements 7 and 9 hold the same object (an object a body reaches through a handle element belongs to one element)"},
				{"hs[60] = hs[1]; hs[20] = hs[19]; try { parallel_for (auto& h : hs) { h.x = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: elements 19 and 20 hold the same object (an object a body reaches through a handle element belongs to one element)"},
				{"array<shared_ptr<C>> other = hs; other[2] = hs[50]; try { parallel_for (auto& h, auto& o : hs, other) { h.x = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: elements 2 and 50 hold the same object (an object a body reaches through a handle element belongs to one element)"},
				{"array<shared_ptr<C>> many = []; for (int i = 0; i < 3000; i++) { many.push(new C()); } parallel_for (auto& h : many) { h.x = 1; } parallel_for (auto& h : hs) { h.x = h.x + 3; } "
				 "many[2999] = many[0]; try { parallel_for (auto& h : many) { h.x = 2; } } catch (err) { return `${total()} ${many[5].x} ${err}`; } return \"ran\";",
				 "192 1 parallel_for: elements 0 and 2999 hold the same object (an object a body reaches through a handle element belongs to one element)"},
				{"var rows = []; for (int i = 0; i < 64; i++) { rows.push([registry[i]]); } try { parallel_for (auto& r : rows) { r[0].x = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: element 0 (array) cannot be proven exclusive (only value-semantic shapes are: primitives, strings, math vectors, value containers, flat value-class instances and distinct handles to them)"},
				{"int bump(shared_ptr<C> h) { return h.x + 5; } var out = parallel_transform(hs, bump); return out[63];", "5"},
			};
			for (const auto& [body, expected] : cases) {
				for (bool vm : {false, true}) {
					auto e = make_engine();
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(4);
					check_eq(expected, e->execute(prelude + body).to_string(), std::string(vm ? "vm: " : "interp: ") + body);
				}
			}
		});

		// A map finds an array, a map or an object of a class without an order by its identity, so it holds the program's own
		// object: the barrier walks such a key where it stands, and what found it before the region finds it after
		test("a_key_found_by_identity_stays_the_object_it_was", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; int b = 2; }
				class T { string s = "t"; int a = 4; }
				class V { string s = "v"; int a = 1; bool operator<(const V& o) { return a < o.a; } }
				class ByList { map<array<int>, int> am; int z = 4; }
				class ByMap { map<map<int, int>, int> am; }
				class ByObject { map<K, int> am; }
				class Texts { map<array<string>, int> am; array<string> ak = ["7"]; int out = 0; }
				class Numbers { map<array<int>, string> am; array<int> ak = [7]; int out = 0; }
				class Named { map<T, int> am; T at; int out = 0; }
				class Ordered { map<V, int> am; int out = 0; }
				array<int> ns = [0, 0, 0, 0, 0, 0, 0, 0];
				array<int> prog = [3];
				string all(const array<int>& xs) { string s; for (int x : xs) { s += to_string(x); } return s; }
			)";
			const std::vector<std::pair<std::string, std::string>> cases {
				// in a captured object: each worker's view has its own keys
				{"ByList one; one.am[prog] = 8; parallel_for (int& n : ns) { n = one.am.size(); } return `${all(ns)} ${one.am.has(prog)}`;", "11111111 true"},
				{"ByList one; one.am[prog] = 8; parallel_for (int& n : ns) { n = one.z; } return `${all(ns)} ${one.am.has(prog)}`;", "44444444 true"},
				{"ByList one; one.am[prog] = 2; parallel_for (int& n : ns) { for (const auto& [k, v] : one.am) { n += k[0] * v; } } return `${all(ns)} ${one.am.has(prog)}`;", "66666666 true"},
				{"ByMap one; map<int, int> at = {1: 2}; one.am[at] = 8; parallel_for (int& n : ns) { n = one.am.size(); } return `${all(ns)} ${one.am.has(at)}`;", "11111111 true"},
				{"ByObject one; K at; one.am[at] = 3; parallel_for (int& n : ns) { for (const auto& [k, v] : one.am) { n += k.b * v; } } return `${all(ns)} ${one.am.has(at)}`;", "66666666 true"},
				// in an element: its own key, the program's, and one a map outside the loop holds
				{"array<Texts> es; for (int i = 0; i < 8; ++i) { es.push(Texts()); es[i].am[es[i].ak] = i; } parallel_for (Texts& e : es) { if (e.am.has(e.ak)) { e.out = e.am[e.ak]; } } return `${es[7].out} ${es[7].am.has(es[7].ak)}`;", "7 true"},
				{"array<Numbers> es; for (int i = 0; i < 8; ++i) { es.push(Numbers()); es[i].am[es[i].ak] = `n${i}`; } parallel_for (Numbers& e : es) { e.out = e.am[e.ak].size(); e.am[e.ak] += \"x\"; } return `${es[7].out} ${es[7].am[es[7].ak]}`;", "2 n7x"},
				{"array<Texts> es; array<array<string>> keys; for (int i = 0; i < 8; ++i) { es.push(Texts()); keys.push([\"k\"]); es[i].am[keys[i]] = i; } parallel_for (Texts& e : es) { e.out = e.am.size(); } return `${es[7].out} ${es[7].am.has(keys[7])}`;", "1 true"},
				{"array<Named> es; for (int i = 0; i < 8; ++i) { es.push(Named()); es[i].am[es[i].at] = i; } parallel_for (Named& e : es) { for (const auto& [k, v] : e.am) { e.out += k.a * v; } e.at.s += \"!\"; } return `${es[7].out} ${es[7].am.has(es[7].at)} ${es[7].at.s}`;", "28 true t!"},
				{"array<Texts> es; map<array<string>, int> index; for (int i = 0; i < 8; ++i) { es.push(Texts()); index[es[i].ak] = i; } parallel_for (Texts& e : es) { e.ak.push(\"8\"); e.out = e.ak.size(); } return `${es[7].out} ${index.has(es[7].ak)}`;", "2 true"},
				{"array<map<array<string>, string>> es = [{}, {}]; array<string> at = [\"3\"]; es[1][at] = \"s\"; parallel_for (auto& e : es) { e[[\"4\"]] = \"q\"; } return `${es[0].size()} ${es[1].size()} ${es[1].has(at)}`;", "1 2 true"},
				// one key object in several elements' maps, where the body never comes to them, and a class found by its value
				{"array<Texts> es; array<string> at = [\"3\"]; for (int i = 0; i < 8; ++i) { es.push(Texts()); es[i].am[at] = i; } parallel_for (Texts& e : es) { e.out = e.ak.size(); } return `${es[7].out} ${es[7].am.has(at)}`;", "1 true"},
				{"array<Ordered> es; V at; for (int i = 0; i < 8; ++i) { es.push(Ordered()); es[i].am[at] = i; } parallel_for (Ordered& e : es) { for (const auto& [k, v] : e.am) { e.out += k.a * v; } } return `${es[7].out} ${es[7].am.has(at)}`;", "7 true"},
			};
			for (const auto& [body, expected] : cases) {
				for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					check_eq(expected, e->execute(prelude + body).to_string(), std::to_string(workers) + " workers: " + body);
				}
			}
			// the holders of a key the program shares with one element's map, before and after its lanes walked, copied and dropped it
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				e->execute(prelude + R"(
					array<ByList> es; array<array<int>> keys; int gone = 0;
					for (int i = 0; i < 64; ++i) { es.push(ByList()); keys.push([i]); }
					array<int> kept = [5]; array<int> dropped = [6];
					es[40].am[kept] = 1; es[41].am[dropped] = 1;
				)");
				const auto holders = [&](const char* name) { const script_value held = e->get_variable(name); return held.deref().get_storage().get<strong_ptr<script_array>>().use_count(); };
				const auto kept = holders("kept"), dropped = holders("dropped");
				e->execute(R"(parallel_for (ByList& e : es) {
					for (int r = 0; r < 50; ++r) { for (const auto& [k, v] : e.am) { e.z += k.size(); } auto ks = e.am.keys(); map<array<int>, int> m = e.am; }
					if (e.am.size() == 1 && e.am.keys()[0][0] == 6) { e.am.clear(); }
				})");
				check_eq(kept, holders("kept"), "a key an element's map keeps, at " + std::to_string(workers) + " workers");
				check_eq(dropped - 1, holders("dropped"), "a key an element's map let go of, at " + std::to_string(workers) + " workers");
				check_true(detail::engine_access::parallel_state(*e).element_shared_parts.size() == 2, "each shared key is met once");
			}
		});

		// One key object in the maps of several elements: each lane puts its own copy into the places of the elements it runs, the maps hold the program's object
		// again after the loop, and its holders are those of the plain loop, a body that raised among them
		test("a_key_the_elements_share_is_found_read_and_dropped_as_in_a_plain_loop", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; array<int> in = [4]; }
				class E { map<K, int> km; map<K, int> other; map<array<int>, int> am; int o = 0; int read() { int s = 0; for (const auto& [k, w] : km) { s += k.a * w; } return s; } }
				K gk; K gl; array<int> home = [1, 2]; array<E> es; array<shared_ptr<E>> hs; array<int> idx; array<int> out;
				void fill(auto& e) { e.km[gk] = 3; e.km[gl] = 4; e.other[gk] = 5; e.am[home] = 6; }
				for (int i = 0; i < 40; ++i) { es.push(E()); fill(es[i]); hs.push(make_shared<E>()); fill(hs[i]); idx.push(i); out.push(0); }
				string one(const E& e) { int n = 0; for (const auto& [k, w] : e.km) { n += k.a * 10 + w; } for (const auto& [k, w] : e.other) { n += k.a * 1000 + w; } for (const auto& [k, w] : e.am) { n += k.size() * 100000 + w; }
					return `${e.o} ${n} ${e.km.has(gk)} ${e.km.has(gl)} ${e.other.has(gk)} ${e.am.has(home)};`; }
				string shown() { gk.a = 7; gl.a = 8; home.push(3); string s = ""; for (const E& e : es) { s += one(e); } for (auto& h : hs) { s += one(h); } return s + `${out}`; }
				class H { int id = 1; int hash() { return id; } } class ByHash { map<H, int> hm; int o = 0; }
			)";
			struct form { std::string name, plain, parallel; };
			const std::vector<form> forms {
				{"PFOR", "for", "parallel_for"},
				{"ZIP {", "for (int i : idx) { int& n = out[i]; E& e = es[i];", "parallel_for (int& n, E& e, int i : out, es, idx) {"},
				{"TRANSFORM;", "for (int i : idx) { E e = es[i]; out[i] = e.km.size() + (e.km.has(gk) ? 10 : 0); }", "auto got = parallel_transform(es, (E e) => e.km.size() + (e.km.has(gk) ? 10 : 0)); for (int i : idx) { out[i] = got[i]; }"},
				{"LOOP {", "for (int i : idx) { E& e = es[i];", "parallel_for (E& e, int i : es, idx) {"},
				{"CONST {", "for (int i : idx) { const E& e = es[i];", "parallel_for (const E& e, int i : es, idx) {"},
				{"VALUE {", "for (int i : idx) { E e = es[i];", "parallel_for (E e, int i : es, idx) {"},
				{"HANDLE {", "for (int i : idx) { auto& e = hs[i];", "parallel_for (auto& e, int i : hs, idx) {"},
			};
			const std::vector<std::string> programs {
				"LOOP { e.o = e.km.size() + e.am.size(); }",
				"LOOP { e.o = (e.km.has(gk) ? 1 : 0) + (e.km.has(gl) ? 2 : 0) + (e.other.has(gk) ? 4 : 0) + (e.am.has(home) ? 8 : 0); }",
				"LOOP { for (const auto& [k, w] : e.km) { e.o += k.a * w + k.in[0]; } for (const auto& [k, w] : e.am) { e.o += k.size() * w; } }",
				"LOOP { for (auto& [k, w] : e.km) { w += i; } for (auto [k, w] : e.am) { e.o += w + k[1]; } }",
				"LOOP { e.o = e.read(); }",
				"LOOP { e.km[gk] = 9; e.other[gl] = 1; e.am[home] += i; }",
				"LOOP { e.km.erase(gk); e.other.erase(gk); if (i % 2 == 0) { e.am.clear(); } }",
				"LOOP { map<K, int> was = e.km; e.o = was.size() + (was.has(gk) ? 10 : 0); e.km = e.other; e.other = was; }",
				"LOOP { map<K, int> l; l[gl] = i; e.km = l; e.o = l.size(); }",
				"LOOP { E c = e; c.km.clear(); e.o = c.am.size() + c.other.size(); }",
				"LOOP { for (const auto& [k, w] : e.km) { K own = k; own.a += 1; e.o += own.a; } }",
				"LOOP { for (const auto& [k, w] : e.km) { e.other[k] = w + 1; } }",
				"LOOP { if (i % 7 == 0) { int n = 0; for (int j = 0; j < 4000; ++j) { n += j % 3; } e.o = n; } e.km[gl] += 1; }",
				"CONST { out[i] = (e.km.has(gk) ? 1 : 0) + e.am.size(); }",
				"CONST { int n = 0; for (const auto& [k, w] : e.km) { n += k.a * w; } out[i] = n; }",
				"CONST { int n = 0; for (const auto& [k, w] : es[(i + 1) % es.size()].km) { n += k.a * w; } out[i] = n + e.km.size(); }",
				"VALUE { e.km.clear(); e.other[gl] = 2; out[i] = e.am.size() + e.other.size(); }",
				"HANDLE { e.o = e.km.size() + (e.am.has(home) ? 10 : 0); e.km.erase(gk); }",
				"for (int lap = 0; lap < 2; ++lap) { LOOP { e.km[gk] += 1; e.o += e.km.size(); if (i == 3) { e.am.clear(); } } }",
				"void step(int lap) { LOOP { e.km[gk] += lap; e.o += e.km.size(); } } for (int lap = 0; lap < 3; ++lap) { step(lap); es[0].km.erase(gl); }",
				"LOOP { e.o = e.km.size(); } es.pop(); es.pop(); idx.pop(); idx.pop(); LOOP { e.o += e.other.size(); }",
				"LOOP { e.o = e.km.size(); } es.clear();",
				"ZIP { n = e.km.size() + e.am.size(); e.am.erase(home); }",
				"TRANSFORM;",
				"array<map<array<int>, int>> ms = [{}, {}, {}]; for (auto& m : ms) { m[home] = 1; } PFOR (auto& m : ms) { if (m.has(home)) { m.clear(); m[[4]] = 2; } } for (int i = 0; i < 3; ++i) { out[i] = ms[i].size() + (ms[i].has(home) ? 10 : 0); }",
				"array<ByHash> bs = [ByHash(), ByHash(), ByHash()]; H hk; for (ByHash& b : bs) { b.hm[hk] = 1; } PFOR (ByHash& b : bs) { b.o = b.hm.size() + (b.hm.has(hk) ? 10 : 0); b.hm[hk] += 1; } for (int i = 0; i < 3; ++i) { out[i] = bs[i].o * 100 + bs[i].hm[hk]; }",
				"try { LOOP { e.km.erase(gl); e.am[home] += 1; if (i == 0) { throw \"stop\"; } e.o = 1; } } catch (x) { } int bad = 0; for (E& e : es) { if (!e.km.has(gk) || !e.am.has(home) || e.other.size() != 1) { ++bad; } e.o = bad; e.km[gl] = 4; e.am[home] = 6; } LOOP { for (const auto& [k, w] : e.km) { e.o += k.a * w; } e.km[gk] += 1; }",
				"try { LOOP { e.km.erase(gl); e.am[home] += 1; if (i == 17) { throw \"stop\"; } e.o = 1; } } catch (x) { } int bad = 0; for (E& e : es) { if (!e.km.has(gk) || !e.am.has(home) || e.other.size() != 1) { ++bad; } e.o = bad; e.km[gl] = 4; e.am[home] = 6; } LOOP { for (const auto& [k, w] : e.km) { e.o += k.a * w; } e.km[gk] += 1; }",
				"try { LOOP { e.km.erase(gl); e.am[home] += 1; if (i == 39) { throw \"stop\"; } e.o = 1; } } catch (x) { } int bad = 0; for (E& e : es) { if (!e.km.has(gk) || !e.am.has(home) || e.other.size() != 1) { ++bad; } e.o = bad; e.km[gl] = 4; e.am[home] = 6; } LOOP { for (const auto& [k, w] : e.km) { e.o += k.a * w; } e.km[gk] += 1; }",
			};
			for (const std::string& program : programs) {
				const auto ran = [&](bool parallel, size_t workers) {
					std::string text = program;
					for (const form& f : forms) {
						const std::string& head = parallel ? f.parallel : f.plain;
						for (size_t at = text.find(f.name); at != std::string::npos; at = text.find(f.name, at + head.size())) { text.replace(at, f.name.size(), head); }
					}
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					try { e->execute(prelude + text); } catch (const std::exception& ex) { return std::string(ex.what()); }
					std::string held;
					for (const char* name : {"gk", "gl"}) { held += " " + std::to_string(e->get_variable(name).deref().get_object_holder().use_count()); }
					{ const script_value home = e->get_variable("home"); held += " " + std::to_string(home.deref().get_storage().get<strong_ptr<script_array>>().use_count()); }
					return e->execute("shown()").to_string() + held;
				};
				const std::string expected = ran(false, 1);
				for (size_t workers : {size_t(1), size_t(2), size_t(8)}) { check_eq(expected, ran(true, workers), std::to_string(workers) + " workers: " + program); }
			}
		});

		// While one lane puts its copies of shared keys into its block's maps, another may read them through another name: each such name is a copy made before
		// the lanes start. Blocks of one element, so that the lanes interleave
		test("no_lane_reads_a_map_while_another_puts_a_key_into_it", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; array<int> in = [4]; }
				class E { map<K, int> km; map<array<int>, int> am; int o = 0; }
				class Holder { array<E> held; }
				class Reg { static array<E> all; }
				namespace store { array<E> all; }
				K gk; K gl; array<int> home = [1, 2]; array<E> es; array<shared_ptr<E>> hs; array<int> idx; array<int> out;
				void fill(auto& e, int i) { e.km[gk] = 3 + i; e.km[gl] = 4; e.am[home] = 6; }
				array<E> filled() { array<E> r; for (int i = 0; i < 24; ++i) { r.push(E()); fill(r[i], i); } return r; }
				es = filled(); Reg::all = filled(); store::all = filled(); Holder hold; hold.held = filled(); shared_ptr<Holder> hh = make_shared<Holder>(); hh.held = filled(); array<array<E>> grid = [filled(), filled()];
				array<map<array<int>, int>> ms;
				for (int i = 0; i < 24; ++i) { hs.push(make_shared<E>()); fill(hs[i], i); idx.push(i); out.push(0); ms.push({}); ms[i][home] = i; }
				void again(array<E>& a) { for (int i = 0; i < 24; ++i) { a[i].km.clear(); a[i].am.clear(); fill(a[i], i); } }
				again(es); again(Reg::all); again(store::all); again(hold.held); again(hh.held); again(grid[0]); again(grid[1]);
				int read(const E& e) { int n = 0; for (int j = 0; j < 40; ++j) { n += j % 3; } for (const auto& [k, w] : e.km) { n += k.a * w + k.in[0]; } for (const auto& [k, w] : e.am) { n += k.size() * w; } return n + (e.km.has(gk) ? 100 : 0) + (e.am.has(home) ? 1000 : 0); }
				int read_map(const map<K, int>& m) { int n = 0; for (int j = 0; j < 40; ++j) { n += j % 3; } for (const auto& [k, w] : m) { n += k.a * w + k.in[0]; } return n + (m.has(gk) ? 100 : 0); }
				int neighbour(int i) { return read(es[(i + 1) % 24]); }
				string shown() { gk.a = 7; home.push(3); string s = `${out}`; for (const E& e : es) { s += ` ${e.o} ${read(e)}`; } for (auto& h : hs) { s += ` ${h.o} ${read(h)}`; } for (const E& e : hh.held) { s += ` ${read(e)}`; } for (const E& e : store::all) { s += ` ${read(e)}`; } for (const auto& m : ms) { s += ` ${m.has(home)}`; } return s; }
			)";
			struct row { const char* before; const char* variable; const char* walked; const char* code; };
			const row rows[] = {
				{"", "const E& e", "es", "out[i] += read(e);"},
				{"", "const E& e", "es", "out[i] += read(e) + read(es[(i + 1) % 24]);"},
				{"", "const E& e", "es", "out[i] += read(e) + neighbour(i);"},
				{"", "const E& e", "es", "for (const E& other : es) { out[i] += read(other); }"},
				{"", "const E& e", "hold.held", "out[i] += read(e) + read(hold.held[(i + 1) % 24]);"},
				{"", "const E& e", "hh.held", "out[i] += read(e) + read(hh.held[(i + 1) % 24]);"},
				{"", "const E& e", "store::all", "out[i] += read(e) + read(store::all[(i + 1) % 24]);"},
				{"", "const E& e", "Reg::all", "out[i] += read(e) + read(Reg::all[(i + 1) % 24]);"},
				{"", "const E& e", "grid[1]", "out[i] += read(e) + read(grid[1][(i + 1) % 24]);"},
				{"", "const auto& m", "ms", "out[i] += (m.has(home) ? 1 : 0) + ms[(i + 1) % 24].size(); for (const auto& [k, w] : ms[(i + 5) % 24]) { out[i] += k.size() * w; }"},
				{"E& r = es[3];", "const E& e", "es", "out[i] += read(e) + read(r);"},
				{"map<K, int>& r = es[3].km;", "const E& e", "es", "out[i] += read(e) + read_map(r);"},
				{"const auto& r = es[3].km;", "const E& e", "es", "out[i] += read(e) + read_map(r);"},
				{"", "const E& e", "es", "array<E> own = es; out[i] += read(own[(i + 1) % 24]);"},
				{"", "E e", "es", "e.km.clear(); out[i] += e.am.size() + read(es[(i + 1) % 24]);"},
				{"", "E& e", "es", "e.km[gk] += 1; e.am[home] += i; e.o = read(e); out[i] += e.o;"},
				{"", "const auto& h", "hs", "out[i] += read(h);"},
			};
			check_each(rows, [&](const row& r) {
				const auto ran = [&](bool parallel, size_t workers) {
					const std::string named = std::string(r.variable), walked = r.walked;
					const std::string loop = parallel ? "parallel_for (" + named + ", int i : " + walked + ", idx) {" : "for (int i : idx) { " + named + " = " + walked + "[i];";
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					try {
						return e->execute(prelude + r.before + " for (int lap = 0; lap < 25; ++lap) { " + loop + r.code + " } } return shown();").to_string();
					} catch (const std::exception& ex) { return std::string(ex.what()); }
				};
				const std::string expected = ran(false, 1);
				check_true(expected.rfind("[", 0) == 0, std::string(r.code) + ": " + expected);
				for (size_t workers : {size_t(1), size_t(2), size_t(8)}) { check_eq(expected, ran(true, workers), std::to_string(workers) + " workers: " + r.variable + " : " + r.walked + " " + r.code); }
			});
		});

		// A key that is also a part of another element, or one whose copy would run a destructor: refused before the loop, and nothing in the program changed
		test("a_key_two_elements_hold_that_no_lane_can_copy_is_refused", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; }
				class E { map<array<int>, int> am; int out = 0; }
				class O { map<K, int> om; K at; int out = 0; }
				class L { map<array<int>, int> links; array<int> at = [1]; int out = 0; }
				class P { array<int> at = [1]; }
				class D { int a = 1; ~D() { a = 0; } }
				class W { map<D, int> dm; int out = 0; }
				array<int> key = [3];
				array<E> es = [E(), E(), E()];
				array<O> os = [O(), O()];
				array<L> ls = [L(), L(), L()];
				array<P> ps = [P(), P(), P()];
				array<W> ws = [W(), W()];
			)";
			const std::string why = " (a map finds such a key by its identity, so it holds the object itself: key by a text, or by a class with operator< or with hash() and operator==)";
			const std::string list = "elements 0 and 1 share one 'array<int>', a key of the map<array<int>,int> in field 'am'" + why;
			const std::vector<std::pair<std::string, std::string>> cases {
				{"for (E& e : es) { e.am[key] = 1; } auto out = parallel_reduce(es, 0, (s, e) => s + e.am.size(), (a, b) => a + b);", "parallel_reduce: input " + list},
				{"D one; for (W& w : ws) { w.dm[one] = 1; } parallel_for (W& w : ws) { w.out = w.dm.size(); }", "parallel_for: elements 0 and 1 share one 'D', a key of the map<D,int> in field 'dm'" + why},
				// the key is a field of another element, one no proof had to visit, or of a zipped array's
				{"os[0].om[os[1].at] = 1; parallel_for (O& o : os) { for (const auto& [k, v] : o.om) { o.out += k.a; } o.at.a += 1; }", "parallel_for: elements 0 and 1 share one 'K', a key of the map<K,int> in field 'om'" + why},
				{"ls[2].links[ls[1].at] = 1; parallel_for (L& l : ls) { l.out = l.links.size() + l.at.size(); }", "parallel_for: elements 1 and 2 share one 'array<int>', a key of the map<array<int>,int> in field 'links'" + why},
				{"class E2 { map<string, K> vals; map<K, int> km; int out = 0; } array<E2> xs = [E2(), E2()]; for (E2& x : xs) { x.vals[\"a\"] = K(); } xs[0].km[xs[1].vals[\"a\"]] = 1; parallel_for (E2& x : xs) { x.out = x.km.size() + x.vals[\"a\"].a; }",
				 "parallel_for: elements 0 and 1 share one 'K', a key of the map<K,int> in field 'km'" + why},
				{"ls[2].links[ls[1].at] = 1; parallel_for (L& l : ls) { l.out = l.links.size(); }", ""},
				{"ls[2].links[ls[2].at] = 1; parallel_for (L& l : ls) { l.out = l.links.size() + l.at.size(); }", ""},
				{"ls[2].links[ps[0].at] = 1; parallel_for (L& l, P& p : ls, ps) { l.out = l.links.size() + p.at.size(); }", "parallel_for: elements 0 and 2 share one 'array<int>', a key of the map<array<int>,int> in field 'links'" + why},
				{"ls[2].links[ps[2].at] = 1; parallel_for (L& l, P& p : ls, ps) { l.out = l.links.size() + p.at.size(); }", ""},
			};
			for (const auto& [body, expected] : cases) {
				for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
					auto e = make_engine();
					e->parallel_thread_count(workers);
					e->execute(prelude);
					const auto holders = [&]() { const script_value held = e->get_variable("key"); return held.deref().get_storage().get<strong_ptr<script_array>>().use_count(); };
					std::string got;
					try { e->execute(body); } catch (const std::exception& ex) { got = ex.what(); }
					if (expected.empty()) { check_eq(expected, got, body); continue; }
					check_true(got.rfind(expected, 0) == 0, body + ": expected '" + expected + "', got '" + got + "'");
					const auto before = holders();
					try { e->execute(body.substr(body.find("parallel_"))); } catch (const std::exception&) {}
					check_eq(before, holders(), body);
				}
			}
		});

		// A worker reads a copy of what the body captures: a map asked for such a key by its identity finds what a plain loop finds, whichever side is captured
		test("a_captured_key_asked_by_its_identity_is_found", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; }
				class V { int a = 1; bool operator<(const V& o) { return a < o.a; } }
				class HashEq { int a = 1; int hash() { return a; } bool operator==(const HashEq& o) { return a == o.a; } }
				class HashOnly { int a = 1; int hash() { return a; } }
				array<int> prog = [3]; K gk; V gv; HashEq ge; HashOnly gh; string gs = "s";
				map<array<int>, int> ga; ga[prog] = 4; map<array<int>, int> none; map<V, int> gvm; gvm[gv] = 2; map<string, int> named = {"s": 1}; map<var, int> gany; gany[prog] = 1; gany[5] = 2;
				class One { array<int> ak = [1, 2]; map<array<int>, int> am; int z = 4;
					int find(const array<int>& k) { return am.has(k) ? 1 : 2; }
					int own() { return am.has(ak) ? 1 : 2; }
					int own_again() { return own() + 1; }
					int walked() { int n = 0; for (const auto& [k, v] : am) { n += am.has(k) ? 1 : 10; } return n; }
					int literal() { return am.has([1, 2]) ? 1 : z; }
					int asks(const map<array<int>, int>& m, const array<int>& k) { return m.has(k) ? 1 : 2; }
					int operator[](const array<int>& k) { return find(k); }
				}
				class Look { int v = 0; Look(const map<array<int>, int>& m, const array<int>& k) { v = m.has(k) ? 1 : 2; } }
				class Through { int v = 0; Through() { } Through(const array<int>& k, const One& o) { v = o.find(k); }
					int own(const One& o) { return o.own_again(); }
					int by(const array<int>& k, const One& o) { return o[k]; }
					int any(const array<int>& k, const var& o) { return o.find(k); }
					int each(const array<int>& k, const array<One>& os) { int n = 0; for (const One& o : os) { n = n * 10 + o.find(k); } return n; }
					int on(const array<int>& k, const One& o) { return by(k, o); }
					int asks(const array<int>& k, const One& o) { return asks_one(o, k); }
					int size(const One& o) { return o.am.size() + o.literal(); }
					int operator+(const One& o) { return o.own(); }
				}
				class Group { map<array<int>, int> am; Group(const array<int>& k) { add(k); } void add(const array<int>& k) { am[k] = 1; } }
				One one; one.am[one.ak] = 8; one.am[prog] = 9; array<One> many = [One(), One()]; many[1].am[prog] = 7;
				class Item {
					map<array<int>, int> am; map<K, int> km; map<V, int> vm; map<HashEq, int> em; map<HashOnly, int> hm; map<string, int> sm; map<array<int>, V> av;
					array<int> ak = [7]; K at; int n = 5; int out = 0;
					int find(const array<int>& k) { return am.has(k) ? 1 : 2; }
					int by_name() { return am.has(prog) ? 1 : 2; }
					int twice(const array<int>& k) { return find(k) + find(k); }
					int find_ga(const array<int>& k) { return ga.has(k) ? 1 : 2; }
					int own() { return am.has(ak) ? 1 : 2; }
					int operator[](const array<int>& k) { return am.has(k) ? 1 : 2; }
					int by_other(const array<int>& k, const Item& o, bool on) { return on ? o.by_other(k, o, false) : am.has(k) ? 1 : 2; }
					int either_own(const array<int>& k, bool on) { Item l; const Item& c = on ? l : this; return c.am.has(k) ? 1 : 2; }
					int either_field(const array<int>& k, bool on) { map<array<int>, int> l; const auto& c = on ? l : am; return c.has(k) ? 1 : 2; }
					int either_of(const array<int>& k, const Item& a, const Item& b, bool on) { const Item& c = on ? a : b; return c.am.has(k) ? 1 : 2; }
					int either_ga(const array<int>& k, const Item& a, bool on) { const auto& c = on ? a.am : ga; return c.has(k) ? 1 : 2; }
					map<array<int>, int>& part() { return am; }
					int by_part(const array<int>& k) { return part().has(k) ? 1 : 2; }
				}
				int asks(const map<array<int>, int>& m, const array<int>& k) { return m.has(k) ? 1 : 2; }
				int asks_one(const One& o, const array<int>& k) { return o.find(k); }
				int asks_ga(const array<int>& k) { return ga.has(k) ? 1 : 2; }
				int walked(const map<array<int>, int>& m) { int n = 0; for (const auto& [k, v] : m) { n += m.has(k) ? 1 : 10; } return n; }
				array<Item> xs = [Item(), Item()];
				for (Item& x : xs) { x.am[x.ak] = 1; x.sm[gs] = 1; x.vm[gv] = 1; x.em[ge] = 1; x.km[x.at] = 1; }
				xs[1].am[prog] = 2; xs[1].km[gk] = 1; xs[1].hm[gh] = 1; xs[1].av[prog] = gv; ga[xs[1].ak] = 5; one.am[xs[1].ak] = 6;
			)";
			const std::vector<std::string> bodies {
				"x.out = x.am.has(prog) ? 1 : 2;", "x.out = x.am.contains(prog) ? 1 : 2;", "x.out = x.am.get(prog, 3);", "x.out = x.am.has(prog) ? x.am[prog] : 3;",
				"x.am[prog] = 5;", "if (x.am.has(prog)) { x.am[prog] += 5; }", "x.am.remove(prog);", "x.am.erase(prog);", "if (x.av.has(prog)) { x.out = x.av[prog].a; }",
				"x.out = x.km.has(gk) ? 1 : 2;", "x.out = x.hm.has(gh) ? 1 : 2;",
				"x.out = ga.has(prog) ? 1 : 2;", "x.out = ga[prog];", "x.out = gany.has(prog) ? 1 : 2;",
				"x.out = one.am.has(prog) ? 1 : 2;", "x.out = many[1].am.has(prog) ? 1 : 2;", "x.out = one.am.has(one.ak) ? 1 : 2;",
				"x.out = ga.has(x.ak) ? 1 : 2;", "x.out = one.am.has(x.ak) ? 1 : 2;", "x.out = x.am.has(one.ak) ? 1 : 2;",
				// through a name, a parameter and a method
				"const auto& p = prog; x.out = x.am.has(p) ? 1 : 2;", "auto& m = x.am; x.out = m.has(prog) ? 1 : 2;", "const auto& m = x.am; x.out = m.has(prog) ? m[prog] : 3;",
				"const auto& o = one; x.out = o.am.has(x.ak) ? 1 : 2;", "x.out = x.find(prog);", "x.out = x.by_name();", "x.out = asks(x.am, prog);",
				"const auto& f = prog; x.out = x.find(f);", "x.out = x.twice(prog);", "x.out = x.find_ga(x.ak);",
				"One l; x.out = l.asks(x.am, prog);", "One l; x.out = l.asks(ga, x.ak);", "Item l; l.am[prog] = 1; x.out = l.by_other(prog, x, true);",
				// by an operator and by a constructor
				"x.out = x[prog];", "x.out = one[x.ak];", "x.out = Look(x.am, prog).v;", "x.out = Look(ga, x.ak).v;",
				// by a method of the captured object, which asks its own map
				"x.out = one.find(x.ak);", "x.out = one.find(prog);", "x.out = one.own();", "x.out = one.own_again();", "x.out = many[1].find(x.ak);", "x.out = asks_one(one, x.ak);",
				"x.out = asks_ga(x.ak);", "x.out = asks_ga(prog);", "x.out = asks(ga, x.ak);",
				// by a name that stands for either of two places, and by the object a bare method call runs on
				"x.out = x.either_own(prog, false);", "x.out = x.either_field(prog, false);", "Item l; x.out = l.either_of(prog, l, x, false);", "Item l; x.out = l.either_ga(x.ak, l, false);", "x.out = x.by_part(prog);",
				"x.out = (false ? x.am : ga).has(x.ak) ? 1 : 2;", "Item l; const auto& c = false ? l.am : ga; x.out = c.has(x.ak) ? 1 : 2;",
				// by what a method, an operator or a constructor runs on the captured object it is handed
				"x.out = Through(x.ak, one).v;", "x.out = Through(x.ak, many[1]).v;", "Through t; x.out = t.own(one);", "Through t; x.out = t.by(x.ak, one);", "Through t; x.out = t.any(x.ak, one);",
				"Through t; x.out = t.each(x.ak, many);", "Through t; x.out = t.on(x.ak, one);", "Through t; x.out = t.asks(x.ak, one);", "Through t; x.out = t + one;",
				// a key of one map asked of another
				"for (const auto& [k, v] : ga) { x.out += x.am.has(k) ? 1 : 10; }", "for (const auto& [k, v] : x.am) { x.out += ga.has(k) ? 1 : 10; }",
				// each side the element's or the body's own
				"x.out = x.am.has(x.ak) ? 1 : 2;", "x.out = x.own();", "x.out = asks(x.am, x.ak);", "x.out = x.km[x.at];", "auto& m = x.am; auto& k = x.ak; x.out = m[k];",
				"x.out = x.vm.has(gv) ? 1 : 2;", "x.out = x.em.has(ge) ? 1 : 2;", "x.out = x.sm.has(gs) ? 1 : 2;", "x.out = gvm.has(gv) ? 1 : 2;", "x.out = named[gs];", "x.out = gany.has(5) ? 1 : 2;", "x.out = gany.has(x.n) ? 1 : 2;",
				"x.out = none.has(x.ak) ? 1 : 2;", "x.out = ga.size() + one.am.size();", "x.out = ga.has([3]) ? 1 : 2;",
				// a copy the body makes is a key of its own, in a plain loop too
				"array<int> own = prog; x.out = x.am.has(own) ? 1 : 2;", "auto own = x.ak; x.out = ga.has(own) ? 1 : 2;", "map<array<int>, int> l = ga; x.out = l.has([3]) ? 1 : 2;",
				"map<array<int>, int> l; l[prog] = 1; x.out = l.has(prog) ? 1 : 2;", "map<array<int>, int> l; l[prog] = 1; auto& m = l; x.out = m.has(prog) ? 1 : 2;", "map<array<int>, int> l; l[prog] = 1; x.out = asks(l, prog);",
				"map<K, int> l; l[gk] = 1; x.out = l.has(gk) ? 1 : 2;", "map<array<int>, int> l; l[x.ak] = 1; x.out = l.has(x.ak) ? 1 : 2;",
				"Through t; x.out = t.size(one);", "One l; l.am[x.ak] = 1; x.out = Through(x.ak, l).v;", "One l; l.am[l.ak] = 1; Through t; x.out = t.own(l);", "One l; l.am[l.ak] = 1; Through t; x.out = t + l;",
				"x.out = x.either_own(x.ak, false);", "x.out = x.either_field(x.ak, false);", "Item l; l.am[prog] = 1; Item o; x.out = l.either_of(prog, o, l, false);", "Item l; l.am[prog] = 1; x.out = l.either_own(prog, false);", "Item l; l.am[prog] = 1; x.out = l.by_part(prog);",
				// a loop over a map is at that map's own keys
				"for (const auto& [k, v] : ga) { x.out += ga.has(k) ? 1 : 10; }", "for (const auto& [k, v] : ga) { const auto& q = k; x.out += ga[q]; }", "for (const auto& entry : ga) { x.out += ga.has(entry.first) ? 1 : 10; }",
				"for (auto [k, v] : ga) { x.out += ga.has(k) ? 1 : 10; }", "for (const auto& [k, v] : one.am) { x.out += one.am.has(k) ? 1 : 10; }", "x.out = walked(ga);", "x.out = walked(x.am);", "x.out = one.walked();", "x.out = one.literal();", "x.out = x.find(x.ak);", "x.out = x.twice(x.ak);",
				"One l; l.am[prog] = 1; x.out = l.find(prog);", "One l; l.am[l.ak] = 1; x.out = l.own();", "One l; map<array<int>, int> m; m[prog] = 1; x.out = l.asks(m, prog);",
				"One l; l.am[prog] = 1; x.out = one.asks(l.am, prog);", "Item l; l.am[prog] = 1; Item o; o.am[prog] = 1; x.out = l.by_other(prog, o, true);",
				"One l; l.am[prog] = 1; x.out = l[prog];", "map<array<int>, int> l; l[prog] = 1; x.out = Look(l, prog).v;", "Group g = Group(prog); x.out = g.am.has(prog) ? 1 : 2;", "Item l; l.am[prog] = 1; x.out = l.twice(prog);",
				"for (const auto& [k, v] : x.am) { x.out += x.am.has(k) ? 1 : 10; }", "const auto& m = ga; for (const auto& [k, v] : m) { x.out += m.has(k) ? 1 : 10; }",
			};
			const std::string shown = " return `${xs[0].out} ${xs[1].out} ${xs[1].am.size()} ${xs[1].am.has(prog)}`;";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				const auto ran = [&](const std::string& body) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					return e->execute(prelude + body + shown).to_string();
				};
				for (const std::string& body : bodies) {
					check_eq(ran("for (Item& x : xs) { " + body + " }"), ran("parallel_for (Item& x : xs) { " + body + " }"), std::to_string(workers) + " workers: " + body);
				}
			}
		});

		// A worker's copy of a captured array, map or object is, as a map's key, the program's own: found, stored and ordered as in a plain loop
		test("a_workers_copy_is_the_programs_key", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; int b = 2; } class T { string s = "t"; }
				class Root { map<array<int>, int> rm; map<T, int> rt; int asks(const array<int>& q) { return rm.has(q) ? rm[q] : -1; } }
				class Holder { map<array<int>, int> am; array<int> xs = [9]; }
				class E { map<array<int>, int> am; map<K, int> km; array<int> own; int o = 0; string t = ""; }
				class At { K at; int n = 0; } class In { K at; array<int> ak = [5]; }
				array<int> home = [1, 2]; array<array<int>> deep = [[1], [2], [3]]; K gk; array<K> gks = [K(), K(), K()]; array<T> gts = [T(), T()];
				map<array<int>, int> ga; ga[home] = 4; ga[deep[1]] = 5; for (int i = 0; i < 9; ++i) { ga[[i]] = 10 + i; } map<K, int> gkm; gkm[gk] = 7; gkm[gks[1]] = 8; map<T, int> gtm; gtm[gts[1]] = 2; gtm[gts[0]] = 3;
				map<string, map<array<int>, int>> by; by["a"] = {}; by["a"][home] = 3; Holder hold; hold.am[home] = 3; hold.am[hold.xs] = 2; map<array<int>, int> none;
				array<E> es; array<int> idx; array<shared_ptr<Root>> rs; array<K> vs; array<int> out;
				array<array<int>> rows; array<At> ats; array<In> ins; array<array<K>> grid;
				for (int i = 0; i < 6; ++i) { es.push(E()); es[i].own = [i]; idx.push(i); rs.push(make_shared<Root>()); vs.push(K()); out.push(0); rows.push([i]); ats.push(At()); ins.push(In()); grid.push([K(), K()]); }
				map<array<int>, int> gout; gout[out] = 3; gout[home] = 4; es[1].am[home] = 5; rs[1].rm[home] = 5; rs[3].rt[gts[1]] = 7;
				string order(const auto& m) { string s = ""; for (const auto& [k, v] : m) { s += `${v} `; } return s; }
				string orders = order(ga) + order(gkm) + order(gtm);
			)";
			const std::string shown = R"( string s = ""; gk.a = 7; vs[2].b = 8; home.push(3);
				for (const E& e : es) { s += `|${e.o} ${e.t == orders} ${e.am.has(home)} ${e.am.size()} ${e.km.has(gk)} ${e.km.has(gks[1])} ${e.km.size()}`; for (int j : idx) {
						s += ` ${e.km.has(vs[j]) ? 1 : 0}${e.am.has(rows[j]) ? 1 : 0}${e.km.has(ats[j].at) ? 1 : 0}${e.km.has(ins[j].at) ? 1 : 0}${e.am.has(ins[j].ak) ? 1 : 0}${e.km.has(grid[j][1]) ? 1 : 0}`; } }
				int n = 0; for (const E& e : es) { for (const auto& [k, v] : e.am) { n += k.size(); } for (const auto& [k, v] : e.km) { n += k.a * 100 + k.b * 1000; } } return s + ` ${n} ` + to_json(out);)";
			const std::vector<std::pair<std::string, std::string>> loops {
				{"for (int i : idx) { E& e = es[i]; ", "parallel_for (E& e, int i : es, idx) { "}, {"for (int i : idx) { const auto& r = rs[i]; ", "parallel_for (const auto& r, int i : rs, idx) { "},
				{"for (int i : idx) { K& v = vs[i]; E& e = es[i]; ", "parallel_for (K& v, E& e, int i : vs, es, idx) { "}, {"for (int i : idx) { array<int>& q = rows[i]; E& e = es[i]; ", "parallel_for (array<int>& q, E& e, int i : rows, es, idx) { "},
				{"for (int i : idx) { At& w = ats[i]; E& e = es[i]; ", "parallel_for (At& w, E& e, int i : ats, es, idx) { "}, {"for (int i : idx) { In& w = ins[i]; E& e = es[i]; ", "parallel_for (In& w, E& e, int i : ins, es, idx) { "},
				{"for (int lap = 0; lap < 2; ++lap) { for (int i : idx) { K& v = vs[i]; E& e = es[i]; ", "for (int lap = 0; lap < 2; ++lap) { parallel_for (K& v, E& e, int i : vs, es, idx) { "},
			};
			const std::vector<std::pair<size_t, std::string>> bodies {
				{0, "e.o = by.get(\"a\", none).has(home) ? 1 : 0;"}, {0, "const auto& c = hold; const auto& d = c.am; e.o = d.has(home) ? 1 : 0;"}, {0, "Holder l; e.o = (i > 2 ? l : hold).am.has(home) ? 1 : 0;"},
				{0, "e.t = order(ga) + order(gkm) + order(gtm);"}, {0, "map<array<int>, int> l; for (const auto& [k, v] : ga) { l[k] = v; } e.o = (l.has(home) ? 1 : 0) + (l.has(deep[1]) ? 2 : 0) + l.size() * 10;"},
				{0, "map<K, int> l; for (const auto& [k, v] : gkm) { l[k] = v; } e.o = (l.has(gk) ? 1 : 0) + (l.has(gks[1]) ? 2 : 0);"}, {0, "map<K, int> l; for (const K& k : gks) { l[k] = 1; } e.o = l.size() * 10 + (l.has(gks[2]) ? 1 : 0);"},
				{0, "map<array<int>, int> l; l[home] = 1; e.o = (l.has(home) ? 1 : 0) + (l.has(deep[0]) ? 2 : 0);"}, {0, "map<array<int>, int> l = ga; e.o = (l.has(home) ? 1 : 0) + l.size() * 10;"}, {0, "auto own = home; e.o = ga.has([1, 2]) || e.am.has(own) ? 1 : 0;"},
				{1, "auto s = r; out[i] = s->rm.has(home) ? s->rm[home] : -1;"}, {1, "shared_ptr<Root> s = r; out[i] = s->rm.has(home) ? 1 : 0;"}, {1, "auto s = r; out[i] = s->asks(home);"}, {1, "auto s = r; out[i] = s->rt.has(gts[1]) ? 1 : 0;"},
				{3, "e.am[q] = 1; e.o = e.am.has(q) ? 1 : 0; q.push(4);"}, {4, "e.km[w.at] = 1; e.o = e.km.has(w.at) ? 1 : 0; w.at.a = 9;"}, {5, "e.km[w.at] = 1; e.am[w.ak] = 1; e.o = e.km.has(w.at) && e.am.has(w.ak) ? 1 : 0; w.ak.push(4);"},
				{2, "e.km[v] = 1; e.o = e.km.has(v) ? 1 : 0;"}, {6, "e.km[v] = e.km.has(v) ? e.km[v] + 1 : 1; e.o = e.km[v]; }"}, {2, "e.km[v] = 1; v.a = 50 + i;"}, {2, "e.km[v] = 1; v = K(); v.a = 9;"}, {2, "map<K, int> l; l[v] = 1; e.o = l.has(v) ? 1 : 0;"},
			};
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				for (const auto& [loop, body] : bodies) {
					const auto ran = [&](const std::string& head) {
						auto e = make_engine();
						jai::stdlib::register_all(*e);
						e->parallel_thread_count(workers);
						try { return e->execute(prelude + head + body + " }" + shown).to_string(); } catch (const std::exception& ex) { return std::string(ex.what()); }
					};
					check_eq(ran(loops[loop].first), ran(loops[loop].second), std::to_string(workers) + " workers: " + body);
				}
			}
		});

		// The generator a worker draws from is the program's as a map's key; the draws themselves are the region's, so only what the maps answer is compared
		test("a_captured_random_is_the_programs_key", [this]() {
			const std::string prelude = R"(
				class E { map<random, int> rm; int found = 0; int made = 0; bool drew = false; }
				random rng(42); random other(1); array<E> es; for (int i = 0; i < 16; ++i) { es.push(E()); } es[0].rm[rng] = 77; es[3].rm[other] = 5;
				string shown() { string s = ""; for (const E& e : es) { s += `|${e.found} ${e.made} ${e.drew} ${e.rm.size()} ${e.rm.get(rng, -1)} ${e.rm.get(other, -1)}`; } return s; }
			)";
			const std::string body = "e.found = e.rm.has(rng) ? e.rm[rng] : e.rm.get(other, 0); e.rm[rng] = 99; map<random, int> own; own[rng] = 1; own[other] = 2; own[rng] += 1; e.made = own.size() * 10 + own[rng]; e.drew = rng.next_int(3, 4) >= 3; }";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				const auto ran = [&](const std::string& head) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					try { return e->execute(prelude + head + body + " es[5].rm.erase(rng); return shown();").to_string(); } catch (const std::exception& ex) { return std::string(ex.what()); }
				};
				check_eq(ran("for (E& e : es) { "), ran("parallel_for (E& e : es) { "), std::to_string(workers) + " workers");
			}
		});

		// A captured map's key an element holds too is the lanes' to write: the map finds it and its values are walked, what it holds is not read
		test("a_captured_key_an_element_holds_is_found_and_not_read", [this]() {
			const std::string prelude = R"(
				class K { int a = 1; int twice() { return a * 2; } } class E { array<int> own; K k; int o = 0; }
				array<E> es; array<K> ks; map<array<int>, int> ga; map<K, int> gk; map<K, int> gz; map<var, int> gv; array<int> idx; array<int> out;
				for (int i = 0; i < 4; ++i) { es.push(E()); es[i].own = [i]; es[i].k.a = i + 1; ks.push(K()); ks[i].a = i + 1; idx.push(i); out.push(0); }
				for (int i = 0; i < 4; ++i) { ga[es[i].own] = i + 1; gk[es[i].k] = i + 1; gz[ks[i]] = i + 1; gv[es[i].own] = i + 1; gv[es[i].k] = 10 * i; }
				string shown() { string s = ""; for (const E& e : es) { s += `${e.own} ${e.k.a} ${e.o};`; } for (const K& q : ks) { s += `${q.a} `; } return s + `${out}`; }
			)";
			const std::vector<std::pair<std::string, std::string>> loops {
				{"for (int i : idx) { E& e = es[i]; ", "parallel_for (E& e, int i : es, idx) { "}, {"for (int i : idx) { K& q = ks[i]; E& e = es[i]; ", "parallel_for (K& q, E& e, int i : ks, es, idx) { "},
				{"for (int i : idx) { const E& e = es[i]; ", "parallel_for (const E& e, int i : es, idx) { "},
			};
			const std::vector<std::pair<size_t, std::string>> same {
				{0, "e.own.push(9); int n = 0; for (const auto& [k, w] : ga) { n += w; } e.o = n;"}, {0, "e.own.push(9); e.o = ga.size() + (ga.has(e.own) ? 10 : 0) + ga[e.own] * 100;"},
				{0, "e.k.a = 50; int n = 0; for (const auto& en : gk) { n += en.second; } e.o = n + gk[e.k] * 100;"},
				{0, "e.k.a = 50; int n = 0; for (const auto& [k, w] : gk) { if (gk.has(e.k)) { n += w; } } e.o = n + gk.get(e.k, -1) * 100;"},
				{0, "e.k.a = 50; e.own.push(9); int n = 0; for (const auto& [k, w] : gv) { n += w; } e.o = n + (gv.has(e.own) ? 100 : 0) + (gv.has(e.k) ? 200 : 0) + gv[e.own] * 1000;"},
				{1, "q.a = 70; int n = 0; for (const auto& [k, w] : gz) { n += w; } e.o = n + (gz.has(q) ? 100 : 0) + gz[q] * 1000;"},
				{2, "int n = 0; for (const auto& [k, w] : gk) { n += k.a + k.twice(); } for (const auto& [k, w] : ga) { n += k.size() * 100; } out[i] = n + e.k.a;"},
				{0, "for (const auto& [k, w] : ga) { e.o += k.size(); }"},   // the body names no array of its element
			};
			const std::vector<std::pair<size_t, std::string>> raise {
				{0, "e.own.push(9); for (const auto& [k, w] : ga) { e.o += k.size(); }"}, {0, "e.own.push(9); for (const auto& [k, w] : ga) { e.o += k[0]; }"}, {0, "e.k.a = 50; for (const auto& [k, w] : gk) { e.o += k.a; }"},
				{0, "e.k.a = 50; for (const auto& [k, w] : gk) { e.o += k.twice(); }"}, {0, "e.k.a = 50; for (const auto& [k, w] : gk) { K copy = k; e.o += copy.a; }"},
				{0, "e.k.a = 50; for (const auto& en : gk) { e.o += en.first.a; }"}, {1, "q.a = 70; for (const auto& [k, w] : gz) { e.o += k.a; }"},
			};
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				const auto ran = [&](const std::string& head, const std::string& body) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					try { return e->execute(prelude + head + body + " }\nshown()").to_string(); } catch (const std::exception& ex) { return std::string(ex.what()); }
				};
				for (const auto& [loop, body] : same) { check_eq(ran(loops[loop].first, body), ran(loops[loop].second, body), std::to_string(workers) + " workers: " + body); }
				for (const auto& [loop, body] : raise) {
					const std::string got = ran(loops[loop].second, body);
					check_true(got.find("Read of an array the parallel loop writes (a body reads only its own element of it)") != std::string::npos, std::to_string(workers) + " workers: " + body + " -> " + got);
				}
			}
		});

		// An element whose handles lead back to it is refused beside a captured part, not walked without end
		test("handles_that_form_a_ring_are_refused_beside_a_captured_part", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			const std::string got = e->execute(R"(
				class K { int a = 1; } class N { K at; shared_ptr<N> next; int o = 0; } class H { K k; }
				string go() {
					array<shared_ptr<N>> ns = [make_shared<N>(), make_shared<N>()]; ns[0]->next = ns[1]; ns[1]->next = ns[0];
					H h; K& r = h.k; string s = "ran";
					try { parallel_for (shared_ptr<N>& e : ns) { e->o = e->next->o + r.a; } } catch (ex) { s = `${ex}`; }
					ns[0]->next = null;
					return s;
				}
				go())").to_string();
			check_true(got.find("parallel_for: element 0 (N) cannot be proven exclusive: field 'next' holds shared_ptr<N>") != std::string::npos, got);
		});

		// An array the loop writes that a map in an element holds as a key would be written by one lane while another reads the key
		test("a_written_array_that_is_a_key_is_refused", [this]() {
			const std::string prelude = R"(
				class E { map<array<int>, int> am; int got = 0; }
				array<E> es = [E(), E(), E(), E()]; array<int> out = [0, 0, 0, 0]; array<int> read = [1, 2, 3, 4]; array<int> ids = [0, 1, 2, 3];
			)";
			const std::string why = ", a key of the map<array<int>,int> in field 'am', and the loop writes it (a map finds such a key by its identity, so it holds the array itself: "
				"key by a value of the element, or write to an array that is no key)";
			const std::string walk = "for (const auto& [k, v] : e.am) { e.got = k[0] + k[3]; }";
			const std::vector<std::pair<std::string, std::string>> cases {
				{"es[1].am[out] = 1; parallel_for (E& e, int& o, int i : es, out, ids) { o = i + 5; " + walk + " }", "parallel_for: element 1 holds the array 'o' walks" + why},
				{"es[2].am[out] = 1; parallel_for (E& e, int i : es, ids) { out[i] = i + 5; " + walk + " }", "parallel_for: element 2 holds array 'out'" + why},
				{"es[2].am[out] = 1; parallel_for (int i, E& e : ids, es) { out[i] = i + 5; e.got = e.am.size(); }", "parallel_for: element 2 holds array 'out'" + why},
				{"es[1].am[read] = 1; parallel_for (E& e, int i : es, ids) { out[i] = read[i]; " + walk + " } return `${es[1].got} ${out}`;", "5 [1, 2, 3, 4]"},
				{"es[1].am[out] = 1; parallel_for (E& e, int i : es, ids) { out[i] = i + 5; e.got = 2; } return `${es[1].got} ${out}`;", "2 [5, 6, 7, 8]"},
				{"es[1].am[out] = 1; parallel_for (E& e, const int& o : es, out) { e.got = o; " + walk + " } return `${es[1].got} ${out}`;", "0 [0, 0, 0, 0]"},
			};
			for (const auto& [body, expected] : cases) {
				for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
					auto e = make_engine();
					e->parallel_thread_count(workers);
					std::string got;
					try { got = e->execute(prelude + body).to_string(); } catch (const std::exception& ex) { got = ex.what(); }
					check_true(got.rfind(expected, 0) == 0, std::to_string(workers) + " workers: " + body + ": expected '" + expected + "', got '" + got + "'");
				}
			}
		});

		// The look at a map's keys is decided by the declared types: a class without a map keyed by identity is proven as before
		test("only_a_map_keyed_by_identity_asks_for_the_walk", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(2);
			e->execute(R"(
				class K { int a = 1; }
				class V { int a = 1; bool operator<(const V& o) { return a < o.a; } }
				class C { int a = 1; int hash() { return a; } bool operator==(const C& o) { return a == o.a; } }
				class D : V { int b = 1; }
				class Plain { map<int, float> a; map<V, int> b; map<C, int> c; array<int> d; map<D, float> f; int out = 0; }
				class Lists { map<int, float> a; map<array<int>, int> b; int out = 0; }
				class Objects { map<K, int> b; int out = 0; }
				class Inside { array<Lists> rows; int out = 0; }
				array<Plain> ps = [Plain(), Plain()]; V v; ps[0].b[v] = 1; ps[1].b[v] = 1;
				parallel_for (Plain& p : ps) { for (const auto& [k, n] : p.b) { p.out += k.a; } }
			)");
			const auto slots = [&](const char* name) { return detail::engine_access::get_class_registry(*e).find_script_class(name)->string_reachable_slots().size(); };
			check_eq(size_t(0), slots("Plain"));
			check_eq(size_t(1), slots("Lists"));
			check_eq(size_t(1), slots("Objects"));
			check_eq(size_t(1), slots("Inside"));
			check_true(detail::engine_access::parallel_state(*e).element_shared_parts.empty(), "nothing noted");
			check_eq((int64_t)1, e->execute("ps[1].out").as_int());
		});

		// out[i] with i a loop variable writes disjoint slots, each where it stands: the ones before a failing element hold the serial loop's stores;
		// anything else writing or reading the written array elsewhere raises, and so do two elements carrying one index
		test("index_writes_land_on_disjoint_slots", [this]() {
			const std::string prelude = R"(
				array<int> order = [];
				for (int i = 0; i < 256; i++) { order.push((i * 37) % 256); }
				array<int> out = [];
				for (int i = 0; i < 256; i++) { out.push(0); }
				int sum() { int s = 0; for (int i = 0; i < 256; i++) { s += out[i] * (i + 1); } return s; }
			)";
			const std::vector<std::pair<std::string, std::string>> cases {
				{"parallel_for (int k : order) { out[k] = k * 2; } return sum();", "11184640"},
				{"parallel_for (int k : order) { out[k] += k; out[k]++; } return sum();", "5625216"},
				{"array<int> ks = order; parallel_for (auto& o, int k : order, ks) { out[k] = o + 1; } return sum();", "5625216"},
				{"int run() { array<int> local = [0, 0, 0, 0]; parallel_for (int k : [3, 1, 0, 2]) { local[k] = k + 10; } return local[0] * 1000 + local[3]; } return run();", "10013"},
				{"try { parallel_for (int k : order) { if (k == 100) { throw \"stop\"; } out[k] = 1; } } catch (err) { } int p = 0; while (order[p] != 100) { if (out[order[p]] != 1) { return `lost ${p}`; } p++; } return out[100] == 0 ? \"serial\" : \"ran past\";", "serial"},
				{"array<int> dup = [0, 1, 1, 2]; try { parallel_for (int k : dup) { out[k] = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: elements 1 and 2 write 'out' at the same index 1"},
				{"try { parallel_for (int k : order) { out[k] = out[0] + 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: array 'out' is written at "},
				{"try { parallel_for (int k : order) { k = k + 1; out[k] = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: body writes enclosing state 'out' at an index the body changes"},
				{"map<int, int> m = {0: 0}; try { parallel_for (int k : order) { m[k] = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: captured name 'm' is written at an index but is not an array"},
				{"try { parallel_for (int k : order) { order[k] = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: array 'order' is walked by 'k' and written at "},
				{"try { parallel_for (int k : order) { int j = k; out[j] = 1; } } catch (err) { return err; } return \"ran\";",
				 "parallel_for: body writes enclosing state 'out'"},
				// an index past the array raises the serial loop's text, and the slots before the failing element land
				{"array<int> past = [0, 1, 300, 2]; array<int> small = [0, 0, 0]; try { parallel_for (int k : past) { small[k] = 7; } } catch (err) { return `${err}|${small[0] * 10 + small[1]}`; } return \"ran\";",
				 "Array index 300 out of bounds for array of size 3|77"},
				{"array<int> small = [0, 0, 0]; try { parallel_for (int k = 0; k < 4; k++) { small[k] = 7; } } catch (err) { return `${err}|${(small[0] * 100 + small[1] * 10 + small[2])}`; } return \"ran\";",
				 "Array index 3 out of bounds for array of size 3|777"},
			};
			for (const auto& [body, expected] : cases) {
				for (bool vm : {false, true}) {
					for (size_t workers : {size_t(1), size_t(4)}) {
						auto e = make_engine();
						e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
						e->parallel_thread_count(workers);
						const std::string got = e->execute(prelude + body).to_string();
						check_true(got.rfind(expected, 0) == 0, std::string(vm ? "vm " : "interp ") + std::to_string(workers) + ": " + body + " -> " + got);
					}
				}
			}
		});

		// What a plain loop stores in out[i], a region's lanes store, whatever the array keeps, with a second region over the first one's stores, and a
		// reference the program holds to an element or into one follows it as it does under the plain loop
		test("lanes_store_in_an_array_what_a_plain_loop_stores", [this]() {
			const std::string prelude = R"(
				class Grain { float x = 0.0; int n = 0; bool lit = false; Grain() {} Grain(int i) { x = i * 0.5; n = i; lit = i % 3 == 0; } }
				class Leaf { string name = ""; array<int> veins = []; Leaf() {} Leaf(int i) { name = `leaf${i}`; veins.push(i); } }
				array<float> fs = []; array<int> ns = []; array<bool> bs = []; array<char> cs = []; array<string> ts = []; var vs = []; array<Grain> gs = [];
				array<Leaf> ls = []; array<math::vec3> ps = []; array<array<int>> rows = []; array<shared_ptr<Leaf>> hs = [];
				for (int i = 0; i < 64; ++i) {
					fs.push(i * 0.25); ns.push(i); bs.push(false); cs.push('z'); ts.push("same"); vs.push(null); gs.push(Grain(i)); ls.push(Leaf(i));
					ps.push(math::vec3(i, 0.0, 1.0)); rows.push([i]); hs.push(null);
				}
				array<float>& again = fs; string& held = ts[3]; Grain& grain = gs[3]; Leaf& leaf = ls[3]; float& x = gs[3].x; string& name = ls[3].name;
				string told() {
					string s = `${fs} ${ns} ${bs} ${cs} ${ts} ${vs} ${ps} ${rows}`;
					for (const Grain& g : gs) { s += ` ${g.x} ${g.n} ${g.lit}`; } for (const Leaf& l : ls) { s += ` ${l.name} ${l.veins}`; }
					for (const shared_ptr<Leaf>& h : hs) { s += h ? h.name : " -"; }
					return s + ` ${held} ${grain.x} ${leaf.name} ${x} ${name}`;
				}
			)";
			const char* const bodies[] = {
				"fs[i] = i * 0.5 + ns[(i * 7) % 64];",
				"ns[i] += i; ns[i]++; bs[i] = i % 3 == 0; if (i % 2 == 0) { cs[i] = 'a'; }",
				"ts[i] = `t${i}`; ts[i] += \"!\";",
				"ts[i] = \"one text\"; if (i % 2 == 0) { vs[i] = i; } else { vs[i] = \"another text\"; }",
				"gs[i] = Grain(gs[i].n + i);",
				"ls[i] = Leaf(ls[i].veins.size() + i);",
				"ps[i] = math::vec3(i, 1.0, 2.0); ps[i] *= 2.0; rows[i] = [i, i + 1];",
				"hs[i] = make_shared<Leaf>(i); fs[i] = again[i] + 1.0; gs[i] = Grain(i); ts[i] = `${i}`;",
			};
			for (const char* const body : bodies) {
				const auto twice = [&](const char* loop) {
					const std::string line = std::string(loop) + " (int i = 0; i < 64; ++i) { " + body + " } ";
					return prelude + line + line + "told()";
				};
				for (const bool vm : { false, true }) {
					const auto told = [&](const char* loop, size_t workers) {
						auto e = make_engine();
						e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
						jai::stdlib::register_all(*e);
						e->parallel_thread_count(workers);
						return e->execute(twice(loop)).to_string();
					};
					const std::string expected = told("for", 1);
					for (const size_t workers : { size_t(1), size_t(4), size_t(8) }) {
						check_eq(expected, told("parallel_for", workers), std::string(vm ? "vm " : "interp ") + std::to_string(workers) + ": " + body);
					}
				}
			}
		});

		// No lane copies an array it writes slot by slot or an input it folds: under a cap the arrays themselves nearly fill, eight lanes run
		test("lanes_copy_no_array_they_write", [this]() {
			for (const bool vm : { false, true }) {
				auto e = make_engine();
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				e->parallel_thread_count(8);
				e->memory_cap(1024 * 1024);
				check_eq(std::string("20000 19999.0"), e->execute(R"(
					array<float> out = []; for (int i = 0; i < 20000; ++i) { out.push(0.0); }
					parallel_for (int i = 0; i < 20000; ++i) { out[i] = i; }
					`${out.size()} ${out[19999]}`
				)").to_string(), vm ? "vm" : "interp");
			}
		});

		// References the program holds into the elements own none of them: the region works on the elements themselves, and each reference reads what it left
		test("references_the_program_holds_follow_the_elements_a_region_writes", [this]() {
			struct reference_case { const char* held; const char* shown; const char* code; };
			const reference_case cases[] = {
				{"float& r = ts[1].x; Tree& q = ts[1]; q.x += 0.5;", "r", "(Tree& t : ts) { t.x += 1.0; }"},
				{"float& r = ts[1].x; Tree& q = ts[1]; q.x += 0.5;", "r", "(Tree& t : ts) { t = Tree(t.x + 5.0); }"},
				{"Tree& q = ts[1]; Tree& r = ts[1]; q.x += 0.5; r.x += 0.5;", "r.x + q.x", "(Tree& t : ts) { t.n = \"seen\"; t.x += 1.0; }"},
				{"float& r = ns[1].x; Num& q = ns[1]; q.x += 0.5;", "r", "(Num& t : ns) { t = Num(t.x + 5.0); }"},
				{"float& r = ts[1].x; Tree& q = ts[1]; q.x += 0.5;", "r", "(int i = 0; i < 4; ++i) { ts[i] = Tree(i + 5.0); }"},
				{"float& r = ns[1].x; Num& q = ns[1]; q.x += 0.5;", "r", "(int i = 0; i < 4; ++i) { ns[i] = Num(i + 5.0); }"},
				{"string& r = ss[1]; string& q = ss[1]; r += \"r\"; q += \"q\";", "r + q", "(int i = 0; i < 4; ++i) { ss[i] = `${i}`; }"},
			};
			check_each(cases, [&](const reference_case& c) {
				for (const bool vm : { false, true }) {
					const auto told = [&](const char* loop, size_t workers) {
						auto e = make_engine();
						e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
						jai::stdlib::register_all(*e);
						e->parallel_thread_count(workers);
						return e->execute(std::string(R"(
							class Tree { float x = 0.0; string n = ""; Tree() {} Tree(float v) { x = v; } }
							class Num { float x = 0.0; Num() {} Num(float v) { x = v; } }
							array<Tree> ts = []; array<Num> ns = []; array<string> ss = [];
							for (int i = 0; i < 4; ++i) { ts.push(Tree(i)); ns.push(Num(i)); ss.push("same"); }
						)") + c.held + " " + loop + " " + c.code + " " + c.shown).to_string();
					};
					const std::string expected = told("for", 1);
					for (const size_t workers : { size_t(1), size_t(4) }) {
						check_eq(expected, told("parallel_for", workers), std::string(vm ? "vm " : "interp ") + std::to_string(workers) + ": " + c.held);
					}
				}
			});
		});

		// Nor do references into an array or a map an element holds: the element keeps its own, and a reference follows its entry through what a worker
		// inserts or erases beside it
		test("references_into_what_an_element_holds_are_no_owners_of_it", [this]() {
			const std::string text = "class Tree { float x = 0.0; string n = \"\"; } ", number = "class Tree { float x = 0.0; } ";
			const std::string yards = "class Yard { array<Tree> trees = [Tree(), Tree(), Tree(), Tree()]; array<string> names = [\"a\", \"b\", \"c\"]; map<string, float> sizes; map<string, Tree> named; } "
			                          "array<Yard> yards = [Yard(), Yard(), Yard(), Yard()]; for (Yard& y : yards) { y.sizes[\"a\"] = 1.0; y.sizes[\"b\"] = 2.0; y.named[\"a\"] = Tree(); } ";
			const std::string rows = "array<array<Tree>> rows = [[Tree(), Tree()], [Tree(), Tree()], [Tree(), Tree()]]; ";
			struct reference_case { std::string made; const char* held; const char* shown; const char* code; };
			const reference_case cases[] = {
				{text + yards, "Tree& r = yards[0].trees[3];", "r.x + yards[0].trees[3].x", "(Yard& y : yards) { y.trees[3].x += 1.0; }"},
				{text + yards, "", "yards[0].trees[3].x", "(Yard& y : yards) { y.trees[3].x += 1.0; }"},
				{number + yards, "Tree& r = yards[0].trees[3];", "r.x + yards[0].trees[3].x", "(Yard& y : yards) { y.trees[3].x += 1.0; }"},
				{text + rows, "Tree& r = rows[1][1];", "r.x + rows[1][1].x", "(array<Tree>& row : rows) { row[1].x += 1.0; }"},
				{text + yards, "Tree& r = yards[0].trees[2]; float& f = yards[0].trees[2].x; r.x += 0.5;", "r.x + f", "(Yard& y : yards) { y.trees.erase(0); y.trees[1].x += 5.0; }"},
				{text + yards, "string& r = yards[0].names[2]; r += \"!\";", "r + yards[0].names[1]", "(Yard& y : yards) { y.names.erase(0); y.names[1] += \"?\"; }"},
				{text + yards, "float& r = yards[0].sizes[\"b\"]; r += 0.5;", "r + yards[0].sizes[\"b\"]", "(Yard& y : yards) { y.sizes.erase(\"a\"); y.sizes[\"b\"] += 5.0; }"},
				{text + yards, "Tree& r = yards[0].named[\"a\"]; r.x += 0.5;", "r.x + yards[0].named[\"a\"].x", "(Yard& y : yards) { y.named[\"a\"].x += 1.0; }"},
			};
			for (const reference_case& c : cases) {
				for (const bool in_function : { false, true }) {
					for (const bool vm : { false, true }) {
						const auto told = [&](const char* loop, size_t workers) {
							auto e = make_engine();
							e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
							jai::stdlib::register_all(*e);
							e->parallel_thread_count(workers);
							const std::string body = std::string(c.held) + " " + loop + " " + c.code;
							return e->execute(c.made + (in_function ? "var f() { " + body + " return " + c.shown + "; } f()" : body + " " + c.shown)).to_string();
						};
						const std::string expected = told("for", 1);
						for (const size_t workers : { size_t(1), size_t(8) }) {
							check_eq(expected, told("parallel_for", workers), std::string(vm ? "vm " : "interp ") + std::to_string(workers) + ": " + c.held + " " + c.code);
						}
					}
				}
			}
		});

		// A lane touches only its own element of an array a lane writes, whatever name reaches it: a second name of the array, a method, a
		// constructor, a destructor or an operator that reads the program's name, a reference made before the loop to an element or into one.
		// An array no lane writes is read anywhere
		test("a_written_array_is_read_at_the_lanes_own_slot_alone", [this]() {
			const std::string prelude = R"(
				class Part { float w = 1.0; }
				class Tile {
					float x = 1.0;
					Part part;
					math::vec3 at = math::vec3(1.0, 1.0, 1.0);
					array<float> heat = [0.0, 0.0];
					string name = "t";
					float speed() { return x * 2.0; }
					void grow() { x += 1.0; }
					void spread(array<Tile>& all) { parallel_for (Tile& t : all) { t.heat[0] = heat[0] + 1.0; } }
					void level(array<Tile>& all) { parallel_for (Tile& t : all) { t.x = x + 1.0; } }
				}
				array<float> out;
				array<float> xs;
				array<var> anys;
				array<string> names;
				array<Tile> tiles;
				array<array<float>> rows;
				array<map<string, float>> maps;
				array<math::vec3> points;
				array<int> idx;
				for (int i = 0; i < 64; i++) {
					out.push(0.0); xs.push(1.0); anys.push(1.0); names.push("n"); tiles.push(Tile()); rows.push([0.0, 0.0]); idx.push(i); points.push(math::vec3(1.0, 1.0, 1.0));
					map<string, float> m = {"k": 1.0};
					maps.push(m);
				}
				float total(const array<float>& a) { float s = 0.0; for (const float& v : a) { s += v; } return s; }
				float total() { float s = 0.0; for (const Tile& t : tiles) { s += t.x; } return s; }
				float peek(int i) { return out[i]; }
				float deep(int i) { return peek(i); }
				class Reader { float look() { return out[3]; } }
				class Maker { float v = 0.0; Maker() { v = out[3]; } }
				class Init { float v = out[3]; }
				class Ender { float v = 0.0; ~Ender() { if (out[3] > 0.0) { v = 1.0; } } }
				class Op { float k = 0.0; float operator+(float a) { return a + out[3]; } }
			)";
			struct verdict_case { const char* code; std::vector<const char*> verdict; };
			const verdict_case refused[] = {
				// a second name
				{"void f(const array<float>& from, array<float>& to) { parallel_for (int i = 0; i < 64; i++) { to[i] = from[0] + 1.0; } } f(xs, xs);",
				 {"array 'to' is written at ", " and read as 'from' at ", "(a body touches only the slot it writes, to[i])"}},
				{"void f(const array<Tile>& from, array<Tile>& to) { parallel_for (int i = 1; i < 64; i++) { Tile t; t.x = from[i - 1].x; to[i] = t; } } f(tiles, tiles);",
				 {"array 'to' is written at ", " and read as 'from' at "}},
				{"void f(const array<float>& from, array<float>& to) { parallel_for (float& t : to) { t = from[0]; } } f(xs, xs);",
				 {"array 'from' is walked by 't', which may write it, and read at "}},
				{"void f(array<float>& a, array<float>& b) { array<int> other = idx; parallel_for (int i, int j : idx, other) { a[i] = 1.0; b[j] = 2.0; } } f(xs, xs);",
				 {"array 'b' is written at ", " and written as 'a' at "}},
				{"parallel_for (const float& x, int i : xs, idx) { xs[i] = x; }", {"array 'xs' is walked by 'x' and written at "}},
				// what the body calls
				{"parallel_for (int i = 0; i < 64; i++) { out[i] = deep(3); }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { out[i] = deep(i); }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { Reader r; out[i] = r.look(); }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { Maker m; out[i] = m.v; }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { Init m; out[i] = m.v; }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { Ender e; out[i] = 1.0; }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (int i = 0; i < 64; i++) { Op o; out[i] = o + 1.0; }", {"array 'out' is written at ", " and read at "}},
				{"parallel_for (float& o : out) { Reader r; o = r.look(); }", {"array 'out' is walked by 'o', which may write it, and read at "}},
				// a reference made before the loop, into an array the body writes at an index
				{"float& r = xs[3]; parallel_for (int i = 0; i < 64; i++) { xs[i] = r + 1.0; }", {"array 'xs' is written at ", " and its element 3 holds what 'r' names at "}},
				{"const float& r = xs[3]; parallel_for (int i = 0; i < 64; i++) { xs[i] = r + 1.0; }", {"array 'xs' is written at ", " and its element 3 holds what 'r' names at "}},
				{"var& r = anys[3]; parallel_for (int i = 0; i < 64; i++) { float v = r; anys[i] = v + 1.0; }", {"array 'anys' is written at ", " and its element 3 holds what 'r' names at "}},
				{"const string& r = names[3]; parallel_for (int i = 0; i < 64; i++) { names[i] = r + \"x\"; }", {"array 'names' is written at ", " and its element 3 holds what 'r' names at "}},
				{"Tile& r = tiles[3]; parallel_for (int i = 0; i < 64; i++) { Tile t; t.x = r.x + 1.0; tiles[i] = t; }", {"array 'tiles' is written at ", " and its element 3 reaches the object captured as 'r'"}},
				{"float& r = tiles[3].x; parallel_for (int i = 0; i < 64; i++) { Tile t; t.x = r + 1.0; tiles[i] = t; }", {"array 'tiles' is written at ", " and its element 3 holds what 'r' names at "}},
				{"Part& r = tiles[3].part; parallel_for (int i = 0; i < 64; i++) { Tile t; t.part.w = r.w + 1.0; tiles[i] = t; }", {"array 'tiles' is written at ", " and its element 3 reaches the object captured as 'r'"}},
				{"array<float>& r = rows[3]; parallel_for (int i = 0; i < 64; i++) { rows[i][0] = r[0] + 1.0; }", {"array 'rows' is written at ", " and its element 3 holds what 'r' names at "}},
				// and into one it walks
				{"float& r = xs[3]; parallel_for (float& v : xs) { v = r + 1.0; }", {"element 3 holds what 'r' names at "}},
				{"void f(const float& r, array<float>& a) { parallel_for (float& v : a) { v = r + 1.0; } } f(xs[3], xs);", {"element 3 holds what 'r' names at "}},
				{"for (const float& r : xs) { parallel_for (float& v : xs) { v = r + 1.0; } }", {"element 0 holds what 'r' names at "}},
				{"Tile& r = tiles[3]; parallel_for (Tile& t : tiles) { t.x = r.x + 1.0; }", {"element 3 reaches the object captured as 'r'"}},
				{"float& r = tiles[3].x; parallel_for (Tile& t : tiles) { t.x = r + 1.0; }", {"element 3 holds what 'r' names at "}},
				{"float& r = tiles[3].at.x; parallel_for (Tile& t : tiles) { t.at.x = r + 1.0; }", {"element 3 holds what 'r' names at "}},
				{"float& r = points[3].x; parallel_for (math::vec3& p : points) { p.x = r + 1.0; }", {"element 3 holds what 'r' names at "}},
				{"float& r = maps[3][\"k\"]; parallel_for (map<string, float>& m : maps) { m[\"k\"] = r + 1.0; }", {"element 3 holds what 'r' names at "}},
				{"Part& r = tiles[3].part; parallel_for (Tile& t : tiles) { t.part.w = r.w + 1.0; }", {"element 3 reaches the object captured as 'r'"}},
				{"void f(const array<float>& first, array<array<float>>& all) { parallel_for (array<float>& row : all) { row[0] = first[0]; } } f(rows[3], rows);", {"element 3 holds what 'first' names at "}},
				{"Tile& t3 = tiles[3]; const array<float>& h = t3.heat; parallel_for (Tile& t : tiles) { t.heat[0] = h[0]; }", {"element 3 holds what 'h' names at "}},
				{"array<array<array<float>>> g; for (int y = 0; y < 8; y++) { g.push([[0.0], [0.0]]); } array<array<float>>& plane = g[5]; const array<float>& h = plane[1]; parallel_for (array<array<float>>& p : g) { p[1][0] = h[0]; }",
				 {"element 5 holds what 'h' names at "}},
				{"float& r = xs[3]; float held() { return r; } parallel_for (float& v : xs) { v = held() + 1.0; }", {"element 3 holds what 'r' names at "}},
				// a field of the object the statement's method runs on, an element of the array
				{"tiles[3].spread(tiles);", {"element 3 holds what 'heat' names at "}},
				{"tiles[3].level(tiles);", {"element 3 holds what 'x' names at "}},
				{"float& r = xs[3]; parallel_for (float& o, int i : out, 5) { xs[i] = r; }", {"zipped array 2 is not an array"}},
				// the forms of the lane's own slot that write it in place
				{"parallel_for (int i = 0; i < 64; i++) { Tile& t = tiles[i]; t.x = 2.0; }", {"reference declaration would alias enclosing state 'tiles' (captured reads are read-only: a const reference reads it, and a loop that walks"}},
				{"parallel_for (int i = 0; i < 64; i++) { Tile t; tiles[i] = t; tiles[i].grow(); }", {"method 'grow' of 'Tile' writes its object, and captured 'tiles' is read-only"}},
			};
			check_each(refused, [&](const verdict_case& c) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					const std::string got = error_of(e, prelude + c.code);
					check_true(got.rfind("parallel_for: ", 0) == 0, std::string(c.code) + " -> " + got);
					for (const char* part : c.verdict) { check_true(got.find(part) != std::string::npos, std::string(c.code) + " -> " + got); }
				}
			});
			struct running_case { const char* code; double result; };
			const running_case runs[] = {
				// the lane's own slot, by either name
				{"void f(const array<float>& from, array<float>& to) { parallel_for (int i = 0; i < 64; i++) { to[i] = from[i] * 2.0; to[i] = from[i] + 1.0; } } f(xs, xs); return total(xs);", 192.0},
				{"void f(array<float>& a, array<float>& b) { parallel_for (int i = 0; i < 64; i++) { a[i] = 3.0; b[i] = b[i] + 5.0; } } f(xs, xs); return total(xs);", 512.0},
				{"void f(const array<Tile>& from, array<Tile>& to) { parallel_for (int i = 0; i < 64; i++) { Tile t; t.x = from[i].speed() + from[i].x; to[i] = t; } } f(tiles, tiles); return total();", 192.0},
				{"parallel_for (int i = 0; i < 64; i++) { Tile t; t.x = tiles[i].x + tiles[i].speed(); tiles[i] = t; } return total();", 192.0},
				// an array walked by a loop variable that writes none
				{"parallel_for (float& o, const float& v : out, xs) { o = v + xs[0]; } return total(out);", 128.0},
				{"parallel_for (float v, int i : xs, idx) { out[i] = v + xs[63 - i]; } return total(out);", 128.0},
				{"parallel_for (const Tile& t, int i : tiles, idx) { out[i] = t.x + tiles[63 - i].speed(); } return total(out);", 192.0},
				{"const array<float>& first = rows[0]; parallel_for (const array<float>& row, float& o : rows, out) { o = row[1] + first[0] + 1.0; } return total(out);", 64.0},
				// a reference into an array, or an element, no lane writes
				{"float& r = xs[3]; parallel_for (int i = 0; i < 64; i++) { out[i] = xs[i] + r; } return total(out);", 128.0},
				{"Tile& r = tiles[3]; parallel_for (int i = 0; i < 64; i++) { out[i] = tiles[i].x + r.x; } return total(out);", 128.0},
				{"const Tile& first = tiles[0]; parallel_for (int i = 1; i < 64; i++) { Tile t; t.x = first.x + 1.0; tiles[i] = t; } return total();", 127.0},
				{"class Field { array<Tile> held; float wind = 2.0; array<float> gusts = [1.0, 3.0]; void step() { parallel_for (Tile& t : held) { t.x += wind + gusts[1]; } } } Field f; f.held = tiles; f.step(); return f.held[9].x;", 6.0},
			};
			check_each(runs, [&](const running_case& c) {
				for (size_t workers : {size_t(1), size_t(4), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					check_eq(c.result, e->execute(prelude + c.code).as_float(), std::to_string(workers) + ": " + c.code);
				}
			});
		});

		test("an_array_the_loop_writes_is_not_read_through_what_holds_it", [this]() {
			const std::string prelude = R"(
				class Tree {
					array<float> bits;
					array<string> names;
					float x = 1.0;
					float first() { return bits[0]; }
				}
				class Yard {
					array<float> mine;
					array<Tree> trees;
					array<float> tags = [5.0, 6.0];
					float gravity = 2.0;
					float first() { return mine[0]; }
					float pull() { return gravity; }
					int count() { return trees.size(); }
				}
				array<float> z;
				array<string> words;
				array<int> idx;
				for (int i = 0; i < 16; ++i) { z.push(1.0); words.push("w"); idx.push(i); }
				array<float> out = z;
				array<array<float>> rows;
				array<Tree> trees;
				array<array<Tree>> groups;
				map<string, array<float>> named = {"a": z, "b": z};
				Yard yard;
				yard.mine = z;
				for (int i = 0; i < 16; ++i) { Tree t; t.bits = z; t.names = words; trees.push(t); rows.push(z); }
				yard.trees = trees;
				groups = [trees, trees];
				float total(const array<float>& a) { float s = 0.0; for (float v : a) { s += v; } return s; }
				float top(const array<float>& a) { return a[0]; }
			)";
			const char* const raised[] = {
				"parallel_for (float& v : rows[2]) { v = rows[2][0] + 1.0; }",
				"parallel_for (float& v : rows[2]) { v = cast<float>(rows[2].size()); }",
				"parallel_for (float& v : rows[2]) { const array<float>& row = rows[2]; v = row[0]; }",
				"parallel_for (float& v : rows[2]) { for (float f : rows[2]) { v += f; } }",
				"parallel_for (float& v : rows[2]) { for (const array<float>& row : rows) { v += row[0]; } }",
				"parallel_for (float& v : rows[2]) { v = top(rows[2]); }",
				"parallel_for (float& v : rows[2]) { v = rows[2] == z ? 1.0 : 2.0; }",
				"parallel_for (float& v : rows[2]) { array<array<float>> copy = rows; v = copy[1][0]; }",
				"const array<array<float>>& all = rows; parallel_for (float& v : rows[2]) { v = all[2][0]; }",
				"array<float>& row = rows[2]; parallel_for (int i = 0; i < 16; i++) { row[i] = rows[2][0] + 1.0; }",
				"parallel_for (float& v : yard.mine) { v = yard.mine[0] + 1.0; }",
				"parallel_for (float& v : yard.mine) { v = yard.first() + 1.0; }",
				"parallel_for (float& v : yard.mine) { Yard copy = yard; v = copy.gravity; }",
				"parallel_for (float& v : trees[2].bits) { v = trees[2].bits[0] + 1.0; }",
				"parallel_for (float& v : trees[2].bits) { v = trees[2].first() + 1.0; }",
				"Tree& t = trees[2]; parallel_for (float& v : trees[2].bits) { v = t.first() + 1.0; }",
				"parallel_for (float& v : yard.trees[2].bits) { v = yard.trees[2].bits[0] + 1.0; }",
				"parallel_for (Tree& t : yard.trees) { t.x = yard.trees[0].x + 1.0; }",
				"parallel_for (Tree& t : yard.trees) { t.x = cast<float>(yard.count()); }",
				"parallel_for (float& v : named[\"a\"]) { v = named[\"a\"][0] + 1.0; }",
			};
			check_each(raised, [&](const char* code) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					const std::string got = error_of(e, prelude + code);
					check_true(got.find("Read of an array the parallel loop writes (a body reads only its own element of it)") != std::string::npos, std::string(code) + " -> " + got);
				}
			});
			struct verdict_case { const char* code; const char* verdict; };
			const verdict_case parts[] = {
				{"parallel_for (const Tree& t, string& s : trees, trees[2].names) { s = `${t.x}`; }", "element 2 of the array 't' walks holds the array 's' walks (where a loop writes one of its arrays, no other may be a part of it)"},
				{"parallel_for (Tree& t, float& s : trees, trees[2].bits) { s = t.x; }", "element 2 of the array 't' walks holds the array 's' walks"},
				{"parallel_for (Tree& t, const float& s : trees, trees[2].bits) { t.x = s; }", "element 2 of the array 't' walks holds the array 's' walks"},
				{"parallel_for (float& v, int i : rows[2], idx) { v = 3.0; rows[i] = [1.0]; }", "element 2 of array 'rows' holds the array 'v' walks"},
				{"array<float>& row = rows[2]; parallel_for (const float& v, int i : row, idx) { rows[i] = [v]; }", "element 2 of array 'rows' holds the array 'v' walks"},
				{"array<string>& names = trees[2].names; parallel_for (const Tree& t, int i : trees, idx) { names[i] = `${t.x}`; }", "element 2 of the array 't' walks holds array 'names'"},
			};
			check_each(parts, [&](const verdict_case& c) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					const std::string got = error_of(e, prelude + c.code);
					check_true(got.find(c.verdict) != std::string::npos, std::string(c.code) + " -> " + got);
				}
			});
			struct running_case { const char* code; double result; };
			const running_case runs[] = {
				{"array<float>& row = rows[2]; parallel_for (int i = 0; i < 16; i++) { row[i] = rows[1][i] + 1.0; } return total(rows[2]);", 32.0},
				{"parallel_for (float& v : rows[2]) { v = rows[1][0] + cast<float>(rows.size()); } return total(rows[2]);", 272.0},
				// each region withholds another row of the statement's one copy
				{"for (int r = 1; r < 16; ++r) { parallel_for (float& v, int i : rows[r], idx) { v = rows[r - 1][i] + 1.0; } } return rows[15][3] + total(rows[0]);", 32.0},
				{"parallel_for (float& v : yard.mine) { v += yard.gravity + yard.pull() + yard.tags[1] + yard.trees[3].first(); } return total(yard.mine);", 192.0},
				{"parallel_for (Tree& t : yard.trees) { t.x += yard.gravity + yard.first() + t.first(); } return yard.trees[9].x;", 5.0},
				{"parallel_for (float& v : trees[2].bits) { v = trees[3].first() + trees[2].x; } return total(trees[2].bits) + total(trees[3].bits);", 48.0},
				{"parallel_for (float& v : yard.trees[2].bits) { v = yard.trees[3].first() + yard.trees[2].x; } return total(yard.trees[2].bits) + total(yard.trees[3].bits);", 48.0},
				{"parallel_for (float& v : groups[0][2].bits) { v = groups[0][3].first() + groups[0][2].x + groups[1][2].first(); } return total(groups[0][2].bits);", 48.0},
				{"parallel_for (float& v : named[\"a\"]) { v = named[\"b\"][0] + cast<float>(named.size()); } return total(named[\"a\"]);", 48.0},
				{"parallel_for (Tree& t : groups[0]) { t.x = groups[1][0].x + 1.0; } return groups[0][5].x;", 2.0},
				{"parallel_for (Tree& t, float& o : trees, out) { t.bits[1] = 3.0; o = t.bits[1] + t.x; } return total(out);", 64.0},
				{"parallel_for (const Tree& t, const float& v, int i : trees, trees[2].bits, idx) { out[i] = t.x + v; } return total(out);", 32.0},
				// the program's container has its array back, after a region that raised too
				{"try { parallel_for (float& v : rows[2]) { v = rows[2][0]; } } catch (e) { } rows[2].push(4.0); yard.mine = rows[2]; return total(yard.mine) + cast<float>(rows[2].size());", 37.0},
			};
			check_each(runs, [&](const running_case& c) {
				for (size_t workers : {size_t(1), size_t(4), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					check_eq(c.result, e->execute(prelude + c.code).as_float(), std::to_string(workers) + ": " + c.code);
				}
			});
		});

		test("admitted_self_method_call", [this]() {
			// parallel-method-admission ruling: a single-overload method touching
			// only element state is admitted in SAFE mode and dispatches via pinned
			// worker-private state (no wall error)
			auto e = make_engine();
			auto r = e->execute(R"(
				class Cell { int v = 0; int doubled() { return v * 2; } }
				var a = [];
				for (var i = 0; i < 32; i++) { auto c = Cell(); c.v = i; a.push(c); }
				parallel_for (auto& c : a) { c.v = c.doubled(); }
				return a[3].v * 1000 + a[31].v;
			)");
			check_eq((int64_t)6062, r.as_int());
		});

		test("admitted_method_deterministic_across_worker_counts", [this]() {
			int64_t first = 0;
			bool have_first = false;
			for (size_t workers : {1, 2, 4, 8}) {
				auto e = make_engine();
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					class Acc {
						int v = 0; int extra = 0;
						void bump(int by) { v = v + by; extra = this.helper(); }
						int helper() { return v * 3; }
					}
					var a = [];
					for (var i = 0; i < 100; i++) { auto c = Acc(); c.v = i; a.push(c); }
					parallel_for (auto& c : a) { c.bump(7); c.bump(1); }
					var t = 0;
					for (auto c : a) { t = t + c.v * 31 + c.extra; }
					return t;
				)");
				const int64_t s = r.as_int();
				if (!have_first) { first = s; have_first = true; }
				check_eq(first, s);
			}
		});

		test("custom_operator_refused_with_its_violation", [this]() {
			// an operator whose body the region cannot admit (here it writes enclosing state) stays unpinned: dispatching it raises
			// what its walk refused, and a custom op== never silently falls back to structural equality
			auto e = make_engine();
			auto r = e->execute(R"(
				int calls = 0;
				class Vec { int x = 0; function operator==(Vec other) { calls = calls + 1; return x == other.x; } }
				var a = [];
				for (var i = 0; i < 32; i++) { auto v = Vec(); v.x = i % 2; a.push(v); }
				auto probe = Vec();
				try { parallel_for (auto& v : a) { if (v == v) { v.x = 1; } } } catch (err) { return err; }
				return "no-error";
			)");
			auto msg = r.as<std::string>();
			check_true(msg.rfind("body writes enclosing state 'calls' in operator '==' of 'Vec' at 3:", 0) == 0, msg);
			// an implicit conversion into a typed slot is the class's to_int(), refused alike
			auto conversion = make_engine();
			auto c = conversion->execute(R"(
				int calls = 0;
				class Num { int v = 0; int to_int() { calls = calls + 1; return v; } }
				var a = [];
				for (var i = 0; i < 32; i++) { a.push(Num()); }
				try { parallel_for (auto& n : a) { int k = n; n.v = k + 1; } } catch (err) { return err; }
				return "no-error";
			)");
			auto conversion_msg = c.as<std::string>();
			check_true(conversion_msg.rfind("body writes enclosing state 'calls' in operator 'to_int' of 'Num' at 3:", 0) == 0, conversion_msg);
		});

		test("custom_arithmetic_comparison_and_unary_operators_run_through_their_pins", [this]() {
			// the region pins each operator of the element's class (its body walked like a method's, the objects it constructs
			// admitted with it): a worker dispatches it as the serial loop does
			auto e = make_engine();
			auto r = e->execute(R"(
				class Vo {
					int v = 1;
					Vo operator+(Vo o) { Vo r; r.v = v + o.v; return r; }
					bool operator<(Vo o) { return v < o.v; }
					Vo operator-() { Vo r; r.v = -v; return r; }
				}
				class Plain { int v = 1; }
				array<Vo> vs = [Vo(), Vo()];
				function t(function f) -> string { string r = "none"; try { f(); } catch (err) { r = err; } return r; }
				string a = t([&]() { parallel_for (auto& v : vs) { v = v + v; } });
				string c = t([&]() { parallel_for (auto& v : vs) { if (v < v) { v.v = 3; } } });
				string d = t([&]() { parallel_for (auto& v : vs) { v = -v; } });
				array<Plain> ps = [Plain(), Plain()];
				string p = t([&]() { parallel_for (auto& q : ps) { q.v = q.v + 1; } });
				`${a}|${c}|${d}|${p}|${ps[0].v}|${vs[0].v}|${vs[1].v}`;
			)");
			check_eq(std::string("none|none|none|none|2|-2|-2"), r.as<std::string>());
		});

		test("method_calls_fan_out_on_warm_names", [this]() {
			// A region of eight elements fans out to eight workers since the cost model took over the small-region cutoff; the
			// method call's user-accessor probe once interned _get_<name> from every worker at once and tore the interner
			// (0xC0000005 on both backends). The names are warm at admission and the interner is frozen, so Debug's frozen-miss
			// assert is the detector; the results are the serial loop's
			for (int round = 0; round < 8; ++round) {
				auto e = make_engine();
				e->parallel_thread_count(8);
				auto r = e->execute(R"(
					class Cell3 { int v = 0; int doubled() { return v * 2; } int plus(int k) { return v + k; } }
					var a3 = [];
					for (var i = 0; i < 8; i++) { auto c = Cell3(); c.v = i; a3.push(c); }
					parallel_for (auto& c : a3) { c.v = c.doubled() + c.plus(1); }
					var out = [];
					for (auto& c : a3) { out.push(c.v); }
					return out;
				)");
				const auto& out = r.as_array();
				check_eq((size_t)8, out.size());
				for (int64_t i = 0; i < 8; ++i) { check_eq(i * 2 + i + 1, out[static_cast<size_t>(i)].as_int(), "element " + std::to_string(i)); }
			}
		});

		test("parallel_bodies_read_the_enclosing_functions_locals", [this]() {
			// A body names locals of the function its statement runs in (a table, a scalar, a
			// string): the parser records their frame slots on the statement and the barrier
			// provisions from that frame, since no environment chain can see frame slots. No
			// global shares these names. A local that is the mutated range itself keeps the
			// aliasing rejection. Both backends.
			const char* src = R"(
				int run() {
					array<int> table = [10, 20, 30];
					int bias = 5;
					string tag = "ab";
					array<int> out = [0, 0, 0, 0];
					parallel_for (auto& o : out) { o = table[1] + bias + tag.size(); }
					return out[0] + out[3];
				}
				run();
			)";
			const char* aliased = R"(
				int run() {
					array<int> xs = [1, 2, 3, 4];
					parallel_for (auto& x : xs) { x = xs[0]; }
					return xs[3];
				}
				run();
			)";
			for (bool vm : {false, true}) {
				auto e = make_engine();
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				e->parallel_thread_count(4);
				check_eq((int64_t)54, e->execute(src).as_int(), vm ? "vm" : "interp");
				std::string text;
				try { e->execute(aliased); } catch (const std::exception& ex) { text = ex.what(); }
				check_true(text.find("array 'xs' is walked by 'x', which may write it, and read at") != std::string::npos,
				           std::string(vm ? "vm" : "interp") + ": aliasing the range through a local is rejected, got '" + text + "'");
			}
		});

		test("captured_names_keep_their_scope_in_method_pins", [this]() {
			// Binding control: a global palette read inside Cell.calc() and a
			// caller-local palette of the same name read in the parallel body. A pinned method
			// resolves its captures in the worker's method environment, the body in its own, so
			// both bindings survive: v gains calc()'s 1 + 1 and the body's 3 per round, 63 -> 75.
			// Both modes, both backends; the serial loop is the oracle.
			const char* src = R"(
				array<string> palette = ["x"];
				class Cell { int v = 0; Cell(int n) { v = n; } int calc() { return v + palette[0].size(); } }
				int run() {
					array<string> palette = ["yyy"];
					array<Cell> cells = [];
					for (int i = 0; i < 64; ++i) { cells.push(Cell(i)); }
					for (int round = 0; round < 3; ++round) {
						parallel_for (auto& cell : cells) { cell.v = cell.calc() + palette[0].size(); }
					}
					return cells[63].v;
				}
				run();
			)";
			for (bool vm : {false, true}) {
				auto e = make_engine();
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				e->parallel_thread_count(8);
				e->execution_budget(0);
				check_eq((int64_t)75, e->execute(src).as_int(), vm ? "vm" : "interp");
			}
		});

		test("pinned_methods_read_provisioned_captures_in_safe_mode", [this]() {
			// The safe-mode half of the string-table finding: calc() reads a captured string table
			// through the pin's environment, which must be the worker's provisioned borrow (the
			// live global's handle copied across threads tore the literal's count). The XTHREAD
			// canary build turns that copy into a deterministic abort, so this shape rides the
			// parallel suites there too.
			const char* src = R"(
				array<string> palette = ["x"];
				class Cell { int v = 0; Cell(int n) { v = n; } int calc() { return v + palette[0].size(); } }
				array<Cell> cells = [];
				for (int i = 0; i < 64; ++i) { cells.push(Cell(i)); }
				for (int round = 0; round < 3; ++round) { parallel_for (auto& cell : cells) { cell.v = cell.calc(); } }
				int total = 0; for (auto& cell : cells) { total += cell.v; }
				return total;
			)";
			for (bool vm : {false, true}) {
				for (int round = 0; round < 4; ++round) {
					auto e = make_engine();
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(8);
					e->execution_budget(0);
					check_eq((int64_t)2208, e->execute(src).as_int(), vm ? "vm" : "interp");
				}
			}
		});

		// a field beside its class's own accessor: the accessor answers where the body admits it (it calls it by name too), else the access is
		// refused as one with no field is; the raw field is never what `c.w` reads or stores
		test("a_field_beside_an_accessor_is_the_accessors_or_refused", [this]() {
			const std::string classes = "class G { int w = 1; int k = 2; int _get_w() { return 50 + k; } int bare() { return w; } int calc() { return this.w; } }"
			                            "class S { int w = 1; void _set_w(int v) { w = v * 2; } int bare() { return w; } void put(int v) { this.w = v; } } class D : G { int z = 1; }"
			                            "class B { int w = 1; int _get_w() { return w + 100; } void _set_w(int v) { w = v * 2; } int bare() { return w; } }"
			                            "array<G> gs = [G(), G(), G()]; array<S> ss = [S(), S(), S()]; array<B> bs = [B(), B(), B()]; array<D> ds = [D(), D(), D()]; array<int> out = [0, 0, 0]; G g;"
			                            "string t(function<string()> f) { try { return f(); } catch (e) { return `${e}`; } }";
			const std::string read = "only direct field access on class instances is allowed in a parallel body", store = "only direct field stores on class instances are allowed in a parallel body";
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = g.w; } return `${out}`;", read},
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = gs[i].w; } return `${out}`;", read},
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = ds[i].w; } return `${out}`;", read},
				{"parallel_for (int i = 0; i < 3; ++i) { G m; out[i] = m.w; } return `${out}`;", read},
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = gs[i].calc(); } return `${out}`;", read},
				{"parallel_for (auto& c : gs) { auto& r = c.w; c.k = r; } return `${gs[0].k}`;", read},
				{"parallel_for (auto& c : bs) { c.w += 1; } return `${bs[0].bare()}`;", read},
				{"parallel_for (auto& c : bs) { ++c.w; } return `${bs[0].bare()}`;", read},
				{"parallel_for (auto& c : ss) { c.w = 5; } return `${ss[0].bare()}`;", store},
				{"parallel_for (auto& c : ss) { c.put(5); } return `${ss[0].bare()}`;", store},
				{"parallel_for (auto& c : ss) { c.w += 5; } return `${ss[0].bare()}`;", store},
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = g._get_w() + g.w; } return `${out}`;", "[104, 104, 104]"},
				{"parallel_for (auto& c : gs) { auto& r = c.w; c.k = c._get_w() + r; } return `${gs[0].k}`;", std::string(detail::non_lvalue_reference_text)},
				{"parallel_for (auto& c : ss) { c._set_w(3); c.w = 6; } return `${ss[0].bare()}`;", "12"},
				{"parallel_for (int i = 0; i < 3; ++i) { out[i] = g.bare() + ss[i].w; } return `${out}`;", "[2, 2, 2]"},
				{"parallel_for (auto& c : gs) { c.w = 5; } return `${gs[0].bare()}`;", "5"},
			};
			for (const auto& [body, expected] : cases) {
				for (bool vm : {false, true}) {
					auto e = make_engine();
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(8);
					e->execution_budget(0);
					check_eq(expected, e->execute(classes + " t([&]() { " + body + " })").as_string(), (vm ? "vm: " : "interp: ") + body);
				}
			}
		});

		test("method_bodies_keep_the_runtime_walls", [this]() {
			// At 8 workers a sibling call spelled this.inner(), a field's method leaf.read() and an accessor this.x once asserted a
			// getter-id miss on the frozen interner, and a bare sibling call died on a dead strong_ptr block. The walk warms and pins,
			// the element proof detaches and the worker walls apply; each shape lands the same on both backends
			struct shape { const char* name; const char* definition; };
			const shape shapes[] = {
				{ "own_method", "class Cell { int v = 0; Cell(int n) { v = n; } int calc() { return v + 1; } }" },
				{ "nested_own_method", "class Cell { int v = 0; Cell(int n) { v = n; } int inner() { return v + 1; } int calc() { return inner(); } }" },
				{ "explicit_sibling_method", "class Cell { int v = 0; Cell(int n) { v = n; } int inner() { return v + 1; } int calc() { return this.inner(); } }" },
				{ "nested_field_method", "class Leaf { int n = 1; int read() { return n; } } class Cell { int v = 0; Leaf leaf = Leaf(); Cell(int n) { v = n; } int calc() { return v + leaf.read(); } }" },
				{ "chained_field_method", "class Leaf { int n = 1; int read() { return n; } } class Cell { int v = 0; Leaf leaf = Leaf(); Cell(int n) { v = n; } int calc() { return v + this.leaf.read(); } }" },
				{ "getter", "class Cell { int v = 0; Cell(int n) { v = n; } int _get_x() { return v; } int calc() { return this.x + 1; } }" },
				{ "getter_beside_its_field", "class Cell { int v = 0; Cell(int n) { v = n; } int _get_v() { return v; } int calc() { return this.v + 1; } }" },
				{ "setter_beside_its_field", "class Cell { int v = 0; Cell(int n) { v = n; } void _set_v(int n) { v = n; } int calc() { return this.v + 1; } }" },
				{ "literal_string", "class Cell { int v = 0; Cell(int n) { v = n; } int calc() { string text = \"x\"; return v + text.size(); } }" },
				{ "captured_string_table", "array<string> palette = [\"x\"]; class Cell { int v = 0; Cell(int n) { v = n; } int calc() { return v + palette[0].size(); } }" },
				{ "skipped_subtree", "array<int> steps = [1, 2]; class Cell { int v = 0; Cell(int n) { v = n; } int twice() { return v * 2; } int calc() { int s = v; for (auto p : steps) { s = s + this.twice(); } return s; } }" },
				{ "new_argument", "class Box { int n = 0; Box(int k) { n = k; } } class Cell { int v = 0; Cell(int n) { v = n; } int twice() { return v * 2; } int calc() { Box b = new Box(this.twice()); return b.n; } }" },
			};
			const std::map<std::string, std::string> expected = {
				{ "own_method", "value 2208" },
				{ "nested_own_method", "value 2208" },
				{ "explicit_sibling_method", "value 2208" },
				{ "nested_field_method", "value 2208" },
				{ "chained_field_method", "value 2208" },
				{ "getter", "error only direct field access on class instances is allowed in a parallel body" },
				{ "getter_beside_its_field", "error only direct field access on class instances is allowed in a parallel body" },
				{ "setter_beside_its_field", "error only direct field stores on class instances are allowed in a parallel body" },
				{ "literal_string", "value 2208" },
				{ "captured_string_table", "value 2208" },
				{ "skipped_subtree", "value 252000" },
				{ "new_argument", "value 16128" },
			};
			const char* driver = " array<Cell> cells = []; for (int i = 0; i < 64; ++i) { cells.push(Cell(i)); }"
			                     " for (int round = 0; round < 3; ++round) { parallel_for (auto& cell : cells) { cell.v = cell.calc(); } }"
			                     " int total = 0; for (auto& cell : cells) { total += cell.v; } return total;";
			for (const shape& sh : shapes) {
				std::string seen[2];
				for (bool vm : {false, true}) {
					auto e = make_engine();
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(8);
					e->execution_budget(0);
					std::string out;
					try { out = "value " + std::to_string(e->execute(std::string(sh.definition) + driver).as_int()); }
					catch (const std::exception& ex) { out = std::string("error ") + ex.what(); }
					seen[vm ? 1 : 0] = out;
				}
				check_eq(seen[0], seen[1], std::string(sh.name) + ": both backends land the same");
				auto want = expected.find(sh.name);
				check_true(want != expected.end(), std::string(sh.name) + " has an expectation");
				if (want != expected.end()) {
					check_true(seen[0].rfind(want->second, 0) == 0, std::string(sh.name) + ": expected '" + want->second + "', got '" + seen[0] + "'");
				}
			}
		});

		// Runs src serially (parallel_for spelled for) on the interpreter, then in parallel at 1, 3 and 8 workers on both backends:
		// every run returns the serial value
		auto parallel_matches_serial = [this](const std::string& src, const std::string& label) {
			std::string serial_src = src;
			for (size_t at = serial_src.find("parallel_for"); at != std::string::npos; at = serial_src.find("parallel_for", at)) { serial_src.replace(at, 12, "for"); }
			std::string expected;
			{
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(jai::backend_type::interpreter);
				expected = e->execute(serial_src).to_string();
			}
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(3), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(workers);
					e->execution_budget(0);
					std::string got;
					try { got = e->execute(src).to_string(); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
					check_eq(expected, got, label + (vm ? " vm " : " interp ") + std::to_string(workers) + " workers");
				}
			}
		};
		auto parallel_error = [this](const std::string& src, bool vm) -> std::string {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
			e->parallel_thread_count(8);
			e->execution_budget(0);
			try { e->execute(src); } catch (const std::exception& ex) { return ex.what(); }
			return "no error";
		};

		test("bodies_construct_script_classes", [parallel_matches_serial]() {
			// hits[r] = Hit(...): every worker constructs into the slot its element names; the constructor builds a nested object,
			// reads a captured global and calls a script function and a math builtin, and the strings it mints are its own
			parallel_matches_serial(R"(
				float SCALE = 0.5;
				string PREFIX = "hit-";
				float spread(float d) { return d * SCALE + math::sqrt(d); }
				class Vec { float x = 0.0; float y = 0.0; Vec() {} Vec(float a, float b) { x = a; y = b; } }
				class Hit {
					int id = -1;
					float dist = 0.0;
					Vec at;
					string tag = PREFIX;
					Hit() {}
					Hit(int i, float d) { at = Vec(d, spread(d)); id = i; dist = d; tag = tag + to_string(i); }
					float score() { return dist + at.y + tag.size(); }
				}
				array<int> rays;
				for (int i = 0; i < 300; ++i) { rays.push(i); }
				array<Hit> hits;
				for (int i = 0; i < 300; ++i) { hits.push(Hit()); }
				float total = 0.0;
				for (int round = 0; round < 3; ++round) {
					parallel_for (int r : rays) { hits[r] = Hit(r + round, r * 0.25); }
					for (auto& h : hits) { total += h.score(); }
				}
				to_string(total) + " " + hits[17].tag + " " + to_string(hits[299].at.y);
			)", "Hit example");
		});

		test("every_construction_form_runs_in_a_body", [parallel_matches_serial]() {
			// Name n(args), Name n;, Name(args), new Name(args), a class without a constructor whose field initializers read
			// captured globals, a delegating constructor, a base constructed with arguments and one default-constructed, a
			// method on the new object, a construction nested in another constructor, and the implicit conversions into typed
			// slots: a converting constructor (a declaration, an argument, a return), to_int, to_float, to_char, to_bool and to_string, and
			// an object's text after a string literal
			parallel_matches_serial(R"(
				float SCALE = 3.0;
				string LABEL = "cell";
				float twice(float v) { return v * 2.0; }
				class Base { int base_v = 1; string name = LABEL; Base() {} Base(int b) { base_v = b; } }
				class Mixin { int m = 4; }
				class Inner : Base, Mixin {
					float w = SCALE * 2.0;
					Inner() : super(5) {}
					Inner(float a) : super(cast<int>(a)) { w = twice(a) + m; }
					Inner(float a, float b) : this(a + b) { w = w + 1.0; }
					float score() { return w + base_v + name.size(); }
				}
				class Plain { float p = SCALE; array<int> list = [1, 2, 3]; string s = `${LABEL}!`; }
				class Outer {
					Inner in;
					Plain pl;
					int tally = 0;
					Outer(int k) { in = Inner(cast<float>(k), 1.0); tally = k + in.base_v; }
				}
				class Box { int n = 0; Box(int a) { n = a * 2; } }
				int unbox(Box b) { return b.n; }
				Box boxed(int a) { return a + 1; }
				class Num {
					int v = 0;
					Num(int a) { v = a; }
					int to_int() { return v + 100; }
					float to_float() { return v * 0.5; }
					char to_char() { return 'a'; }
					bool to_bool() { return v % 2 == 0; }
					string to_string() { return `n${v}`; }
				}
				array<int> xs;
				for (int i = 0; i < 200; ++i) { xs.push(i); }
				array<float> out;
				for (int i = 0; i < 200; ++i) { out.push(0.0); }
				array<shared_ptr<Inner>> handles;
				for (int i = 0; i < 200; ++i) { handles.push(null); }
				parallel_for (auto& x : xs) {
					Outer o(x);
					Plain p;
					Inner q;
					shared_ptr<Inner> h = new Inner(cast<float>(x));
					handles[x] = new Inner(cast<float>(x), 2.0);
					Box bx = x;
					Box rb = boxed(x);
					Num nm = Num(x);
					int ni = nm;
					float nf = nm;
					char nc = nm;
					bool nb = nm;
					string ns = nm;
					string label = `#${nm}`;
					out[x] = o.in.score() + o.tally + p.p + p.list.size() + p.s.size() + q.score() + h->score() + Inner(1.0).score() +
					         bx.n + unbox(x) + rb.n + ni + nf + (nc == 'a' ? 1 : 0) + (nb ? 1 : 0) + ns.size() + label.size();
				}
				float total = 0.0;
				for (float v : out) { total += v; }
				for (auto& h : handles) { total += h->score(); }
				to_string(total);
			)", "construction forms");
		});

		test("conversions_reach_every_class_a_body_can_hold", [this, parallel_matches_serial, parallel_error]() {
			// a body converts an instance it reaches by any road: a captured object, a captured var holding one, a captured
			// subclass instance, a field of a field of the element (a condition too), a value an admitted function returns and an element of a var
			// array mixing classes, and an instance a captured array or map holds; each converts as the serial loop does. An element
			// whose var field holds one is refused before any element runs
			const std::string classes = R"(
				class Num {
					int v = 3;
					Num() {}
					Num(int a) { v = a; }
					int to_int() { return v + 100; }
					bool to_bool() { return v > 4; }
					string to_string() { return `n${v}`; }
				}
				class Sub : Num { Sub() { v = 9; } }
				class Tip { int t = 1; bool to_bool() { return t > 0; } }
				class Inner { Num n = Num(4); Tip tip; }
				class Outer { Inner in; }
				Num make(int a) { Num r(a); return r; }
				Num capnum = Num(8);
				var capvar = Num(2);
				Sub capsub;
				array<int> xs; for (int i = 0; i < 200; ++i) { xs.push(i); }
				array<int> out; for (int i = 0; i < 200; ++i) { out.push(0); }
				array<Outer> outers; for (int i = 0; i < 200; ++i) { outers.push(Outer()); }
				var mixed = []; for (int i = 0; i < 200; ++i) { if (i % 2 == 0) { mixed.push(Num(i)); } else { mixed.push(Sub()); } }
			)";
			parallel_matches_serial(classes + R"(
				parallel_for (auto& x : xs) {
					int a = capnum; int b = capvar; int c = capsub; int d = make(x); bool e = make(x); string f = capvar;
					x = a + b + c + d + (e ? 1 : 0) + f.size();
				}
				parallel_for (auto& w : outers) { int k = w.in.n; bool t = w.in.n; if (w.in.tip) { k = k + 2; } w.in.n.v = k + (t ? 1 : 0); }
				parallel_for (auto& m : mixed) { int k = m; string s = m; m.v = k + s.size(); }
				int total = 0;
				for (int v : xs) { total += v; }
				for (auto& w : outers) { total += w.in.n.v; }
				for (auto& m : mixed) { total += m.v; }
				to_string(total);
			)", "conversion roads");
			parallel_matches_serial(classes + R"(
				array<Num> caps = [Num(5), Num(6)];
				map<string, Num> named = {"a": Num(7)};
				parallel_for (int x : xs) { int k = caps[x % 2]; int j = named["a"]; out[x] = k + j + caps[1].v + named["a"].to_int(); }
				int total = 0;
				for (int v : out) { total += v; }
				to_string(total);
			)", "captured containers of instances");
			struct refusal { const char* name; const char* source; const char* text; };
			const refusal refusals[] = {
				{ "captured handles", "array<shared_ptr<Num>> hs = [make_shared<Num>(1)]; parallel_for (int x : xs) { out[x] = hs[0].v; }",
				  "parallel_for: captured name 'hs' is not value-semantic (a shared_ptr in a container)" },
				{ "captured table store", "array<Num> caps = [Num(5)]; parallel_for (int x : xs) { caps[0].v = x; }",
				  "parallel_for: member store reaches captured state 'caps' (captured reads are read-only)" },
				{ "var field", "class Holder { var f = 0; } array<Holder> hs; for (int i = 0; i < 8; ++i) { Holder h; h.f = Num(i); hs.push(h); } parallel_for (auto& h : hs) { int k = h.f; h.f = k; }",
				  "parallel_for: element 0 (Holder) cannot be proven exclusive: field 'f' holds var" },
			};
			for (const refusal& r : refusals) {
				for (bool vm : {false, true}) {
					const std::string got = parallel_error(classes + r.source, vm);
					check_true(got.rfind(r.text, 0) == 0, std::string(r.name) + (vm ? " vm" : " interp") + ": expected '" + r.text + "', got '" + got + "'");
				}
			}
		});

		test("math_vectors_are_values_to_the_element_and_capture_proofs", [this, parallel_matches_serial, parallel_error]() {
			// A math vector is a value: an array of them, a class holding them (at any depth) and a var array of them bind in place,
			// even when every element shares one node (pushed copies of one instance), and a captured vector, or a container of
			// them, reads its components through a worker's own copy; a captured vector is still read-only
			const std::string decls = R"(
				using math::vec2; using math::vec3; using math::ivec2; using math::color;
				class P { vec2 pos; vec2 vel = vec2(1.0, 0.5); }
				class Holder { P p; vec3 v3; ivec2 cell = ivec2(1, 2); color c = color(0.1, 0.2, 0.3, 1.0); }
				vec2 gravity = vec2(0.0, -2.0);
				array<vec2> table = [vec2(1, 2), vec2(3, 4)];
				map<string, vec2> named = {"a": vec2(5, 6)};
				P proto;
				Holder h0;
				vec2 one = vec2(1.0, 1.0);
				array<P> ps; array<Holder> hs; array<vec2> pts; var boxed = []; array<float> outs;
				for (int i = 0; i < 200; ++i) { ps.push(proto); hs.push(h0); pts.push(one); boxed.push(one); outs.push(0.0); }
			)";
			parallel_matches_serial(decls + R"(
				parallel_for (auto& p : ps) { p.vel += gravity; p.pos += p.vel; }
				parallel_for (auto& q : pts) { q.x += 1.0; q += table[1]; }
				parallel_for (auto& h : hs) { h.p.pos += h.p.vel; h.v3 = h.v3 + vec3(1.0, 2.0, 3.0); h.cell.y += 1; h.c.r = 0.9; }
				parallel_for (auto& b : boxed) { b += vec2(0.5, 0.5); }
				parallel_for (int i = 0; i < 200; ++i) { outs[i] = pts[i].x + gravity.y + table[0].x + named["a"].y; }
				to_string(ps[199].pos) + to_string(proto.pos) + to_string(pts[0]) + to_string(one) + to_string(hs[7].p.pos) + to_string(hs[7].cell) +
					to_string(hs[7].c) + to_string(h0.c) + to_string(boxed[3]) + to_string(outs[5]);
			)", "math vectors");
			for (bool vm : {false, true}) {
				const std::string got = parallel_error(decls + "parallel_for (auto& o : outs) { gravity.x = o; }", vm);
				check_eq(std::string("parallel_for: member store reaches captured state 'gravity' (captured reads are read-only) at 13:44"), got, vm ? "vm" : "interp");
			}
		});

		test("enum_values_are_values_to_the_element_and_capture_proofs", [this, parallel_matches_serial]() {
			// An enum's value is a value: a class whose fields hold one (itself, in a nested class, in an array or a map) is a flat
			// value class to every proof that asks, the range's in place and by value, a zipped array's, the transform's, a reduce
			// input's and a captured object's or container's
			const std::string decls = R"(
				enum Verdict { fail, pass }
				class WithEnum { float m = 0.0; Verdict v = Verdict::fail; }
				class Outer { WithEnum e; int k = 2; }
				class Holds { array<Verdict> vs = [Verdict::pass]; map<Verdict, int> counts = {Verdict::pass: 1}; int k = 0; }
				array<WithEnum> es; array<Outer> os; array<Holds> hs; var boxed = []; array<int> ks; array<float> outs;
				for (int i = 0; i < 200; ++i) {
					WithEnum w; w.m = i; if (i % 3 == 0) { w.v = Verdict::pass; }
					es.push(w); os.push(Outer()); hs.push(Holds()); boxed.push(w); ks.push(i); outs.push(0.0);
				}
				WithEnum proto;
				array<WithEnum> table = [WithEnum(), WithEnum()];
			)";
			parallel_matches_serial(decls + R"(
				parallel_for (auto& x : es) { x.m += 1.0; if (x.v == Verdict::pass) { x.v = Verdict::fail; } else { x.v = Verdict::pass; } }
				parallel_for (auto& o : os) { o.e.m += o.k; o.e.v = Verdict::pass; }
				parallel_for (auto& h : hs) { h.vs.push(Verdict::fail); h.counts[Verdict::fail] = h.vs.size(); h.k += 1; }
				parallel_for (auto& b : boxed) { b.m += 2.0; }
				parallel_for (WithEnum x : es) { x.m += 1.0; }
				parallel_for (int i = 0; i < 200; ++i) { outs[i] = es[i].m + table[1].m + (proto.v == Verdict::fail ? 1.0 : 0.0); }
				array<float> ms = parallel_transform(es, [](WithEnum x) -> float { return x.v == Verdict::pass ? x.m : -x.m; });
				float total = parallel_reduce(es, 0.0, [](float a, WithEnum x) -> float { return a + x.m; }, [](float a, float b) -> float { return a + b; });
				int passes = 0;
				for (auto& x : es) { if (x.v == Verdict::pass) { passes += 1; } }
				to_string(passes) + " " + to_string(os[7].e.m) + " " + to_string(hs[3].counts[Verdict::fail]) + " " + to_string(boxed[5].m) + " " +
					to_string(outs[9]) + " " + to_string(ms[4]) + " " + to_string(total);
			)", "enum fields");
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					e->parallel_thread_count(workers);
					check_eq(std::string("39800.0"), e->execute(decls + R"(
						parallel_for (auto& k, auto& x : ks, es) { x.m += k; }
						float sum = 0.0;
						for (auto& x : es) { sum += x.m; }
						to_string(sum);
					)").to_string(), std::string("zipped ") + (vm ? "vm " : "interp ") + std::to_string(workers));
				}
			}
		});

		test("unproven_elements_name_their_class_field_and_shape", [this, parallel_error]() {
			// An element the proof cannot make exclusive is named by the class of the object it holds and the first field, through a
			// nested class, that keeps that class from holding values only, with the field's declared type; the range, a zipped
			// array and a reduce input alike
			const std::string classes = R"(
				class Node { var payload = 0; }
				class Link { shared_ptr<Node> next; int k = 0; }
				class Inner { int depth = 1; weak_ptr<Node> back; }
				class Wrap { Inner in; int k = 0; }
				class Calls { int k = 0; function<int(int)> f; }
				class Derived : Link { int extra = 0; }
				array<int> ks = [1, 2];
			)";
			const std::string tail = " (only value-semantic shapes are: primitives, strings, math vectors, value containers, flat value-class instances and distinct handles to them)";
			const std::pair<const char*, std::string> cases[] = {
				{ "array<Node> xs = [Node(), Node()]; parallel_for (auto& x : xs) { x.payload = 1; }",
				  "parallel_for: element 0 (Node) cannot be proven exclusive: field 'payload' holds var" + tail },
				{ "array<Link> xs = [Link(), Link()]; parallel_for (auto& x : xs) { x.k = 1; }",
				  "parallel_for: element 0 (Link) cannot be proven exclusive: field 'next' holds shared_ptr<Node>" + tail },
				{ "array<Wrap> xs = [Wrap(), Wrap()]; parallel_for (auto& x : xs) { x.k = 1; }",
				  "parallel_for: element 0 (Wrap) cannot be proven exclusive: field 'in.back' holds weak_ptr<Node>" + tail },
				{ "array<Calls> xs = [Calls(), Calls()]; parallel_for (auto& x : xs) { x.k = 1; }",
				  "parallel_for: element 0 (Calls) cannot be proven exclusive: field 'f' holds function<int(int)>" + tail },
				{ "var xs = [Derived(), Derived()]; parallel_for (auto& x : xs) { x.extra = 1; }",
				  "parallel_for: element 0 (Derived) cannot be proven exclusive: field 'next' holds shared_ptr<Node>" + tail },
				{ "array<Link> xs = [Link(), Link()]; parallel_for (auto& k, auto& x : ks, xs) { x.k = k; }",
				  "parallel_for: zipped array 2 element 0 (Link) cannot be proven exclusive: field 'next' holds shared_ptr<Node>" },
				{ "array<Link> xs = [Link(), Link()]; int t = parallel_reduce(xs, 0, [](int a, Link x) -> int { return a + x.k; }, [](int a, int b) -> int { return a + b; });",
				  "parallel_reduce: input element 0 (Link) cannot be proven exclusive: field 'next' holds shared_ptr<Node>" },
			};
			for (const auto& [source, expected] : cases) {
				for (bool vm : {false, true}) {
					check_eq(expected, parallel_error(classes + source, vm), std::string(vm ? "vm: " : "interp: ") + source);
				}
			}
		});

		test("reduce_accumulators_are_constructed_objects", [parallel_matches_serial]() {
			// step and combine construct the accumulator they return; the fold is the serial one at every worker count
			parallel_matches_serial(R"(
				class Stats {
					int n = 0;
					float sum = 0.0;
					string tag = "s";
					Stats() {}
					Stats(float s, int c) { sum = s; n = c; tag = "s" + to_string(c); }
				}
				array<int> xs;
				for (int i = 0; i < 1000; ++i) { xs.push(i * 3 % 17); }
				Stats by_value = parallel_reduce(xs, Stats(), [](Stats acc, int x) -> Stats { return Stats(acc.sum + x * 0.5, acc.n + 1); },
				                                 [](Stats a, Stats b) -> Stats { return Stats(a.sum + b.sum, a.n + b.n); });
				Stats in_place = parallel_reduce(xs, Stats(), [](Stats& acc, int x) { acc = Stats(acc.sum + x, acc.n + 1); },
				                                 [](Stats a, Stats b) -> Stats { return Stats(a.sum + b.sum, a.n + b.n); });
				to_string(by_value.sum) + " " + by_value.tag + " " + to_string(in_place.sum) + " " + in_place.tag;
			)", "reduce accumulators");
		});

		test("destructors_of_objects_dying_on_a_worker_run_there", [this, parallel_matches_serial, parallel_error]() {
			// An object constructed in the body dies in it, and an element a body replaces dies on its worker: each destructor
			// runs on that worker's backend (it once ran on the engine's from a pool thread); one that throws fails the statement
			parallel_matches_serial(R"(
				class Res { int v = 0; array<int> held = [1, 2]; Res() {} Res(int a) { v = a; } ~Res() { v = -1; held = []; } }
				class Slot { Res r; int k = 0; Slot() {} Slot(int a) { r = Res(a); k = a; } ~Slot() { k = 0; } }
				array<Slot> slots;
				for (int i = 0; i < 200; ++i) { slots.push(Slot(i)); }
				parallel_for (auto& s : slots) {
					Res temp(s.k);
					Slot other = Slot(s.k + 1);
					s = other;
					s.k = s.k + temp.v;
				}
				int total = 0;
				for (auto& s : slots) { total += s.k + s.r.v; }
				total;
			)", "worker destructors");
			// an index-written array of objects, typed and untyped: the body reads its slot's object and replaces it
			parallel_matches_serial(R"(
				class Res { int v = 0; string s = "r"; Res() {} Res(int a) { v = a; s = s + to_string(a); } ~Res() { v = -1; } }
				array<int> xs;
				for (int i = 0; i < 100; ++i) { xs.push(i); }
				array<Res> out;
				for (int i = 0; i < 100; ++i) { out.push(Res(i)); }
				var loose = [];
				for (int i = 0; i < 100; ++i) { loose.push(Res(i)); }
				parallel_for (int x : xs) {
					Res old = out[x];
					out[x] = Res(old.v * 2);
					var l = loose[x];
					loose[x] = Res(l.v + 1);
				}
				int total = 0;
				for (auto& r : out) { total += r.v + r.s.size(); }
				for (var r : loose) { total += r.v; }
				to_string(total) + " " + out[9].s + " " + loose[9].s;
			)", "index-written objects");
			const char* throwing = R"(
				class T { int v = 0; T(int a) { v = a; } ~T() { if (v == 3) { throw "destructor " + to_string(v); } } }
				array<int> xs = [1, 2, 3, 4];
				parallel_for (auto& x : xs) { T t(x); x = t.v * 10; }
				0;
			)";
			for (bool vm : {false, true}) {
				check_true(parallel_error(throwing, vm).find("destructor 3") != std::string::npos, std::string("a throwing destructor fails the statement ") + (vm ? "vm" : "interp"));
			}
		});

		test("constructions_that_reach_unprovable_code_are_refused", [this, parallel_error]() {
			struct refusal { const char* name; const char* source; const char* text; };
			const refusal refusals[] = {
				{ "enclosing write", "int next_id = 0; class Tick { int id = 0; Tick() { id = next_id; next_id++; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { Tick t; x = t.id; }",
				  "parallel_for: body writes enclosing state 'next_id' in the constructor of 'Tick' at 1:" },
				{ "static write", "class T { static int count = 0; int v = 0; T() { count++; v = 1; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { T t; x = t.v; }",
				  "parallel_for: body writes enclosing state 'count' in the constructor of 'T' at 1:" },
				{ "field initializer", "int next = 0; int take_id() { next++; return next; } class T { int id = take_id(); } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { T t; x = t.id; }",
				  "parallel_for: body writes enclosing state 'next' in a field initializer of 'T' at 1:" },
				{ "base constructor", "int made = 0; class Base { int b = 0; Base() { made = made + 1; } } class D : Base { int d = 2; D(int a) : super() { d = a; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { D t(x); x = t.d; }",
				  "parallel_for: body writes enclosing state 'made' in the constructor of 'Base' at 1:" },
				{ "converting constructor", "int made = 0; class Box { int n = 0; Box(int a) { made++; n = a; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { Box b = x; x = b.n; }",
				  "parallel_for: body writes enclosing state 'made' in the constructor of 'Box' at 1:" },
				{ "destructor", "int deaths = 0; class H { int v = 0; ~H() { deaths++; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { H h; x = h.v; }",
				  "parallel_for: body writes enclosing state 'deaths' in the destructor of 'H' at 1:" },
				{ "written array destructor", "int deaths = 0; class Res { int v = 0; ~Res() { deaths++; } } array<int> xs = [0, 1]; var loose = [Res(), Res()]; parallel_for (int x : xs) { loose[x] = 5; }",
				  "parallel_for: body writes enclosing state 'deaths' in the destructor of 'Res' at 1:" },
				{ "unprovable call", "class T { int v = 0; T(int a) { sleep(0.0); v = a; } } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { T t(x); x = t.v; }",
				  "parallel_for: host function 'sleep' is marked jai::serial and cannot be called in a parallel body in the constructor of 'T' at 1:" },
				{ "reduce step", "int calls = 0; class Acc { int n = 0; Acc() {} Acc(int a) { calls++; n = a; } } array<int> xs = [1, 2]; parallel_reduce(xs, Acc(), [](Acc a, int x) -> Acc { return Acc(a.n + x); }, [](Acc a, Acc b) -> Acc { return a; });",
				  "parallel_reduce: body writes enclosing state 'calls' in the constructor of 'Acc' at 1:" },
			};
			for (const refusal& r : refusals) {
				for (bool vm : {false, true}) {
					const std::string got = parallel_error(r.source, vm);
					check_true(got.rfind(r.text, 0) == 0, std::string(r.name) + (vm ? " vm" : " interp") + ": expected '" + r.text + "', got '" + got + "'");
				}
			}
			struct host_registry { int64_t v = 0; };
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				dynamic_binder<host_registry>(*e, "HostRegistry").constructor<>(jai::serial).property("v", &host_registry::v).build();
				e->parallel_thread_count(8);
				auto refused = [&](const char* src) -> std::string {
					try { e->execute(src); } catch (const std::exception& ex) { return ex.what(); }
					return "no error";
				};
				const std::string derived = refused("class Script : HostRegistry { int w = 1; Script() : super() {} } array<int> xs = [1, 2]; parallel_for (auto& x : xs) { Script s; x = s.w; }");
				check_true(derived.rfind("parallel_for: class 'Script' has a C++ base 'HostRegistry' with a constructor marked jai::serial and cannot be constructed in a parallel body at 1:", 0) == 0,
				           std::string("serial-only base ") + (vm ? "vm" : "interp") + ": " + derived);
				const std::string host = refused("array<int> xs = [1, 2]; parallel_for (auto& x : xs) { HostRegistry r; x = 1; }");
				check_true(host.rfind("parallel_for: C++ class 'HostRegistry' has a constructor marked jai::serial and cannot be constructed in a parallel body at 1:", 0) == 0,
				           std::string("serial-only class ") + (vm ? "vm" : "interp") + ": " + host);
			}
		});

		test("hybrids_and_host_classes_construct_and_die_on_workers", [this]() {
			// Host construction is safe on any thread unless the binder says otherwise: a script class over a host class, and the
			// host class itself, construct on every worker; each C++ object dies there too, and the script level's destructor runs
			// on the worker's backend
			struct counted_host {
				int64_t v = 7;
				counted_host() { ++parallel_hosts_made; }
				counted_host(const counted_host& other) : v(other.v) { ++parallel_hosts_made; }
				~counted_host() { ++parallel_hosts_died; }
			};
			const char* src = R"(
				class Hyb : CountedHost {
					int w = 1;
					string tag = "h";
					Hyb(int k) : super() { w = k; tag = tag + to_string(k); }
					~Hyb() { w = 0; tag = ""; }
				}
				array<int> xs;
				for (int i = 0; i < 400; ++i) { xs.push(i); }
				array<int> out;
				for (int i = 0; i < 400; ++i) { out.push(0); }
				parallel_for (int x : xs) {
					Hyb h(x);
					CountedHost bare;
					Hyb second = Hyb(x + 1);
					out[x] = h.w + h.tag.size() + second.w;
				}
				int total = 0;
				for (int v : out) { total += v; }
				total;
			)";
			int64_t expected = 0;
			for (int64_t x = 0; x < 400; ++x) { expected += x + 1 + static_cast<int64_t>(std::to_string(x).size()) + x + 1; }
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					parallel_hosts_made = 0;
					parallel_hosts_died = 0;
					{
						auto e = make_engine();
						jai::stdlib::register_all(*e);
						e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
						dynamic_binder<counted_host>(*e, "CountedHost").constructor<>().property("v", &counted_host::v).build();
						e->parallel_thread_count(workers);
						e->execution_budget(0);
						std::string got;
						try { got = std::to_string(e->execute(src).as_int()); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
						check_eq(std::to_string(expected), got, std::string("hybrid total ") + (vm ? "vm " : "interp ") + std::to_string(workers));
					}
					check_true(parallel_hosts_made.load() >= 1200, "every host object was made");
					check_eq(parallel_hosts_made.load(), parallel_hosts_died.load(), std::string("every host object died ") + (vm ? "vm" : "interp"));
				}
			}
		});

		test("the_binder_guide_s_serial_only_sample_prints_what_the_page_shows", [this]() {
			// docs/site/embedding/02-dynamic-binder.html#serial-only-constructors: the host sample the site runner skips
			struct doc_sprite {
				static std::vector<doc_sprite*>& registry() { static std::vector<doc_sprite*> all; return all; }
				double alpha = 1.0;
				doc_sprite() { registry().push_back(this); }
				~doc_sprite() { std::erase(registry(), this); }
			};
			const char* src = "class Glowing : Sprite { float glow = 0.5; Glowing() : super() {} }\n"
			                  "array<int> lights = [1, 2, 3];\n"
			                  "try { parallel_for (auto& n : lights) { Sprite s; n = 0; } } catch (e) { print(e); }\n"
			                  "try { parallel_for (auto& n : lights) { Glowing g; n = 0; } } catch (e) { print(e); }\n"
			                  "Glowing one;                              // a serial construction is unaffected\n"
			                  "print(\"{} {}\", one.alpha, one.glow);\n";
			const std::string expected =
				"parallel_for: C++ class 'Sprite' has a constructor marked jai::serial and cannot be constructed in a parallel body at 3:48\n"
				"parallel_for: class 'Glowing' has a C++ base 'Sprite' with a constructor marked jai::serial and cannot be constructed in a parallel body at 4:49\n"
				"1.0 0.5\n";
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				jai::dynamic_binder<doc_sprite>(*e, "Sprite").constructor<>(jai::serial).property("alpha", &doc_sprite::alpha).build();
				try { e->execute(src); } catch (const std::exception& ex) { *out << "threw: " << ex.what(); }
				check_eq(expected, out->str(), vm ? "vm" : "interp");
			}
		});

		test("a_serial_only_object_dying_on_a_chunk_is_released_by_the_join", [this]() {
			// The order alone, over a region stood up by hand (Strict Parallel has the bodies that drop such objects): on a chunk
			// thread the C++ object waits for the join, which releases every chunk's deferred objects on the calling thread in
			// element order, then in the order they died
			struct serial_host {
				int64_t id = 0;
				~serial_host() { if (id) { parallel_serial_deaths.push_back(id); } }
			};
			struct plain_host {
				int64_t id = 0;
				~plain_host() { if (id) { parallel_serial_deaths.push_back(id); } }
			};
			for (bool vm : {false, true}) {
				parallel_serial_deaths.clear();
				auto e = make_engine();
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				dynamic_binder<serial_host>(*e, "SerialHost").constructor<>(jai::serial).property("id", &serial_host::id).build();
				dynamic_binder<plain_host>(*e, "PlainHost").constructor<>().property("id", &plain_host::id).build();
				e->execute("class Glow : SerialHost { int glow = 1; Glow() : super() {} }\n"
				           "SerialHost serial(int k) { SerialHost s; s.id = k; return s; }\n"
				           "Glow glowing(int k) { Glow g; g.id = k; return g; }\n"
				           "PlainHost plain(int k) { PlainHost p; p.id = k; return p; }");
				auto made = [&](const char* src) { return e->execute(src); };
				script_value first = made("serial(1);");
				script_value hybrid = made("glowing(2);");
				script_value later = made("serial(3);");
				script_value earlier = made("serial(4);");
				script_value plain = made("plain(5);");
				parallel_serial_deaths.clear();   // the temporaries the copies came from

				detail::execution_limits limits;
				std::vector<detail::deferred_release> deferred;
				detail::parallel_region_table table;
				table.entries.push_back({ std::this_thread::get_id(), &limits });
				table.entries.back().deferred_releases = &deferred;
				detail::engine_access::parallel_state(*e).active_region = &table;
				detail::engine_access::note_parallel_region(*e, true);
				first = script_value(std::monostate{}, e.get());
				hybrid = script_value(std::monostate{}, e.get());
				plain = script_value(std::monostate{}, e.get());
				deferred.push_back({ 7, std::move(later) });
				deferred.push_back({ 3, std::move(earlier) });
				const std::vector<int64_t> during = parallel_serial_deaths;
				detail::engine_access::note_parallel_region(*e, false);
				detail::engine_access::parallel_state(*e).active_region = nullptr;
				detail::release_deferred_in_order({ &deferred });

				auto spelled = [](const std::vector<int64_t>& ids) {
					std::string result;
					for (int64_t id : ids) { result += std::to_string(id) + " "; }
					return result;
				};
				check_eq(std::string("5 "), spelled(during), std::string("only the plain host object died on the chunk ") + (vm ? "vm" : "interp"));
				check_eq(std::string("5 4 3 1 2 "), spelled(parallel_serial_deaths),
				         std::string("the join released by element, then in death order ") + (vm ? "vm" : "interp"));
				check_true(deferred.empty(), "the join empties the list");
			}
		});

		test("constructions_with_field_initializers_on_workers_leave_the_engine_env_epoch_alone", [this]() {
			// The engine's env epoch is not atomic: a worker's environments take their serials from its own sink (Debug asserts a
			// frozen symbolizer's epoch never moves)
			const std::string program = R"(
				class Inner { int k = 2; }
				class P { array<int> a = [1, 2]; int n = 3; Inner inner; string s = "x" + "y"; }
				class Q : P { int m = n + 1; }
				array<int> xs;
				for (int i = 0; i < 2000; ++i) { xs.push(i); }
				array<int> out;
				for (int i = 0; i < 2000; ++i) { out.push(0); }
				parallel_for (int x : xs) {
					Q q;
					out[x] = q.n + q.a.size() + q.inner.k + q.m + q.s.size() + x;
				}
				int total = 0;
				for (int v : out) { total += v; }
				total;
			)";
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				e->parallel_thread_count(8);
				std::string got;
				try { got = std::to_string(e->execute(program).as_int()); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
				check_eq(std::to_string(2000 * (3 + 2 + 2 + 4 + 2) + 1999 * 2000 / 2), got, vm ? "vm" : "interp");
			}
		});

		test("first_constructions_on_workers_share_the_implicit_default_constructor_the_declaration_made", [this]() {
			// Each class's first constructions run on every worker at once: its implicit default constructor is declared with the
			// class (workers built it on first use, one freeing another's mid-construction), so the region only reads it
			constexpr int classes = 32;
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				e->parallel_thread_count(8);
				e->execute("array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); } array<int> out; for (int i = 0; i < 64; ++i) { out.push(0); } int total = 0;");
				std::string got;
				for (int c = 0; c < classes && got.empty(); ++c) {
					const std::string n = std::to_string(c);
					const std::string program = "class B" + n + " { array<int> a = [1, 2]; int n = 3; }\n"
					                            "class D" + n + " : B" + n + " { int m = n + 1; }\n"
					                            "parallel_for (int x : xs) { D" + n + " d; out[x] = d.m + d.a.size(); }\n"
					                            "total = 0; for (int v : out) { total += v; } total;";
					try {
						const int64_t total = e->execute(program).as_int();
						if (total != 64 * (4 + 2)) { got = "class " + n + " totals " + std::to_string(total); }
					} catch (const std::exception& ex) { got = "class " + n + " error " + ex.what(); }
				}
				// a reload declares the classes again, one holding another by value: every region constructs the current ones
				const std::string reloaded = "class RP { float x = 1.0; }\n"
				                             "class RB { RP pos; int n = 2; }\n"
				                             "parallel_for (int x : xs) { RB b; out[x] = cast<int>(b.pos.x) + b.n; }\n"
				                             "total = 0; for (int v : out) { total += v; } total;";
				for (int run = 0; run < 3 && got.empty(); ++run) {
					try {
						const int64_t total = e->execute(reloaded).as_int();
						if (total != 64 * 3) { got = "reload " + std::to_string(run) + " totals " + std::to_string(total); }
					} catch (const std::exception& ex) { got = "reload " + std::to_string(run) + " error " + ex.what(); }
				}
				check_eq(std::string(), got, vm ? "vm" : "interp");
			}
		});

		test("host_calls_with_reference_parameters_keep_their_temporaries_per_worker", [this]() {
			// A bound call converts a const std::vector<int>& (or a const int&) argument into a temporary in the call's parameter
			// storage; workers calling at once each keep their own (the engine-wide storage pointer was shared: one worker's
			// temporary landed in another's stack frame, which destroyed it, and the pointer was left aimed at a dead frame)
			struct summer {
				int64_t sum(const std::vector<int64_t>& values, const int64_t& bias) const {
					int64_t result = bias;
					for (int64_t v : values) { result += v; }
					return result;
				}
			};
			const std::string program = R"(
				array<int> xs;
				for (int i = 0; i < 4000; ++i) { xs.push(i); }
				array<int> out;
				for (int i = 0; i < 4000; ++i) { out.push(0); }
				for (int round = 0; round < 8; ++round) {
					parallel_for (int x : xs) {
						Summer s;
						out[x] = s.sum([x, x, 1], x);
					}
				}
				int total = 0;
				for (int v : out) { total += v; }
				total;
			)";
			int64_t expected = 0;
			for (int64_t x = 0; x < 4000; ++x) { expected += 3 * x + 1; }
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				dynamic_binder<summer>(*e, "Summer").constructor<>().method("sum", &summer::sum).build();
				e->parallel_thread_count(8);
				e->execution_budget(0);
				std::string got;
				try { got = std::to_string(e->execute(program).as_int()); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
				check_eq(std::to_string(expected), got, std::string("reference parameters ") + (vm ? "vm" : "interp"));
				check_true(detail::engine_access::get_current_parameter_storage(*e) == nullptr, std::string("no call's storage outlives the region ") + (vm ? "vm" : "interp"));
			}
		});

		test("generated_bodies_run_as_the_serial_loop", [this]() {
			// the parallel band's seeds: an admitted body prints the serial loop's output at 1, 3 and 8 workers on the interpreter,
			// the vm and its reference mode; a hazard body is refused naming what it wrote (source/tests/fuzz/fuzz_parallel_band.hpp)
			for (uint64_t seed = 0; seed < 24; ++seed) {
				for (bool hazard : {false, true}) {
					const jai::fuzz::parallel::generated g = jai::fuzz::parallel::generate(seed, hazard);
					check_eq(std::string(), jai::fuzz::parallel::check(g), "seed " + std::to_string(seed) + (hazard ? " (hazard)" : "") + "\n" + g.program);
				}
			}
		});

		// Each library builtin is parallel unless the library marks it serial; a new one takes its row here, so the choice is made
		test("every_library_builtin_is_classified_parallel_or_serial", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			jai::stdlib::register_web(*e);
			jai::stdlib::register_spider(*e);
			jai::stdlib::register_mail(*e, nullptr);
			std::set<std::string> names;
			for (const std::string& name : detail::engine_access::host_function_names(*e)) { names.insert(name); }
			auto* sym = detail::engine_access::get_symbolizer(*e);
			for (const auto& [space_id, space] : detail::engine_access::script_namespaces(*e)) {
				if (!space) { continue; }
				for (const auto& [member_id, value] : space->variables) {
					if (value.is_function() && !space->functions.count(member_id)) {
						names.insert(std::string(sym->get_string(space_id)) + "::" + std::string(sym->get_string(member_id)));
					}
				}
			}
			const std::set<std::string> serial = {
				"__jai_parallel_range", "extend",
				"from_binary", "from_json", "import_recheck_interval", "mail::smtp", "parallel_reduce",
				"parallel_transform", "reflect::bind", "reflect::call", "template#text", "web::attr",
				"reflect::construct", "reflect::construct_shared", "reflect::get", "reflect::instances", "reflect::invoke", "reflect::set",
				"sleep", "spider::catch", "spider::get", "spider::post", "spider::sling",
				"template#dynamic", "template#html", "template#raw", "template#untrusted", "template#untrusted_file", "template#splice",
				"time::date_now", "time::engine_elapsed", "time::execute_elapsed", "time::local_now", "time::unix_ms", "time::unix_time", "time::utc_now",
				"to_binary", "to_json"
			};
			const std::set<std::string> parallel = {
				"app_cache_dir", "app_data_dir", "array::append", "array::concat", "array::fill", "array::filter", "array::map", "array::resize", "array::reverse",
				"array::slice", "array::sort", "base64_decode",
				"base64_encode", "bin_dir", "binary::bytes", "binary::layout", "binary::reader", "binary::text", "binary::width",
				"binary::writer", "catch_takes#", "catch_value#", "crypto::constant_time_equals", "crypto::hmac_sha256", "crypto::hmac_sha256_bytes", "crypto::hmac_sha512",
				"crypto::hmac_sha512_bytes", "crypto::md5", "crypto::md5_bytes", "crypto::password_hash", "crypto::password_verify",
				"crypto::random_bytes", "crypto::random_hex", "crypto::random_int", "crypto::sha1", "crypto::sha1_bytes",
				"crypto::sha256", "crypto::sha256_bytes", "crypto::sha256_file", "crypto::sha512", "crypto::sha512_bytes", "current_script_dir",
				"current_script_path", "debug::locals", "debug::stack", "executable_dir", "executable_path", "file::data", "file_name", "format", "format#splice", "format_value",
				"reflect::bases", "reflect::classes", "reflect::fields", "reflect::function_arguments", "reflect::functions", "reflect::generation",
				"reflect::globals", "reflect::has_field", "reflect::has_method", "reflect::is_cpp_bound", "reflect::is_instance_of",
				"reflect::method_arguments", "reflect::methods", "reflect::template_output_limit", "reflect::type_name",
				"reflect::untrusted_template_dirs", "reflect::untrusted_template_output_limit", "reflect::untrusted_template_step_limit", "spider::response",
				"reflect::is_registered_type", "jai::permissions::is_enabled", "map::filter", "map::merge", "math::abs", "math::acos", "math::angle", "math::angle_between", "math::asin", "math::atan", "math::atan2",
				"math::cbrt", "math::ceil", "math::clamp", "math::color", "math::color3", "math::cos", "math::cosh", "math::cross", "math::degrees",
				"math::degrees_to_radians", "math::distance", "math::distance_squared", "math::dot", "math::exp", "math::exp2",
				"math::floor", "math::fmod", "math::from_angle", "math::hypot", "math::ifloor", "math::is_inf", "math::is_nan", "math::itrunc",
				"math::ivec2", "math::ivec3", "math::length", "math::length_squared", "math::lerp", "math::log", "math::log10",
				"math::log2", "math::max", "math::min", "math::mix", "math::mix_hsv", "math::mix_in", "math::mix_in_out",
				"math::mix_out", "math::mix_out_in", "math::mix_rgb", "math::normalize", "math::perpendicular", "math::pow",
				"math::project", "math::radians", "math::radians_to_degrees", "math::reflect", "math::remap", "math::rotate", "math::rotate_around",
				"math::round", "math::saturate", "math::sign", "math::sin", "math::sinh", "math::sqrt", "math::tan", "math::tanh",
				"math::trunc", "math::unmix", "math::unmix_in", "math::unmix_in_out", "math::unmix_out", "math::unmix_out_in",
				"math::vec2", "math::vec3", "math::vec4", "math::wrap", "math::wrap_add", "math::wrap_mul", "math::wrap_sub",
				"pair", "parallel_spinup", "parent_dir", "print", "profile::count", "profile::scoped", "profile::section", "random", "regex", "resolve_path", "regex::match", "root_script_dir", "root_script_path", "same_object",
				"skip_flush_t", "skip_newline_t", "string::append", "string::from_bytes", "string::from_code", "string::is_valid_utf8",
				"string::join", "string::pad_left", "string::pad_right", "string::repeat", "string::replace", "string::to_lower",
				"string::to_upper", "string::trim", "thread_count", "time::date", "time::date_from_unix", "time::local_date", "time::stopwatch", "time::utc_date", "to_char", "to_string", "reflect::type_of", "utf8_string", "vformat",
				"web::build_query", "web::classes", "web::form_decode", "web::form_encode", "web::html", "web::html_escape", "web::html_unescape",
				"web::parse_query", "web::parse_query_all", "web::parse_url", "web::url", "web::url_decode", "web::url_encode",
				"working_dir"
			};
			std::string table;
			for (const std::string& name : names) {
				const bool is_serial = detail::engine_access::host_function_mark(*e, name) == parallel_mark::serial;
				const bool listed = is_serial ? serial.count(name) != 0 : parallel.count(name) != 0;
				if (!listed) { table += std::string(is_serial ? "serial   " : "parallel ") + name + "\n"; }
			}
			for (const auto* listed : {&serial, &parallel}) {
				for (const std::string& name : *listed) {
					if (!names.count(name)) { table += "gone     " + name + "\n"; }
				}
			}
			check_eq(std::string(), table, "library builtins whose row is missing or wrong");
			for (size_t workers : {size_t(1), size_t(8)}) {
				auto run = make_engine();
				jai::stdlib::register_all(*run);
				run->parallel_thread_count(workers);
				const std::string got = run->execute(R"(
					string glyph(int x) { return string::repeat(to_string(to_char(65 + x % 26)), 2); }
					array<int> xs;
					for (int i = 0; i < 520; ++i) { xs.push(i); }
					array<string> out = parallel_transform(xs, glyph);
					out[0] + out[25] + out[519];
				)").as<std::string>();
				check_eq(std::string("AAZZZZ"), got, "to_char and string:: in a parallel body, workers " + std::to_string(workers));
				// a worker's copy of format still formats its literal: in the body, a callee, an element's method, a reference argument
				const std::string formatted = run->execute(R"(
					string tag(int x) { return format("<{0}>", x); }
					class Cell { int v = 0; string label = ""; void name() { label = format("c{0}", v); } }
					array<int> idx = [0, 1, 2];
					array<string> out = ["", "", ""];
					array<Cell> cells = [Cell(), Cell(), Cell()];
					array<int> vals = [7, 8, 9];
					parallel_for (int i : idx) { out[i] = format("{0}-{1}", i, i * 2) + tag(i); }
					parallel_for (auto& c, int i : cells, idx) { c.v = i; c.name(); }
					parallel_for (auto& v, int i : vals, idx) { out[i] = out[i] + format("={0}", v); }
					to_json(out) + cells[2].label;
				)").as<std::string>();
				check_eq(std::string(R"(["0-0<0>=7","1-2<1>=8","2-4<2>=9"]c2)"), formatted, "format in a parallel body, workers " + std::to_string(workers));
			}
		});

		test("namespace_copy_forms_run_in_a_body_as_their_method_forms_do", [this, parallel_matches_serial, parallel_error]() {
			// array::sort(xs) is `auto c = xs; c.sort();` on the chunk's backend: an element class's operator< runs there under the
			// same admission (a write to enclosing state refused), from a captured array, the element and one the body builds; a
			// callback any copying form takes is refused as its method form's is
			const std::string decls = R"(
				class Score { int v = 0; Score() {} Score(int a) { v = a; } bool operator<(const Score& o) { return v < o.v; } }
				int calls = 0;
				class Counted { int v = 0; Counted() {} Counted(int a) { v = a; } bool operator<(const Counted& o) { calls = calls + 1; return v < o.v; } }
				bool desc(int a, int b) { return a > b; }
				array<array<int>> rows; array<array<Score>> teams; array<map<string, int>> tallies; array<string> out;
				for (int i = 0; i < 120; ++i) {
					rows.push([(i * 7) % 11, (i * 3) % 5, i % 13, 4]);
					teams.push([Score(i % 7), Score(i % 3), Score(5)]);
					tallies.push({"a": i % 4, "b": i % 9});
					out.push("");
				}
			)";
			parallel_matches_serial(decls + R"(
				parallel_for (int i = 0; i < 120; ++i) {
					array<int> up = array::sort(rows[i]);
					array<Score> best = array::sort(teams[i]);
					array<Score> built = array::sort([Score(i % 5), Score(3), Score(i % 2)]);
					out[i] = to_string(up) + to_string(array::reverse(up)) + to_string(best[0].v) + to_string(built[0].v) + to_string(rows[i]) +
						to_string(map::merge(tallies[i], {"c": i}));
				}
				parallel_for (auto& t : teams) { array<Score> sorted = array::sort(t); t[0].v = sorted[2].v; }
				out[0] + out[57] + out[119] + to_string(teams[3][0].v) + to_string(teams[100][0].v);
			)", "namespace copy forms");
			struct refusal { const char* source; const char* text; };
			const refusal refusals[] = {
				{ "array<array<Counted>> cs = [[Counted(2), Counted(1)]]; parallel_for (auto& c : cs) { auto s = array::sort(c); }",
				  "body writes enclosing state 'calls' in operator '<' of 'Counted' at 4:106" },
				{ "parallel_for (int i = 0; i < 120; ++i) { out[i] = to_string(array::sort(rows[i], desc)); }",
				  "parallel_for: captured name 'desc' is a function value (only direct calls to statically-known functions are allowed in a parallel body)" },
				{ "parallel_for (int i = 0; i < 120; ++i) { auto c = rows[i]; c.sort(desc); out[i] = to_string(c); }",
				  "parallel_for: captured name 'desc' is a function value (only direct calls to statically-known functions are allowed in a parallel body)" },
				{ "parallel_for (int i = 0; i < 120; ++i) { out[i] = to_string(array::map(rows[i], [](int x) -> int { return x * 2; })); }",
				  "parallel_for: lambdas are not allowed in a parallel body at 13:84" },
				{ "parallel_for (int i = 0; i < 120; ++i) { out[i] = to_string(array::filter(rows[i], [](int x) -> bool { return x > 1; })); }",
				  "parallel_for: lambdas are not allowed in a parallel body at 13:87" },
				{ "parallel_for (int i = 0; i < 120; ++i) { out[i] = to_string(map::filter(tallies[i], [](string k, int v) -> bool { return v > 1; })); }",
				  "parallel_for: lambdas are not allowed in a parallel body at 13:88" },
			};
			for (const refusal& r : refusals) {
				for (bool vm : {false, true}) {
					check_eq(std::string(r.text), parallel_error(decls + r.source, vm), std::string(vm ? "vm: " : "interp: ") + r.source);
				}
			}
		});

		test("host_calls_run_in_parallel_unless_marked_serial", [this]() {
			// C++ calls are parallel unless registered serial: free functions, static methods and methods; a non-const method (or a
			// property store) only over an object the chunk made, a const one over any object
			struct host_counter {
				int64_t v = 0;
				void bump() { ++v; }
				int64_t value() const { return v; }
				void reset() { v = 0; }
				static int64_t twice(int64_t k) { return k * 2; }
				static int64_t halve(int64_t k) { return k / 2; }
			};
			auto shared = std::make_shared<host_counter>();
			shared->v = 5;
			auto bind = [&](jai::engine& e) {
				dynamic_binder<host_counter>(e, "Counter").constructor<>()
					.method("bump", &host_counter::bump).method("value", &host_counter::value).method("reset", &host_counter::reset, jai::serial)
					.static_method("twice", &host_counter::twice).static_method("halve", &host_counter::halve, jai::serial)
					.property("v", &host_counter::v).build();
				e.add_function("scale", [](int64_t x) { return x * 3; });
				e.add_function("log_it", [](int64_t) {}, jai::serial);
				e.add_function("try_log", [](int64_t) { return true; }, jai::serial, jai::nodiscard);
				e.add_variadic_function("log_all", [&e](const std::vector<script_value>&) -> script_value { return e.make_null(); }, jai::serial);
				e.add_function("fill", [](int64_t& out) { out = 7; });
				e.add_function("shared_counter", [shared]() { return shared; });
			};
			const std::string program = R"(
				array<int> xs;
				for (int i = 0; i < 200; ++i) { xs.push(i); }
				array<int> out;
				for (int i = 0; i < 200; ++i) { out.push(0); }
				parallel_for (int x : xs) {
					Counter c;
					c.bump();
					c.bump();
					c.v = c.v + x;
					out[x] = c.value() + scale(x) + Counter::twice(x) + shared_counter().value();
				}
				int total = 0;
				for (int v : out) { total += v; }
				total;
			)";
			int64_t expected = 0;
			for (int64_t x = 0; x < 200; ++x) { expected += (2 + x) + x * 3 + x * 2 + 5; }
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					bind(*e);
					e->parallel_thread_count(workers);
					e->execution_budget(0);
					std::string got;
					try { got = std::to_string(e->execute(program).as_int()); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
					check_eq(std::to_string(expected), got, std::string("host calls ") + (vm ? "vm " : "interp ") + std::to_string(workers));
				}
			}
			struct refusal { const char* name; const char* source; const char* text; };
			const refusal refusals[] = {
				{ "serial function", "array<int> xs = [1, 2]; parallel_for (int x : xs) { log_it(x); }",
				  "parallel_for: host function 'log_it' is marked jai::serial and cannot be called in a parallel body at 1:" },
				{ "serial and nodiscard", "array<int> xs = [1, 2]; parallel_for (int x : xs) { bool ok = try_log(x); }",
				  "parallel_for: host function 'try_log' is marked jai::serial and cannot be called in a parallel body at 1:" },
				{ "serial variadic function", "array<int> xs = [1, 2]; parallel_for (int x : xs) { log_all(x, x); }",
				  "parallel_for: host function 'log_all' is marked jai::serial and cannot be called in a parallel body at 1:" },
				{ "library builtin", "array<int> xs = [1, 2]; parallel_for (int x : xs) { import_recheck_interval(1.0); }",
				  "parallel_for: host function 'import_recheck_interval' is marked jai::serial and cannot be called in a parallel body at 1:" },
				{ "serial static method", "array<int> xs = [1, 2]; parallel_for (auto& x : xs) { x = Counter::halve(x); }",
				  "parallel_for: C++ static method 'Counter::halve' is marked jai::serial and cannot be called in a parallel body at 1:" },
				{ "writeback argument", "int g = 0; array<int> xs = [1, 2]; parallel_for (int x : xs) { fill(g); }",
				  "parallel_for: argument passes enclosing state 'g' by reference (captured reads are read-only) at 1:" },
				{ "serial method", "array<int> xs = [1, 2]; parallel_for (int x : xs) { Counter c; c.reset(); }",
				  "C++ method 'reset' of 'Counter' is marked jai::serial and cannot be called in a parallel body" },
				{ "non-const method on a shared object", "array<int> xs = [1, 2]; parallel_for (int x : xs) { var s = shared_counter(); s.bump(); }",
				  "C++ method 'bump' of 'Counter' changes an object this parallel body did not make (only its const methods may run on it)" },
				{ "property store on a shared object", "array<int> xs = [1, 2]; parallel_for (int x : xs) { var s = shared_counter(); s.v = x; }",
				  "C++ property 'v' of 'Counter' is stored on an object this parallel body did not make (only an object it made takes stores)" },
			};
			for (const refusal& r : refusals) {
				for (bool vm : {false, true}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					bind(*e);
					e->parallel_thread_count(8);
					std::string got = "no error";
					try { e->execute(r.source); } catch (const std::exception& ex) { got = ex.what(); }
					check_true(got.rfind(r.text, 0) == 0, std::string(r.name) + (vm ? " vm" : " interp") + ": expected '" + r.text + "', got '" + got + "'");
				}
			}
			check_eq((int64_t)5, shared->v, "the shared object was never written");
			auto marked = make_engine();
			bind(*marked);
			check_true(marked->is_nodiscard_function("try_log") && !marked->is_nodiscard_function("log_it"), "serial | nodiscard marks both");
			const auto dropped = marked->check("try_log(1);\nint after = 0;");
			check_true(dropped.format().find("the result of 'try_log' is discarded") != std::string::npos, dropped.format());
		});

		test("the_binder_guide_s_parallel_call_sample_prints_what_the_page_shows", [this]() {
			// docs/site/embedding/02-dynamic-binder.html#parallel-calls: the host sample the site runner skips
			struct doc_meter {
				double level = 0.0;
				void add(double amount) { level += amount; }
				double reading() const { return level; }
				void publish() const {}
			};
			auto master = std::make_shared<doc_meter>();
			master->level = 100.0;
			const char* src = "array<float> xs = [1.0, 2.0, 3.0];\n"
			                  "parallel_for (auto& x : xs) {\n"
			                  "    Meter m;\n"
			                  "    m.add(x * 10.0);                       // the worker's own object\n"
			                  "    x = m.reading() + master().reading();  // a const method on the shared one\n"
			                  "}\n"
			                  "print(\"{}\", to_json(xs));\n"
			                  "try { parallel_for (auto& x : xs) { var shared = master(); shared.add(1.0); } } catch (e) { print(e); }\n"
			                  "try { parallel_for (auto& x : xs) { Meter m; m.publish(); } } catch (e) { print(e); }\n"
			                  "try { parallel_for (auto& x : xs) { log_line(\"x\"); } } catch (e) { print(e); }\n";
			const std::string expected =
				"[110.0,120.0,130.0]\n"
				"C++ method 'add' of 'Meter' changes an object this parallel body did not make (only its const methods may run on it)\n"
				"C++ method 'publish' of 'Meter' is marked jai::serial and cannot be called in a parallel body\n"
				"parallel_for: host function 'log_line' is marked jai::serial and cannot be called in a parallel body at 10:37\n";
			for (bool vm : {false, true}) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				auto out = std::make_shared<std::ostringstream>();
				e->set_output_stream(out);
				jai::dynamic_binder<doc_meter>(*e, "Meter").constructor<>().method("add", &doc_meter::add).method("reading", &doc_meter::reading)
					.method("publish", &doc_meter::publish, jai::serial).build();
				e->add_function("master", [master]() { return master; });
				e->add_function("log_line", [](const std::string&) {}, jai::serial);
				e->parallel_thread_count(8);
				try { e->execute(src); } catch (const std::exception& ex) { *out << "threw: " << ex.what(); }
				check_eq(expected, out->str(), vm ? "vm" : "interp");
			}
			check_eq(100.0, master->level, "the shared meter was never written");
		});

		test("draws_from_a_captured_random_are_the_same_at_every_worker_count_and_advance_it_once_per_region", [this]() {
			// A draw from a captured random is keyed by one draw of it, the element and the element's own count: the body, a function
			// it calls, an element's method, a reduce step and a transform give one result at 1 to 6 workers, and the generator moves
			// one draw for each statement that captures it, whichever of them draw in it
			const std::string src = R"(
				random R(2026);
				class Die { int face = 0; void roll() { face = R.next_int(1, 6) * 100 + R.next_int(0, 99); } }
				int noise(int i) { return R.next_int(0, 1000000) + i; }
				int sum(int a, int b) { return a + b; }
				int step(int acc, int x) { return acc + R.next_int(0, 9) + x % 7; }
				int jitter(int i) { return R.next_int(0, 99) * 1000 + i; }
				array<int> xs; array<float> fs; array<int> ids; array<Die> dice;
				for (int i = 0; i < 400; ++i) { xs.push(0); fs.push(0.0); ids.push(i); }
				for (int i = 0; i < 300; ++i) { dice.push(Die()); }
				parallel_for (auto& x : xs) { x = noise(0) * 10 + R.next_int(0, 9); }
				array<int> first = xs;
				parallel_for (auto& x : xs) { x = noise(0) * 10 + R.next_int(0, 9); }
				parallel_for (auto& f, int id : fs, ids) { f = R.next_float() + R.next_float(1.0, 2.0) + id; }
				parallel_for (auto& d : dice) { d.roll(); }
				int total = parallel_reduce(xs, 0, step, sum);
				array<int> jittered = parallel_transform(ids, jitter);
				parallel_for (auto& d : dice) { d.roll(); d.face += R.next_int(0, 9) * 1000 + noise(0) * 0; }
				parallel_for (auto& x : xs) { x = x + 1; }
				int after = R.next_int(0, 1000000000);
				random replay(2026);
				for (int k = 0; k < 7; ++k) { replay.next_int(0, 1); }
				bool advanced = replay.next_int(0, 1000000000) == after;
				int faces = 0;
				for (int i = 1; i < 300; ++i) { if (dice[i].face != dice[0].face) { faces++; } }
				string out = to_string(advanced) + " " + to_string(first[0] != xs[0] - 1) + " " + to_string(faces > 250) + " " + to_string(total) + " " + to_string(after);
				for (int i = 0; i < 400; ++i) { out = out + " " + to_string(xs[i]) + ":" + to_string(fs[i]) + ":" + to_string(jittered[i]); }
				for (int i = 0; i < 300; ++i) { out = out + " " + to_string(dice[i].face); }
				out;
			)";
			std::string expected;
			std::shared_ptr<engine> e;
			for (size_t workers : {size_t(1), size_t(2), size_t(3), size_t(4), size_t(5), size_t(6), size_t(6), size_t(6), size_t(6)}) {
				e = make_engine();   // a fresh program each time: a second run's global declarations keep the first run's arrays
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				const std::string got = e->execute(src).as_string();
				check_true(got.rfind("true true true ", 0) == 0, "the regions advance the generator once each and draw distinct values");
				if (expected.empty()) {
					expected = got;
				} else {
					check_eq(expected, got, "workers " + std::to_string(workers));
				}
			}
			std::string refused;
			try { e->execute("array<int> ys = [1, 2, 3]; random G(1); parallel_for (auto& y : ys) { G.seed(y); }"); } catch (const std::exception& ex) { refused = ex.what(); }
			check_true(refused.find("parallel_for: random::seed cannot be called on captured 'G' in a parallel body (seed before the loop: each "
			                        "element draws its own stream from it) at 1:") != std::string::npos, refused);
		});

		test("elements_are_their_chunks_own_receivers_and_marks_cover_non_const_overloads", [this]() {
			// A parallel_for element (and a zipped one, and a parallel_reduce accumulator) the distinctness check proved the only one
			// of its C++ object takes non-const methods and property stores; jai::serial on a non-const overload covers the name's
			// non-const overloads, and on a const one (a const member function, a lambda over const T&) every overload, which a
			// later non-const one keeps
			struct host_unit {
				int64_t hp = 10;
				void update(int64_t by) { hp += by; }
				int64_t level() const { return hp; }
				void level(int64_t value) { hp = value; }
				int64_t label() const { return 1; }
			};
			auto bind = [](jai::engine& e) {
				dynamic_binder<host_unit>(e, "Unit").constructor<>()
					.method("update", &host_unit::update)
					.method("level", static_cast<int64_t(host_unit::*)() const>(&host_unit::level))
					.method("level", static_cast<void(host_unit::*)(int64_t)>(&host_unit::level), jai::serial)
					.method("label", &host_unit::label, jai::serial)
					.method("label", [](host_unit& self, int64_t by) { self.hp += by; }, jai::serial)
					.method("tag", [](const host_unit& self) { return self.hp; }, jai::serial)
					.property("hp", &host_unit::hp).build();
			};
			const std::string program = R"(
				array<shared_ptr<Unit>> handles;
				array<Unit> units;
				array<int> ids;
				for (int i = 0; i < 300; ++i) { shared_ptr<Unit> u = new Unit(); handles.push(u); units.push(Unit()); ids.push(i); }
				parallel_for (auto& h, auto& u, int i : handles, units, ids) {
					h.update(i);
					u.hp = u.hp + h.level() + i;
				}
				Unit summed = parallel_reduce(ids, Unit(), [](Unit& acc, int i) { acc.update(i); }, [](Unit a, Unit b) -> Unit { a.hp = a.hp + b.hp; return a; });
				int total = summed.hp;
				for (auto& h : handles) { total += h.hp; }
				for (auto& u : units) { total += u.hp; }
				total;
			)";
			int64_t expected = 0;
			const int64_t chunks = (300 + 15) / 16;   // the reduce's chunk count at 300 elements: one init per chunk
			expected += 10 * chunks + 299 * 300 / 2;
			for (int64_t i = 0; i < 300; ++i) { expected += (10 + i) + (10 + (10 + i) + i); }
			for (bool vm : {false, true}) {
				for (size_t workers : {size_t(1), size_t(8)}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					bind(*e);
					e->parallel_thread_count(workers);
					e->execution_budget(0);
					std::string got;
					try { got = std::to_string(e->execute(program).as_int()); } catch (const std::exception& ex) { got = std::string("error ") + ex.what(); }
					check_eq(std::to_string(expected), got, std::string("element receivers ") + (vm ? "vm " : "interp ") + std::to_string(workers));
				}
			}
			struct refusal { const char* name; const char* source; const char* text; };
			const refusal refusals[] = {
				{ "the non-const overload of a marked name", "array<Unit> us = [Unit(), Unit()]; parallel_for (auto& u : us) { u.level(3); }",
				  "C++ method 'level' of 'Unit' is marked jai::serial and cannot be called in a parallel body" },
				{ "a const overload marked every", "array<Unit> us = [Unit(), Unit()]; array<int> out = [0, 0]; parallel_for (auto& u, auto& o : us, out) { o = u.label(); }",
				  "C++ method 'label' of 'Unit' is marked jai::serial and cannot be called in a parallel body" },
				{ "a const lambda marked serial", "array<Unit> us = [Unit(), Unit()]; array<int> out = [0, 0]; parallel_for (auto& u, auto& o : us, out) { o = u.tag(); }",
				  "C++ method 'tag' of 'Unit' is marked jai::serial and cannot be called in a parallel body" },
				{ "one object at two elements", "shared_ptr<Unit> u = new Unit(); array<shared_ptr<Unit>> us = [u, u]; parallel_for (auto& x : us) { x.update(1); }",
				  "parallel_for: elements 0 and 1 hold the same object" },
			};
			for (const refusal& r : refusals) {
				for (bool vm : {false, true}) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->set_backend(vm ? jai::backend_type::vm : jai::backend_type::interpreter);
					bind(*e);
					e->parallel_thread_count(8);
					std::string got = "no error";
					try { e->execute(r.source); } catch (const std::exception& ex) { got = ex.what(); }
					check_true(got.rfind(r.text, 0) == 0, std::string(r.name) + (vm ? " vm" : " interp") + ": expected '" + r.text + "', got '" + got + "'");
				}
			}
		});

		test("own_class_method_call_mutates_its_element", [this]() {
			auto e = make_engine();
			auto r2 = e->execute(R"(
				class Cell2 { int v = 0; int doubled() { return v * 2; } }
				var a2 = [];
				for (var i = 0; i < 8; i++) { auto c = Cell2(); c.v = i; a2.push(c); }
				parallel_for (auto& c : a2) { c.v = c.doubled(); }
				return a2[3].v;
			)");
			check_eq((int64_t)6, r2.as_int());
		});

		test("determinism_across_worker_counts", [this]() {
			// Byte-identical results at 1/2/4/8 workers from identical initial state
			std::string first;
			for (size_t workers : {1, 2, 4, 8}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					var a = [];
					for (var i = 0; i < 300; i++) { a.push([i, 0.0]); }
					parallel_for (auto& p : a) { p[1] = math::sqrt(1.0 * p[0]) * 3.7; }
					return to_json(a);
				)");
				if (first.empty()) { first = r.as<std::string>(); }
				else { check_eq(first, r.as<std::string>()); }
			}
		});

		test("second_region_reuses_slots_cleanly", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				var a = [];
				for (var i = 0; i < 64; i++) { a.push(i); }
				parallel_for (auto& x : a) { x = x + 1; }
				parallel_for (auto& x : a) { x = x * 2; }
				return a[63];
			)");
			check_eq((int64_t)128, r.as_int());
		});

		// === Object-kind typed arrays ride their slots (nodemote): the declared class is the
		// exclusivity proof, the node is never demoted ===

		test("typed_object_array_stays_typed_after_region", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(e);
			e->parallel_thread_count(4);
			e->execute(R"(
				class K { int a = 1; K() {} K(int v) { a = v; } }
				array<K> ks = [];
				for (int i = 0; i < 64; i++) { ks.push(K(i)); }
				parallel_for (auto& k : ks) { k.a = k.a * 10; }
				parallel_for (auto k : ks) { k.a = 999; }
			)");
			auto ks = e->execute("ks");
			check_true(ks.is_array());
			const script_array* node = ks.unchecked_array_node();
			check_true(node->is_typed(), "node keeps its object kind");
			check_true(node->kind() == script_array::kind_t::obj, "kind obj");
			check_eq((size_t)64, node->size());
			check_false(ks.checked_as_array().has_value(), "the array<var> view stays unavailable (not demoted)");
			auto r = e->execute(R"(
				var out = [ks[0].a, ks[7].a, ks[63].a, reflect::type_of(ks) + "/" + reflect::type_of(ks[63])];
				[[warn_mode]] try { ks.push(5); out.push("accepted"); } catch (err) { out.push(err); }
				[[warn_mode]] try { ks[0] = "s"; out.push("accepted"); } catch (err) { out.push(err); }
				ks.push(K(3));
				out.push(ks.size());
				return out;
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)70, vals[1].as_int());
			check_eq((int64_t)630, vals[2].as_int());
			check_eq(std::string("array/K"), vals[3].as<std::string>());
			check_eq(std::string("Cannot push 'int' to array<K>"), vals[4].as<std::string>());
			check_eq(std::string("Cannot assign 'string' to element of type 'K'"), vals[5].as<std::string>());
			check_eq((int64_t)65, vals[6].as_int());
		});

		test("typed_object_by_value_copies_never_race", [this]() {
			// Workers clone the element (by-value binding) and destroy the copy: instance
			// registration on the shared class definition must serialize, both node kinds
			for (const char* decl : {"array<K> ks = [];", "var ks = [];"}) {
				auto e = make_engine();
				e->execution_budget(0);
				e->parallel_thread_count(8);
				auto r = e->execute(std::string(R"(
					class K { int a = 1; string s = "x"; K() {} K(int v) { a = v; } }
				)") + decl + R"(
					for (int i = 0; i < 4000; i++) { ks.push(K(i)); }
					int rounds = 0;
					for (int r = 0; r < 5; r++) { parallel_for (auto k : ks) { k.a = 999; k.s = "y"; } rounds = rounds + 1; }
					return [rounds, ks[0].a, ks[3999].a, ks[17].s];
				)");
				const auto& vals = r.as_array();
				check_eq((int64_t)5, vals[0].as_int());
				check_eq((int64_t)0, vals[1].as_int());
				check_eq((int64_t)3999, vals[2].as_int());
				check_eq(std::string("x"), vals[3].as<std::string>());
			}
		});

		test("body_control_flow_continue_return_break", [this]() {
			// A body runs once per element: a top-level continue means the next element on both
			// backends, return does the same, a loop-level break is a parse error; nested loops and
			// switches keep their own break/continue
			auto e = make_engine();
			auto r = e->execute(R"(
				class C { int n = 0; }
				function mk(int k) -> array<C> { array<C> a = []; for (int i = 0; i < k; i++) { a.push(C()); } return a; }
				function sum(array<C>& a) -> int { int s = 0; for (auto& c : a) { s = s + c.n; } return s; }
				array<C> a1 = mk(100); parallel_for (auto& c : a1) { c.n = 1; continue; c.n = 5; }
				array<C> a2 = mk(100); parallel_for (auto& c : a2) { c.n = 1; return; c.n = 5; }
				array<C> a3 = mk(100); parallel_for (auto& c : a3) { for (int i = 0; i < 3; i++) { if (i == 1) { break; } c.n = c.n + 1; } }
				array<C> a4 = mk(100); parallel_for (auto& c : a4) { for (int i = 0; i < 3; i++) { if (i == 1) { continue; } c.n = c.n + 1; } }
				array<C> a5 = mk(100); parallel_for (auto& c : a5) { switch (c.n) { case 0: c.n = 1; continue; default: c.n = 9; } c.n = 5; }
				array<C> a6 = mk(100); parallel_for (auto& c : a6) { switch (c.n) { case 0: c.n = 1; break; default: c.n = 9; } c.n = c.n + 10; }
				array<C> a7 = mk(100); parallel_for (auto& c : a7) { if (c.n == 0) { continue; } c.n = 5; }
				return [sum(a1), sum(a2), sum(a3), sum(a4), sum(a5), sum(a6), sum(a7)];
			)");
			const auto& v = r.as_array();
			check_eq((int64_t)100, v[0].as_int());
			check_eq((int64_t)100, v[1].as_int());
			check_eq((int64_t)100, v[2].as_int());
			check_eq((int64_t)200, v[3].as_int());
			check_eq((int64_t)100, v[4].as_int());
			check_eq((int64_t)1100, v[5].as_int());
			check_eq((int64_t)0, v[6].as_int());
			std::string broke;
			try { e->execute("array<int> a8 = [1, 2];\nparallel_for (auto& c : a8) { c = 1; break; }"); } catch (const std::exception& err) { broke = err.what(); }
			check_true(broke.find("2:38: error: 'break' is not allowed in a parallel_for body: iterations are independent; use 'continue' for the next element") != std::string::npos, broke);
		});

		test("chunk_loop_modes_nested_return_and_typed_by_value", [this]() {
			// Inline mode grafts the body into the worker's chunk loop (zero calls per element);
			// a body that returns from inside a NESTED loop keeps its meaning through call mode
			// (one call per element). Both must read the same on both backends and match serial.
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class C { int n = 0; }
				function mk(int k) -> array<C> { array<C> a = []; for (int i = 0; i < k; i++) { a.push(C()); } return a; }
				function sum(array<C>& a) -> int { int s = 0; for (auto& c : a) { s = s + c.n; } return s; }
				array<C> a1 = mk(300);
				parallel_for (auto& c : a1) { for (int i = 0; i < 3; i++) { if (i == 1) { return; } c.n = c.n + 1; } c.n = c.n + 100; }
				array<C> a2 = mk(300);
				parallel_for (auto& c : a2) { int k = 0; while (true) { k = k + 1; if (k > 2) { return 5; } } c.n = 99; }
				array<C> a3 = mk(300);
				parallel_for (auto& c : a3) { c.n = 7; if (c.n == 7) { return; } c.n = 99; }
				array<int> ints = [];
				for (int i = 0; i < 300; i++) { ints.push(i); }
				parallel_for (int v : ints) { v = v + 1; }
				array<string> names = ["a", "b", "c"];
				parallel_for (string s : names) { s = s + "!"; }
				return [sum(a1), sum(a2), sum(a3), ints[5], ints[299], names[0]];
			)");
			const auto& v = r.as_array();
			check_eq((int64_t)300, v[0].as_int());
			check_eq((int64_t)0, v[1].as_int());
			check_eq((int64_t)2100, v[2].as_int());
			check_eq((int64_t)5, v[3].as_int());
			check_eq((int64_t)299, v[4].as_int());
			check_eq(std::string("a"), v[5].as<std::string>());
		});

		test("zip_parallel_for_writes_preallocated_structs_in_place", [this]() {
			// The emitter pattern: `parallel_for (auto& v, auto& o : vecs, outs)` walks the arrays in
			// lockstep, thread n owning segment n of BOTH; the body writes the pre-allocated output
			// struct's fields in place (no construction, no marshalling). Same values at 1/2/8
			// workers and as the serial loop; by-value inputs, a float output array, three arrays.
			// (Whole-struct assignment from a constructing call waits on constructor admission.)
			const std::string src = R"(
				class Vec3 { float x = 0.0; float y = 0.0; float z = 0.0; Vec3() {} Vec3(float a) { x = a; y = a * 2; z = a * 3; } }
				array<Vec3> vecs = []; array<Vec3> outs = []; array<float> sums = []; array<Vec3> outs2 = [];
				for (int i = 0; i < 1000; i++) { vecs.push(Vec3(i)); outs.push(Vec3()); sums.push(0.0); outs2.push(Vec3()); }
				parallel_for (auto& v, auto& o : vecs, outs) { o.x = v.x * v.y; o.y = v.z; o.z = o.x + o.y; }
				parallel_for (Vec3 v, auto& s, auto& o2 : vecs, sums, outs2) { s = v.x + v.y + v.z; o2.x = v.x * 10.0; o2.y = o2.x * 2.0; }
				float acc = 0.0;
				for (auto& o : outs) { acc = acc + o.z; }
				return [outs[7].x, outs[7].y, outs[7].z, sums[7], outs2[7].x, outs2[999].y, acc, vecs[7].x];
			)";
			std::vector<double> serial;
			for (size_t workers : {1, 2, 8}) {
				auto e = make_engine();
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				auto r = e->execute(src);
				const auto& v = r.as_array();
				check_near(98.0, v[0].as_float(), 1e-9);
				check_near(21.0, v[1].as_float(), 1e-9);
				check_near(119.0, v[2].as_float(), 1e-9);
				check_near(42.0, v[3].as_float(), 1e-9);
				check_near(70.0, v[4].as_float(), 1e-9);
				check_near(999.0 * 10.0 * 2.0, v[5].as_float(), 1e-9);
				check_near(7.0, v[7].as_float(), 1e-9);
				if (serial.empty()) { serial.push_back(v[6].as_float()); } else { check_near(serial[0], v[6].as_float(), 1e-9); }
			}
			auto e = make_engine();
			auto r = e->execute(R"(
				class Vec3 { float x = 0.0; float y = 0.0; float z = 0.0; Vec3() {} Vec3(float a) { x = a; y = a * 2; z = a * 3; } }
				array<Vec3> vecs = []; array<Vec3> outs = [];
				for (int i = 0; i < 1000; i++) { vecs.push(Vec3(i)); outs.push(Vec3()); }
				for (int i = 0; i < 1000; i++) { outs[i].x = vecs[i].x * vecs[i].y; outs[i].y = vecs[i].z; outs[i].z = outs[i].x + outs[i].y; }
				float acc = 0.0;
				for (auto& o : outs) { acc = acc + o.z; }
				return acc;
			)");
			check_near(serial[0], r.as_float(), 1e-9);
		});

		test("zip_parallel_for_rejects_mismatch_and_self", [this]() {
			auto e = make_engine();
			auto r = e->execute(R"(
				array<float> a = [1.0, 2.0, 3.0]; array<float> b = [1.0]; array<float> c = [0.0, 0.0, 0.0];
				string e1 = ""; string e2 = ""; string e3 = "";
				try { parallel_for (auto& x, auto& y : a, b) { y = x; } } catch (err) { e1 = err; }
				try { parallel_for (auto& x, auto& y : a, a) { y = x; } } catch (err) { e2 = err; }
				try { parallel_for (auto& x, auto& y : a, 5) { y = x; } } catch (err) { e3 = err; }
				parallel_for (auto& x, auto& y : a, c) { y = x * 2.0; }
				return [e1, e2, e3, c[2]];
			)");
			const auto& v = r.as_array();
			check_eq(std::string("parallel_for: zipped array 2 has 1 elements, the range has 3 (zipped arrays must have the same length)"), v[0].as<std::string>());
			check_eq(std::string("parallel_for: zipped array 2 is the range itself"), v[1].as<std::string>());
			check_eq(std::string("parallel_for: zipped array 2 is not an array"), v[2].as<std::string>());
			check_near(6.0, v[3].as_float(), 1e-9);
		});

		test("by_ref_cursor_reference_and_typed_view", [this]() {
			// The by-ref loop variable is ONE holder re-pointed per iteration (frame-slot loops):
			// a retained alias keeps its element (the loop mints a fresh holder instead), a slot
			// replaced mid-loop is seen through the reference on the next touch (typed view
			// refresh), workers re-point their chunk cursor the same way; typed and boxed arrays
			for (const char* decl : {"array<C> a = [];", "var a = [];"}) {
				auto e = make_engine();
				e->parallel_thread_count(4);
				auto r = e->execute(std::string(R"(
					class C { int n = 0; string s = "s"; C() {} C(int v) { n = v; } }
					var keep = null;
					function run() -> array<var> {
				)") + decl + R"(
						for (int i = 0; i < 200; i++) { a.push(C(i)); }
						int first_seen = -1;
						bool got = false;
						for (auto& c : a) {
							if (!got) { keep = [&]() { return c.n; }; got = true; }
							if (c.n == 3) { a[3] = C(300); c.n = c.n + 1; }
							c.s = c.s + "!";
						}
						int kept = keep();
						a[3].n = a[3].n + 1;
						int kept2 = keep();
						parallel_for (auto& c : a) { c.n = c.n * 2; }
						int total = 0; string tail = "";
						for (auto& c : a) { total = total + c.n; }
						for (auto& c : a) { tail = c.s; }
						return [kept, kept2, a[3].n, a[5].n, total, tail];
					}
					return run();
				)");
				const auto& v = r.as_array();
				check_eq((int64_t)0, v[0].as_int());
				check_eq((int64_t)0, v[1].as_int());
				check_eq((int64_t)604, v[2].as_int());
				check_eq((int64_t)10, v[3].as_int());
				check_eq((int64_t)40398, v[4].as_int());   // pinned on the pre-cursor runner, both backends, both kinds
				check_eq(std::string("s!"), v[5].as<std::string>());
			}
		});

		test("typed_object_live_reference_pins_current_behavior", [this]() {
			// A field reference minted THROUGH an element (auto& r = ks[3].a) counts as a live
			// reference into the array: the fork takes the per-element walk, and the reference names the
			// element's field, owning nothing - it reads and writes the element. A direct element reference
			// re-resolves through container+index: coherent.
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class K { int a = 1; K() {} K(int v) { a = v; } }
				array<K> ks = [];
				for (int i = 0; i < 64; i++) { ks.push(K(i)); }
				auto& r = ks[3].a;
				auto& el = ks[4];
				parallel_for (auto& k : ks) { k.a = k.a + 1000; }
				var out = [r, ks[3].a, el.a, ks[4].a];
				r = -1;
				out.push(ks[3].a);
				return out;
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)1003, vals[0].as_int(), "field ref names the element's field");
			check_eq((int64_t)1003, vals[1].as_int());
			check_eq((int64_t)1004, vals[2].as_int(), "element ref stays coherent");
			check_eq((int64_t)1004, vals[3].as_int());
			check_eq((int64_t)-1, vals[4].as_int(), "a write through the field ref reaches the element");
		});

		test("typed_object_live_reference_then_released", [this]() {
			// The reference dies with its scope: the next fork proves from the declared type again
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class K { int a = 1; K() {} K(int v) { a = v; } }
				array<K> ks = [];
				for (int i = 0; i < 64; i++) { ks.push(K(i)); }
				void poke(int& x) { x = x + 5; }
				poke(ks[2].a);
				parallel_for (auto& k : ks) { k.a = k.a * 2; }
				return [ks[2].a, ks[63].a];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)14, vals[0].as_int());
			check_eq((int64_t)126, vals[1].as_int());
			check_eq((uint32_t)0, e->execute("ks").unchecked_array_node()->live_elem_refs);
		});

		test("typed_object_empty_and_single_element", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(e);
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class K { int a = 1; K() {} K(int v) { a = v; } }
				array<K> none = [];
				parallel_for (auto& k : none) { k.a = 5; }
				array<K> one = [K(9)];
				parallel_for (auto& k : one) { k.a = k.a + 1; }
				parallel_for (auto k : one) { k.a = 77; }
				return [none.size(), one.size(), one[0].a, reflect::type_of(one[0])];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)0, vals[0].as_int());
			check_eq((int64_t)1, vals[1].as_int());
			check_eq((int64_t)10, vals[2].as_int());
			check_eq(std::string("K"), vals[3].as<std::string>());
		});

		test("typed_object_string_field_named_by_body_detaches", [this]() {
			// Every instance's field initializer shares one literal node; a body that names the
			// string field forces the per-element detach (the one fact a declared type cannot
			// prove) - mutation stays per element, siblings and outsiders keep the literal
			auto e = make_engine();
			jai::stdlib::register_all(e);
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class S { int i = 0; string s = "lit"; S() {} S(int v) { i = v; } }
				array<S> ss = [];
				for (int k = 0; k < 64; k++) { ss.push(S(k)); }
				S outside = S(3);
				parallel_for (auto& x : ss) { x.s = x.s + to_string(x.i); }
				return [ss[0].s, ss[63].s, outside.s, ss[5].s];
			)");
			const auto& vals = r.as_array();
			check_eq(std::string("lit0"), vals[0].as<std::string>());
			check_eq(std::string("lit63"), vals[1].as<std::string>());
			check_eq(std::string("lit"), vals[2].as<std::string>());
			check_eq(std::string("lit5"), vals[3].as<std::string>());
		});

		// An index beside the elements, used whole at every out[i], says nothing of what the body reaches in them
		test("strings_a_body_never_names_stay_shared_beside_an_index", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			e->execute(R"(
				class S { int i = 0; string s = "lit"; }
				array<S> ss; array<int> ids; for (int k = 0; k < 64; ++k) { ss.push(S()); ids.push(k); }
				array<int> out; out.resize(64);
			)");
			const uint32_t slot = detail::engine_access::get_class_registry(*e).find_script_class("S")->field_slot(detail::engine_access::symbolize(*e, "s"));
			const auto shared = [&]() {
				const script_value ss = e->get_variable("ss");
				auto* inst = static_cast<class_instance*>(ss.deref().unchecked_array_node()->objs()[5].handle->object());
				return const_cast<script_value*>(inst->field_slot_value(slot))->unchecked_get_string_storage().use_count() > 1;
			};
			check_true(shared(), "the elements hold one literal");
			e->execute("parallel_for (S& x, int i : ss, ids) { out[i] = i + 1; x.i = i + 2; }");
			check_true(shared(), "no worker reaches the string: it is no copy of its own");
			check_eq((int64_t)607, e->execute("out[5] * 100 + ss[5].i").as_int());
			e->execute("parallel_for (S& x, int i : ss, ids) { string own = x.s; out[i] = own.size(); }");
			check_true(!shared(), "a string the body copies is each element's own");
			check_eq((int64_t)3, e->execute("out[5]").as_int());
		});

		// A worker's view is copied level by level, and on a list of steps past the depth that copies inline: an object, its strings and its containers
		// come out the same on either side of it
		test("a_workers_view_of_a_captured_value_copies_at_any_depth", [this]() {
			const std::string classes = R"(
				class Leaf { float x = 1.5; string n = "ab"; array<int> l = [1, 2]; map<string, int> m = {"k": 4}; }
				class Twig { Leaf leaf; string t = "tw"; array<Leaf> leaves = [Leaf(), Leaf()]; map<string, Leaf> named = {"q": Leaf()}; }
			)";
			for (const size_t workers : { 1, 2, 8 }) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				e->execute(classes);
				for (const int depth : { 1, 31, 32, 33, 34, 80 }) {
					std::string at = "deep", keyed = "keyed";
					for (int i = 0; i < depth; ++i) { at += "[0]"; keyed += "[\"a\"]"; }
					const std::string text = e->execute("array<var> deep = [Twig(), \"s\"]; map<string, var> keyed = {\"a\": Twig()};\n"
						"for (int i = 1; i < " + std::to_string(depth) + "; ++i) { deep = [deep, i]; map<string, var> up; up[\"a\"] = keyed; keyed = up; }\n"
						"array<string> texts; texts.resize(8);\n"
						"parallel_for (string& t : texts) { t = `${" + at + ".leaf.n} ${" + at + ".leaves[1].m[\"k\"]} ${" + at + ".leaves[1].l[1]} ${" + at + ".named[\"q\"].l.size()} ${" + at + ".t} ${" + keyed + ".leaf.n}`; }\n"
						"texts[0] == texts[7] ? texts[7] : \"apart\";").to_string();
					check_eq(std::string("ab 4 2 2 tw ab"), text, std::to_string(depth) + " deep on " + std::to_string(workers));
				}
			}
		});

		// The loop copies no captured object, so one no program may copy is read as any other.
		// A function among a container's objects is a handle no worker may count, refused by name as an array of functions is
		test("a_view_is_no_copy_of_the_programs_and_holds_no_handle", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			e->execute(R"(
				nocopy class Once { int n = 3; string s = "abc"; array<int> l = [1, 2]; int get(int i) { return n + l[i % 2]; } }
				class Tree { float x = 1.5; string n = "a literal"; }
				Once one; Tree tree; array<int> xs = [1, 2, 3, 4]; array<var> mixed = [Tree(), () => 1];
			)");
			check_eq(std::string("[9, 9, 11, 11]"), e->execute("parallel_for (int& x : xs) { x += one.n + one.get(x) - 1 + one.s.size() - 2; } to_string(xs);").to_string());
			const std::string mixed = error_of(e, "parallel_for (int& x : xs) { x = mixed[0].n.size(); }");
			check_true(mixed.rfind("parallel_for: captured name 'mixed': value is not value-semantic (function)", 0) == 0, mixed);
			const uint32_t slot = detail::engine_access::get_class_registry(*e).find_script_class("Tree")->field_slot(detail::engine_access::symbolize(*e, "n"));
			const auto holders = [&]() {
				const script_value tree = e->get_variable("tree");
				return const_cast<class_instance*>(tree.deref().unchecked_object_handle()->unchecked_instance())->field_slot_value(slot)->unchecked_get_string_storage().use_count();
			};
			const auto before = holders();
			e->execute("parallel_for (int& x : xs) { string own = tree.n; x = own.size(); }");
			check_eq(before, holders(), "the program's string has the holders it had");
		});

		// An element of a captured array that holds a text, an object or a container is copied when a worker first reads it, and no other element is.
		// copied: elements copied for 64 the lanes read, an array's in an element among them; 0 for an array the barrier copies whole
		test("a_captured_array_of_objects_copies_the_elements_read", [this]() {
			struct element_case { const char* code; size_t copied; };
			const element_case cases[] = {
				{"const Named& a = named[i]; const Named& b = named[i]; o = a.cloud + b.name.size() + (same_object(a, b) ? 0.5 : 0.0);", 64},
				{"o = inners[i].ground.a + inners[i].both();", 64},
				{"o = listed[i].l[2] + listed[i].m[\"k\"] + listed[i].l.size();", 64},
				{"o = foes[i].worth() + foes[i].tag.size();", 64},
				{"o = yard.posts[i].cloud + yard.posts[i].name.size();", 64},
				{"o = (bodies[i].pos + Vec(1.5)).x;", 64},
				{"Named own = named[i]; own.cloud += 1.0; o = own.cloud + own.name.size();", 64},
				{"var v = named[i]; o = v.cloud;", 64},
				{"o = named[i].name == `name ${i}` ? 1.0 : 0.0;", 64},
				{"o = bodies[i].pos.x + named[i].cloud + named[named.size() - 1 - i].cloud;", 192},
				{"o = rows[i].cells[1].cloud + rows[i].cells[0].name.size();", 192},
				{"o = rows[i].cells.last().cloud;", 128},
				{"for (const Named& c : rows[i].cells) { o += c.cloud; }", 192},
				{"Row r = rows[i]; r.cells.push(Named()); o = r.cells.size() + r.cells[1].cloud;", 192},
				{"auto cells = rows[i].cells; cells.reverse(); o = cells[0].cloud;", 192},
				{"o = keyed[i].at.size() + keyed[i].s.size();", 0},
				{"o = holders[i].foe.worth();", 0},
			};
			const char* const program = R"(
				class Named { float cloud = 1.0; string name = "n"; }
				class Plain { float a = 1.0; float b = 2.0; }
				class Inner { Plain ground; float open = 0.25; float both() { return ground.a + open; } }
				class Listed { array<int> l = [1, 2]; map<string, int> m = {"k": 4}; }
				class Row { array<Named> cells = [Named(), Named()]; }
				class Foe { float hp = 5.0; string tag = "foe"; float worth() { return hp; } }
				class Boss : Foe { string title = "boss"; float worth() override { return hp * 2.0 + title.size(); } }
				class Holder { Foe foe; string s = "h"; }
				class Point { int x = 0; bool operator<(const Point& o) { return x < o.x; } }
				class Keyed { map<Point, int> at; string s = "k"; }
				class Yard { array<Named> posts; }
				class Vec { float x = 1.0; string unit = "m"; Vec() {} Vec(float v) { x = v; } Vec operator+(const Vec& o) { return Vec(x + o.x); } }
				class Body { Vec pos; string id = "b"; }
				array<Named> named; array<Inner> inners; array<Listed> listed; array<Row> rows; array<Foe> foes; array<Holder> holders; array<Keyed> keyed; array<Body> bodies; Yard yard;
				for (int k = 0; k < 1000; ++k) {
					Named n; n.cloud = k; n.name = `name ${k}`; named.push(n); yard.posts.push(n);
					Inner q; q.ground.a = k; inners.push(q);
					Listed s; s.l.push(k); s.m["k"] = k; listed.push(s);
					Row r; r.cells[1].cloud = k; r.cells[0].name = `cell ${k}`; rows.push(r);
					Holder h;
					if (k % 3 == 0) { Boss b; b.hp = k; foes.push(b); h.foe = b; } else { Foe f; f.hp = k; foes.push(f); h.foe = f; }
					holders.push(h);
					Keyed d; Point p; p.x = k; d.at[p] = k; keyed.push(d);
					Body w; w.pos.x = k; bodies.push(w);
				}
				array<float> out; out.resize(64); array<int> ids; for (int k = 0; k < 64; ++k) { ids.push(k * 13 % 1000); }
			)";
			for (const size_t workers : { 1, 2, 8 }) {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				e->execute(program);
				check_each(cases, [&](const element_case& c) {
					const std::string body = std::string(" { o = 0.0; ") + c.code + " }";
					const std::string expected = e->execute("for (int j = 0; j < 64; ++j) { float& o = out[j]; int i = ids[j];" + body + " } to_string(out);").to_string();
					e->execute("for (float& o : out) { o = -1.0; }");
					e->execute("parallel_for (float& o, int i : out, ids)" + body);
					const size_t copied = detail::engine_access::parallel_state(*e).last_objects_copied;
					check_eq(expected, e->execute("to_string(out);").to_string(), std::to_string(workers) + " workers");
					if (c.copied) { check_eq(c.copied, copied, std::to_string(workers) + " workers' copies"); } else { check_true(copied >= 1000, std::to_string(copied) + " copies"); }
					check_eq(size_t(0), detail::engine_access::parallel_state(*e).last_objects_left, std::to_string(workers) + " workers drop what they copied themselves");
				});
			}
		});

		// A lane's copies of captured elements die as its chunk ends, in a region that fails midway too: what it put into an output is a value of its own
		test("what_a_lane_hands_out_of_an_element_it_copied_outlives_the_copy", [this]() {
			struct handed { const char* type; const char* code; const char* shown; };
			const handed cases[] = {
				{"Named", "o = named[i];", "${out[3].name} ${out[60].cloud}"},
				{"Named", "o = named[i]; o.cloud += 1.0;", "${out[3].name} ${out[60].cloud}"},
				{"Named", "o = rows[i].cells[1];", "${out[3].name} ${out[60].cloud}"},
				{"Named", "const Named& a = named[i]; o = a;", "${out[3].name} ${out[60].cloud}"},
				{"array<Named>", "o = rows[i].cells;", "${out[3].size()} ${out[3][1].cloud} ${out[60][0].name}"},
				{"array<Named>", "o = []; o.push(named[i]); o.push(rows[i].cells[0]);", "${out[3].size()} ${out[60][0].cloud} ${out[60][1].name}"},
				{"Row", "o = rows[i];", "${out[3].label} ${out[60].cells[1].cloud}"},
				{"Row", "o = rows[i]; o.cells[0].name = `cell ${i}`; o.cells.push(named[i]);", "${out[3].cells[0].name} ${out[60].cells[2].name} ${rows[4].cells.size()}"},
				{"var", "o = named[i];", "${out[3].name} ${out[60].cloud}"},
				{"string", "o = named[i].name;", "${out[3]} ${out[60]}"},
				{"Named", "if (i == 38) { const Row& r = rows[i]; throw r.label; } o = named[i];", "${named[38].name} ${rows[38].cells[1].cloud}"},
			};
			const char* const program = R"(
				class Named { float cloud = 1.0; string name = "a name longer than the small buffer"; }
				class Row { array<Named> cells = [Named(), Named()]; string label = "a row's label, longer than the small buffer"; }
				array<Named> named; array<Row> rows; array<int> ids;
				for (int k = 0; k < 40; ++k) { Named n; n.cloud = k; n.name = `a name longer than the small buffer ${k}`; named.push(n); Row r; r.cells[1].cloud = k; rows.push(r); }
				for (int k = 0; k < 64; ++k) { ids.push(k * 13 % 40); }
			)";
			for (const size_t workers : { 1, 2, 8 }) {
				check_each(cases, [&](const handed& c) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					e->execute(std::string(program) + "array<" + c.type + "> out; out.resize(64);");
					const auto answer = [&](const std::string& loop) {
						std::string raised;
						for (int round = 0; round < 20; ++round) {   // the blocks of one round's copies are the next one's
							try { e->execute(loop); } catch (const std::exception& refused) { raised = refused.what(); }
						}
						raised = raised.substr(0, raised.find('\n'));
						return (raised.empty() ? "" : "raised: ") + raised.substr(0, raised.find(" at ")) + e->execute("`" + std::string(c.shown) + "`").to_string();
					};
					const std::string body = std::string(" { ") + c.code + " }";
					const std::string expected = answer("for (int j = 0; j < 64; ++j) { auto& o = out[j]; int i = ids[j];" + body + " }");
					e->execute("out.clear(); out.resize(64);");
					check_eq(expected, answer("parallel_for (auto& o, int i : out, ids)" + body), std::to_string(workers) + " workers");
					check_eq(size_t(0), detail::engine_access::parallel_state(*e).last_objects_left, std::to_string(workers) + " workers drop what they copied themselves");
				});
			}
		});

		test("an_object_whose_class_runs_a_destructor_is_no_capture", [this]() {
			auto e = make_engine();
			e->execute("class Ended { int v = 1; string s = \"x\"; ~Ended() { v = 0; } } class Holds { Ended e; } array<Ended> ended = [Ended(), Ended()]; Holds holds; array<int> out = [0, 0];");
			for (const std::string body : { "ended[i].v", "holds.e.v" }) {
				std::string message;
				try { e->execute("parallel_for (int i, int& o : [0, 1], out) { o = " + body + "; }"); } catch (const std::exception& refused) { message = refused.what(); }
				check_true(message.find("is not value-semantic (an object whose class runs a destructor)") != std::string::npos, body + ": " + message);
			}
		});

		// Every lane reads the one element first, so all of them copy it at once: the walk may count nothing in it and build nothing
		test("lanes_that_read_one_element_first_change_nothing_in_it", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(8);
			check_eq(std::string("0 10 11 12 13 14 15 16 17 18 19 20 9 "), e->execute(R"JAI(
				class Leaf { int n = 1; string label = "a leaf's label, longer than the small buffer"; }
				class Base { string kind = "the base's text, longer than the small buffer"; }
				class Tree : Base {
					string name = "a tree's name, longer than the small buffer"; map<string, int> counts; map<string, Leaf> held;
					array<Leaf> leaves = [Leaf(), Leaf()]; array<string> notes = ["one note longer than the small buffer", "two"];
				}
				array<int> out; out.resize(64);
				int wrong = 0; string order = "";
				for (int round = 0; round < 100; ++round) {
					array<Tree> trees = [Tree(), Tree()];
					for (int k = 20; k > 8; --k) { trees[0].counts[to_string(k)] = k; trees[0].held[`leaf ${k}`] = Leaf(); }
					parallel_for (int& o : out) {
						const Tree& t = trees[0];
						o = t.name.size() + t.kind.size() + t.counts.size() + t.held["leaf 9"].label.size() + t.leaves[1].label.size() + t.notes[1].size();
					}
					const Tree& t = trees[0];
					int expected = t.name.size() + t.kind.size() + t.counts.size() + t.held["leaf 9"].label.size() + t.leaves[1].label.size() + t.notes[1].size();
					for (int o : out) { if (o != expected) { ++wrong; } }
					if (round == 0) { for (const auto& [k, n] : t.counts) { order += k + " "; } }
				}
				`${wrong} ${order}`;
			)JAI").to_string());
		});

		// What a captured object can hold is read off its class, what it does hold decides: a method or an operator that writes refuses nothing where the
		// container is empty
		test("a_class_only_an_empty_container_could_hold_refuses_nothing", [this]() {
			const char* const bodies[] = {
				"for (const Cell& c : box.cells) { o += c.look(); }",
				"for (const Cell& c : boxes[1].cells) { o += c.look(); }",
				"if (box.cells.size() > 0) { o = box.cells[0].bump(); }",
				"if (boxes[1].cells.size() > 0) { o = boxes[1].cells[0].bump(); }",
				"if (box.cells.size() > 1) { o = box.cells[0] == box.cells[1] ? 1 : 0; }",
				"if (boxes[1].cells.size() > 1) { o = boxes[1].cells[0] == boxes[1].cells[1] ? 1 : 0; }",
				"o = box.kept.size() + boxes[1].kept.size();",
			};
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(2);
			e->execute(R"(
				class Cell { int n = 1; string s = "c"; int bump() { n += 1; return n; } int look() { return n; } bool operator==(const Cell& o) { n += 1; return n == o.n; } }
				class Box { map<string, Cell> kept; array<Cell> cells; string id = "b"; }
				Box box; array<Box> boxes = [Box(), Box()]; array<int> out = [0, 0, 0, 0];
			)");
			check_each(bodies, [&](const char* body) { check_eq(std::string("[0, 0, 0, 0]"), e->execute(std::string("parallel_for (int& o : out) { ") + body + " } to_string(out);").to_string()); });
			e->execute("box.cells.push(Cell()); boxes[1].cells.push(Cell());");
			for (const char* body : { bodies[2], bodies[3] }) {
				const std::string told = error_of(e, std::string("parallel_for (int& o : out) { ") + body + " }");
				check_true(told.find("method 'bump' of 'Cell' writes its object") != std::string::npos, told);
			}
		});

		// A lane allocates the objects in the element it copies: a class one of them has is ready for that when it was declared again since the last region
		test("a_class_declared_again_is_ready_before_a_lane_copies_an_element_that_holds_one", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(8);
			check_eq((int64_t)15, execute_units(*e, R"(
				class Named { float cloud = 1.0; string name = "n"; }
				@@
				class Shelf { map<string, Named> kept; string id = "s"; }
				array<Shelf> shelves; array<int> ids; array<int> out;
				for (int k = 0; k < 64; ++k) { Shelf s; s.kept["a"] = Named(); shelves.push(s); ids.push(k); out.push(0); }
				parallel_for (int& o, int i : out, ids) { o = shelves[i].id.size(); }
				@@
				class Named { float cloud = 1.0; string name = "n"; int extra = 7; int twice() { return extra * 2; } }
				@@
				parallel_for (int& o, int i : out, ids) { o = shelves[i].id.size(); }
				parallel_for (int& o, int i : out, ids) { o = shelves[i].kept["a"].twice() + shelves[i].kept["a"].name.size(); }
				out[63];
			)").as_int());
		});

		// The copies count against the memory cap, which raises in the lane that made them: the region ends as any that raised, and the program's array is as it was
		test("the_copy_of_an_element_that_passes_the_memory_cap_raises_in_its_lane", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->execution_budget(0);
			e->parallel_thread_count(2);
			e->execute(R"(
				class Named { float cloud = 1.0; string name = "n"; }
				string filler = "x"; for (int k = 0; k < 8; ++k) { filler = filler + filler; }
				array<Named> named; array<int> ids; array<int> out;
				for (int k = 0; k < 1000; ++k) { Named n; n.cloud = k; n.name = `${filler}${k}`; named.push(n); ids.push(k); out.push(0); }
				string told = "none";
			)");
			e->memory_cap(96 * 1024);
			const std::string told = e->execute("try { parallel_for (int& o, int i : out, ids) { o = named[i].name.size(); } } catch (e) { told = `${e}`; } told;").to_string();
			e->memory_cap(0);
			check_true(told.find("memory cap") != std::string::npos, told);
			const int64_t written = e->execute("int written = 0; for (int o : out) { if (o != 0) { ++written; } } written;").as_int();
			check_true(written > 0 && written < 1000, std::to_string(written) + " elements were written before the raise");
			check_eq((int64_t)0, e->execute("int wrong = 0; for (int k = 0; k < 1000; ++k) { if (named[k].name != `${filler}${k}` || named[k].cloud != k) { ++wrong; } } wrong + named.size() - 1000;").as_int());
			e->execute("parallel_for (int& o, int i : out, ids) { o = named[i].name.size(); }");
			check_eq((int64_t)259, e->execute("out[999]").as_int());
		});

		// Every lane reads the one element first, so all of them copy it at once: the walk may count nothing in it and build nothing
		test("lanes_that_read_one_element_first_change_nothing_in_it", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(8);
			check_eq(std::string("0 10 11 12 13 14 15 16 17 18 19 20 9 "), e->execute(R"JAI(
				class Leaf { int n = 1; string label = "a leaf's label, longer than the small buffer"; }
				class Base { string kind = "the base's text, longer than the small buffer"; }
				class Tree : Base {
					string name = "a tree's name, longer than the small buffer"; map<string, int> counts; map<string, Leaf> held;
					array<Leaf> leaves = [Leaf(), Leaf()]; array<string> notes = ["one note longer than the small buffer", "two"];
				}
				array<int> out; out.resize(64);
				int wrong = 0; string order = "";
				for (int round = 0; round < 100; ++round) {
					array<Tree> trees = [Tree(), Tree()];
					for (int k = 20; k > 8; --k) { trees[0].counts[to_string(k)] = k; trees[0].held[`leaf ${k}`] = Leaf(); }
					parallel_for (int& o : out) {
						const Tree& t = trees[0];
						o = t.name.size() + t.kind.size() + t.counts.size() + t.held["leaf 9"].label.size() + t.leaves[1].label.size() + t.notes[1].size();
					}
					const Tree& t = trees[0];
					int expected = t.name.size() + t.kind.size() + t.counts.size() + t.held["leaf 9"].label.size() + t.leaves[1].label.size() + t.notes[1].size();
					for (int o : out) { if (o != expected) { ++wrong; } }
					if (round == 0) { for (const auto& [k, n] : t.counts) { order += k + " "; } }
				}
				`${wrong} ${order}`;
			)JAI").to_string());
		});

		test("typed_object_whole_read_of_nested_object_detaches_its_strings", [this]() {
			// Copying a nested object by value copies every handle below it: the reach filter
			// must open the whole subtree (a shared literal string would race otherwise)
			auto e = make_engine();
			jai::stdlib::register_all(e);
			e->execution_budget(0);
			e->parallel_thread_count(8);
			auto r = e->execute(R"(
				class Leaf { int v = 0; string tag = "leaf"; Leaf() {} Leaf(int n) { v = n; } }
				class Node { Leaf a = Leaf(0); Node() {} Node(int n) { a = Leaf(n); } }
				array<Node> nodes = [];
				for (int i = 0; i < 2000; i++) { nodes.push(Node(i)); }
				for (int r = 0; r < 4; r++) {
					parallel_for (auto& n : nodes) { auto l = n.a; l.tag = l.tag + "!"; n.a.v = l.v + 1; }
				}
				return [nodes[0].a.v, nodes[1999].a.v, nodes[7].a.tag];
			)");
			const auto& vals = r.as_array();
			check_eq((int64_t)4, vals[0].as_int());
			check_eq((int64_t)2003, vals[1].as_int());
			check_eq(std::string("leaf"), vals[2].as<std::string>());
		});

		test("typed_object_admitted_method_call", [this]() {
			auto e = make_engine();
			e->parallel_thread_count(4);
			auto r = e->execute(R"(
				class Cell { int v = 0; Cell() {} Cell(int n) { v = n; } int doubled() { return v * 2; } }
				array<Cell> a = [];
				for (int i = 0; i < 32; i++) { a.push(Cell(i)); }
				parallel_for (auto& c : a) { c.v = c.doubled(); }
				return a[3].v * 1000 + a[31].v;
			)");
			check_eq((int64_t)6062, r.as_int());
		});

		test("prewarm_class_reached_through_typed_array_field", [this]() {
			// n.extras[0].v: Leaf is reached only through an array<Leaf> field - its shapes (field
			// symbols, the Leaf& twin) must be warm before the first worker touch. Fresh engine per
			// worker count so the first region is cold; leaf/xs siblings pin the shapes that worked
			const std::string src = R"(
				class Leaf { int v = 0; }
				class Node { Leaf leaf = Leaf(); array<int> xs = [0]; array<Leaf> extras = [Leaf(), Leaf()]; }
				array<Node> nodes = [];
				array<Node> serial = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); serial.push(Node()); }
				parallel_for (auto& n : nodes) { n.extras[0].v = n.extras[0].v + 1; n.leaf.v = n.leaf.v + 2; n.xs[0] = n.xs[0] + 3; n.extras[1].v = n.extras[0].v * 5; }
				for (auto& n : serial) { n.extras[0].v = n.extras[0].v + 1; n.leaf.v = n.leaf.v + 2; n.xs[0] = n.xs[0] + 3; n.extras[1].v = n.extras[0].v * 5; }
				var p = []; var q = [];
				for (auto n : nodes) { p.push([n.extras[0].v, n.extras[1].v, n.leaf.v, n.xs[0]]); }
				for (auto n : serial) { q.push([n.extras[0].v, n.extras[1].v, n.leaf.v, n.xs[0]]); }
				return [p, q];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				check_matches_serial_at(e, src, {workers});
				auto r = e->execute(src);
				const auto& row = r.as_array()[0].as_array()[5].as_array();
				check_eq((int64_t)1, row[0].as_int());
				check_eq((int64_t)5, row[1].as_int());
			}
		});

		test("prewarm_two_container_levels", [this]() {
			// array<Node> -> array<Mid> -> array<Leaf> -> field: every class below the element is
			// reached through a typed container only
			const std::string src = R"(
				class Leaf { int v = 1; }
				class Mid { array<Leaf> leaves = [Leaf(), Leaf(), Leaf()]; }
				class Node { array<Mid> mids = [Mid(), Mid()]; }
				array<Node> nodes = [];
				array<Node> serial = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); serial.push(Node()); }
				parallel_for (auto& n : nodes) { n.mids[1].leaves[2].v = n.mids[1].leaves[2].v + n.mids[0].leaves[0].v * 4; }
				for (auto& n : serial) { n.mids[1].leaves[2].v = n.mids[1].leaves[2].v + n.mids[0].leaves[0].v * 4; }
				var p = []; var q = [];
				for (auto n : nodes) { p.push([n.mids[1].leaves[2].v, n.mids[0].leaves[0].v]); }
				for (auto n : serial) { q.push([n.mids[1].leaves[2].v, n.mids[0].leaves[0].v]); }
				return [p, q];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				check_matches_serial_at(e, src, {workers});
				check_eq((int64_t)5, e->execute(src).as_array()[0].as_array()[9].as_array()[0].as_int());
			}
		});

		test("prewarm_map_of_typed_arrays_field", [this]() {
			// map<string, array<Leaf>>: the class sits below a map value type's element type
			const std::string src = R"(
				class Leaf { int v = 2; }
				class Node { map<string, array<Leaf>> groups = {"a": [Leaf()], "b": [Leaf(), Leaf()]}; }
				array<Node> nodes = [];
				array<Node> serial = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); serial.push(Node()); }
				parallel_for (auto& n : nodes) { n.groups["b"][1].v = n.groups["b"][1].v + n.groups["a"][0].v * 3; }
				for (auto& n : serial) { n.groups["b"][1].v = n.groups["b"][1].v + n.groups["a"][0].v * 3; }
				var p = []; var q = [];
				for (auto n : nodes) { p.push([n.groups["b"][1].v, n.groups["a"][0].v]); }
				for (auto n : serial) { q.push([n.groups["b"][1].v, n.groups["a"][0].v]); }
				return [p, q];
			)";
			for (size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				auto e = make_engine();
				check_matches_serial_at(e, src, {workers});
				check_eq((int64_t)8, e->execute(src).as_array()[0].as_array()[3].as_array()[0].as_int());
			}
		});

		test("member_path_string_subscript_reads_on_workers", [this]() {
			// a member path's general walk pushes its constant key as a fresh string, never the chunk's shared literal (the XTHREAD
			// canary build aborts at the first worker touch of the literal's count; plain builds tore it ~30% of runs)
			const std::string src = R"(
				class Leaf { int v = 1; }
				class Node { map<string, array<Leaf>> groups = {"a": [Leaf()], "b": [Leaf(), Leaf()]}; }
				array<Node> nodes = [];
				for (int i = 0; i < 512; i++) { nodes.push(Node()); }
				for (int r = 0; r < 8; r++) {
					parallel_for (auto& n : nodes) { n.groups["b"][1].v = n.groups["b"][1].v + n.groups["a"][0].v; }
				}
				return nodes[511].groups["b"][1].v;
			)";
			for (int round = 0; round < 8; ++round) {
				auto e = make_engine();
				e->parallel_thread_count(8);
				check_eq((int64_t)9, e->execute(src).as_int());
			}
		});

		test("prewarm_reaches_nested_classes_without_the_element_proof", [this]() {
			// An untyped source never scans the slot tags for element classes: the classes the body reaches must come from the
			// seed shapes and the members the body names
			const std::string typed = R"(
				class Leaf { int v = 0; }
				class Mid { array<Leaf> leaves = [Leaf()]; }
				class Node { array<Leaf> extras = [Leaf()]; array<Mid> mids = [Mid()]; map<string, array<Leaf>> groups = {"a": [Leaf()]}; }
				array<Node> nodes = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); }
				parallel_for (auto& n : nodes) { n.extras[0].v = n.extras[0].v + 1; n.mids[0].leaves[0].v = n.mids[0].leaves[0].v + 2; n.groups["a"][0].v = n.groups["a"][0].v + 3; }
				return [nodes[0].extras[0].v, nodes[63].mids[0].leaves[0].v, nodes[31].groups["a"][0].v];
			)";
			const std::string hetero = R"(
				class Leaf { int v = 0; }
				class Mid { array<Leaf> leaves = [Leaf()]; }
				class Node { array<Leaf> extras = [Leaf()]; array<Mid> mids = [Mid()]; map<string, array<Leaf>> groups = {"a": [Leaf()]}; }
				var nodes = [];
				for (int i = 0; i < 64; i++) { nodes.push(Node()); }
				parallel_for (auto& n : nodes) { n.extras[0].v = n.extras[0].v + 1; n.mids[0].leaves[0].v = n.mids[0].leaves[0].v + 2; n.groups["a"][0].v = n.groups["a"][0].v + 3; }
				return [nodes[0].extras[0].v, nodes[63].mids[0].leaves[0].v, nodes[31].groups["a"][0].v];
			)";
			for (const std::string* src : {&typed, &hetero}) {
				auto e = make_engine();
				e->parallel_thread_count(4);
				auto r = e->execute(*src);
				const auto& vals = r.as_array();
				check_eq((int64_t)1, vals[0].as_int());
				check_eq((int64_t)2, vals[1].as_int());
				check_eq((int64_t)3, vals[2].as_int());
			}
		});

		test("prewarm_member_seed_follows_classes_registered_redefined_and_widened_between_regions", [this]() {
			// one statement's regions keep the classes an untyped source's members reach while no class is registered or redefined and no
			// class's shape moves: a class registered between two regions is warmed for the second (a worker meeting a shape the barrier did
			// not warm raises), and a class redefined or given a field so that it now declares a member the body names joins the seed
			const std::string classes = R"(
class Leaf { int v = 0; }
class Node { array<Leaf> extras = [Leaf()]; }
class Bare { int w = 0; }
class Plain { int w = 0; }
)";
			const std::string classes_redefined = R"(
class Leaf { int v = 0; }
class Node { array<Leaf> extras = [Leaf()]; }
class Bare { array<Leaf> extras = [Leaf()]; }
class Plain { int w = 0; }
)";
			const std::string first = R"(
var nodes = [];
for (int i = 0; i < 64; i++) { nodes.push(Node()); }
function run() -> int { parallel_for (auto& n : nodes) { n.extras[0].v = n.extras[0].v + 1; } int s = 0; for (var n : nodes) { s = s + n.extras[0].v; } return s; }
run();
)";
			const std::string registered = R"(
class Leaf2 { int v = 10; }
class Node2 { array<Leaf2> extras = [Leaf2()]; }
nodes = [];
for (int i = 0; i < 64; i++) { nodes.push(Node2()); }
run();
)";
			const std::string redefined = "nodes = []; for (int i = 0; i < 64; i++) { nodes.push(Bare()); } run();";
			auto seeded = [](engine& a_engine, const char* a_class) {
				auto cd = detail::engine_access::get_class_registry(a_engine).find_script_class(a_class);
				if (!cd) return false;
				for (const auto& [body, statement] : detail::engine_access::parallel_state(a_engine).statements) {
					if (std::find(statement->member_seed.begin(), statement->member_seed.end(), cd->get_type_info().get()) != statement->member_seed.end()) return true;
				}
				return false;
			};
			for (const backend_type which : { backend_type::interpreter, backend_type::vm }) {
				for (const size_t workers : { size_t(1), size_t(4) }) {
					const std::string tag = std::string(which == backend_type::vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers)";
					auto e = jai::foundry::make_default_engine();
					e->set_backend(which);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					auto step = [&](const std::string& a_source, const char* a_path) {
						try { return (a_path ? e->execute_file_source(a_path, a_source) : e->execute(a_source)).to_string(); }
						catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
					};
					step(classes, "D:/virtual/member_seed/classes.jai");
					check_eq(std::string("64"), step(first, nullptr), "the first region" + tag);
					check(seeded(*e, "Node") && !seeded(*e, "Bare") && !seeded(*e, "Plain"), "the first region's seed: the classes declaring extras or v" + tag);
					check_eq(std::string("704"), step(registered, nullptr), "a class registered between two regions" + tag);
					check(seeded(*e, "Node2"), "the registered class joins the seed" + tag);
					step(classes_redefined, "D:/virtual/member_seed/classes.jai");
					check_eq(std::string("64"), step(redefined, nullptr), "a class redefined to declare the member" + tag);
					check(seeded(*e, "Bare"), "the redefined class joins the seed" + tag);
					detail::engine_access::get_class_registry(*e).find_script_class("Plain")->add_field("extras");
					check_eq(std::string("128"), step("run();", nullptr), "a field added between two regions" + tag);
					check(seeded(*e, "Plain"), "the class given the field joins the seed" + tag);
				}
			}
		});

		test("prewarm_covers_var_and_auto_copies_of_handles_and_typed_containers", [this]() {
			// a var copy of a handle takes its rebindable twin, of a typed container its dynamic twin, auto takes the plain
			// spelling back and lock() a shared_ptr: every shape is interned at the barrier, never by a worker
			const std::string prelude = R"(
				class C { int x = 0; }
				array<shared_ptr<C>> hs = [];
				array<weak_ptr<C>> ws = [];
				array<array<int>> grid = [];
				array<map<string, int>> ms = [];
				for (int i = 0; i < 64; i++) { shared_ptr<C> h = new C(); hs.push(h); ws.push(h); grid.push([i]); ms.push({"a": i}); }
			)";
			const std::string tally = R"(
				int total = 0;
				for (auto h : hs) { total += h.x; }
				return total;
			)";
			const std::vector<std::pair<std::string, int64_t>> bodies {
				{"parallel_for (var p : hs) { var u = p; u.x = u.x + 1; }", 64},
				{"parallel_for (auto p : hs) { var u = p; auto v = u; v.x = v.x + 2; }", 128},
				{"parallel_for (var w : ws) { var l = w.lock(); l.x = l.x + 3; }", 192},   // distinct objects: each weak element's lock() is its own
				{"parallel_for (var r : grid) { var c = r; int n = c.size(); }", 0},
				{"parallel_for (var m : ms) { var c = m; int n = c[\"a\"]; }", 0},
			};
			for (const auto& [body, expected] : bodies) {
				auto e = make_engine();
				e->parallel_thread_count(4);
				auto r = e->execute(prelude + body + tally);
				check_eq(expected, r.as_int(), body);
			}
		});

		test("typed_object_determinism_across_worker_counts", [this]() {
			std::string first;
			for (size_t workers : {1, 2, 4, 8}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->parallel_thread_count(workers);
				auto r = e->execute(R"(
					class P { float x = 0.0; float y = 0.0; P() {} P(int i) { x = 1.0 * i; y = 0.5 * i; } }
					array<P> ps = [];
					for (int i = 0; i < 300; i++) { ps.push(P(i)); }
					parallel_for (auto& p : ps) { p.y = math::sqrt(p.x) * 3.7 + p.y; }
					var out = [];
					for (auto p : ps) { out.push(p.y); }
					return to_json(out);
				)");
				if (first.empty()) { first = r.as<std::string>(); }
				else { check_eq(first, r.as<std::string>()); }
			}
		});
	}
};

// These hooks model exceptions at named region/pool stages. They do not replace
// the allocator or claim coverage of every nested allocation inside the STL.
class parallel_region_fault_tests : public suite {
public:
	parallel_region_fault_tests() : suite("Parallel Region Faults") {}

	struct fault_trace {
		std::thread::id main_thread = std::this_thread::get_id();
		std::vector<std::pair<std::string, size_t>> visits;
		size_t fail_ordinal = SIZE_MAX;
		const char* fail_point = nullptr;
		bool fired = false;

		static void visit(void* context, const char* point, size_t index) {
			auto& trace = *static_cast<fault_trace*>(context);
			// Worker checkpoints have their own pool/worker tests. This sweep's
			// ordinal is deterministic and its trace needs no shared mutable state.
			if (std::this_thread::get_id() != trace.main_thread) { return; }
			const size_t ordinal = trace.visits.size();
			trace.visits.emplace_back(point, index);
			if (!trace.fired && (ordinal == trace.fail_ordinal ||
			    (trace.fail_point && std::strcmp(point, trace.fail_point) == 0))) {
				trace.fired = true;
				throw std::bad_alloc();
			}
		}
	};

	struct fixture {
		std::shared_ptr<engine> eng;
		jai::jaibite call;
		const script_array* input = nullptr;
	};

	// 0: transform, 1: in-place statement, 2: class-valued transform. The third
	// shape reaches deferred registration, which primitive results cannot cover.
	// 32 elements reach every stage 256 do; each element adds two registration stages to a sweep.
	static fixture prepare(int shape, bool warm) {
		fixture result;
		result.eng = make_engine();
		result.eng->execution_budget(0);
		result.eng->parallel_thread_count(4);
		result.eng->execute(R"(
			int fault_bias = 7;
			array<int> fault_lookup = [3];
			array<string> fault_snapshot = ["a", "b"];
			string fault_label = "abc";
		)");
		if (shape == 2) {
			result.eng->execute(R"(
				class FaultCell { int value = 0; FaultCell() {} }
				array<FaultCell> fault_input = [];
				for (int i = 0; i < 32; i++) { fault_input.push(FaultCell()); }
				FaultCell fault_step(FaultCell x) {
					x.value = fault_bias + fault_lookup[0] + fault_snapshot.size() + fault_label.size();
					return x;
				}
			)");
			result.call = result.eng->jaibite(R"(
				var fault_output = parallel_transform(fault_input, fault_step);
				fault_output[31].value;
			)");
		} else {
			result.eng->execute(R"(
				var fault_input = [];
				for (int i = 0; i < 32; i++) { fault_input.push(i); }
				int fault_step(int x) {
					return x * 0 + fault_bias + fault_lookup[0] + fault_snapshot.size() + fault_label.size();
				}
			)");
			result.call = result.eng->jaibite(shape == 1 ? R"(
				parallel_for (auto& x : fault_input) {
					x = fault_bias + fault_lookup[0] + fault_snapshot.size() + fault_label.size();
				}
				fault_input[31];
			)" : R"(
				var fault_output = parallel_transform(fault_input, fault_step);
				fault_output[31];
			)");
		}
		result.input = result.eng->get_variable("fault_input").unchecked_array_node();
		if (warm) { check_eq(script_int(15), result.eng->execute(result.call).as_int()); }
		// Adaptive fan-out is a performance hint, not a semantic input. Remove the
		// measured cost from this test so fresh/warm ordinal traces use four slots.
		auto& state = detail::engine_access::parallel_state(*result.eng);
		state.worker_overhead_ns = 0.0;
		for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
		return result;
	}

	static void arm(engine& eng, fault_trace& trace) {
		auto& faults = detail::engine_access::parallel_state(eng).faults;
		faults.context = &trace;
		faults.callback = &fault_trace::visit;
	}

	static void disarm(engine& eng) {
		auto& faults = detail::engine_access::parallel_state(eng).faults;
		faults.callback = nullptr;
		faults.context = nullptr;
	}

	static bool execute_injected(fixture& fixture, fault_trace& trace) {
		arm(*fixture.eng, trace);
		bool failed = false;
		try { fixture.eng->execute(fixture.call); }
		catch (const std::exception&) { failed = true; }
		catch (...) {
			disarm(*fixture.eng);
			throw;
		}
		disarm(*fixture.eng);
		return failed;
	}

	static void check_recovered(fixture& fixture, const std::string& label) {
		auto& eng = *fixture.eng;
		check_false(detail::engine_access::parallel_region_active(eng), label + ": active region survived");
		check_false(detail::engine_access::parallel_state(eng).region_running, label + ": running flag survived");
		check_false(detail::engine_access::get_symbolizer(eng)->frozen(), label + ": symbolizer stayed frozen");
		check_eq(uint32_t(0), fixture.input->live_elem_refs, label + ": input cursor survived");
		check_eq(script_int(42), eng.execute("int after_injected_failure() { return 42; } after_injected_failure();").as_int(), label);
		check_eq(script_int(15), eng.execute(fixture.call).as_int(), label + ": following identical region");
		check_false(detail::engine_access::parallel_region_active(eng), label);
		check_false(detail::engine_access::get_symbolizer(eng)->frozen(), label);
		check_eq(uint32_t(0), fixture.input->live_elem_refs, label + ": following region retained input");
	}

	void forge_tests() override {
		test("task_storage_failure_restores_activation", [this]() {
			auto fixture = prepare(0, false);
			fault_trace trace;
			trace.fail_point = "region.tasks_reserve";
			const bool failed = execute_injected(fixture, trace);
			const bool inactive = !detail::engine_access::parallel_region_active(*fixture.eng);
			const bool unfrozen = !detail::engine_access::get_symbolizer(*fixture.eng)->frozen();
			const bool stopped = !detail::engine_access::parallel_state(*fixture.eng).region_running;
			// This particular point precedes every region submission. Repair only
			// after observing the flags so the test can fail safely on the old code.
			detail::engine_access::parallel_state(*fixture.eng).active_region = nullptr;
			detail::engine_access::parallel_state(*fixture.eng).region_running = false;
			detail::engine_access::get_symbolizer(*fixture.eng)->set_frozen(false);
			check_true(trace.fired, "region.tasks_reserve checkpoint was not reached");
			check_true(failed, "injected allocation failure did not reach the caller");
			check_true(inactive, "allocation failure left a dangling active-region table");
			check_true(unfrozen, "allocation failure left the symbolizer frozen");
			check_true(stopped, "allocation failure left the reentrancy flag set");
			check_recovered(fixture, "task storage");
		});

		test("a_failed_statement_leaves_the_others_their_bindings_and_is_bound_again", [this]() {
			for (const char* point : { "region.worker_slot", "region.worker_arguments", "region.capture_publish", "region.method_function", "region.prewarm", "region.tasks_reserve" }) {
				auto eng = make_engine();
				eng->execution_budget(0);
				eng->parallel_thread_count(4);
				eng->execute(R"(
					int twice(int x) { return x * 2; }
					class Cell { int v = 0; Cell(int a) { v = a; } void gain(int k) { v += twice(k); } }
					array<Cell> cells = [];
					for (int i = 0; i < 32; i++) { cells.push(Cell(i)); }
					void first(int k) { parallel_for (auto& c : cells) { c.gain(k); } }
					void second(int k) { parallel_for (auto& c : cells) { c.gain(k * 10); } }
					void third(int k) { parallel_for (auto& c : cells) { c.v = twice(c.v) - k; } }
				)");
				const auto shown = [&] { return eng->execute("cells[31].v;").as_int(); };
				const auto every_worker = [&]() -> detail::parallel_engine_state& {
					auto& state = detail::engine_access::parallel_state(*eng);
					state.worker_overhead_ns = 0.0;
					for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
					return state;
				};
				eng->execute("first(1);");
				every_worker();
				eng->execute("second(1); third(60);");
				check_eq(script_int(46), shown(), point);   // (31 + 2 + 20) * 2 - 60
				auto& state = every_worker();
				const uint64_t built = state.bindings_built;
				fault_trace trace;
				trace.fail_point = point;
				bool failed = false;
				arm(*eng, trace);
				try { eng->execute("second(1);"); }
				catch (const std::exception&) { failed = true; }
				disarm(*eng);
				check_eq(trace.fired, failed, std::string(point) + ": the failure reaches the caller");
				check_eq(failed ? script_int(46) : script_int(66), shown(), std::string(point) + ": no element ran");
				if (!failed) { continue; }   // a kept binding does not pass region.method_function again
				every_worker();
				eng->execute("third(1); first(1);");
				check_eq(script_int(93), shown(), point);
				check_eq(built, state.bindings_built, std::string(point) + ": the others keep theirs");
				every_worker();
				eng->execute("second(2);");
				check_eq(script_int(133), shown(), point);
				every_worker();
				eng->execute("first(1); second(1); third(100);");
				check_eq(script_int(210), shown(), point);
				check(state.bindings_built <= built + 4, std::string(point) + ": the failed one is bound again once");
			}
		});

		test("building_the_worker_pool_is_not_charged_to_the_budget", [this]() {
			// an oversubscribed host can take seconds to start threads; the region's first pool build stands in for that here.
			// The caller's deadline moves later by the build's own time: read as the absolute deadline before and after the
			// region, the move covers the injected 200 ms however loaded the machine is, and a build left uncredited moves it 0
			auto eng = make_engine();
			eng->parallel_thread_count(4);
			eng->execution_budget(60.0);
			std::atomic<int> builds{0};
			auto& faults = detail::engine_access::parallel_state(*eng).faults;
			faults.context = &builds;
			faults.callback = [](void* context, const char* point, size_t) {
				if (std::strcmp(point, "region.pool_create") == 0) {
					static_cast<std::atomic<int>*>(context)->fetch_add(1);
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
				}
			};
			std::vector<std::chrono::steady_clock::time_point> deadlines;
			engine* raw_eng = eng.get();
			eng->add_function("deadline_mark", [raw_eng, &deadlines]() { deadlines.push_back(detail::engine_access::get_execution_backend(*raw_eng)->execution_deadline()); });
			eng->execute(R"(
				array<int> xs = [];
				for (int i = 0; i < 4096; i++) { xs.push(i); }
				deadline_mark();
				parallel_for (auto& x : xs) { x = x + 1; }
				deadline_mark();
			)");
			faults.callback = nullptr;
			faults.context = nullptr;
			check_eq(1, builds.load(), "the region built its pool once");
			check_eq((size_t)2, deadlines.size());
			check_true(deadlines[1] - deadlines[0] >= std::chrono::milliseconds(200), "the deadline moved later by the pool build's time");
		});

		test("worker_argument_failure_is_not_silently_swallowed", [this]() {
			auto fixture = prepare(0, false);
			auto call = fixture.eng->jaibite("parallel_transform(fault_input, fault_step).size();");
			std::atomic<bool> fired{false};
			auto& faults = detail::engine_access::parallel_state(*fixture.eng).faults;
			faults.context = &fired;
			faults.callback = [](void* context, const char* point, size_t index) {
				auto& fired = *static_cast<std::atomic<bool>*>(context);
				if (std::strcmp(point, "region.worker_arguments") == 0 && index > 0 && !fired.exchange(true)) {
					throw std::bad_alloc();
				}
			};
			bool failed = false;
			try { fixture.eng->execute(call); }
			catch (const std::exception&) { failed = true; }
			disarm(*fixture.eng);
			check_true(fired.load(), "worker argument allocation checkpoint was not reached");
			check_true(failed, "worker argument allocation failure was silently swallowed");
			check_recovered(fixture, "worker arguments");
		});

		test("an_exception_escaping_a_pool_worker_chunk_fails_the_region", [this]() {
			// A host exception the backends do not convert (no std::exception base) left the
			// pool worker's chunk; the pool swallowed it and the region returned as if it ran.
			// 256 elements over 4 threads deal blocks of 16: element 3 is the calling thread's
			// chunk, 20 a pool worker's, 50 and 70 a later worker's and the caller's again.
			struct host_failure { script_int at; };
			const std::pair<script_int, script_int> cases[] = { {3, -1}, {20, -1}, {20, 70}, {70, 20}, {50, 20} };
			for (const auto& [first, second] : cases) {
				auto eng = make_engine();
				eng->parallel_thread_count(4);
				eng->add_function("sign", [](script_int a_x, script_int a_first, script_int a_second) -> script_int {
					if (a_x == a_first || a_x == a_second) { throw host_failure{a_x}; }
					return 0;
				});
				eng->execute("array<int> xs = []; for (int i = 0; i < 256; i++) { xs.push(i); }");
				script_int thrown_at = -2;
				try {
					eng->execute("parallel_for (auto& x : xs) { x = x + sign(x, " + std::to_string(first) + ", " + std::to_string(second) + "); }");
				} catch (const host_failure& failure) {
					thrown_at = failure.at;
				}
				const script_int lowest = second < 0 ? first : std::min(first, second);
				check_eq(lowest, thrown_at, "the region raises the host exception of its first failing iteration");
				check_eq(script_int(256), eng->execute("parallel_for (auto& x : xs) { x = 1; } int s = 0; for (int i = 0; i < 256; i++) { s += xs[i]; } s;").as_int(),
					"the engine runs the next region normally");
			}
		});

		test("failed_provisioning_releases_worker_environment_cycles", [this]() {
			std::weak_ptr<int> lifetime_probe;
			{
				auto token = std::make_shared<int>(7);
				lifetime_probe = token;
				fixture fixture;
				fixture.eng = make_engine();
				fixture.eng->execution_budget(0);
				fixture.eng->parallel_thread_count(4);
				// Admission requires a whitelisted host name: a zero-argument sign overload local to this engine, the registered
				// callable the only remaining owner of the token
				fixture.eng->add_function("sign", [token]() -> script_int { return *token; });
				token.reset();
				check_false(lifetime_probe.expired(), "host callable did not retain its token");
				fixture.eng->execute(R"(
					array<int> lifetime_lookup = [1];
					var lifetime_input = [];
					for (int i = 0; i < 256; i++) { lifetime_input.push(i); }
					int lifetime_wrapper(int x) { return x + math::sign() + lifetime_lookup[0]; }
				)");
				fixture.call = fixture.eng->jaibite("parallel_transform(lifetime_input, lifetime_wrapper).size();");
				fault_trace trace;
				trace.fail_point = "region.prewarm";
				const bool failed = execute_injected(fixture, trace);
				check_true(trace.fired, "failure must follow worker provisioning and capture publication");
				check_true(failed, "prewarm failure did not reach the caller");
				check_false(detail::engine_access::parallel_region_active(*fixture.eng));
				check_false(detail::engine_access::parallel_state(*fixture.eng).region_running);
				check_false(detail::engine_access::get_symbolizer(*fixture.eng)->frozen());
				check_eq(uint32_t(0), fixture.eng->get_variable("lifetime_input").unchecked_array_node()->live_elem_refs);
				// No recovery call rebuilds the slots before this scope ends. Destroy
				// every engine, bite and local owner; only the weak probe survives.
			}
			check_true(lifetime_probe.expired(),
				"failed worker provisioning leaked a callable through its root-environment cycle");
		});

		test("every_main_thread_stage_recovers_fresh_and_reused_slots", [this]() {
			for (int shape : {0, 1, 2}) {
				for (bool warm : {false, true}) {
					auto successful = prepare(shape, warm);
					fault_trace trace;
					check_false(execute_injected(successful, trace), "checkpoint discovery failed");
					check_false(trace.visits.empty(), "no main-thread checkpoints recorded");
					const auto expected = trace.visits;
					bool saw_tasks = false;
					bool saw_capture = false;
					bool saw_registration = false;
					for (const auto& event : expected) {
						saw_tasks = saw_tasks || event.first == "region.tasks_reserve";
						saw_capture = saw_capture || event.first == "region.capture_publish";
						saw_registration = saw_registration || event.first == "region.instance_register";
					}
					check_true(saw_tasks, "task allocation checkpoint absent from trace");
					check_true(saw_capture, "capture publication checkpoint absent from trace");
					if (shape == 2) { check_true(saw_registration, "class output did not reach instance registration"); }

					for (size_t ordinal = 0; ordinal < expected.size(); ++ordinal) {
						auto fixture = prepare(shape, warm);
						fault_trace injected;
						injected.fail_ordinal = ordinal;
						const bool failed = execute_injected(fixture, injected);
						const auto& event = expected[ordinal];
						const std::string label = std::string(warm ? "warm " : "fresh ") +
							std::to_string(shape) + " " + event.first + "[" + std::to_string(event.second) +
							"] #" + std::to_string(ordinal);
						check_true(injected.fired, label + ": injection not reached");
						check_true(failed, label + ": exception was swallowed");
						check_eq(event.first, injected.visits[ordinal].first, label + ": checkpoint order drift");
						check_eq(event.second, injected.visits[ordinal].second, label + ": checkpoint index drift");
						check_recovered(fixture, label);
					}
				}
			}
		});

		test("a_type_shape_missed_by_the_barrier_interns_into_the_region", [this]() {
			// A worker building a type the barrier did not pre-warm takes the id the table gives next into the region's store: the
			// tables the other workers read stay as they were until the region closes and takes the names
			auto e = make_engine();
			type_info* nested = detail::engine_access::get_type_info_int(*e);
			for (int depth = 0; depth < 4; ++depth) { nested = detail::engine_access::get_type_info_array(*e, nested); }
			auto* symbols = detail::engine_access::get_symbolizer(*e);
			const size_t interned = symbols->size();
			symbols->set_frozen(true);
			std::vector<type_info*> made;
			made.push_back(detail::engine_access::get_type_info_array(*e, nested));
			made.push_back(detail::engine_access::get_type_info_map(*e, nested, nested));
			made.push_back(detail::engine_access::get_type_info_weak_ptr(*e, nested));
			made.push_back(detail::engine_access::get_type_info_function(*e, nested, {nested, nested}));
			check_eq(interned, symbols->size(), "the table does not move while frozen");
			for (size_t i = 0; i < made.size(); ++i) {
				check_eq(static_cast<uint64_t>(interned + i), made[i]->id, "the ids the table gives next, in the order the names came");
				check_eq(made[i]->id, symbols->intern(symbols->get_string(made[i]->id)), "the region reads each name back");
			}
			check_true(made[0] == detail::engine_access::get_type_info_array(*e, nested), "a shape interns once");
			symbols->set_frozen(false);
			check_eq(interned + made.size(), symbols->size(), "the table takes the names when the region closes");
			for (type_info* t : made) {
				check_eq(t->id, symbols->intern(symbols->get_string(t->id)), "under the ids the region gave them");
			}
		});

		test("a_name_missed_by_the_barrier_throws_instead_of_interning", [this]() {
			// A frozen symbolizer only answers: a miss throws in every build (an insert would move the tables the other workers
			// read), but for an accessor's name, which no class declares where nobody interned it; the accessor caches are read,
			// never filled, while frozen
			auto e = make_engine();
			auto* symbols = detail::engine_access::get_symbolizer(*e);
			const uint64_t member = symbols->intern("frozen_probe_member");
			(void)symbols->intern("_get_frozen_probe_member");
			const size_t interned = symbols->size();
			symbols->set_frozen(true);
			std::vector<std::string> errors;
			const auto attempt = [&](const auto& run) {
				try { run(); errors.push_back("no error"); } catch (const std::exception& ex) { errors.push_back(ex.what()); }
			};
			attempt([&]() { (void)symbols->intern("frozen_probe_never_seen"); });
			attempt([&]() { (void)symbols->intern_with_view("frozen_probe_never_seen"); });
			const auto setter = symbols->get_setter_id_with_view(member);
			const auto getter = symbols->get_getter_id_with_view(member);
			const size_t after = symbols->size();
			symbols->set_frozen(false);
			const std::string missed = "parallel_transform: name 'frozen_probe_never_seen' was not pre-warmed at the region barrier (internal) - please report this body shape";
			check_eq(missed, errors[0]);
			check_eq(missed, errors[1]);
			check_eq(UINT64_MAX, setter.first, "an accessor's name nobody interned has the id of none");
			check_true(symbols->get_setter_id_with_view(member).first != setter.first, "and an id of its own once thawed");
			check_eq(std::string("_get_frozen_probe_member"), std::string(getter.second), "an interned accessor name answers while frozen");
			check_eq(interned, after, "nothing was interned while frozen");
			check_eq(getter.first, symbols->get_getter_id_with_view(member).first, "and caches once thawed");
		});

		test("activation_restores_an_already_frozen_symbolizer", [this]() {
			for (bool inject : {false, true}) {
				auto fixture = prepare(0, true);
				fault_trace trace;
				if (inject) { trace.fail_point = "region.tasks_reserve"; }
				detail::engine_access::get_symbolizer(*fixture.eng)->set_frozen(true);
				const bool failed = execute_injected(fixture, trace);
				const bool still_frozen = detail::engine_access::get_symbolizer(*fixture.eng)->frozen();
				// The host deliberately froze it; return the engine to normal before
				// assertion diagnostics or the fresh-symbol recovery test can run.
				detail::engine_access::get_symbolizer(*fixture.eng)->set_frozen(false);
				check_eq(inject, failed, "unexpected warmed-region result");
				check_true(still_frozen, "region discarded the host's prior frozen state");
				if (inject) { check_true(trace.fired); }
				check_recovered(fixture, "prior frozen state");
			}
		});
	}
};

class parallel_registry_fault_tests : public suite {
public:
	parallel_registry_fault_tests() : suite("Parallel Registry Faults") {}

	// A child copied into an in-place element survives an exceptional region. The
	// normal join test already pins this value-semantic copy and later migration.
	void check_pending_recovery(bool partial_submission, bool different_region, bool immediate_reload = false,
	                            bool repeated_reload_failure = false) {
		auto eng = make_engine();
		eng->execution_budget(0);
		eng->parallel_thread_count(4);
		detail::engine_access::inline_elements(*eng, false);   // the leaves in arrays are registered instances (the boxed layout's registry is the subject)
		eng->execute(R"(
			class PendingLeaf {
				int v = 0;
				PendingLeaf() {} PendingLeaf(int n) { v = n; }
				int marker() { return v + 100; }
			}
			class PendingNode {
				PendingLeaf a = PendingLeaf(0);
				array<PendingLeaf> b = [PendingLeaf(0)];
				PendingNode() {}
				PendingNode(int n) { a = PendingLeaf(n); b = [PendingLeaf(-1)]; }
			}
			array<PendingNode> pending_nodes = [];
			for (int i = 0; i < 256; i++) { pending_nodes.push(PendingNode(i)); }
			bool pending_copy_enabled = false;
		)");
		auto call = eng->jaibite(R"(
			parallel_for (auto& n : pending_nodes) {
				if (pending_copy_enabled) { n.b = [n.a]; }
			}
			pending_nodes.size();
		)");
		// Warm the pool before arming the batch hook: calibration also submits a
		// batch, but carries no class copies and is not the failure under test.
		check_eq(script_int(256), eng->execute(call).as_int());
		auto& state = detail::engine_access::parallel_state(*eng);
		state.worker_overhead_ns = 0.0;
		for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
		auto def = detail::engine_access::get_class_registry(*eng).find_script_class("PendingLeaf");
		check_not_null(def);
		const size_t expected_live = def->live_instances().size();
		const auto lists = [&def]() {
			size_t result = 0;
			for (const script_array::class_record* r = def->element_arrays().head; r; r = script_array::next_record(r)) { ++result; }
			return result;
		};
		const size_t expected_lists = lists();
		const script_array* input = eng->get_variable("pending_nodes").unchecked_array_node();
		eng->execute("pending_copy_enabled = true;");

		struct injection {
			const char* point;
			size_t matches = 0;
			bool fired = false;
			static void visit(void* context, const char* point, size_t) {
				auto& self = *static_cast<injection*>(context);
				if (std::strcmp(self.point, point) == 0 && ++self.matches == 2) {
					self.fired = true;
					throw std::bad_alloc();
				}
			}
		} failure{ partial_submission ? "pool.batch_enqueue" : "registry.instance_append" };
		state.faults = { &failure, &injection::visit };
		bool failed = false;
		try { eng->execute(call); }
		catch (const std::exception&) { failed = true; }
		catch (...) { state.faults = {}; throw; }
		state.faults = {};
		check_true(failure.fired, "second submission/registration checkpoint was not reached");
		check_true(failed, "injected failure did not reach the caller");
		check_false(detail::engine_access::parallel_region_active(*eng), "exception left the region active");
		check_false(state.region_running, "exception left the region running");
		check_false(detail::engine_access::get_symbolizer(*eng)->frozen(), "exception left the symbolizer frozen");
		check_eq(uint32_t(0), input->live_elem_refs, "exception retained an element cursor");

		if (repeated_reload_failure) {
			// The first failed join retained a pending suffix. Fail AGAIN while an
			// immediate hot reload drains it, before executing another region. A
			// drain in redefine_class is too late: both backend builders have already
			// replaced constructor ASTs and method overloads by the time it runs.
			const std::string replacement = R"(
				class PendingLeaf {
					int v = 0;
					PendingLeaf() {} PendingLeaf(int n) { v = n + 1000; }
					int marker() { return v + 1000; }
				}
			)";
			injection retry_failure{ "registry.instance_append" };
			state.faults = { &retry_failure, &injection::visit };
			bool reload_failed = false;
			try { eng->execute(replacement); }
			catch (const std::exception&) { reload_failed = true; }
			catch (...) { state.faults = {}; throw; }
			state.faults = {};
			check_true(retry_failure.fired, "immediate reload did not retry pending registrations");
			check_true(reload_failed, "second injected registration failure did not reach the caller");
			check_true(state.pending_registration_retry, "second failure discarded the remaining retry obligation");
			check_false(detail::engine_access::parallel_region_active(*eng));
			check_false(state.region_running);
			check_false(detail::engine_access::get_symbolizer(*eng)->frozen());

			// Evaluate both observations before the assertion so the red diagnostic
			// reports constructor AND method behavior. Temporaries die at each execute;
			// the expected live-instance count must not grow just from this probe.
			const script_int old_constructor = eng->execute("PendingLeaf(5).v;").as_int();
			const script_int old_method = eng->execute("pending_nodes[0].a.marker();").as_int();
			check_eq(std::string("5|100"), std::to_string(old_constructor) + "|" + std::to_string(old_method),
			         "failed registration retry changed old constructor|method behavior");

			// A later successful retry consumes the suffix once, then installs the
			// replacement normally. This is not a blanket transactional-reload test:
			// only failure in the pre-redefinition registration drain is pinned.
			eng->execute(replacement);
			check_false(state.pending_registration_retry);
			check_eq(script_int(1005), eng->execute("PendingLeaf(5).v;").as_int());
			check_eq(script_int(1000), eng->execute("pending_nodes[0].a.marker();").as_int());
			auto live = def->live_instances();
			std::unordered_set<const class_instance*> unique;
			for (const auto& instance : live) { unique.insert(instance.get()); }
			check_eq(live.size(), unique.size(), "reload retry duplicated an already-consumed instance");
			check_eq(expected_live, live.size(), "reload retry lost surviving pending instances");
			check_eq(expected_lists, lists(), "each surviving array is listed once");
			check_eq(uint32_t(0), input->live_elem_refs);
			return;
		}

		if (immediate_reload) {
			// A host may reload immediately after the exception, without first
			// executing another region to recover the deferred registrations.
			eng->execute(R"(
				class PendingLeaf {
					int v = 0; int extra = 7;
					PendingLeaf() {} PendingLeaf(int n) { v = n; }
				}
			)");
			check_eq(script_int(1), eng->execute(R"(
				for (auto& n : pending_nodes) {
					if (n.a.extra != 7 || n.b[0].extra != 7) { return 0; }
				}
				return 1;
			)").as_int(), "immediate hot reload missed surviving worker copies");
			check_eq(expected_live, def->live_instances().size(), "immediate hot reload left survivors unregistered");
			check_eq(expected_lists, lists(), "immediate hot reload lists each surviving array once");
		}

		// Do not overwrite the survivors on retry: that would hide both replayed
		// registrations and entries incorrectly discarded on the exceptional exit.
		eng->execute("pending_copy_enabled = false;");
		state.worker_overhead_ns = 0.0;
		for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
		if (different_region) {
			// Recovery must precede pool selection, not depend on reusing the failed
			// statement's contexts; an unrelated region uses a different cache key.
			check_eq(script_int(256), eng->execute(R"(
				parallel_for (auto& n : pending_nodes) { n.a.v = n.a.v + 0; }
				pending_nodes.size();
			)").as_int());
		} else {
			check_eq(script_int(256), eng->execute(call).as_int());
		}
		auto live = def->live_instances();
		std::unordered_set<const class_instance*> unique;
		for (const auto& instance : live) { unique.insert(instance.get()); }
		check_eq(live.size(), unique.size(), "retry registered an already-consumed survivor twice");
		check_eq(expected_live, live.size(), "retry lost surviving deferred instances");
		live.clear();
		check_eq(uint32_t(0), input->live_elem_refs, "following region retained an element cursor");

		// Migration is checked AFTER the following region has drained the retry.
		eng->execute(R"(
			class PendingLeaf {
				int v = 0; int extra = 7;
				PendingLeaf() {} PendingLeaf(int n) { v = n; }
			}
		)");
		check_eq(script_int(1), eng->execute(R"(
			for (auto& n : pending_nodes) {
				if (n.a.extra != 7 || n.b[0].extra != 7) { return 0; }
			}
			return 1;
		)").as_int(), "recovered child instances must participate in hot reload");
	}

	void forge_tests() override {
		test("failed_join_registration_consumes_only_successful_prefix", [this]() {
			check_pending_recovery(false, false);
		});
		test("partial_submit_registrations_recover_before_a_different_region", [this]() {
			check_pending_recovery(true, true);
		});
		test("pending_registrations_recover_before_immediate_hot_reload", [this]() {
			check_pending_recovery(false, false, true);
			check_pending_recovery(true, true, true);
		});
		test("registry_recovery_survives_load", [this]() {
			// The swap-remove race needed contention: an expired weak entry moved
			// by a concurrent swap-remove while a fresh registration refilled the index lost one
			// live instance about once per 150 runs under CPU load. Burner threads supply the
			// contention here; the three recovery shapes must keep every survivor registered.
			std::atomic<bool> stop{false};
			std::vector<std::thread> burners;
			// stops and joins on every exit: a failed check unwinding past a joinable std::thread terminates the run
			struct join_burners {
				std::atomic<bool>& stop;
				std::vector<std::thread>& threads;
				~join_burners() { stop.store(true); for (auto& t : threads) { t.join(); } }
			} joiner{ stop, burners };
			// a few burners make the contention; one per core starved the test itself for many minutes on a loaded machine, where
			// shards running side by side each start their own
			const unsigned burner_count = std::min(3u, std::max(2u, std::thread::hardware_concurrency()) - 1);
			for (unsigned i = 0; i < burner_count; ++i) {
				burners.emplace_back([&stop] { volatile uint64_t spin = 0; while (!stop.load(std::memory_order_relaxed)) { spin = spin + 1; } });
			}
			for (int round = 0; round < 12; ++round) {
				check_pending_recovery(false, false, true);
				check_pending_recovery(true, true, true);
				check_pending_recovery(false, false, false, true);
			}
		});
		test("field_copies_stay_distinct_across_regions", [this]() {
			// Every thread swap-removes the leaves its copies replace while main's chunk registers its own
			// copies directly: no copy may end up shared by two nodes, none may drop out of the registry
			auto eng = make_engine();
			eng->execution_budget(0);
			eng->parallel_thread_count(6);
			detail::engine_access::inline_elements(*eng, false);   // the leaves in arrays are registered instances (the boxed layout's registry is the subject)
			eng->execute(R"(
				class RegistryLeaf { int v = 0; RegistryLeaf() {} RegistryLeaf(int n) { v = n; } }
				class RegistryNode {
					RegistryLeaf a = RegistryLeaf(0);
					array<RegistryLeaf> b = [RegistryLeaf(0)];
					RegistryNode() {}
					RegistryNode(int n) { a = RegistryLeaf(n); b = [RegistryLeaf(-1)]; }
				}
				array<RegistryNode> registry_nodes = [];
				for (int i = 0; i < 256; i++) { registry_nodes.push(RegistryNode(i)); }
				function registry_shared_leaves() {
					for (int i = 0; i < 256; i++) { registry_nodes[i].b[0].v = 1000 + i; }
					int shared = 0;
					for (int i = 0; i < 256; i++) { if (registry_nodes[i].b[0].v != 1000 + i) { shared++; } }
					for (int i = 0; i < 256; i++) { registry_nodes[i].b = [RegistryLeaf(-1)]; }
					return shared;
				}
			)");
			auto region = eng->jaibite(R"(
				parallel_for (auto& n : registry_nodes) { n.b = [n.a]; }
				registry_shared_leaves();
			)");
			auto& state = detail::engine_access::parallel_state(*eng);
			auto def = detail::engine_access::get_class_registry(*eng).find_script_class("RegistryLeaf");
			check_not_null(def);
			for (int round = 0; round < 40; ++round) {
				state.worker_overhead_ns = 0.0;
				for (auto& [body, statement] : state.statements) { statement->ns_per_element = 0.0; }
				check_eq(script_int(0), eng->execute(region).as_int(), "a leaf copied into one node is shared by another");
				check_eq(size_t(512), def->live_instances().size(), "the leaf registry lost or duplicated a live instance");
			}
		});
		test("failed_reload_retry_preserves_old_constructor_and_method", [this]() {
			check_pending_recovery(false, false, false, true);
		});
		test("failed_append_cannot_unregister_a_later_survivor", [this]() {
			auto eng = make_engine();
			eng->execute("class RegistryFaultCell {}");
			auto def = detail::engine_access::get_class_registry(*eng).find_script_class("RegistryFaultCell");
			check_not_null(def);
			check_false(def->has_live_instances());

			// This models a worker-created instance awaiting registration. Setting
			// its class definition does not put it in the live-instance registry.
			auto failed = class_instance::make("RegistryFaultCell", eng.get());
			failed->set_class_definition(def);
			parallel_region_fault_tests::fault_trace trace;
			trace.fail_point = "registry.instance_append";
			detail::fault_injection faults{ &trace, &parallel_region_fault_tests::fault_trace::visit };
			check_throws<std::bad_alloc>([&]() {
				def->register_instance_after_region(*failed, &faults);
			});
			check_true(trace.fired, "registry append checkpoint was not reached");
			check_false(def->has_live_instances(), "failed append entered the registry");

			// A successful registration now occupies exactly the index the failed
			// append would have used. The failed instance must still be unregistered:
			// destroying it must not remove this unrelated survivor's entry.
			auto survivor = def->create_instance();
			check_eq(size_t(1), def->live_instances().size());
			failed.reset();
			auto live = def->live_instances();
			check_eq(size_t(1), live.size(), "failed instance destruction unregistered the survivor");
			check_true(live.front() == survivor, "wrong registry survivor");
			live.clear();
			survivor.reset();
			check_false(def->has_live_instances(), "successful registration did not unregister cleanly");
			check_eq(script_int(42), eng->execute("6 * 7;").as_int());
		});
	}
};

} // namespace jai::foundry::tests

using parallel_transform_tests = jai::foundry::tests::parallel_transform_tests;
FOUNDRY_REGISTER(parallel_transform_tests)
using parallel_for_tests = jai::foundry::tests::parallel_for_tests;
FOUNDRY_REGISTER(parallel_for_tests)
using parallel_region_fault_tests = jai::foundry::tests::parallel_region_fault_tests;
FOUNDRY_REGISTER(parallel_region_fault_tests)
using parallel_registry_fault_tests = jai::foundry::tests::parallel_registry_fault_tests;
FOUNDRY_REGISTER(parallel_registry_fault_tests)
