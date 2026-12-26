// A cell loop's block-entry row (chunk::entry_memos) answers later entries - other calls, other loops' entries in between - while
// the environment and its epoch hold, and every entry it answers proves the row against the frame it runs in. Each case changes
// what a row recorded between entries and holds both backends to one result, the vm entering its blocks.
// An enum member's cell takes its operand's kept entry at a landing while the name's armed lookup head still answers with the map
// that entry was found in: the last tests change the enum under a running block.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class cell_entry_rows_tests : public suite {
public:
	cell_entry_rows_tests() : suite("Cell Entry Rows") {}

	struct step_result { std::string text; };
	using setup_fn = std::function<void(engine&)>;

	// the first step defines the unit at a virtual path; "reload:" re-runs that unit with new source; any other step runs as its own execute
	static std::vector<step_result> run_steps(bool vm, const std::vector<std::string>& steps, bool proofs, const setup_fn& setup = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		e->disable(jai::permissions::filesystem);
		if (setup) { setup(*e); }
		const std::string path = "D:/virtual/cell_entry_rows/unit.jai";
		std::vector<step_result> result;
		for (size_t i = 0; i < steps.size(); ++i) {
			const std::string& step = steps[i];
			std::string text;
			try {
				script_value v = i == 0 ? e->execute_file_source(path, step)
					: step.rfind("reload:", 0) == 0 ? e->execute_file_source(path, step.substr(7))
					: e->execute(step);
				text = v.to_string();
			} catch (const std::exception& ex) { text = std::string("throw:") + ex.what(); }
			result.push_back(step_result{ text });
		}
		return result;
	}

	// both backends, proofs on and off, step by step; on the vm with proofs the blocks enter, and rows answer when want_rows
	void both_steps(const std::vector<std::string>& steps, const std::vector<std::string>& expected, const std::string& what, const setup_fn& setup = {}) {
		for (bool proofs : { true, false }) {
			const auto interp = run_steps(false, steps, proofs, setup);
			const auto vm = run_steps(true, steps, proofs, setup);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			for (size_t i = 0; i < steps.size(); ++i) {
				check_eq(interp[i].text, vm[i].text, tag + ": step " + std::to_string(i) + " on both backends");
				check_answer(i < expected.size() ? expected[i] : std::string(), vm[i].text, tag + ": step " + std::to_string(i) + "'s value");
			}
		}
	}

	// the steps on the interpreter, then on the vm (with proofs, without, the reference backend, and under the miss lever where the build has
	// it): every step's text is the interpreter's; `block`: the vm's loops enter their blocks
	void steps_everywhere(const std::vector<std::string>& steps, const std::string& what, const setup_fn& setup) {
		auto run = [&](int mode, uint32_t miss_every) {
			const setup_fn configured = [&](engine& e) {
				if (mode == 3) { e.vm_reference_mode(true); }
				if (miss_every != 0) { e.cells_miss_every(miss_every); }
				e.execution_budget(0);
				if (setup) { setup(e); }
			};
			return run_steps(mode != 0, steps, mode != 2, configured);
		};
		const auto reference = run(0, 0);
		for (size_t i = 0; i < steps.size(); ++i) { check_answer("", reference[i].text, what + " (interpreter): step " + std::to_string(i)); }
		auto same = [&](const std::vector<step_result>& got, const std::string& tag) {
			for (size_t i = 0; i < steps.size(); ++i) { check_eq(reference[i].text, got[i].text, what + " (" + tag + "): step " + std::to_string(i)); }
		};
		const auto vm = run(1, 0);
		same(vm, "vm");
		same(run(2, 0), "vm, no proofs");
		same(run(3, 0), "vm-reference");
		if (engine::miss_injection_available()) { for (const uint32_t every : {1u, 2u, 3u, 7u}) { same(run(1, every), "vm, a miss every " + std::to_string(every)); } }
	}

	static constexpr const char* k_member_bind = R"JAI(
class E { int x = 0; int y = 0; E(int a, int b) { x = a; y = b; } }
map<int, int> SEEN = {};
array<E> make(int n) { array<E> es = []; for (int i = 0; i < n; ++i) { es.push(E(i * 3 + 1, i * 7 + 2)); } return es; }
)JAI";

	void forge_tests() override {
		test("rows_answer_later_calls_and_the_other_loops_of_a_call", [this]() {
			// two loops in one function alternate within each call, and every call after the first enters both from their rows
			both_steps({ R"JAI(
var A = [1, 2, 3, 4, 5, 6];
var B = [10, 20, 30, 40, 50, 60];
int K = 3;
function two(int n) -> int {
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + A[i] * K; }
	for (int j = 0; j < n; ++j) { s = s + B[j]; }
	return s;
}
int total = 0;
for (int r = 0; r < 20; ++r) { total = total + two(6) + r; }
to_string(total);
)JAI" }, { "5650" }, "two loops over globals");
		});

		test("a_container_rebound_between_calls_is_read_through_its_new_node", [this]() {
			both_steps({ R"JAI(
var A = [1, 2, 3, 4];
function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i]; } return s; }
function psum(var& a, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + a[i]; } return s; }
var X = [5, 6, 7];
var Y = [100, 200, 300];
string out = to_string(sum(4)) + " " + to_string(sum(4));
A = [10, 20, 30, 40, 50];
out = out + " " + to_string(sum(5));
out = out + " " + to_string(psum(X, 3)) + " " + to_string(psum(Y, 3)) + " " + to_string(psum(X, 3));
X = [1, 1, 1];
out = out + " " + to_string(psum(X, 3));
out;
)JAI", "A = [7, 7]; to_string(sum(2));", "A[0] = 1000; to_string(sum(2));" }, { "10 10 150 18 600 18 3", "14", "1007" }, "rebound containers");
		});

		test("store_and_alias_sites_whose_container_changed_resolve_again", [this]() {
			// a load site takes another call's array through its row; a store site, a push receiver and an alias's source table that name
			// another node run the full resolution (its pins and store checks)
			both_steps({ R"JAI(
var X = [1, 2, 3, 4];
var Y = [10, 20, 30, 40];
var P = [];
function fill(var& a, int n, int k) -> int { int s = 0; for (int i = 0; i < n; ++i) { a[i] = a[i] + k; s = s + a[i]; } return s; }
function pushes(var& a, int n) -> int { for (int i = 0; i < n; ++i) { a.push(i); } return a.size(); }
function aliased(var& rows, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { var& r = rows[i]; s = s + r[0] * 2; } return s; }
var RA = [[1], [2], [3]];
var RB = [[5], [6], [7]];
string out = "";
for (int r = 0; r < 6; ++r) {
	if (r % 2 == 0) { out = out + to_string(fill(X, 4, r)) + " " + to_string(pushes(P, 3)) + " "; } else { out = out + to_string(fill(Y, 4, r)) + " " + to_string(pushes(X, 3)) + " "; }
	out = out + to_string(fill(X, 4, 1)) + " ";
	if (r % 3 == 0) { out = out + to_string(aliased(RA, 3)) + ";"; } else { out = out + to_string(aliased(RB, 3)) + ";"; }
}
out + " " + to_string(X.size()) + " " + to_string(P.size());
)JAI" }, { "" }, "changed store sites");
		});

		test("an_alias_site_entered_from_its_row_probes_its_prefix_again_after_another_loops_site_at_its_offset", [this]() {
			// two loops of one function, and two functions on one frame record, alias an element and read a nested field at the same copy
			// offset through different prefixes: every call after the first enters each loop from its row, after the other's site cached the
			// class's prefix slot at that offset
			steps_everywhere({ R"JAI(
class V { float x = 0.0; float y = 0.0; }
class Body {
	V pos;
	V vel;
	Body(float a, float b) { pos.x = a; pos.y = b; vel.x = b * 2.0; vel.y = a * 3.0; }
}
array<Body> BS = [];
for (int i = 0; i < 6; ++i) { BS.push(Body(i + 1.0, i * 0.5)); }
float both(array<Body>& bs, int n) {
	float s = 0.0;
	for (int i = 0; i < n; ++i) { Body& b = bs[i]; s = s + b.pos.x; }
	for (int i = 0; i < n; ++i) { Body& b = bs[i]; s = s + b.vel.x * 10.0; }
	return s;
}
float at_pos(array<Body>& bs, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { Body& b = bs[i]; s = s + b.pos.x; } return s; }
float at_vel(array<Body>& bs, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { Body& b = bs[i]; s = s + b.vel.x * 10.0; } return s; }
float t = 0.0;
for (int r = 0; r < 8; ++r) { t = t + both(BS, 6) + at_pos(BS, 6) * 100.0 + at_vel(BS, 5) * 1000.0; }
to_string(t);
)JAI" }, "alias prefixes at one offset in two loops and in two functions", {});
		});

		// an alias declared ahead of a block (`E& e = es[i];`, then an inner loop reading e.x): a re-entry in the same call keeps each member
		// site's field cell while the alias names the same element of a table of the same class at the same place under the same layout
		// (vm_backend::cells_member_bind_stands). The middle loop stays general (a map's contains), so the inner loop re-enters in the call;
		// each case changes what the kept cell stood on between two entries
		test("a_kept_member_cell_follows_the_alias_rebound_to_another_element", [this]() {
			const std::string defs = std::string(k_member_bind) + R"JAI(
int rebinding(int n) {
	array<E> es = make(n);
	int s = 0;
	for (int i = 0; i < n; ++i) {
		E& e = es[n - 1 - i];
		for (int r = 0; r < 3; ++r) {
			if (SEEN.contains(r + 100)) { s = s + 1; }
			for (int k = 0; k < 3; ++k) { s = (s * 7 + e.x * (k + 1) + e.y) % 1000003; }
		}
	}
	return s;
}
to_string(rebinding(7));
)JAI";
			steps_everywhere({ defs }, "the alias rebound between entries", {});
		});

		test("a_kept_member_cell_follows_its_table_reallocated_between_entries", [this]() {
			steps_everywhere({ std::string(k_member_bind) + R"JAI(
int reallocating(int n) {
	array<E> es = make(n);
	int s = 0;
	for (int i = 0; i < n; ++i) {
		E& e = es[i];
		for (int r = 0; r < 3; ++r) {
			if (SEEN.contains(r + 100)) { s = s + 1; }
			for (int k = 0; k < 3; ++k) { s = (s * 7 + e.x * (k + 1) + e.y) % 1000003; }
			es.push(E(r, i)); es.push(E(i, r)); es.push(E(r + i, 1)); es.push(E(1, r + i));
			e.x = e.x + 5;
		}
	}
	return s * 1000 + es.size();
}
to_string(reallocating(6));
)JAI" }, "the table reallocated between entries", {});
		});

		test("a_kept_member_cell_follows_its_element_replaced_by_a_subclass", [this]() {
			// the table is inline until a subclass exists: the host defines one mid-call (the stub that stores into the element becomes one that
			// stores the subclass), and a later entry with the alias unchanged follows the element out of the inline table
			const setup_fn define_sub = [](engine& e) {
				engine* raw = &e;
				e.add_function("define_sub", [raw]() -> script_int {
					raw->execute("class F : E { int z = 0; F(int a, int b) : super(a, b) { z = 7; } }\nvoid store_sub(array<E>& es, int i, int a, int b) { es[i] = F(a, b); }");
					return 0;
				});
			};
			steps_everywhere({ std::string(k_member_bind) + R"JAI(
void store_sub(array<E>& es, int i, int a, int b) { es[i] = E(a, b); }
int subclassed(int n) {
	array<E> es = make(n);
	int s = 0;
	for (int i = 0; i < n; ++i) {
		E& e = es[i];
		for (int r = 0; r < 4; ++r) {
			if (SEEN.contains(r + 100)) { s = s + 1; }
			for (int k = 0; k < 3; ++k) { s = (s * 7 + e.x * (k + 1) + e.y) % 1000003; }
			if (i == 0 && r == 3) { define_sub(); }
			if (i == 1 && r == 1) { store_sub(es, i, e.x + 40, e.y + 9); }
		}
	}
	return s;
}
to_string(subclassed(5));
)JAI" }, "an element replaced by a subclass between entries", define_sub);
		});

		test("a_kept_member_cell_follows_a_reload_that_lays_the_class_out_again", [this]() {
			const setup_fn relayout = [](engine& e) {
				engine* raw = &e;
				e.add_function("relayout", [raw]() -> script_int {
					raw->execute("class E { int y = 0; int w = 0; int x = 0; E(int a, int b) { x = a; y = b; } }");
					return 0;
				});
			};
			steps_everywhere({ std::string(k_member_bind) + R"JAI(
int relaid(int n) {
	array<E> es = make(n);
	int s = 0;
	for (int i = 0; i < n; ++i) {
		E& e = es[i];
		for (int r = 0; r < 3; ++r) {
			if (SEEN.contains(r + 100)) { s = s + 1; }
			for (int k = 0; k < 3; ++k) { s = (s * 7 + e.x * (k + 1) + e.y) % 1000003; }
			if (r == 1 && i == 2) { relayout(); }
		}
	}
	return s;
}
to_string(relaid(5));
)JAI" }, "a reload laying the element's class out again between entries", relayout);
		});

		test("a_global_redeclared_between_calls_is_resolved_again", [this]() {
			// a reload re-runs the unit: the globals are declared again (new bindings), so the rows' epoch is past
			both_steps({ R"JAI(
var A = [1, 2, 3];
int K = 2;
function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i] * K; } return s; }
to_string(sum(3)) + " " + to_string(sum(3));
)JAI", "to_string(sum(3));", R"JAI(reload:
var A = [4, 5, 6];
int K = 10;
function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i] * K; } return s; }
to_string(sum(3)) + " " + to_string(sum(3));
)JAI", "to_string(sum(3));" }, { "12 12", "12", "150 150", "150" }, "redeclared globals");
		});

		test("an_array_reallocated_between_calls_keeps_its_node", [this]() {
			both_steps({ R"JAI(
var A = [1, 2];
function sum() -> int { int s = 0; for (int i = 0; i < A.size(); ++i) { s = s + A[i]; } return s; }
function grow(int n) -> void { for (int i = 0; i < n; ++i) { A.push(i); } }
string out = to_string(sum());
grow(5000);
out = out + " " + to_string(sum());
A.clear(); A.push(9);
out = out + " " + to_string(sum());
out;
)JAI", "grow(3); to_string(sum());" }, { "3 12497503 9", "12" }, "reallocated arrays");
		});

		test("a_frame_record_reused_by_another_function_holds_its_own_rows", [this]() {
			// f and g run on the same record depth in turn (and under h, one deeper), each with its own sites
			both_steps({ R"JAI(
var X = [1, 2, 3, 4];
var Y = [10, 20, 30, 40];
int C = 7;
function f(var& a, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + a[i]; } return s; }
function g(var& a, var& b, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + a[i] * b[i] + C; } return s; }
function h(int n) -> int { return f(Y, n) + g(X, Y, n); }
int total = 0;
for (int r = 0; r < 30; ++r) { total = total + f(X, 4) + f(X, 4) + g(Y, X, 4) + g(Y, X, 4) + h(4); if (r == 15) { X = [2, 2, 2, 2]; } }
to_string(total);
)JAI" }, { "" }, "two functions on one record");
		});

		test("a_coroutine_suspended_inside_a_loop_resumes_after_the_environment_changed", [this]() {
			// the coroutine's frame runs its loop on the general form; a function's rows around it stay their own
			both_steps({ R"JAI(
var A = [1, 2, 3, 4];
int K = 1;
function sum() -> int { int s = 0; int n = A.size(); for (int i = 0; i < n; ++i) { s = s + A[i] * K; } return s; }
coroutine walker(int n) -> int {
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + A[i % A.size()] * K; if (i % 3 == 2) { yield s; } }
	return s;
}
var w = walker(12);
string out = to_string(sum()) + " " + to_string(w.next());
A = [100, 200];
out = out + " " + to_string(w.next()) + " " + to_string(sum());
K = 5;
out = out + " " + to_string(w.next()) + " " + to_string(sum());
out;
)JAI", "host_retype(); to_string(sum()) + \" \" + to_string(w.next());" }, { "10 6 506 300 2506 1500" }, "a coroutine across changes",
				[](engine& e) { engine* raw = &e; e.add_function("host_retype", [raw]() { raw->add_global("K", script_value(script_int{2}, raw)); }); });
		});

		test("a_hot_reload_of_the_function_or_of_a_globals_type_between_calls", [this]() {
			both_steps({ R"JAI(
var A = [1, 2, 3];
int K = 2;
function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i] * K; } return s; }
to_string(sum(3)) + " " + to_string(sum(3));
)JAI", R"JAI(reload:
var A = [1, 2, 3];
int K = 2;
function sum(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i] + K; } return s; }
to_string(sum(3)) + " " + to_string(sum(3));
)JAI", R"JAI(reload:
var A = [1, 2, 3];
float K = 2.5;
function sum(int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s = s + A[i] * K; } return s; }
to_string(sum(3)) + " " + to_string(sum(3));
)JAI", "to_string(sum(3));" }, { "12 12", "12 12", "", "" }, "hot reloads");
		});

		test("a_debugger_set_variable_on_a_captured_cell_between_entries", [this]() {
			// the debugger's setVariable writes the program global a lambda names through its cell: an int, then a float the int refuses (the cell keeps its value), then an int
			both_steps({ R"JAI(
int G = 3;
var reads = function(int n) { int acc = 0; for (int i = 0; i < n; ++i) { if (i < G) { acc = acc + 1; } } return acc; };
function nreads(int n) -> int { int acc = 0; for (int i = 0; i < n; ++i) { if (i < G) { acc = acc + 1; } } return acc; }
to_string(reads(8)) + " " + to_string(reads(8)) + " " + to_string(nreads(8)) + " " + to_string(nreads(8));
)JAI", "dbg_set(1); to_string(reads(8)) + \" \" + to_string(nreads(8)) + \" \" + to_string(reads(8));",
				"to_string(dbg_set(2)) + \" \" + to_string(reads(8)) + \" \" + to_string(nreads(8)) + \" \" + reflect::type_of(G);",
				"dbg_set(3); to_string(reads(8)) + \" \" + to_string(nreads(8));" }, { "3 3 3 3", "5 5 5", "false 5 5 int", "1 1" }, "debugger writes",
				[](engine& e) {
					engine* raw = &e;
					e.add_function("dbg_set", [raw](int how) -> bool {
						if (how == 1) { raw->debugger().set_variable("G", script_value(script_int{5}, raw)); }
						else if (how == 2) {
							try { raw->debugger().set_variable("G", script_value(script_float{6.5}, raw)); }
							catch (const std::exception&) { return false; }
						}
						else { raw->debugger().set_variable("G", script_value(script_int{1}, raw)); }
						return true;
					});
				});
		});

		test("parallel_workers_entering_one_function_keep_their_own_entries", [this]() {
			// the workers share the chunk and never read or write its rows; serial calls around the region keep theirs
			both_steps({ R"JAI(
function score(var& row) -> int { int s = 0; int n = row.size(); for (int i = 0; i < n; ++i) { s = s + row[i] * (i + 1); } return s; }
var rows = [];
var outs = [];
for (int i = 0; i < 64; ++i) { rows.push([i, i + 1, i + 2, i + 3]); outs.push(0); }
int before = 0;
for (int i = 0; i < 64; ++i) { before = before + score(rows[i]); }
var kept = [3, 4, 5, 6];
for (int i = 0; i < 16; ++i) { before = before + score(kept); }
parallel_for (auto& r, auto& o : rows, outs) { o = score(r); }
int after = 0;
for (int i = 0; i < 64; ++i) { after = after + score(rows[i]); }
int par = 0;
for (int i = 0; i < 64; ++i) { par = par + outs[i]; }
to_string(before) + " " + to_string(par) + " " + to_string(after);
)JAI" }, { "" }, "parallel workers", [](engine& e) { e.parallel_thread_count(4); });
		});

		test("recursion_reenters_a_function_while_an_outer_activation_is_inside_its_loop", [this]() {
			both_steps({ R"JAI(
var A = [1, 2, 3, 4, 5];
var B = [10, 20, 30];
function rec(int depth, var& a) -> int {
	int s = 0;
	int n = a.size();
	for (int i = 0; i < n; ++i) {
		s = s + a[i];
		if (depth > 0 && i == 1) { if (depth % 2 == 0) { s = s + rec(depth - 1, B); } else { s = s + rec(depth - 1, A); } }
	}
	return s;
}
int total = 0;
for (int r = 0; r < 10; ++r) { total = total + rec(4, A) + rec(3, B); }
to_string(total);
)JAI" }, { "" }, "recursion");
		});

		test("a_host_define_retyping_a_global_misses_rather_than_reading_stale", [this]() {
			// a define between calls: the entry reads the global's new value or kind, never the row's last one; a retype inside a run misses at
			// the landing
			const std::vector<std::string> steps = { R"JAI(
int G = 3;
function reads(int n) -> int { int acc = 0; for (int i = 0; i < n; ++i) { if (i < G) { acc = acc + 1; } } return acc; }
function retyped(int n, int at) -> string { int acc = 0; for (int i = 0; i < n; ++i) { if (i == at) { host_retype(); } acc = acc + 1; if (G > 2) { acc = acc + 100; } } return to_string(acc) + " " + reflect::type_of(G); }
to_string(reads(8)) + " " + to_string(reads(8));
)JAI", "to_string(reads(8));", "host_define(); to_string(reads(8)) + \" \" + to_string(reads(8));", "host_retype(); to_string(reads(8)) + \" \" + reflect::type_of(G);",
				"host_define(); to_string(reads(8));", "retyped(6, 2);" };
			const setup_fn setup = [](engine& e) {
				engine* raw = &e;
				e.add_function("host_define", [raw]() { raw->add_global("G", script_value(script_int{6}, raw)); });
				e.add_function("host_retype", [raw]() { raw->add_global("G", script_value(script_float{7.5}, raw)); });
			};
			both_steps(steps, { "3 3", "3", "6 6", "8 float", "6", "606 float" }, "host defines", setup);
			run_steps(true, steps, true, setup);
		});

		test("a_method_frame_with_a_member_scope_never_takes_another_receivers_bindings", [this]() {
			// the base method's loop names G; a subclass field G shadows it for that receiver only
			both_steps({ R"JAI(
int G = 2;
var A = [1, 2, 3, 4];
class Base { int bias = 0; function total(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + A[i] * G + bias; } return s; } }
class Shadow : Base { int G = 100; }
Base b = Base();
Shadow h = Shadow();
string out = "";
for (int r = 0; r < 3; ++r) { out = out + to_string(b.total(4)) + "/" + to_string(h.total(4)) + " "; }
out;
)JAI" }, { "" }, "member scopes");
		});

		test("an_enum_declared_again_under_a_running_block_is_read_through_its_new_map", [this]() {
			// the door's callee declares the enum again while the loop that compares against its members stands at the call: by a reload of
			// the unit (the binding written in place, the environment's epoch as it was), by another unit, by the host; with a member moved,
			// a member removed, the name no enum at all. A plain global beside it is assigned, retyped and declared again the same way
			const std::string path = "D:/virtual/cell_entry_rows/unit.jai";
			auto unit = [](const std::string& declared, const std::string& change) {
				return declared + R"JAI(
function tick(int i) -> int { if (i == 3 || i == 11) { )JAI" + change + R"JAI( } return i; }
function run(int n) -> string {
	int s = 0;
	for (int i = 0; i < n; ++i) {
		int k = i % 8;
		if (k == Ai.chase) { s += 1; }
		if (k != Ai.summon) { s += 2; }
		int a = tick(i);
		if (k == Ai.flee) { s += 100; }
		if (k < Ai.summon) { s += G; }
		if (a == Ai.idle) { s += 1000; }
		s += a;
	}
	return to_string(s);
}
function guarded(int n) -> string { try { return run(n); } catch (err) { return "caught|" + err; } }
0;
)JAI";
			};
			const std::string first = "enum Ai { idle, chase = 5, flee, summon }\nint G = 2;";
			struct redeclaration { const char* what; const char* declared; std::string named = {}, instead = {}; };   // the unit's new text no longer says what the change refuses at load; the block that runs still does
			const redeclaration again[] = {
				{"its members moved", "enum Ai { idle = 4, chase = 2, flee = 1, summon = 6 }\nint G = 2;"},
				{"a member removed", "enum Ai { idle, chase = 2, summon = 6 }\nint G = 2;", "if (k == Ai.flee) { s += 100; }", ""},
				{"the same members", "enum Ai { idle, chase = 5, flee, summon }\nint G = 2;"},
				{"no enum under the name", "var Ai = 3;\nint G = 2;"},
				{"the global beside it retyped", "enum Ai { idle, chase = 5, flee, summon }\nfloat G = 2.5;", "s += G;", "s += int(G);"},
				{"the enum and the global", "enum Ai { idle = 3, chase = 1, flee = 2, summon = 5 }\nint G = 40;"},
			};
			for (const redeclaration& r : again) {
				// the callee runs the unit again from its file (a reload below the landing)
				std::string reloaded = unit(r.declared, "");
				if (!r.named.empty()) { reloaded.replace(reloaded.find(r.named), r.named.size(), r.instead); }
				const setup_fn reload = [&path, reloaded](engine& e) { engine* raw = &e; e.add_function("declare_again", [raw, path, reloaded]() { raw->execute_file_source(path, reloaded); }); };
				steps_everywhere({ unit(first, "declare_again();"), "guarded(16);", "guarded(16);" }, std::string("a reload under the block, ") + r.what, reload);
				// the callee runs another unit that declares the names
				const std::string other = r.declared;
				const setup_fn later = [other](engine& e) { engine* raw = &e; e.add_function("declare_again", [raw, other]() { raw->execute(other); }); };
				steps_everywhere({ unit(first, "declare_again();"), "guarded(16);", "guarded(16);" }, std::string("another unit under the block, ") + r.what, later);
			}
			// the callee writes the plain global and leaves the enum: the enum's cells stand, the global's is read again
			steps_everywhere({ unit(first, "G = G + 30;"), "guarded(16);", "guarded(16);" }, "the global beside the enum assigned", {});
			// the host defines over the enum's name, and over the global's
			steps_everywhere({ unit(first, "host_over();"), "guarded(16);", "guarded(16);" }, "a host define over the enum's name",
			                 [](engine& e) { engine* raw = &e; e.add_function("host_over", [raw]() { raw->add_global("Ai", script_value(script_int{6}, raw)); }); });
			steps_everywhere({ unit(first, "host_over();"), "guarded(16);", "guarded(16);" }, "a host define over the global beside the enum",
			                 [](engine& e) { engine* raw = &e; e.add_function("host_over", [raw]() { raw->add_global("G", script_value(script_float{7.5}, raw)); }); });
		});

		test("an_enum_cell_is_each_frames_own", [this]() {
			// a method's loop compares against an enum member: a subclass field of the enum's name answers for that receiver only; a local enum of
			// the name answers in its function; workers read the program's
			steps_everywhere({ R"JAI(
enum Ai { idle, chase = 5, flee, summon }
class Ways { int idle = 0; int chase = 1; int flee = 2; int summon = 3; }
function tick(int i) -> int { return i; }
class Base { int bias = 0; function total(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 8; if (k == Ai.chase) { s += 1; } int a = tick(i); if (k < Ai.summon) { s += 2; } s += a + bias; } return s; } }
class Shadow : Base { Ways Ai = Ways(); }
function local(int n) -> int { enum Ai { idle, chase = 1, flee, summon = 2 } int s = 0; for (int i = 0; i < n; ++i) { int k = i % 8; if (k == Ai.chase) { s += 1; } int a = tick(i); if (k < Ai.summon) { s += 2; } s += a; } return s; }
function plain(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 8; if (k == Ai.chase) { s += 1; } int a = tick(i); if (k < Ai.summon) { s += 2; } s += a; } return s; }
Base b = Base(); Shadow h = Shadow();
string out = "";
for (int r = 0; r < 3; ++r) { out = out + to_string(b.total(16)) + "/" + to_string(h.total(16)) + "/" + to_string(local(16)) + "/" + to_string(plain(16)) + " "; }
var ns = []; var outs = [];
for (int i = 0; i < 32; ++i) { ns.push(i + 4); outs.push(0); }
parallel_for (auto& n, auto& o : ns, outs) { o = plain(n); }
int par = 0; for (int i = 0; i < 32; ++i) { par = par + outs[i]; }
out + to_string(par);
)JAI" }, "an enum member's cell under a member scope, a local enum and workers", [](engine& e) { e.parallel_thread_count(4); });
		});
	}
};

}

using cell_entry_rows_tests = jai::foundry::tests::cell_entry_rows_tests;
FOUNDRY_REGISTER(cell_entry_rows_tests)
