// A statement in a typed loop that runs code of its own (a call, a handler, a debugger stop) between scalar statements: what reads the
// frame's slots there (a handler, debug::locals, the debugger, another entry) sees the current values. Every case holds the interpreter, the
// vm, the vm without proofs, the vm-reference backend and the miss lever to one result.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class boundary_footprint_tests : public suite {
public:
	boundary_footprint_tests() : suite("Boundary Footprint") {}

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

	static outcome run(backend a_which, const std::string& a_defs, const std::string& a_call, uint32_t a_miss_every = 0) {
		auto e = make(a_which);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try {
			e->execute(a_defs);
			result.text = e->execute(a_call).to_string();
		} catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	// every backend gives the interpreter's result, which is `expected`
	void everywhere(const std::string& a_defs, const std::string& a_call, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_defs, a_call).text;
		check_answer(a_expected, reference, a_what + " (interpreter)");
		const outcome vm = run(backend::vm, a_defs, a_call);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_defs, a_call).text, a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_defs, a_call).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 5u, 7u}) { check_eq(reference, run(backend::vm, a_defs, a_call, every).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	void forge_tests() override {
		// A*'s neighbour loop in small: the push call is a boundary statement naming nc, next and base, the loop's d, nx and ny it never names
		static constexpr const char* k_neighbours = R"JAI(
class H { int sum = 0; void push(int p, int c) { sum = (sum * 7 + p * 3 + c) % 1000003; } bool alive(int q, int n) { return q < n; } }
class G {
	int w = 7;
	int dist(int a, int b) { return math::abs(a - b) + w; }
	int run(int n) {
		array<int> cost(64, -1);
		array<int> dx = [0, 0, -1, 1];
		H h;
		int total = 0;
		int q = 0;
		while (h.alive(q, n)) {
			int base = q % 50;
			int nc = q + 1;
			for (int d = 0; d < 4; ++d) {
				int nx = base + dx[d];
				int ny = nx * 2 - d;
				int next = (ny + 64) % 64;
				if (cost[next] < 0 || nc < cost[next]) {
					cost[next] = nc;
					h.push(nc + dist(next, base), next);
				}
				total = (total + nx * 3 + ny + d) % 1000003;
			}
			q = q + 1;
		}
		return total * 1000 + h.sum % 1000;
	}
}
G g;
)JAI";

		test("a_call_with_a_call_in_it_inside_two_loops", [this]() {
			everywhere(R"JAI(
class H { int sum = 0; void push(int p, int c) { sum = (sum * 7 + p * 3 + c) % 1000003; } bool alive(int q, int n) { return q < n; } }
int dist(int a, int b) { return math::abs(a - b) + 7; }
int run(int n) {
	array<int> cost(64, -1);
	array<int> dx = [0, 0, -1, 1];
	H h;
	int total = 0;
	int q = 0;
	while (h.alive(q, n)) {
		int base = q % 50;
		int nc = q + 1;
		for (int d = 0; d < 4; ++d) {
			int nx = base + dx[d];
			int ny = nx * 2 - d;
			int next = (ny + 64) % 64;
			if (cost[next] < 0 || nc < cost[next]) {
				cost[next] = nc;
				h.push(nc + dist(next, base), next);
			}
			total = (total + nx * 3 + ny + d) % 1000003;
		}
		q = q + 1;
	}
	return total * 1000 + h.sum % 1000;
}
)JAI", "to_string(run(200));", "", "the neighbour loop in a free function");
		});

		test("a_boundary_keeps_the_cells_its_statement_does_not_name", [this]() {
			everywhere(k_neighbours, "to_string(g.run(200));", "", "the neighbour loop");
		});

		test("a_reentry_in_the_same_call_takes_its_call_stable_arrays_as_they_stand", [this]() {
			everywhere(k_neighbours, "to_string(g.run(200));", "", "the neighbour loop");
			// a container written between entries (reassigned, passed to a callee that may replace it, declared in the outer loop) walks again
			const std::string moved = R"JAI(
class K { bool alive(int q, int n) { return q < n; } }
function refill(array<int>& a, int k) -> int { a = [k, k + 1, k + 2, k + 3]; return 0; }
function reassigned(int n) -> int { K h; array<int> t = [1, 2, 3, 4]; int s = 0; int q = 0; while (h.alive(q, n)) { if (q % 3 == 0) { t = [q, q, q, q]; } for (int i = 0; i < 4; ++i) { s = (s + t[i] * (i + 1)) % 100003; } q = q + 1; } return s; }
function passed(int n) -> int { K h; array<int> t = [1, 2, 3, 4]; int s = 0; int q = 0; while (h.alive(q, n)) { if (q % 3 == 0) { refill(t, q); } for (int i = 0; i < 4; ++i) { s = (s + t[i] * (i + 1)) % 100003; } q = q + 1; } return s; }
function inner_declared(int n) -> int { K h; int s = 0; int q = 0; while (h.alive(q, n)) { array<int> t = [q, q + 1, q + 2, q + 3]; for (int i = 0; i < 4; ++i) { s = (s + t[i] * (i + 1)) % 100003; } q = q + 1; } return s; }
function stable(int n) -> int { K h; array<int> t = [1, 2, 3, 4]; int s = 0; int q = 0; while (h.alive(q, n)) { for (int i = 0; i < 4; ++i) { s = (s + t[i] * (i + q)) % 100003; } q = q + 1; } return s; }
)JAI";
			for (const char* call : {"to_string(reassigned(40));", "to_string(passed(40));", "to_string(inner_declared(40));"}) {
				everywhere(moved, call, "", call);
			}
			everywhere(moved, "to_string(stable(40));", "", "the same loop over an array nothing writes");
		});

		test("a_raise_out_of_a_boundary_statement_hands_the_handler_the_kept_cells", [this]() {
			const std::string defs = R"JAI(
class N { int n = 0; void note(int v) { if (v == 13) { throw "boom"; } n = n + v; } }
function run(int k) -> string {
	N h; int a = 0; int b = 0; int c = 5;
	try { for (int i = 0; i < k; ++i) { a = a + i; b = b + 2 * i; c = c * 3 % 101; h.note(i); } }
	catch (e) { return "caught " + to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(h.n); }
	return "done " + to_string(a) + " " + to_string(b) + " " + to_string(c);
}
)JAI";
			everywhere(defs, "run(100);", "", "a raise in the callee, caught around the loop");
			const std::string seen = run(backend::vm, defs, "run(100);").text;
			check(seen.rfind("caught 91 182 ", 0) == 0, "the handler sees a and b as the loop last wrote them: " + seen);
		});

		test("debug_locals_from_a_boundary_callee_reads_the_callers_current_locals", [this]() {
			const std::string defs = R"JAI(
class N { string seen = ""; void look(int v) { if (v == 5 || v == 9) { var m = debug::locals(1); seen = seen + to_string(m["a"]) + "/" + to_string(m["b"]) + ";"; } } }
function run(int k) -> string { N h; int a = 0; int b = 0; for (int i = 0; i < k; ++i) { a = a + i; b = b + 3; h.look(i); } return h.seen + " " + to_string(a) + " " + to_string(b); }
)JAI";
			everywhere(defs, "run(12);", "15/18;45/30; 66 36", "debug::locals(1) inside the boundary's callee");
		});

		test("a_callee_writes_what_the_statement_passes_it_and_the_resume_reads_it_back", [this]() {
			const std::string defs = R"JAI(
class N { void bump(int& x) { x = x + 100; } }
function by_reference(int k) -> int { N h; int a = 0; int b = 0; for (int i = 0; i < k; ++i) { a = a + i; h.bump(a); b = (b + a * 3) % 100003; } return a * 100000 + b; }
function through_alias(int k) -> int { N h; int a = 0; int& r = a; int b = 0; for (int i = 0; i < k; ++i) { a = a + i; h.bump(r); b = (b + a * 3) % 100003; } return a * 100000 + b; }
class M { map<string, int> m = {}; void put(int v) { m["k"] = v; } }
function declared_in_statement(int k) -> int { M h; int s = 0; for (int i = 0; i < k; ++i) { s = s + i; int t = i * 2; h.put(t); s = s + t; } return s; }
)JAI";
			everywhere(defs, "to_string(by_reference(30));", "", "a T& parameter bound to the statement's argument");
			everywhere(defs, "to_string(through_alias(30));", "", "a T& parameter bound through a reference declared before the loop");
			everywhere(defs, "to_string(declared_in_statement(30));", "", "a local the loop declares beside the statement");
		});

		test("a_debugger_stopped_in_a_boundary_callee_reads_and_writes_the_callers_current_locals", [this]() {
			// the boundary's callee arms a session and stops on its next line while the loop's block is parked with s and v kept: the caller's
			// locals are their current values, and values written into them at the stop are the ones the loop goes on with
			const std::string program =
				"class Sink {\n"
				"  int n = 0;\n"
				"  void put(int x) {\n"
				"    if (x == 15) { arm(); }\n"
				"    n = n + x;\n"
				"  }\n"
				"}\n"
				"function run(int k) -> int { Sink h; int s = 0; int v = 0; for (int i = 0; i < k; ++i) { v = i * 3; s = s + v; h.put(i * 3); s = s + 1; } return s * 1000 + v + h.n; }\n"
				"run(9);\n";
			auto stopped = [&program](backend w, bool write) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string stops;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += std::to_string(s.line) + ":";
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
				e->add_function("arm", [d, raw]() { d->set_breakpoints("<script>", {5}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			for (const bool write : {false, true}) {
				const std::string label = write ? " (values written at the stop)" : " (values read at the stop)";
				const std::string oracle = stopped(backend::interpreter, write);
				check(oracle.find("5: i=5 s=50 v=15;") != std::string::npos, "the interpreter stops with the caller's current locals" + label + ": " + oracle);
				check_eq(oracle, stopped(backend::vm, write), "vm" + label);
				check_eq(oracle, stopped(backend::vm_reference, write), "vm-reference" + label);
			}
		});

		test("a_resume_that_misses_hands_the_general_form_the_kept_cells", [this]() {
			// the statement's callee gives a var global the block reads another kind: the resume misses on it, and the general form goes on
			// past the statement over the slots, the kept a among them
			const std::string defs = R"JAI(
var g = 1;
class W { void set(int i) { if (i == 7) { g = 2.5; } } }
function run(int k) -> string { W w; int a = 0; float b = 0.0; for (int i = 0; i < k; ++i) { a = a + i; b = b + g; w.set(i); a = a + 2; } return to_string(a) + " " + to_string(b); }
)JAI";
			everywhere(defs, "run(12);", "90 18.0", "a resume whose landing check misses");
		});

		test("a_logpoint_inside_a_boundary_reads_the_parked_frames_current_locals", [this]() {
			// a callee in the boundary's first statement arms a session with a logpoint on its second statement's line: the message is evaluated
			// with no stop, in the parked frame, whose kept s must be its current value
			const std::string program =
				"class Sink {\n"
				"  int n = 0;\n"
				"  void put(int x) { if (x == 15) { arm(); } n = n + x; }\n"
				"  void log(int x) { if (x == 16) { arm(); } n = n + 1; }\n"
				"}\n"
				"function run(int k) -> int { Sink h; int s = 0; int v = 0; for (int i = 0; i < k; ++i) { v = i * 3; s = s + v; int t = (i * 7 + 3) % 11; int u = (t * t + i) % 13; int w = (u * 5 + t) % 17;\n"
				"  h.put(i * 3);\n"
				"  h.log(i * 3);\n"
				"  s = s + 1 + t + u + w; } return s * 1000 + v + h.n; }\n"
				"run(9);\n";
			auto logged = [&program](backend w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string out;
				dbg.set_on_output([&out](const std::string& text) { out += text; });
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				e->add_function("arm", [d, raw]() {
					jai::debug::breakpoint bp; bp.line = 8; bp.log_message = "s={s} v={v}";
					d->set_source_breakpoints("<script>", std::vector<jai::debug::breakpoint>{bp});
					d->set_enabled(true);
					raw->execute("0;");
				});
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + out;
			};
			const std::string oracle = logged(backend::interpreter);
			check(oracle.find(" s=") != std::string::npos && oracle.find("v=15") != std::string::npos, "the interpreter's logpoint fired in the parked frame: " + oracle);
			check_eq(oracle, logged(backend::vm), "vm");
			check_eq(oracle, logged(backend::vm_reference), "vm-reference");
		});

		test("an_exit_leaves_the_locals_out_of_scope_at_its_target_in_their_slots", [this]() {
			// the inner loop's body locals end with it and are their slots: its exit writes nothing, and an exit into the body (a return that
			// reads them), the loop's counter and locals of a sibling loop sharing their slots read what the general form would
			const std::string defs = R"JAI(
class K { bool alive(int q, int n) { return q < n; } }
function scoped(int n) -> int { K h; int total = 0; int q = 0; while (h.alive(q, n)) { for (int d = 0; d < 4; ++d) { int a = q * 3 + d; int b = a * a % 17; total = (total + a + b) % 100003; } int c = q * 2; total = total + c; q = q + 1; } return total; }
function early(int n) -> int { K h; int q = 0; int r = 0; while (h.alive(q, n)) { for (int d = 0; d < 8; ++d) { int a = q * 5 + d; if (a % 7 == 6 && q > 3) { return a * 1000 + d; } r = r + a; } q = q + 1; } return r; }
function siblings(int n) -> int { K h; int q = 0; int s = 0; while (h.alive(q, n)) { for (int d = 0; d < 3; ++d) { int a = d * q; s = s + a; } for (int e = 0; e < 3; ++e) { int b = e + q; s = s + b * 2; } q = q + 1; } return s; }
)JAI";
			everywhere(defs, "to_string(scoped(30));", "", "the inner loop's locals out of scope after it");
			everywhere(defs, "to_string(early(30));", "", "an exit into the body that reads its locals");
			everywhere(defs, "to_string(siblings(30));", "", "sibling loops sharing their locals' slots");
		});

		test("a_receiver_field_the_block_reads_is_read_again_after_a_statement_that_writes_it", [this]() {
			// w and h2 are fields of the method's receiver the block holds in cells; the boundary's callee writes w through a global handle
			// every fourth iteration and the resume reads it again, as the next entry does
			const std::string defs = R"JAI(
class F { int w = 3; int h2 = 5; int run(int n) { P p; int s = 0; for (int i = 0; i < n; ++i) { s = (s + w * i + h2) % 100003; p.put(i * 2); s = s + w; } return s; } }
shared_ptr<F> GF = make_shared<F>();
function bump() -> int { GF.w = GF.w + 1; return 0; }
class P { int n = 0; void put(int x) { if (x % 8 == 6) { bump(); } n = n + x; } }
)JAI";
			everywhere(defs, "to_string(GF.run(40));", "", "a receiver field written by the statement's callee");
		});

		test("a_loops_update_compiled_after_its_last_boundary_statement_is_read_back", [this]() {
			// k < xs.size() keeps the loop compare-headed: ++k is general code right after the last statement, inside its boundary, and
			// writes k, which that statement never names as a write: the resume reads k back (Gator Quest's gen_warrens)
			const std::string defs = R"JAI(
function boom() -> int { return 0; }
class S { int n = 0; void add(int x) { if (x == -1) { boom(); } n = n + x; } }
function run(int m) -> string { array<int> xs = [1, 2, 3, 4, 5]; S s; int t = 0; for (int r = 0; r < m; ++r) { for (int k = 0; k < xs.size(); ++k) { t = t + xs[k] * 2; s.add(xs[k] * 3); } } return to_string(t) + " " + to_string(s.n); }
)JAI";
			everywhere(defs, "run(4);", "120 180", "a compare-headed loop whose update follows a boundary");
		});
	}
};

}

using boundary_footprint_tests = jai::foundry::tests::boundary_footprint_tests;
FOUNDRY_REGISTER(boundary_footprint_tests)
