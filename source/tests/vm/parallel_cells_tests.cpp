// Typed loops in every frame a loop can run in: a parallel_for body grafted into a worker's chunk loop, a builtin's
// callback, a host's call into a script function. Each case holds both backends to one result (and the serial loop's).
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_cells_tests : public suite {
public:
	parallel_cells_tests() : suite("Parallel Cells") {}

	struct outcome { std::string defs, run; };

	static outcome run_split(bool vm, const std::string& defs, const std::string& run, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->execution_budget(0);   // a loaded machine runs the Debug interpreter's defs past the default budget, cutting its serial loop short
		if (workers) { e->parallel_thread_count(workers); }
		outcome result;
		try { result.defs = e->execute(defs).to_string(); } catch (const std::exception& ex) { result.defs = std::string("throw:") + ex.what(); }
		try { result.run = e->execute(run).to_string(); } catch (const std::exception& ex) { result.run = std::string("throw:") + ex.what(); }
		return result;
	}

	// both backends agree on run, with 1 and 4 workers
	void both(const std::string& defs, const std::string& run, const std::string& expected, const std::string& what) {
		for (size_t workers : { size_t(1), size_t(4) }) {
			const outcome interp = run_split(false, defs, run, workers), vm = run_split(true, defs, run, workers);
			const std::string tag = what + " (" + std::to_string(workers) + " workers)";
			check(interp.defs.rfind("throw:", 0) != 0 && vm.defs.rfind("throw:", 0) != 0, tag + ": the defs run (" + interp.defs + " | " + vm.defs + ")");
			check_eq(interp.run, vm.run, tag + ": both backends");
			check_answer(expected, vm.run, tag + ": the value");
		}
	}

	struct counted { std::string run; };

	// run_split with every block counter of the run (the workers' folded in)
	static counted run_counted(bool vm, const std::string& defs, const std::string& run, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(workers);
		counted result;
		try { e->execute(defs); } catch (const std::exception& ex) { result.run = std::string("defs throw:") + ex.what(); return result; }
		try { result.run = e->execute(run).to_string(); } catch (const std::exception& ex) { result.run = std::string("throw:") + ex.what(); }
		return result;
	}

	void forge_tests() override {
		test("a_resume_in_a_workers_block_holds_a_borrowed_table", [this]() {
			// a lane body's loop reads a captured table and runs a statement no block takes (a store into a var table's row), so the block
			// parks and resumes on every iteration: the worker reads the table through its borrowed view, and each resume finds the view
			// standing on the node the entry resolved, so no resume resolves the sites again. Where the statement replaces the lane's own
			// array, the resume after it resolves again and the next read is the new array's
			const char* defs = R"JAI(
array<int> TABLE = [];
for (int i = 0; i < 64; ++i) { TABLE.push((i * 7) % 13); }
function lane(int x) -> int {
	var grid = [[0, 0, 0, 0], [0, 0, 0, 0]];
	int s = 0;
	for (int i = 0; i < 24; ++i) { s += TABLE[(x + i) & 63]; grid[i & 1][x & 3] = s; s += TABLE[(x + 2 * i) & 63]; }
	return s + grid[1][x & 3];
}
function swaps(int x) -> int {
	array<array<int>> rows = [[1, 2, 3, 4], [5, 6, 7, 8]];
	array<array<int>> held = [[9, 9, 9, 9]];
	int s = 0;
	for (int i = 0; i < 24; ++i) { s += held[0][i & 3] + TABLE[(x + i) & 63]; held[0] = rows[i & 1]; }
	return s;
}
array<int> xs = [];
for (int i = 0; i < 32; ++i) { xs.push(i); }
int serial_lane = 0;
int serial_swaps = 0;
for (int x : xs) { serial_lane += lane(x); serial_swaps += swaps(x); }
)JAI";
			const char* run_lane = "var out = parallel_transform(xs, lane); int total = 0; for (auto v : out) { total += v; } to_string(total == serial_lane) + \" \" + to_string(total);";
			const char* run_swaps = "var out = parallel_transform(xs, swaps); int total = 0; for (auto v : out) { total += v; } to_string(total == serial_swaps) + \" \" + to_string(total);";
			for (size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = "(" + std::to_string(workers) + " workers)";
				const counted interp = run_counted(false, defs, run_lane, workers), vm = run_counted(true, defs, run_lane, workers);
				check_eq(interp.run, vm.run, "the lane's total on both backends " + tag);
				check(vm.run.rfind("true ", 0) == 0, "the lane's total is the serial loop's " + tag + ": " + vm.run);
				const counted interp_swaps = run_counted(false, defs, run_swaps, workers), vm_swaps = run_counted(true, defs, run_swaps, workers);
				check_eq(interp_swaps.run, vm_swaps.run, "the replaced array's total on both backends " + tag);
				check(vm_swaps.run.rfind("true ", 0) == 0, "the replaced array's total is the serial loop's " + tag + ": " + vm_swaps.run);
			}
		});

		test("a_parallel_bodys_grafted_loop_enters_its_block_on_every_worker", [this]() {
			const char* defs = R"JAI(
class Particle { float x = 0.0; float v = 0.0; int hits = 0; }
float GRAVITY = 0.0025;
function step(float x, float v) -> float { return x + v * 0.01 - GRAVITY; }
function update(var& p) -> void {
	float x = p.x; float v = p.v; int hits = p.hits;
	for (int k = 0; k < 60; ++k) { x = step(x, v); if (x < 0.0) { x = x + 1.0; hits = hits + 1; } if (x > 1.0) { x = x - 1.0; } }
	p.x = x; p.hits = hits;
}
function make(int n) -> array<Particle> { array<Particle> ps = []; for (int i = 0; i < n; ++i) { Particle p = Particle(); p.x = (i % 97) * 0.01; p.v = (i % 13) * 0.05; ps.push(p); } return ps; }
function sum(var& ps) -> string { int hits = 0; float xs = 0.0; for (auto& p : ps) { hits = hits + p.hits; xs = xs + p.x; } return to_string(hits) + " " + to_string(xs); }
array<Particle> A = make(512);
array<Particle> B = make(512);
for (int r = 0; r < 3; ++r) { for (auto& p : A) { update(p); } }
)JAI";
			both(defs, "for (int r = 0; r < 3; ++r) { parallel_for (auto& p : B) { update(p); } } sum(B) + \" | \" + sum(A);", "", "particles");
			const outcome vm = run_split(true, defs, "for (int r = 0; r < 3; ++r) { parallel_for (auto& p : B) { update(p); } } sum(B) == sum(A);", 4);
			check_eq(std::string("true"), vm.run, "the parallel loop lands what the serial loop lands");
		});

		test("a_worker_pushes_strings_from_a_borrowed_table_into_its_own_parts", [this]() {
			const char* defs = R"JAI(
array<string> PAL = ["<a>", "<b>", "<c>", "<d>"];
function row(int y) -> string {
	array<string> parts = [];
	int prev = -1;
	for (int x = 0; x < 40; ++x) { int p = (x * 7 + y * 3) % 4; if (p != prev) { parts.push(PAL[p]); prev = p; } parts.push(" "); }
	string text = "";
	for (int i = 0; i < parts.size(); ++i) { text = text + parts[i]; }
	return text;
}
array<string> serial = [];
for (int y = 0; y < 64; ++y) { serial.push(row(y)); }
)JAI";
			both(defs, "array<string> rows = []; for (int y = 0; y < 64; ++y) { rows.push(\"\"); } array<int> ys = []; for (int y = 0; y < 64; ++y) { ys.push(y); } "
			           "parallel_for (auto& y, auto& out : ys, rows) { out = row(y); } string::join(rows, \"/\") == string::join(serial, \"/\");", "true", "string rows");
		});

		test("a_borrowed_table_changed_between_regions_is_pushed_as_it_now_reads", [this]() {
			// a worker keeps its copies of a borrowed table's strings across regions while nothing else holds them: each region's pushes
			// read the table's current bytes, a rewritten cell and a replaced table included, and the rows a region publishes stay the
			// main thread's
			const char* defs = R"JAI(
array<string> PAL = ["<a>", "<b>", "<c>", "<d>"];
function row(int y) -> string {
	array<string> parts = [];
	for (int x = 0; x < 24; ++x) { parts.push(PAL[(x + y) % 4]); }
	string text = "";
	for (int i = 0; i < parts.size(); ++i) { text = text + parts[i]; }
	return text;
}
function frame(int count) -> string {
	array<string> rows = []; array<int> ys = [];
	for (int y = 0; y < count; ++y) { rows.push(""); ys.push(y); }
	parallel_for (auto& y, auto& out : ys, rows) { out = row(y); }
	string all = "";
	for (int i = 0; i < rows.size(); ++i) { all = all + rows[i] + "/"; }
	return all;
}
function serial(int count) -> string { string all = ""; for (int y = 0; y < count; ++y) { all = all + row(y) + "/"; } return all; }
var kept = [];
)JAI";
			both(defs, "string out = \"\"; for (int r = 0; r < 6; ++r) { string f = frame(40); kept.push(f); out = out + to_string(f == serial(40)) + \" \"; "
			           "if (r == 2) { PAL[1] = \"<B>\"; } if (r == 4) { PAL = [\"<w>\", \"<x>\", \"<y>\", \"<z>\"]; } } out + to_string(kept[0] != kept[5]);",
			     "true true true true true true true", "rewritten tables");
		});

		test("a_workers_member_caches_follow_a_class_reload_between_regions", [this]() {
			// each worker keeps its own field caches per chunk across regions; a reload that reorders and adds fields moves the slots,
			// and the next region reads and writes the fields by name, as the serial loop does
			const std::string path = "D:/virtual/parallel_cells/members.jai";
			const char* first = R"JAI(
class P { int a = 1; int b = 2; }
function weigh(var& p) -> void { int s = 0; for (int k = 0; k < 20; ++k) { s = s + p.a * 10 + p.b; } p.b = s % 97; }
array<P> ps = []; for (int i = 0; i < 400; ++i) { P p = P(); p.a = i % 7; p.b = i % 5; ps.push(p); }
function total() -> int { int t = 0; for (auto& p : ps) { t = t + p.a * 1000 + p.b; } return t; }
)JAI";
			const char* second = R"JAI(
class P { int b = 2; int c = 5; int a = 1; }
function weigh(var& p) -> void { int s = 0; for (int k = 0; k < 20; ++k) { s = s + p.a * 10 + p.b + p.c; } p.b = s % 89; }
array<P> ps = []; for (int i = 0; i < 400; ++i) { P p = P(); p.a = i % 7; p.b = i % 5; ps.push(p); }
function total() -> int { int t = 0; for (auto& p : ps) { t = t + p.a * 1000 + p.b + p.c * 7; } return t; }
)JAI";
			std::string results[2];
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->parallel_thread_count(4);
				std::string out;
				try {
					e->execute_file_source(path, first);
					for (int r = 0; r < 3; ++r) { e->execute("parallel_for (auto& p : ps) { weigh(p); }"); }
					out = e->execute("to_string(total());").to_string();
					e->execute_file_source(path, second);
					for (int r = 0; r < 3; ++r) { e->execute("parallel_for (auto& p : ps) { weigh(p); }"); }
					out += " " + e->execute("to_string(total());").to_string();
				} catch (const std::exception& ex) { out = std::string("throw:") + ex.what(); }
				results[vm ? 1 : 0] = out;
			}
			check_eq(results[0], results[1], "both backends through the reload");
			check(results[1].find("throw") == std::string::npos, "runs: " + results[1]);
		});

		test("a_builtin_callbacks_loop_runs_as_a_block", [this]() {
			const char* defs = R"JAI(
function weigh(int v) -> int { int s = 0; for (int i = 0; i < 40; ++i) { s = s + (v * i) % 7; } return s; }
array<int> xs = []; for (int i = 0; i < 200; ++i) { xs.push(i); }
)JAI";
			both(defs, "array<int> zs = array::filter(xs, [](int v) -> bool { return weigh(v) > 50; }); int total = zs.size(); array<int> ys = array::map(xs, [](int v) -> int { int s = 0; for (int i = 0; i < 30; ++i) { s = s + v % (i + 1); } return s; }); "
			           "to_string(total) + \" \" + to_string(ys[17]) + \" \" + to_string(ys[199]);", "", "callbacks");
		});

		test("nested_native_entry_frames_each_keep_their_own_area", [this]() {
			// a sort comparator (one native entry) calls a function whose loop runs, inside a map callback (another): each frame's
			// cells are its own, so an inner block never writes the outer one's
			const char* defs = R"JAI(
function key(int v) -> int { int s = 0; for (int i = 0; i < 12; ++i) { s = s + (v * (i + 3)) % 11; } return s; }
array<array<int>> groups = []; for (int g = 0; g < 20; ++g) { array<int> one = []; for (int i = 0; i < 8; ++i) { one.push((g * 31 + i * 17) % 50); } groups.push(one); }
)JAI";
			both(defs, "array<int> firsts = array::map(groups, [](array<int> one) -> int { int acc = 0; for (int i = 0; i < one.size(); ++i) { acc = acc + key(one[i]); } "
			           "one.sort([](int a, int b) -> bool { return key(a) < key(b); }); return acc * 100 + one[0]; }); to_string(firsts);", "", "nested callbacks");
		});

		test("a_raise_inside_a_workers_block_reports_as_the_serial_loop_does", [this]() {
			const char* defs = R"JAI(
function risky(var& v) -> void { int s = 0; for (int i = 0; i < 20; ++i) { s = s + 100 / (v - 300 + i); } v = s; }
array<int> xs = []; for (int i = 0; i < 600; ++i) { xs.push(i); }
)JAI";
			for (size_t workers : { size_t(1), size_t(4) }) {
				const outcome interp = run_split(false, defs, "string out = \"\"; try { parallel_for (auto& v : xs) { risky(v); } } catch (err) { out = err; } out;", workers);
				const outcome vm = run_split(true, defs, "string out = \"\"; try { parallel_for (auto& v : xs) { risky(v); } } catch (err) { out = err; } out;", workers);
				check_eq(interp.run, vm.run, "the raise on both backends (" + std::to_string(workers) + " workers)");
				check(vm.run.find("ivision by zero") != std::string::npos, "the division raises: " + vm.run);
			}
		});

		test("a_hosts_call_into_a_script_function_runs_its_loop_as_a_block", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute("function dot(int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s = s + i * 0.5; } return s; }");
				script_value fn = e->get_variable("dot");
				double total = 0.0;
				for (int k = 0; k < 30; ++k) { total += fn.as_function()({ script_value(script_int{100 + k}, e.get()) }).value().as_float(); }
				check_eq(std::string("98030.000000"), std::to_string(total), std::string(vm ? "vm" : "interpreter") + ": the host's calls");
			}
		});

		test("one_engine_runs_string_regions_alone_and_then_on_several_workers", [this]() {
			// a region alone on the engine's thread shares the table's and the literals' string nodes; the next region of the same engine
			// runs on several workers and finds none of them in a worker's keeping; the table reads as it was after each
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execution_budget(0);
				const std::string tag = vm ? "vm" : "interpreter";
				e->execute(R"JAI(
array<string> PAL = ["<a>", "<b>", "<c>", "<d>"];
function row(int y) -> string {
	array<string> parts = [];
	for (int x = 0; x < 24; ++x) { parts.push(PAL[(x + y) % 4]); parts.push("-"); }
	string own = PAL[y % 4];
	own += "!";
	parts.push(own);
	return parts.join("");
}
array<int> ys = [];
for (int y = 0; y < 48; ++y) { ys.push(y); }
array<string> serial = [];
for (int y : ys) { serial.push(row(y)); }
function region() -> bool { var rows = parallel_transform(ys, row); return string::join(rows, "/") == string::join(serial, "/") && string::join(PAL, "") == "<a><b><c><d>"; }
)JAI");
				for (size_t workers : { size_t(1), size_t(4), size_t(1), size_t(3), size_t(1) }) {
					e->parallel_thread_count(workers);
					std::string got;
					try { got = e->execute("region() && region()").to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_eq(std::string("true"), got, tag + ": " + std::to_string(workers) + " workers give the serial rows and leave the table");
				}
			}
		});

		test("a_worker_enters_a_frame_program_raw", [this]() {
			// a typed recursion called from a parallel body's loop
			const char* defs = R"JAI(
function fib(int n) -> int { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
function work(int x) -> int { int s = 0; for (int i = 0; i < 6; ++i) { s += fib(9 + (x + i) % 5); } return s; }
array<int> xs = [];
for (int i = 0; i < 64; ++i) { xs.push(i); }
int serial = 0;
for (int x : xs) { serial += work(x); }
)JAI";
			const char* run = "var out = parallel_transform(xs, work); int total = 0; for (auto v : out) { total += v; } to_string(total == serial) + \" \" + to_string(total);";
			for (size_t workers : { size_t(1), size_t(4) }) {
				const outcome interp = run_split(false, defs, run, workers), vm = run_split(true, defs, run, workers);
				const std::string tag = "typed recursion (" + std::to_string(workers) + " workers)";
				check_eq(interp.run, vm.run, tag + ": both backends");
				check_eq(std::string("true 42502"), vm.run, tag + ": the serial loop's total");
			}
		});

		test("a_raise_inside_a_workers_raw_frame_is_the_general_calls", [this]() {
			// an overflow and a call past the depth limit inside frames a worker entered raw: the element's error, as the interpreter words it
			const char* defs = R"JAI(
function grow(int n) -> int { if (n == 0) { return 9223372036854775800; } return grow(n - 1) + 1; }
function overflows(int x) -> int { int s = 0; for (int i = 0; i < 4; ++i) { s = grow(x + i) % 7; } return s; }
function sink(int n) -> int { return sink(n + 1) + 1; }
function bottomless(int x) -> int { int s = 0; for (int i = 0; i < 2; ++i) { s += sink(x); } return s; }
array<int> xs = [];
for (int i = 0; i < 32; ++i) { xs.push(i); }
)JAI";
			for (const char* body : { "overflows", "bottomless" }) {
				const std::string run = std::string("string r = \"none\"; try { var out = parallel_transform(xs, ") + body + "); r = to_string(out.size()); } catch (e) { r = to_string(e); } r";
				for (size_t workers : { size_t(1), size_t(4) }) {
					const outcome interp = run_split(false, defs, run, workers), vm = run_split(true, defs, run, workers);
					const std::string tag = std::string(body) + " (" + std::to_string(workers) + " workers)";
					check_eq(interp.run, vm.run, tag + ": both backends");
					check(vm.run != "none" && vm.run != "32" && vm.run.rfind("throw:", 0) != 0, tag + ": the body's error is caught (" + vm.run + ")");
				}
			}
		});

		test("grafts_in_a_workers_loop_land_what_the_serial_loop_lands", [this]() {
			const char* defs = R"JAI(
int BASE = 7;
function one(int a) -> int { return a + 1; }
function reads(int a) -> int { return a + BASE; }
function work(int x) -> int { int s = 0; for (int i = 0; i < 12; ++i) { s += one(i + x); s += reads(i); } return s; }
array<int> xs = [];
for (int i = 0; i < 256; ++i) { xs.push(i); }
int serial = 0;
for (int x : xs) { serial += work(x); }
)JAI";
			const char* run = "int total = 0; for (int r = 0; r < 3; ++r) { var out = parallel_transform(xs, work); for (auto v : out) { total += v; } } to_string(total == serial * 3) + \" \" + to_string(total);";
			for (size_t workers : { size_t(1), size_t(4) }) {
				const std::string tag = "grafts in a worker's block (" + std::to_string(workers) + " workers)";
				const outcome interp = run_split(false, defs, run, workers);
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(workers);
				(void)e->execute(defs);
				const std::string value = e->execute(run).to_string();
				check_eq(interp.run, value, tag + ": both backends");
				check_eq(std::string("true 1350144"), value, tag + ": the serial loop's total, three times");
			}
		});

		// A host function a worker calls may define a global (a worker's root holds the host's functions). A name the program already has is
		// defined again: the definition epoch moves under the worker and its sites are asked again. A new name is refused by the
		// region, whose names are frozen, with one text on both backends. One worker, so the host's write to the engine races nothing
		test("a_definition_under_a_worker_moves_the_epoch_its_sites_compare", [this]() {
			const char* defs = R"JAI(
int BASE = 7;
var POKED = 0;
function one(int a) -> int { return a + 1; }
function reads(int a) -> int { return a + BASE; }
function work(int x) -> int { int s = 0; for (int i = 0; i < 12; ++i) { s += one(i + x); s += reads(i); if (i == 5 && x == 100) { s += poke(x); } } return s; }
array<int> xs = [];
for (int i = 0; i < 256; ++i) { xs.push(i); }
)JAI";
			const char* run = "var out = parallel_transform(xs, work); int total = 0; for (auto v : out) { total += v; } to_string(total);";
			struct result { std::string value; int calls = 0; };
			const auto measure = [&](bool vm, const char* defines) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(1);
				result r;
				engine* raw = e.get();
				e->add_function("poke", [&r, raw, defines](int x) { ++r.calls; if (defines) { raw->add_global(defines, script_value(static_cast<script_int>(x), raw)); } return 0; });
				(void)e->execute(defs);
				try { r.value = e->execute(run).to_string(); } catch (const std::exception& ex) { r.value = std::string("throw:") + ex.what(); }
				return r;
			};
			const result interp = measure(false, "POKED"), quiet = measure(true, nullptr), defined = measure(true, "POKED");
			check_eq(1, interp.calls, "the host function runs once under the worker (interpreter): " + interp.value);
			check_eq(1, defined.calls, "and once on the vm: " + defined.value);
			check_eq(std::string("450048"), interp.value, "the serial total, the host defining a global under the worker");
			check_eq(interp.value, defined.value, "both backends, the host defining a global under the worker");
			check_eq(interp.value, quiet.value, "the same total where the host defines nothing");
			const result fresh_interp = measure(false, "NEVER_SEEN"), fresh = measure(true, "NEVER_SEEN");
			check_eq(fresh_interp.value, fresh.value, "a new name defined under a worker: both backends");
			check(fresh.value.find("not pre-warmed at the region barrier") != std::string::npos, "the region refuses a name it did not freeze: " + fresh.value);
		});
	}
};

}

using parallel_cells_tests = jai::foundry::tests::parallel_cells_tests;
FOUNDRY_REGISTER(parallel_cells_tests)
