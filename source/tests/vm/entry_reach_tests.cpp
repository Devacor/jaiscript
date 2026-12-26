// A block's entry stands on what the loop's last resolution found: the loop its frame entered last re-enters on the frame's own site
// state, any other entry on the loop's row. Every site is reached again along the path that resolution recorded (a frame slot, a binding,
// a member or a scope name, the iteration state) and holds the node it names now when the resolution would take it: another bucket under
// a range, another instance behind a member site, another receiver's field array, another table under an alias; a method's row is kept
// per receiver class, a store or a push whose array is another one stands by the resolution's own rules, and an element push reads its
// source again. Every case that
// changes what a row stands on between two entries holds the interpreter, the vm, the vm without proofs and the vm-reference backend to
// one result, and the vm again under the miss lever where the build has it.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class entry_reach_tests : public suite {
public:
	entry_reach_tests() : suite("Entry Reach") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	// the first step defines the unit at a virtual path; "reload:" runs that unit again with new source; any other step is its own execute.
	// host_run(source) executes source from inside a script call
	static std::string run(backend a_which, const std::vector<std::string>& a_steps, uint32_t a_miss_every = 0, size_t a_workers = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		e->disable(jai::permissions::filesystem);
		if (a_workers != 0) { e->parallel_thread_count(a_workers); }
		engine* raw = e.get();
		e->add_function("host_run", [raw](const std::string& a_source) -> script_int { raw->execute(a_source); return 1; });
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		const std::string path = "D:/virtual/entry_reach/unit.jai";
		std::string result;
		for (size_t i = 0; i < a_steps.size(); ++i) {
			const std::string& step = a_steps[i];
			if (i != 0) { result += " || "; }
			try {
				script_value v = i == 0 ? e->execute_file_source(path, step)
					: step.rfind("reload:", 0) == 0 ? e->execute_file_source(path, step.substr(7))
					: e->execute(step);
				result += v.to_string();
			} catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
		}
		return result;
	}

	// every backend gives the interpreter's results, which are `expected` (the steps' values joined by " || ")
	void same_everywhere(const std::vector<std::string>& a_steps, const std::string& a_expected, const std::string& a_what, size_t a_workers = 0) {
		const std::string reference = run(backend::interpreter, a_steps, 0, a_workers);
		check_eq(a_expected, reference, a_what + " (interpreter)");
		check_eq(reference, run(backend::vm, a_steps, 0, a_workers), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_steps, 0, a_workers), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_steps, 0, a_workers), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_steps, every, a_workers), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	// field arrays their own methods index; K takes the memory a replaced array gave back
	static constexpr const char* k_grid = R"JAI(
array<int> K = [0];
class Grid {
public:
	array<int> cells = [1, 2, 3, 4, 5, 6, 7, 8];
	int sum(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += cells[i]; } return s; }
	int fill(int v) { for (int i = 0; i < 8; ++i) { cells[i] = v + i; } return cells[7] + cells[0]; }
	int count() { int n = 0; for (int k = 0; k < cells.size(); ++k) { n += 2; } return n; }
	int replace() { cells = [10, 20, 30, 40, 50, 60, 70, 80]; K = [100, 200, 300, 400, 500, 600, 700, 800]; return 0; }
	int grow() { cells = [10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120]; K = [100, 200, 300, 400, 500, 600, 700, 800]; return 0; }
	int drop() { cells = []; K = [100, 200, 300, 400, 500, 600, 700, 800]; return 0; }
	string all() { return to_string(sum(cells.size())) + "/" + to_string(count()) + "/" + to_string(fill(3)); }
	// the outer loop stays on the general form (its try), so the inner loop's block is entered once per pass of one call
	string passes(int n, int at, int how) {
		int s = 0; string t = "";
		for (int r = 0; r < n; ++r) {
			try { t = t + "x"; } catch (e) { t = "?"; }
			if (r == at) { switch (how) { case 1: replace(); break; case 2: grow(); break; case 3: cells = [5, 5, 5, 5, 5, 5, 5, 5]; break; case 4: host_run("G.replace();"); break; default: break; } }
			for (int i = 0; i < 8; ++i) { s += cells[i]; cells[i] = cells[i] + 1; }
			for (int k = 0; k < cells.size(); ++k) { s += 1; }
		}
		return to_string(s) + t + to_string(cells);
	}
}
)JAI";

	void forge_tests() override {
		test("a_methods_loops_over_its_fields_enter_by_their_rows", [this]() {
			// each call of a method is a new frame: its loops enter by their rows, kept under the receiver's class
			const std::vector<std::string> steps = { std::string(k_grid) + R"JAI(
Grid G = Grid();
int total = 0;
for (int r = 0; r < 40; ++r) { total += G.sum(8) + G.fill(r) + G.count(); }
to_string(total);
)JAI" };
			same_everywhere(steps, "9536", "three field loops, forty calls each");
		});

		test("the_loop_a_method_entered_last_enters_again_on_its_records", [this]() {
			const std::vector<std::string> steps = { std::string(k_grid) + "Grid G = Grid();\nG.passes(40, 1000, 0);\n" };
			same_everywhere(steps, "8000xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx[41, 42, 43, 44, 45, 46, 47, 48]", "two inner loops of one call, forty passes");
		});

		test("a_field_array_changed_between_two_calls_is_read_as_it_stands", [this]() {
			same_everywhere({ std::string(k_grid) + R"JAI(
Grid G = Grid();
string out = "";
for (int r = 0; r < 3; ++r) { out = out + G.all() + " "; }
G.replace();
for (int r = 0; r < 3; ++r) { out = out + G.all() + " "; }
G.grow();
for (int r = 0; r < 3; ++r) { out = out + G.all() + " "; }
G.drop();
out = out + to_string(G.count()) + " ";
try { out = out + to_string(G.sum(8)); } catch (e) { out = out + "raised: " + to_string(e); }
out;
)JAI" }, "36/16/13 52/16/13 52/16/13 360/16/13 52/16/13 52/16/13 780/24/13 472/24/13 472/24/13 0 raised: Array index 0 out of bounds for array of size 0", "replaced, grown and emptied between calls");
		});

		test("a_field_array_changed_between_two_entries_of_one_call_is_read_as_it_stands", [this]() {
			const char* expected[] = { "2268xxxxxxxx[15, 25, 35, 45, 55, 65, 75, 85]", "2288xxxxxxxx[15, 25, 35, 45, 55, 65, 75, 85, 90, 100, 110, 120]", "668xxxxxxxx[10, 10, 10, 10, 10, 10, 10, 10]", "2268xxxxxxxx[15, 25, 35, 45, 55, 65, 75, 85]" };
			for (int how = 1; how <= 4; ++how) {
				const std::string call = "G.passes(8, 3, " + std::to_string(how) + ");\n";
				same_everywhere({ std::string(k_grid) + "Grid G = Grid();\nG.passes(8, 1000, 0);\n" + call }, expected[how - 1], "a change between two passes, kind " + std::to_string(how));
			}
		});

		test("another_receiver_and_a_subclass_that_declares_the_field_again", [this]() {
			same_everywhere({ std::string(k_grid) + R"JAI(
class Sub : Grid { public: array<int> cells = [7, 7, 7, 7, 7, 7, 7, 7]; }
Grid A = Grid();
Grid B = Grid();
B.replace();
Sub S = Sub();
string out = "";
for (int r = 0; r < 6; ++r) {
	if (r % 2 == 0) { out = out + A.all() + " "; } else { out = out + B.all() + " "; }
	if (r % 3 == 0) { out = out + S.all() + " "; }
}
out + to_string(A.cells) + to_string(B.cells) + to_string(S.cells);
)JAI" }, "36/16/13 56/16/13 360/16/13 52/16/13 52/16/13 52/16/13 52/16/13 52/16/13 [3, 4, 5, 6, 7, 8, 9, 10][3, 4, 5, 6, 7, 8, 9, 10][3, 4, 5, 6, 7, 8, 9, 10]", "two receivers and a subclass");
		});

		test("a_name_a_method_reads_as_a_global_is_a_field_of_another_receiver", [this]() {
			// the row a Reader's frame keeps binds TABLE and SCALE in the environment; a Shadow's frame reads its own fields
			same_everywhere({ R"JAI(
array<int> TABLE = [1, 2, 3, 4, 5, 6, 7, 8];
int SCALE = 2;
class Reader {
public:
	int read() { int s = 0; for (int i = 0; i < 8; ++i) { s += TABLE[i] * SCALE; } return s; }
	int write(int v) { for (int i = 0; i < 8; ++i) { TABLE[i] = v + i; } return TABLE[7]; }
}
class Shadow : Reader { public: array<int> TABLE = [100, 200, 300, 400, 500, 600, 700, 800]; int SCALE = 3; }
Reader R = Reader();
Shadow S = Shadow();
string out = "";
for (int r = 0; r < 6; ++r) {
	out = out + to_string(R.read()) + " ";
	if (r % 2 == 1) { out = out + to_string(S.read()) + " " + to_string(S.write(r)) + " "; }
	if (r == 3) { out = out + to_string(R.write(50)) + " "; }
}
out + to_string(TABLE) + to_string(S.TABLE);
)JAI" }, "72 72 10800 8 72 72 108 10 57 856 856 156 12 [50, 51, 52, 53, 54, 55, 56, 57][5, 6, 7, 8, 9, 10, 11, 12]", "a subclass's fields named as the base's globals");
		});

		test("a_reload_that_moves_a_field_ends_the_methods_rows", [this]() {
			same_everywhere({ R"JAI(
array<int> TABLE = [1, 2, 3, 4, 5, 6, 7, 8];
class Reader {
public:
	array<int> cells = [10, 20, 30, 40, 50, 60, 70, 80];
	int read() { int s = 0; for (int i = 0; i < 8; ++i) { s += TABLE[i] + cells[i]; } return s; }
}
Reader R = Reader();
function reads() -> string { string out = ""; for (int r = 0; r < 4; ++r) { out = out + to_string(R.read()) + " "; } return out; }
reads();
)JAI", "reads();", R"JAI(reload:
array<int> TABLE = [1, 2, 3, 4, 5, 6, 7, 8];
class Reader {
public:
	array<int> TABLE = [1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000];
	array<int> cells = [10, 20, 30, 40, 50, 60, 70, 80];
	int read() { int s = 0; for (int i = 0; i < 8; ++i) { s += TABLE[i] + cells[i]; } return s; }
}
Reader R = Reader();
function reads() -> string { string out = ""; for (int r = 0; r < 4; ++r) { out = out + to_string(R.read()) + " "; } return out; }
reads();
)JAI", "reads();" }, "396 396 396 396  || 396 396 396 396  || 36360 36360 36360 36360  || 36360 36360 36360 36360 ", "a class reloaded with a field named as the global its method read");
		});

		test("a_field_reference_held_across_a_reload_that_moves_its_field_reads_the_field_again", [this]() {
			// the reference's slot memo names the old field shape: the entry does not take it as a live field, the read finds the field again
			const std::string v1 = R"JAI(
class Lights { public: array<float> grid = [0.5, 1.0, 1.5, 2.0]; }
Lights L = Lights();
auto& LG = L.grid;
function total(int n) -> string { auto& lg = LG; float s = 0.0; for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } return to_string(s); }
total(8);
)JAI";
			const std::string v2 = R"JAI(reload:
class Lights { public: int added = 7; array<float> grid = [0.5, 1.0, 1.5, 2.0]; }
Lights L = Lights();
auto& LG = L.grid;
function total(int n) -> string { auto& lg = LG; float s = 0.0; for (int i = 0; i < n; ++i) { s += lg[(i * 3 + 1) & 3]; } return to_string(s); }
total(8);
)JAI";
			same_everywhere({ v1, "total(8) + \" \" + total(12);", v2, "total(8) + \" \" + total(12);" }, "10.0 || 10.0 15.0 || 10.0 || 10.0 15.0", "a field reference across a reload that adds a field ahead of it");
		});

		test("a_row_entry_then_a_callee_that_replaces_the_field", [this]() {
			// the second and third calls enter by the row; the landing after the callee compares the row's records with what it reaches
			same_everywhere({ std::string(k_grid) + R"JAI(
int ARMED = 0;
class Walker : Grid {
public:
	int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { int a = swap(i); s += cells[i] + a; } return s; }
	int steps() { int s = 0; for (int k = 0; k < cells.size(); ++k) { int a = swap(k); s += a + 1; } return s; }
	int put(int v) { for (int i = 0; i < 8; ++i) { int a = swap(i); cells[i] = v + a; } return cells[6]; }
}
Walker W = Walker();
function swap(int i) -> int { if (ARMED == 1 && i == 5) { W.replace(); } if (ARMED == 2 && i == 5) { W.grow(); } return i; }
string out = to_string(W.walk(8)) + " " + to_string(W.walk(8)) + " ";
ARMED = 1;
out = out + to_string(W.walk(8)) + " ";
ARMED = 0;
out = out + to_string(W.walk(8)) + " " + to_string(W.steps()) + " " + to_string(W.steps()) + " ";
ARMED = 2;
out = out + to_string(W.steps()) + " ";
ARMED = 0;
out = out + to_string(W.steps()) + " " + to_string(W.put(1)) + " " + to_string(W.put(2)) + " ";
ARMED = 1;
out = out + to_string(W.put(3)) + " ";
ARMED = 0;
out + to_string(W.put(4)) + " " + to_string(W.cells) + to_string(K);
)JAI" }, "64 64 253 388 36 36 78 78 7 8 9 10 [4, 5, 6, 7, 8, 9, 10, 11][100, 200, 300, 400, 500, 600, 700, 800]", "a door callee replaces the array a row's records name");
		});

		test("another_loop_of_the_function_changes_what_the_first_stands_on", [this]() {
			same_everywhere({ R"JAI(
class Pair {
public:
	array<int> cells = [1, 2, 3, 4, 5, 6, 7, 8];
	array<int> spare = [9, 9, 9, 9, 9, 9, 9, 9];
	string run(int n) {
		int s = 0; string t = "";
		for (int r = 0; r < n; ++r) {
			try { t = t + "x"; } catch (e) { t = "?"; }
			for (int i = 0; i < 8; ++i) { s += cells[i]; }
			for (int j = 0; j < 2; ++j) { if (r == 2 && j == 1) { cells = [100, 200, 300, 400, 500, 600, 700, 800]; } spare[j] = spare[j] + cells[j]; }
			for (int k = 0; k < 3; ++k) { cells.push(k); }
		}
		return to_string(s) + t + to_string(cells.size()) + to_string(spare);
	}
}
Pair P = Pair();
P.run(6) + P.run(2);
)JAI" }, "10908xxxxxx20[312, 813, 9, 9, 9, 9, 9, 9]7200xx26[512, 1213, 9, 9, 9, 9, 9, 9]", "a loop that replaces and a loop that grows the first loop's array");
		});

		test("an_element_push_holds_its_source_and_follows_its_receiver", [this]() {
			const std::string defs = R"JAI(
var PAL = ["a", "b", "c", "d"];
function emit(var& out, int n) -> int { for (int i = 0; i < n; ++i) { out.push(PAL[i & 3]); out.push("-"); } return out.size(); }
function row(int y) -> string { array<string> parts = []; for (int x = 0; x < 12; ++x) { parts.push(PAL[(x + y) & 3]); } return parts.join(""); }
)JAI";
			const std::vector<std::string> rows = { defs + "string all = \"\";\nfor (int y = 0; y < 40; ++y) { all = all + row(y); }\nall.size();\n" };
			same_everywhere(rows, "480", "a new receiver every call");
			same_everywhere({ defs + R"JAI(
var x = [];
var y = [];
string out = to_string(emit(x, 6)) + " " + to_string(emit(y, 5)) + " ";
PAL = ["p", "q", "r", "s", "t"];
out = out + to_string(emit(x, 6)) + " ";
array<array<int>> z = [[1]];
try { out = out + to_string(emit(z, 3)); } catch (e) { out = out + "raised: " + to_string(e); }
PAL = [1, 2, 3, 4];
array<int> w = [];
out = out + " " + to_string(emit(y, 3)) + " ";
try { out = out + to_string(emit(w, 3)); } catch (e) { out = out + "raised: " + to_string(e); }
out + to_string(x) + to_string(y) + to_string(z) + to_string(w);
)JAI" }, "12 10 24 raised: Cannot push 'string' to array<array<int>> 16 raised: Cannot push 'string' to array<int>[\"a\", \"-\", \"b\", \"-\", \"c\", \"-\", \"d\", \"-\", \"a\", \"-\", \"b\", \"-\", \"p\", \"-\", \"q\", \"-\", \"r\", \"-\", \"s\", \"-\", \"p\", \"-\", \"q\", \"-\"][\"a\", \"-\", \"b\", \"-\", \"c\", \"-\", \"d\", \"-\", \"a\", \"-\", 1, \"-\", 2, \"-\", 3, \"-\"][[1]][1]", "the source replaced and a receiver that converts");
		});

		test("a_store_that_moved_onto_a_pinned_table_or_a_converting_array_resolves_again", [this]() {
			same_everywhere({ R"JAI(
var T = [[1, 2], [3, 4], [5, 6]];
function mix(var& out, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { var& row = T[i % 3]; s += row[1]; out[i] = s + i; } return s; }
function fill(var& a, int n) -> int { for (int i = 0; i < n; ++i) { a[i] = i + 7; } return n; }
var x = [0, 0, 0, 0, 0, 0];
var y = [0, 0, 0, 0, 0, 0];
string out = to_string(mix(x, 6)) + " " + to_string(mix(y, 6)) + " " + to_string(mix(x, 6)) + " ";
try { out = out + to_string(mix(T, 3)); } catch (e) { out = out + "raised: " + to_string(e); }
out = out + " " + to_string(fill(x, 6)) + " " + to_string(fill(y, 6)) + " ";
array<array<int>> z = [[1], [2], [3]];
try { out = out + to_string(fill(z, 3)); } catch (e) { out = out + "raised: " + to_string(e); }
array<float> fl = [0.5, 0.5, 0.5];
out = out + " " + to_string(fill(fl, 3));
out + to_string(x) + to_string(y) + to_string(T) + to_string(z) + to_string(fl);
)JAI" }, "24 24 24 12 6 6 raised: Cannot assign 'int' to element of type 'array<int>' 3[7, 8, 9, 10, 11, 12][7, 8, 9, 10, 11, 12][2, 7, 14][[1], [2], [3]][7.0, 8.0, 9.0]", "a store whose array is the alias's table, then a typed table, then a float buffer");
		});

		test("a_lanes_loops_enter_by_the_workers_rows", [this]() {
			const std::string defs = R"JAI(
array<string> PAL = [];
for (int i = 0; i < 16; ++i) { PAL.push("c" + to_string(i)); }
array<int> PIX = [];
for (int i = 0; i < 256; ++i) { PIX.push((i * 7) % 16); }
function row(int y) -> string {
	array<string> parts = [];
	int last = -1;
	for (int x = 0; x < 16; ++x) { int p = PIX[y * 16 + x]; if (p != last) { parts.push(PAL[p]); last = p; } parts.push(" "); }
	return parts.join("");
}
array<int> ys = [];
for (int i = 0; i < 16; ++i) { ys.push(i); }
function serial() -> string { string all = ""; for (int y : ys) { all = all + row(y); } return all; }
function lanes() -> string { var out = parallel_transform(ys, row); string all = ""; for (auto v : out) { all = all + v; } return all; }
)JAI";
			const std::string regions = "string seen = \"\";\nfor (int r = 0; r < 6; ++r) { seen = lanes(); }\nto_string(seen == serial()) + \" \" + to_string(seen.size());\n";
			const std::string changed = regions + "PIX[5] = 3;\nPAL = [\"p\", \"q\", \"r\", \"s\", \"t\", \"u\", \"v\", \"w\", \"x\", \"y\", \"z\", \"0\", \"1\", \"2\", \"3\", \"4\", \"5\"];\nseen = lanes();\nto_string(seen == serial()) + \" \" + seen;\n";
			for (const size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = " (" + std::to_string(workers) + " workers)";
				same_everywhere({ defs + regions }, "true 864", "six regions over one table" + tag, workers);
				// a region of several lanes moves each worker's environment epoch, so a worker's first entry of a region resolves; its others enter by its row
				same_everywhere({ defs + changed }, "true p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y p w 3 u 1 s z q x 4 v 2 t 0 r y ", "the tables changed between two regions" + tag, workers);
			}
		});

		test("a_range_over_another_container_at_each_entry_stands_on_its_sites", [this]() {
			// the inner block is entered once per bucket: the range's container is another array each time, `e` another element per entity
			const std::string defs = R"JAI(
class Entity { public: int x = 0; int y = 0; Entity(int a_x, int a_y) { x = a_x; y = a_y; } }
int ARMED = -1;
array<Entity> ents = [];
for (int i = 0; i < 24; ++i) { ents.push(Entity((i * 7) % 16, (i * 5) % 11)); }
map<int, array<int>> buckets = {};
for (int i = 0; i < 24; ++i) { int key = i % 6; if (buckets.contains(key)) { buckets[key].push(i); } else { buckets[key] = [i]; } }
function poke(int i, int key) -> int {
	if (ARMED == 1 && i == 2 && key == 1) { buckets[2] = [0, 1, 2, 3]; ents[2] = Entity(1, 1); }
	if (ARMED == 2 && i == 3 && key == 0) { buckets[1] = []; buckets[2].push(23); buckets[2].push(22); }
	if (ARMED == 3 && i == 4 && key == 4) { buckets[5] = [4, 4, 5, 4]; ents[4] = Entity(9, 9); ents[5] = Entity(8, 8); }
	return 0;
}
function near(array<Entity>& entities, map<int, array<int>>& cells, int keys) -> int {
	int contacts = 0;
	int count = entities.size();
	for (int i = 0; i < count; ++i) {
		Entity& e = entities[i];
		for (int key = 0; key < keys; ++key) {
			poke(i, key);
			if (!cells.contains(key)) { continue; }
			array<int>& bucket = cells[key];
			for (int j : bucket) {
				if (j == i) { continue; }
				Entity& other = entities[j];
				int dx = e.x - other.x;
				int dy = e.y - other.y;
				if (dx * dx + dy * dy < 40) { ++contacts; }
			}
		}
	}
	return contacts;
}
)JAI";
			const std::vector<std::string> steady = { defs + "to_string(near(ents, buckets, 8));\n" };
			same_everywhere(steady, "204", "a block per bucket");
			same_everywhere({ defs + R"JAI(
string out = to_string(near(ents, buckets, 8));
ARMED = 1;
out = out + " " + to_string(near(ents, buckets, 8));
ARMED = 2;
out = out + " " + to_string(near(ents, buckets, 8));
ARMED = 3;
out = out + " " + to_string(near(ents, buckets, 8));
ARMED = -1;
buckets[0] = [];
ents[7] = Entity(100, 100);
out + " " + to_string(near(ents, buckets, 8)) + " " + to_string(buckets[2]) + to_string(buckets[5]);
)JAI" }, "204 219 196 203 162 [0, 1, 2, 3, 23, 22][4, 4, 5, 4]", "a callee replaces, empties and grows a bucket and replaces an entity between two entries");
			same_everywhere({ R"JAI(
function total(var& lists) -> string {
	int s = 0; string t = "";
	for (int k = 0; k < lists.size(); ++k) {
		try { for (int j : lists[k]) { s += j; } t = t + to_string(s) + " "; } catch (err) { t = t + "raised: " + to_string(err) + " "; }
	}
	return t;
}
array<float> floats = [1.5, 2.5];
array<string> texts = ["a", "b"];
var mixed = [4, 5, "six", 7];
var lists = [[1, 2, 3], [], floats, [10, 20], texts, mixed, [100]];
total(lists) + total(lists);
)JAI" }, "6 6 raised: Cannot initialize 'j' (declared int) with float 36 raised: Cannot initialize 'j' (declared int) with string raised: Cannot initialize 'j' (declared int) with string 145 6 6 raised: Cannot initialize 'j' (declared int) with float 36 raised: Cannot initialize 'j' (declared int) with string raised: Cannot initialize 'j' (declared int) with string 145 ", "a range whose next container is empty, of floats, of strings, of mixed values");
		});

		test("a_member_site_reads_the_instance_its_slot_names_at_each_entry", [this]() {
			const std::string defs = R"JAI(
class P { public: int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } }
class R { public: int pad = 5; int y = 0; int x = 0; R(int a, int b) { x = a; y = b; } }
class F { public: float x = 0.5; int y = 0; F(int b) { y = b; } }
class S { public: string x = "s"; int y = 0; S(int b) { y = b; } }
function weigh(var& things, int n, int at) -> string {
	int s = 0; string t = "";
	for (int i = 0; i < things.size(); ++i) {
		var& e = things[i];
		try { t = t + "x"; } catch (err) { t = "?"; }
		if (i == at) { things[i + 1] = 9; }
		for (int k = 0; k < n; ++k) { s += e.x * k + e.y; e.y = e.y + 1; }
	}
	return to_string(s) + t;
}
function tried(var& things, int n, int at) -> string { try { return weigh(things, n, at); } catch (err) { return "raised: " + to_string(err); } }
)JAI";
			const std::vector<std::string> steady = { defs + "var same = [];\nfor (int i = 0; i < 30; ++i) { same.push(P(i, i * 2)); }\nweigh(same, 6, -1) + \" \" + to_string(same[29].y);\n" };
			same_everywhere(steady, "12195xxxxxxxxxxxxxxxxxxxxxxxxxxxxxx 64", "an element reference to another instance per entry");
			same_everywhere({ defs + R"JAI(
var mixed = [P(1, 2), R(3, 4), P(5, 6), R(7, 8)];
string out = tried(mixed, 4, -1) + " " + tried(mixed, 4, -1);
var floats = [P(1, 2), F(3), P(5, 6)];
out = out + " | " + tried(floats, 3, -1);
var texts = [P(1, 2), S(3), P(5, 6)];
out = out + " | " + tried(texts, 3, -1);
var narrowed = [P(1, 2), 7, P(3, 4)];
out = out + " | " + tried(narrowed, 3, -1);
var removed = [P(1, 2), P(3, 4), P(5, 6)];
out = out + " | " + tried(removed, 3, 0) + to_string(removed[1]);
out;
)JAI" }, "200xxxx 264xxxx | raised: Cannot assign float to 's' (declared int) | raised: Invalid operands for * operator | raised: int has no member 'x' | raised: int has no member 'x'9", "elements of another layout, a float field, a string field, a value that is no instance, an element replaced between two entries");
			same_everywhere({ defs + R"JAI(
var items = [];
for (int i = 0; i < 6; ++i) { items.push(P(i, i)); }
weigh(items, 4, -1);
)JAI", "weigh(items, 4, -1);", std::string("reload:") + R"JAI(
class P { public: int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } int sum() { return x + y; } }
class R { public: int pad = 5; int y = 0; int x = 0; R(int a, int b) { x = a; y = b; } }
class F { public: float x = 0.5; int y = 0; F(int b) { y = b; } }
class S { public: string x = "s"; int y = 0; S(int b) { y = b; } }
function weigh(var& things, int n, int at) -> string {
	int s = 0; string t = "";
	for (int i = 0; i < things.size(); ++i) {
		var& e = things[i];
		try { t = t + "x"; } catch (err) { t = "?"; }
		if (i == at) { things[i + 1] = 9; }
		for (int k = 0; k < n; ++k) { s += e.x * k + e.y; e.y = e.y + 1; }
	}
	return to_string(s) + t;
}
function tried(var& things, int n, int at) -> string { try { return weigh(things, n, at); } catch (err) { return "raised: " + to_string(err); } }
weigh(items, 4, -1) + " " + to_string(items[5].sum());
)JAI", "weigh(items, 4, -1);" }, "186xxxxxx || 282xxxxxx || 378xxxxxx 22 || 474xxxxxx", "the class reloaded between two calls");
		});

		test("a_container_reached_through_another_receiver_or_instance_stands_on_its_path", [this]() {
			// each call's frame restores the loop's row; the field array it reaches belongs to another receiver, or to another instance in the slot
			const std::vector<std::string> receivers = { std::string(k_grid) + R"JAI(
Grid A = Grid();
Grid B = Grid();
B.replace();
int total = 0;
for (int r = 0; r < 40; ++r) { if (r % 2 == 0) { total += A.sum(8) + A.fill(r) + A.count(); } else { total += B.sum(8) + B.fill(r) + B.count(); } }
to_string(total) + to_string(A.cells) + to_string(B.cells);
)JAI" };
			same_everywhere(receivers, "9564[38, 39, 40, 41, 42, 43, 44, 45][39, 40, 41, 42, 43, 44, 45, 46]", "two receivers in turn");
			const std::string arts = R"JAI(
class Art {
public:
	array<int> pix = [];
	array<int> seen = [0, 0, 0, 0, 0, 0, 0, 0];
	Art(int base) { for (int i = 0; i < 8; ++i) { pix.push(base + i); } }
}
class Odd { public: var pix = [1, 2, 3, 4, 5, 6, 7, 8]; array<array<int>> seen = [[0], [0], [0], [0], [0], [0], [0], [0]]; }
class Wide { public: array<float> pix = [0.5, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5]; var seen = [0, 0, 0, 0, 0, 0, 0, 0]; }
function blit(var& art, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += art.pix[i]; art.seen[i] = s; } return s; }
function tried(var& art, int n) -> string { try { return to_string(blit(art, n)); } catch (err) { return "raised: " + to_string(err); } }
Art a0 = Art(0);
Art a1 = Art(100);
Art a2 = Art(1000);
)JAI";
			const std::vector<std::string> turns = { arts + "int total = 0;\nfor (int r = 0; r < 42; ++r) { if (r % 3 == 0) { total += blit(a0, 8); } else if (r % 3 == 1) { total += blit(a1, 8); } else { total += blit(a2, 8); } }\nto_string(total) + to_string(a1.seen);\n" };
			same_everywhere(turns, "124376[100, 201, 303, 406, 510, 615, 721, 828]", "three instances in turn");
			same_everywhere({ arts + R"JAI(
string out = tried(a0, 8) + " " + tried(a1, 8);
a1.pix = [5, 5, 5, 5, 5, 5, 5, 5, 5];
a2.pix = [];
out = out + " " + tried(a1, 8) + " " + tried(a2, 8) + " " + tried(a0, 8);
Odd odd = Odd();
Wide wide = Wide();
out = out + " " + tried(odd, 8) + " " + tried(a0, 4) + " " + tried(wide, 8) + " " + tried(a1, 9);
out + to_string(a0.seen) + to_string(a1.seen) + to_string(odd.seen) + to_string(wide.seen);
)JAI" }, "28 828 40 raised: Array index 0 out of bounds for array of size 0 28 raised: Cannot assign 'int' to element of type 'array<int>' 6 raised: Cannot assign float to 's' (declared int) raised: Array index 8 out of bounds for array of size 8[0, 1, 3, 6, 10, 15, 21, 28][5, 10, 15, 20, 25, 30, 35, 40][[0], [0], [0], [0], [0], [0], [0], [0]][0, 0, 0, 0, 0, 0, 0, 0]", "a field array replaced, emptied, of another kind, and a store the general form converts or refuses");
		});

		test("an_alias_whose_source_is_another_table_at_each_entry_pins_it_again", [this]() {
			const std::string defs = R"JAI(
var T1 = [[1, 2], [3, 4], [5, 6]];
var T2 = [[10, 20], [30, 40], [50, 60]];
function mix(var& table, var& out, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { var& row = table[i % 3]; s += row[1]; out[i] = s + i; } return s; }
function walk(var& table, var& out) -> int { int s = 0; for (auto& row : table) { s += row[1]; out[0] = s; } return s; }
function tried_mix(var& table, var& out, int n) -> string { try { return to_string(mix(table, out, n)); } catch (err) { return "raised: " + to_string(err); } }
function tried_walk(var& table, var& out) -> string { try { return to_string(walk(table, out)); } catch (err) { return "raised: " + to_string(err); } }
var x = [0, 0, 0, 0, 0, 0];
)JAI";
			const std::vector<std::string> declared = { defs + "int total = 0;\nfor (int r = 0; r < 40; ++r) { if (r % 2 == 0) { total += mix(T1, x, 6); } else { total += mix(T2, x, 6); } }\nto_string(total) + to_string(x);\n" };
			same_everywhere(declared, "5280[20, 61, 122, 143, 184, 245]", "a declared alias over two tables in turn");
			const std::vector<std::string> ranged = { defs + "int total = 0;\nfor (int r = 0; r < 40; ++r) { if (r % 2 == 0) { total += walk(T1, x); } else { total += walk(T2, x); } }\nto_string(total) + to_string(x);\n" };
			same_everywhere(ranged, "2640[120, 0, 0, 0, 0, 0]", "a by-reference range over two tables in turn");
			// the table an alias's source moved to is the one a store site writes; then a table of values that are no arrays, of strings, of typed rows
			same_everywhere({ defs + R"JAI(
var U = [[7, 8], [9, 10], [11, 12]];
var V = [[70, 80], [90, 100], [110, 120]];
string out = tried_mix(T1, x, 6) + " " + tried_mix(T2, x, 6) + " " + tried_mix(U, U, 3) + " " + tried_mix(T1, x, 6) + " " + tried_mix(U, x, 3) + " " + tried_mix(T2, x, 3);
out = out + " | " + tried_walk(T1, x) + " " + tried_walk(T2, x) + " " + tried_walk(V, V) + " " + tried_walk(T1, x) + " " + tried_walk(V, x) + " " + tried_walk(T2, x);
out = out + to_string(U) + to_string(V);
var flat = [1, 2, 3];
var texts = ["ab", "cd", "ef"];
array<array<int>> typed = [[7, 8], [9, 10], [11, 12]];
out = out + " | " + tried_mix(flat, x, 3) + " " + tried_mix(texts, x, 3) + " " + tried_mix(typed, x, 6) + " " + tried_mix(T1, x, 6);
out = out + " | " + tried_walk(flat, x) + " " + tried_walk(texts, x) + " " + tried_walk(typed, x) + " " + tried_walk(T1, x);
out + to_string(T1) + to_string(T2) + to_string(x);
)JAI" }, "24 240 30 24 raised: Subscript can only be used on arrays, maps, or types with [] operator 120 | 12 120 300 12 raised: Subscript can only be used on arrays, maps, or types with [] operator 120[8, 19, 32][300, [90, 100], [110, 120]] | raised: Subscript can only be used on arrays, maps, or types with [] operator 300 60 24 | raised: Subscript can only be used on arrays, maps, or types with [] operator 300 30 12[[1, 2], [3, 4], [5, 6]][[10, 20], [30, 40], [50, 60]][12, 7, 14, 17, 22, 29]", "a store into the table an alias's source moved to, and tables the alias does not take");
			// nine aliases: eight tables enter, a ninth distinct one is more than a block pins
			same_everywhere({ R"JAI(
function nine(var& a, var& b, var& c, var& d, var& e, var& f, var& g, var& h, var& j, int n) -> int {
	int s = 0;
	for (int k = 0; k < n; ++k) {
		var& r1 = a[k]; var& r2 = b[k]; var& r3 = c[k]; var& r4 = d[k]; var& r5 = e[k]; var& r6 = f[k]; var& r7 = g[k]; var& r8 = h[k]; var& r9 = j[k];
		s += r1[0] + r2[0] + r3[0] + r4[0] + r5[0] + r6[0] + r7[0] + r8[0] + r9[0];
	}
	return s;
}
var A = [[1], [2]]; var B = [[10], [20]]; var C = [[100], [200]]; var D = [[1000], [2000]]; var E = [[3], [4]];
var F = [[30], [40]]; var G = [[300], [400]]; var H = [[3000], [4000]]; var I = [[5], [6]];
string out = "";
for (int r = 0; r < 4; ++r) {
	out = out + to_string(nine(A, A, B, C, D, E, F, G, H, 2)) + " " + to_string(nine(A, I, B, C, D, E, F, G, H, 2)) + " " + to_string(nine(I, I, B, C, D, E, F, G, H, 2)) + " ";
}
out;
)JAI" }, "11113 11121 11129 11113 11121 11129 11113 11121 11129 11113 11121 11129 ", "eight pinned tables, then nine, then eight again");
		});

		test("aliases_whose_sources_trade_places_at_each_entry_stand_on_the_same_pins", [this]() {
			// the walk pins B then A where the entry before pinned A then B: one set, so no entry resolves again; then another set of
			// the same size, one of whose tables a store writes, resolves again and leaves the loop to the general form
			const std::string defs = R"JAI(
var A = [[1, 2], [3, 4], [5, 6], [7, 8]];
var B = [[10, 20], [30, 40], [50, 60], [70, 80]];
var y = [0, 0, 0, 0];
function pair(var& a, var& b, var& out, int n) -> int { int s = 0; for (int k = 0; k < n; ++k) { var& r1 = a[k % 2]; var& r2 = b[k]; s += r1[0] + r2[1]; out[k] = s; } return s; }
function tried(var& a, var& b, var& out, int n) -> string { try { return to_string(pair(a, b, out, n)); } catch (err) { return "raised: " + to_string(err); } }
)JAI";
			const std::vector<std::string> traded = { defs + "int total = 0;\nfor (int r = 0; r < 40; ++r) { if (r % 2 == 0) { total += pair(A, B, y, 4); } else { total += pair(B, A, y, 4); } }\nto_string(total) + to_string(y);\n" };
			same_everywhere(traded, "6160[12, 46, 62, 100]", "two aliases whose sources trade places");
			same_everywhere({ defs + R"JAI(
var U = [[5, 6], [7, 8], [9, 10], [11, 12]];
string out = tried(A, B, y, 4) + " " + tried(B, A, y, 4) + " " + tried(A, U, U, 4) + " " + tried(B, A, y, 4);
out + to_string(U) + to_string(y);
)JAI" }, "208 100 44 100[7, 18, 29, 44][12, 46, 62, 100]", "a set of the same size whose new table a store writes");
		});

		test("a_lanes_range_over_another_table_at_each_entry", [this]() {
			const std::string defs = R"JAI(
var BUCKETS = [[1, 2, 3], [4, 5], [6], [7, 8, 9, 10], [], [11, 12]];
array<int> W = [];
for (int i = 0; i < 16; ++i) { W.push((i * 5) % 7); }
function lane(int y) -> int { int s = 0; for (int k = 0; k < 6; ++k) { for (int j : BUCKETS[(y + k) % 6]) { s += W[(j + y) % 16]; } } return s; }
array<int> ys = [];
for (int i = 0; i < 16; ++i) { ys.push(i); }
function serial() -> int { int t = 0; for (int y : ys) { t += lane(y); } return t; }
function lanes() -> int { var out = parallel_transform(ys, lane); int t = 0; for (int v : out) { t += v; } return t; }
)JAI";
			for (const size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = " (" + std::to_string(workers) + " workers)";
				same_everywhere({ defs + "int seen = 0;\nfor (int r = 0; r < 4; ++r) { seen = lanes(); }\nstring out = to_string(seen == serial());\nBUCKETS[2] = [0, 15, 3];\nW[3] = 40;\nout + \" \" + to_string(lanes()) + \" \" + to_string(serial());\n" }, "true 1204 1204", "four regions, then a bucket and the weights changed" + tag, workers);
			}
			const std::vector<std::string> steady = { defs + "to_string(serial());\n" };
			same_everywhere(steady, "564", "the lane function on the engine's backend");
		});

		test("a_member_container_behind_an_element_reference_pins_its_table_at_each_entry", [this]() {
			const std::string defs = R"JAI(
class Task {
public:
	array<int> pack = [];
	array<int> out = [0, 0, 0, 0];
	Task(int base) { for (int i = 0; i < 8; ++i) { pack.push(base + i); } }
}
function step(var& t) -> int { int s = 0; for (int i = 0; i < 4; ++i) { s += t.pack[i * 2]; t.out[i] = s; } return s; }
function all(var& tasks) -> int {
	int total = 0; string trace = "";
	for (auto& t : tasks) {
		try { trace = trace + "x"; } catch (err) { trace = "?"; }
		int s = 0;
		for (int i = 0; i < 4; ++i) { s += t.pack[i * 2]; t.out[i] = s; }
		total += s;
	}
	return total;
}
function clobber(var& t, var& table) -> int { int s = 0; for (int i = 0; i < 2; ++i) { s += t.pack[i]; table[i] = s; } return s; }
function tried(var& t, var& table) -> string { try { return to_string(clobber(t, table)); } catch (err) { return "raised: " + to_string(err); } }
var tasks = [Task(0), Task(10), Task(100), Task(1000), Task(5), Task(50)];
)JAI";
			const std::vector<std::string> steady = { defs + "int total = 0;\nfor (int r = 0; r < 10; ++r) { total += all(tasks); }\nto_string(total) + to_string(tasks[2].out);\n" };
			same_everywhere(steady, "47320[100, 202, 306, 412]", "six elements, ten rounds");
			// the block stores into the table its member site's base pins: another table first, then the base's own, then a base removed from its table
			same_everywhere({ defs + R"JAI(
var other = [Task(7), Task(70), Task(700)];
var sink = [0, 0, 0];
string out = tried(tasks[0], sink) + " " + tried(other[1], sink) + " " + tried(tasks[1], other) + " " + tried(other[2], other) + " " + tried(tasks[2], sink) + " " + to_string(other[0]) + to_string(other[1]);
other = [Task(9), Task(90), Task(900)];
out = out + " " + tried(other[0], sink) + " " + tried(tasks[3], tasks) + " " + to_string(sink);
out;
)JAI" }, "1 141 21 1401 201 7001401 19 2001 [9, 19, 0]", "a store into the table the member site's base pins");
			for (const size_t workers : { size_t(1), size_t(4) }) {
				same_everywhere({ defs + "for (int r = 0; r < 4; ++r) { parallel_for (auto& t : tasks) { step(t); } }\nint total = 0;\nfor (auto& t : tasks) { total += t.out[3]; }\ntasks[1] = Task(20);\nparallel_for (auto& t : tasks) { step(t); }\nto_string(total) + to_string(tasks[1].out) + to_string(tasks[5].out);\n" },
					"4732[20, 42, 66, 92][50, 102, 156, 212]", "a parallel_for's lanes over the elements (" + std::to_string(workers) + " workers)", workers);
			}
		});

		test("a_field_array_a_method_reaches_as_a_reference_and_a_field_it_pushes_to", [this]() {
			// a field a method passed by reference lives behind a reference from then on; a push's receiver by its bare name has its own record
			const std::string defs = R"JAI(
function size_of(array<int>& a) -> int { return a.size(); }
class Map {
public:
	array<int> tiles = [1, 0, 0, 1, 1, 0, 1, 0];
	array<int> log = [];
	int boxed() { return size_of(tiles) + size_of(log); }
	int probe(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += tiles[i]; } return s; }
	int fill(int v) { for (int i = 0; i < 8; ++i) { tiles[i] = v + i; } return tiles[7]; }
	int count() { int n = 0; for (int k = 0; k < tiles.size(); ++k) { n += 2; } return n; }
	int note(int n) { for (int i = 0; i < n; ++i) { log.push(i); } return log.size(); }
	int renew() { tiles = [9, 9, 9, 9, 9, 9, 9, 9, 9]; log = []; return 0; }
}
Map M = Map();
Map N = Map();
)JAI";
			const std::string rounds = "int total = 0;\nfor (int r = 0; r < 40; ++r) { total += M.probe(8) + M.fill(r) + M.count() + M.note(3); }\nto_string(total) + to_string(M.tiles) + to_string(M.log.size());\n";
			const std::vector<std::string> plain = { defs + rounds };
			same_everywhere(plain, "11184[39, 40, 41, 42, 43, 44, 45, 46]120", "fields by their bare names");
			const std::vector<std::string> boxed = { defs + "M.boxed();\n" + rounds };
			same_everywhere(boxed, "11184[39, 40, 41, 42, 43, 44, 45, 46]120", "fields behind a reference");
			same_everywhere({ defs + R"JAI(
M.boxed();
string out = "";
for (int r = 0; r < 6; ++r) {
	if (r % 2 == 0) { out = out + to_string(M.probe(8) + M.fill(r) + M.count() + M.note(2)) + " "; } else { out = out + to_string(N.probe(8) + N.fill(r) + N.count() + N.note(2)) + " "; }
	if (r == 3) { M.renew(); N.boxed(); }
}
out + to_string(M.tiles) + to_string(N.tiles) + to_string(M.log) + to_string(N.log);
)JAI" }, "29 30 57 66 103 86 [4, 5, 6, 7, 8, 9, 10, 11, 9][5, 6, 7, 8, 9, 10, 11, 12][0, 1][0, 1, 0, 1, 0, 1]", "two receivers, one behind a reference, a field renewed between two calls");
		});

		test("many_sites_over_a_few_operands_stand_as_their_resolution_leaves_them", [this]() {
			// eleven pushes onto one receiver from six sources beside loads of one array; member sites and member containers over three bases
			const std::string pushes = R"JAI(
var PA = ["a", "b"]; var PB = ["c", "d"]; var PC = ["e", "f"]; var PD = ["g", "h"]; var PE = ["i", "j"]; var PF = ["k", "l"];
array<int> W = [1, 2, 3, 4];
function emit(int y) -> string {
	array<string> parts = [];
	array<int> nums = [];
	for (int x = 0; x < 4; ++x) {
		int a = W[x]; int b = W[(x + y) & 3];
		parts.push(PA[x & 1]); parts.push(PB[x & 1]); parts.push(PA[y & 1]); parts.push(PC[x & 1]); parts.push(PD[x & 1]); parts.push(PE[x & 1]); parts.push(PF[x & 1]); parts.push(PB[y & 1]);
		nums.push(a); nums.push(b + x); parts.push("-");
	}
	return parts.join("") + to_string(nums);
}
function tried(int y) -> string { try { return emit(y); } catch (err) { return "raised: " + to_string(err); } }
)JAI";
			const std::vector<std::string> steady = { pushes + "string all = \"\";\nfor (int y = 0; y < 40; ++y) { all = emit(y); }\nall;\n" };
			same_everywhere(steady, "acbegikd-bdbfhjld-acbegikd-bdbfhjld-[1, 4, 2, 2, 3, 4, 4, 6]", "eleven pushes from six sources");
			same_everywhere({ pushes + R"JAI(
string out = tried(0) + " " + tried(1);
PB = ["C", "D"];
PF = ["K", "L", "M"];
out = out + " " + tried(2);
W = [9, 8, 7, 6, 5];
out = out + " " + tried(3);
PA = [1, 2];
out = out + " " + tried(4);
PA = ["a", "b"];
PD = PA;
out + " " + tried(5);
)JAI" }, "acaegikc-bdafhjlc-acaegikc-bdafhjlc-[1, 1, 2, 3, 3, 5, 4, 7] acbegikd-bdbfhjld-acbegikd-bdbfhjld-[1, 2, 2, 4, 3, 6, 4, 4] aCaegiKC-bDafhjLC-aCaegiKC-bDafhjLC-[1, 3, 2, 5, 3, 3, 4, 5] aCbegiKD-bDbfhjLD-aCbegiKD-bDbfhjLD-[9, 6, 8, 10, 7, 10, 6, 10] raised: Cannot push 'int' to array<string> aCbeaiKD-bDbfbjLD-aCbeaiKD-bDbfbjLD-[9, 8, 8, 8, 7, 8, 6, 12]", "sources and the loaded array replaced between two calls");
			const std::string members = R"JAI(
class V { public: int x = 1; int y = 2; array<int> a = [1, 2, 3]; array<int> b = [4, 5, 6]; V(int base) { x = base; y = base * 2; a = [base, base + 1, base + 2]; b = [base * 10, base * 10 + 1, base * 10 + 2]; } }
function weigh(var& p, var& q, var& r, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += p.x + q.x + r.x + p.y + q.y + r.y + p.a[i] + q.a[i] + r.b[i] + p.b[i]; r.a[i] = s; } return s; }
V v1 = V(1); V v2 = V(2); V v3 = V(3);
var vs = [V(4), V(5), V(6)];
)JAI";
			const std::vector<std::string> turns = { members + "int total = 0;\nfor (int r = 0; r < 30; ++r) { if (r % 3 == 0) { total += weigh(v1, v2, v3, 3); } else if (r % 3 == 1) { total += weigh(v2, v3, v1, 3); } else { total += weigh(v3, v3, v3, 3); } }\nto_string(total) + to_string(v1.a) + to_string(v3.a);\n" };
			same_everywhere(turns, "1244010[1101, 12782, 98953][2189, 25534, 197855]", "three bases in turn");
			same_everywhere({ members + "string out = \"\";\nfor (int r = 0; r < 4; ++r) { out = out + to_string(weigh(vs[r % 3], vs[(r + 1) % 3], v1, 3)) + \" \" + to_string(weigh(vs[0], vs[0], vs[r % 3], 3)) + \" \"; }\nout + to_string(vs[1].a) + to_string(v1.a);\n" },
				"279 384 333 1913 1096 1952 4308 1874 [377, 1012, 1913][581, 1927, 4308]", "bases that are elements of one table");
		});
		test("a_loop_that_stores_into_the_table_its_alias_reads_through_the_same_name_is_no_block", [this]() {
			// a binary heap's sift loops read `items[parent].priority` through an alias of the element and store into `items`: every entry
			// would resolve its sites and refuse the store into the table the alias pins, so the loop stays on the general form and no entry runs
			const std::vector<std::string> steps = { R"JAI(
class Entry {
	int priority = 0;
	int cell = 0;
	Entry(int a_priority, int a_cell) { priority = a_priority; cell = a_cell; }
}
class MinHeap {
	array<Entry> items;
	void push(int priority, int cell) {
		Entry item = Entry(priority, cell);
		items.push(item);
		int i = items.size() - 1;
		while (i > 0) {
			int parent = (i - 1) / 2;
			if (items[parent].priority <= priority) { break; }
			items[i] = items[parent];
			i = parent;
		}
		items[i] = item;
	}
	Entry pop() {
		Entry top = items[0];
		Entry last = items.pop();
		int count = items.size();
		if (count > 0) {
			int i = 0;
			while (true) {
				int child = 2 * i + 1;
				if (child >= count) { break; }
				if (child + 1 < count && items[child + 1].priority < items[child].priority) { ++child; }
				if (last.priority <= items[child].priority) { break; }
				items[i] = items[child];
				i = child;
			}
			items[i] = last;
		}
		return top;
	}
}
MinHeap h;
int total = 0;
for (int r = 0; r < 60; ++r) { h.push((r * 37) % 23, r); }
for (int r = 0; r < 30; ++r) { Entry e = h.pop(); total = (total * 31 + e.priority * 100 + e.cell) % 1000003; }
for (int r = 0; r < 20; ++r) { h.push((r * 11) % 7, 100 + r); }
while (!h.items.empty()) { Entry e = h.pop(); total = (total * 31 + e.priority * 100 + e.cell) % 1000003; }
to_string(total);
)JAI" };
			same_everywhere(steps, "849965", "a binary heap's sift loops");
			// the same through a push: a loop appending to the table its alias reads
			const std::vector<std::string> pushes = { R"JAI(
class P { public: int v = 0; P(int a_v) { v = a_v; } }
array<P> qs = [P(5), P(6), P(7)];
array<P> ps = [P(1), P(2), P(3)];
int grow(int n) { int i = 0; int s = 0; while (i < n) { s += ps[i].v; ps.push(qs[i]); ++i; } return s; }
int total = 0;
for (int r = 0; r < 12; ++r) { total = (total + grow(3)) % 100003; }
to_string(total) + " " + to_string(ps.size());
)JAI" };
			same_everywhere(pushes, "72 39", "a loop appending to its alias's table");
		});
	}
};

}

using entry_reach_tests = jai::foundry::tests::entry_reach_tests;
FOUNDRY_REGISTER(entry_reach_tests)
