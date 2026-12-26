// A callee's leading path: its first statements up to a conditional return, when they only read, run in the caller's block ahead of
// the kept call, which runs for the path no return of it takes. The general form never runs the path: its call is the call as written.
// Every case holds both backends to one text, proofs on and off, and under injected misses where the build has them.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class leading_path_tests : public suite {
public:
	leading_path_tests() : suite("Leading Path") {}

	struct outcome { std::string text; };
	using setup_fn = std::function<void(engine&)>;

	static outcome run_on(bool vm, const std::string& script, bool proofs, uint32_t miss_every = 0, const setup_fn& setup = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		if (setup) { setup(*e); }
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void both(const std::string& script, const std::string& expected, const std::string& what, const setup_fn& setup = {}) {
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(false, script, proofs, 0, setup);
			const outcome vm = run_on(true, script, proofs, 0, setup);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(interp.text, vm.text, tag + ": both backends");
			check_answer(expected, vm.text, tag + ": the value");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u, 7u }) { check_eq(interp.text, run_on(true, script, proofs, every, setup).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	// a table of tables whose entries start unset, a slow path that fills one and counts itself
	static constexpr const char* k_tables = R"JAI(
array<array<int>> TABLES = [];
array<int> PX = [];
int SLOW = 0;
function fill() {
	TABLES = []; PX = []; SLOW = 0;
	for (int t = 0; t < 4; ++t) { array<int> row = []; for (int p = 0; p < 16; ++p) { row.push(-1); } TABLES.push(row); }
	for (int i = 0; i < 64; ++i) { PX.push((i * 5) & 15); }
}
function hit(int t, int p) -> int {
	auto& table = TABLES[t];
	int m = table[p];
	if (m >= 0) { return m; }
	SLOW = SLOW + 1;
	array<int> scratch = [p, t, p * t];
	m = (scratch[0] * 7 + scratch[1] * 3 + scratch[2]) & 15;
	table[p] = m;
	return m;
}
)JAI";

	void forge_tests() override {
		test("the_path_runs_in_the_block_and_the_call_is_kept_for_the_rest", [this]() {
			// a program-scope table, a class's own table reached by a sibling call, two conditional returns with a declaration between them
			both(std::string(k_tables) + R"JAI(
class Feel {
public:
	array<array<int>> remaps = [];
	array<int> levels = [];
	int slow = 0;
	Feel() {
		for (int k = 0; k < 8; ++k) { array<int> row = []; for (int p = 0; p < 16; ++p) { row.push(-1); } remaps.push(row); }
		for (int k = 0; k < 64; ++k) { levels.push(1 + (k & 3)); }
	}
	int remapped(int tint, int level, int p) {
		auto& table = remaps[tint * 4 + level - 1];
		int m = table[p];
		if (m >= 0) { return m; }
		slow = slow + 1;
		array<float> toward = [0.5, 1.5, 2.5];
		m = (p * 3 + level + math::itrunc(toward[tint] * 2.0)) & 15;
		table[p] = m;
		return m;
	}
	int pass(array<int>& pix, int tint) {
		int s = 0;
		for (int k = 0; k < levels.size(); ++k) {
			pix[k] = remapped(tint, levels[k], pix[k]);
			s = s + pix[k];
		}
		return s;
	}
}
function two(int a, int b) -> int {
	if (a < 0) { return 0 - a; }
	int d = a - b;
	if (d > 100) return 100;
	SLOW = SLOW + 1;
	array<int> pair = [a, b];
	return pair[0] + pair[1] * 2;
}
function pass(int rounds) -> int {
	int s = 0;
	for (int r = 0; r < rounds; ++r) { for (int i = 0; i < PX.size(); ++i) { PX[i] = hit((i + r) & 3, PX[i]); s = s + PX[i]; } }
	return s;
}
function twos(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + two(i - 8, i * 3 - 200); } return s; }
function run() -> string {
	fill();
	Feel f = Feel();
	array<int> pix = [];
	for (int i = 0; i < 64; ++i) { pix.push((i * 7) & 15); }
	int a = pass(40);
	int b = 0;
	for (int r = 0; r < 40; ++r) { b = b + f.pass(pix, r & 1); }
	return to_string(a) + " " + to_string(SLOW) + " " + to_string(b) + " " + to_string(f.slow) + " " + to_string(twos(64)) + " " + to_string(SLOW);
}
run();
)JAI", "", "a leading path");
			// 40 rounds over 64 pixels and 40 passes over 64 levels: the calls made are the table misses and little more
		});

		test("what_the_path_reads_only_or_the_call_stays_whole", [this]() {
			// a call, a store, a declaration of a value that owns, a getter-less instance read are judged statement by statement: each callee
			// here keeps its whole call, for the rule the listing names
			both(std::string(k_tables) + R"JAI(
array<string> NAMES = ["a", "bb", "ccc", "dddd"];
int COUNT = 0;
function helper(int p) -> int { COUNT = COUNT + 1; return p - 3; }
function with_call(int p) -> int { int v = helper(p); if (v > 0) { return v; } array<int> s = [p, 1]; return s[0] + s[1]; }
function with_string(int p) -> int { string s = NAMES[p & 3]; if (p > 4) { return p; } array<int> t = [s.size(), 2]; return t[0] + t[1]; }
function with_store(int p) -> int { COUNT = COUNT + 1; if (p > 4) { return p; } array<int> t = [p, 2]; return t[0] + t[1]; }
function with_else(int p) -> int { int v = p * 2; if (v > 8) { return v; } else { v = v + 1; } array<int> t = [v, 2]; return t[0] + t[1]; }
function with_array(int p) -> int { array<int> row = TABLES[p & 3]; if (p > 4) { return p; } return row.size(); }
function with_var(int p) -> int { var v = p * 2; if (v > 8) { return 1; } array<int> t = [p, 2]; return t[0] + t[1]; }
function run() -> string {
	fill();
	int a = 0; int b = 0; int c = 0; int d = 0; int e = 0; int f = 0;
	for (int i = 0; i < 12; ++i) { a = a + with_call(i); }
	for (int i = 0; i < 12; ++i) { b = b + with_string(i); }
	for (int i = 0; i < 12; ++i) { c = c + with_store(i); }
	for (int i = 0; i < 12; ++i) { d = d + with_else(i); }
	for (int i = 0; i < 12; ++i) { e = e + with_array(i); }
	for (int i = 0; i < 12; ++i) { f = f + with_var(i); }
	return to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(d) + " " + to_string(e) + " " + to_string(f) + " " + to_string(COUNT);
}
run();
)JAI", "", "the refused paths");
		});

		test("a_loop_left_open_holds_no_path", [this]() {
			// a try in the body leaves the loop on the general form, where the call is the call as written with nothing in front of it
			both(std::string(k_tables) + R"JAI(
function guarded(int n) -> int {
	int s = 0;
	for (int i = 0; i < n; ++i) {
		s = s + hit(i & 3, i & 15);
		try { if (i == 40) { throw "forty"; } } catch (err) { s = s + 1000; }
	}
	return s;
}
function run() -> string { fill(); return to_string(guarded(64)) + " " + to_string(SLOW); }
run();
)JAI", "", "a loop left open");
		});

		test("a_kept_call_the_door_cannot_take_leaves_the_loop_as_it_was", [this]() {
			// an argument the door does not take (an element inside arithmetic): the path is dropped and the loop is what it is without one,
			// never a block that leaves at the call on every iteration
			both(std::string(k_tables) + R"JAI(
function total(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + hit(i & 3, PX[i & 63] & 15); } return s; }
function run() -> string { fill(); return to_string(total(400)) + " " + to_string(SLOW); }
run();
)JAI", "", "a kept call the door cannot take");
		});

		test("the_arguments_are_evaluated_once", [this]() {
			// an argument with an effect, a reference parameter, a default that calls, a handle and a var parameter, an argument the checker
			// did not prove: the call stays whole and its arguments run once; a pure argument read twice by the block is the same value
			both(std::string(k_tables) + R"JAI(
class Box { public: int v = 3; }
int TICKS = 0;
function tick() -> int { TICKS = TICKS + 1; return TICKS & 3; }
function by_ref(int& t, int p) -> int { if (p > 20) { return p; } t = t + 1; array<int> s = [t, p]; return s[0] + s[1]; }
function with_default(int t, int p = tick()) -> int { if (t > 20) { return t; } array<int> s = [t, p]; return s[0] + s[1]; }
function by_handle(shared_ptr<Box> b, int p) -> int { if (p > 20) { return p; } array<int> s = [b.v, p]; return s[0] + s[1]; }
function by_var(var t, int p) -> int { if (p > 20) { return p; } array<int> s = [p, 1]; return s[0] + s[1]; }
function pure(int a, int n) -> int {
	int g = 0;
	for (int i = 0; i < n; ++i) {
		g = g + hit(i & 3, PX[i]);
		g = g + hit((i * 3 + a) & 3, (g + i) & 15);
	}
	return g;
}
function run() -> string {
	fill();
	int a = 0; int b = 0; int c = 0; int d = 0; int e = 0; int f = 0; int g = 0;
	int cursor = 0;
	shared_ptr<Box> box = new Box();
	var loose = 2;
	for (int i = 0; i < 24; ++i) { a = a + hit(tick(), i & 15); }
	for (int i = 0; i < 24; ++i) { b = b + by_ref(cursor, i); }
	for (int i = 0; i < 24; ++i) { c = c + with_default(i); }
	for (int i = 0; i < 24; ++i) { d = d + by_handle(box, i); }
	for (int i = 0; i < 24; ++i) { e = e + by_var(loose, i); }
	for (int i = 0; i < 24; ++i) { f = f + hit(loose, i & 15); }
	for (int i = 0; i < 24; ++i) { g = g + hit(PX[i] & 3, PX[i + 1] & 15) + hit((i * 3 + a) & 3, (g + i) & 15); }
	g = g + pure(a, 24);
	return to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(d) + " " + to_string(e) + " " + to_string(f) + " " + to_string(g) + " " + to_string(TICKS) + " " + to_string(cursor) + " " + to_string(SLOW);
}
run();
)JAI", "", "the arguments");
		});

		test("a_read_that_would_raise_takes_the_kept_call", [this]() {
			// an index out of range at the alias and at the read through it, a null receiver, a zero divisor, an overflow: the callee raises its
			// own text from its own frame, caught and uncaught, and the loop's earlier iterations stand
			both(std::string(k_tables) + R"JAI(
class Lut {
public:
	array<int> data = [4, 5, 6, 7];
	int at(int k) { int v = data[k]; if (v > 0) { return v; } array<int> s = [k]; return s[0]; }
}
function ratio(int a, int b) -> int { int q = a / b; if (q > 0) { return q; } array<int> s = [a, b]; return s[0] - s[1]; }
function grow(int a) -> int { int big = a * 4611686018427387904; if (big != 0) { return 1; } array<int> s = [a]; return s[0]; }
function run() -> string {
	fill();
	string out = "";
	int s = 0;
	try { for (int i = 0; i < 9; ++i) { s = s + hit(i, 1); } } catch (err) { out += "table:" + to_string(err) + " s=" + to_string(s) + "|"; }
	try { for (int i = 0; i < 40; ++i) { s = s + hit(1, i); } } catch (err) { out += "element:" + to_string(err) + " s=" + to_string(s) + "|"; }
	shared_ptr<Lut> lut = new Lut();
	try { for (int i = 0; i < 9; ++i) { s = s + lut.at(i); } } catch (err) { out += "member:" + to_string(err) + " s=" + to_string(s) + "|"; }
	shared_ptr<Lut> none = null;
	try { for (int i = 0; i < 3; ++i) { s = s + none.at(i); } } catch (err) { out += "null:" + to_string(err) + "|"; }
	try { for (int i = 3; i >= 0; --i) { s = s + ratio(12, i); } } catch (err) { out += "zero:" + to_string(err) + " s=" + to_string(s) + "|"; }
	try { for (int i = 0; i < 5; ++i) { s = s + grow(i); } } catch (err) { out += "overflow:" + to_string(err) + " s=" + to_string(s) + "|"; }
	return out + to_string(s) + " " + to_string(SLOW);
}
run();
)JAI", "", "the raising reads, caught");
			both(std::string(k_tables) + R"JAI(
function run() -> int { fill(); int s = 0; for (int i = 0; i < 9; ++i) { s = s + hit(i, 1); } return s; }
run();
)JAI", "throw:Array index 4 out of bounds for array of size 4", "an index out of range, uncaught: the trace names the callee's frame");
			both(std::string(k_tables) + R"JAI(
function run() -> int { fill(); int s = 0; for (int i = 0; i < 40; ++i) { s = s + hit(2, i); } return s; }
run();
)JAI", "throw:Array index 16 out of bounds for array of size 16", "an element out of range, uncaught: the trace names the callee's frame");
		});

		test("the_kinds_at_the_edge_of_the_proof", [this]() {
			// an untyped argument that is an int and later a float, a table whose rows are replaced by floats and then by strings, a row
			// replaced by another of the same kind: the path takes what it proved and the kept call answers for the rest
			both(R"JAI(
var ROWS = [[1, 2, 3, 4], [5, 6, 7, 8]];
array<array<int>> TYPED = [[1, 2, 3, 4], [-1, -1, -1, -1]];
function loose(int t, int p) -> int { auto& row = ROWS[t]; int m = row[p]; if (m >= 0) { return m; } array<int> s = [t, p]; return s[0] + s[1]; }
function typed(int t, int p) -> int { auto& row = TYPED[t]; int m = row[p]; if (m >= 0) { return m; } array<int> s = [t, p]; return 50 + s[0] + s[1]; }
function sum(int n) -> string {
	int s = 0;
	string out = "";
	try { for (int i = 0; i < n; ++i) { s = s + loose(i & 1, i & 3); } out = to_string(s); } catch (err) { out = "raised:" + to_string(err) + " s=" + to_string(s); }
	return out;
}
function sum_var(var v, int n) -> string {
	int s = 0;
	string out = "";
	try { for (int i = 0; i < n; ++i) { s = s + typed(v, i & 3); } out = to_string(s); } catch (err) { out = "raised:" + to_string(err) + " s=" + to_string(s); }
	return out;
}
function sum_typed(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + typed(i & 1, i & 3); } return s; }
function run() -> string {
	string out = sum(16) + "|";
	ROWS[1] = [0.5, 1.5, 2.5, 3.5];
	out += sum(16) + "|";
	ROWS[0] = ["a", "b", "c", "d"];
	out += sum(16) + "|";
	ROWS = [[9, 9, 9, 9], [8, 8, 8, 8]];
	out += sum(16) + "|";
	out += sum_var(0, 8) + "," + sum_var(1, 8) + "," + sum_var(1.0, 8) + "," + sum_var(0.5, 8) + "," + sum_var("x", 8) + "|";
	out += to_string(sum_typed(16)) + ",";
	TYPED[1] = [7, 7, 7, 7];
	out += to_string(sum_typed(16)) + ",";
	TYPED = [[3, 3, 3, 3], [2, -2, 2, -2]];
	out += to_string(sum_typed(16));
	return out;
}
run();
)JAI", "", "an untyped argument and a table whose rows change kind");
		});

		test("the_names_the_path_reads_are_the_callees", [this]() {
			// the caller holds a local, a parameter and a field named like what the path reads (a program-scope table, a namespace variable,
			// another class's field), and the callee a parameter named like a caller's local
			both(R"JAI(
array<int> TABLE = [3, -1, 5, -1, 7, -1, 9, -1];
int BIAS = 100;
namespace cfg { int floor = 2; function clamp(int v) -> int { int f = floor; if (v >= f) { return v; } array<int> s = [v, f]; return s[1] - s[0]; } }
function pick(int i) -> int { int m = TABLE[i]; if (m >= 0) { return m + BIAS; } array<int> s = [i, m]; return s[0] - s[1]; }
function shadow(int s, int n) -> int { int m = TABLE[n & 7]; if (m > s) { return m - s; } array<int> t = [s, n]; return t[0] + t[1]; }
class Other {
public:
	array<int> TABLE = [40, -1, 41, -1, 42, -1, 43, -1];
	int BIAS = 1000;
	int pick(int i) { int m = TABLE[i]; if (m >= 0) { return m + BIAS; } array<int> s = [i, m]; return s[0] - s[1] + BIAS; }
}
class Caller {
public:
	array<int> TABLE = [0, 0, 0, 0, 0, 0, 0, 0];
	int BIAS = 5;
	int floor = 50;
	int run(shared_ptr<Other> other, int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { s = s + pick(i & 7) + other.pick(i & 7) + cfg::clamp(i - 4) + shadow(s & 3, i); }
		return s;
	}
}
function locals(int n) -> int {
	array<int> TABLE = [1, 1, 1, 1, 1, 1, 1, 1];
	int BIAS = 7;
	int floor = 9;
	int m = 3;
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + pick(i & 7) + cfg::clamp(i - m) + shadow(m, i) + TABLE[i & 7] + BIAS + floor; }
	return s;
}
function params(array<int>& TABLE, int BIAS, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + pick(i & 7) + TABLE[i & 7] + BIAS; } return s; }
function run() -> string {
	Caller c = Caller();
	shared_ptr<Other> other = new Other();
	array<int> mine = [2, 2, 2, 2, 2, 2, 2, 2];
	return to_string(c.run(other, 24)) + " " + to_string(locals(24)) + " " + to_string(params(mine, 11, 24));
}
run();
)JAI", "", "names the caller shadows");
		});

		test("a_callee_redefined_and_a_recursion_through_the_kept_call", [this]() {
			// the callee declared again by a call the loop makes: the next call is the new function's; a callee that
			// calls itself past its path; a loop made of hits only still ends when its count does
			const setup_fn setup = [](engine& e) { e.add_function("declare_again", [host = &e]() { host->execute("function hit(int t, int p) -> int { return 1000 + t + p; }"); }); };
			both(std::string(k_tables) + R"JAI(
array<int> MEMO = [];
function fib(int n) -> int {
	int m = MEMO[n];
	if (m >= 0) { return m; }
	array<int> parts = [n - 1, n - 2];
	m = n < 2 ? n : fib(parts[0]) + fib(parts[1]);
	MEMO[n] = m;
	return m;
}
function swap(int i) { switch (i) { default: if (i == 37) { declare_again(); } } }
function run() -> string {
	fill();
	for (int i = 0; i < 40; ++i) { MEMO.push(-1); }
	int f = 0;
	for (int r = 0; r < 3; ++r) { for (int i = 0; i < 40; ++i) { f = (f + fib(i)) & 1048575; } }
	int s = 0;
	for (int i = 0; i < 64; ++i) { s = s + hit(i & 3, i & 15); swap(i); }
	int quiet = 0;
	for (int i = 0; i < 20000; ++i) { quiet = quiet + fib(i & 31); }
	return to_string(f) + " " + to_string(s) + " " + to_string(SLOW) + " " + to_string(quiet & 1048575);
}
run();
)JAI", "", "a callee redefined, a recursion, a loop of hits", setup);
		});

		test("a_breakpoint_on_a_line_of_the_path_stops_in_the_callee", [this]() {
			// a session armed from the start stops on the path's line at every call; armed by a host callback mid-loop it stops at a later call
			const std::string head =
				"array<int> TABLE = [3, 4, 5, 6, 7, 8, 9, 10];\n"
				"function pick(int i) -> int {\n"
				"  int m = TABLE[i];\n"
				"  if (m >= 0) { return m; }\n"
				"  array<int> s = [i, m];\n"
				"  return s[0] - s[1];\n"
				"}\n"
				"function run(int n) -> int {\n"
				"  int s = 0;\n"
				"  for (int i = 0; i < n; ++i) { if (i == 5) { arm(); } s = (s + pick(i & 7)) & 1048575; }\n"
				"  return s;\n"
				"}\n";
			std::string seen[2];
			for (int backend = 0; backend < 2; ++backend) {
				for (const bool from_start : { true, false }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(backend == 1 ? backend_type::vm : backend_type::interpreter);
					stdlib::register_all(*e);
					auto& dbg = e->debugger();
					std::vector<int> lines;
					dbg.set_on_stopped([&](const jai::debug::stop_info& s) { lines.push_back(s.line); if (from_start) { dbg.resume(); } else { dbg.set_enabled(false); } });
					jai::debug::controller* d = &dbg;
					e->add_function("arm", [d, from_start]() { if (!from_start) { d->set_breakpoints("<script>", {3}); d->set_enabled(true); } });
					if (from_start) { dbg.set_breakpoints("<script>", {3}); dbg.set_enabled(true); }
					const auto r = e->execute(head + (from_start ? "run(12);\n" : "run(20000);\n"));
					dbg.set_enabled(false);
					check_eq(from_start ? size_t(12) : size_t(1), lines.size(), std::string("the stops on the path's line, ") + (from_start ? "a session from the start" : "a session armed mid-loop") + (backend == 1 ? " [vm]" : " [interpreter]"));
					seen[backend] += std::to_string(r.as_int()) + ":" + std::to_string(lines.size()) + ":" + (lines.empty() ? std::string("-") : std::to_string(lines.front())) + ";";
				}
			}
			check_eq(seen[0], seen[1], "the stops on the path's line and the results");
		});

		test("a_budget_ends_a_loop_made_of_hits", [this]() {
			// the path makes no call, so the loop's own back edge is what polls the budget
			const char* program =
				"array<int> TABLE = [3, 4, 5, 6, 7, 8, 9, 10];\n"
				"function pick(int i) -> int { int m = TABLE[i]; if (m >= 0) { return m; } array<int> s = [i, m]; return s[0] - s[1]; }\n"
				"function spin(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = (s + pick(i & 7)) & 1048575; } return s; }\n";
			std::string seen[2];
			for (int backend = 0; backend < 2; ++backend) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend == 1 ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute(program);
				script_value fn = e->get_variable("spin");
				std::vector<script_value> warm{ script_value(static_cast<script_int>(64), e.get()) };
				auto warmed = fn.as_function()(warm);
				check_true(warmed.has_value() && warmed.value().as_int() == 416, "the warm call runs the loop");
				std::vector<script_value> big{ script_value(static_cast<script_int>(2000000000), e.get()) };
				e->execution_budget(0.00001);
				auto result = fn.as_function()(big);
				seen[backend] = result.has_value() ? std::to_string(result.value().as_int()) : std::string("throw:") + std::string(result.message());
			}
			check_true(seen[0].rfind("throw:", 0) == 0, "the interpreter raises the budget: " + seen[0]);
			check_eq(seen[0], seen[1], "the same budget text");
		});
	}
};

}
using leading_path_tests = jai::foundry::tests::leading_path_tests;
FOUNDRY_REGISTER(leading_path_tests)
