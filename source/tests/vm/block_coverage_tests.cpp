// Constructs a loop's block runs whole instead of leaving the loop general or refusing its entry: a compound whose operand the checker
// left unclassed on a target declared float or another type; a string constant stored into a string array. Every case holds the interpreter, the vm, the vm without proofs and the
// vm-reference backend to one result, and the vm again under the miss lever where the build has it; the vm's counters say the loop ran
// as a block without a miss.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class block_coverage_tests : public suite {
public:
	block_coverage_tests() : suite("Block Coverage") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	struct outcome { std::string text; };

	static outcome run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); } catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	// every backend gives the interpreter's result, which is `expected`; with `block`, the vm runs the loop as a block and never misses
	void block_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script).text;
		check_eq(a_expected, reference, a_what + " (interpreter)");
		const outcome vm = run(backend::vm, a_script);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script).text, a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	// the listing of every chunk the engine compiles for a script, through the disassembly sink (the script runs on the vm)
	void forge_tests() override {
		// the checker cannot class a `var` table's element, a `var` local, an untyped function's result or a member read through an `auto&`
		// alias: the int row speculated for such an operand failed its guard at every run and pinned the cell int, which a float target's
		// slot refused at every entry
		static constexpr const char* k_unclassed = R"JAI(
var FLAT = [1.5, 2.25, 0.5, 3.0];
class P { float x = 0.0; int n = 0; }
array<P> PS = [];
for (int i = 0; i < 4; ++i) { P p; p.x = 0.75 * i; p.n = i; PS.push(p); }
function scaled_sum(var& t, int n) -> float { float s = 0.5; for (int i = 0; i < n; ++i) { s += t[i % 4] * 2.0; } return s; }
function compounds(var& t, int n) -> float { float s = 100.0; for (int i = 0; i < n; ++i) { s -= t[i % 4] * 0.5; s *= t[i % 4] + 0.0; s /= t[(i + 1) % 4] * 1.0; } return s; }
function var_sum(var& t, int n) -> float { float s = 0.5; for (int i = 0; i < n; ++i) { var v = t[i % 4]; s += v; } return s; }
function untyped(int i) { return FLAT[i % 4]; }
function call_sum(int n) -> float { float s = 0.5; for (int i = 0; i < n; ++i) { s += untyped(i); } return s; }
function alias_sum(array<P>& ps, int n) -> float { float s = 0.25; for (int i = 0; i < n; ++i) { auto& e = ps[i % 4]; s += e.x; } return s; }
function mixed_sum(var& t, int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s += t[i % 4] * 1.0; s += i; } return s; }
)JAI";
		test("an_unclassed_binary_added_to_a_declared_float_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(scaled_sum(FLAT, 40));", "145.5", "s += t[i] * 2.0 on a float");
		});
		test("unclassed_binaries_in_every_compound_on_a_declared_float_run_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(compounds(FLAT, 12));", "83.4375", "-=, *=, /= on a float");
		});
		test("a_var_local_added_to_a_declared_float_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(var_sum(FLAT, 40));", "73.0", "s += v on a float");
		});
		test("an_untyped_result_added_to_a_declared_float_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(call_sum(40));", "73.0", "s += f(i) on a float");
		});
		test("an_aliased_member_added_to_a_declared_float_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(alias_sum(PS, 40));", "45.25", "s += e.x through an auto& alias");
		});
		test("an_unclassed_and_an_int_operand_on_a_declared_float_run_in_the_block", [this]() {
			block_everywhere(std::string(k_unclassed) + "to_string(mixed_sum(FLAT, 8));", "42.5", "an unclassed and an int operand on a float");
		});
		// a string constant into an array<string>'s element: the block stores the constant's handle where the general store does (a field's
		// table, a reference parameter's), every other buffer kind and every compound keeps the general store with its texts
		static constexpr const char* k_text_stores = R"JAI(
class Canvas {
public:
	array<int> px = [1, 2, 3, 4, 5, 6];
	array<string> glyph = ["a", "b", "c", "d", "e", "f"];
	void clear(int color) {
		for (int i = 0; i < px.size(); ++i) { px[i] = color; }
		for (int i = 0; i < glyph.size(); ++i) { glyph[i] = ""; }
	}
}
function stamp(array<string>& g, int n) { for (int i = 0; i < n; ++i) { g[i % g.size()] = "ab"; } }
function held() -> string { array<string> g = ["x", "y", "z"]; string& r = g[1]; for (int i = 0; i < 3; ++i) { g[i] = "w"; } return r + to_string(g); }
function into_ints(var& a) -> string { try { for (int i = 0; i < a.size(); ++i) { a[i] = "x"; } } catch (e) { return "caught|" + e; } return "no raise"; }
function into_var(var& t) { for (int i = 0; i < t.size(); ++i) { t[i] = "v"; } }
function past_end(array<string>& g) -> string { try { for (int i = 0; i < 9; ++i) { g[i] = "e"; } } catch (e) { return "caught|" + e + "|" + to_string(g); } return "no raise"; }
function appended(array<string>& g) { for (int i = 0; i < g.size(); ++i) { g[i] += "!"; } }
array<string> G = ["p", "q", "r"];
array<int> INTS = [1, 2];
var MIXED = ["m", 1, 2.5];
array<array<string>> ROWS = [["a", "b"], ["c", "d", "e"]];
)JAI";
		test("a_string_constant_stored_into_a_fields_string_array_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_text_stores) + "Canvas c; c.clear(7); to_string(c.glyph) + to_string(c.px);", "[\"\", \"\", \"\", \"\", \"\", \"\"][7, 7, 7, 7, 7, 7]", "glyph[i] = \"\" on a field");
		});
		test("a_string_constant_stored_through_a_reference_parameter_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_text_stores) + "stamp(G, 7); to_string(G);", "[\"ab\", \"ab\", \"ab\"]", "g[i] = \"ab\" through a reference parameter");
		});
		test("a_string_constant_store_shows_through_an_element_reference_held_across_the_loop", [this]() {
			block_everywhere(std::string(k_text_stores) + "held();", "w[\"w\", \"w\", \"w\"]", "an element reference read after the stores");
		});
		test("a_string_constant_store_off_the_string_row_keeps_the_general_store", [this]() {
			block_everywhere(std::string(k_text_stores) + "into_ints(INTS) + \"|\" + to_string(INTS);", run(backend::interpreter, std::string(k_text_stores) + "into_ints(INTS) + \"|\" + to_string(INTS);").text, "into an int array");
			block_everywhere(std::string(k_text_stores) + "into_var(MIXED); to_string(MIXED);", "[\"v\", \"v\", \"v\"]", "into a var array");
			block_everywhere(std::string(k_text_stores) + "past_end(G);", run(backend::interpreter, std::string(k_text_stores) + "past_end(G);").text, "past the end");
			block_everywhere(std::string(k_text_stores) + "appended(G); to_string(G);", "[\"p!\", \"q!\", \"r!\"]", "a compound append");
		});
		test("a_string_constant_store_in_a_parallel_worker_keeps_the_general_result", [this]() {
			block_everywhere(std::string(k_text_stores) + "parallel_for (auto& row : ROWS) { for (int i = 0; i < row.size(); ++i) { row[i] = \"z\"; } } to_string(ROWS);",
				"[[\"z\", \"z\"], [\"z\", \"z\", \"z\"]]", "stores inside parallel_for");
		});
		// a program-scope value pushed in a loop (GLOOM's compositor: `parts.push(HALFG)`): the push reads the binding where the general push does
		static constexpr const char* k_env_pushes = R"JAI(
string HALF = "^";
int COUNT = 3;
float SCALE = 0.5;
var MIXED_VALUE = "m";
array<string> PAL = ["<a>", "<b>", "<c>"];
array<int> REF_SOURCE = [11, 12];
var& HELD = REF_SOURCE[1];
function glyphs(int n) -> string { array<string> parts = []; for (int i = 0; i < n; ++i) { if ((i & 1) == 0) { parts.push(HALF); } else { int k = i % 3; parts.push(PAL[k]); } parts.push(" "); } return parts.join(""); }
function counts(int n) -> string { array<int> a = []; array<float> b = []; for (int i = 0; i < n; ++i) { a.push(COUNT); b.push(SCALE); b.push(COUNT); } return to_string(a) + to_string(b); }
function relabel(int i) -> int { if (i == 3) { HALF = "#"; } return i; }
function changing(int n) -> string { array<string> parts = []; for (int i = 0; i < n; ++i) { int k = relabel(i); parts.push(HALF); } return parts.join(""); }
function written(int n) -> string { array<int> a = []; for (int i = 0; i < n; ++i) { COUNT += 1; a.push(COUNT); } return to_string(a); }
function referenced(int n) -> string { array<int> a = []; for (int i = 0; i < n; ++i) { a.push(HELD); } return to_string(a); }
function mismatched(int n) -> string { array<int> a = []; try { for (int i = 0; i < n; ++i) { a.push(MIXED_VALUE); } } catch (e) { return "caught|" + e; } return to_string(a); }
)JAI";
		test("a_program_scope_value_pushed_in_a_loop_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_env_pushes) + "glyphs(6);", "^ <b> ^ <a> ^ <c> ", "a program string pushed into a local string array");
			block_everywhere(std::string(k_env_pushes) + "counts(3);", "[3, 3, 3][0.5, 3.0, 0.5, 3.0, 0.5, 3.0]", "a program int and float pushed into typed arrays");
		});
		test("a_pushed_program_scope_value_is_the_binding_at_each_push", [this]() {
			block_everywhere(std::string(k_env_pushes) + "changing(6);", "^^^###", "a callee rebinding the pushed name");
			block_everywhere(std::string(k_env_pushes) + "written(4);", "[4, 5, 6, 7]", "a pushed name the body writes");
			block_everywhere(std::string(k_env_pushes) + "referenced(3);", "[12, 12, 12]", "a pushed name bound to an element reference");
			const std::string mismatch = std::string(k_env_pushes) + "mismatched(3);";
			block_everywhere(mismatch, run(backend::interpreter, mismatch).text, "a pushed value the buffer does not take");
		});
		test("a_pushed_program_scope_value_in_a_parallel_worker_keeps_the_general_result", [this]() {
			block_everywhere(std::string(k_env_pushes) + "array<array<string>> rows = [[], [], []]; parallel_for (auto& row : rows) { for (int i = 0; i < 4; ++i) { row.push(HALF); } } to_string(rows);",
				"[[\"^\", \"^\", \"^\", \"^\"], [\"^\", \"^\", \"^\", \"^\"], [\"^\", \"^\", \"^\", \"^\"]]", "pushes inside parallel_for");
		});
		test("a_pushed_program_scope_string_meets_the_memory_cap_where_the_general_push_does", [this]() {
			const std::string script = std::string(k_env_pushes) + R"JAI(
string LONG = "0123456789012345678901234567890123456789012345678901234567890123456789";
function grow(array<string>& g, int n) { for (int i = 0; i < n; ++i) { g.push(LONG); } }
function capped(int n) -> string { array<string> g = []; try { grow(g, n); } catch (e) { return "caught|" + e + "|" + to_string(g.size() > 100); } return "no cap"; }
capped(200000);)JAI";
			auto capped = [&](backend a_which) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				e->memory_cap(65536);
				stdlib::register_all(*e);
				try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
			};
			const std::string reference = capped(backend::interpreter);
			check(reference.rfind("caught|", 0) == 0, "the pushes reach the cap: " + reference);
			check_eq(reference, capped(backend::vm), "the cap over a pushing loop (vm)");
			check_eq(reference, capped(backend::vm_no_proofs), "the cap over a pushing loop (vm, no proofs)");
			check_eq(reference, capped(backend::vm_reference), "the cap over a pushing loop (vm-reference)");
		});
		test("a_miss_at_the_back_edge_after_a_compound_pair_resumes_at_the_back_edge", [this]() {
			// `x += a[i]` as a loop's last statement is a pair whose miss re-runs from the read; the back edge after it is the loop's own, so a
			// miss there (a spent poll, an overflow of the step, the lever) resumes at the general back edge, never at that read again
			const std::string script = R"JAI(
var TT = [1, 2, 4, 8, 16];
var TF = [0.5, 1.25, 2.0];
var TS = ["a", "bc"];
function ints(int n) -> int { var x = 0; for (int i = 0; i < n; ++i) { x += TT[i % 5]; } return x; }
function floats(int n) -> float { var x = 0.0; for (int i = 0; i < n; ++i) { x += TF[i % 3]; } return x; }
function texts(int n) -> string { var s = ""; for (int i = 0; i < n; ++i) { s += TS[i % 2]; } return s; }
function others(int n) -> string { var x = 100; var y = 1; for (int i = 0; i < n; ++i) { x -= TT[i % 5]; y *= TT[i % 2]; } return to_string(x) + "," + to_string(y); }
function overflowing(int start) -> string { try { var x = start; for (int i = 0; i < 6; ++i) { x += TT[i % 5]; } return to_string(x); } catch (e) { return "caught|" + e; } }
to_string(ints(9)) + "|" + to_string(floats(7)) + "|" + texts(5) + "|" + others(6) + "|" + overflowing(9223372036854775790) + "|" + overflowing(9223372036854775806);)JAI";
			const std::string reference = run(backend::interpreter, script).text;
			const outcome vm = run(backend::vm, script);
			check_eq(reference, vm.text, "compound pairs at the loop's end (vm)");
			check_eq(reference, run(backend::vm_no_proofs, script).text, "compound pairs at the loop's end (vm, no proofs)");
			check_eq(reference, run(backend::vm_reference, script).text, "compound pairs at the loop's end (vm-reference)");
			if (engine::miss_injection_available()) {
				for (uint32_t every = 1; every <= 11; ++every) { check_eq(reference, run(backend::vm, script, every).text, "compound pairs at the loop's end (vm, a miss every " + std::to_string(every) + ")"); }
			}
		});

		test("a_debugger_armed_while_a_block_runs_resumes_at_the_back_edge", [this]() {
			// a session armed by another thread is noticed at a back edge's budget check, where the block misses onto the general form: the
			// statement before that back edge (a compound pair that misses from its read) runs once, so the sum is the closed form's
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			e->execution_budget(0);
			stdlib::register_all(*e);
			std::atomic<bool> started{false};
			e->add_function("started", [&started] { started = true; });
			auto& dbg = e->debugger();
			std::thread arm([&] {
				while (!started) { std::this_thread::yield(); }
				std::this_thread::sleep_for(std::chrono::milliseconds(3));
				dbg.set_enabled(true);
			});
			std::string text;
			try {
				text = e->execute(R"JAI(
var TT = [1, 2, 4, 8, 16];
function sum(int n) -> int { var x = 0; for (int i = 0; i < n; ++i) { x += TT[i % 5]; } return x; }
started();
int n = 3000000;
to_string(sum(n) - n / 5 * 31);)JAI").to_string();
			} catch (const std::exception& ex) { text = std::string("throw:") + ex.what(); }
			arm.join();
			dbg.detach();
			check_eq(std::string("0"), text, "the sum with a session armed mid-loop");
		});

		test("a_string_constant_store_in_a_block_meets_the_memory_cap_where_the_general_store_does", [this]() {
			const std::string script = std::string(k_text_stores) + R"JAI(
function fill(array<string>& g, int n) { for (int i = 0; i < n; ++i) { g[i % 3] = "0123456789012345678901234567890123456789012345678901234567890123456789"; } }
function capped(int n) -> string { try { fill(G, n); } catch (e) { return "caught|" + e; } return "no cap " + to_string(G); }
capped(200000);)JAI";
			auto capped = [&](backend a_which) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				e->memory_cap(65536);
				stdlib::register_all(*e);
				try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
			};
			const std::string reference = capped(backend::interpreter);
			check(reference.rfind("no cap", 0) == 0, "a store that replaces an element's string charges nothing: " + reference);
			check_eq(reference, capped(backend::vm), "the cap over a storing loop (vm)");
			check_eq(reference, capped(backend::vm_no_proofs), "the cap over a storing loop (vm, no proofs)");
			check_eq(reference, capped(backend::vm_reference), "the cap over a storing loop (vm-reference)");
		});

		// a call's string result lands in a temp's slot and its cell borrows the node; a string local's cell borrows its slot's: the push takes
		// the slot's own value while the slot still holds that node
		static constexpr const char* k_result_pushes = R"JAI(
string SHARED = "shared";
function row(int y) -> string { return "r" + to_string(y); }
function same(int y) -> string { return SHARED; }
function rows(int n) -> string { array<string> out = []; for (int y = 0; y < n; ++y) { out.push(row(y)); } return out.join(","); }
function mixed(int n) -> string { var out = []; for (int y = 0; y < n; ++y) { out.push(row(y)); out.push(y); } return to_string(out); }
function shared(int n) -> string { array<string> out = []; for (int y = 0; y < n; ++y) { out.push(same(y)); } SHARED = "changed"; return out.join(",") + SHARED; }
function twice(int n) -> string { array<string> out = []; for (int y = 0; y < n; ++y) { string s = row(y); out.push(s); s = s + "!"; out.push(s); } return out.join(","); }
function fill(var& out, int n) { for (int y = 0; y < n; ++y) { out.push(row(y)); } }
function numbers(int n) -> string { array<int> out = []; try { fill(out, n); } catch (e) { return "caught|" + e; } return to_string(out); }
)JAI";
		test("a_calls_string_result_pushed_in_a_loop_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_result_pushes) + "rows(6);", "r0,r1,r2,r3,r4,r5", "a call's string result pushed into a string array");
			block_everywhere(std::string(k_result_pushes) + "mixed(3);", "[\"r0\", 0, \"r1\", 1, \"r2\", 2]", "a call's string result pushed into a var array beside an int");
			block_everywhere(std::string(k_result_pushes) + "shared(3);", "shared,shared,sharedchanged", "a result that is a program string, rebound after the pushes");
			const std::string twice = std::string(k_result_pushes) + "twice(3);";
			block_everywhere(twice, "r0,r0!,r1,r1!,r2,r2!", "a string local pushed, appended to, pushed again");
			const std::string numbers = std::string(k_result_pushes) + "numbers(3);";
			block_everywhere(numbers, run(backend::interpreter, numbers).text, "a string result the buffer does not take");
		});
		test("a_calls_string_result_pushed_in_a_parallel_worker_keeps_the_general_result", [this]() {
			block_everywhere(std::string(k_result_pushes) + "array<array<string>> grid = [[], [], []]; parallel_for (auto& g : grid) { for (int i = 0; i < 4; ++i) { g.push(row(i)); g.push(same(i)); } } to_string(grid);",
				"[[\"r0\", \"shared\", \"r1\", \"shared\", \"r2\", \"shared\", \"r3\", \"shared\"], [\"r0\", \"shared\", \"r1\", \"shared\", \"r2\", \"shared\", \"r3\", \"shared\"], [\"r0\", \"shared\", \"r1\", \"shared\", \"r2\", \"shared\", \"r3\", \"shared\"]]", "pushes of results inside parallel_for");
		});
		test("a_pushed_string_result_meets_the_memory_cap_where_the_general_push_does", [this]() {
			const std::string script = std::string(k_result_pushes) + R"JAI(
function wide(int y) -> string { return "0123456789012345678901234567890123456789012345678901234567890123456789" + to_string(y); }
function grow(array<string>& g, int n) { for (int i = 0; i < n; ++i) { g.push(wide(i)); } }
function capped(int n) -> string { array<string> g = []; try { grow(g, n); } catch (e) { return "caught|" + e + "|" + to_string(g.size() > 100); } return "no cap"; }
capped(200000);)JAI";
			auto capped = [&](backend a_which) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				e->memory_cap(65536);
				stdlib::register_all(*e);
				try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
			};
			const std::string reference = capped(backend::interpreter);
			check(reference.rfind("caught|", 0) == 0, "the pushes reach the cap: " + reference);
			check_eq(reference, capped(backend::vm), "the cap over a loop pushing results (vm)");
			check_eq(reference, capped(backend::vm_no_proofs), "the cap over a loop pushing results (vm, no proofs)");
			check_eq(reference, capped(backend::vm_reference), "the cap over a loop pushing results (vm-reference)");
		});
		// an element argument of a call the loop keeps, where the callee is an overload set one of whose members takes that position by
		// reference: the overload dispatch picks binds the element itself, at the index the loop holds now
		static constexpr const char* k_overload_elements = R"JAI(
int bump(int& x, int n) { x += n; return x; }
int bump(string s, int n) { return n; }
int pick(int x, int n) { x += n; return x; }
int pick(string& s, int n) { s = s + "!"; return n; }
int inc(int& x, int n) { x += n; return x; }
class Box { int v = 0; }
int bumpb(Box& b, int n) { b.v += n; return b.v; }
int bumpb(string s, int n) { return n; }
function elements(int n) -> string { array<int> b = [1, 2]; int s = 0; for (int k = 0; k < n; ++k) { s += bump(b[k], 1); } return to_string(b) + " " + to_string(s); }
function wrapped(int n) -> string { array<int> b = [1, 2]; int s = 0; for (int k = 0; k < n; ++k) { s += bump(b[k % 2], 1); } return to_string(b) + " " + to_string(s); }
function computed(int n) -> string { array<int> b = [1, 2, 3]; int s = 0; for (int k = 0; k < n; ++k) { s += bump(b[(k * 2 + 1) % 3], k); } return to_string(b) + " " + to_string(s); }
function by_value(int n) -> string { array<int> b = [1, 2]; int s = 0; for (int k = 0; k < n; ++k) { s += pick(b[k % 2], 5); } return to_string(b) + " " + to_string(s); }
function boxes(int n) -> string { array<Box> bx = [Box(), Box()]; int s = 0; for (int k = 0; k < n; ++k) { s += bumpb(bx[k % 2], k + 1); } return to_string(bx[0].v) + "," + to_string(bx[1].v) + " " + to_string(s); }
function workers() -> string { array<array<int>> rows = [[1, 2, 3], [10, 20], [5]]; parallel_for (auto& row : rows) { for (int k = 0; k < row.size(); ++k) { inc(row[k], k + 1); } } return to_string(rows); }
function overloaded_workers() -> string { array<array<int>> rows = [[1, 2], [3]]; parallel_for (auto& row : rows) { for (int k = 0; k < row.size(); ++k) { bump(row[k], 1); } } return to_string(rows); }
)JAI";
		test("an_element_an_overload_set_may_bind_by_reference_is_the_element_at_the_loops_index", [this]() {
			block_everywhere(std::string(k_overload_elements) + "elements(2);", "[2, 3] 5", "b[k] into int& of an overload set");
			block_everywhere(std::string(k_overload_elements) + "wrapped(6);", "[4, 5] 21", "b[k % 2] into int& of an overload set");
			block_everywhere(std::string(k_overload_elements) + "computed(7);", "[6, 11, 10] 41", "a computed index into int& of an overload set");
			block_everywhere(std::string(k_overload_elements) + "by_value(4);", "[1, 2] 26", "the by-value member of a set with a reference member");
			block_everywhere(std::string(k_overload_elements) + "boxes(5);", "9,6 22", "a class element into Box& of an overload set");
			block_everywhere(std::string(k_overload_elements) + "workers();", "[[2, 4, 6], [11, 22], [6]]", "elements into int& inside parallel_for");
			block_everywhere(std::string(k_overload_elements) + "overloaded_workers();", "[[2, 3], [4]]", "elements into int& of an overload set inside parallel_for");
		});
		// a guarded element read (a computed index) through a field reference: GLOOM's `auto& lg = lights.grid;` ahead of its per-pixel loop
		static constexpr const char* k_field_references = R"JAI(
class Lights { array<float> grid = [0.5, 1.0, 1.5, 2.0]; }
class R {
	shared_ptr<Lights> lights = null;
	array<float> zbuf = [2.0, 4.0, 6.0, 8.0];
	R() { lights = new Lights(); }
	float through_member(int n) { auto& lg = lights.grid; float s = 0.0; for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } return s; }
	float through_this(int n) { auto& zb = this.zbuf; float s = 0.0; for (int i = 0; i < n; ++i) { s += zb[(i * 3 + 2) & 3]; } return s; }
}
shared_ptr<Lights> G = new Lights();
function drop() -> int { G = null; return 0; }
function inside(int n) -> string { auto& lg = G.grid; float s = 0.0; try { for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; if (i == 5) { drop(); } } } catch (e) { return "caught|" + e + "|" + to_string(s); } return to_string(s); }
function between(int n) -> string { G = new Lights(); auto& lg = G.grid; float s = 0.0; try { for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } drop(); for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 2) & 3]; } } catch (e) { return "caught|" + e + "|" + to_string(s); } return to_string(s); }
class H { var v = [1.0, 2.0, 3.0, 4.0]; }
function replace_v(shared_ptr<H> h) -> int { h.v = "text"; return 0; }
function narrowed(int n) -> string { shared_ptr<H> h = new H(); array<float>& lg = h.v; float s = 0.0; try { for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } replace_v(h); for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } } catch (e) { return "caught|" + e + "|" + to_string(s); } return to_string(s); }
R r;
)JAI";
		test("a_guarded_read_through_a_live_field_reference_runs_in_the_block", [this]() {
			block_everywhere(std::string(k_field_references) + "to_string(r.through_member(400));", "500.0", "lg[(i * 3 + 1) & 3] over auto& lg = lights.grid");
			block_everywhere(std::string(k_field_references) + "to_string(r.through_this(400));", "2000.0", "zb[(i * 3 + 2) & 3] over auto& zb = this.zbuf");
		});
		test("a_member_container_at_an_arithmetic_index_runs_in_the_block", [this]() {
			const std::string defs = R"JAI(
class R {
	array<float> zbuf = [2.0, 4.0, 6.0, 8.0];
	float direct(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += zbuf[(i * 3 + 1) & 3]; } return s; }
	float nested(int n) { float s = 0.0; for (int k = 0; k < 3; ++k) { for (int i = 0; i < n; ++i) { s += zbuf[(i * 3 + k) & 3]; } } return s; }
}
R r;
)JAI";
			block_everywhere(defs + "to_string(r.direct(400));", "2000.0", "zbuf[(i * 3 + 1) & 3] in a method");
			block_everywhere(defs + "to_string(r.nested(400));", "6000.0", "zbuf[(i * 3 + k) & 3] in a method's inner loop");
			block_everywhere(defs + "function through_lambda(function fn, int n) -> float { return fn(n); }\nto_string(through_lambda([](int n) { shared_ptr<R> q = new R(); return q.nested(n); }, 400));", "6000.0", "the method called on a lambda's local handle");
			block_everywhere(defs + "function local_handle(int n) -> float { shared_ptr<R> q = new R(); return q.nested(n); }\nto_string(local_handle(400));", "6000.0", "the method called on a function's local handle");
			const std::string handles = defs + R"JAI(
function swap_out(shared_ptr<R> q) -> int { q.zbuf = [10.0, 20.0, 30.0, 40.0]; return 1; }
function ordered(shared_ptr<R> q) -> string { float s = 0.0; s += q.zbuf[swap_out(q) * 2 + 1]; return to_string(s) + to_string(q.zbuf); }
function via_handle(shared_ptr<R> q, int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s += q.zbuf[(i * 3 + 1) & 3]; } return s; }
function looped(shared_ptr<R> q, int n) -> string { float s = 0.0; for (int i = 0; i < n; ++i) { s += q.zbuf[(i * 3 + 1) & 3]; if (i == 2) { q.zbuf = [1.0, 1.0, 1.0, 1.0]; } } return to_string(s); }
)JAI";
			block_everywhere(handles + "to_string(via_handle(new R(), 400));", "2000.0", "q.zbuf[(i * 3 + 1) & 3] over a handle parameter");
			block_everywhere(handles + "ordered(new R());", "40.0[10.0, 20.0, 30.0, 40.0]", "the member read behind an index whose call replaces it");
			block_everywhere(handles + "looped(new R(), 8);", "19.0", "the member replaced inside the loop");
		});
		test("an_alias_of_this_dot_field_types_as_the_bare_field_alias_does", [this]() {
			// `auto& zb = this.zbuf;` is the bare `auto& zb = zbuf;` spelled with this.: the alias of a declared array<float> field reads typed floats either way
			const std::string defs = R"JAI(
class R {
	array<float> zbuf = [2.0, 4.0, 6.0, 8.0];
	shared_ptr<R> other = null;
	float bare(int n) { auto& zb = zbuf; float s = 0.0; for (int i = 0; i < n; ++i) { s += zb[i & 3] * 0.5; } return s; }
	float dotted(int n) { auto& zb = this.zbuf; float s = 0.0; for (int i = 0; i < n; ++i) { s += zb[i & 3] * 0.5; } return s; }
	float through(int n) { auto& zb = other.zbuf; float s = 0.0; for (int i = 0; i < n; ++i) { s += zb[i & 3] * 0.5; } return s; }
}
R r;
r.other = new R();
)JAI";
			block_everywhere(defs + "to_string(r.bare(40)) + \" \" + to_string(r.dotted(40)) + \" \" + to_string(r.through(40));", "100.0 100.0 100.0", "the three alias spellings");
		});
		test("a_field_reference_whose_owner_dies_or_whose_declared_type_fails_raises_at_the_read", [this]() {
			block_everywhere(std::string(k_field_references) + "inside(10);", "caught|Reference to a destroyed object|6.5", "the owner dropped by a call inside the loop");
			block_everywhere(std::string(k_field_references) + "between(8);", "caught|Reference to a destroyed object|10.0", "the owner dropped between two loops");
			block_everywhere(std::string(k_field_references) + "narrowed(8);", "caught|Reference to an 'array<float>' now names a 'string'|20.0", "a declared array<float>& over a var field replaced");
		});

		test("a_loop_that_compares_a_string_element_or_field_on_every_iteration", [this]() {
			const std::string data = "array<string> NAMES = [\"alpha\", \"beta\", \"gamma\", \"delta\"]; class It { string name = \"\"; int cost = 0; } array<It> ITEMS; "
			                         "for (string s : NAMES) { It it; it.name = s; it.cost = s.size(); ITEMS.push(it); } ";
			const std::string typed = data + "int index_of(const array<string>& names, string n) { for (int i = 0; i < names.size(); ++i) { if (names[i] == n) { return i; } } return -1; } "
			                                 "int t = 0; for (int r = 0; r < 6; ++r) { t += index_of(NAMES, \"gamma\") + index_of(NAMES, \"none\"); } t;";
			const std::string member = data + "int iid(string n) { for (int i = 0; i < ITEMS.size(); ++i) { if (ITEMS[i].name == n) { return i; } } return -1; } "
			                                  "int t = 0; for (int r = 0; r < 6; ++r) { t += iid(\"delta\") + iid(\"beta\"); } t;";
			block_everywhere(typed, "6", "a typed string array's element compared");
			block_everywhere(member, "24", "ITEMS[i].name compared");
			const std::string loose = "var NAMES = [\"alpha\", \"beta\", \"gamma\", \"delta\"]; int index_of(var& names, string n) { for (int i = 0; i < names.size(); ++i) { if (names[i] == n) { return i; } } return -1; } "
			                          "int t = 0; for (int r = 0; r < 6; ++r) { t += index_of(NAMES, \"gamma\"); } t;";
			block_everywhere(loose, "12", "a var table's element compared");
			const std::string branch = data + "int scan(const array<string>& names, int n) { int c = 0; for (int i = 0; i < n; ++i) { if (i % 50 == 49) { if (names[i % 4] == \"beta\") { c += 1; } } c += i; } return c; } "
			                                  "to_string(scan(NAMES, 200));";
			block_everywhere(branch, "19902", "the string read inside a branch");
		});
	}
};

}

using block_coverage_tests = jai::foundry::tests::block_coverage_tests;
FOUNDRY_REGISTER(block_coverage_tests)
