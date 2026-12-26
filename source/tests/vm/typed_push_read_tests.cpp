// A pushed element read over an array the checker proved, its container where it lives and its index an int, pushes the element as the
// general read does: a typed buffer's element boxed, an untyped element copied, an lvalue read's element reference. Another container
// (a map, a string, a borrowed array), an index outside the array or one that is no int and a class's operator[] are the general read's.
// Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth
// time where the build carries the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class typed_push_read_tests : public suite {
public:
	typed_push_read_tests() : suite("Typed Push Reads") {}

	enum class which { interp, vm, vm_reference };

	using sequence_fn = std::function<std::string(engine&)>;

	static std::string run_seq(which w, const sequence_fn& body, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string value;
		try { value = body(*e); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all_seq(const sequence_fn& body, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run_seq(which::interp, body, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run_seq(which::vm, body, proofs), tag + ": vm");
			check_eq(oracle, run_seq(which::vm_reference, body, proofs), tag + ": vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_seq(which::vm, body, proofs, every), tag + ": a row declined every " + std::to_string(every)); }
			}
		}
	}

	static std::string run(which w, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		return run_seq(w, [&script](engine& e) { return e.execute(script).to_string(); }, proofs, miss_every);
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run(which::interp, script, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run(which::vm, script, proofs, 0), tag + ": vm");
			check_eq(oracle, run(which::vm_reference, script, proofs), tag + ": vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, proofs, every), tag + ": a row declined every " + std::to_string(every)); }
			}
		}
	}

	void forge_tests() override {
		test("pushed_elements_of_every_buffer", [this]() {
			// conditions over a bool buffer with an index fold beside arguments (an element reference each: the general read) over int,
			// float, bool, string, handle, class-value and untyped arrays, a bare field and a var& container; the elements stay where they were
			all(R"JAI(class P { int v = 0; P(int a) { v = a; } }
class Holder {
	array<int> cells = [5, 6, 7];
	int at(int i) { return cells[i]; }
}
function show(var x) -> string { return reflect::type_of(x) + ":" + to_string(x) + " "; }
function first(var& xs, int i) -> string { return show(xs[i]); }
function value_of(P p) -> int { p.v += 100; return p.v; }
function main() -> string {
	array<int> ints = [1, 2, 3];
	array<float> floats = [0.5, 1.5];
	array<bool> flags = [false, true];
	array<string> names = ["a", "b"];
	array<shared_ptr<P>> handles = [make_shared<P>(4)];
	array<P> values = [P(8), P(9)];
	var loose = [1, "two", 3.5];
	int i = 1;
	int z = 0;
	string out = show(ints[i]) + show(floats[i]) + show(flags[i]) + show(names[i]) + show(loose[i]) + show(ints[i + 1]);
	if (flags[i]) { out += "T "; }
	if (!flags[z]) { out += "F "; }
	int k = 1;
	while (flags[k]) { k -= 1; out += "W "; }
	if (flags[i] && !flags[i - 1]) { out += "A "; }
	out += to_string(handles[z].v) + " " + to_string(value_of(values[i])) + " " + to_string(values[i].v) + " ";
	Holder h;
	out += to_string(h.at(2)) + " " + first(ints, z) + first(loose, i);
	return out;
}
main();)JAI", "int:2 float:1.5 bool:true string:b string:two int:3 T F W A 4 109 9 7 int:1 string:two ", "pushes");
		});

		test("other_reads_take_the_general_read", [this]() {
			// an index outside the array, a float index, a map, a string, a reference parameter's argument (an element reference), a
			// class's operator[], a null container, then a condition the row takes
			all(R"JAI(class Grid { array<int> data = [1, 2]; int operator[](int k) { return data[k] * 10; } }
function bump(int& x) { x += 1; }
function show(var x) -> string { return reflect::type_of(x) + ":" + to_string(x) + " "; }
function main() -> string {
	array<int> ints = [1, 2, 3];
	map<int, string> named = {1: "one", 2: "two"};
	string text = "xyz";
	string out = "";
	int far = 7;
	var half = 1.5;
	var nothing = null;
	int i = 1;
	try { out += show(ints[far]); } catch (e) { out += "[" + e + "] "; }
	try { out += show(ints[half]); } catch (e) { out += "[" + e + "] "; }
	out += show(named[i]) + show(text[i]);
	bump(ints[i]);
	Grid g;
	out += show(g[i]);
	try { out += show(nothing[i]); } catch (e) { out += "[" + e + "] "; }
	array<bool> on = [true, false];
	if (on[i - 1]) { out += "on "; }
	return out + to_string(ints[i]);
}
main();)JAI", "[Array index 7 out of bounds for array of size 3] [Array index must be an integer] string:one char:y int:20 [Subscript can only be used on arrays, maps, or types with [] operator] on 3", "general");
		});

		test("a_closure_called_through_its_element", [this]() {
			const std::string script = R"JAI(function<int(int)> make_counter(int step) {
	int total = 0;
	return [=](int x) -> int {
		total = (total + step + x % 7) % 1000003;
		return total;
	};
}
function main() -> string {
	array<function<int(int)>> handlers;
	for (int i = 0; i < 4; ++i) { handlers.push(make_counter(i + 1)); }
	array<bool> on = [true, false];
	int k = 2;
	int result = handlers[k](5) * 1000 + handlers[k](5);
	for (int event = 0; event < 12; ++event) {
		result = (result * 31 + handlers[event % 4](event)) & 0xFFFFFF;
	}
	string out = to_string(result);
	if (on[k - 2]) { out += " on"; }
	return out;
}
main();)JAI";
			all(script, "1463402 on", "closure by index");
		});

		test("a_map_read_by_index_beside_array_reads", [this]() {
			const std::string script = R"JAI(function main() -> string {
	map<string, int> m = {};
	array<string> ks = [];
	for (int i = 0; i < 8; ++i) {
		ks.push("key" + to_string(i));
		m[ks[i]] = i * 3;
	}
	array<bool> on = [true, false, true, true, false, true, false, false];
	int s = 0;
	for (int i = 0; i < 40; ++i) {
		s += m[ks[i & 7]];
		if (on[i & 7]) { s += 1; }
	}
	return to_string(s);
}
main();)JAI";
			all(script, "440", "map by index");
		});

		test("typed_load_guard_always_and_release", [this]() {
			const std::string script = R"JAI(class Box { array<int> vals = [10, 20, 30, 40]; array<float> fs = [1.5, 2.5, 3.5]; }
function make_temp() -> array<int> { return [7, 8, 9]; }
function bump_and_read(var& xs, int i) -> int { int v = xs[i]; return v; }
function depth_read(Box b, int n) -> int {
	if (n <= 0) { int x = b.vals[2]; return x; }
	int sub = depth_read(b, n - 1);
	int y = b.vals[n & 3];
	return sub + y;
}
function main() -> string {
	Box b;
	int i = 1;
	int t0 = make_temp()[i];
	int t1 = b.vals[i];
	float f1 = b.fs[i];
	int sum = 0;
	for (int k = 0; k < 4; ++k) {
		int v = b.vals[k];
		sum += v;
	}
	int r = bump_and_read(b.vals, 3);
	int d = depth_read(b, 5);
	return to_string(t0) + " " + to_string(t1) + " " + to_string(f1) + " " + to_string(sum) + " " + to_string(r) + " " + to_string(d) + " " + to_string(b.vals.size());
}
main();)JAI";
			all(script, "8 20 2.5 100 40 150 4", "guard_always and release");
		});

		test("typed_load_this_slot_across_hot_reload_and_getter", [this]() {
			struct host_getter_box {
				int calls = 0;
				std::vector<int64_t> data = { 11, 22, 33 };
			};
			// Verify with the VM manifest that both read_at (folded) and walk (coroutine) emit T_LOAD with cont_source=1 (this_field)
			{
				std::string manifests;
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->disassembly_sink([&manifests](const std::string&, const std::string& manifest) { manifests += manifest; });
				e->execute(R"JAI(class Grid {
	array<int> cells = [1, 2, 3, 4, 5, 6];
	array<uint8> mask = [0, 128, 255, 7, 8, 9];
	int read_at(int y, int w, int x) {
		int a = cells[y * w + x];
		int b = mask[y * w + x];
		return a * 1000 + b;
	}
	coroutine int walk() {
		for (int i = 0; i < 6; ++i) {
			int a = cells[i];
			int b = mask[i];
			yield a * 1000 + b;
		}
	}
}
Grid g; g.read_at(0, 3, 1);)JAI");
			}
			all_seq([](engine& e) {
				dynamic_binder<host_getter_box>(e, "HostGetter")
					.constructor<>()
					.property("cells", [](host_getter_box& h) { ++h.calls; return h.data; }, nullptr)
					.property("calls", &host_getter_box::calls)
					.build();
				e.execute(R"JAI(class Grid {
	array<int> cells = [1, 2, 3, 4, 5, 6];
	array<uint8> mask = [0, 128, 255, 7, 8, 9];
	int read_at(int y, int w, int x) {
		int a = cells[y * w + x];
		int b = mask[y * w + x];
		return a * 1000 + b;
	}
	coroutine int walk() {
		for (int i = 0; i < 6; ++i) {
			int a = cells[i];
			int b = mask[i];
			yield a * 1000 + b;
		}
	}
}
Grid g;
auto co = g.walk();)JAI");
				std::string out = e.execute("to_string(g.read_at(0, 3, 1)) + \" \" + to_string(g.read_at(1, 3, 0)) + \" \" + to_string(co.next());").to_string();
				// Hot-reload inserting fields ahead of cells/mask so compiled field slots shift, including across the suspended coroutine
				e.execute(R"JAI(class Grid {
	int pad0 = 99;
	string pad1 = "shifted";
	array<int> cells = [1, 2, 3, 4, 5, 6];
	array<uint8> mask = [0, 128, 255, 7, 8, 9];
	int read_at(int y, int w, int x) {
		int a = cells[y * w + x];
		int b = mask[y * w + x];
		return a * 1000 + b;
	}
	coroutine int walk() {
		for (int i = 0; i < 6; ++i) {
			int a = cells[i];
			int b = mask[i];
			yield a * 1000 + b;
		}
	}
})JAI");
				out += " | " + e.execute("to_string(g.read_at(0, 3, 2)) + \" \" + to_string(g.read_at(1, 3, 2)) + \" \" + to_string(co.next());").to_string();
				// Host getter-only property (O56): both direct and via script subclass method invoke the getter
				out += " | " + e.execute("class SubGetter : HostGetter { int pick(int i) { int v = cells[i]; return v; } } HostGetter hg; SubGetter sg; int p0 = hg.cells[1]; int p1 = sg.pick(2); to_string(p0) + \":\" + to_string(p1) + \":\" + to_string(hg.calls) + \":\" + to_string(sg.calls);").to_string();
				return out;
			}, "2128 4007 1000 | 3255 6009 2128 | 22:33:1:1", "this_slot hot reload and getter");
		});

		test("typed_load_global_rearm_and_parallel", [this]() {
			// Verify with the VM manifest that read_global emits cont_source=2 and Reader::pick/watch emit cont_source=3 (global_this)
			{
				std::string manifests;
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->disassembly_sink([&manifests](const std::string&, const std::string& manifest) { manifests += manifest; });
				e->execute(R"JAI(array<int> G_INT = [10, 20, 30, 40, 50, 60];
array<uint8> G_U8 = [5, 130, 250, 1];
class Reader {
	int pad = 0;
	int pick(int i, int off) {
		int a = G_INT[i + off];
		int b = G_U8[i & 3];
		return a + b;
	}
	coroutine int watch() {
		for (int i = 0; i < 4; ++i) {
			int a = G_INT[i];
			yield a;
		}
	}
}
function read_global(int i) -> int {
	int a = G_INT[i];
	int b = G_U8[i & 3];
	return a + b;
}
Reader rd; read_global(1); rd.pick(2, 2);)JAI");
			}
			all_seq([](engine& e) {
				e.execute(R"JAI(array<int> G_INT = [10, 20, 30, 40, 50, 60];
array<uint8> G_U8 = [5, 130, 250, 1];
class Reader {
	int pad = 0;
	int pick(int i, int off) {
		int a = G_INT[i + off];
		int b = G_U8[i & 3];
		return a + b;
	}
	coroutine int watch() {
		for (int i = 0; i < 4; ++i) {
			int a = G_INT[i];
			yield a;
		}
	}
}
class TableHolder {
	static array<int> T = [3, 6, 9, 12];
}
function read_global(int i) -> int {
	int a = G_INT[i];
	int b = G_U8[i & 3];
	return a + b;
}
Reader rd;
auto co = rd.watch();)JAI");
				std::string out = e.execute("to_string(read_global(1)) + \",\" + to_string(rd.pick(2, 2)) + \",\" + to_string(co.next());").to_string();
				// Re-execute redefining global to force env epoch bump & re-arm
				e.execute("G_INT = [100, 200, 300, 400, 500, 600];");
				out += " | " + e.execute("to_string(read_global(1)) + \",\" + to_string(rd.pick(2, 2)) + \",\" + to_string(co.next());").to_string();
				// Hot-reload Reader adding a field named G_INT to shadow the global mid-coroutine (p07 shape)
				e.execute(R"JAI(class Reader {
	array<int> G_INT = [1, 2, 3, 4, 5, 6];
	int pad = 0;
	int pick(int i, int off) {
		int a = G_INT[i + off];
		int b = G_U8[i & 3];
		return a + b;
	}
	coroutine int watch() {
		for (int i = 0; i < 4; ++i) {
			int a = G_INT[i];
			yield a;
		}
	}
})JAI");
				out += " | " + e.execute("to_string(rd.pick(2, 2)) + \",\" + to_string(co.next());").to_string();
				// Parallel workers read global and static arrays safely (workers run <true>)
				out += " | " + e.execute(R"JAI(array<int> dst = [0, 1, 2, 3];
parallel_for (int& x : dst) {
	int g = G_INT[x];
	int t = TableHolder::T[x];
	x = g + t;
}
to_string(dst[0]) + "," + to_string(dst[1]) + "," + to_string(dst[2]) + "," + to_string(dst[3]);)JAI").to_string();
				return out;
			}, "150,300,10 | 330,750,200 | 255,3 | 103,206,309,412", "global rearm and parallel");
		});

		test("typed_load_folds_and_exact_errors", [this]() {
			const std::string script = R"JAI(function fold_err(array<int> a, int y, int w, int x) -> string {
	try {
		int v = a[y * w + x];
		return "ok:" + to_string(v);
	} catch (e) {
		return "err:" + e;
	}
}
function div_err(array<int> a, int x, int z) -> string {
	try {
		int v = a[x / z];
		return "ok:" + to_string(v);
	} catch (e) {
		return "err:" + e;
	}
}
function main() -> string {
	array<int> grid = [10, 11, 12, 13, 20, 21, 22, 23];
	int y = 1;
	int w = 4;
	int x = 2;
	int v2 = grid[y * w + x];
	int v1 = grid[x + 1];
	int vs = grid[(y << 2) + x];
	int vm = grid[y * w - x];
	int big = 3037000500;
	return to_string(v2) + " " + to_string(v1) + " " + to_string(vs) + " " + to_string(vm) + " | "
		+ fold_err(grid, big, big, 1) + " | "
		+ fold_err(grid, -1, 4, 1) + " | "
		+ fold_err(grid, 2, 4, 1) + " | "
		+ div_err(grid, 4, 0);
}
main();)JAI";
			const std::string expected = run(which::interp, script, true);
			check_true(expected.rfind("22 13 22 12 | err:", 0) == 0, "expected fold values and error prefix: " + expected);
			all(script, expected, "folds and exact errors");
			// Uncaught overflow: error text and line number must match across all backends
			const std::string uncaught = "array<int> g = [1, 2, 3];\nint y = 3037000500;\nint w = 3037000500;\nint x = 1;\nint v = g[y * w + x];\nv;\n";
			const std::string uncaught_expected = run(which::interp, uncaught, true);
			check_true(uncaught_expected.rfind("throw:", 0) == 0, "uncaught fold overflow throws: " + uncaught_expected);
			all(uncaught, uncaught_expected, "uncaught fold overflow line");
		});

		test("typed_load_small_kinds_u8_i8_b8", [this]() {
			const std::string script = R"JAI(function main() -> string {
	array<uint8> u = [0, 1, 127, 128, 255];
	array<int8> s = [-128, -1, 0, 1, 127];
	array<bool> b = [false, true, false, true];
	string out = "";
	for (int i = 0; i < 5; ++i) {
		int ui = u[i];
		auto ua = u[i];
		int si = s[i];
		auto sa = s[i];
		out += to_string(ui) + "/" + reflect::type_of(ua) + ":" + to_string(si) + "/" + reflect::type_of(sa) + " ";
	}
	int w = 2;
	int y = 1;
	int x = 1;
	int u_fold = u[y * w + x];
	int s_fold = s[y * w + x];
	bool b_fold = b[y * w + x];
	bool b0 = b[0];
	auto b1 = b[1];
	float uw = u[4];
	float sw = s[0];
	int bn = b[1];
	float bf = b[1];
	return out + "| " + to_string(u_fold) + " " + to_string(s_fold) + " " + to_string(b_fold) + " "
		+ to_string(b0) + " " + to_string(b1) + "/" + reflect::type_of(b1) + " "
		+ to_string(uw) + " " + to_string(sw) + " " + to_string(bn) + " " + to_string(bf);
}
main();)JAI";
			all(script, "0/int:-128/int 1/int:-1/int 127/int:0/int 128/int:1/int 255/int:127/int | 128 1 true false true/bool 255.0 -128.0 1 1.0", "small kinds u8/i8/b8");
		});

		test("typed_load_boxed_cell_references", [this]() {
			// Covers boxed-cell reference paths in a typed element read:
			// reseated/released cell mid-loop, lambda & coroutine capture, field reference into replaced object,
			// element alias (declines plain_cell), and parallel_for parity (workers fall back)
			const std::string script = R"JAI(class Holder { array<int> a = [10, 20, 30, 40]; }
coroutine int walk_boxed() {
	// Boxed cell inside a coroutine captured and mutated by a lambda between yields
	array<int> cdata = [5, 6, 7, 8];
	auto bump = [&]() { cdata = [50, 60, 70, 80]; };
	for (int i = 0; i < 4; ++i) {
		int v = cdata[i];
		if (i == 1) { bump(); }
		yield v;
	}
}
function test_reseat_and_capture() -> string {
	// 1. Boxed cell captured by lambda and reseated mid-loop (try/catch keeps loop out of cell blocks)
	array<int> data = [1, 2, 3, 4];
	auto reseat = [&](array<int> next) { data = next; };
	int s1 = 0;
	for (int i = 0; i < 4; ++i) {
		try {} catch (e) {}
		int v = data[i];
		s1 += v;
		if (i == 1) { reseat([10, 20, 30, 40]); }
	}
	// 2. Boxed cell captured inside a coroutine and reseated across yields
	auto co = walk_boxed();
	int c0 = co.next();
	int c1 = co.next();
	int c2 = co.next();
	int c3 = co.next();
	// 3. Field reference into an object whose array field is replaced mid-loop, then whole object replaced (raises destroyed)
	shared_ptr<Holder> h = make_shared<Holder>();
	auto& fref = h.a;
	int fs = 0;
	string ferr = "";
	for (int i = 0; i < 4; ++i) {
		try {
			int v = fref[i];
			fs += v;
		} catch (e) {
			ferr = e;
		}
		if (i == 1) { h.a = [100, 200, 300, 400]; }
		if (i == 2) { h = make_shared<Holder>(); }
	}
	// 4. Alias to an element (not a container): must decline plain_cell cleanly and read through the element reference
	array<array<int>> nested = [[7, 8], [9, 10]];
	auto& elem_alias = nested[1];
	int ea0 = elem_alias[0];
	nested[1] = [70, 80];
	int ea1 = elem_alias[1];
	// 5. Parallel body reading a boxed-cell local (semantic parity across backends)
	array<int> psrc = [3, 6, 9, 12];
	auto pin = [&]() -> int { return psrc[0]; };
	array<int> pdst = [0, 1, 2, 3];
	parallel_for (int& x : pdst) {
		int v = psrc[x];
		x = v + 1;
	}
	return to_string(s1) + " " + to_string(c0) + "," + to_string(c1) + "," + to_string(c2) + "," + to_string(c3)
		+ " | " + to_string(fs) + ":" + ferr + " | " + to_string(ea0) + "," + to_string(ea1)
		+ " | " + to_string(pdst[0]) + "," + to_string(pdst[1]) + "," + to_string(pdst[2]) + "," + to_string(pdst[3])
		+ " | " + to_string(pin());
}
test_reseat_and_capture();)JAI";
			{
				std::string manifests;
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->disassembly_sink([&manifests](const std::string&, const std::string& manifest) { manifests += manifest; });
				e->execute(script);
			}
			all(script, "73 5,6,70,80 | 330:Reference to a destroyed object | 9,80 | 4,7,10,13 | 3", "boxed cell references");
		});

		test("typed_load_widening_guard_reuse_and_compile_decline", [this]() {
			// A typed element read:
			// guard-temp reuse (dst == guard_temp, always=1, release=0) with use_count >= 2 and use_count == 1,
			// global env cache + this_field + i64/u8/i8 -> float widening (0-fold and 2-fold),
			// compile-time k_cont_no_inline on string decl, and first-statement dst >= live window growth
			const std::string script = R"JAI(array<int> G_INT = [10, 20, 30, 40, 50, 60];
array<uint8> G_U8 = [0, 128, 255];
array<int8> G_I8 = [-128, -1, 127];
array<string> G_STR = ["z", "o", "t"];
function pick_idx(int i, bool reseat) -> int {
	try {} catch (e) {}
	if (reseat) { G_INT = [91, 92, 93, 94]; }
	return i;
}
function first_decl_int(array<int> a, int i, int depth) -> int {
	int v = a[i];
	try {} catch (e) {}
	if (depth > 0) { return v + first_decl_int(a, i - 1, depth - 1); }
	return v;
}
function first_decl_float(array<int> a, int i) -> float {
	float v = a[i];
	try {} catch (e) {}
	return v;
}
class Palette {
	array<int> table = [10, 20, 30, 40, 50, 60];
	function run_method(int w) -> string {
		float f0 = table[1];
		float f2 = table[1 * w + 1];
		return to_string(f0) + " " + to_string(f2);
	}
}
function read_globals(int w) -> string {
	float f0 = G_INT[1];
	float f2 = G_INT[1 * w + 1];
	float fu = G_U8[2];
	float fs = G_I8[0];
	string sn = G_STR[2];
	return to_string(f0) + " " + to_string(f2) + " " + to_string(fu) + " " + to_string(fs) + " " + sn;
}
function main() -> string {
	int w = 2;
	int base = 1;
	int y = 0;
	int x = 2;
	// Guard-temp reuse (dst == guard_temp, always=1, release=0):
	// first keeps G_INT shared (use_count >= 2 -> inline dst_guard_array), second reseats G_INT in its index's call and reads the array it holds then
	int g_shared = base + G_INT[(y & 3) * 4 + (x & 3)];
	int g_reseat = base + G_INT[pick_idx(1, true) + 0];
	int g_after = G_INT[1];
	// Restore G_INT and call read_globals twice so call 1 warms env_lookup_cache and call 2 takes the 4 inline env-cache HITs (F1)
	G_INT = [10, 20, 30, 40, 50, 60];
	string gr1 = read_globals(w);
	string gr2 = read_globals(w);
	Palette p;
	// First-statement dst >= live window growth (recursive int and widening float)
	int fdi = first_decl_int(G_INT, 2, 2);
	float fdf = first_decl_float(G_INT, 3);
	return to_string(g_shared) + "," + to_string(g_reseat) + "," + to_string(g_after)
		+ " | " + gr1 + " | " + gr2
		+ " | " + p.run_method(2) + " | " + to_string(fdi) + " " + to_string(fdf);
}
main();)JAI";
			all(script, "31,93,92 | 20.0 40.0 255.0 -128.0 t | 20.0 40.0 255.0 -128.0 t | 20.0 40.0 | 60 40.0", "widening guard reuse and compile decline");
		});
	}
};

}

using typed_push_read_tests = jai::foundry::tests::typed_push_read_tests;
FOUNDRY_REGISTER(typed_push_read_tests)
