// A raw call's caller holds what it read before the call: environment values in its cells, the callee its site's plan names, the
// leaves it inlined. A raw-entered callee that runs general code (a call through its door, to script or to the host) can change each of
// them, so the caller reads them again when the callee returns; and the globals the caller wrote reach their bindings before the call,
// whether it stays raw or not. Every shape runs the same on the interpreter, the vm and the vm-reference backend, with type proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class raw_epoch_tests : public suite {
public:
	raw_epoch_tests() : suite("Raw Call Epoch") {}

	enum class which { interp, vm, vm_reference };
	using setup_fn = std::function<void(engine&)>;

	static std::string run(which w, bool proofs, const std::string& script, const setup_fn& setup = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (!proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (setup) { setup(*e); }
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label, const setup_fn& setup = {}) {
		check_eq(expected, run(which::interp, true, script, setup), label + ": interpreter");
		check_eq(expected, run(which::vm, true, script, setup), label + ": vm");
		check_eq(expected, run(which::vm_reference, true, script, setup), label + ": vm-reference");
		check_eq(expected, run(which::interp, false, script, setup), label + ": interpreter, no proofs");
		check_eq(expected, run(which::vm, false, script, setup), label + ": vm, no proofs");
	}

	void forge_tests() override {
		test("a_global_a_raw_callees_callee_writes_is_read_again_by_the_raw_caller", [this]() {
			all(R"(
				int G = 0;
				void bump(int x) { switch (x) { default: G = G + x; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(i); s += i; } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(4); t += G; } return t; }
				run(5);
			)", "120", "an int global");
			all(R"(
				float F = 0.5;
				bool B = false;
				void bump(int x) { switch (x) { default: F = F + x * 0.25; B = !B; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(i); s += i; } return s; }
				function run(int n) -> float { float t = 0.0; for (int k = 0; k < n; ++k) { t = t + work(3); t = t + F; if (B) { t = t + 100.0; } } return t; }
				run(5);
			)", "328.75", "a float and a bool global");
		});

		test("a_record_a_raw_frame_left_after_general_code_enters_as_a_fresh_one", [this]() {
			// fib(7)'s door call runs general code under every raw frame above it: those return through the general landing, and the lean frames
			// after them reuse their records; an overflow in a frame program's lean lane leaves to the block loop, which raises it
			all(R"(
				int G = 0;
				void note(int n) { switch (n) { default: G = G + n; } }
				int fib(int n) { if (n < 2) { return n; } if (n == 7) { note(n); } return fib(n - 2) + fib(n - 1); }
				int big(int n) { if (n < 1) { return 9223372036854775800; } return big(n - 1) + 1; }
				int low(int n) { if (n < 1) { return -9223372036854775800; } return low(n - 1) - 1; }
				function run() -> string {
					int t = 0;
					for (int k = 0; k < 3; ++k) { t += fib(12); }
					string out = to_string(t + G);
					try { out += " " + to_string(big(5)); out += " " + to_string(big(10)); } catch (e) { out += " " + e; }
					try { out += " " + to_string(low(5)); out += " " + to_string(low(10)); } catch (e) { out += " " + e; }
					return out;
				}
				run();
			)", "600 9223372036854775805 Integer overflow in '+' -9223372036854775805 Integer overflow in '-'", "records reused around general code");
		});

		test("a_raw_calls_computed_arguments_run_ahead_of_its_probe", [this]() {
			// the probe stands after the arguments it takes: an overflow among them leaves to the general form at the probe, which raises it
			all(R"(
				int g(int n) { if (n < 2) { return n; } return g(n - 1) + 1; }
				int h(int n, int k) { if (n < 1) { return 0; } return g(n * k) + h(n - 1, k); }
				function run() -> string {
					string out = to_string(h(6, 3));
					try { out += " " + to_string(h(3, 4611686018427387904)); } catch (e) { out += " " + e; }
					int s = 0;
					for (int i = 0; i < 5; ++i) { s += g(i * 2 + 1); }
					return out + " " + to_string(s);
				}
				run();
			)", "63 Integer overflow in '*' 25", "computed arguments ahead of the probe");
		});

		test("the_raw_caller_reads_again_whatever_its_own_shape_and_the_callees", [this]() {
			// the call after the callee's loop, a callee that is one call, a caller that is no frame program, a raw chain two deep
			all(R"(
				int G = 0;
				void bump(int x) { switch (x) { default: G = G + x; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } bump(n); return s; }
				int once(int n) { bump(n); return n + 1; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(3); t += G; t += once(k); t += G; } return t; }
				run(5);
			)", "150", "a call after the loop, a callee of one call");
			all(R"(
				int G = 0;
				void bump(int x) { switch (x) { default: G = G + x; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(i); s += i; } return s; }
				function run(int n, string tag) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(4); t += G; } return t + tag.size(); }
				run(5, "");
			)", "120", "a caller with a string parameter");
			all(R"(
				int G = 0;
				void bump(int x) { switch (x) { default: G = G + x; } }
				int inner(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(i); s += i; } return s; }
				int middle(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += inner(i); } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += middle(4); t += G; } return t; }
				run(5);
			)", "80", "a raw chain two deep");
			all(R"(
				int G = 0;
				array<int> LOG = [];
				void note(array<int>& log, int x) { log.push(x); G = log.size(); }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { note(LOG, i); s += i; s += i * 2; s += 1; } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(4); t += G; } return t; }
				run(5);
			)", "170", "a callee's call that binds a reference");
		});

		test("a_raw_callee_redeclared_by_its_own_callee_is_the_new_function_at_the_next_call", [this]() {
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("redeclare", [raw](const std::string& a_source) { raw->execute(a_source); });
			};
			all(R"(
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { swap(i); s += i; } return s; }
				void swap(int x) { switch (x) { default: if (x == 2) { redeclare("int work(int n) { return n * 1000; }"); } } }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(k); } return t; }
				run(6);
			)", "9004", "the raw callee's name", setup);
		});

		test("an_inlined_leaf_a_raw_callees_callee_redefines_is_called_as_redefined", [this]() {
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("redeclare", [raw](const std::string& a_source) { raw->execute(a_source); });
			};
			all(R"(
				int leaf(int x) { return x + 1; }
				void redefine(int x) { switch (x) { default: if (x == 3) { redeclare("int leaf(int x) { return x * 1000; }"); } } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { redefine(n); s += i; } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += leaf(k); t += work(k); t += leaf(k); } return t; }
				run(6);
			)", "21036", "an inlined leaf", setup);
		});

		test("a_host_function_at_a_raw_callees_door_that_writes_a_global", [this]() {
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("poke", [raw](script_int x) -> script_int {
					raw->execute("G = G + " + std::to_string(x) + ";");
					return x;
				});
			};
			all(R"(
				int G = 0;
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += poke(i); } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(4); t += G; } return t; }
				run(5);
			)", "120", "a host callee", setup);
		});

		test("what_a_raw_caller_reads_through_its_bindings_stays_right", [this]() {
			// a string global, a container the callee's callee replaces or empties, a var global that changes kind
			all(R"(
				string S = "a";
				void grow(int x) { switch (x) { default: S = S + "bc"; } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { grow(i); s += i; } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += work(2); if (S == "abcbc") { t += 1000; } if (S < "abcbcbcbcb") { t += 1; } } return t; }
				run(5);
			)", "1007", "a string global");
			all(R"(
				array<int> A = [1, 2, 3, 4, 5, 6, 7, 8];
				array<int> build(int x) { array<int> fresh = []; for (int j = 0; j < 8; ++j) { fresh.push(x * 100 + j); } return fresh; }
				void swap_out(int x) { switch (x) { default: A = build(x); } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { swap_out(n); s += i; } return s; }
				function run(int n) -> int { int t = 0; for (int k = 0; k < n; ++k) { t += A[k]; t += work(k); t += A[k]; } return t; }
				run(6);
			)", "2553", "a replaced array");
			all(R"(
				array<int> A = [1, 2, 3, 4, 5, 6, 7, 8];
				void empty_out(int x) { switch (x) { default: if (x == 3) { A = []; } } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { empty_out(n); s += i; } return s; }
				function run(int n) -> string { int t = 0; string out = "ok"; try { for (int k = 0; k < n; ++k) { t += A[k]; t += work(k); t += A[k]; } } catch (e) { out = e; } return to_string(t) + " " + out; }
				run(6);
			)", "20 Array index 3 out of bounds for array of size 0", "an emptied array");
			all(R"(
				var G = 1;
				void flip(int x) { switch (x) { default: if (x == 2) { G = 2.5; } } }
				int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { flip(n); s += i; } return s; }
				function run(int n) -> string { string out = ""; for (int k = 0; k < n; ++k) { int w = work(k); out += to_string(G + w) + " "; } return out; }
				run(5);
			)", "1 1 3.5 5.5 8.5 ", "a var global that changes kind");
		});

		test("a_global_the_block_wrote_reaches_its_binding_before_a_raw_call_whatever_the_call_becomes", [this]() {
			// a loop that is no frame program (a try, a string parameter, a caller's try around the function grafted into it) passes its
			// parameter on as a slot, so the raw entry declines to the door: the door's landing reads every global again
			all(R"(
				int G = 0;
				int rec(int a, int d) { if (d > 0) { return rec(a, d - 1) + 1; } return a; }
				function run(int n, int d) -> string {
					int acc = 0;
					try { for (int i = 0; i < n; ++i) { G = G + 1; if (rec(i, d) == 1) { acc += 1; } } } catch (e) { acc = -1; }
					return to_string(acc) + " " + to_string(G);
				}
				run(3, 0) + " " + run(3, 1);
			)", "1 3 1 6", "a loop inside a try");
			all(R"(
				int G = 0;
				float F = 0.5;
				int rec(int a, int d) { if (d > 0) { return rec(a, d - 1) + 1; } return a; }
				function run(int n, int d, string tag) -> int { int acc = 0; for (int i = 0; i < n; ++i) { G = G + 1; F = F + 1.0; acc += rec(i, d); G = G + 10; F = F * 2.0; } return acc + tag.size(); }
				to_string(run(4, 2, "")) + " " + to_string(G) + " " + to_string(F);
			)", "14 44 38.0", "an int and a float global, a caller with a string parameter");
			all(R"(
				int G = 0;
				int rec(int a, int d) { if (d > 0) { return rec(a, d - 1) + 1; } return a; }
				int run(int n, int d) { int acc = 0; int i = 0; while (i < n) { G = G + 1; acc += rec(i, d); i += 1; } return acc; }
				function outer(int n, int d) -> string { int r = 0; try { r = run(n, d); } catch (e) { r = -7; } return to_string(r) + " " + to_string(G); }
				outer(3, 0);
			)", "3 3", "a while loop called inside its caller's try");
			// a raw callee, or a raw callee's raw callee, that reads the global the caller wrote
			all(R"(
				int G = 0;
				var V = 0;
				int peek(int a) { for (int k = 0; k < 1; ++k) { return G + a; } return 0; }
				int peekv(int a) { for (int k = 0; k < 1; ++k) { return V + a; } return 0; }
				int chain(int a) { int s = 0; for (int k = 0; k < 2; ++k) { s += k; } return s + peek(a); }
				function run(int n) -> string { int acc = 0; for (int i = 0; i < n; ++i) { G = G + 1; V = V + 2; acc += peek(0); acc += peekv(0) * 100; acc += chain(0) * 10000; } return to_string(acc) + " " + to_string(G) + " " + to_string(V); }
				run(3);
			)", "91206 3 6", "raw readers of an int and a var global");
			// a raw callee that raises at the third pass, caught outside the loop: the global holds every store made before the raise
			all(R"(
				int G = 0;
				int boom(int a, int d) { if (d > 0) { return boom(a, d - 1) + 1; } if (a == 2) { return 9223372036854775807 + a; } return a; }
				function run(int n, int d) -> string {
					int acc = 0;
					try { for (int i = 0; i < n; ++i) { G = G + 1; acc += boom(i, d); G = G + 10; } } catch (e) { acc = acc * 1000 + 999; }
					return to_string(acc) + " " + to_string(G);
				}
				run(5, 0) + " " + run(5, 1);
			)", "1999 23 3999 46", "a raise inside the raw callee");
			all(R"(
				var V = 0;
				int rec(int a, int d) { if (d > 0) { return rec(a, d - 1) + 1; } return a; }
				int boom(int a, int d) { if (d > 0) { return boom(a, d - 1) + 1; } if (a == 2) { return 9223372036854775807 + a; } return a; }
				int peekv(int a) { for (int k = 0; k < 1; ++k) { return V + a; } return 0; }
				int chainv(int a) { int s = 0; for (int k = 0; k < 2; ++k) { s += k; } return s + peekv(a); }
				function run(int n, int d) -> string { int acc = 0; try { for (int i = 0; i < n; ++i) { V = V + 1; acc += rec(i, d); acc += chainv(0) * 100; acc += boom(i, d) * 10000; V = V + 10; } } catch (e) { acc = acc + 7; } return to_string(acc) + " " + to_string(V); }
				run(5, 0);
			)", "13910 23", "a var global: a declined leaf, a raw chain to a reader, a raise");
			// the globals written by a leaf the loop calls (grafted into the loop), not by the loop body
			all(R"(
				int G2 = 0;
				float GF = 0.5;
				void setg(int a) { G2 = a; GF = GF + 0.25; }
				int rec(int a, int d) { if (d > 0) { return rec(a, d - 1) + 1; } return a; }
				int drive(int n) {
					int acc = 0;
					try { for (int i = 0; i < n; ++i) { setg(i); if (rec(i, 1) == 1) { acc += 1; } } } catch (e) { acc = acc - 1000; }
					return acc;
				}
				to_string(drive(6)) + " " + to_string(G2) + " " + to_string(GF);
			)", "1 5 2.0", "an int and a float global a grafted leaf writes inside a try");
		});
	}
};

}

using raw_epoch_tests = jai::foundry::tests::raw_epoch_tests;
FOUNDRY_REGISTER(raw_epoch_tests)
