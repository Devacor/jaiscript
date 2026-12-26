// A proven int, float or bool local that a loop and the code beside it share. Nothing a script or a host can observe changes: each case
// holds the interpreter, the vm, the vm without proofs, the vm-reference backend and the miss lever to one result, through the stack
// growing under a running loop, a raise, debug::locals and the uncaught error's dump, a coroutine's loop, a worker's and a reload.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/signals/signal.hpp>
#include <stdexcept>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class slot_cells_tests : public suite {
public:
	slot_cells_tests() : suite("Slot Cells") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	struct outcome { std::string text; };

	static std::shared_ptr<engine> make(backend a_which) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static outcome run(backend a_which, const std::string& a_defs, const std::string& a_call, uint32_t a_miss_every = 0, size_t a_workers = 0, uint64_t a_steps = 0) {
		auto e = make(a_which);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		if (a_workers != 0) { e->parallel_thread_count(a_workers); }
		if (a_steps != 0) { e->execution_step_budget(a_steps); }
		outcome result;
		try {
			e->execute(a_defs);
			result.text = e->execute(a_call).to_string();
			result.text += " | " + e->execute(a_call).to_string();   // the engine still runs after whatever the first call left
		} catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	// every backend gives the interpreter's result; the vm's run is returned for its counters
	outcome everywhere(const std::string& a_defs, const std::string& a_call, const std::string& a_expected, const std::string& a_what, size_t a_workers = 0, uint64_t a_steps = 0) {
		const std::string reference = run(backend::interpreter, a_defs, a_call, 0, a_workers, a_steps).text;
		check_answer(a_expected, reference, a_what + " (interpreter)");
		const outcome vm = run(backend::vm, a_defs, a_call, 0, a_workers, a_steps);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_defs, a_call, 0, a_workers, a_steps).text, a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_defs, a_call, 0, a_workers, a_steps).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 5u, 7u}) { check_eq(reference, run(backend::vm, a_defs, a_call, every, a_workers, a_steps).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
		return vm;
	}

	void forge_tests() override {
		test("locals_parameters_and_compiler_values_are_their_slots", [this]() {
			const std::string defs = R"JAI(
function sum_loop(int n) -> int { int acc = 0; float f = 0.5; bool odd = false; for (int i = 0; i < n; ++i) { int t = i * 3 + 1; acc = acc + t; f = f * 1.01 + 0.25; odd = !odd; if (odd) { acc = acc + 1; } } return acc + math::itrunc(f); }
function flags(bool a, bool b, int n) -> int { int c = 0; for (int i = 0; i < n; ++i) { if (a) { c = c + 1; } if (b) { c = c + 2; } if (a == b) { c = c + 5; } } return c; }
function straight(int a, int b) -> int { int t = a * 3 + b; int u = t * t - a; int v = (u ^ (u >> 3)) & 1023; int w = v * 7 + t - b; if (w > 500) { w = w - 250; } else { w = w + 17; } return (w * 13 + u) & 4095; }
function fib(int n) -> int { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
function nested(int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { float x = i * 0.5; for (int j = 0; j < 8; ++j) { s = s + x * j; } } return s; }
function pass_on(int n) -> int { int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + straight(i, i % 7); } return acc; }
)JAI";
			everywhere(defs, "to_string(sum_loop(300)) + \" \" + to_string(flags(true, false, 30)) + \" \" + to_string(flags(false, false, 9)) + \" \" + to_string(fib(16)) + \" \" + to_string(nested(40)) + \" \" + to_string(pass_on(200));",
			           "", "scalar locals, bool parameters a general call bound, frame programs");
		});

		test("the_stack_grows_under_a_running_region", [this]() {
			// a door call that recurses deep enough to move the value stack while the caller's block is parked on it: the block reads its
			// cells again where it resumes, the extension (a string local, a global) with them
			const std::string defs = R"JAI(
int G = 3;
function deep(int d) -> int { if (d == 0) { return 1; } return deep(d - 1) + 1; }
function grow_loop(int n) -> string { int acc = 0; float f = 1.0; bool b = true; string s = ""; for (int i = 0; i < n; ++i) { acc = acc + i + G; int r = deep(30 + i * 6); acc = acc + r; f = f + 0.5; b = !b; s += "x"; } return to_string(acc) + " " + to_string(f) + " " + to_string(b) + " " + to_string(s.size()); }
function deep_program(int n, int d) -> int { int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + deep(d + i); } return acc; }
)JAI";
			everywhere(defs, "grow_loop(20) + \" \" + to_string(deep_program(12, 100));", "", "a region parked under a call that grows the stack");
			// a host function the block calls in its own loop runs script that grows the stack: the block goes on in the same run, its cells'
			// base read again after the call
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = make(which);
				engine* raw = e.get();
				e->add_function("grow", [raw](int d) -> int { return static_cast<int>(raw->execute("deep(" + std::to_string(d) + ");").as_int()); });
				e->execute(defs);
				e->execute("function host_loop(int n) -> string { int acc = 0; float f = 0.25; bool b = false; for (int i = 0; i < n; ++i) { acc = acc + i; int r = grow(20 + i * 8); acc = acc + r; f = f + 1.5; b = !b; } return to_string(acc) + \" \" + to_string(f) + \" \" + to_string(b); }");
				const std::string got = e->execute("host_loop(16);").to_string();
				if (which == backend::interpreter) { expected = got; continue; }
				check_eq(expected, got, "a host call growing the stack inside a running block");
			}
		});

		test("a_raise_through_a_frame_with_a_live_extension", [this]() {
			// each loop is a block parked on a door call when the callee raises, its extension holding a global's value (frame_dies), a string
			// local (texts) or an element alias (aliases): caught by the caller (the frame dies with its block parked), caught around the loop in
			// the same frame (inside), and uncaught to the host
			const std::string defs = R"JAI(
int G = 0;
array<int> T = [1, 2, 3, 4, 5, 6, 7, 8];
function boom(int i) -> int { if (i == 5 || i > 20) { throw "boom " + to_string(i); } return i; }
function frame_dies(int n) -> int { int acc = 0; float f = 0.5; for (int i = 0; i < n; ++i) { acc = acc + i * 2; G = G + 1; f = f + 1.0; int r = boom(i); acc = acc + r; } return acc; }
function texts(int n) -> int { string s = "q"; int acc = 0; for (int i = 0; i < n; ++i) { s += "b"; acc = acc + i; int r = boom(i); acc = acc + r + G; } return acc + s.size(); }
function aliases(int n) -> int { int acc = 0; for (auto& v : T) { v = v + 1; acc = acc + v; int r = boom(acc); acc = acc + r; } return acc; }
function inside(int n) -> string { string s = ""; int acc = 0; try { for (int i = 0; i < n; ++i) { s += "a"; acc = acc + i; int r = boom(i * 3); acc = acc + r; G = G + 1; } } catch (e) { return "caught " + s + " " + to_string(acc) + " " + to_string(G); } return "done"; }
function outer(int n) -> string { string out = ""; try { out += to_string(frame_dies(n)); } catch (e) { out += "a" + to_string(G); } try { out += to_string(texts(n)); } catch (e) { out += " t" + to_string(G); } try { out += to_string(aliases(n)); } catch (e) { out += " r" + to_string(T[0]); } return out; }
)JAI";
			everywhere(defs, "outer(8) + \" \" + inside(9) + \" \" + to_string(T[0]) + \" \" + to_string(T[7]);", "", "a raise out of a door call under a live extension");
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_reference}) {
				auto e = make(which);
				e->execute(defs);
				for (const char* call : {"frame_dies(9);", "texts(9);", "aliases(9);"}) {
					std::string error;
					try { e->execute(call); } catch (const std::exception& ex) { error = ex.what(); }
					check(error.find("boom") != std::string::npos, std::string(call) + ": the raise reaches the host: " + error);
				}
				check_eq(std::string("1"), e->execute("to_string(T[1] - T[0]);").to_string(), "the engine runs on after an uncaught raise out of a live extension");
			}
		});

		test("debug_locals_inside_and_after_a_region", [this]() {
			const std::string defs = R"JAI(
class N { string seen = ""; void look(int v) { if (v == 4 || v == 7) { var m = debug::locals(1); seen = seen + to_string(m["a"]) + "/" + to_string(m["f"]) + "/" + to_string(m["b"]) + ";"; } } }
function run(int k) -> string { N h; int a = 0; float f = 0.25; bool b = false; for (int i = 0; i < k; ++i) { a = a + i * 2; f = f + 1.5; b = !b; h.look(i); } var after = debug::locals(0); return h.seen + " " + to_string(after["a"]) + " " + to_string(after["f"]) + " " + to_string(after["b"]); }
)JAI";
			everywhere(defs, "run(10);", "", "debug::locals(1) from a callee of the region and debug::locals(0) after it");
		});

		test("the_uncaught_errors_dump_reads_a_parked_regions_locals", [this]() {
			const char* source =
				"array<int> XS = [1];\n"
				"function fail(int v) -> int { if (v == 6) { return XS[v]; } return v; }\n"
				"function walk(int k) -> int { int acc = 0; float f = 0.5; bool b = true; for (int i = 0; i < k; ++i) { acc = acc + i * 3; f = f * 2.0; b = !b; acc = acc + fail(i); } return acc; }\n"
				"walk(10);\n";
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = make(which);
				std::string dumped;
				auto& dbg = e->debugger();
				dbg.set_on_uncaught_error([&](const std::string& message) { dumped = message + "\n" + dbg.dump(); });
				try { e->execute_file_source("walk.jai", source); } catch (const std::exception&) {}
				check(dumped.find("acc = ") != std::string::npos, "the dump lists the region's locals: " + dumped);
				if (which == backend::interpreter) { expected = dumped; } else { check_eq(expected, dumped, "the dump reads the region's locals as the interpreter's"); }
			}
		});

		test("a_coroutines_typed_loop_resumes_after_the_main_stack_grew", [this]() {
			// a coroutine body runs on its fiber's stack, whose frames run no cells: its typed loop is the general form's. The caller's loop is a
			// block parked on the call that resumes the fiber (its window in the stack the fiber's swaps out), and a deep raw call between the
			// resumes moves the main stack under it
			const std::string defs = R"JAI(
coroutine int gen(int n) { int acc = 0; float f = 1.0; for (int i = 0; i < n; ++i) { acc = acc + i * i; f = f * 1.5; yield acc + math::itrunc(f); } return -1; }
function deep(int d) -> int { if (d == 0) { return 0; } return deep(d - 1) + 1; }
function take(var c) -> int { return c.next(); }
function drive(int n) -> int { var c = gen(n); int total = 0; float w = 0.5; for (int i = 0; i < n; ++i) { int t = take(c); total = total + t; total = total + deep(20 + i * 10); w = w + 0.25; } return total + math::itrunc(w); }
)JAI";
			everywhere(defs, "to_string(drive(12));", "", "a coroutine's typed loop under a region whose stack grows between resumes");
		});

		test("a_workers_loop_reserves_on_its_own_stack", [this]() {
			const std::string defs = R"JAI(
array<int> OUT; OUT.resize(64);
function cell_work(int i) -> int { int acc = 0; float f = 0.5; bool b = false; for (int j = 0; j < 200; ++j) { acc = acc + (i * j) % 7; f = f + 0.125; b = !b; if (b) { acc = acc + 1; } } return acc + math::itrunc(f); }
function fill() -> int { parallel_for (int i = 0; i < 64; ++i) { int acc = 0; for (int j = 0; j < 100; ++j) { acc = acc + (i + j) % 5; } OUT[i] = acc + cell_work(i); } int s = 0; for (int i = 0; i < 64; ++i) { s = s + OUT[i]; } return s; }
)JAI";
			for (const size_t workers : {size_t(1), size_t(2), size_t(8)}) {
				everywhere(defs, "to_string(fill());", "", "a parallel_for body with cell loops on " + std::to_string(workers) + " workers", workers);
			}
		});

		test("a_reload_while_a_regions_frame_runs", [this]() {
			// a host call from inside the loop redefines the function the loop runs in and the one it calls: the running frame keeps its
			// chunk and its window, the next call takes the new definitions
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = make(which);
				engine* raw = e.get();
				int reloads = 0;
				e->add_function("reload_now", [raw, &reloads](int i) -> int {
					if (i == 3 && reloads == 0) {
						++reloads;
						raw->execute("function step(int v) -> int { return v * 100; } function run(int n) -> int { return -n; }");
					}
					return i;
				});
				e->execute("function step(int v) -> int { return v + 1; }\n"
				           "function run(int n) -> int { int acc = 0; float f = 0.5; for (int i = 0; i < n; ++i) { acc = acc + reload_now(i) + step(i); f = f + 1.0; } return acc + math::itrunc(f); }");
				const std::string first = e->execute("to_string(run(8));").to_string();
				const std::string second = e->execute("to_string(run(8));").to_string();
				check_eq(std::string("-8"), second, "the next call takes the reload");
				if (which == backend::interpreter) { expected = first; } else { check_eq(expected, first, "the running frame finishes on its own chunk as the interpreter's does"); }
			}
		});
		test("values_past_the_frame_and_proven_math_results_are_window_slots", [this]() {
			// a frame program's argument values and returned binary, and math::min / max / abs over operands of certain kinds, are pinned
			// compiler values: slots of the window, so their region reserves nothing above it
			const std::string defs = R"JAI(
function fibv(int n) -> int { if (n < 2) { return n; } return fibv(n - 2) + fibv(n - 1); }
function spread(int n) -> int { int acc = 0; for (int i = 0; i < n; ++i) { int v = i * 37 - 500; int c = math::max(-96, math::min(96, v)); acc = acc + math::abs(c); } return acc; }
function spreadf(int n) -> float { float acc = 0.0; float x = -3.0; for (int i = 0; i < n; ++i) { x = x + 0.37; float c = math::max(-1.5, math::min(1.5, x)); acc = acc + math::abs(c); } return acc; }
function loose(int n) -> string { var acc = 0; var lo = 2; for (int i = 0; i < n; ++i) { var v = i; if (i % 3 == 0) { v = i * 0.5; } acc = acc + math::min(v, lo); } return to_string(acc); }
)JAI";
			everywhere(defs, "to_string(fibv(15)) + \" \" + to_string(spread(200)) + \" \" + to_string(spreadf(200)) + \" \" + loose(40);", "", "values past the frame");
		});

		test("a_raw_entry_builds_each_bodys_own_window", [this]() {
			// one call depth takes raw frames of several bodies in turn (no declared local; declared int, float and bool locals; three
			// parameters; a global its program reads; an extension), each prepared on the record the last one left. A callee of each reads
			// its caller's frame, and a division by zero in the deepest frame of one whose window is its two parameters runs on the general
			// form: every parameter and declared local is in its slot
			const std::string defs = R"JAI(
int K = 7;
string LOG = "";
function peek(int who, int d) -> int {
	if (d != 2) { return d; }
	var m = debug::locals(1);
	if (who == 0) { LOG = LOG + to_string(m["a"]) + "/" + to_string(m["b"]) + "/" + to_string(m["t"]) + "/" + to_string(m["f"]) + "/" + to_string(m["odd"]) + ";"; }
	if (who == 1) { LOG = LOG + to_string(m["a"]) + "/" + to_string(m["w"]) + "/" + to_string(m["up"]) + "/" + to_string(m["step"]) + ";"; }
	if (who == 2) { LOG = LOG + to_string(m["n"]) + "/" + to_string(m["t"]) + "/" + to_string(m["f"]) + ";"; }
	return d;
}
function plain(int n) -> int { if (n < 1) { return 0; } return plain(n - 1) + n; }
function decl(int a, int b) -> int { if (a < 1) { return b; } int t = a * 3 + b; float f = t * 0.5; bool odd = (t & 1) == 1; int seen = peek(0, a); return decl(a - 1, t) + seen; }
function three(int a, float w, bool up) -> float { if (a < 1) { return w; } float step = -0.5; if (up) { step = 0.25; } int seen = peek(1, a); return three(a - 1, w + step, up) + step; }
function reads(int n) -> int { if (n < 1) { return 0; } int t = n + K; float f = t * 0.5; int seen = peek(2, n); return reads(n - 1) + math::itrunc(f); }
function flips(int a, float w, bool up) -> float { if (a < 1) { return w; } float step = -0.5; if (up) { step = 0.25; } bool flip = !up; float next = w + step; return flips(a - 1, next, flip) + step; }
function sink(int n, int d) -> int { if (n < 1) { return 1000 / d; } sink(n - 1, d); return n; }
function sunk(int d) -> string { try { return to_string(sink(4, d)); } catch (e) { return "caught " + e.message; } }
function mix(int n) -> string { int acc = 0; float fl = 0.0; for (int i = 0; i < n; ++i) { acc = acc + plain(i % 5) + decl(i % 4, i) + reads(i % 3); fl = fl + three(i % 6, 1.5, (i & 1) == 0) + flips(i % 4, 0.5, (i & 1) == 1); acc = acc + decl(2, plain(3)); } return to_string(acc) + " " + to_string(fl) + " " + LOG; }
)JAI";
			everywhere(defs, "mix(24) + \" \" + sunk(0) + \" \" + sunk(4);", "", "raw frames of several bodies on one record");
		});

		test("a_raw_frames_declared_locals_carry_their_headers", [this]() {
			// debug::locals settles every parked block, so the frame that called it goes on in the general form, whose loop enters as a block only
			// over slots that carry their declared headers: a raw-entered frame's loop enters as a generally entered one's does
			const std::string defs = R"JAI(
string LOG = "";
function peek(int who, int d) -> int {
	if (d != 2) { return d; }
	var m = debug::locals(1);
	if (who == 0) { LOG = LOG + to_string(m["a"]) + "/" + to_string(m["b"]) + "/" + to_string(m["t"]) + ";"; }
	if (who == 1) { LOG = LOG + to_string(m["a"]) + "/" + to_string(m["w"]) + ";"; }
	if (who == 2) { LOG = LOG + to_string(m["n"]) + "/" + to_string(m["t"]) + ";"; }
	return d;
}
function work(int a, int b) -> int { if (a < 1) { return b; } int t = a * 3 + b; int seen = peek(0, a); int s = seen; for (int i = 0; i < 6; ++i) { s = s + t + i; } int below = work(a - 1, t % 100); return below + s; }
)JAI";
			// (a site's first call fills its cache through the door: work(1, 1) makes it, so the calls after it enter raw)
			everywhere(defs, "work(1, 1); to_string(work(2, 5)) + LOG;", "", "the settled frame entered by the general call");
			everywhere(defs, "work(1, 1); to_string(work(3, 5)) + LOG;", "", "the settled frame entered raw");
		});

		test("a_raw_recursion_grows_the_stack_under_its_own_windows", [this]() {
			// each level's window (two parameters, three declared locals) is pushed at the stack's top: the growth moves every window below
			// it, and each level reads its own locals again after the levels above it return
			const std::string defs = R"JAI(
function climb(int n, int carry) -> int { if (n < 1) { return carry; } int t = n * 5 + carry % 7; float f = t * 0.25; bool even = (t & 1) == 0; int above = climb(n - 1, t); int kept = t + math::itrunc(f); if (even) { kept = kept + 1; } return (above + kept) % 1000003; }
function climbs(int n) -> int { int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + climb(20 + i * 28, i); } return acc; }
)JAI";
			everywhere(defs, "to_string(climbs(6));", "", "a raw recursion deep enough to move the value stack");
		});

		test("a_raise_and_a_coroutine_under_raw_frames", [this]() {
			// a throw from the deepest of a chain of raw frames, caught below them (their windows leave unreleased or released, as general code ran
			// in each or not), and a coroutine made and resumed by a callee of a raw frame
			const std::string defs = R"JAI(
coroutine int gen(int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + i * i; yield acc; } return -1; }
function pull(int n) -> int { var c = gen(n); int total = 0; for (int i = 0; i < n; ++i) { total = total + c.next(); } return total; }
function boom(int v) -> int { if (v % 7 == 3) { throw "boom " + to_string(v); } return v; }
function chain(int n, int seed) -> int { if (n < 1) { int r = boom(seed); return r; } int t = seed * 3 + n; float f = t * 0.5; int below = chain(n - 1, t % 50); return below + math::itrunc(f); }
function made(int n, int seed) -> int { if (n < 1) { int r = pull(seed % 6 + 2); return r; } int t = seed + n; float f = t * 0.5; int below = made(n - 1, t); return below + math::itrunc(f); }
function guarded(int n, int seed) -> int { try { return chain(n, seed); } catch (e) { return -1; } }
function drive(int n) -> string { int acc = 0; int caught = 0; for (int i = 0; i < n; ++i) { int g = guarded(i % 9, i); if (g < 0) { caught = caught + 1; } else { acc = acc + g; } acc = acc + made(i % 5, i); } return to_string(acc) + " " + to_string(caught); }
)JAI";
			everywhere(defs, "drive(40);", "", "a raise through raw frames and a coroutine under one");
		});

		test("a_raise_ends_a_host_entered_frame_with_a_live_extension", [this]() {
			// a frame the host enters (a sort's comparator through its session's door, a function value the host calls, a signal's receiver, the
			// program's own block scope) holds an extension (a string local, a global) with its block parked on a call when the raise comes: a
			// script throw, a failed operation, a host function's exception. The run ends there, and the next entry finds the stack as it left it
			const std::string defs = R"JAI(
int G = 0;
array<int> XS = [1];
function boom(int i) -> int { if (i > 9) { throw "boom " + to_string(i); } return i; }
function fail(int i) -> int { if (i > 9) { return XS[i]; } return i; }
function by_throw(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; int r = boom(i); acc = acc + r; } return a < b; }
function by_error(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; int r = fail(i); acc = acc + r; } return a < b; }
function sorted(function cmp) -> string { array<int> xs = [5, 3, 4, 1, 9, 2, 8]; string out = "sorted"; try { xs.sort(cmp); } catch (e) { out = "caught"; } xs.sort((a, b) => a < b); return out + to_string(G) + ":" + to_string(xs[0]) + to_string(xs[6]); }
function inner_sort(int i) -> int { array<int> ys = [4, 9, 2, 7]; ys.sort(by_throw); return ys[0] + i; }
function nests(int a, int b) -> bool { int acc = 0; string s = ""; for (int i = 0; i < 3; ++i) { s += "n"; acc = acc + i; G = G + 1; acc = acc + inner_sort(i); } return a < b; }
function holds(int a, int b) -> bool { int acc = 0; string s = ""; for (int i = 0; i < 3; ++i) { s += "h"; G = G + 1; try { acc = acc + inner_sort(i); } catch (e) { acc = acc + 100; } } return a + acc % 2 < b; }
)JAI";
			everywhere(defs, "sorted(by_throw) + \" \" + sorted(by_error) + \" \" + sorted(nests) + \" \" + sorted(holds) + \" \" + sorted((a, b) => a > b);", "", "a comparator's raise under its live extension");
			for (const char* raising : {"boom(i)", "fail(i)"}) {
				const std::string program = std::string("{ int acc = 0; string s = \"\"; for (int i = 0; i < 20; ++i) { s += \"p\"; acc = acc + i; G = G + 1; acc = acc + ") + raising + "; } }";
				std::string reference;
				for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
					auto e = make(which);
					e->execute(defs);
					std::string got = "returned";
					try { e->execute(program); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					got += " | " + e->execute("to_string(G) + sorted((a, b) => a > b);").to_string();
					if (which == backend::interpreter) { reference = got; check(got.rfind("throw:", 0) == 0, "the program's raise reaches the host: " + got); }
					else { check_eq(reference, got, std::string("a raise out of the program's own block through ") + raising); }
				}
			}
			struct foreign_error { int code; };
			const std::string hosted = R"JAI(
function by_host(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; int r = host_throws(i); acc = acc + r; } return a < b; }
function by_foreign(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; int r = host_throws_foreign(i); acc = acc + r; } return a < b; }
function by_value(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; acc = acc + host_takes_value(i); } return a < b; }
function receives(int v) -> void { int acc = 0; string s = "r"; for (int i = 0; i < v; ++i) { s += "c"; acc = acc + i; G = G + 1; acc = acc + boom(i); } G = G + acc; }
)JAI";
			auto with_hosts = [&](backend a_which) {
				auto e = make(a_which);
				e->add_function("host_throws", [](int a_i) -> int { if (a_i > 9) { throw std::runtime_error("host " + std::to_string(a_i)); } return a_i; });
				e->add_function("host_throws_foreign", [](int a_i) -> int { if (a_i > 9) { throw foreign_error{a_i}; } return a_i; });
				e->add_function("host_takes_value", [](const script_value& a_value) -> int { if (a_value.as_int() > 9) { throw std::runtime_error("host value"); } return 0; });
				e->execute(defs);
				e->execute(hosted);
				return e;
			};
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = with_hosts(which);
				std::string got;
				auto note = [&got](const std::string& a_text) { got += a_text + " | "; };
				auto script = [&](const std::string& a_code) { try { note(e->execute(a_code).to_string()); } catch (const std::exception& ex) { note(std::string("throw:") + ex.what()); } };
				script("sorted(by_host);");
				script("sorted(by_value);");
				script("array<int> zs = [5, 9, 3]; zs.sort(by_host);");
				script("to_string(G) + sorted((a, b) => a > b);");
				// the host calls the function value itself: its frame is the run's entry
				for (const char* name : {"by_throw", "by_error", "by_host"}) {
					try {
						auto result = e->get_variable(name).as_function()({e->make_value(int64_t{9}), e->make_value(int64_t{8})});
						note(result ? result.value().to_string() : "error:" + e->format_error(result));
					} catch (const std::exception& ex) { note(std::string("throw:") + ex.what()); }
					script("to_string(G) + sorted((a, b) => a > b);");
				}
				signal_emitter<void(int)> sig;
				sig.script_engine(e.get());
				sig.parameter_names({"v"});
				auto receiver = sig.connect("receiver", e->get_variable("receives"));
				for (const int v : {4, 30, 6}) {
					try { sig.emit(v); note("emitted"); } catch (const std::exception& ex) { note(std::string("throw:") + ex.what()); }
					script("to_string(G);");
				}
				if (which == backend::interpreter) { expected = got; } else { check_eq(expected, got, "host-entered frames that raise under a live extension"); }
			}
			check(expected.find("throw:") != std::string::npos && expected.find("emitted") != std::string::npos, "the raises reached the host: " + expected);
			// a host exception that is no std::exception passes every frame and every entry as it was thrown, and leaves no call state
			// behind for the host's next call of a function value
			expected.clear();
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = with_hosts(which);
				std::string got;
				auto note = [&got](const std::string& a_text) { got += a_text + " | "; };
				try { e->execute("array<int> fs = [5, 9, 3]; fs.sort(by_foreign);"); note("returned"); } catch (const foreign_error& error) { note("foreign " + std::to_string(error.code)); } catch (const std::exception& ex) { note(std::string("throw:") + ex.what()); }
				note(e->execute("to_string(G) + sorted((a, b) => a > b);").to_string());
				try { (void)e->get_variable("by_foreign").as_function()({e->make_value(int64_t{9}), e->make_value(int64_t{8})}); note("returned"); } catch (const foreign_error& error) { note("foreign " + std::to_string(error.code)); } catch (const std::exception& ex) { note(std::string("throw:") + ex.what()); }
				note(e->execute("to_string(G) + sorted((a, b) => a > b);").to_string());
				if (which == backend::interpreter) { expected = got; } else { check_eq(expected, got, "a foreign exception through host-entered frames under a live extension"); }
			}
			check(expected.find("foreign 10") != std::string::npos, "the foreign exception reached the host as it was thrown: " + expected);
		});

		test("a_limit_unwinds_a_host_entered_frame_with_a_live_extension", [this]() {
			// the step budget and the memory cap trip in a callee of a comparator whose block is parked on the call: the terminal error passes
			// every frame and every entry on its way to the host, the catchable one is caught by the sort's caller
			const std::string defs = R"JAI(
int G = 0;
function spin(int i) -> int { if (i > 2) { while (true) { } } return i; }
function hoard(int i) -> int { if (i > 2) { array<string> kept = []; while (true) { kept.push("0123456789abcdef0123456789abcdef"); } } return i; }
function by_spin(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; acc = acc + spin(i); } return a < b; }
function by_hoard(int a, int b) -> bool { int acc = 0; string s = "q"; for (int i = 0; i < a + b; ++i) { s += "b"; acc = acc + i; G = G + 1; acc = acc + hoard(i); } return a < b; }
function sorted(function cmp) -> string { array<int> xs = [5, 3, 4, 1, 9, 2, 8]; string out = "sorted"; try { xs.sort(cmp); } catch (e) { out = "caught"; } xs.sort((a, b) => a < b); return out + to_string(G) + ":" + to_string(xs[0]) + to_string(xs[6]); }
)JAI";
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = make(which);
				e->execute(defs);
				std::string got;
				auto script = [&](const std::string& a_code) { try { got += e->execute(a_code).to_string() + " | "; } catch (const std::exception& ex) { got += std::string("throw:") + ex.what() + " | "; } };
				e->execution_step_budget(3);
				script("sorted(by_spin);");
				e->execution_step_budget(0);
				script("to_string(G) + sorted((a, b) => a > b);");
				e->memory_cap(256 * 1024);
				script("sorted(by_hoard);");
				e->memory_cap(0);
				script("to_string(G) + sorted((a, b) => a > b);");
				if (which == backend::interpreter) { expected = got; } else { check_eq(expected, got, "a limit tripping under a comparator's live extension"); }
			}
			check(expected.find("execution budget") != std::string::npos && expected.find("caught") != std::string::npos, "the budget ended one sort and the cap's raise was caught: " + expected);
		});

		test("a_statement_the_block_parks_for_binds_its_slot_local_by_reference", [this]() {
			// the statement (a call among the arguments, a temp, a method call, a kept reference result) binds a local the block holds in its
			// slot to a T& parameter, which leaves the local's box in the slot: the block does not resume over it. The step budget ends a
			// run whose cells read the box as the local, which loops on in endless()
			const std::string defs = R"JAI(
class C0 { var m1 = 6; }
class D0 { var m = 1; D0(int a) { m = a; } ~D0() { m = 0; } }
class K { string out = ""; void m(int& r) { out += to_string(r) + " "; } }
string OUT = "";
function f(C0 o, int& r) -> void { OUT += to_string(r) + " "; }
function fa(auto o, int& r) -> void { int k = r; OUT += to_string(k) + " "; }
function fr(int& r, C0 o) -> void { r = r + 10; OUT += to_string(r) + " "; }
function fd(D0 d, int& r) -> void { OUT += to_string(r + d.m) + " "; }
function fv(array<int> a, int& r) -> void { a.push(r); OUT += to_string(a[2]) + " "; }
function ff(C0 o, float& r) -> void { OUT += to_string(r) + " "; }
function fk(C0 o, int& r) -> void { int k = r; OUT += to_string(k) + " "; }
function keep(C0 o, int& r) -> int& { return r; }
function note(int v) -> void { OUT += to_string(v) + " "; }
function arith() -> string { OUT = ""; int c = 0; while ((56560 % (c + 7)) <= c) { c = c + 1; f(C0(c), c); } return OUT + to_string(c); }
function arith_and() -> string { OUT = ""; int c = 0; while (((56560 % (c + 7)) <= c) && c < 7) { c = c + 1; f(C0(c), c); } return OUT + to_string(c); }
function endless() -> string { OUT = ""; int c = 0; while ((56560 % (c + 7)) <= c) { c = c + 1; fk(C0(c), c); } return OUT + to_string(c); }
function by_auto() -> string { OUT = ""; int c = 0; while ((56560 % (c + 7)) <= c) { c = c + 1; fa(C0(c), c); } return OUT + to_string(c); }
function by_method() -> string { K k; int c = 0; while ((56560 % (c + 7)) <= c) { c = c + 1; k.m(c); } return k.out + to_string(c); }
function by_param(int c) -> string { OUT = ""; while (c * 3 + 1 < 8) { c = c + 1; f(C0(c), c); } return OUT + to_string(c); }
function declared() -> string { OUT = ""; int c = 0; while (c < 2) { c = c + 1; int d = c * 2; f(C0(d), d); } return OUT + to_string(c); }
function declared_array() -> string { OUT = ""; int c = 0; while (c < 2) { c = c + 1; int d = c * 2; fv([d, 1], d); } return OUT + to_string(c); }
function do_while() -> string { OUT = ""; int c = 0; do { c = c + 1; fd(D0(c), c); } while ((56560 % (c + 7)) <= c); return OUT + to_string(c); }
function counted() -> string { OUT = ""; for (int c = 0; c * 3 + 1 < 8; c = c + 1) { f(C0(c), c); } return OUT; }
function written() -> string { OUT = ""; int c = 0; while (c * 3 + 1 < 80) { c = c + 1; fr(c, C0(c)); } return OUT + to_string(c); }
function floats() -> string { OUT = ""; float c = 0.0; while (c * 3.0 + 1.0 < 8.0) { c = c + 1.0; ff(C0(1), c); } return OUT + to_string(c); }
function kept() -> string { OUT = ""; int c = 0; while (c * 3 + 1 < 8) { c = c + 1; int& k = keep(C0(c), c); note(k); } return OUT + to_string(c); }
)JAI";
			const std::pair<const char*, const char*> cases[] = {
				{"arith();", "1 2 2"}, {"arith_and();", "1 2 2"}, {"endless();", "1 2 2"}, {"by_auto();", "1 2 2"}, {"by_method();", "1 2 2"},
				{"by_param(0);", "1 2 3 3"}, {"declared();", "2 4 2"}, {"declared_array();", "2 4 2"}, {"do_while();", "2 4 2"},
				{"counted();", "0 1 2 "}, {"written();", "11 22 33 33"}, {"floats();", "1.0 2.0 3.0 3.0"}, {"kept();", "1 2 3 3"},
			};
			for (const auto& [call, expected] : cases) {
				everywhere(defs, call, std::string(expected) + " | " + expected, call, 0, 64);
			}
		});
	}
};

}

using slot_cells_tests = jai::foundry::tests::slot_cells_tests;
FOUNDRY_REGISTER(slot_cells_tests)
