// The call path's exits: a frame pops what it opened (a try, a range-for, a counted loop, a parked callee) on every way out (a return,
// a throw through it, a depth limit, a spent budget, a tail call's splice, a coroutine's end), and a destructor that runs while a frame
// pops finds the stacks as its own calls need them. Every shape runs the same on the interpreter, the vm and the vm-reference backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <chrono>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class call_path_tests : public suite {
public:
	call_path_tests() : suite("Call Path") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		engine* raw = e.get();
		e->add_function("redeclare", [raw](const std::string& a_source) { raw->execute(a_source); });   // a later unit replaces a function
		return e;
	}

	static std::string run(which w, const std::string& script) {
		auto e = make_for(w);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
	}

	// each step executed in turn on one engine (the vm again with a row declined every nth time where the build carries the lever)
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}
	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run_steps(which::interp, steps), label + ": interpreter");
		check_eq(expected, run_steps(which::vm, steps), label + ": vm");
		check_eq(expected, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u }) { check_eq(expected, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// a run started and resumed until it sleeps inside a call, the host's redefinitions executed one by one with the run resumed after
	// each, the run finished on the simulated clock, then a script after it
	static std::string run_redefined_mid_call(which w, const std::string& setup, const std::string& run_text, const std::vector<std::string>& redefinitions,
	                                         const std::string& after, uint32_t miss_every = 0) {
		using ns = std::chrono::nanoseconds;
		ns now = std::chrono::seconds(10);   // before the engine: its time source reads it until the engine is gone
		auto e = make_for(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
		e->time().source([&now] { return now; }, [&now] { return ns(1700000000000000000LL) + now; }, [&now](ns d) { now += d; });
		std::string out;
		try {
			e->execute(setup);
			script_run run = e->start(run_text);
			run.resume();
			for (const std::string& redefinition : redefinitions) {
				e->execute(redefinition);
				if (!run.done()) {
					if (run.wake_at() > now) { now = run.wake_at(); }
					run.resume();
				}
			}
			while (!run.done()) {
				if (run.wake_at() > now) { now = run.wake_at(); }
				run.resume();
			}
			out += run.state() == script_run::status::completed ? run.result().value().to_string() : std::string("not completed");
			out += "|" + e->execute(after).to_string();
		} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	void forge_tests() override {
		test("a_throw_through_a_counted_loop_leaves_the_callers_loop", [this]() {
			all(R"(
				function thrower(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += i; if (i == 3) { throw "boom"; } } return s; }
				function outer() -> string {
					string log = "";
					for (int k = 0; k < 4; ++k) {
						try { log += to_string(thrower(k + 2)); } catch (e) { log += "!" + e; }
						log += ",";
					}
					return log;
				}
				outer();
			)", "1,3,!boom,!boom,", "counted loop");
		});

		test("a_throw_through_a_range_for_leaves_the_callers_iteration", [this]() {
			all(R"(
				function walk(array<int> xs, int stop) -> int { int s = 0; for (int x : xs) { if (x == stop) { throw "stop" + to_string(x); } s += x; } return s; }
				function outer() -> string {
					string log = "";
					array<int> stops = [9, 2, 9, 3];
					for (int stop : stops) {
						try { log += to_string(walk([1, 2, 3, 4], stop)); } catch (e) { log += e; }
						log += ",";
					}
					return log;
				}
				outer();
			)", "10,stop2,10,stop3,", "range-for");
		});

		test("a_rethrow_through_a_try_and_parked_callees_unwinds_in_order", [this]() {
			all(R"(
				function inner(int n) -> int { if (n > 2) { throw "deep" + to_string(n); } return n; }
				function middle(int n) -> int {
					int r = 0;
					try { r = inner(n); } catch (e) { throw "re:" + e; }
					return r + 10;
				}
				function add(int a, int b) -> int { return a + b; }
				function outer() -> string {
					string log = "";
					for (int k = 1; k < 5; ++k) {
						try { log += to_string(add(middle(k), add(k, middle(k + 1)))); } catch (e) { log += e; }
						log += ",";
					}
					return log;
				}
				outer();
			)", "24,re:deep3,re:deep3,re:deep4,", "try and parked callees");
		});

		test("a_leaf_method_that_throws_leaves_its_callers_loop_and_try", [this]() {
			all(R"(
				class Acc {
					int total = 0;
					int leaf(int x) { if (x == 3) { throw "leaf3"; } return x * 2; }
					int pick(int a, int b) { return a + b; }
					int run(int n) {
						for (int i = 0; i < n; ++i) {
							try { total += pick(leaf(i), leaf(i + 1)); } catch (e) { total += 1000; }
						}
						return total;
					}
				}
				shared_ptr<Acc> a = new Acc();
				string out = to_string(a.run(5));
				out + "," + to_string(a.run(2));
			)", "2026,2034", "leaf method");
		});

		test("a_depth_limit_at_each_entry_unwinds_to_a_catch_inside_loops", [this]() {
			// a raw typed frame, a lean method frame and a plain frame each run into the cap under a range-for, a counted loop and a try
			const std::string script = R"(
				int grow(int n) { return grow(n + 1) + 1; }
				class R { int deep(int n) { return this.deep(n + 1) + 1; } int ok() { return 7; } }
				function deepfn(n) -> auto { return deepfn(n + 1) + 1; }
				function probe() -> string {
					string log = "";
					shared_ptr<R> r = new R();
					array<int> order = [0, 1, 2, 0, 1, 2];
					for (int which : order) {
						for (int i = 0; i < 2; ++i) {
							try {
								if (which == 0) { log += to_string(grow(0)); }
								if (which == 1) { log += to_string(r.deep(0)); }
								if (which == 2) { log += to_string(deepfn(0)); }
							} catch (e) { log += "E"; }
						}
						log += to_string(r.ok());
					}
					return log;
				}
				probe();
			)";
			for (const which w : {which::interp, which::vm, which::vm_reference}) {
				auto e = make_for(w);
				e->max_call_depth(backend_type::interpreter, 200);
				e->max_call_depth(backend_type::vm, 200);
				check_eq(std::string("EE7EE7EE7EE7EE7EE7"), e->execute(script).to_string(), "depth limit under loops");
			}
		});

		test("a_spent_budget_inside_nested_loops_leaves_the_engine_usable", [this]() {
			const std::string spin = R"(
				class Spinner { int n = 0; int turn(int k) { for (int i = 0; i < k; ++i) { n += i; } return n; } }
				function forever() -> int {
					shared_ptr<Spinner> s = new Spinner();
					int total = 0;
					for (int v : [1, 2, 3]) {
						try { while (true) { total += s.turn(v); } } catch (e) { total = -1; }
					}
					return total;
				}
				forever();
			)";
			const std::string after = R"(
				function thrower(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += i; if (i == 3) { throw "boom"; } } return s; }
				string log = "";
				for (int k = 0; k < 4; ++k) { try { log += to_string(thrower(k + 2)); } catch (e) { log += "!" + e; } log += ","; }
				log;
			)";
			for (const which w : {which::interp, which::vm, which::vm_reference}) {
				auto e = make_for(w);
				e->execution_budget(0.05);
				check_throws([&]() { e->execute(spin); }, "the budget stops the loop");
				e->execution_budget(0);
				check_eq(std::string("1,3,!boom,!boom,"), e->execute(after).to_string(), "the next run starts clean");
			}
		});

		test("a_coroutine_frame_keeps_its_own_loops_and_tries", [this]() {
			all(R"(
				coroutine int gen(int n) {
					for (int i = 0; i < n; ++i) {
						try { if (i == 2) { throw "g2"; } yield i; } catch (e) { yield 100; }
					}
				}
				function sum_gen(int n) -> int { int s = 0; for (int v : gen(n)) { for (int k = 0; k < 2; ++k) { s += v; } } return s; }
				coroutine int bad(int n) { for (int i = 0; i < n; ++i) { if (i == 1) { throw "bad1"; } yield i; } }
				function drain() -> string {
					string log = "";
					for (int round = 0; round < 3; ++round) {
						try { for (int v : bad(3)) { log += to_string(v); } } catch (e) { log += e; }
						log += "|" + to_string(sum_gen(4)) + ";";
					}
					return log;
				}
				drain();
			)", "0bad1|208;0bad1|208;0bad1|208;", "coroutine frames");
		});

		test("a_destructor_that_loops_and_catches_while_a_frame_pops", [this]() {
			// the last handle dies in a popping frame (a local) and at a statement's end (a temporary receiver); the destructor opens a range-for,
			// counted loops and a try of its own
			all(R"(
				string log = "";
				function note(int k) -> int { int s = 0; for (int i = 0; i < k; ++i) { s += i; } try { if (k == 3) { throw "n3"; } } catch (e) { s += 100; } return s; }
				class D {
					int k = 0;
					D(int n) { k = n; }
					~D() { for (int v : [1, 2]) { log += "d" + to_string(k) + ":" + to_string(note(k + v)) + " "; } }
					int get() { return k; }
				}
				function make(int n) -> shared_ptr<D> { return new D(n); }
				function use(int n) -> int { shared_ptr<D> local = new D(n); int s = 0; for (int i = 0; i < 2; ++i) { s += local.get(); } return s; }
				function outer() -> int {
					int s = 0;
					for (int i = 0; i < 3; ++i) { s += make(i).get(); s += use(i + 10); }
					return s;
				}
				to_string(outer()) + " " + log;
			)", "69 d0:0 d0:1 d10:55 d10:66 d1:1 d1:103 d11:66 d11:78 d2:103 d2:6 d12:78 d12:91 ", "destructor during a pop");
		});

		test("a_tail_call_after_a_loop_splices_a_clean_frame", [this]() {
			all(R"(
				function countdown(int n, int acc) -> int {
					for (int i = 0; i < 2; ++i) { acc += 1; }
					if (n == 0) { return acc; }
					return countdown(n - 1, acc);
				}
				function countdown2(int n, int acc) -> int {
					if (n == 0) { return acc; }
					return countdown2(n - 1, acc + 2);
				}
				function both() -> string { string s = ""; for (int k = 0; k < 2; ++k) { s += to_string(countdown(60, 0)) + "," + to_string(countdown2(60, 1)) + ";"; } return s; }
				both();
			)", "122,121;122,121;", "tail call");
		});

		// a plain function's by-value shared_ptr parameter: a handle or null already tagged with the parameter's type is the parameter as
		// it stands, any other argument binds through the general rows (a derived handle, an untyped null, a var's handle, a wrong class)
		test("a_function_takes_a_handle_of_its_parameters_type_as_it_is", [this]() {
			all(R"(
				class Node { int v = 0; shared_ptr<Node> next = null; Node(int n) { v = n; } }
				class Leaf : Node { Leaf(int n) : super(n * 10) {} }
				int value_of(shared_ptr<Node> n) { if (n == null) { return -1; } return n.v; }
				int sum2(shared_ptr<Node> a, shared_ptr<Node> b, int k) { return value_of(a) + value_of(b) + k; }
				void relink(shared_ptr<Node> from, shared_ptr<Node>& slot) { slot = from; }
				void reseat(shared_ptr<Node> n) { n = new Node(99); }
				int chain(shared_ptr<Node> n, int depth) { if (n == null) { return depth; } return chain(n.next, depth + 1); }
				function run() -> string {
					shared_ptr<Node> a = new Node(1);
					shared_ptr<Node> b = new Node(2);
					shared_ptr<Node> none = null;
					shared_ptr<Leaf> leaf = new Leaf(3);
					string out = to_string(sum2(a, b, 5)) + " " + to_string(value_of(none)) + " " + to_string(value_of(null)) + " " + to_string(value_of(leaf));
					relink(b, a.next);
					out += " " + to_string(a.next.v);
					shared_ptr<Node> tmp = null;
					relink(a, tmp);
					out += " " + to_string(tmp.v);
					reseat(a);
					out += " " + to_string(a.v);
					var loose = b;
					out += " " + to_string(value_of(loose)) + " " + to_string(value_of(new Node(8))) + " " + to_string(chain(a, 0));
					return out;
				}
				run() + " | " + run();
			)", "8 -1 -1 30 2 1 1 2 8 2 | 8 -1 -1 30 2 1 1 2 8 2", "handle parameters");
		});

		test("a_handle_argument_of_another_class_raises_as_the_general_bind_does", [this]() {
			const std::string script = R"(
				class Node { int v = 1; }
				class Other { int v = 7; }
				int value_of(shared_ptr<Node> n) { return n.v; }
				function run() -> string {
					string log = "";
					for (int i = 0; i < 3; ++i) {
						var o = i == 1 ? new Other() : new Node();
						try { log += to_string(value_of(o)); } catch (e) { log += "[" + e + "]"; }
					}
					return log;
				}
				run();
			)";
			const std::string oracle = run(which::interp, script);
			check_true(oracle.find("[") != std::string::npos, "the wrong class is refused: " + oracle);
			check_eq(oracle, run(which::vm, script), "another class: vm");
			check_eq(oracle, run(which::vm_reference, script), "another class: vm-reference");
		});

		test("a_handle_parameter_dies_at_its_functions_exit", [this]() {
			all(R"(
				string log = "";
				class D { int k = 0; D(int n) { k = n; } ~D() { log += "d" + to_string(k) + " "; } }
				int peek(shared_ptr<D> d) { return d.k; }
				int take(shared_ptr<D> d, shared_ptr<D>& out) { out = d; return d.k; }
				function run() -> string {
					shared_ptr<D> keep = null;
					int s = 0;
					for (int i = 0; i < 3; ++i) { s += peek(new D(i)); log += "| "; }
					for (int i = 3; i < 5; ++i) { s += take(new D(i), keep); log += "| "; }
					return to_string(s) + " ";
				}
				run() + log;
			)", "10 d0 | d1 | d2 | | d3 | d4 ", "a handle parameter's lifetime");
		});

		test("out_parameters_over_fields_and_locals_rebuild_a_tree", [this]() {
			// the treap's shape: by-value handles beside shared_ptr<T>& out-parameters bound to fields and to the caller's locals
			all(R"(
				class Node { int x = 0; int y = 0; shared_ptr<Node> left = null; shared_ptr<Node> right = null; }
				int SEED = 7;
				int next_priority() { SEED = (SEED * 1103 + 12345) % 65536; return SEED; }
				void merge(shared_ptr<Node> lower, shared_ptr<Node> greater, shared_ptr<Node>& result) {
					if (lower == null) { result = greater; }
					else if (greater == null) { result = lower; }
					else if (lower.y < greater.y) { result = lower; merge(lower.right, greater, lower.right); }
					else { result = greater; merge(lower, greater.left, greater.left); }
				}
				void split(shared_ptr<Node> orig, shared_ptr<Node>& lower, shared_ptr<Node>& greater_or_equal, int value) {
					if (orig == null) { lower = null; greater_or_equal = null; }
					else if (orig.x < value) { lower = orig; split(orig.right, orig.right, greater_or_equal, value); }
					else { greater_or_equal = orig; split(orig.left, lower, orig.left, value); }
				}
				void insert(shared_ptr<Node>& root, int x) {
					shared_ptr<Node> lower = null;
					shared_ptr<Node> equal_greater = null;
					shared_ptr<Node> equal = null;
					shared_ptr<Node> greater = null;
					split(root, lower, equal_greater, x);
					split(equal_greater, equal, greater, x + 1);
					if (equal == null) { equal = new Node(); equal.x = x; equal.y = next_priority(); }
					shared_ptr<Node> tmp = null;
					merge(lower, equal, tmp);
					merge(tmp, greater, root);
				}
				void erase(shared_ptr<Node>& root, int x) {
					shared_ptr<Node> lower = null;
					shared_ptr<Node> equal_greater = null;
					shared_ptr<Node> equal = null;
					shared_ptr<Node> greater = null;
					split(root, lower, equal_greater, x);
					split(equal_greater, equal, greater, x + 1);
					merge(lower, greater, root);
				}
				string walk(shared_ptr<Node> n) { if (n == null) { return ""; } return walk(n.left) + to_string(n.x) + " " + walk(n.right); }
				function run() -> string {
					shared_ptr<Node> root = null;
					int cur = 5;
					for (int i = 1; i <= 60; ++i) {
						cur = (cur * 57 + 43) % 101;
						if (i % 3 == 1) { erase(root, cur % 23); } else { insert(root, cur % 23); }
					}
					return walk(root);
				}
				run();
			)", "1 2 5 7 8 10 12 16 18 19 22 ", "a treap over out-parameters");
		});

		test("a_method_reads_a_reference_argument_into_its_by_value_parameter", [this]() {
			// an element or a field read through a reference alias arrives as a reference; the parameter takes its value as the general
			// bind does, and an element out of range raises as it does
			all(R"(
				class Acc {
					int total = 0;
					int add(int x, int y) { switch (x) { default: total += x + y; return total; } }
					float scale(float f, int k) { switch (k) { default: return f * k; } }
					string tag(string s, int n) { switch (n) { default: return s + to_string(n); } }
					int peek(shared_ptr<Acc> other, var k) { switch (1) { default: return other.total + k; } }
					int bump(int x) { switch (x) { default: total += 1; return x; } }
					int shift(int x, string s) { switch (x) { default: GA[0] = GA[0] + 100; GS[0] = GS[0] + "!"; return x * 1000 + s.size(); } }
				}
				array<int> GA = [1, 2, 3, 4];
				array<string> GS = ["ab", "cd"];
				function run() -> string {
					array<float> f = [0.5, 1.5];
					array<string> s = ["x", "y"];
					array<shared_ptr<Acc>> hs = [new Acc(), new Acc()];
					auto& a = GA;
					auto& fr = f;
					auto& sr = s;
					auto& hr = hs;
					shared_ptr<Acc> acc = new Acc();
					string out = "";
					for (int i = 0; i < 4; ++i) { out += to_string(acc.add(a[i], a[3 - i])) + " "; }
					out += to_string(acc.scale(fr[1], a[2])) + " " + acc.tag(sr[1], a[0]) + " ";
					hr[1].total = 40;
					out += to_string(acc.peek(hr[1], a[1])) + " ";
					a[0] = 7;
					out += to_string(acc.add(a[0], acc.bump(a[0]))) + " " + to_string(acc.total);
					// the parameter is the element's value at the call: the callee writing the element does not reach it (the site's later
					// calls are the ones a cached method row answers)
					auto& gs = GS;
					for (int r = 0; r < 3; ++r) { out += " " + to_string(acc.shift(a[0], gs[0])); }
					out += " " + to_string(a[0]) + gs[0];
					try { out += to_string(acc.add(a[7], 1)); } catch (e) { out += " [" + e + "]"; }
					return out;
				}
				run();
			)", "5 10 15 20 4.5 y1 42 35 35 7002 107003 207004 307ab!!! [Array index 7 out of bounds for array of size 4]", "reference arguments of a method");
		});

		// a call from a typed loop (a cell block) into a callee that stays a call: its arguments are the block's values, its result lands in
		// the block, and everything the general call does (order, conversions, limits, errors) is the general call's
		test("a_block_calls_a_by_value_callee_and_lands_its_result", [this]() {
			all(R"(
				int G = 0;
				int g1(int x) { switch (x) { default: return x + 1; } }
				int g3(int x, int y, int z) { switch (x) { default: return x + y * 2 + z * 3; } }
				float gf(float a, int b, bool c) { switch (b) { default: return c ? a + b : a - b; } }
				void bump(int x) { switch (x) { default: G = G + x; } }
				int gvar(x, int y) { switch (y) { default: return x + y; } }
				function basic(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += g1(i); s += g3(i, 2, s & 7); } return s; }
				function floats(int n) -> float { float s = 0.5; for (int i = 0; i < n; ++i) { s = s + gf(s, i, (i & 1) == 0); } return s; }
				function statements(int n) -> int { for (int i = 0; i < n; ++i) { bump(i); } return G; }
				function untyped(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += gvar(i, 3); } return s; }
				function nested(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += g3(g1(i), g1(g1(i)), i); } return s; }
				function reads_global(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { bump(1); s += G; } return s; }
				string out = to_string(basic(20)) + " " + to_string(floats(12)) + " " + to_string(statements(11)) + " " + to_string(untyped(13));
				out + " " + to_string(nested(15)) + " " + to_string(reads_global(10)) + " " + to_string(basic(5));
			)", "639 1589.0 55 117 705 605 72", "by-value callees");
		});

		test("a_block_call_whose_argument_converts_or_binds_by_reference_takes_the_general_call", [this]() {
			all(R"(
				float gf(float a, int b, bool c) { switch (b) { default: return c ? a + b : a - b; } }
				int byref(int& x, int y) { switch (y) { default: x = x + y; return x; } }
				int slen(string s, int i) { switch (i) { default: return s.size() + i; } }
				int dflt(int x, int y = 5) { switch (x) { default: return x + y; } }
				function converts(int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s = s + gf(i, i, true); } return s; }
				function binds(int n, string tag) -> int { int acc = 0; int s = 0; for (int i = 0; i < n; ++i) { s += byref(acc, i); s += acc; } return s * 1000 + acc + tag.size(); }
				function strings(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += slen("abc", i); } return s; }
				function defaults(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += dflt(i); s += dflt(i, i); } return s; }
				// the second run of binds meets its site's cache armed, in a frame whose slots hold its locals: its first call is still the general one
				to_string(converts(9)) + " " + to_string(binds(9, "")) + " " + to_string(binds(7, "")) + " " + to_string(strings(7)) + " " + to_string(defaults(6));
			)", "72.0 240036 112021 42 75", "general callees");
		});

		test("a_block_call_binds_a_reference_parameter_to_a_local_no_cell_holds", [this]() {
			// the callee's T& names the caller's array, string or handle local: what the callee does through it (an element, a push, a new
			// value, a new object) is what the caller reads after the call; a run's second call meets its site's cache with a fresh local
			all(R"(
				class Box { int v = 0; }
				int place_ok(array<int>& a, int n, int c) { for (int i = 1; i < n; ++i) { int ai = a[i]; if (ai == c || ai - i == c - n || ai + i == c + n) { return 0; } } return 1; }
				int push_to(array<int>& a, int v) { switch (v) { default: a.push(v); return a.size(); } }
				int reseat(array<int>& a, int v) { switch (v) { default: if (v == 3) { a = [9, 9]; } return a.size(); } }
				int retag(string& s, int v) { switch (v) { default: s = s + to_string(v); return s.size(); } }
				int fill(shared_ptr<Box>& b, int v) { switch (v) { default: if (v == 2) { b = new Box(); } b.v = b.v + v + 1; return b.v; } }
				function run(int n) -> string {
					array<int> a = [0, 3, 1];
					string tag = "t";
					shared_ptr<Box> box = new Box();
					shared_ptr<Box> first = box;
					int s = 0;
					for (int i = 0; i < n; ++i) {
						s += place_ok(a, 2, i);
						s += push_to(a, i) * 10;
						s += a[0] + a.size();
						s += retag(tag, i);
						if (tag == "t01") { s += 1000; }
						s += reseat(a, i) * 100;
						s += fill(box, i);
						s += box.v;
					}
					return to_string(s) + " " + tag + " " + to_string(a.size()) + " " + to_string(box.v) + " " + to_string(first.v);
				}
				run(6) + " | " + run(6);
			)", "3856 t012345 4 18 3 | 3856 t012345 4 18 3", "reference parameters over locals");
			// a T& parameter passed on to the next call's T&, and a T& over a cell's local beside one over an array
			all(R"(
				int N = 6;
				int solutions = 0;
				bool is_place_ok(array<int>& a, int n, int c) { for (int i = 1; i < n; ++i) { int ai = a[i]; if (ai == c || ai - i == c - n || ai + i == c + n) { return false; } } return true; }
				void add_queen(array<int>& a, int n) {
					if (n > N) { ++solutions; return; }
					for (int c = 1; c <= N; ++c) { if (is_place_ok(a, n, c)) { a[n] = c; add_queen(a, n + 1); } }
				}
				function run() -> int { solutions = 0; array<int> a = [0, 0, 0, 0, 0, 0, 0]; add_queen(a, 1); return solutions; }
				to_string(run()) + " " + to_string(run());
			)", "4 4", "a reference passed on");
			all(R"(
				int at(array<int>& a, int i) { switch (i) { default: return a[i & 3]; } }
				int grow(array<int>& a, int& total, int i) { switch (i) { default: a.push(i); total = total + a.size(); return total; } }
				function run(int n) -> string {
					array<int> a = [1, 2, 3, 4];
					int total = 0;
					int s = 0;
					for (int i = 0; i < n; ++i) { s += at(a, i); s += grow(a, total, i); s += total; }
					return to_string(s) + " " + to_string(total) + " " + to_string(a.size());
				}
				function passed_on(int n) -> string {
					array<int> a = [1, 2, 3, 4];
					int total = 0;
					int s = 0;
					for (int i = 0; i < n; ++i) { s += grow(a, total, i); s += at(a, i); }
					return to_string(s) + " " + to_string(total) + " " + to_string(a.size());
				}
				run(9) + " | " + run(9) + " | " + passed_on(9) + " | " + passed_on(9);
			)", "711 81 13 | 711 81 13 | 366 81 13 | 366 81 13", "a scalar local the block reads, and one it only passes on, beside an array");
			// a callee that throws after writing through its reference
			all(R"(
				int checked(array<int>& a, int i) { switch (i) { default: if (i == 4) { throw "four"; } a.push(i); return a.size(); } }
				function run(int n) -> string {
					array<int> a = [];
					string log = "";
					int s = 0;
					for (int i = 0; i < n; ++i) {
						int before = s + i;
						try { s += checked(a, i); } catch (e) { log += e + ":" + to_string(before) + ":" + to_string(s) + ":" + to_string(a.size()) + ";"; }
						s += 1;
					}
					return log + to_string(s) + " " + to_string(a.size());
				}
				run(7) + " | " + run(7);
			)", "four:18:14:4;28 6 | four:18:14:4;28 6", "a throwing callee over a reference");
		});

		test("a_block_callee_that_throws_leaves_the_callers_values_as_written", [this]() {
			all(R"(
				int gthrow(int x) { switch (x) { default: if (x == 5) { throw "five"; } return x * 2; } }
				function caught(int n) -> string {
					string log = "";
					int s = 0;
					for (int i = 0; i < n; ++i) {
						int before = s + i;
						try { s += gthrow(i); } catch (e) { log += e + ":" + to_string(before) + ":" + to_string(s) + ";"; }
						s += 1;
					}
					return log + to_string(s);
				}
				function inner(int n) -> int { int s = 0; int t = 1; for (int i = 0; i < n; ++i) { t = t + i; s += gthrow(i) + t; } return s; }
				function outer() -> string { string log = ""; for (int k = 4; k < 8; ++k) { try { log += to_string(inner(k)); } catch (e) { log += e; } log += ","; } return log; }
				caught(9) + " " + outer();
			)", "five:30:25;71 26,45,five,five,", "a throwing callee");
		});

		test("a_block_callee_rebound_to_a_reference_taker_binds_the_callers_local", [this]() {
			// the first run's call is still in flight when its callee throws through the caller; the next run of the same loop calls a function
			// that writes its argument's variable
			all(R"(
				int inc_val(int x) { switch (x) { default: if (x == 3) { throw "t3"; } return x + 1; } }
				int inc_ref(int& x) { switch (x) { default: x = x + 10; return 1; } }
				var step = inc_val;
				function mid(int n) -> int { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i; s += step(v); s += v; } return s; }
				string log = to_string(mid(3));
				try { log += "," + to_string(mid(6)); } catch (e) { log += "," + e; }
				step = inc_ref;
				log += "," + to_string(mid(4));
				step = inc_val;
				log + "," + to_string(mid(3));
			)", "9,t3,50,9", "a rebound callee");
		});

		test("a_block_call_through_the_general_door_writes_back_only_what_its_callee_binds_by_reference", [this]() {
			// sibling methods (the general door) by value and by reference beside each other, the same local passed both ways in one call, and a
			// function with a default (the general frame): a by-value argument stays in its cell, a reference argument sees the callee's writes
			all(R"(
				class Walk {
					int k = 1;
					int val(int x) { switch (x) { default: return x + k; } }
					int ref(int& x) { switch (x) { default: x = x + 10; return 1; } }
					int both_ways(int a, int& b) { switch (a) { default: b = b + a; return a; } }
					int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 2; s += val(v); s += ref(v); s += v; v = v + 1; s += both_ways(v, v); s += v; } return s * 1000 + v; }
				}
				int dflt(int x, int y = 3) { switch (x) { default: return x + y; } }
				function plain(int n) -> int { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i + 5; s += dflt(v); s += v; } return s * 100 + v; }
				Walk w = Walk();
				to_string(w.run(6)) + " " + to_string(w.run(6)) + " " + to_string(plain(7));
			)", "420042 420042 13311", "by value and by reference through the general door");
		});

		test("a_sibling_reloaded_from_by_value_to_by_reference_binds_the_callers_local_from_its_next_call", [this]() {
			// between runs, and from inside the running loop (the call in flight finishes its body, the next call through the site binds by reference)
			all_steps({
				R"(class Walk { int k = 1; int val(int x) { switch (x) { default: return x + k; } } int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; } } shared_ptr<Walk> w = make_shared<Walk>(); w.run(8);)",
				R"(class Walk { int k = 1; int val(int& x) { switch (x) { default: x = x + 100; return k; } } int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; } } w.run(8);)",
				R"(class Walk { int k = 1; int val(int x) { switch (x) { default: return x + k; } } int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; } } w.run(8);)",
			}, "176021|892121|176021|", "a sibling reloaded between runs");
			all(R"(
				class Walk {
					int k = 1;
					int val(int x) { switch (x) { default: if (x == 9) { redeclare("class Walk { int k = 1; int val(int& x) { switch (x) { default: x = x + 100; return k; } } int run(int n) { return 0; } }"); } return x + k; } }
					int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; }
				}
				shared_ptr<Walk> w = make_shared<Walk>();
				to_string(w.run(8));
			)", "510121", "a sibling reloaded inside the loop");
		});

		test("a_by_value_argument_left_in_its_cell_is_the_callers_value_when_the_callee_raises", [this]() {
			all(R"(
				class Thrower {
					int t(int x) { switch (x) { default: if (x == 12) { throw "twelve"; } return 1; } }
					string run(int n) { int s = 0; int v = 0; try { for (int i = 0; i < n; ++i) { v = i * 3; s += t(v); s += v; } } catch (e) { return e + ":" + to_string(v) + ":" + to_string(s); } return to_string(s); }
				}
				int ft(int x, int y = 0) { switch (x) { default: if (x == 12) { throw "twelve"; } return y + 1; } }
				function plain(int n) -> string { int s = 0; int v = 0; try { for (int i = 0; i < n; ++i) { v = i * 3; s += ft(v); s += v; } } catch (e) { return e + ":" + to_string(v) + ":" + to_string(s); } return to_string(s); }
				shared_ptr<Thrower> th = make_shared<Thrower>();
				th.run(7) + " " + th.run(3) + " " + plain(7);
			)", "twelve:12:22 12 twelve:12:22", "a raising callee");
		});

		test("a_block_call_into_a_callee_that_sleeps_lands_after_the_resume", [this]() {
			// the run suspends inside each call the loop makes; the arguments stay in the block's cells across the suspension
			const std::string setup = R"(class Walk { int k = 1; int val(int x) { sleep(0.1); return x + k; } int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; } } shared_ptr<Walk> w = make_shared<Walk>();)";
			const std::string run_text = R"(w.run(5);)";
			const std::string after = R"(to_string(w.run(2)))";
			const std::string oracle = run_redefined_mid_call(which::interp, setup, run_text, {}, after);
			check_eq(std::string("65012|8003"), oracle, "a run sleeping in the block's callee: expected");
			check_eq(oracle, run_redefined_mid_call(which::vm, setup, run_text, {}, after), "vm");
			check_eq(oracle, run_redefined_mid_call(which::vm_reference, setup, run_text, {}, after), "vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(oracle, run_redefined_mid_call(which::vm, setup, run_text, {}, after, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("a_host_callable_named_anew_while_its_own_argument_runs", [this]() {
			// the site runs again inside the argument with the new callable, so it no longer holds the one the outer call began with
			all(R"(
				var h = to_string;
				int step(int way) {
					if (way == 0) { return 1; }
					if (way == 2) { h = [](var v) { return "L" + to_string(v); }; }
					if (way == 4) { h = to_string; }
					return call(way - 1).size();
				}
				string call(int way) { return h(step(way)); }
				string out = "";
				for (int way = 0; way < 6; ++way) { out += call(way) + " "; }
				out;
			)", "1 1 2 L2 L1 L2 ", "a host callable the site let go of");
		});

		test("a_block_lands_after_its_callee_grew_the_container_it_reads", [this]() {
			all(R"(
				class Grow {
					array<int> a = [1, 2, 3];
					int add(int v) { switch (v) { default: a.push(v); return a.size(); } }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += a[i]; s += add(i * 2); } return s * 100 + a.size(); }
				}
				shared_ptr<Grow> g = make_shared<Grow>();
				to_string(g.run(20));
			)", "54823", "a container grown by the block's callee");
		});

		test("parallel_bodies_make_block_calls", [this]() {
			all(R"(
				class Cell { int v = 0; int bump(int x) { switch (x) { default: v += x; return v; } } int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += bump(i); } return s; } }
				int g(int x) { switch (x) { default: return x * 2; } }
				array<shared_ptr<Cell>> cells = [];
				for (int k = 0; k < 6; ++k) { cells.push(make_shared<Cell>()); }
				parallel_for (auto& each : cells) { int s = 0; for (int i = 0; i < 40; ++i) { s += g(i); } int r = each.run(10); each.v = s + r; }
				string out = "";
				for (auto& c : cells) { out += to_string(c.v) + ","; }
				out;
			)", "1725,1725,1725,1725,1725,1725,", "block calls in a parallel body");
		});

		test("a_debugger_stopped_in_a_block_callee_reads_and_writes_the_callers_current_locals", [this]() {
			// the callee a typed loop calls (a free function through the lean door, a sibling method through the general door) arms a session and
			// stops at its next line while the loop's block is parked below it: the caller frame's locals are their current values (the
			// accumulator and the loop counter the block holds in cells, the argument it passed by value), and values written into the caller's
			// accumulator and argument local at the stop are the ones the loop goes on with
			const std::string free_callee =
				"int f(int x) {\n"
				"  if (x == 15) { arm(); }\n"
				"  int y = x + 1;\n"
				"  switch (y) {\n"
				"    default: return y;\n"
				"  }\n"
				"}\n"
				"function run(int n) -> int { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += f(v); s += v; } return s * 1000 + v; }\n"
				"run(9);\n";
			const std::string sibling_callee =
				"class Walk {\n"
				"  int k = 1;\n"
				"  int val(int x) {\n"
				"    if (x == 15) { arm(); }\n"
				"    int y = x + k;\n"
				"    switch (y) {\n"
				"      default: return y;\n"
				"    }\n"
				"  }\n"
				"  int run(int n) { int s = 0; int v = 0; for (int i = 0; i < n; ++i) { v = i * 3; s += val(v); s += v; } return s * 1000 + v; }\n"
				"}\n"
				"shared_ptr<Walk> w = make_shared<Walk>();\n"
				"w.run(9);\n";
			auto stopped = [](which w, const std::string& program, int line, bool write) {
				auto e = make_for(w);
				auto& dbg = e->debugger();
				std::string stops;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += std::to_string(s.line) + ":";
					for (const auto& v : dbg.list_locals(0)) { if (v.name == "x") { stops += " x=" + v.value; } }
					for (const auto& v : dbg.list_locals(1)) { if (v.name == "s" || v.name == "v" || v.name == "i") { stops += " " + v.name + "=" + v.value; } }
					if (write) {
						dbg.set_variable(dbg.locals_reference(1), "s", "1000", 1);
						dbg.set_variable(dbg.locals_reference(1), "v", "100", 1);
					}
					stops += ";";
					dbg.set_enabled(false);
				});
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				// an execute entry is a debug sync point: the session is live from the loop's next call
				e->add_function("arm", [d, line, raw]() { d->set_breakpoints("<script>", {line}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			for (const bool write : { false, true }) {
				const std::string label = write ? " (values written at the stop)" : " (values read at the stop)";
				const std::string free_oracle = stopped(which::interp, free_callee, 3, write);
				const std::string sibling_oracle = stopped(which::interp, sibling_callee, 5, write);
				check_eq(std::string(write ? "1245024 3: x=15 i=5 s=65 v=15;" : "225024 3: x=15 i=5 s=65 v=15;"), free_oracle, "the lean door's callee: the interpreter" + label);
				check_eq(std::string(write ? "1245024 5: x=15 i=5 s=65 v=15;" : "225024 5: x=15 i=5 s=65 v=15;"), sibling_oracle, "the general door's callee: the interpreter" + label);
				for (const which w : { which::vm, which::vm_reference }) {
					const std::string name = w == which::vm ? "vm" : "vm-reference";
					check_eq(free_oracle, stopped(w, free_callee, 3, write), "the lean door's callee: " + name + label);
					check_eq(sibling_oracle, stopped(w, sibling_callee, 5, write), "the general door's callee: " + name + label);
				}
			}
		});

		test("a_block_callee_redeclared_by_another_callee_is_the_new_function_at_the_next_call", [this]() {
			all(R"(
				int g1(int x) { switch (x) { default: return x + 1; } }
				int flip(int x) { switch (x) { default: if (x == 5) { redeclare("int g1(int x) { switch (x) { default: return x * 100; } }"); } return 0; } }
				function rebinds(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += g1(i); s += flip(i); } return s; }
				function long_run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += g1(i & 7); s = s & 65535; } return s; }
				to_string(long_run(5000)) + " " + to_string(rebinds(10)) + " " + to_string(long_run(5000));
			)", "22500 3021 46064", "a callee redeclared by another call of the loop");
		});

		test("a_depth_limit_and_a_spent_budget_at_a_block_call_raise_as_the_general_call", [this]() {
			const std::string deep = R"(
				int deep(int n) { switch (n) { default: return deep(n + 1) + 1; } }
				int leaf(int x) { switch (x) { default: return x + 1; } }
				function chain(int d, int n) -> int { if (d > 0) { return chain(d - 1, n) + 0; } int s = 0; for (int i = 0; i < n; ++i) { s += leaf(i); } return s; }
				function probe(int n) -> string { string log = ""; int s = 0; for (int i = 0; i < n; ++i) { try { s += deep(i); } catch (e) { log += "D"; } s += i; } return log + to_string(s); }
				string out = probe(3);
				// the loop's own call is the one that meets the cap
				for (int d = 180; d < 200; ++d) { try { out += "," + to_string(chain(d, 4)); } catch (e) { out += ",E"; } }
				out;
			)";
			const std::string spin = R"(
				int leaf(int x) { switch (x) { default: return x + 1; } }
				function forever() -> int { int s = 0; int i = 0; while (true) { s = (s + leaf(i)) & 1023; i = (i + 1) & 1023; } return s; }
				forever();
			)";
			const std::string after = R"(
				int leaf(int x) { switch (x) { default: return x + 1; } }
				function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += leaf(i); } return s; }
				sum(10);
			)";
			std::string general_form;   // the vm with every optimization off: the frame that meets the cap is the same one
			for (const which w : {which::vm_reference, which::vm, which::interp}) {
				auto e = make_for(w);
				e->max_call_depth(backend_type::interpreter, 200);
				e->max_call_depth(backend_type::vm, 200);
				const std::string got = e->execute(deep).to_string();
				if (w == which::vm_reference) { general_form = got; }
				if (w == which::vm) { check_eq(general_form, got, "the depth limit at a block call"); }
				check_true(got.rfind("DDD3,10,", 0) == 0 && got.find(",E") != std::string::npos, "the cap is met inside the loop: " + got);
				auto b = make_for(w);
				b->execution_budget(0.05);
				check_throws([&]() { b->execute(spin); }, "the budget stops a loop of block calls");
				b->execution_budget(0);
				check_eq(std::string("55"), b->execute(after).to_string(), "the next run starts clean");
			}
		});

		test("a_raw_entered_function_calls_a_general_callee_from_its_loop", [this]() {
			all(R"(
				int leaf(int x) { switch (x) { default: return x * 3; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += leaf(i); } return s; }
				int twice(int n) { return work(n) + work(n + 1); }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += twice(k); t += work(3); } return t; }
				run(12);
			)", "1626", "a general callee under raw frames");
		});

		test("a_general_callees_arguments_bind_by_value_by_reference_and_by_conversion", [this]() {
			all(R"(
				int g3(int x, float y, bool z) { switch (x) { default: return z ? x : 0; } }
				function run(int n) -> int { int s = 0; float f = 0.5; for (int i = 0; i < n; ++i) { s += g3(i, f, true); } return s; }
				run(50);
			)", "1225", "by-value scalars");
			all(R"(
				int gvar(x, int y) { switch (y) { default: return x + y; } }
				function run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += gvar(i, 3); } return s; }
				run(50);
			)", "1375", "a var parameter takes a scalar as it is");
			all(R"(
				float gf(float a) { switch (1) { default: return a + 1.0; } }
				function run(int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s = s + gf(i); } return s; }
				run(50);
			)", "1275.0", "an int for a float parameter converts");
			all(R"(
				int byref(int& x, int y) { switch (y) { default: x = x + y; return x; } }
				function run(int n) -> int { int acc = 0; int s = 0; for (int i = 0; i < n; ++i) { s += byref(acc, i); s += acc; } return s; }
				run(50);
			)", "41650", "a T& over a local the loop reads");
			all(R"(
				int at(array<int>& a, int i) { switch (i) { default: return a[i & 3]; } }
				int byref(int& x, int y) { switch (y) { default: x = x + y; return x; } }
				function run(int n) -> int { array<int> a = [1, 2, 3, 4]; int acc = 0; int s = 0; for (int i = 0; i < n; ++i) { s += at(a, i); s += byref(acc, i); } return s + acc; }
				run(50);
			)", "22173", "a T& over a local the loop does not read");
			all(R"(
				int dflt(int x, int y = 5) { switch (x) { default: return x + y; } }
				function run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += dflt(i, i); } return s; }
				run(50);
			)", "2450", "a parameter with a default");
			all(R"(
				int g1(int x) { switch (x) { default: return x + 1; } }
				function run(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += g1(i); s = s & 65535; } return s; }
				run(5000);
			)", "50660", "a callee called past the budget's poll");
		});

		test("a_namespace_function_and_a_method_frames_block_call_keep_their_resolution", [this]() {
			all(R"(
				namespace util { int step(int x) { switch (x) { default: return x + 2; } } }
				int step(int x) { switch (x) { default: return x + 1; } }
				class Holder {
					int base = 100;
					int step(int x) { switch (x) { default: return x + base; } }
					int own(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += step(i); } return s; }
					int spaced(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += util::step(i); } return s; }
				}
				function plain(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += step(i); s += util::step(i); } return s; }
				Holder h = Holder();
				to_string(plain(6)) + " " + to_string(h.own(6)) + " " + to_string(h.spaced(6));
			)", "48 615 27", "name resolution at the door");
		});

		test("a_returned_handle_keeps_its_object_and_its_holders", [this]() {
			// a method returning a handle a call made, a field read through a member, a conditional, a reference to a handle and a class
			// value beside them: the object returned is the one held, each holder counted as the general return counts it
			all(R"(
				class Node { int id = 0; shared_ptr<Node> next = null; Node(int i) { id = i; } }
				class Walker {
					shared_ptr<Node> at = null;
					shared_ptr<Node> peek(shared_ptr<Node> n) { return n.next; }
					shared_ptr<Node> step(shared_ptr<Node> n) { return peek(n); }
					shared_ptr<Node> pick(shared_ptr<Node> a, shared_ptr<Node> b, bool first) { return first ? a : b; }
					shared_ptr<Node>& held() { return at; }
					Node made(int i) { Node made_here = Node(i); return made_here; }
				}
				shared_ptr<Node> a = make_shared<Node>(1);
				shared_ptr<Node> b = make_shared<Node>(2);
				a.next = b;
				b.next = a;
				Walker w = Walker();
				w.at = a;
				string out = "";
				shared_ptr<Node> cur = a;
				for (int i = 0; i < 5; ++i) { cur = w.step(cur); out += to_string(cur.id); }
				out += " " + to_string(a.use_count()) + to_string(b.use_count());
				shared_ptr<Node> p = w.pick(a, b, false);
				out += " " + to_string(p.id) + to_string(b.use_count());
				shared_ptr<Node>& r = w.held();
				r = b;
				out += " " + to_string(w.at.id) + to_string(a.use_count()) + to_string(b.use_count());
				Node c = w.made(7);
				Node d = c;
				d.id = 9;
				out += " " + to_string(c.id) + to_string(d.id);
				out;
			)", "21212 33 24 225 79", "returned handles");
		});

		test("an_upcast_argument_binds_as_its_parameter", [this]() {
			// a handle of a subclass into a shared_ptr<Base> parameter of a method, a method beside other arguments, a plain function, a
			// sibling method and a constructor: the parameter is the handle with the parameter's type (a base object stores into it), each
			// holder counted as the general bind counts it; a prvalue, a null of the subclass's type and a handle the parameter refuses
			all(R"(
				class Base { int id = 1; string name() { return "base"; } }
				class Derived : Base { int extra = 2; string name() override { return "derived"; } }
				class Other { int z = 0; }
				class Sink {
					int n = 0;
					shared_ptr<Base> kept = null;
					string take(shared_ptr<Base> x, shared_ptr<Base> plain_base) {
						n += 1;
						string out = x.name() + to_string(x.use_count());
						kept = x;
						x = plain_base;
						return out + x.name() + to_string(kept.use_count());
					}
					string two(shared_ptr<Base> a, int k, shared_ptr<Base> b) { return a.name() + to_string(k) + b.name() + to_string(a.use_count()); }
					string inner(shared_ptr<Base> x) { return x.name() + to_string(x.use_count()); }
					string outer(shared_ptr<Derived> x) { return inner(x) + "/" + inner(x); }
				}
				class Holder {
					shared_ptr<Base> held = null;
					Holder(shared_ptr<Base> x) { held = x; }
				}
				function plain(shared_ptr<Base> x) -> string { return x.name() + to_string(x.use_count()); }
				shared_ptr<Sink> s = make_shared<Sink>();
				shared_ptr<Derived> d = make_shared<Derived>();
				shared_ptr<Base> b = make_shared<Base>();
				string out = "";
				for (int i = 0; i < 3; ++i) { out += s.take(d, b) + " "; }
				out += to_string(d.use_count()) + to_string(b.use_count()) + " ";
				for (int i = 0; i < 3; ++i) { out += s.two(d, i, d) + " "; }
				for (int i = 0; i < 3; ++i) { out += plain(d) + " "; }
				for (int i = 0; i < 3; ++i) { out += s.outer(d) + " "; }
				out += s.take(make_shared<Derived>(), b) + " ";
				for (int i = 0; i < 3; ++i) { Holder h = Holder(d); out += h.held.name() + to_string(d.use_count()) + " "; }
				shared_ptr<Derived> none = null;
				try { out += s.inner(none); } catch (e) { out += "null:" + to_string(e); }
				out += " ";
				var o = make_shared<Other>();
				for (int i = 0; i < 2; ++i) { try { out += s.inner(o); } catch (e) { out += "other:" + to_string(e) + " "; } }
				out;
			)", "derived2base2 derived3base2 derived3base2 21 derived0derived4 derived1derived4 derived2derived4 derived3 derived3 derived3 "
			    "derived4/derived4 derived4/derived4 derived4/derived4 derived1base1 derived2 derived2 derived2 null:Cannot call 'name' on null ('x' is null) "
			    "other:Cannot pass Other to parameter 'x' of 'inner' (declared shared_ptr<Base>) other:Cannot pass Other to parameter 'x' of 'inner' (declared shared_ptr<Base>) ",
			    "upcast arguments");
		});

		test("a_class_declared_again_outside_its_base_stops_binding_as_it", [this]() {
			// the subclass declared again without its base between calls: handles of the new class are refused where the old ones bound, and
			// an instance made before keeps the class it was made with
			all_steps({
				R"(class Base { int id = 1; string name() { return "base"; } }
				   class Derived : Base { string name() override { return "derived"; } }
				   class Sink { string inner(shared_ptr<Base> x) { return x.name() + to_string(x.use_count()); } }
				   function plain(shared_ptr<Base> x) -> string { return x.name(); }
				   shared_ptr<Sink> s = make_shared<Sink>();
				   var d = make_shared<Derived>();
				   string out = "";
				   for (int i = 0; i < 3; ++i) { out += s.inner(d) + plain(d) + " "; }
				   out;)",
				R"(class Derived { string name() { return "alone"; } }
				   var fresh = make_shared<Derived>();
				   string again = "";
				   for (int i = 0; i < 2; ++i) { try { again += s.inner(fresh); } catch (e) { again += "refused:" + to_string(e) + " "; } }
				   for (int i = 0; i < 2; ++i) { try { again += plain(fresh); } catch (e) { again += "refused:" + to_string(e) + " "; } }
				   for (int i = 0; i < 2; ++i) { try { again += s.inner(d) + " "; } catch (e) { again += "old:" + to_string(e) + " "; } }
				   again;)",
			}, "derived2derived derived2derived derived2derived |"
			   "refused:Cannot pass Derived to parameter 'x' of 'inner' (declared shared_ptr<Base>) refused:Cannot pass Derived to parameter 'x' of 'inner' (declared shared_ptr<Base>) refused:Cannot pass Derived to parameter 'x' of 'plain' (declared shared_ptr<Base>) refused:Cannot pass Derived to parameter 'x' of 'plain' (declared shared_ptr<Base>) "
			   "old:Cannot pass Derived to parameter 'x' of 'inner' (declared shared_ptr<Base>) old:Cannot pass Derived to parameter 'x' of 'inner' (declared shared_ptr<Base>) |", "a subclass declared again");
		});

		test("a_lane_enters_a_method_from_its_entry_plan", [this]() {
			// a method on another object, a sibling with arguments and a sibling without: one plan an overload, and every call past the
			// first lean push enters from it
			auto e = make_for(which::vm);
			const std::string got = e->execute(R"(
				class Node { int v = 0; }
				class Box {
					int n = 0;
					int one(shared_ptr<Node> x, int k) { switch (0) { default: { n += k; return n; } } }
					int bare() { n += 1; return n; }
					int inner(shared_ptr<Node> x) { switch (0) { default: { return n + x.v; } } }
					int outer(shared_ptr<Node> x) { switch (0) { default: { return inner(x) + bare(); } } }
				}
				function drive() -> int {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Box> b = make_shared<Box>();
					int s = 0;
					for (int i = 0; i < 20; ++i) { s += b.one(x, i) + b.outer(x); }
					return s;
				}
				drive();
			)").to_string();
			check_eq(std::string("4580"), got, "the sum of the calls");
		});

		test("a_parked_siblings_call_enters_from_its_plan_and_an_argument_the_plan_refuses_takes_the_general_entry", [this]() {
			// sibling calls the probe parks (an argument that computes, eleven arguments) from a typed loop's call door, an int met by a float
			// parameter (the plan's table and rows refuse it: the general entry converts) and a site whose frame class changes from call to call
			const std::string script = R"(
				class Node { int v = 2; }
				class Box {
					int n = 0;
					int inner(shared_ptr<Node> x, int k) { switch (0) { default: { n += k; return n + x.v; } } }
					float half(shared_ptr<Node> x, float f) { switch (0) { default: { return f / x.v; } } }
					int wide(shared_ptr<Node> x, int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) { switch (0) { default: { return x.v + a + b * 2 + c + d + e + f + g + h + i + j; } } }
					string run(shared_ptr<Node> x, int seven) {
						int s = 0;
						float h = 0.0;
						for (int i = 0; i < 20; ++i) {
							s += inner(x, i + 1);
							s += wide(x, i, i + 1, 2, 3, 4, 5, 6, 7, 8, 9);
							h += half(x, i * 1.5);
						}
						h += half(x, seven);
						return to_string(s) + " " + to_string(h);
					}
				}
				class Base { int vz(int k) { return k; } int poly(int k) { return vz(k + 1); } }
				class D1 : Base { int vz(int k) override { return k * 2; } }
				class D2 : Base { int vz(int k) override { return k * 3; } }
				function drive() -> string {
					shared_ptr<Box> b = make_shared<Box>();
					shared_ptr<Base> b1 = make_shared<D1>();
					shared_ptr<Base> b2 = make_shared<D2>();
					int p = 0;
					for (int i = 0; i < 20; ++i) { p += b1.poly(i) + b2.poly(i); }
					return b.run(make_shared<Node>(), 7) + " " + to_string(p);
				}
				drive();
			)";
			all(script, "3110 146.0 1050", "the calls' results");
			auto e = make_for(which::vm);
			check_eq(std::string("3110 146.0 1050"), e->execute(script).to_string(), "the calls' results on the counted engine");
		});

		test("a_parked_functions_plain_push_builds_its_bodys_plan_and_enters_from_it", [this]() {
			// an argument that computes keeps each call off the probe's head: by-value slots, a T& naming the caller's local, a closure's
			// function, a typed loop's call door and a recursion, each body planned by its first plain push
			const std::string script = R"(
				class Node { int v = 2; }
				int weigh(shared_ptr<Node> x, int k) { switch (0) { default: { return x.v + k; } } }
				int bump(shared_ptr<Node> x, int& total, int k) { switch (0) { default: { total += k; return total + x.v - 2; } } }
				int square(int k) { switch (k) { default: return k * k; } }
				int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
				function drive(int twelve) -> string {
					shared_ptr<Node> x = make_shared<Node>();
					int s = 0;
					int total = 0;
					int q = 0;
					int bias = 3;
					function scaled = [bias](shared_ptr<Node> y, int k) -> int { switch (0) { default: { return k * bias + y.v - 2; } } };
					for (int i = 0; i < 20; ++i) {
						shared_ptr<Node> o = x;
						s += weigh(o, i + 1);
						s += bump(o, total, i * 2);
						s += scaled(o, i + 1);
					}
					for (int i = 0; i < 20; ++i) { q += square(i); }
					return to_string(s) + " " + to_string(total) + " " + to_string(q) + " " + to_string(fib(twelve + 0));
				}
				drive(12);
			)";
			all(script, "3540 380 2470 144", "the calls' results");
			auto e = make_for(which::vm);
			check_eq(std::string("3540 380 2470 144"), e->execute(script).to_string(), "the calls' results on the counted engine");
		});

		test("a_workers_copy_of_a_function_enters_from_its_chunks_plan", [this]() {
			// a parallel body's helpers are each worker's own copies over that worker's chunks: an argument that computes, a T& naming
			// the caller's local and a recursion, every copy planned at the region's barrier, a second region over the same workers
			const std::string script = R"(
				int weigh(int a, int k) { switch (k) { default: return a * 2 + k; } }
				void add_to(int& total, int k) { switch (k) { default: total += k; } }
				int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
				int row(int r) {
					int s = 0;
					for (int i = 0; i < 50; ++i) { s += weigh(r, i + 1); add_to(s, r + i); }
					return s + fib(10 + r % 3);
				}
				array<int> rows = [];
				for (int i = 0; i < 16; ++i) { rows.push(i); }
				int sum = 0;
				for (int pass = 0; pass < 2; ++pass) {
					var out = parallel_transform(rows, row);
					for (int i = 0; i < 16; ++i) { sum += out[i]; }
				}
				to_string(sum);
			)";
			all(script, "118990", "the rows' sum over two regions");
			auto e = make_for(which::vm);
			check_eq(std::string("118990"), e->execute(script).to_string(), "the rows' sum on the counted engine");
		});

		test("a_methods_lean_frame_is_its_overloads_plan_frame", [this]() {
			// a construction, a handle of a derived class met by its base's parameter, and two overloads of one name called in turn as
			// siblings: each overload planned, every call past its first entering from its plan
			const std::string script = R"(
				class Node { int v = 2; }
				class Wide : Node { int w = 5; }
				class Pair {
					int k = 0;
					shared_ptr<Node> a = null;
					Pair(shared_ptr<Node> x, int n) { a = x; k = n + x.v; }
				}
				class Sink {
					int n = 0;
					int take(shared_ptr<Node> x, int k) { n += k; return n + x.v; }
					int pick(shared_ptr<Node> x) { return x.v + 1; }
					int pick(shared_ptr<Node> x, int b) { return x.v * b; }
					int both(shared_ptr<Node> x, int b) { return pick(x) + pick(x, b + 0); }
				}
				function drive() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					shared_ptr<Wide> wide = make_shared<Wide>();
					shared_ptr<Sink> s = make_shared<Sink>();
					int made = 0;
					int taken = 0;
					int picked = 0;
					for (int i = 0; i < 20; ++i) {
						shared_ptr<Pair> p = new Pair(x, i);
						made += p.k;
						taken += s.take(wide, i);
						picked += s.both(x, i);
					}
					return to_string(made) + " " + to_string(taken) + " " + to_string(picked);
				}
				drive();
			)";
			all(script, "230 1370 440", "the calls' results");
			auto e = make_for(which::vm);
			check_eq(std::string("230 1370 440"), e->execute(script).to_string(), "the calls' results on the counted engine");
			// a class declared later compiles the constructor's chunk again: its plan is built again over that chunk
			check_eq(std::string("230 1370 440"), e->execute("class Later { int z = 0; } drive();").to_string(), "the calls' results after a class is declared");
		});

		test("a_planned_entry_asks_each_argument_what_the_first_call_asked", [this]() {
			// one site whose argument changes kind from call to call after its plan stands: an int parameter met by a float and by a string,
			// a handle parameter met by a subclass's handle, a null and another class's handle, a var parameter, T& parameters, a receiver
			// read through a reference and through an element
			all(R"(
				class Base { int id = 1; string name() { return "b"; } }
				class Derived : Base { string name() override { return "d"; } }
				class Other { int z = 0; }
				class Sink {
					int n = 0;
					int take_int(int v) { n += v; return n; }
					string take_handle(shared_ptr<Base> p) { if (p == null) { return "0"; } return "h" + to_string(p.use_count()); }
					string take_var(var v) { return to_string(v); }
					void bump(int& v, int by) { v += by; n += 1; }
					int fill(array<int>& a, int i) { a.push(i); return a.size(); }
				}
				shared_ptr<Sink> s = make_shared<Sink>();
				shared_ptr<Base> b = make_shared<Base>();
				shared_ptr<Derived> d = make_shared<Derived>();
				shared_ptr<Other> o = make_shared<Other>();
				function number(int i) { if (i % 4 == 1) { return 2.75; } if (i % 4 == 2) { return "seven"; } return i; }
				function handle(int i) { if (i % 4 == 1) { return d; } if (i % 4 == 2) { return null; } if (i == 7) { return o; } return b; }
				function ask_int(int i) -> string { return to_string(s.take_int(number(i))) + ","; }
				function ask_handle(int i) -> string { return s.take_handle(handle(i)) + ""; }
				function drive() -> string {
				string out = "";
				for (int i = 0; i < 12; ++i) {
					try { out += to_string(s.take_int(number(i))) + ","; } catch (e) { out += "[" + to_string(e) + "],"; }
					try { out += ask_int(i); } catch (e) { out += "[" + to_string(e) + "],"; }
				}
				out += "|";
				for (int i = 0; i < 12; ++i) {
					try { out += s.take_handle(handle(i)); } catch (e) { out += "[" + to_string(e) + "]"; }
					try { out += ask_handle(i); } catch (e) { out += "[" + to_string(e) + "]"; }
				}
				out += "|";
				for (int i = 0; i < 8; ++i) {
					var v = i;
					if (i % 4 == 1) { v = "s"; }
					if (i % 4 == 2) { v = d; }
					if (i % 4 == 3) { v = null; }
					out += (i % 4 == 2 ? "h" : s.take_var(v));
				}
				out += "|";
				int counter = 0;
				array<int> filled = [];
				for (int i = 0; i < 8; ++i) { s.bump(counter, i); out += to_string(s.fill(filled, i)); }
				out += "," + to_string(counter) + "," + to_string(filled.size()) + "|";
				shared_ptr<Sink>& r = s;
				array<shared_ptr<Sink>> pool = [make_shared<Sink>(), make_shared<Sink>(), s];
				int total = 0;
				for (int i = 0; i < 6; ++i) { total += r.take_int(1); for (auto& p : pool) { total += p.take_int(i); } }
				out += to_string(total) + "," + to_string(s.n);
				return out;
				}
				drive();
			)", "0,0,[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],3,6,10,14,[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],21,28,36,44,[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass float to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],[Cannot pass string to parameter 'v' of 'take_int' (declared int)],55,66,|h2h2h2h200h2h2h2h2h2h200[Cannot pass Other to parameter 'p' of 'take_handle' (declared shared_ptr<Base>)][Cannot pass Other to parameter 'p' of 'take_handle' (declared shared_ptr<Base>)]h2h2h2h200h2h2|0shnull4shnull|12345678,28,8|1055,95", "arguments after the plan");
		});

		test("a_planned_entry_holds_and_releases_what_the_first_call_held", [this]() {
			// the receiver and a handle argument counted inside the callee, the caller's other holders dropped by the callee, a receiver whose
			// only holder is the call, and the callee's counted locals dying in reverse order at its return
			all(R"(
				string log = "";
				class Probe { int id = 0; Probe(int i) { id = i; } ~Probe() { log += "~" + to_string(id); } }
				shared_ptr<Probe> held = null;
				class Box {
					int n = 0;
					~Box() { log += "~box"; }
					int counts(shared_ptr<Probe> x) { return x.use_count() * 10 + n; }
					int drops(shared_ptr<Probe> x) { held = null; return x.use_count(); }
					int locals(int i) { shared_ptr<Probe> a = make_shared<Probe>(i * 10 + 1); shared_ptr<Probe> b = make_shared<Probe>(i * 10 + 2); log += "<"; return a.id + b.id; }
				}
				shared_ptr<Box> keep = null;
				class Dropper { int gone() { keep = null; log += "g"; return 1; } }
				function drive() -> string {
				shared_ptr<Box> box = make_shared<Box>();
				string out = "";
				for (int i = 0; i < 6; ++i) {
					held = make_shared<Probe>(i);
					shared_ptr<Probe> mine = held;
					out += to_string(box.counts(mine)) + to_string(box.drops(mine)) + to_string(mine.use_count()) + ",";
				}
				out += "|";
				for (int i = 0; i < 6; ++i) { out += to_string(box.locals(i)) + ","; }
				out += "|";
				for (int i = 0; i < 6; ++i) { out += to_string(make_shared<Box>().locals(i)); log += ";"; }
				return out + "|" + log;
				}
				drive() + "|" + log;
			)", "3021,3021,3021,3021,3021,3021,|3,23,43,63,83,103,|323436383103|~0~1~2~3~4~5<~2~1<~12~11<~22~21<~32~31<~42~41<~52~51<~2~1~box;<~12~11~box;<~22~21~box;<~32~31~box;<~42~41~box;<~52~51~box;|~0~1~2~3~4~5<~2~1<~12~11<~22~21<~32~31<~42~41<~52~51<~2~1~box;<~12~11~box;<~22~21~box;<~32~31~box;<~42~41~box;<~52~51~box;~box", "holds and releases");
		});

		test("a_raise_inside_a_planned_callee_unwinds_as_the_general_call", [this]() {
			// a throw from the callee, from a sibling it calls and from a destructor-holding frame, each caught by a caller that calls again
			all(R"(
				string log = "";
				class Guard { int id = 0; Guard(int i) { id = i; } ~Guard() { log += "~" + to_string(id); } }
				class Box {
					int n = 0;
					int risky(int i) { Guard g = Guard(i); if (i % 3 == 1) { throw "odd" + to_string(i); } n += i; return n; }
					int through(int i) { Guard g = Guard(100 + i); return risky(i) + 1; }
				}
				function drive() -> string {
					shared_ptr<Box> b = make_shared<Box>();
					string out = "";
					for (int i = 0; i < 9; ++i) {
						try { out += to_string(b.risky(i)) + ","; } catch (e) { out += to_string(e) + ","; }
						try { out += to_string(b.through(i)) + ";"; } catch (e) { out += "T" + to_string(e) + ";"; }
					}
					return out + "|" + log;
				}
				drive();
			)", "0,1;odd1,Todd1;2,5;7,11;odd4,Todd4;15,21;26,33;odd7,Todd7;40,49;|~0~0~100~1~1~101~2~2~102~3~3~103~4~4~104~5~5~105~6~6~106~7~7~107~8~8~108", "a raise inside a planned callee");
		});

		test("a_depth_limit_and_a_spent_budget_at_a_planned_call_raise_as_the_general_call", [this]() {
			const std::string deep = R"(
				class Rec {
					int n = 0;
					int down(shared_ptr<Rec> me, int d) { if (d == 0) { return 0; } return me.down(me, d - 1) + 1; }
					int sib(int d) { if (d == 0) { return 0; } return sib(d - 1) + 1; }
				}
				function drive() -> string {
					shared_ptr<Rec> r = make_shared<Rec>();
					string out = "";
					for (int d = 150; d < 230; d += 8) { try { out += to_string(r.down(r, d)) + ","; } catch (e) { out += "E:" + to_string(e) + ","; } }
					for (int d = 150; d < 230; d += 8) { try { out += to_string(r.sib(d)) + ";"; } catch (e) { out += "E:" + to_string(e) + ";"; } }
					return out;
				}
				drive();
			)";
			const std::string spin = R"(
				class Leaf { int n = 0; int step(int x) { n = (n + x) & 1023; return n; } }
				function forever() -> int { shared_ptr<Leaf> l = make_shared<Leaf>(); int i = 0; while (true) { i = (i + l.step(i)) & 1023; } return i; }
				forever();
			)";
			std::string general_form;
			for (const which w : {which::vm_reference, which::vm, which::interp}) {
				auto e = make_for(w);
				e->max_call_depth(backend_type::interpreter, 200);
				e->max_call_depth(backend_type::vm, 200);
				const std::string got = e->execute(deep).to_string();
				if (w == which::vm_reference) { general_form = got; }
				if (w == which::vm) { check_eq(general_form, got, "the depth limit at a planned call"); }
				check_true(got.rfind("150,158,", 0) == 0 && got.find("E:") != std::string::npos, "the cap is met inside the calls: " + got);
				auto b = make_for(w);
				b->execution_budget(0.05);
				check_throws([&]() { b->execute(spin); }, "the budget stops a loop of planned calls");
				b->execution_budget(0);
				check_eq(std::string("6"), b->execute("class K { int v = 0; int add(int k) { v += k; return v; } } shared_ptr<K> k = make_shared<K>(); int s = 0; for (int i = 0; i < 4; ++i) { s = k.add(i); } s;").to_string(), "the next run starts clean");
			}
		});

		test("overloads_of_one_name_resolve_at_each_call_beside_planned_callers", [this]() {
			// six overloads of one name by arity, each called as a sibling for a while in turn and round again from a planned method, then
			// two of them from outside: an overloaded name resolves at each call
			all(R"(
				class Many {
					int n = 0;
					int f() { return 1; }
					int f(int a) { return 20 + a; }
					int f(int a, int b) { return 300 + a + b; }
					int f(int a, int b, int c) { return 4000 + a + b + c; }
					int f(int a, int b, int c, int d) { return 50000 + a + b + c + d; }
					int f(int a, int b, int c, int d, int e) { return 600000 + a + b + c + d + e; }
					int pick(int k, int i) {
						if (k == 0) { return f() + 0; }
						if (k == 1) { return f(i) + 0; }
						if (k == 2) { return f(i, i) + 0; }
						if (k == 3) { return f(i, i, i) + 0; }
						if (k == 4) { return f(i, i, i, i) + 0; }
						return f(i, i, i, i, i) + 0;
					}
				}
				function drive() -> string {
					shared_ptr<Many> m = make_shared<Many>();
					string out = "";
					for (int round = 0; round < 3; ++round) {
						for (int k = 0; k < 6; ++k) { int s = 0; for (int i = 0; i < 6; ++i) { s += m.pick(k, i); } out += to_string(s) + ","; }
					}
					for (int i = 0; i < 12; ++i) { out += to_string(i % 2 == 0 ? m.f(i) : m.f(i, i)) + ";"; }
					return out;
				}
				drive();
			)", "6,135,1830,24045,300060,3600075,6,135,1830,24045,300060,3600075,6,135,1830,24045,300060,3600075,20;302;22;306;24;310;26;314;28;318;30;322;", "overloads of one name");
		});

		test("a_method_reloaded_between_calls_takes_its_new_body", [this]() {
			// the callee's class redefined between calls: a body with more locals, one whose lambda captures a local (a frame environment),
			// one with a counted loop (cells), then back to a plain body; each call runs the body its class has then
			all_steps({
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { n += v; return n; } } shared_ptr<Acc> a = make_shared<Acc>(); int s = 0; for (int i = 0; i < 4; ++i) { s += a.add(a, i); } s;)",
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { int x = v * 2; int y = x + 1; int z = y * 3; n += z; return n; } } int t = 0; for (int i = 0; i < 4; ++i) { t += a.add(a, i); } t;)",
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { int k = v + 1; auto f = [&k]() -> int { k += 10; return k; }; n += f() + k; return n; } } int u = 0; for (int i = 0; i < 4; ++i) { u += a.add(a, i); } u;)",
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { int q = 0; for (int j = 0; j < v; ++j) { q += j; } n += q; return n; } } int w = 0; for (int i = 0; i < 5; ++i) { w += a.add(a, i); } w;)",
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { n += v; return n; } } int z = 0; for (int i = 0; i < 4; ++i) { z += a.add(a, i); } z + a.n;)",
			}, "10|114|456|785|836|", "a method reloaded between calls");
		});

		test("a_method_reloaded_inside_a_running_loop_takes_its_new_body_at_the_next_call", [this]() {
			// the callee redeclares its own class from inside a call a loop makes through one site: the call in flight finishes the body it
			// entered, the next call through the same site runs the new one, with another return type and another parameter type
			all(R"(
				class Acc {
					int n = 0;
					int add(int v) { n += v; if (n == 6) { redeclare("class Acc { int n = 0; string add(float v) { n += 100; return \"s\" + to_string(n) + to_string(v); } }"); } return n; }
				}
				shared_ptr<Acc> a = make_shared<Acc>();
				string out = "";
				for (int i = 0; i < 8; ++i) { out += to_string(a.add(i)) + ","; }
				out;
			)", "0,1,3,6,s1064.0,s2065.0,s3066.0,s4067.0,", "a method reloaded inside a loop");
		});

		test("a_run_sleeping_inside_a_method_across_reloads", [this]() {
			// a run suspended inside the callee while the host redefines the callee's class twice (another body, then a frame environment):
			// the suspended call finishes the body it entered, later calls in the run take the class it has then
			const std::string setup = R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { sleep(0.1); n += v; return n; } } shared_ptr<Acc> a = make_shared<Acc>();)";
			const std::string run_text = R"(int s = 0; for (int i = 1; i < 5; ++i) { s = s * 10 + a.add(a, i); } s;)";
			const std::vector<std::string> redefinitions = {
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { sleep(0.1); n += v * 2; return n; } })",
				R"(class Acc { int n = 0; int add(shared_ptr<Acc> other, int v) { int k = v; auto f = [&k]() -> int { return k * 3; }; sleep(0.1); n += f(); return n; } })",
			};
			const std::string after = R"(to_string(a.add(a, 1)) + " " + to_string(a.n);)";
			const std::string oracle = run_redefined_mid_call(which::interp, setup, run_text, redefinitions, after);
			check_eq(std::string("1666|29 29"), oracle, "a run across reloads: expected");
			check_eq(oracle, run_redefined_mid_call(which::vm, setup, run_text, redefinitions, after), "vm");
			check_eq(oracle, run_redefined_mid_call(which::vm_reference, setup, run_text, redefinitions, after), "vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) {
					check_eq(oracle, run_redefined_mid_call(which::vm, setup, run_text, redefinitions, after, every), "a row declined every " + std::to_string(every));
				}
			}
		});

		test("a_planned_method_is_entered_from_other_environments_and_from_workers", [this]() {
			// the same method called from the program, from a lambda and a namespace function (another environment than its definition's),
			// from a parallel region's workers, then in turn from a loop that stands in its definition environment and from a range-for's
			// scope at the same depth
			all(R"(
				class Cell { int v = 0; int add(int k) { v += k; return v; } int peek() { return v; } }
				namespace tools { function twice(shared_ptr<Cell> c, int k) -> int { return c.add(k) + c.add(k); } }
				shared_ptr<Cell> c = make_shared<Cell>();
				int s = 0;
				for (int i = 0; i < 6; ++i) { s += c.add(i); }
				auto via = [&c](int k) -> int { return c.add(k) + c.peek(); };
				for (int i = 0; i < 6; ++i) { s += via(i) + tools::twice(c, i); }
				array<shared_ptr<Cell>> cells = [];
				for (int i = 0; i < 8; ++i) { cells.push(make_shared<Cell>()); }
				parallel_for (auto& each : cells) { for (int i = 0; i < 50; ++i) { each.add(i); } }
				int t = 0;
				for (auto& each : cells) { t += each.peek() + each.add(1); }
				int u = c.add(1);
				u += c.add(2);
				u += c.peek();
				for (int round = 0; round < 4; ++round) {
					for (int i = 0; i < 3; ++i) { u += c.add(i); }
					for (auto& each : cells) { u += each.add(1); }
				}
				u += c.add(3) + c.peek();
				to_string(s) + "," + to_string(t) + "," + to_string(u) + "," + to_string(c.add(1));
			)", "740,19608,40481,79", "other environments and workers");
		});
		test("a_record_planned_frames_shaped_serves_frames_of_every_other_kind", [this]() {
			// one call depth taken in turn by planned method frames of several overloads (each with its own return conversion), a plain
			// function, a lambda over a captured local, a method that needs a frame environment, a raw-entered function, a constructor and a
			// method entered from a lambda and then from a function at the same depth: each frame returns, converts and restores what is its own
			all(R"(
				string log = "";
				class Probe { int id = 0; Probe(int i) { id = i; } ~Probe() { log += "~" + to_string(id); } }
				class Box {
					int n = 0;
					int as_int(int v) { n += v; return n; }
					float as_float(int v) { return v; }
					string as_text(int v) { return "t" + to_string(v); }
					shared_ptr<Probe> made(int v) { return make_shared<Probe>(v); }
					void quiet(int v) { n += v; }
					int with_env(int v) { int k = v; auto f = [&k]() -> int { k += 1; return k; }; return f() + f(); }
				}
				class Wide { float w = 0.5; float grow(int v) { w += v; return w; } }
				float plain(int v) { return v; }
				int raw(int v) { return v * 2 + 1; }
				int direct(shared_ptr<Box> at, int v) { return at.as_int(v) + 0; }
				function mix(shared_ptr<Box> at, shared_ptr<Wide> wide, int v) -> string {
					at.quiet(v);
					return to_string(at.as_int(v)) + "/" + to_string(at.as_float(v)) + "/" + at.as_text(v) + "/" + to_string(wide.grow(v)) + "/" + to_string(at.made(v).id) + "/" + to_string(at.as_float(v + 1));
				}
				function drive() -> string {
				shared_ptr<Box> b = make_shared<Box>();
				shared_ptr<Wide> w = make_shared<Wide>();
				int outer = 7;
				auto lam = [&outer](int v) -> float { outer += v; return outer; };
				auto through = [&b](int v) -> int { return b.as_int(v) + 0; };
				string out = "";
				for (int i = 0; i < 8; ++i) {
					out += to_string(b.as_int(i)) + " " + to_string(b.as_float(i)) + " " + b.as_text(i) + " " + to_string(w.grow(i)) + " ";
					out += to_string(plain(i)) + " " + to_string(lam(i)) + " " + to_string(b.with_env(i)) + " ";
					int r = 0;
					for (int j = 0; j < 3; ++j) { r += raw(j + i); }
					out += to_string(r) + " " + to_string(b.made(i).id) + " " + to_string(through(i)) + " " + to_string(direct(b, i)) + " " + to_string(through(i)) + " ";
					b.quiet(i);
					shared_ptr<Box> fresh = make_shared<Box>();
					out += to_string(fresh.as_float(i)) + to_string(outer) + " " + mix(b, w, i) + ";";
				}
				return out + "|" + log + "|" + to_string(b.n);
				}
				drive() + "|" + log;
			)", "0 0.0 t0 0.5 0.0 7.0 3 9 0 0 0 0 0.07 0/0.0/t0/0.5/0/1.0;1 1.0 t1 1.5 1.0 8.0 5 15 1 2 3 4 1.08 7/1.0/t1/2.5/1/2.0;9 2.0 t2 4.5 2.0 10.0 7 21 2 11 13 15 2.010 21/2.0/t2/6.5/2/3.0;24 3.0 t3 9.5 3.0 13.0 9 27 3 27 30 33 3.013 42/3.0/t3/12.5/3/4.0;46 4.0 t4 16.5 4.0 17.0 11 33 4 50 54 58 4.017 70/4.0/t4/20.5/4/5.0;75 5.0 t5 25.5 5.0 22.0 13 39 5 80 85 90 5.022 105/5.0/t5/30.5/5/6.0;111 6.0 t6 36.5 6.0 28.0 15 45 6 117 123 129 6.028 147/6.0/t6/42.5/6/7.0;154 7.0 t7 49.5 7.0 35.0 17 51 7 161 168 175 7.035 196/7.0/t7/56.5/7/8.0;|~0~0~1~1~2~2~3~3~4~4~5~5~6~6~7~7|196|~0~0~1~1~2~2~3~3~4~4~5~5~6~6~7~7", "one depth, frames of every kind");
		});

		test("an_overloaded_methods_call_enters_the_overload_its_arguments_kinds_chose_from_its_plan", [this]() {
			// overloads of one count (the arguments' kinds choose: int, float, a handle, a string, a bool; two of two parameters), of two
			// counts (the count chooses), a subclass that overrides one overload (it hides the others) and one that inherits them all, and
			// computed arguments (op_call_method's lane): every call enters its overload's plan
			const std::string script = R"(
				class Node { int v = 2; }
				class K {
					int n = 0;
					int f(int a) { n += 1; return a + 1; }
					int f(float a) { n += 2; return 100; }
					int f(shared_ptr<Node> x) { n += 3; return x.v; }
					int f(string s) { n += 4; return s.size(); }
					int f(bool b) { n += 5; return b ? 7 : 8; }
					int g(int a) { return a; }
					int g(int a, int b) { return a * b; }
					int h(int a, float b) { return a + 10; }
					int h(float a, int b) { return b + 20; }
				}
				class D : K { override int f(int a) { switch (a) { default: return 1000 + a; } } }
				class E : K { int e = 5; }
				function drive() -> string {
					shared_ptr<K> k = make_shared<K>();
					shared_ptr<D> d = make_shared<D>();
					shared_ptr<E> e = make_shared<E>();
					shared_ptr<Node> x = make_shared<Node>();
					float fl = 1.5;
					string s = "abc";
					bool t = true;
					int s1 = 0;
					for (int i = 0; i < 200; ++i) {
						s1 += k.f(i);
						s1 += k.f(fl);
						s1 += k.f(x);
						s1 += k.f(s);
						s1 += k.f(t);
						s1 += k.g(i);
						s1 += k.g(i, i);
						s1 += k.h(i, fl);
						s1 += k.h(fl, i);
						s1 += d.f(i);
						s1 += e.f(i);
						s1 += e.f(fl);
						s1 += k.f(i + 1);
						s1 += k.f(fl * 2.0);
					}
					return to_string(s1) + " " + to_string(k.n) + " " + to_string(e.n);
				}
				drive();
			)";
			all(script, "3055200 3600 600", "the calls' results");
			auto e = make_for(which::vm);
			check_eq(std::string("3055200 3600 600"), e->execute(script).to_string(), "the calls' results on the counted engine");
		});

		test("a_site_whose_arguments_kinds_alternate_keeps_one_choice_for_each", [this]() {
			// one site, the argument an int and a float in turn; receivers of two classes at one site; a handle of a base type holding a
			// derived instance every fifth call (the derived overload takes it); a reference argument (the lanes do not read through it):
			// each call takes the overload the resolution takes, and each site writes each choice once
			const std::string script = R"(
				class Node { int v = 2; }
				class Wide : Node { int w = 3; }
				class K {
					int n = 0;
					int f(int a) { n += 1; return a + 1; }
					int f(float a) { n += 1000; return 7; }
					int p(shared_ptr<Node> x) { n += 10; return x.v; }
					int p(shared_ptr<Wide> x) { n += 100000; return x.w; }
				}
				class E : K { int e = 5; }
				function drive() -> string {
					shared_ptr<K> k = make_shared<K>();
					shared_ptr<K> e = make_shared<E>();
					shared_ptr<Node> nd = make_shared<Node>();
					shared_ptr<Node> wd = make_shared<Wide>();
					var a = 1;
					int s = 0;
					for (int i = 0; i < 200; ++i) {
						if (i % 2 == 0) { a = i; } else { a = 0.5; }
						s += k.f(a);
						shared_ptr<K> r = i % 3 == 0 ? e : k;
						s += r.f(a);
						shared_ptr<Node> o = i % 5 == 0 ? wd : nd;
						s += k.p(o);
						s += r.p(o);
						int& ir = i;
						s += k.f(ir);
					}
					return to_string(s) + " " + to_string(k.n) + " " + to_string(e.n);
				}
				drive();
			)";
			all_steps({script}, "42380 6770036 1433564|", "the calls' results");
			auto e = make_for(which::vm);
			check_eq(std::string("42380 6770036 1433564"), e->execute(script).to_string(), "the calls' results on the counted engine");
		});

		test("a_call_no_overload_takes_or_two_take_equally_raises_its_text_at_a_site_that_holds_choices", [this]() {
			// sites that hold a choice for ints and one for floats meet a string, a bool, a char, an enum's value, handles of two classes
			// (one typed as its base), a null handle and null, three rounds: each raises, or enters, as the general resolution does; w is
			// the overload the count decides, whose own parameter raises; c takes an int or the enum; r a shared or a weak handle
			const std::string script = R"(
				enum Color { red, green }
				class Node { int v = 2; }
				class Wide : Node { int w = 3; }
				class K {
					int f(int a) { return 1; }
					int f(float a) { return 2; }
					int f(shared_ptr<Node> x) { return 3; }
					int f(shared_ptr<Wide> x) { return 4; }
					int h(int a, string s) { return 5; }
					int h(float a, string s) { return 6; }
					int w(int a) { return 8; }
					int w(int a, int b) { return 9; }
					int c(int a) { return 10; }
					int c(Color a) { return 11; }
					int r(shared_ptr<Node> x) { return 12; }
					int r(weak_ptr<Node> x) { return 13; }
				}
				function one(shared_ptr<K> k, var v) -> string {
					string out = "";
					try { out += to_string(k.f(v)) + " "; } catch (e) { out += "<" + to_string(e) + "> "; }
					try { out += to_string(k.h(v, "x")) + " "; } catch (e) { out += "<" + to_string(e) + "> "; }
					try { out += to_string(k.w(v)) + " "; } catch (e) { out += "<" + to_string(e) + "> "; }
					try { out += to_string(k.c(v)) + " "; } catch (e) { out += "<" + to_string(e) + "> "; }
					try { out += to_string(k.r(v)) + " "; } catch (e) { out += "<" + to_string(e) + "> "; }
					return out;
				}
				function drive() -> string {
					shared_ptr<K> k = make_shared<K>();
					shared_ptr<Node> narrow = make_shared<Node>();
					shared_ptr<Node> wide = make_shared<Wide>();
					shared_ptr<Wide> wider = make_shared<Wide>();
					shared_ptr<Node> none = null;
					string out = "";
					for (int i = 0; i < 3; ++i) {
						out += one(k, 1) + one(k, 2.5) + one(k, "s") + one(k, true) + one(k, i) + one(k, 'c') + one(k, Color::red) + one(k, narrow) + one(k, wide) + one(k, wider) + one(k, 4.5) + one(k, none) + one(k, null) + one(k, 7) + "| ";
					}
					return out;
				}
				drive();
			)";
			const std::string round = "1 5 8 10 <No overload of 'r' takes (int)> 2 6 <Cannot pass float to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (float)> "
				"<No overload of 'r' takes (float)> <No overload of 'f' takes (string)> <No overload of 'h' takes (string, string)> <Cannot pass string to parameter 'a' of 'w' (declared int)> "
				"<No overload of 'c' takes (string)> <No overload of 'r' takes (string)> <Ambiguous call to 'f' with (bool): 'f(int)' and 'f(float)' match equally> "
				"<Ambiguous call to 'h' with (bool, string): 'h(int, string)' and 'h(float, string)' match equally> 8 10 <No overload of 'r' takes (bool)> 1 5 8 10 "
				"<No overload of 'r' takes (int)> <No overload of 'f' takes (char)> <No overload of 'h' takes (char, string)> <Cannot pass char to parameter 'a' of 'w' (declared int)> "
				"<No overload of 'c' takes (char)> <No overload of 'r' takes (char)> <Ambiguous call to 'f' with (Color): 'f(int)' and 'f(float)' match equally> "
				"<Ambiguous call to 'h' with (Color, string): 'h(int, string)' and 'h(float, string)' match equally> 8 11 <No overload of 'r' takes (Color)> 3 "
				"<No overload of 'h' takes (Node, string)> <Cannot pass Node to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (Node)> 12 4 "
				"<No overload of 'h' takes (Node, string)> <Cannot pass Node to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (Node)> 12 4 "
				"<No overload of 'h' takes (Wide, string)> <Cannot pass Wide to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (Wide)> 12 2 6 "
				"<Cannot pass float to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (float)> <No overload of 'r' takes (float)> 3 "
				"<No overload of 'h' takes (null, string)> <Cannot pass null to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (null)> 12 "
				"<Ambiguous call to 'f' with (null): 'f(shared_ptr<Node>)' and 'f(shared_ptr<Wide>)' match equally> <No overload of 'h' takes (null, string)> "
				"<Cannot pass null to parameter 'a' of 'w' (declared int)> <No overload of 'c' takes (null)> "
				"<Ambiguous call to 'r' with (null): 'r(shared_ptr<Node>)' and 'r(weak_ptr<Node>)' match equally> 1 5 8 10 <No overload of 'r' takes (int)> | ";
			all(script, round + round + round, "every kind at the sites, three rounds");
		});

		test("an_overload_set_redeclared_inside_the_loop_is_the_one_the_next_call_resolves", [this]() {
			// the callee redeclares its class while the sites hold choices under the old overload set: the handle made before answers as the
			// interpreter's does, and a call on an instance made after resolves among the new overloads
			const std::string script = R"(
				class K {
					int n = 0;
					int f(int a) { switch (a) { default: if (a == 5) { redeclare("class K { int n = 0; int f(int a) { return 50; } int f(float a) { return 60; } int f(string a) { return 70; } }"); } return 1; } }
					int f(float a) { return 2; }
				}
				function drive() -> string {
					shared_ptr<K> k = make_shared<K>();
					float fl = 1.5;
					string out = "";
					for (int i = 0; i < 9; ++i) {
						out += to_string(k.f(i)) + " " + to_string(k.f(fl)) + " ";
					}
					shared_ptr<K> fresh = make_shared<K>();
					var text = "t";
					for (int i = 0; i < 3; ++i) {
						out += to_string(fresh.f(i)) + " " + to_string(fresh.f(fl)) + " " + to_string(fresh.f(text)) + " ";
					}
					return out;
				}
				drive();
			)";
			all(script, "1 2 1 2 1 2 1 2 1 2 1 60 50 60 50 60 50 60 50 60 70 50 60 70 50 60 70 ", "an overload set redeclared by its own callee");
		});

		test("an_overloaded_methods_receiver_in_a_value_a_reference_or_this_enters_its_choice", [this]() {
			// receivers that are a class value, a reference to one and the method frame's this, at sites whose overloads share the count
			const std::string script = R"(
				class K {
					int n = 0;
					int f(int a) { n += 1; return a; }
					int f(float a) { n += 100; return 3; }
					int both(int i, float fl) { return this.f(i) + this.f(fl); }
				}
				function drive() -> string {
					K kv;
					K& kr = kv;
					shared_ptr<K> k = make_shared<K>();
					float fl = 0.5;
					int s = 0;
					for (int i = 0; i < 100; ++i) {
						s += kv.f(i) + kv.f(fl);
						s += kr.f(i) + kr.f(fl);
						s += k.both(i, fl);
					}
					return to_string(s) + " " + to_string(kv.n) + " " + to_string(k.n);
				}
				drive();
			)";
			all(script, "15750 20200 10100", "value, reference and this receivers");
			auto e = make_for(which::vm);
			e->execute(script);
		});


		test("a_workers_method_call_enters_from_the_plan_its_regions_barrier_wrote", [this]() {
			// a parallel body's method calls on its elements, through the worker's pins: by-value arguments, a T& naming the caller's
			// local, a default filled, two regions over the same workers (each region's pins carry their own plans), and the same methods
			// on the engine's thread between them
			const std::string script = R"(
				class P {
					int n = 0;
					int weigh(string s, int k) { switch (k) { default: return k + s.size(); } }
					void add_to(int& total, int k) { switch (k) { default: total += k; } }
					int scaled(int k, int by = 3) { switch (k) { default: return k * by; } }
				}
				void step(P& p, int r) {
					int s = 0;
					string name = "ab";
					for (int i = 0; i < 50; ++i) { s += p.weigh(name, i + r); p.add_to(s, i); }
					p.n += s + p.scaled(r);
				}
				array<P> pool = [];
				for (int i = 0; i < 16; ++i) { pool.push(P()); }
				int between = 0;
				for (int pass = 0; pass < 2; ++pass) {
					parallel_for (auto& p : pool) { step(p, pass + 1); }
					between += pool[pass].weigh("xyz", pass) + pool[pass].scaled(pass + 3);
				}
				int sum = between;
				for (auto& p : pool) { sum += p.n; }
				to_string(sum);
			)";
			all(script, "84172", "the pool's sum over two regions");
			auto e = make_for(which::vm);
			e->execute(script);
		});

		test("a_plain_exit_returns_every_kind_its_return_type_passes", [this]() {
			// a plan frame's return of a kind its return type takes as it is leaves through the plain exit: ints (an int into a float, the
			// table's int row), floats, bools, chars, strings, handles and their typed null, a var's scalars, a void's return and fall-off
			const std::string script = R"(
				class Node { int v = 7; string name = "n"; }
				class Box {
					int n = 3;
					string label = "box";
					shared_ptr<Node> held = make_shared<Node>();
					int i(shared_ptr<Node> x, int k) { switch (0) { default: { return k + n + x.v; } } }
					float f(int k) { return k; }
					float g(float k) { return k * 2.0; }
					bool b(int k) { return k > 2; }
					char c(int k) { if (k > 0) { return 'y'; } return 'n'; }
					string s(int k) { if (k > 1) { return label; } return "small"; }
					shared_ptr<Node> h(int k) { if (k > 1) { return held; } return null; }
					var v(int k) { if (k == 0) { return null; } if (k == 1) { return "one"; } return k; }
					void nothing(int k) { n += k; }
					void early(int k) { if (k > 1) { return; } n += 1; }
					int ident(int k) { int r = k * 2; return r; }
					int binary(int k) { return k * n; }
					string sident(int k) { string t = label + to_string(k); return t; }
				}
				int fi(int k) { return k + 1; }
				string fs(string a) { return a + "!"; }
				shared_ptr<Node> fh(shared_ptr<Node> x) { switch (0) { default: { return x; } } }
				float ff(int k) { return k; }
				function drive() -> string {
					shared_ptr<Box> b = make_shared<Box>();
					shared_ptr<Node> x = make_shared<Node>();
					string out = "";
					int s = 0;
					for (int k = 0; k < 4; ++k) {
						s += b.i(x, k);
						int t = b.ident(k) + b.binary(k);
						s += t;
						float q = b.f(k) + b.g(1.5) + ff(k);
						out += to_string(q) + ",";
						out += to_string(b.b(k)) + to_string(b.c(k)) + b.s(k) + ",";
						shared_ptr<Node> got = b.h(k);
						out += got == null ? "null," : got.name + ",";
						out += to_string(b.v(k)) + ",";
						b.nothing(k);
						b.early(k);
						s += fi(k);
						out += fs("a") + b.sident(k);
						out += to_string(fh(x).v) + ";";
					}
					string kept = b.s(2);
					b.label = "changed";
					return out + to_string(s) + " " + to_string(b.n) + " " + kept + " " + b.s(2);
				}
				drive();
			)";
			all(script, "3.0,falsensmall,null,null,a!box07;5.0,falseysmall,null,one,a!box17;7.0,falseybox,n,2,a!box27;9.0,trueybox,n,3,a!box37;117 11 box changed",
			    "every kind a plain exit passes");
			auto e = make_for(which::vm);
			e->execute(script);
		});

		test("an_element_argument_binds_its_reference_alike_whatever_its_index", [this]() {
			// `f(xs[i])` and `f(xs[i + 1])` bind one element to a const T& or T& parameter: both take the plain frame, a store through the
			// parameter lands in the element, a removed element and an index out of range raise their texts, and an element the parameter's
			// type refuses binds by the general path's rule (a const T& converts it, a T& raises)
			const std::string script = R"JAI(
class Entry { int f = 0; int g = 0; }
array<Entry> XS = [];
int read(const Entry& e) { return e.f * 10 + e.g; }
void bump(Entry& e, int by) { e.f = e.f + by; }
int gone(array<Entry>& xs, const Entry& e) { xs.clear(); return e.f; }
int twice(int& x) { x = x * 2; return x; }
int num(const float& x) { return x > 1.5 ? 1 : 0; }
function drive(int n) -> string {
	XS = [Entry{1, 2}, Entry{3, 4}, Entry{5, 6}, Entry{7, 8}];
	int s = 0;
	for (int r = 0; r < n; ++r) {
		for (int i = 0; i + 1 < XS.size(); ++i) {
			s = s + read(XS[i]) + read(XS[i + 1]) + read(XS[(i + r) & 3]);
			bump(XS[i + 1], 1);
		}
	}
	string out = to_string(s) + "," + to_string(XS[3].f) + ",";
	array<int> ns = [1, 2, 3];
	for (int i = 0; i < 2; ++i) { out += to_string(twice(ns[i + 1])) + ","; }
	array<int> ints = [1, 2];
	out += to_string(num(ints[0 + 1])) + ",";
	try { out += to_string(gone(XS, XS[1 + 1])); } catch (err) { out += "gone:" + to_string(err) + ","; }
	XS = [Entry{1, 2}];
	try { out += to_string(read(XS[n + 1])); } catch (err) { out += "range:" + to_string(err) + ","; }
	var loose = [Entry{1, 1}, 7];
	try { out += to_string(read(loose[0 + 1])); } catch (err) { out += "loose:" + to_string(err); }
	return out + "," + to_string(ns[2]);
}
drive(4);)JAI";
			const std::string oracle = run(which::interp, script);
			check_eq(oracle, run(which::vm, script), "element arguments: vm");
			check_eq(oracle, run(which::vm_reference, script), "element arguments: vm-reference");
			check_true(oracle.find("gone:") != std::string::npos && oracle.find("range:") != std::string::npos && oracle.find("loose:") != std::string::npos,
			           "element arguments: the removed element, the index out of range and the refused element raise: " + oracle);
			auto e = make_for(which::vm);
			e->execute(script);
		});

		test("a_plain_exit_destroys_the_frames_values_last_declared_first", [this]() {
			// locals die last declared first and the parameters after them, a destructor that runs script (a recursion that grows the stack)
			// runs while the frame's slots below it still stand, and a frame without counted locals destroys only its parameters
			const std::string script = R"js(
				string log = "";
				int deep(int k) { if (k == 0) { return 0; } int r = deep(k - 1); return r + 1; }
				class D {
					string tag;
					D(string t) { tag = t; }
					~D() { log += tag; if (tag == "r") { log += "(" + to_string(deep(60)) + ")"; } }
				}
				class Box {
					int n = 1;
					int body(shared_ptr<D> p, int k) {
						shared_ptr<D> a = make_shared<D>("a");
						int mid = k + n;
						shared_ptr<D> b = make_shared<D>("b");
						string s = "s";
						shared_ptr<D> c = make_shared<D>(k > 1 ? "r" : "c");
						return mid + 1;
					}
					string names(shared_ptr<D> p) { shared_ptr<D> q = make_shared<D>("q"); return p.tag + q.tag; }
				}
				int fbody(int k, shared_ptr<D> p) {
					shared_ptr<D> a = make_shared<D>("x");
					float f = 1.5;
					shared_ptr<D> b = make_shared<D>("y");
					return k;
				}
				void drop(shared_ptr<D> p) { shared_ptr<D> z = make_shared<D>("z"); }
				function drive() -> string {
					shared_ptr<Box> box = make_shared<Box>();
					int s = 0;
					for (int k = 0; k < 3; ++k) {
						log += "[";
						s += box.body(make_shared<D>("p"), k);
						log += "|";
						s += fbody(k, make_shared<D>("w"));
						log += "|";
						drop(make_shared<D>("o"));
						log += "|" + box.names(make_shared<D>("m"));
						log += "]";
					}
					return log + " " + to_string(s);
				}
				drive();
			)js";
			all(script, "[cbap|yxw|zoqm|mq][cbap|yxw|zoqm|mq][r(60)bap|yxw|zoqm|mq] 12", "destructor order at a plain exit");
			auto e = make_for(which::vm);
			e->execute(script);
		});

		test("a_plain_exit_leaves_loops_tries_switches_and_boxed_slots_as_the_general_return_does", [this]() {
			// a return from inside a counted loop, a range-for or a try (the side state the frame opened), from a switch's case, from a frame
			// whose local a reference parameter boxed, and the reference returns and lifetime extension the plain exit leaves to the general one
			all(R"(
				void bump(int& r) { r += 1; }
				int boxes(int k) { int local = k; bump(local); bump(local); return local; }
				int in_for(int k) { for (int i = 0; i < 10; ++i) { if (i == k) { return i * 10; } } return -1; }
				int in_range(array<int> a, int k) { for (int v : a) { if (v == k) { return v; } } return -1; }
				string range_str(array<string> a) { for (string s : a) { if (s == "b") { return s; } } return "none"; }
				int in_try(int k) { try { if (k > 0) { return k; } throw "x"; } catch (e) { return -2; } }
				int in_switch(int k) { switch (k) { case 1: return 10; case 2: { string s = "t"; return 20 + s.size(); } default: return 30; } }
				int& first(array<int>& a) { return a[0]; }
				int value(int k) { return k * 3; }
				class Cell { int v = 4; int& ref() { return v; } int get() { return v; } }
				function drive() -> string {
					string out = "";
					array<int> arr = [5, 6, 7];
					array<string> strs = ["a", "b", "c"];
					Cell cell;
					for (int k = 0; k < 4; ++k) {
						out += to_string(boxes(k)) + to_string(in_for(k)) + to_string(in_range(arr, k + 4)) + range_str(strs) + to_string(in_try(k)) + to_string(in_switch(k)) + ",";
					}
					first(arr) = 9;
					const int& r = value(4);
					cell.ref() = 11;
					out += to_string(arr[0] + r) + " " + to_string(cell.get());
					return out;
				}
				drive();
			)", "20-1b-230,3105b110,4206b221,5307b330,21 11", "returns out of side state, switches and boxed frames");
		});

		test("a_plain_exit_runs_in_coroutines_lambdas_and_a_redefined_callee", [this]() {
			// a coroutine body's calls, a lambda's and a converted closure's frames (their environment given back at the exit), and a running
			// function a call inside it redefines (the frame keeps the body it entered)
			all(R"(
				int plus(int k) { int r = k + 1; return r; }
				class Acc { int n = 0; int add(int k) { n += k; return n; } string tag(int k) { return "t" + to_string(k); } }
				coroutine int gen(shared_ptr<Acc> a, int n) { for (int i = 0; i < n; ++i) { yield a.add(i) + plus(i); } }
				int flip(int x) { if (x == 3) { redeclare("int flip(int x) { return x * 100; }"); } return x; }
				function drive() -> string {
					shared_ptr<Acc> a = make_shared<Acc>();
					string out = "";
					for (int v : gen(a, 5)) { out += to_string(v) + a.tag(v) + ","; }
					function twice = [](int k) -> int { return k * 2; };
					int base = 5;
					function add_base = [base](int k) -> int { return k + base; };
					function<string(int)> named = [](int k) -> string { if (k > 1) { return "big"; } return "small"; };
					int s = 0;
					for (int k = 0; k < 6; ++k) { s += twice(k) + add_base(k) + flip(k); out += named(k); }
					return out + " " + to_string(s);
				}
				drive();
			)", "1t1,3t3,6t6,10t10,15t15,smallsmallbigbigbigbig 981", "coroutines, lambdas and a redefined callee");
		});

		test("a_name_versioned_mid_run_reaches_the_frames_pushed_after_it", [this]() {
			// a unit that declares a program variable another unit declared, while a run calls plan frames: the name has versions from then
			// on, so every frame sets its unit, and each unit's functions read their own unit's variable whichever unit's code called them
			const std::string first = R"(
				int base = 1;
				array<function<int(int)>> hooks = [];
				class Box { int n = 1; int via(shared_ptr<Box> me, int k) { return (base + k) * 10 + n; } }
				int fa(shared_ptr<Box> b, int k) { return (base + k) * 100 + b.via(b, k); }
				function drive() -> string {
					shared_ptr<Box> b = make_shared<Box>();
					string out = "";
					for (int k = 0; k < 2; ++k) { out += to_string(fa(b, k)) + ","; }
					redeclare("int base = 1000; int fb(int k) { return base + k; } hooks.push(fb);");
					for (int k = 0; k < 3; ++k) { out += to_string(fa(b, k)) + "/" + to_string(hooks[0](k)) + ","; }
					return out;
				}
				drive();
			)";
			all_steps({first, "to_string(hooks[0](5)) + to_string(fa(make_shared<Box>(), 0));"}, "111,221,111/1000,221/1001,331/1002,|1005111|", "a name versioned mid-run");
		});

		test("a_memory_cap_a_host_sets_mid_run_reaches_the_call_heads", [this]() {
			// the cap a host function arms while the run calls plan frames: the heads ask the memory trip from then on, and the run raises
			// the cap's text where every backend raises it
			auto run_capped = [](which w) {
				auto e = make_for(w);
				engine* raw = e.get();
				e->add_function("cap", [raw](int64_t bytes) { raw->memory_cap(static_cast<size_t>(bytes)); });
				try {
					return e->execute(R"(
						int leaf(int k) { return k + 1; }
						class Box { int n = 0; int add(shared_ptr<Box> me, int k) { n += leaf(k); return n; } }
						function drive() -> string {
							shared_ptr<Box> b = make_shared<Box>();
							array<string> grow = [];
							int s = 0;
							for (int i = 0; i < 50; ++i) { s += b.add(b, i); }
							cap(64 * 1024);
							try {
								for (int i = 0; i < 100000; ++i) { grow.push("abcdefghijklmnop" + to_string(i)); s += b.add(b, i) & 7; }
							} catch (e) { return "caught " + e; }
							return "never " + to_string(s);
						}
						drive();
					)").to_string();
				} catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
			};
			const std::string oracle = run_capped(which::interp);
			check_true(oracle.rfind("caught Script memory cap exceeded (65536 bytes)", 0) == 0, oracle);
			check_eq(oracle, run_capped(which::vm), "vm");
			check_eq(oracle, run_capped(which::vm_reference), "vm-reference");
		});

		test("an_auto_local_of_a_proven_type_that_is_no_class_value_keeps_the_plain_exit", [this]() {
			// autos the checker types as a scalar, a string, a handle or a container are no class-value locals, so their frames take the
			// plain exit; an auto of a class value stays one (its object's place among reflect::instances follows it out of the frame)
			const std::string script = R"(
				class Node { int v = 3; }
				class P { int a = 1; P(int k) { a = k; } }
				int scalars(shared_ptr<Node> x, int k) { switch (0) { default: { auto i = k + x.v; auto f = 0.5; auto t = "ab"; auto c = 'c'; auto b = k > 1; return i + t.size() + (b ? 1 : 0); } } }
				int holders(shared_ptr<Node> x, int k) { switch (0) { default: { auto h = x; auto a = [1, 2, k]; auto m = {"k": k}; return h.v + a.size() + m["k"]; } } }
				int value(shared_ptr<Node> x, int k) { switch (0) { default: { auto p = P(k); return p.a + x.v; } } }
				function drive() -> string {
					shared_ptr<Node> x = make_shared<Node>();
					int s = 0;
					for (int k = 0; k < 5; ++k) { s += scalars(x, k) + holders(x, k) + value(x, k); }
					return to_string(s);
				}
				drive();
			)";
			all(script, "103", "autos of proven types");
			auto e = make_for(which::vm);
			e->execute(script);
		});

		test("a_literal_constant_carries_its_engines_type_from_the_compile", [this]() {
			// the compiler stamps a chunk's int, float, bool and char literals with its engine's types (a lambda's body too), so CONST pushes
			// the constant's bits: every value and type reads as the push that stamped it at run time made it
			const std::string script = R"(
				enum Color { red, green }
				int five() { return 5; }
				float half() { return 0.5; }
				float widened() { return 2; }
				bool yes() { return true; }
				char cee() { return 'c'; }
				int def(int k = 7) { return k; }
				var any() { return 3; }
				Color col() { return Color::green; }
				function drive() -> string {
					function l = [](int k) -> int { return k + 2; };
					var got = [five(), half(), widened(), yes(), cee(), def(), any(), l(1), col(), 4, 1.5, false, 'z'];
					string out = "";
					for (var v : got) { out += to_string(v) + ":" + reflect::type_of(v) + ","; }
					var x = 9;
					x = x + 1;
					out += reflect::type_of(x) + to_string(x);
					return out;
				}
				drive();
			)";
			all(script, "5:int,0.5:float,2.0:float,true:bool,c:char,7:int,3:int,3:int,green:Color,4:int,1.5:float,false:bool,z:char,int10", "literal constants");
			auto e = make_for(which::vm);
			std::string manifests;
			e->disassembly_sink([&manifests](const std::string&, const std::string& manifest) { manifests += manifest; });
			e->execute("int seven() { return 7; } function l = [](int k) -> float { return 1.25; }; to_string(seven()) + to_string(l(0));");
			check_true(manifests.find("i:7 tag=int") != std::string::npos, "a function's int literal carries the engine's int: " + manifests);
			check_true(manifests.find("tag=float") != std::string::npos && manifests.find("tag=-") == std::string::npos, "a lambda's float literal carries the engine's float");
		});

		test("a_plain_exit_is_taken_by_workers_and_keeps_the_stack_trace", [this]() {
			// a parallel region's method plans leave through the plain exit on the workers, and a raise after many plain exits names the
			// frames that stand then
			all(R"(
				class P { int n = 0; int weigh(int k) { int r = k * 2 + n; return r; } bool big(int k) { return k > 40; } }
				array<P> pool = [];
				for (int i = 0; i < 8; ++i) { pool.push(P()); }
				void step(P& p) { for (int k = 0; k < 30; ++k) { p.n = (p.n + p.weigh(k) + 1) % 1009; if (p.big(p.n)) { p.n -= 3; } } }
				parallel_for (auto& p : pool) { step(p); }
				int sum = 0;
				for (auto& p : pool) { sum += p.n; }
				int inner(int k) { if (k == 7) { throw "seven"; } return k; }
				int outer(int k) { int s = 0; for (int i = 0; i <= k; ++i) { s += inner(i); } return s; }
				string caught = "";
				try { outer(9); } catch (e) { caught = e; }
				to_string(sum) + caught + to_string(outer(5));
			)", "2064seven15", "workers and a raise after plain exits");
			auto e = make_for(which::vm);
			try { e->execute("int a(int k) { return k + 1; } int b(int k) { int r = a(k); if (r > 5) { throw \"deep\"; } return r; } int c(int k) { return b(k) + b(k + 4); } c(1);"); } catch (const std::exception& ex) {
				const std::string text = ex.what();
				check_true(text.find("deep") != std::string::npos, text);
			}
		});

		test("a_value_lands_in_a_frame_slot_whatever_the_slot_held", [this]() {
			// a call's result lands in its temp at the return, a declaration's value and a field's copy in their slots, each through
			// frame_slot_set: two words where the slot owns nothing (the window's null, a scalar an earlier landing left), the assignment where
			// it holds a string, a class value or a handle, which dies there exactly once. The same when the statement raises between the
			// landing and its consumer's end, and in a coroutine's frame suspended between two landings
			all_steps({R"JAI(string LOG = "";
class Tok { int id = 0; Tok() {} Tok(int i) { id = i; } ~Tok() { LOG = LOG + "~" + to_string(id); } int val() { return id; } Tok operator*(int k) { return Tok(id * k); } }
class Gen {
	int c = 0; string label = "L"; shared_ptr<Tok> held = null;
	int next() { c = c + 7; return c; }
	float half() { c = c + 1; return c * 0.5; }
	string tag() { c = c + 1; return "t" + to_string(c); }
	Tok make() { c = c + 1; return Tok(c); }
	shared_ptr<Tok> share() { c = c + 1; return make_shared<Tok>(c); }
}
string kinds(Gen& g, int n) {
	string out = "";
	for (int i = 0; i < n; ++i) {
		int a = g.next() % 5;
		float f = g.half() * 2.0;
		string s = g.tag() + "x";
		int b = g.make().val() + 1;
		int c = g.share().val() * 2;
		int d = g.next() % 3;
		out += to_string(a) + "," + to_string(f) + "," + s + "," + to_string(b) + "," + to_string(c) + "," + to_string(d) + "[" + LOG + "];";
		LOG = "";
	}
	return out;
}
string declared(Gen& g, int n) {
	string out = "";
	for (int i = 0; i < n; ++i) {
		string s = g.tag();
		shared_ptr<Tok> p = g.share();
		var v = g.make();
		var w = g.next();
		out += s + to_string(p.val()) + to_string(v.val()) + to_string(w) + "[" + LOG + "];";
		LOG = "";
	}
	return out + "<" + LOG + ">";
}
string copied(Gen& g, int n) {
	string out = "";
	g.held = make_shared<Tok>(77);
	for (int i = 0; i < n; ++i) {
		int a = g.c % 7 + i;
		string s = g.label + "y";
		int h = g.held.val() + i;
		out += to_string(a) + s + to_string(h) + ";";
	}
	g.held = null;
	return out + "<" + LOG + ">";
}
int raised(Gen& g, int n) {
	int acc = 0;
	for (int i = 0; i < n; ++i) {
		try { acc |= g.make() * 10; } catch (e) { acc += 1; }
	}
	return acc;
}
coroutine var steps(Gen g, int n) {
	for (int i = 0; i < n; ++i) {
		int a = g.next() % 5;
		yield a;
		string s = g.tag() + "z";
		yield s;
		int b = g.make().val() + 1;
		yield b;
	}
	return "end";
}
Gen gen;
string text = kinds(gen, 3) + "|" + declared(gen, 2) + "|" + copied(gen, 2) + "|";
LOG = "";
int r = raised(gen, 3);
text += to_string(r) + "<" + LOG + ">|";
LOG = "";
var co = steps(gen, 2);
string seen = "";
while (!co.done()) { var v = co.next(); seen += to_string(v) + "," + LOG + ";"; LOG = ""; }
text + seen;)JAI"},
			          "2,8.0,t9x,11,22,0[~10~11];0,26.0,t27x,29,58,0[~28~29];3,44.0,t45x,47,94,0[~46~47];|t55565764[];t65666774[~57~56];<~67~66>|"
			          "4Ly77;5Ly78;<~67~66~77>|3<~75~750~76~760~77~770>|4,;t85z,;87,~86;3,;t94z,;96,~95;end,;|",
			          "landings over a null, a scalar, a string, a class value and a handle");
		});
	}
};

}

using call_path_tests = jai::foundry::tests::call_path_tests;
FOUNDRY_REGISTER(call_path_tests)
