// A block's landing after a call keeps a site whose container is reached through a member or a scope name (a field array indexed in a
// method, `o.arr[i]`, an alias's source table) when reaching it again finds the same value cell holding the same array; anything the
// callee moved resolves every site again. Every case holds both backends to one text, proofs on and off, and under injected misses.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class landing_hold_tests : public suite {
public:
	landing_hold_tests() : suite("Landing Holds") {}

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

	outcome both(const std::string& script, const std::string& what, const setup_fn& setup = {}) {
		outcome proven;
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(false, script, proofs, 0, setup);
			const outcome vm = run_on(true, script, proofs, 0, setup);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(interp.text, vm.text, tag + ": both backends");
			if (proofs) { proven = vm; }
			check(interp.text.rfind("throw:", 0) != 0, tag + ": the script runs (" + interp.text + ")");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u, 7u }) { check_eq(interp.text, run_on(true, script, proofs, every, setup).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
		return proven;
	}

	// a grid whose field arrays its own methods and its holders index, a callee no graft takes, and what the callees may do to it
	static constexpr const char* k_grid = R"JAI(
int DEAD = 0;
int SEED = 1;
class Grid {
public:
	array<int> cells = [];
	array<int> weights = [];
	array<array<int>> tables = [];
	int tag = 0;
	Grid() {
		int seed = SEED;
		SEED = SEED + 2;
		tag = seed;
		for (int i = 0; i < 64; ++i) { cells.push((i * 7 + seed) & 15); weights.push((i * 3 + seed) & 7); }
		for (int t = 0; t < 4; ++t) { array<int> row = []; for (int p = 0; p < 8; ++p) { row.push(t * 8 + p + seed); } tables.push(row); }
	}
	~Grid() { DEAD = DEAD + 1; }
	int cost(int v) { array<int> s = [v, tag]; return s[0] + s[1]; }
	int sum(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { int c = cost(cells[i & 63]); s = s + c + weights[i & 63]; }
		return s;
	}
	int fill(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { weights[i & 63] = cost(i) & 7; s = s + weights[(i + 1) & 63]; }
		return s;
	}
	int rows(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { auto& row = tables[i & 3]; s = s + cost(row[i & 7]); }
		return s;
	}
}
function kept(int v) -> int { array<int> s = [v, 1]; return s[0] + s[1]; }
)JAI";

	void forge_tests() override {
		test("nothing_moved_resolves_nothing_again", [this]() {
			// a method over its own field arrays, a store into one, an alias of a field table's row, a handle's and a global's arrays: every
			// landing finds each container where the entry found it
			both(std::string(k_grid) + R"JAI(
Grid WORLD = Grid();
function through(shared_ptr<Grid> g, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int c = kept(g.cells[i & 63]); s = s + c + g.weights[(i * 5) & 63]; } return s; }
function over_world(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + kept(WORLD.cells[i & 63]); } return s; }
function run() -> string {
	Grid g = Grid();
	shared_ptr<Grid> h = new Grid();
	return to_string(g.sum(200)) + " " + to_string(g.fill(200)) + " " + to_string(g.rows(200)) + " " + to_string(through(h, 200)) + " " + to_string(over_world(200));
}
run();
)JAI", "nothing moved");
		});

		test("a_leading_path_that_never_hits_resolves_nothing_again", [this]() {
			// the path's alias takes a row of a field table on every iteration and its return never holds: each kept call's landing finds the
			// table and the other field arrays where the entry found them
			both(R"JAI(
array<array<int>> CHEAP = [[1, 2, 3, 4], [5, 6, 7, 8]];
class Feel {
public:
	array<array<int>> never = [];
	array<int> px = [];
	array<int> level = [];
	Feel() {
		for (int k = 0; k < 8; ++k) { array<int> row = []; for (int p = 0; p < 16; ++p) { row.push(-1); } never.push(row); }
		for (int k = 0; k < 64; ++k) { px.push((k * 5) & 63); level.push(1 + (k & 3)); }
	}
	int cold(int tint, int lv, int p) {
		auto& table = never[tint * 4 + lv];
		int m = table[p];
		if (m >= 0) { return m; }
		array<int>& r = CHEAP[lv & 1];
		return r[p & 3];
	}
	int pass(array<int>& pix) { int s = 0; for (int k = 0; k < px.size(); ++k) { int i = px[k]; pix[i] = cold(0, level[k], pix[i]); s = s + pix[i]; } return s; }
}
function run() -> string {
	Feel f = Feel();
	array<int> pix = [];
	for (int i = 0; i < 64; ++i) { pix.push(i & 15); }
	int s = 0;
	for (int r = 0; r < 6; ++r) { s = s + f.pass(pix); }
	return to_string(s);
}
run();
)JAI", "a leading path that never hits");
		});

		test("a_loop_headed_by_the_size_of_a_field_array", [this]() {
			// the head reads the size of a field array by its bare name, the class's own and an inherited one: nothing moved resolves nothing again;
			// the array replaced by a shorter one, grown and emptied by the callee ends the loop where the live size says
			both(std::string(k_grid) + R"JAI(
class Sized : Grid {
public:
	int all() { int s = 0; for (int k = 0; k < cells.size(); ++k) { int c = cost(cells[k]); s = s + c + weights[k]; } return s; }
}
class Deep : Sized {
public:
	int own(int v) { array<int> s = [v, 2]; return s[0] * s[1]; }
	int inherited() { int s = 0; for (int k = 0; k < weights.size(); ++k) { int c = own(weights[k]); s = s + c + cells[k]; } return s; }
}
function run() -> string {
	Sized g = Sized();
	Deep d = Deep();
	int s = 0;
	for (int r = 0; r < 4; ++r) { s = s + g.all() + d.inherited(); }
	return to_string(s);
}
run();
)JAI", "a size head, nothing moved");
			both(std::string(k_grid) + R"JAI(
class Resized : Grid {
public:
	int poke(int k, int v) {
		if (k == 10) { cells = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20]; }
		if (k == 15) { cells.push(77); cells.push(78); }
		if (k == 21) { cells = []; }
		array<int> s = [v, 1];
		return s[0] + s[1];
	}
	string all() { int s = 0; int n = 0; for (int k = 0; k < cells.size(); ++k) { int c = poke(k, cells[k]); s = s + c; n = n + 1; } return to_string(n) + ":" + to_string(s) + ":" + to_string(cells.size()); }
}
function run() -> string { Resized a = Resized(); string first = a.all(); a.cells = [5, 6, 7]; return first + " " + a.all(); }
run();
)JAI", "a size head, the array moved");
		});

		test("a_callee_that_replaces_grows_or_empties_the_array", [this]() {
			// the field array replaced, grown past the index the loop reads next, emptied and filled again; the alias's table given another
			// row and another table; each read after the call is of what the callee left
			both(std::string(k_grid) + R"JAI(
class Poked : Grid {
public:
	int poke(int i) {
		if (i == 20) { cells = []; for (int k = 0; k < 64; ++k) { cells.push(100 + k); } }
		if (i == 30) { weights.push(500); weights.push(501); }
		if (i == 40) { cells = []; }
		if (i == 41) { for (int k = 0; k < 64; ++k) { cells.push(200 + k); } }
		if (i == 50) { tables[(i + 1) & 3] = [900, 901, 902, 903, 904, 905, 906, 907]; }
		if (i == 55) { tables = [[1, 1, 1, 1, 1, 1, 1, 1], [2, 2, 2, 2, 2, 2, 2, 2], [3, 3, 3, 3, 3, 3, 3, 3], [4, 4, 4, 4, 4, 4, 4, 4]]; }
		array<int> s = [i, 1];
		return s[1];
	}
	string walk(int n) {
		int s = 0; int i = 0;
		string out = "";
		try {
			for (i = 0; i < n; ++i) {
				s = s + cells[i & 63] + poke(i);
				s = s + weights[weights.size() - 1];
				auto& row = tables[i & 3];
				s = s + row[i & 7] + poke(i + 1000);
				s = s + row[(i + 1) & 7];
			}
			out = "ok ";
		} catch (err) { out = "raised at " + to_string(i) + ": " + to_string(err) + " "; }
		return out + to_string(s);
	}
}
function run() -> string {
	Poked p = Poked();
	string a = p.walk(40);
	Poked q = Poked();
	return a + " | " + q.walk(64);
}
run();
)JAI", "a callee that replaces, grows and empties");
		});

		test("the_receiver_replaced_by_another_instance", [this]() {
			// through a reference the callee rebinds the handle to another instance of the class with its own arrays, to a subclass instance
			// that declares the field again, to a class whose field is a getter, to null; the first instance dies with the rebind
			both(std::string(k_grid) + R"JAI(
class Wide : Grid {
public:
	array<int> cells = [];
	Wide() { for (int i = 0; i < 64; ++i) { cells.push(1000 + i + tag); } }
}
int READS = 0;
class Lazy {
public:
	array<int> data = [];
	Lazy() { for (int i = 0; i < 64; ++i) { data.push(5000 + i); } }
	array<int> _get_cells() { READS = READS + 1; return data; }
}
function rebind_to(shared_ptr<Grid>& h, int i) -> int {
	if (i == 20) { h = new Grid(); }
	if (i == 40) { h = new Wide(); }
	array<int> s = [i, 2];
	return s[1];
}
function typed(int n) -> string {
	shared_ptr<Grid> g = new Grid();
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + g.cells[i & 63] + rebind_to(g, i); s = s + g.weights[i & 63]; }
	return to_string(s) + " dead " + to_string(DEAD);
}
function loosen(var& o, int i) -> int {
	if (i == 20) { o = new Wide(); }
	if (i == 30) { o = new Lazy(); }
	if (i == 44) { o = new Grid(); }
	if (i == 60) { o = null; }
	array<int> s = [i, 3];
	return s[1];
}
function loose(int n) -> string {
	var o = new Grid();
	int s = 0; int i = 0;
	try { for (i = 0; i < n; ++i) { s = s + o.cells[i & 63] + loosen(o, i); } } catch (err) { return "raised at " + to_string(i) + ": " + to_string(err) + " " + to_string(s) + " reads " + to_string(READS); }
	return to_string(s) + " reads " + to_string(READS);
}
function run() -> string { return typed(64) + " | " + loose(50) + " | " + loose(64) + " dead " + to_string(DEAD); }
run();
)JAI", "the receiver replaced");
		});

		test("the_field_set_to_another_kind_and_back", [this]() {
			// an untyped field holding an array becomes a map, a string, null and an array again between iterations
			both(R"JAI(
class Loose {
public:
	var data = [1, 2, 3, 4];
	int turn(int i) {
		if (i == 10) { data = {0: 10, 1: 20, 2: 30, 3: 40}; }
		if (i == 20) { data = [5, 6, 7, 8]; }
		if (i == 30) { data = "wxyz"; }
		if (i == 34) { data = [9, 9, 9, 9]; }
		if (i == 44) { data = null; }
		array<int> s = [i, 1];
		return s[1];
	}
	string walk(int from, int n) {
		string out = ""; int i = from;
		try { for (i = from; i < n; ++i) { out += to_string(data[i & 3]); out += turn(i) == 1 ? "," : "?"; } } catch (err) { out += " raised at " + to_string(i) + ": " + to_string(err); }
		return out;
	}
}
function run() -> string { Loose a = Loose(); string first = a.walk(0, 30); Loose b = Loose(); return first + " | " + b.walk(0, 48); }
run();
)JAI", "the field set to another kind and back");
		});

		test("a_host_function_replaces_the_array", [this]() {
			// the write path that is no script: a bound function assigns the global instance's field while the loop over it is a block
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_swap", [raw](script_int i) -> script_int {
					if (i == 20) { raw->execute("WORLD.cells = [70, 71, 72, 73, 74, 75, 76, 77];"); }
					if (i == 40) { raw->execute("WORLD = Grid();"); }
					return 1;
				});
			};
			both(std::string(k_grid) + R"JAI(
Grid WORLD = Grid();
function over_global(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + WORLD.cells[i & 7] + host_swap(i) + kept(i); } return s; }
function run() -> string { return to_string(over_global(64)) + " dead " + to_string(DEAD); }
run();
)JAI", "a host function replaces the array", setup);
		});

		test("a_loop_entered_by_its_row_reads_no_other_loops_record", [this]() {
			// two loops of one function: the first over a global array (a binding, restored from the loop's row at the next call's entry), the
			// second over a handle's field array (reach records, which the frame's site state still holds then). The first loop's call declares
			// a global and replaces the array: its landing finds the epoch moved and resolves again, reading no record the other loop wrote
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_fresh", [raw](script_int i) -> script_int {
					if (i == 12) { raw->execute("int FRESH = 5; G = [100, 200, 300, 400, 500, 600, 700, 800];"); }
					return i & 3;
				});
			};
			for (const char* second : { "b.cells[j] = c; s = s + c;", "b.cells[j] = c; s = s + b.cells[j];", "s = s + b.cells[j]; b.cells[j] = c;", "s = s + b.cells[j] + c;" }) {
				both(std::string(R"JAI(
class Box { public: array<int> cells = [1, 2, 3, 4, 5, 6, 7, 8]; }
array<int> G = [10, 20, 30, 40, 50, 60, 70, 80];
function pass(shared_ptr<Box> b, int round) -> int {
	int s = 0;
	for (int i = 0; i < 8; ++i) { int c = host_fresh(round * 8 + i); s = s + G[i] + c; }
	for (int j = 0; j < 8; ++j) { int c = host_fresh(100 + j); )JAI") + second + R"JAI( }
	return s;
}
function run() -> int { shared_ptr<Box> b = make_shared<Box>(Box()); int s = pass(b, 0); s = s + pass(b, 1); s = s + pass(b, 2); return s; }
run();
)JAI", std::string("another loop's record (") + second + ")", setup);
			}
		});

		// a door call's landing re-checks nothing when nothing the function it entered (or anything that calls) writes reaches past its own frame;
		// every way a callee can change what the block holds keeps the landing's checks
		test("a_quiet_callee_lands_without_its_checks", [this]() {
			both(std::string(k_door) + R"JAI(
function helper(int i) -> int { array<int> s = [i, A[i & 7]]; return s[1] - G; }
function quiet(int i) -> int { array<int> s = [i, 1]; int t = 0; for (int k = 0; k < 3; ++k) { t = t + helper(i + k); } return s[1] + t - t; }
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + quiet(i); } return s; }
function run() -> string { return to_string(walk(64)) + " " + to_string(walk(32)); }
run();
)JAI", "a quiet callee");
		});

		test("one_walk_a_callee_body_and_epoch", [this]() {
			// a dozen call sites of one block enter one body and two more enter another: the proof walks each body once an epoch, however
			// many sites land, how often, and wherever their descriptors sit in memory
			std::string script = std::string(k_door) + R"JAI(
function pure_a(int i) -> int { array<int> s = [i, A[i & 7]]; return s[1] - G; }
function pure_b(int i) -> int { array<int> s = [i, 2]; return s[0] + s[1] - i; }
function walk(int n) -> int {
	int s = 0;
	for (int i = 0; i < n; ++i) {
		s = s + G + A[i & 7];
)JAI";
			for (int k = 0; k < 12; ++k) { script += "\t\ts = s + pure_a(i + " + std::to_string(k) + ");\n"; }
			script += "\t\ts = s + pure_b(i) + pure_b(i + 1);\n\t}\n\treturn s;\n}\nfunction run() -> string { return to_string(walk(60)) + \" \" + to_string(walk(25)); }\nrun();\n";
			both(script, "a dozen sites over one body");
		});

		test("a_function_value_rebound_between_calls", [this]() {
			// the block calls a global function value: quiet over the first lambda; rebound with no definition to one that writes what the block
			// holds, its body is not the one the call's verdict names, so the landings check again
			const outcome vm = both(std::string(k_door) + R"JAI(
function F = [](int i) -> int { array<int> s = [i, 1]; return s[1]; };
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + F(i); } return s; }
function run() -> string {
	string out = to_string(walk(20));
	F = [](int i) -> int { if (i == 7) { G = G + 100; A = [10, 20, 30, 40, 50, 60, 70, 80]; } array<int> s = [i, 1]; return s[1]; };
	return out + " " + to_string(walk(20)) + " G " + to_string(G);
}
run();
)JAI", "a function value rebound");
			check(vm.text.find(" G 101") != std::string::npos, "a function value rebound: the second walk sees the write (" + vm.text + ")");
		});

		test("a_lambda_minted_again_where_a_quiet_one_was", [this]() {
			// a file two units include mints its capture-free lambda once per unit: each round the block lands quiet over one unit's mint, the
			// site caches a general function, the other unit's mint frees the first, and the writer's mint may take its address; the verdict is
			// the body's, so a writer at a quiet lambda's old address still checks
			const std::filesystem::path lib = jai::foundry::test_temp_directory() / "landing_two_unit_factory.jai";
			std::ofstream(lib) << "function make_quiet() -> function { return [](int i) -> int { array<int> s = [i, 1]; return s[1]; }; }\n"
			                      "function make_writer() -> function { return [](int i) -> int { if (i >= 1) { G = G + 1; A[0] = A[0] + 1; } array<int> s = [i, 1]; return s[1]; }; }\n";
			const std::string inc = "include \"" + lib.generic_string() + "\"; ";
			const setup_fn units = [inc](engine& e) {
				e.execute(std::string(k_door) + "function F = [](int i) -> int { return 1; };"
				          " function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + F(i); } return s; }"
				          " function gen(int i) -> int { int k = i; auto g = [&k]() -> int { return k; }; return g() * 0 + 1; }");
				e.execute(inc + "function QA = make_quiet; function WA = make_writer;");
				e.execute(inc + "function QB = make_quiet; function WB = make_writer;");
			};
			both(R"JAI(
function run(int rounds) -> string {
	int total = 0;
	for (int r = 0; r < rounds; ++r) {
		bool a = (r & 1) == 0;
		F = a ? QA() : QB();
		total = total + walk(3);
		F = gen;
		total = total + walk(1);
		function other = a ? QB() : QA();
		F = a ? WB() : WA();
		total = total + walk(4);
		other = gen;
	}
	return to_string(total) + " G " + to_string(G) + " A0 " + to_string(A[0]);
}
run(200);
)JAI", "a lambda minted again where a quiet one was", units);
		});

		test("a_callee_that_writes_what_the_block_holds", [this]() {
			// the held global assigned, the held array replaced and grown, directly and two calls down; a by-reference parameter over the block's
			// local array; each landing reads again and every read after it is of what the callee left
			const char* const scripts[] = {
				R"JAI(
function poke(int i) -> int {
	if (i == 7) { G = G + 100; }
	if (i == 20) { A = [10, 20, 30, 40, 50, 60, 70, 80]; }
	if (i == 30) { A.push(7); A[2] = 99; }
	array<int> s = [i, 1]; return s[1];
}
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + poke(i); } return s; }
function run() -> string { return to_string(walk(40)) + " G " + to_string(G); }
run();
)JAI",
				R"JAI(
function deep(int i) -> int { if (i == 9) { G = G * 3; A = [7, 7, 7, 7, 7, 7, 7, 7]; } array<int> s = [i, 2]; return s[1]; }
function middle(int i) -> int { array<int> s = [i, 1]; return deep(i) + s[1]; }
function poke(int i) -> int { array<int> s = [i, 1]; return middle(i) - s[1]; }
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + poke(i); } return s; }
function run() -> string { return to_string(walk(40)) + " G " + to_string(G); }
run();
)JAI",
				R"JAI(
function grow(array<int>& a, int i) -> int { if (i == 9) { a = [5, 5, 5, 5, 5, 5, 5, 5]; } if (i == 15) { a[3] = 77; } array<int> s = [i, 1]; return s[1]; }
function walk(int n) -> int { array<int> loc = [1, 2, 3, 4, 5, 6, 7, 8]; int s = 0; for (int i = 0; i < n; ++i) { s = s + loc[i & 7] + grow(loc, i); } return s; }
function run() -> string { return to_string(walk(40)); }
run();
)JAI",
				R"JAI(
class Box { public: array<int> cells = [1, 2, 3, 4, 5, 6, 7, 8]; int tag = 0; }
shared_ptr<Box> BOX = make_shared<Box>(Box());
function swap_cells(shared_ptr<Box> b, int i) -> int { if (i == 6) { b.cells = [4, 4, 4, 4, 4, 4, 4, 4]; } if (i == 12) { b.cells[1] = 50; } array<int> s = [i, 1]; return s[1]; }
function poke_global(int i) -> int { array<int>& r = A; if (i == 8) { r = [6, 6, 6, 6, 6, 6, 6, 6]; } if (i == 14) { r[0] = 60; } array<int> s = [i, 1]; return s[1]; }
function walk(int n) -> int {
	shared_ptr<Box> b = BOX;
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + b.cells[i & 7] + A[i & 7] + swap_cells(b, i) + poke_global(i); }
	return s;
}
function run() -> string { return to_string(walk(40)); }
run();
)JAI",
				R"JAI(
class Canvas { public: array<int> px = [1, 2, 3, 4, 5, 6, 7, 8]; }
class Box { public: array<int> cells = [1, 2, 3, 4, 5, 6, 7, 8]; }
shared_ptr<Box> BOX = make_shared<Box>(Box());
function swap_px(Canvas& c, int i) -> int { if (i == 5) { c.px = [9, 9, 9, 9, 9, 9, 9, 9]; } array<int> s = [i, 1]; return s[1]; }
function through_local(int i) -> int { shared_ptr<Box> h = BOX; if (i == 7) { h.cells = [3, 3, 3, 3, 3, 3, 3, 3]; } if (i == 11) { h.cells[2] = 70; } array<int> s = [i, 1]; return s[1]; }
function walk(int n) -> int { Canvas c = Canvas(); int s = 0; for (int i = 0; i < n; ++i) { s = s + c.px[i & 7] + swap_px(c, i); c.px[(i + 3) & 7] = i; } return s + c.px[0]; }
function walk_box(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + BOX.cells[i & 7] + through_local(i); } return s; }
function run() -> string { return to_string(walk(30)) + " " + to_string(walk_box(30)); }
run();
)JAI",
			};
			const char* const what[] = { "a callee assigns the held global and array", "two calls down", "through a reference parameter", "through a handle and a reference local",
			                             "a field through a T& parameter, a handle a local takes from a global" };
			for (size_t k = 0; k < 5; ++k) {
				both(std::string(k_door) + scripts[k], what[k]);
			}
		});

		test("a_callee_that_reaches_script_the_summary_cannot_see", [this]() {
			// a function value the callee calls (a lambda over the block's own local, held by a global), a host function that calls script: the
			// summary is opaque, so every landing checks
			both(std::string(k_door) + R"JAI(
function HOOK = [](int i) -> int { return 0; };
function poke(int i) -> int { int r = HOOK(i); array<int> s = [i, 1]; return s[1] + r; }
function walk(int n) -> int {
	array<int> loc = [1, 2, 3, 4, 5, 6, 7, 8];
	HOOK = [&loc](int i) -> int { if (i == 11) { loc = [9, 9, 9, 9, 9, 9, 9, 9]; G = G + 50; } return 0; };
	int s = 0;
	for (int i = 0; i < n; ++i) { s = s + G + loc[i & 7] + A[i & 7] + poke(i); }
	return s;
}
function run() -> string { return to_string(walk(40)) + " G " + to_string(G); }
run();
)JAI", "a captured lambda");
			const setup_fn setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("host_poke", [raw](script_int i) -> script_int {
					if (i == 13) { raw->get_variable("bump").as_function()({raw->make_value(int64_t{i})}); }
					return 1;
				});
			};
			both(std::string(k_door) + R"JAI(
function bump(int i) -> int { G = G + 1000; A = [1, 1, 1, 1, 1, 1, 1, 1]; return 0; }
function poke(int i) -> int { int r = host_poke(i); array<int> s = [i, 1]; return s[1] + r; }
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + poke(i); } return s; }
function run() -> string { return to_string(walk(40)) + " G " + to_string(G); }
run();
)JAI", "a host function that calls script", setup);
		});

		test("a_reload_between_calls_moves_the_verdict", [this]() {
			// the callee's callee defined again between two runs to write the held global: the verdict made for the first definition is not the
			// second's, whichever function of the call tree the definition moved
			const std::string first = std::string(k_door) + R"JAI(
function inner(int i) -> int { array<int> s = [i, 1]; return s[1]; }
function poke(int i) -> int { array<int> s = [i, 1]; return inner(i) + s[0] - i; }
function walk(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + poke(i); } return s; }
function run() -> string { return to_string(walk(40)) + " G " + to_string(G); }
)JAI";
			const char* const second = "function inner(int i) -> int { if (i == 5) { G = G + 1000; A = [2, 2, 2, 2, 2, 2, 2, 2]; } array<int> s = [i, 1]; return s[1]; }";
			std::string texts[2];
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				std::string text;
				try {
					e->execute(first);
					text = e->execute("run();").to_string();
					e->execute(second);
					text += " | " + e->execute("run();").to_string();
				} catch (const std::exception& ex) { text = std::string("throw:") + ex.what(); }
				texts[vm ? 1 : 0] = text;
			}
			check_eq(texts[0], texts[1], "a reload between calls: both backends");
		});
	}

	// a block over a global scalar and a global array whose call takes the lean door (a callee no graft takes and no raw entry admits)
	static constexpr const char* k_door = R"JAI(
int G = 1;
array<int> A = [3, 1, 4, 1, 5, 9, 2, 6];
)JAI";
};

}
using landing_hold_tests = jai::foundry::tests::landing_hold_tests;
FOUNDRY_REGISTER(landing_hold_tests)
