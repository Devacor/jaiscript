// Class instances workers reach while a parallel region runs: element objects read, called, built and landed in outputs, and one
// C++ object (its wrapper, its script layer) every worker wraps through a host call. Each case runs many regions on 8 workers and
// holds the result to the serial loop's.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace {
struct shared_probe : jai::script_extensible {
	virtual ~shared_probe() = default;
	int64_t v = 5;
	int64_t read() const { return v; }
	void bump() { ++v; }
};
struct shared_mark { int64_t n = 3; };
}

namespace jai::foundry::tests {

class parallel_instance_counts_tests : public suite {
public:
	parallel_instance_counts_tests() : suite("Parallel Instance Counts") {}

	static std::string run(const std::string& program, size_t workers, const std::function<void(engine&)>& bind = {}) {
		auto e = make_engine();
		stdlib::register_all(*e);
		if (bind) { bind(*e); }
		e->parallel_thread_count(workers);
		e->execution_budget(0);
		try { return e->execute(program).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void forge_tests() override {
		test("an_object_holders_two_words_read_as_the_standard_library_lays_them_out", [this]() {
			check(detail::object_ref::layout_holds(), "a shared_ptr is (stored pointer, control block) here");
		});

		test("element_objects_read_call_build_and_return_through_many_regions", [this]() {
			// a zipped region reads each element's fields, runs its methods, builds and drops temporaries and lands a new object
			// in its output element; 150 regions of 512 elements, the serial loop's checksum on 1 and 8 workers
			const std::string defs = R"JAI(
class Vec { int x = 0; int y = 0; Vec(int a, int b) { x = a; y = b; } int dot(const Vec& o) { return x * o.x + y * o.y; } }
class Body {
	int id = 0; Vec p = Vec(0, 0); Vec v = Vec(1, 2);
	int step() { Vec t = Vec(p.x + v.x, p.y + v.y); p = t; if (p.x > 1000) { p = Vec(0, 0); } return p.dot(v) + id; }
}
function make_bodies(int n) -> array<Body> { array<Body> bs = []; for (int i = 0; i < n; ++i) { Body b = Body(); b.id = i; b.v = Vec(i % 7, i % 5); bs.push(b); } return bs; }
function make_outs(int n) -> array<Vec> { array<Vec> os = []; for (int i = 0; i < n; ++i) { os.push(Vec(0, 0)); } return os; }
function sum(var& os) -> int { int s = 0; for (auto& o : os) { s = (s * 31 + o.x + o.y) % 1000000007; } return s; }
)JAI";
			const std::string serial = defs + R"JAI(
array<Body> bodies = make_bodies(512); array<Vec> outs = make_outs(512);
for (int r = 0; r < 150; ++r) { for (int i = 0; i < 512; ++i) { int s = bodies[i].step(); Vec made = Vec(s, bodies[i].id); outs[i] = made; } }
sum(outs);
)JAI";
			const std::string parallel = defs + R"JAI(
array<Body> bodies = make_bodies(512); array<Vec> outs = make_outs(512);
for (int r = 0; r < 150; ++r) { parallel_for (auto& b, auto& o : bodies, outs) { int s = b.step(); Vec made = Vec(s, b.id); o = made; } }
sum(outs);
)JAI";
			const std::string expected = run(serial, 1);
			check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(parallel, workers), "zipped objects on " + std::to_string(workers) + " workers");
			}
		});

		test("a_script_layer_every_worker_reaches_through_a_host_call", [this]() {
			// every worker wraps the same C++ object's script layer, over and over: the layer and its counts are shared
			// a fresh object per engine: an object keeps its layer past its engine, so one object across engines tests something else
			auto bind = [](engine& e) {
				auto object = std::make_shared<shared_probe>();
				dynamic_binder<shared_probe>(e, "Probe").constructor<>().method("read", &shared_probe::read).build();
				e.add_function("probe", [object]() { return object; });
			};
			const std::string program = R"JAI(
class Layered : Probe { int extra = 2; Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();   // the wrap names shared_ptr<Layered> once before a region (a region interns no new name)
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 256; ++i) { xs.push(i); out.push(0); }
int total = 0;
for (int r = 0; r < 300; ++r) {
	parallel_for (int x, auto& o : xs, out) { var p = probe(); var q = probe(); o = 5 + q.extra + x; }
	for (int v : out) { total = (total + v) % 1000000007; }
}
total;
)JAI";
			int64_t expected = 0;
			for (int r = 0; r < 300; ++r) { for (int64_t x = 0; x < 256; ++x) { expected = (expected + 5 + 2 + x) % 1000000007; } }
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::to_string(expected), run(program, workers, bind), "a shared layer on " + std::to_string(workers) + " workers");
			}
		});

		test("a_bound_object_every_worker_wraps_again_through_a_host_call", [this]() {
			// a C++ object the script already wrapped, returned by a host call on every worker: each wrap finds the one wrapper and
			// reads its native holder (a copy of that holder raced its count across workers)
			// a fresh object per engine: an object keeps its layer past its engine, so one object across engines tests something else
			auto bind = [](engine& e) {
				auto object = std::make_shared<shared_probe>();
				dynamic_binder<shared_probe>(e, "Probe").constructor<>().method("read", &shared_probe::read).build();
				e.add_function("probe", [object]() { return object; });
			};
			const std::string program = "var warm = probe(); array<int> xs = []; array<int> out = []; for (int i = 0; i < 256; ++i) { xs.push(i); out.push(0); } "
			                            "for (int r = 0; r < 300; ++r) { parallel_for (int x, auto& o : xs, out) { var p = probe(); var q = p; o = x; } } out[5] + out[255];";
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::string("260"), run(program, workers, bind), "rewrapped on " + std::to_string(workers) + " workers");
			}
			// the first wrap of an object the script never saw happens inside the region, and works as the warm one does
			const std::string cold = program.substr(std::string("var warm = probe(); ").size());
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::string("260"), run(cold, workers, bind), "first wrapped on " + std::to_string(workers) + " workers");
			}
		});

		test("objects_a_region_returns_outlive_it_and_die_on_the_calling_thread", [this]() {
			// a region builds objects (with nested objects and strings) into its outputs; they are the caller's after the join, copied,
			// dropped and rebuilt across 100 regions; the class declares a destructor, so every death runs the chain
			const std::string program = R"JAI(
class Tag { string name = ""; Tag(string n) { name = n; } }
class Box { int n = 0; Tag tag = Tag("t"); Box(int k) { n = k; tag = Tag("box" + to_string(k % 9)); } ~Box() { } }
array<int> xs = []; array<Box> out = [];
for (int i = 0; i < 300; ++i) { xs.push(i); out.push(Box(0)); }
int total = 0;
for (int r = 0; r < 100; ++r) {
	parallel_for (int x, auto& o : xs, out) { Box b = Box(x + r); Box c = b; o = c; }
	array<Box> kept = out;
	for (auto& k : kept) { total = (total + k.n + k.tag.name.size()) % 1000000007; }
}
total;
)JAI";
			int64_t expected = 0;
			for (int r = 0; r < 100; ++r) { for (int64_t x = 0; x < 300; ++x) { expected = (expected + x + r + 4) % 1000000007; } }
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::to_string(expected), run(program, workers), "returned objects on " + std::to_string(workers) + " workers");
			}
		});

		// Shared objects: a C++ object's script layer every worker reaches through a host call is read through a borrow. Its fields'
		// blocks are tagged to the main thread in a canary build (JAISCRIPT_DIAG_XTHREAD_RC), so a worker's count touch reports there.
		auto bind_shared = [](engine& e) {
			auto object = std::make_shared<shared_probe>();
			dynamic_binder<shared_probe>(e, "Probe").constructor<>().method("read", &shared_probe::read).build();
			e.add_function("probe", [object]() { return object; });
			e.add_function("tag", [](script_value v) {
#ifdef JAISCRIPT_DIAG_XTHREAD_RC
				v.diag_tag_single_thread();
#endif
				return true;
			});
		};
		const std::string shared_defs = R"JAI(
class Leaf { int n = 3; string label = ""; Leaf() {} }
class Layered : Probe { int extra = 2; string name = ""; array<int> list = []; Leaf leaf = Leaf(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
held.name = "layer-" + to_string(7) + "-name-long-enough-to-own-a-heap-block";
held.list = [1, 2, 3, 4];
held.leaf.label = "leaf-" + to_string(11) + "-label-long-enough-to-own-a-heap-block";
tag(held.name);
tag(held.leaf.label);
var warm = probe();
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 512; ++i) { xs.push(i); out.push(0); }
int total = 0;
)JAI";

		test("workers_copy_a_string_field_of_one_shared_layer", [this, bind_shared, shared_defs]() {
			const std::string program = shared_defs + R"JAI(
for (int r = 0; r < 200; ++r) {
	parallel_for (int x, auto& o : xs, out) { var q = probe(); string s = q.name; string t = s; o = s.size() + t.size() + q.name.size() + x; }
	for (int v : out) { total = (total + v) % 1000000007; }
}
total + held.name.size();
)JAI";
			int64_t expected = 0;
			for (int r = 0; r < 200; ++r) { for (int64_t x = 0; x < 512; ++x) { expected = (expected + 3 * 44 + x) % 1000000007; } }
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::to_string(expected + 44), run(program, workers, bind_shared), "a shared layer's string on " + std::to_string(workers) + " workers");
			}
		});

		test("workers_copy_object_and_array_fields_of_one_shared_layer", [this, bind_shared, shared_defs]() {
			const std::string program = shared_defs + R"JAI(
for (int r = 0; r < 200; ++r) {
	parallel_for (int x, auto& o : xs, out) { var q = probe(); var leaf = q.leaf; var l = q.list; string lab = leaf.label; o = leaf.n + l.size() + lab.size() + q.leaf.n + x; }
	for (int v : out) { total = (total + v) % 1000000007; }
}
total + held.leaf.label.size();
)JAI";
			int64_t expected = 0;
			for (int r = 0; r < 200; ++r) { for (int64_t x = 0; x < 512; ++x) { expected = (expected + 3 + 4 + 45 + 3 + x) % 1000000007; } }
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(std::to_string(expected + 45), run(program, workers, bind_shared), "a shared layer's object and array on " + std::to_string(workers) + " workers");
			}
		});

		// What a worker reads of such an object is its own copy and stands for the program's: a map finds it, and one that stores it holds the object's
		// own array after the loop
		test("an_array_of_one_shared_layer_is_the_key_a_worker_finds", [this, bind_shared, shared_defs]() {
			const std::string program = shared_defs + R"JAI(
class Seen { map<array<int>, int> am; int o = 0; }
array<Seen> es = [Seen(), Seen(), Seen()]; es[1].am[held.list] = 7;
LOOP { var p = probe(); e.o = e.am.has(p.list) ? 1 : 2; if (e.o == 1 || e.am.size() == 1) { e.am[p.list] = 5; } }
string s = ""; for (const Seen& e : es) { s += `${e.o} ${e.am.has(held.list)} ${e.am.size()};`; }
s;
)JAI";
			const auto with = [&](const std::string& loop) { std::string p = program; return p.replace(p.find("LOOP"), 4, loop); };
			const std::string expected = "2 false 0;1 true 1;2 false 0;";
			check_eq(expected, run(with("for (Seen& e : es)"), 1, bind_shared), "a plain loop");
			for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
				check_eq(expected, run(with("parallel_for (Seen& e : es)"), workers, bind_shared), std::to_string(workers) + " workers");
			}
		});

		const std::string held_defs = R"JAI(using math::vec2;
class K { int a = 1; K() {} K(int n) : a(n) {} void grow() { a += 1; } int peek() { return a; } }
class V { int a = 1; V() {} V(int n) : a(n) {} bool operator==(const V& o) { return a == o.a; } int hash() { return a; } }
class W { int a = 1; W() {} W(int n) : a(n) {} bool operator<(const W& o) { return a < o.a; } }
class Leaf { map<array<int>, int> am; int n = 3; }
class Inner { K k; array<int> list = [1, 2]; array<K> ks = [K(), K()]; }
class Layered : Probe {
	array<int> list = [3, 1, 2]; array<int> ds = [3, 1, 2]; array<array<int>> rows = [[1, 2], [3]]; array<K> ks = [K(1), K(2)]; array<array<K>> grid = [[K(), K()]];
	array<string> words = ["one"]; string word = "word"; array<vec2> ats = [vec2(1.0, 2.0)]; Inner inner = Inner(); Leaf leaf = Leaf(); Leaf twin = Leaf(); V v = V(4); W w = W(5);
	shared_ptr<K> best; array<shared_ptr<K>> all; map<array<int>, int> apart; map<array<int>, int> same; map<K, int> of; map<V, int> vm; map<W, int> wm; array<map<array<int>, int>> maps;
	array<var> mixed; map<string, var> named;
	Layered() : super() {}
}
class Seen { array<int> l; map<array<int>, int> am; map<K, int> km; map<V, int> vm; int o = 0; void take(array<int>& a) { a.push(9); } int sum(array<int>& a) { return a.size(); } }
var held = probe(); extend(held, Layered); var warm = probe();
array<int> key = [1, 2]; array<int> other = [1, 2]; K gk; K gl; V gv = V(6); W gw = W(7);
held.best = make_shared<K>(); held.all.push(held.best); held.all.push(make_shared<K>());
held.apart[key] = 5; held.same[key] = 5; held.of[gk] = 6; held.maps.push({}); held.maps[0][key] = 7; held.leaf.am[key] = 1; held.twin.am[key] = 1; held.vm[V(6)] = 6; held.wm[W(7)] = 7;
array<K> typed = [K(1), K(2)]; held.mixed.push(typed); held.mixed.push(3); held.named["k"] = typed;
map<array<int>, int> am; am[held.list] = 1; am[held.rows[1]] = 2; map<K, int> km; km[held.inner.k] = 3; km[held.ks[1]] = 4; map<V, int> vm; vm[V(4)] = 1; map<W, int> wm; wm[W(5)] = 1;
array<int> idx; array<string> out; array<Seen> es; for (int i = 0; i < 16; ++i) { idx.push(i); out.push(""); es.push(Seen()); }
int asked(const map<array<int>, int>& m, const array<int>& k) { return m.has(k) ? 1 : 0; }
int counted(array<int>& a) { return a.size(); }
void push_to(array<int>& a) { a.push(9); }
void bump(int& x) { x += 1; }
void poke() { auto q = probe(); q.list.push(9); }
void poke_at(var q) { q.list.push(9); }
array<int> listed() { auto q = probe(); return q.list; }
string state() { return `${held.list} ${held.ds} ${held.rows} ${held.ks[1].a} ${held.grid[0][1].a} ${held.words} ${held.word} ${held.ats[0].x} ${held.inner.list} ${held.inner.ks[1].a} ${held.all[0].a} ${held.all.size()} ${held.apart.size()} ${held.apart.get(key, -1)} ${held.vm.size()} ${held.mixed[0][1].a} ${held.named["k"][1].a}`; }
string before = state();
)JAI";
		const std::string held_shown = "\n`${out[3]} | ${state() == before}`;";

		// A write into what a shared object's field holds would reach the worker's copy alone: the read of the field refuses it, and the object stays
		// as it was
		test("a_write_into_what_a_shared_object_holds_is_refused", [this, bind_shared, held_defs]() {
			struct refused { const char* body; const char* member; };
			const refused writes[] = {
				{ R"JAI(p.list.push(9);)JAI", "list" },
				{ R"JAI(p.list[0] = 9;)JAI", "list" },
				{ R"JAI(p.list[0] += 9;)JAI", "list" },
				{ R"JAI(++p.list[0];)JAI", "list" },
				{ R"JAI(p.list[0]++;)JAI", "list" },
				{ R"JAI(p.list.clear();)JAI", "list" },
				{ R"JAI(p.list.insert(0, 9);)JAI", "list" },
				{ R"JAI(p.list.fill(9);)JAI", "list" },
				{ R"JAI(p.list.resize(9);)JAI", "list" },
				{ R"JAI(p.ds.sort();)JAI", "ds" },
				{ R"JAI(p.list.pop();)JAI", "list" },
				{ R"JAI(p.apart[key] = 9;)JAI", "apart" },
				{ R"JAI(p.apart[key] += 9;)JAI", "apart" },
				{ R"JAI(p.apart.clear();)JAI", "apart" },
				{ R"JAI(p.apart.remove(key);)JAI", "apart" },
				{ R"JAI(p.rows[1].push(9);)JAI", "rows" },
				{ R"JAI(p.rows[1][0] = 9;)JAI", "rows" },
				{ R"JAI(p.rows.back().push(9);)JAI", "rows" },
				{ R"JAI(push_to(p.rows[1]);)JAI", "rows" },
				{ R"JAI(bump(p.list[0]);)JAI", "list" },
				{ R"JAI(Seen own; own.take(p.rows[1]);)JAI", "rows" },
				{ R"JAI(p.words[0].append("9");)JAI", "words" },
				{ R"JAI(p.words[0] += "9";)JAI", "words" },
				{ R"JAI(p.word.append("9");)JAI", "word" },
				{ R"JAI(p.ats[0].x = 9.0;)JAI", "ats" },
				{ R"JAI(p.inner.list.push(9);)JAI", "list" },
				{ R"JAI(p.inner.ks[1].a = 9;)JAI", "ks" },
				{ R"JAI(p.ks[1].a = 9;)JAI", "ks" },
				{ R"JAI(p.ks[1] = K(9);)JAI", "ks" },
				{ R"JAI(p.ks.push(K());)JAI", "ks" },
				{ R"JAI(p.grid[0][1].a = 9;)JAI", "grid" },
				{ R"JAI(p.all[0] = p.all[1];)JAI", "all" },
				{ R"JAI(p.all[0].a = 9;)JAI", "a" },
				{ R"JAI(p.mixed[0][1].a = 9;)JAI", "mixed" },
				{ R"JAI(p.named["k"][0] = K(9);)JAI", "named" },
				{ R"JAI(for (auto& x : p.list) { x = 9; })JAI", "list" },
				{ R"JAI(for (auto& r : p.rows) { r.push(9); })JAI", "rows" },
				{ R"JAI(for (auto& r : p.rows) { for (auto& x : r) { x = 9; } })JAI", "rows" },
				{ R"JAI(for (auto& k : p.ks) { k.a = 9; })JAI", "ks" },
				{ R"JAI(for (auto& [k, x] : p.apart) { x = 9; })JAI", "apart" },
				{ R"JAI(for (auto& r : p.rows) { auto& first = r[0]; first = 9; })JAI", "rows" },
				{ R"JAI((i % 2 == 0 ? p.list : p.ds).push(9);)JAI", "" },
				{ R"JAI(poke();)JAI", "list" },
				{ R"JAI(poke_at(p);)JAI", "list" },
			};
			const refused methods[] = {
				{ R"JAI(p.ks[1].grow();)JAI", "grow" },
				{ R"JAI(out[i] = `${p.ks[1].peek()}`;)JAI", "peek" },
				{ R"JAI(p.grid[0][1].grow();)JAI", "grow" },
				{ R"JAI(for (auto& k : p.ks) { k.grow(); })JAI", "grow" },
				{ R"JAI(p.all[0].grow();)JAI", "grow" },
				{ R"JAI(p.inner.k.grow();)JAI", "grow" },
				{ R"JAI(p.mixed[0][1].grow();)JAI", "grow" },
				{ R"JAI(p.mixed[0].back().grow();)JAI", "grow" },
				{ R"JAI(out[i] = `${p.mixed[0][1].peek()}`;)JAI", "peek" },
				{ R"JAI(p.named["k"][1].grow();)JAI", "grow" },
				{ R"JAI(for (auto& k : p.mixed[0]) { k.grow(); })JAI", "grow" },
				{ R"JAI(auto& r = p.named["k"]; r[1].grow();)JAI", "grow" },
				{ R"JAI(auto& r = p.grid[0]; r[0].grow(); r.size();)JAI", "grow" },
				{ R"JAI(auto& k = p.ks[1]; k.grow(); if (i == 99) { k.peek(); })JAI", "grow" },
			};
			std::string wrong;
			const auto expect = [&](const refused& row, const std::string& text) {
				const std::string program = held_defs + "string text = \"ran\"; try { parallel_for (int i : idx) { auto p = probe(); " + row.body +
					" } } catch (e) { text = to_string(e); }\n`${text} | ${state() == before}`;";
				for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
					const std::string got = run(program, workers, bind_shared);
					const std::string named = *row.member ? std::string("'") + row.member + "'" : std::string();
					if (got.find(named) == std::string::npos || got.find(text) == std::string::npos || !got.ends_with(" | true")) {
						wrong += std::string(row.body) + " on " + std::to_string(workers) + " workers: " + got + "\n";
					}
				}
			};
			for (const refused& row : writes) { expect(row, "is stored on a shared object in a parallel body"); }
			for (const refused& row : methods) { expect(row, "cannot run on a shared object in a parallel body"); }
			check_eq(std::string(), wrong);
		});

		// ... and what a body only reads, or writes in a copy of its own, is what a plain loop gives
		test("what_a_worker_reads_of_a_shared_object_is_what_a_plain_loop_reads", [this, bind_shared, held_defs, held_shown]() {
			const char* const reads[] = {
				R"JAI(out[i] = `${p.apart.has(key)} ${p.apart.has(other)} ${p.apart[key]} ${p.apart.get(key, -1)} ${p.maps[0].has(key)} ${p.leaf.am.has(key)} ${asked(p.apart, key)}`;)JAI",
				R"JAI(out[i] = `${p.of.has(gk)} ${p.of.has(gl)} ${p.of.get(gk, -1)}`;)JAI",
				R"JAI(out[i] = `${p.vm.has(gv)} ${p.vm.get(gv, 0)} ${p.vm.has(V(6))} ${p.vm.has(V(1))} ${p.wm.has(gw)} ${p.wm.has(W(7))} ${p.wm.has(W(1))}`;)JAI",
				R"JAI(out[i] = `${am.has(p.list)} ${am.has(p.rows[1])} ${am.has(p.rows[0])} ${am.get(p.list, -1)}`;)JAI",
				R"JAI(out[i] = `${km.has(p.inner.k)} ${km.has(p.ks[1])} ${km.has(p.ks[0])}`;)JAI",
				R"JAI(out[i] = `${vm.has(p.v)} ${wm.has(p.w)} ${vm.has(p.ks[0].a == 1 ? V(4) : V(5))}`;)JAI",
				R"JAI(map<array<int>, int> own; own[p.list] = 1; own[p.list] = 2; map<K, int> of; of[p.inner.k] = 1; of[p.inner.k] = 2; map<V, int> by; by[p.v] = 1; by[p.v] = 2; by[V(4)] = 3; out[i] = `${own.size()} ${own.has(p.list)} ${of.size()} ${of.has(p.inner.k)} ${by.size()} ${by.has(p.v)}`;)JAI",
				R"JAI(out[i] = `${p.apart == p.same} ${p.apart == p.apart} ${p.leaf == p.twin} ${p.leaf == p.leaf} ${p.list == p.ds} ${p.list == p.rows[0]}`;)JAI",
				R"JAI(out[i] = `${same_object(p.list, p.list)} ${same_object(p.list, p.ds)} ${same_object(p.inner.k, p.inner.k)} ${same_object(p.best, p.all[0])} ${p.best == p.all[0]} ${p.best == p.all[1]}`;)JAI",
				R"JAI(string s = ""; for (const auto& [k, x] : p.apart) { s += `${p.apart.has(k)} ${k == key} ${x}`; } out[i] = s;)JAI",
				R"JAI(var c = p.apart; Leaf l = p.leaf; var at = p.list; out[i] = `${c.has(key)} ${c.size()} ${l.am.has(key)} ${l.am.size()} ${am.has(at)}`;)JAI",
				R"JAI(var l = p.list; l.push(9); l[0] = 4; auto r = p.rows; r[0].push(9); auto c = p.apart; c[other] = 8; out[i] = `${l} ${r} ${c.size()} ${p.list} ${p.rows} ${p.apart.size()}`;)JAI",
				R"JAI(Inner own = p.inner; own.list.push(9); own.k.a = 7; own.ks[0].a = 8; K k = p.ks[1]; k.grow(); out[i] = `${own.list} ${own.k.a} ${own.ks[0].a} ${k.peek()} ${p.inner.list} ${p.inner.k.a} ${p.inner.ks[0].a} ${p.ks[1].a}`;)JAI",
				R"JAI(var l = [p.list, p.ds]; l[0].push(9); array<array<int>> m; m.push(p.list); m[0].push(8); map<string, array<int>> n; n["a"] = p.list; n["a"].push(7); Seen s; s.l = p.list; s.l.push(6); var f = listed(); f.push(5); out[i] = `${l} ${m} ${n["a"]} ${s.l} ${f} ${p.list}`;)JAI",
				R"JAI(int s = 0; for (auto& x : p.list) { s += x; } for (auto& r : p.rows) { s += r.size() + counted(r); } for (auto& k : p.ks) { s += k.a; } for (auto r : p.rows) { r.push(9); s += r.size(); } for (K k : p.ks) { k.grow(); s += k.peek(); } Seen e; s += e.sum(p.rows[0]) + counted(p.rows[0]); out[i] = `${s} ${p.rows}`;)JAI",
				R"JAI(var c = p.mixed[0]; c[1].grow(); array<K> own = p.named["k"]; own[0].grow(); int s = 0; for (auto& k : p.mixed[0]) { s += k.a; } out[i] = `${c[1].a} ${own[0].a} ${s} ${p.mixed[0].size()} ${p.mixed.size()} ${p.mixed[0][1].a} ${p.mixed[1]} ${p.named["k"][1].a}`;)JAI",
				R"JAI(out[i] = `${p.read()} ${p.list.size()} ${p.list.contains(1)} ${p.rows[1].size()} ${p.list.back()} ${p.word.size()} ${p.words[0].size()} ${p.word.contains("w")} ${p.rows[1].join("")} ${p.all[1].a} ${p.ats[0].x} ${p.apart.empty()}`;)JAI",
			};
			std::string wrong;
			const auto compare = [&](const std::string& name, const std::string& plain, const std::string& parallel) {
				const std::string expected = run(plain, 1, bind_shared);
				if (expected.starts_with("throw:") || expected.ends_with("| false")) { wrong += name + " as a plain loop: " + expected + "\n"; return; }
				for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
					const std::string got = run(parallel, workers, bind_shared);
					if (got != expected) { wrong += name + " on " + std::to_string(workers) + " workers: " + got + ", a plain loop: " + expected + "\n"; }
				}
			};
			for (const char* body : reads) {
				const std::string loop = std::string("for (int i : idx) { auto p = probe(); ") + body + " }";
				compare(body, held_defs + loop + held_shown, held_defs + "parallel_" + loop + held_shown);
			}
			const std::string stored = R"JAI(for (Seen& e : es) { auto p = probe(); e.am[p.list] = 5; e.am[p.rows[1]] = 6; e.km[p.inner.k] = 7; e.km[p.ks[1]] = 8; e.vm[p.v] = 9; e.o = (e.am.has(p.list) ? 1 : 0) + (e.km.has(p.inner.k) ? 2 : 0) + (e.km.has(p.ks[1]) ? 4 : 0) + (e.vm.has(p.v) ? 8 : 0); })JAI";
			const std::string after = R"JAI(
string s = ""; for (int i = 0; i < 2; ++i) { const Seen& e = es[i]; s += `${e.o} ${e.am.has(held.list)} ${e.am.has(held.rows[1])} ${e.am.size()} ${e.km.has(held.inner.k)} ${e.km.has(held.ks[1])} ${e.km.has(held.ks[0])} ${e.km.size()} ${e.vm.has(V(4))} ${e.vm.size()};`; } s;)JAI";
			compare("keys that stay", held_defs + stored + after, held_defs + "parallel_" + stored + after);
			check_eq(std::string(), wrong);
		});

		// A worker's copy of what a shared object holds lasts for its region: the next one reads what the program made of the object meanwhile
		test("a_change_between_two_regions_is_seen_by_the_second", [this, bind_shared, held_defs]() {
			const std::string program = held_defs + R"JAI(
string show = "";
for (int r = 0; r < 3; ++r) {
	LOOP (int i : idx) { auto p = probe(); out[i] = `${p.list} ${p.apart.size()} ${p.apart.get(key, -1)} ${p.ks[1].a} ${p.inner.list} ${p.word} ${am.has(p.list)}`; }
	show += out[3] + (out[3] == out[15] ? ";" : " differ;");
	held.list.push(r); held.apart[key] = 10 + r; held.ks[1].a = 20 + r; held.inner.list[0] = 30 + r; held.word = `word ${r}`;
	if (r == 1) { held.list = [7]; held.apart[[r]] = r; }
}
show;
)JAI";
			const auto with = [&](const std::string& loop) { std::string p = program; return p.replace(p.find("LOOP"), 4, loop); };
			const std::string expected = run(with("for"), 1, bind_shared);
			check_eq(std::string("[3, 1, 2] 1 5 2 [1, 2] word true;[3, 1, 2, 0] 1 10 20 [30, 2] word 0 true;[7] 2 11 21 [31, 2] word 1 false;"), expected, "a plain loop");
			for (size_t workers : { size_t(1), size_t(2), size_t(8) }) { check_eq(expected, run(with("parallel_for"), workers, bind_shared), std::to_string(workers) + " workers"); }
		});

		// One copy of a container serves every iteration of a lane: the host marks each copy it is handed, so an unmarked one is a new one
		test("a_large_array_of_a_shared_object_is_copied_once_a_lane", [this, bind_shared]() {
			for (size_t workers : { size_t(1), size_t(2), size_t(8) }) {
				std::atomic<int64_t> copies{0}, reads{0};
				const auto bind = [&](engine& e) {
					bind_shared(e);
					e.add_function("marked", [&copies, &reads](script_value v) {
						auto& ints = const_cast<script_array*>(v.unchecked_array_node())->ints();
						++reads;
						if (ints[0] == 0) { ++copies; ints[0] = 1; }
						return static_cast<int64_t>(ints.size());
					});
				};
				const std::string got = run(R"JAI(
class Layered : Probe { array<int> big; Layered() : super() {} }
var held = probe(); extend(held, Layered); held.big.resize(100000); var warm = probe();
array<int> xs; array<int> out; for (int i = 0; i < 1000; ++i) { xs.push(i); out.push(0); }
parallel_for (int x, auto& o : xs, out) { auto p = probe(); o = marked(p.big) + marked(p.big) + p.big[x]; }
int total = 0; for (int v : out) { total += v; }
`${total} ${held.big[0]}`;
)JAI", workers, bind);
				check_eq(std::string("200000001 0"), got, "the third read of an iteration sees the mark, the program's array none");
				check_eq(int64_t(2000), reads.load(), "reads on " + std::to_string(workers) + " workers");
				check(copies.load() >= 1 && copies.load() <= static_cast<int64_t>(workers), std::to_string(copies.load()) + " copies on " + std::to_string(workers) + " workers");
			}
		});

		test("workers_read_arrays_of_objects_in_one_shared_layer", [this, bind_shared]() {
			const std::string body = R"JAI(
class Leaf { int n = 3; string label = "a leaf"; }
class Layered : Probe { array<Leaf> leaves = [Leaf(), Leaf(), Leaf()]; array<shared_ptr<Leaf>> links = []; Layered() : super() {} }
var held = probe();
extend(held, Layered);
held.links.push(new Leaf());
held.leaves[2].label = "another leaf";
var warm = probe();
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 64; ++i) { xs.push(i); out.push(0); }
int total = 0;
for (int r = 0; r < 20; ++r) {
	LOOP
	for (int v : out) { total += v; }
}
total;
)JAI";
			auto with = [&](const std::string& loop) { std::string p = body; p.replace(p.find("LOOP"), 4, loop); return p; };
			for (const std::string field : { "leaves", "links" }) {
				const std::string read = "{ var p = probe(); var all = p." + field + "; var one = all[" + (field == "links" ? "0" : "x % 3") + "]; string label = one.label; o = all.size() + label.size() + one.n + x; }";
				const std::string expected = run(with("for (int x = 0; x < 64; ++x) { auto& o = out[x]; " + read + " }"), 1, bind_shared);
				check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
				for (size_t workers : { size_t(1), size_t(8) }) {
					check_eq(expected, run(with("parallel_for (int x, auto& o : xs, out) " + read), workers, bind_shared), field + " on " + std::to_string(workers) + " workers");
				}
			}
		});

		test("a_shared_layer_copied_by_value_shares_nothing_it_holds_by_value", [this, bind_shared]() {
			const std::string body = R"JAI(
class Leaf { int n = 3; string label = "a leaf"; }
class Inner { Leaf leaf; array<Leaf> list = [Leaf(), Leaf()]; map<string, Leaf> named = {"a": Leaf()}; }
class Layered : Probe { Inner inner = Inner(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<int> xs = []; array<Inner> got = [];
for (int i = 0; i < 64; ++i) { xs.push(i); got.push(Inner()); }
LOOP
got[5].@.n = 50; got[5].list.push(Leaf());
int letters = 0; for (const Leaf& l : got[5].list) { letters += l.label.size(); }
`${held.inner.@.n} ${got[7].@.n} ${got[5].@.n} ${got[5].list.size()} ${letters}`;
)JAI";
			for (const std::string part : { "leaf", "list[1]", "named[\"a\"]" }) {
				for (const std::string copy : { "Inner own = p.inner; g = own;", "g = p.inner;", "Inner own = p.inner; own.@.n = x + 3; g = own;",
				                                "g.leaf = p.inner.leaf; g.list = p.inner.list; g.named = p.inner.named;" }) {
					const auto with = [&](const std::string& head, const std::string& tail) {
						std::string p = body;
						p.replace(p.find("LOOP"), 4, head + " { var p = probe(); " + copy + " }" + tail);
						for (size_t at = p.find('@'); at != std::string::npos; at = p.find('@')) { p.replace(at, 1, part); }
						return p;
					};
					const std::string expected = run(with("for (int x = 0; x < 64; ++x) { auto& g = got[x];", " }"), 1, bind_shared);
					check(expected.rfind("3 ", 0) == 0, "the serial loop runs: " + expected);
					for (size_t workers : { size_t(1), size_t(8) }) {
						check_eq(expected, run(with("parallel_for (int x, auto& g : xs, got)", ""), workers, bind_shared), part + " of " + copy + " on " + std::to_string(workers) + " workers");
					}
				}
			}
		});

		test("an_array_the_loop_writes_is_not_read_through_a_host_call", [this, bind_shared]() {
			// each read copies the field: beside the lanes that write what it holds, on any worker count, it is refused; other fields and a loop that writes none are read
			const std::string body = R"JAI(
class Leaf { int n = 3; }
class Inner { array<Leaf> list; int k = 2; }
class Layered : Probe { array<Leaf> leaves; array<int> list; array<array<int>> rows = [[1, 2], []]; Inner inner = Inner(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
array<int> out = [];
for (int i = 0; i < 16; ++i) { Leaf l; l.n = i; held.leaves.push(l); held.inner.list.push(l); held.list.push(i); held.rows[1].push(i); out.push(0); }
var warm = probe();
string end = "";
try { LOOP } catch (e) { end = `${e}`; }
`${end}${out} ${held.leaves[2].n}`;
)JAI";
			const auto with = [&](const std::string& loop) { std::string p = body; return p.replace(p.find("LOOP"), 4, loop); };
			struct read { const char* element; const char* walked; const char* text; bool refused; };
			for (const read& r : { read{ "Leaf& l", "held.leaves", "l.n += 1; o = p.leaves[3].n;", true }, read{ "Leaf& l", "held.leaves", "o = p.leaves.size();", true },
			                       read{ "int& l", "held.list", "l += 1; o = p.list[3];", true }, read{ "int& l", "held.rows[1]", "l += 1; o = p.rows[1][3];", true },
			                       read{ "Leaf& l", "held.inner.list", "l.n += 1; var in = p.inner; o = in.list[3].n;", true }, read{ "Leaf& l", "held.inner.list", "l.n += 1; Inner own = p.inner; o = own.k;", true },
			                       read{ "Leaf& l", "held.leaves", "l.n += 1; o = p.list[3] + p.inner.k + p.rows[1][4] + l.n;", false }, read{ "const Leaf& l", "held.leaves", "o = p.leaves[3].n + l.n;", false } }) {
				const std::string text = std::string("{ var p = probe(); ") + r.text + " }";
				const std::string expected = r.refused ? "Read of an array the parallel loop writes (a body reads only its own element of it)"
					: run(with("for (int i = 0; i < 16; ++i) { " + std::string(r.element) + " = " + r.walked + "[i]; int& o = out[i]; " + text + " }"), 1, bind_shared);
				check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
				for (size_t workers : { size_t(1), size_t(8) }) {
					const std::string got = run(with("parallel_for (" + std::string(r.element) + ", int& o : " + r.walked + ", out) " + text), workers, bind_shared);
					check_eq(expected, r.refused ? got.substr(0, expected.size()) : got, std::string(r.text) + " beside " + r.walked + " on " + std::to_string(workers) + " workers");
				}
			}
		});

		test("a_script_object_a_host_call_returns_is_refused_where_it_is_a_walked_element", [this, bind_shared]() {
			// a lane may write any handle element, so no other reads it through the object a host call returns; what a store out[i] = p replaces is no element of a lane's
			const std::string body = R"JAI(
class Leaf { int n = 3; }
class Layered : Probe { shared_ptr<Leaf> best; array<shared_ptr<Leaf>> all; Layered() : super() {} }
var held = probe();
extend(held, Layered);
array<shared_ptr<Leaf>> handles; array<shared_ptr<Leaf>> taken; array<int> out; array<int> idx; array<int> also;
for (int i = 0; i < 16; ++i) { also.push(i); handles.push(make_shared<Leaf>()); held.all.push(make_shared<Leaf>()); held.all[i].n = i; taken.push(make_shared<Leaf>()); out.push(0); idx.push(i); }
held.best = CHOSEN;
var warm = probe();
string end = "";
for (int lap = 0; lap < 20 && end == ""; ++lap) { try { LOOP } catch (e) { end = `${e}`; } }
`${end}${out} ${handles[2].n} ${taken[3].n}`;
)JAI";
			const auto with = [&](const std::string& loop, const std::string& chosen) {
				std::string p = body;
				p.replace(p.find("CHOSEN"), 6, chosen);
				return p.replace(p.find("LOOP"), 4, loop);
			};
			std::string wrong;   // every row that fails, not the first
			const auto same = [&wrong](const std::string& expected, const std::string& got, const std::string& row) { if (expected != got) { wrong += "\n" + row + ": expected " + expected.substr(0, 160) + ", got " + got.substr(0, 160); } };
			struct read { const char* element; const char* walked; const char* text; const char* chosen; bool refused; };
			for (const read& r : { read{ "auto& l", "handles", "l.n += 1; out[i] = p.best.n;", "handles[3]", true }, read{ "const auto& l", "handles", "out[i] = l.n + p.best.n;", "handles[3]", true },
			                       read{ "auto& l", "handles", "l.n += 1; out[i] = p.best.n + l.n;", "held.all[3]", false }, read{ "int l", "also", "taken[i] = p.all[i]; out[i] = l;", "held.all[3]", false } }) {
				const std::string text = std::string("{ var p = probe(); ") + r.text + " }";
				const std::string expected = r.refused ? "a host call in a parallel body returned an object one of its iterations owns (an element, or an object a chunk made)"
					: run(with("for (int i = 0; i < 16; ++i) { " + std::string(r.element) + " = " + r.walked + "[i]; " + text + " }", r.chosen), 1, bind_shared);
				check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
				for (size_t workers : { size_t(1), size_t(8) }) {
					const std::string got = run(with("parallel_for (" + std::string(r.element) + ", int i : " + r.walked + ", idx) " + text, r.chosen), workers, bind_shared);
					same(expected, r.refused ? got.substr(0, expected.size()) : got, std::string(r.text) + " with " + r.chosen + " on " + std::to_string(workers) + " workers");
				}
			}
			// the step of a reduce writes its elements' objects too
			for (const auto& [chosen, expected] : { std::pair{ "handles[3]", "a host call in a parallel body returned an object one of its iterations owns" }, std::pair{ "held.all[3]", "[112, " } }) {
				const std::string step = "(int a, shared_ptr<Leaf> l) => { var p = probe(); l.n += 1; return a + l.n + p.best.n; }";
				const std::string got = run(with("if (lap == 0) { out[0] = parallel_reduce(handles, 0, " + step + ", (int a, int b) => a + b); }", chosen), 8, bind_shared);
				same(expected, got.substr(0, std::string(expected).size()), std::string("a reduce with ") + chosen);
			}
			check_eq(std::string(), wrong);
		});

		test("a_map_the_lanes_put_keys_into_is_not_read_through_a_host_call", [this, bind_shared]() {
			// the elements' maps share one key, so each lane swaps it in its own where the body names the map: another that then reads or copies such a map out of the
			// object a host call returns is refused; a body that never names the map swaps none, and its copy of an element stands
			const std::string body = R"JAI(
class Leaf { map<array<int>, int> am; int n = 3; }
class Inner { array<Leaf> list; int k = 2; }
class Layered : Probe { array<Leaf> leaves; array<shared_ptr<Leaf>> handles; array<map<array<int>, int>> maps; Inner inner = Inner(); map<array<int>, int> apart; Layered() : super() {} }
var held = probe();
extend(held, Layered);
array<int> key = [1, 2]; array<int> out = [];
void fill(auto& l, int i) { l.am[key] = i; l.n = i; }
for (int i = 0; i < 16; ++i) { held.leaves.push(Leaf()); fill(held.leaves[i], i); held.inner.list.push(Leaf()); fill(held.inner.list[i], i); held.maps.push({}); held.maps[i][key] = i; out.push(0); }
held.apart[key] = 5;
var warm = probe();
string end = "";
for (int lap = 0; lap < 20 && end == ""; ++lap) { try { LOOP } catch (e) { end = `${e}`; } }
`${end}${out} ${held.leaves[2].am.has(key)} ${held.inner.list[2].am.has(key)} ${held.maps[2].has(key)}`;
)JAI";
			const auto with = [&](const std::string& loop) { std::string p = body; return p.replace(p.find("LOOP"), 4, loop); };
			std::string wrong;   // every row that fails, not the first
			const auto same = [&wrong](const std::string& expected, const std::string& got, const std::string& row) { if (expected != got) { wrong += "\n" + row + ": expected " + expected.substr(0, 160) + ", got " + got.substr(0, 160); } };
			struct read { const char* element; const char* walked; const char* text; bool refused; };
			for (const read& r : { read{ "const Leaf& l", "held.leaves", "o = p.leaves[3].am.size();", true }, read{ "const Leaf& l", "held.leaves", "Leaf own = p.leaves[3]; o = own.am.size();", true },
			                       read{ "const Leaf& l", "held.leaves", "Leaf own = p.leaves[3]; o = own.n + l.am.size();", true }, read{ "const Leaf& l", "held.leaves", "Leaf own = p.leaves[3]; o = own.n;", false },
			                       read{ "const Leaf& l", "held.leaves", "o = (p.leaves[3] == p.leaves[4] ? 1 : 2) + l.am.size();", true }, read{ "const Leaf& l", "held.leaves", "string s = `${p.leaves[3]}`; o = s.size() + l.am.size();", true },
			                       read{ "const Leaf& l", "held.inner.list", "var in = p.inner; o = in.list[3].am.size();", true },
			                       read{ "const auto& l", "held.maps", "o = p.maps[3].size();", true }, read{ "const Leaf& l", "held.leaves", "o = p.leaves[3].n + l.am[key];", false },
			                       read{ "Leaf& l", "held.leaves", "l.am[key] += 1; o = p.apart.size() + p.maps[3].size() + l.am.size();", false } }) {
				const std::string text = std::string("{ var p = probe(); ") + r.text + " }";
				const std::string expected = r.refused ? "Read of an array the parallel loop writes (a body reads only its own element of it)"
					: run(with("for (int i = 0; i < 16; ++i) { " + std::string(r.element) + " = " + r.walked + "[i]; int& o = out[i]; " + text + " }"), 1, bind_shared);
				check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
				for (size_t workers : { size_t(1), size_t(8) }) {
					const std::string got = run(with("parallel_for (" + std::string(r.element) + ", int& o : " + r.walked + ", out) " + text), workers, bind_shared);
					same(expected, r.refused ? got.substr(0, expected.size()) : got, std::string(r.text) + " beside " + r.walked + " on " + std::to_string(workers) + " workers");
				}
			}
			check_eq(std::string(), wrong);
		});

		test("a_shared_layer_and_captured_elements_leave_one_body_as_values", [this, bind_shared]() {
			// what the shared object held turns from a borrow into a copy at the join, after the lanes dropped their copies of the captured elements
			const std::string body = R"JAI(
class Leaf { int n = 3; string label = "a leaf's label, longer than the small buffer"; }
class Layered : Probe { Leaf leaf = Leaf(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<Leaf> leaves = [];
array<int> xs = []; array<array<var>> got = [];
for (int i = 0; i < 64; ++i) { Leaf l; l.n = i; leaves.push(l); xs.push(i); got.push([]); }
LOOP
held.leaf.n = 50; leaves[7].label = "changed";
int letters = 0; int sum = 0;
for (const auto& g : got) { for (const auto& l : g) { letters += l.label.size(); sum += l.n; } }
`${letters} ${sum} ${got[5].size()}`;
)JAI";
			const auto with = [&](const std::string& head, const std::string& tail) {
				std::string p = body;
				return p.replace(p.find("LOOP"), 4, head + " { var p = probe(); g.push(leaves[x]); g.push(p.leaf); g.push(leaves[63 - x]); }" + tail);
			};
			const std::string expected = run(with("for (int x = 0; x < 64; ++x) { auto& g = got[x];", " }"), 1, bind_shared);
			check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(with("parallel_for (int x, auto& g : xs, got)", ""), workers, bind_shared), std::to_string(workers) + " workers");
			}
		});

		test("a_shared_layer_copied_by_value_copies_the_cpp_object_it_holds", [this, bind_shared]() {
			const auto bind = [bind_shared](engine& e) {
				dynamic_binder<shared_mark>(e, "Mark").constructor<>().property("n", &shared_mark::n).build();
				bind_shared(e);
			};
			const std::string body = R"JAI(
class Inner { int k = 1; Mark mark = Mark(); array<Mark> many = [Mark()]; }
class Layered : Probe { Inner inner = Inner(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<int> xs = []; array<var> got = [];
for (int i = 0; i < 64; ++i) { xs.push(i); got.push(null); }
LOOP
got[5]@.n = 50;
`${held.inner#.n} ${got[7]@.n} ${got[5]@.n}`;
)JAI";
			struct taken { const char* copy; const char* part; const char* shared; };
			for (const taken& t : { taken{ "Inner own = p.inner; g = own;", ".mark", ".mark" }, taken{ "Inner own = p.inner; g = own;", ".many[0]", ".many[0]" }, taken{ "g = p.inner.many;", "[0]", ".many[0]" },
			                        taken{ "g = p.inner.mark;", "", ".mark" } }) {
				const auto with = [&](const std::string& head, const std::string& tail) {
					std::string p = body;
					p.replace(p.find("LOOP"), 4, head + " { var p = probe(); " + t.copy + " }" + tail);
					for (size_t at = p.find('@'); at != std::string::npos; at = p.find('@')) { p.replace(at, 1, t.part); }
					return p.replace(p.find('#'), 1, t.shared);
				};
				check_eq(std::string("3 3 50"), run(with("for (int x = 0; x < 64; ++x) { auto& g = got[x];", " }"), 1, bind), std::string("the serial loop, ") + t.copy);
				for (size_t workers : { size_t(1), size_t(8) }) {
					check_eq(std::string("3 3 50"), run(with("parallel_for (int x, auto& g : xs, got)", ""), workers, bind), std::string(t.part) + " of " + t.copy + " on " + std::to_string(workers) + " workers");
				}
			}
		});

		test("a_shared_object_that_holds_an_object_compares_and_prints_as_its_value", [this, bind_shared]() {
			const std::string body = R"JAI(
class Leaf { int n = 3; }
class Inner { Leaf leaf; array<Leaf> list = [Leaf(), Leaf()]; }
class Layered : Probe { Inner inner = Inner(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<int> xs = []; array<string> out = [];
for (int i = 0; i < 64; ++i) { xs.push(i); out.push(""); }
LOOP
out[7];
)JAI";
			for (const std::string read : { "own == p.inner", "p.inner == p.inner", "`${p.inner}`" }) {
				for (const std::string change : { "", "own.leaf.n = 4;", "own.list[1].n = 4;" }) {
					const auto with = [&](const std::string& head, const std::string& tail) {
						std::string p = body;
						return p.replace(p.find("LOOP"), 4, head + " { var p = probe(); Inner own = Inner(); " + change + " var seen = " + read + "; o = `${seen}`; }" + tail);
					};
					const std::string expected = run(with("for (int x = 0; x < 64; ++x) { auto& o = out[x];", " }"), 1, bind_shared);
					check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
					for (size_t workers : { size_t(1), size_t(8) }) {
						check_eq(expected, run(with("parallel_for (int x, auto& o : xs, out)", ""), workers, bind_shared), read + " after '" + change + "' on " + std::to_string(workers) + " workers");
					}
				}
			}
		});

		test("captured_elements_compare_with_what_a_shared_object_holds", [this, bind_shared]() {
			// a worker's copy of a captured element, its own arrays read as they are asked, against a borrow of a shared object's part
			const std::string body = R"JAI(
class Leaf { int n = 3; }
class Inner { Leaf leaf; array<Leaf> list = [Leaf(), Leaf()]; }
class Layered : Probe { Inner inner = Inner(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<Inner> inners = [Inner(), Inner(), Inner()]; inners[1].list[1].n = 4; inners[2].leaf.n = 5;
array<Leaf> leaves = [Leaf(), Leaf()];
array<int> xs = []; array<string> out = [];
for (int i = 0; i < 64; ++i) { xs.push(i); out.push(""); }
LOOP var p = probe(); o = `${inners[x % 3] == p.inner} ${p.inner == inners[x % 3]} ${leaves == p.inner.list} ${p.inner.list == inners[x % 3].list} ${leaves[x % 2] == p.inner.leaf}`; }
`${out[0]} | ${out[1]} | ${out[2]} | ${out[63]}`;
)JAI";
			const auto with = [&](const std::string& loop) { std::string p = body; return p.replace(p.find("LOOP"), 4, loop); };
			const std::string expected = "true true true true true | false false true false true | false false true true true | true true true true true";
			check_eq(expected, run(with("for (int x = 0; x < 64; ++x) { auto& o = out[x];"), 1, bind_shared), "the serial loop");
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(with("parallel_for (int x, auto& o : xs, out) {"), workers, bind_shared), std::to_string(workers) + " workers");
			}
		});

		test("a_shared_layer_returned_from_the_region_outlives_it_as_the_object_itself", [this, bind_shared, shared_defs]() {
			// each worker lands its borrow in its output; the join hands the caller the object's own handle, the serial loop's answer
			const std::string body = shared_defs + R"JAI(
array<var> got = [];
for (int i = 0; i < 512; ++i) { got.push(null); }
LOOP
int same = 0;
for (var g : got) { if (g == held) { same = same + 1; } total = total + g.extra + g.name.size(); }
held.extra = 9;
same * 1000000 + total + got[17].extra;
)JAI";
			auto with = [&](const std::string& loop) { std::string p = body; p.replace(p.find("LOOP"), 4, loop); return p; };
			const std::string expected = run(with("for (int x = 0; x < 512; ++x) { got[x] = probe(); }"), 1, bind_shared);
			check(expected.rfind("throw:", 0) != 0, "the serial loop runs: " + expected);
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(with("parallel_for (int x, auto& g : xs, got) { g = probe(); }"), workers, bind_shared), "returned borrows on " + std::to_string(workers) + " workers");
			}
		});

		test("borrows_of_one_shared_layer_compare_equal", [this, bind_shared, shared_defs]() {
			const std::string body = shared_defs + R"JAI(
LOOP
int sum = 0;
for (int v : out) { sum = sum + v; }
sum;
)JAI";
			// two wraps of the host object are the one object; its field compares fieldwise, against itself and against a worker's copy
			const std::string compare = "{ var p = probe(); var q = probe(); var r = q; Leaf mine = Leaf(); mine.label = p.leaf.label; "
			                            "o = (p == q ? 1 : 0) + (r == p ? 2 : 0) + (p != q ? 4 : 0) + (p.leaf == q.leaf ? 8 : 0) + (mine == p.leaf ? 16 : 0) + x; }";
			auto with = [&](const std::string& loop) { std::string p = body; p.replace(p.find("LOOP"), 4, loop); return p; };
			const std::string expected = run(with("for (int x = 0; x < 512; ++x) { auto& o = out[x]; " + compare + " }"), 1, bind_shared);
			check_eq(std::string("144640"), expected, "the serial loop's comparisons: every wrap of a host object is the object");
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(with("parallel_for (int x, auto& o : xs, out) " + compare), workers, bind_shared), "compared borrows on " + std::to_string(workers) + " workers");
			}
			// a value comparison reads each side as the worker's own copy, which runs (or fails) no destructor the serial loop does not run
			auto deaths = std::make_shared<std::atomic<int64_t>>(0);
			auto bind_dying = [deaths](engine& e) {
				auto object = std::make_shared<shared_probe>();
				dynamic_binder<shared_probe>(e, "Probe").constructor<>().method("read", &shared_probe::read).build();
				e.add_function("probe", [object]() { return object; });
				e.add_function("death", [deaths]() { deaths->fetch_add(1); return true; });
				e.set_script_error_handler([deaths](const std::string&) { deaths->fetch_add(1); });   // a destructor that fails reports
			};
			const std::string dying = R"JAI(
class Leaf { int n = 3; Leaf() {} ~Leaf() { death(); } }
class Layered : Probe { Leaf leaf = Leaf(); Layered() : super() {} }
var held = probe();
extend(held, Layered);
var warm = probe();
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 512; ++i) { xs.push(i); out.push(0); }
LOOP
int sum = 0;
for (int v : out) { sum = sum + v; }
sum;
)JAI";
			const std::string leaves = "{ var p = probe(); var q = probe(); o = (p.leaf == q.leaf ? 1 : 0) + x; }";
			auto with_dying = [&](const std::string& loop) { std::string p = dying; p.replace(p.find("LOOP"), 4, loop); return p; };
			const std::string serial = run(with_dying("for (int x = 0; x < 512; ++x) { auto& o = out[x]; " + leaves + " }"), 1, bind_dying);
			const int64_t serial_deaths = deaths->exchange(0);
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(serial, run(with_dying("parallel_for (int x, auto& o : xs, out) " + leaves), workers, bind_dying), "compared leaves on " + std::to_string(workers) + " workers");
				check_eq(serial_deaths, deaths->exchange(0), "destructor runs on " + std::to_string(workers) + " workers");
			}
		});

		test("a_shared_layer_converts_as_the_serial_loop_does", [this, bind_shared]() {
			// a by-value use of the shared object converts the worker's own copy of it through its class: a typed slot (to_int,
			// to_float, to_string) and its text; a bool slot and a condition test the handle, as the serial loop does; a class without
			// to_string shows its fields, and one that runs a destructor converts too (the copy is inert). The layer is first wrapped
			// inside the region
			const std::string body = R"JAI(
CLASS
var held = probe();
extend(held, Num);
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 512; ++i) { xs.push(i); out.push(0); }
string caught = "";
try { LOOP } catch (e) { caught = e; }
int sum = 0;
for (int v : out) { sum = sum + v; }
caught + "|" + to_string(sum);
)JAI";
			const std::string converting = "class Num : Probe { int extra = 2; Num() : super() {} int to_int() { return extra + 40; } float to_float() { return extra * 0.5; } "
			                               "bool to_bool() { return extra > 5; } string to_string() { return \"num\"; } }";
			const std::string plain = "class Num : Probe { int extra = 2; Num() : super() {} }";
			const std::string convert = "{ var q = probe(); int k = q; float f = q; bool b = q; string s = q; "
			                            "o = k + cast<int>(f) + (b ? 1 : 0) + (q ? 10 : 0) + s.size() + to_string(q).size() + (`${q}`).size() + x; }";
			const std::string show = "{ var q = probe(); string s = to_string(q); o = s.size() + to_string(q).size() + (`${q}`).size() + (q ? 1 : 0) + x; }";
			auto with = [&](const std::string& cls, const std::string& loop) {
				std::string p = body;
				p.replace(p.find("CLASS"), 5, cls);
				p.replace(p.find("LOOP"), 4, loop);
				return p;
			};
			const std::string expected = run(with(converting, "for (int x = 0; x < 512; ++x) { auto& o = out[x]; " + convert + " }"), 1, bind_shared);
			check_eq(std::string("|163072"), expected, "the serial loop converts through the class");
			const std::string shown = run(with(plain, "for (int x = 0; x < 512; ++x) { auto& o = out[x]; " + show + " }"), 1, bind_shared);
			check(shown.rfind("|", 0) == 0, "the serial loop shows the fields: " + shown);
			for (size_t workers : { size_t(1), size_t(8) }) {
				check_eq(expected, run(with(converting, "parallel_for (int x, auto& o : xs, out) " + convert), workers, bind_shared), "converted borrows on " + std::to_string(workers) + " workers");
				check_eq(shown, run(with(plain, "parallel_for (int x, auto& o : xs, out) " + show), workers, bind_shared), "shown borrows on " + std::to_string(workers) + " workers");
				const std::string dying = "class Num : Probe { int extra = 2; Num() : super() {} ~Num() {} int to_int() { return extra; } }";
				check_eq(run(with(dying, "for (int x = 0; x < 512; ++x) { auto& o = out[x]; { var q = probe(); int k = q; o = k; } }"), 1, bind_shared),
				         run(with(dying, "parallel_for (int x, auto& o : xs, out) { var q = probe(); int k = q; o = k; }"), workers, bind_shared),
				         "a class with a destructor converts on " + std::to_string(workers) + " workers");
			}
		});

		test("a_store_into_a_shared_layer_is_an_error", [this, bind_shared, shared_defs]() {
			const std::string program = shared_defs + R"JAI(
string caught = "";
try { parallel_for (int x, auto& o : xs, out) { var q = probe(); q.extra = x; } } catch (e) { caught = e; }
caught + "|" + to_string(held.extra);
)JAI";
			for (size_t workers : { size_t(1), size_t(8) }) {
				const std::string got = run(program, workers, bind_shared);
				check(got.find("member 'extra' is stored on a shared object in a parallel body") != std::string::npos && got.find("|2") != std::string::npos,
				      "the store refuses and the layer keeps its field on " + std::to_string(workers) + " workers: " + got);
			}
		});

		test("a_layer_many_workers_read_dies_on_the_main_thread_when_its_object_does", [this]() {
			// the layer's destructor runs at the C++ object's release after the region, on the calling thread, not inside it
			auto log = std::make_shared<std::vector<std::string>>();
			auto slot = std::make_shared<std::shared_ptr<shared_probe>>(std::make_shared<shared_probe>());
			auto main_thread = std::this_thread::get_id();
			auto bind = [log, slot, main_thread](engine& e) {
				dynamic_binder<shared_probe>(e, "Probe").constructor<>().method("read", &shared_probe::read).method("bump", &shared_probe::bump).build();
				e.add_function("probe", [slot]() { return *slot; });
				e.add_function("release", [slot]() { slot->reset(); return true; });
				e.add_function("note", [log, main_thread](std::string s) { log->push_back(s + (std::this_thread::get_id() == main_thread ? "@main" : "@worker")); return true; });
			};
			const std::string program = R"JAI(
class Layered : Probe { int extra = 2; Layered() : super() {} ~Layered() { note("layer dies"); } }
var held = probe();
extend(held, Layered);
var warm = probe();
held = null; warm = null;
array<int> xs = []; array<int> out = [];
for (int i = 0; i < 512; ++i) { xs.push(i); out.push(0); }
for (int r = 0; r < 50; ++r) { parallel_for (int x, auto& o : xs, out) { var q = probe(); o = q.extra + x; } }
int fields = out[511];
for (int r = 0; r < 50; ++r) { parallel_for (int x, auto& o : xs, out) { var q = probe(); o = q.read() + x; } }
string refused = "";
try { parallel_for (int x, auto& o : xs, out) { var q = probe(); q.bump(); } } catch (e) { refused = e; }
int left = probe().read();
note("joined");
release();
note("released");
`${fields}|${out[511]}|${left}|${refused}`;
)JAI";
			const std::string refusal = "changes an object this parallel body did not make (only its const methods may run on it)";
			for (size_t workers : { size_t(1), size_t(8) }) {
				log->clear();
				*slot = std::make_shared<shared_probe>();
				const std::string got = run(program, workers, bind);
				check(got.rfind("513|516|5|C++ method 'bump' of ", 0) == 0 && got.find(refusal) != std::string::npos, "the region's reads, its const C++ method's, and a non-const one refused, on " + std::to_string(workers) + " workers: " + got);
				std::string seen;
				for (const auto& line : *log) { seen += line + ";"; }
				check_eq(std::string("joined@main;layer dies@main;released@main;"), seen, "destructor timing on " + std::to_string(workers) + " workers");
			}
		});

		test("a_copy_an_error_carries_out_of_a_region_dies_before_its_worker", [this]() {
			// the copy of an element a body throws belongs to the worker's list of its births: the worker lets go of it at the error,
			// thrown, thrown again from a handler, thrown by a called function and out of a parallel_transform
			const std::string defs = R"JAI(
class Sub { string s = ""; int v = 0; Sub(string a, int b) : s(a), v(b) {} }
class Item { string name = ""; array<Sub> subs = []; Item(string n, int k) : name(n) { subs.push(Sub(n, k)); subs.push(Sub(n + "z", k + 1)); } }
array<Item> items = []; array<int> at = [];
for (int i = 0; i < 1024; ++i) { items.push(Item(`t${i}`, i)); at.push(i); }
Item pick(const Item& a, int i) { if (i == 700) { throw a; } return a; }
string caught(function<void()> region) { try { region(); } catch (e) { return `${e}`; } return "nothing"; }
)JAI";
			const std::vector<std::string> regions {
				"parallel_for (int i : at) { int d = items[i].subs[0].v; if (i == 700) { throw items[i]; } }",
				"parallel_for (int i : at) { if (i == 700) { try { throw items[i]; } catch (e) { throw e; } } }",
				"parallel_for (int i : at) { Item q = pick(items[i], i); }",
				"var r = parallel_transform(at, [](int i) { if (i == 700) { throw items[i]; } return i; });"
			};
			for (const std::string& region : regions) {
				for (const size_t workers : { 1, 8 }) {
					for (int round = 0; round < 3; ++round) {
						check_eq(std::string("Item{name: \"t700\", subs: [Sub{s: \"t700\", v: 700}, Sub{s: \"t700z\", v: 701}]}"), run(defs + "caught([]() { " + region + " });", workers), region);
					}
				}
			}
		});

		test("a_region_that_ends_in_an_error_keeps_no_thrown_value", [this]() {
			// thrown, thrown again, and caught by a handler that then fails: of the body, of a function it calls, of a captured element
			const std::string defs = R"JAI(
class Item { int n = 0; array<int> xs = [1, 2]; Item(int a) : n(a) {} }
array<Item> items = []; for (int i = 0; i < 64; ++i) { items.push(Item(i)); } array<Item> held = [Item(5), Item(6)]; array<int> none = [];
int fails(const Item& e) { try { throw e; } catch (const Item& t) { array<int> empty; return empty[3]; } return 0; }
)JAI";
			for (const char* const body : { "throw e;", "try { throw e; } catch (const Item& t) { throw; }", "try { throw e; } catch (const Item& t) { e.n = none[3]; }", "e.n = fails(e);",
			                                "throw held[1];", "try { throw held[1]; } catch (const Item& t) { e.n = none[3]; }" }) {
				for (const size_t workers : { 1, 8 }) {
					check_eq(std::string("raised 0"), run(defs + "string end = \"\"; try { parallel_for (Item& e : items) { " + body + " } } catch (x) { end = \"raised\"; } "
					                                      "items.clear(); held.clear(); `${end} ${reflect::instances(\"Item\").size()}`;", workers), body);
				}
			}
		});

		test("a_called_method_reads_its_own_field_by_subscript", [this]() {
			// a method the region calls on each element reads a field of its own by subscript under the field's bare name, by value,
			// into a local, through a returned reference and beside a store: the serial loop's sum on 1 and 8 workers
			const std::string defs = R"JAI(
class Bin {
	int hp = 1;
	array<int> plain = [1, 2, 3, 4];
	map<string, int> named = {"a": 5};
	int by_value(int i) { return plain[i]; }
	int into_local(int i) { int x = plain[i] + named["a"]; return x; }
	int& by_reference(int i) { return plain[i]; }
	int beside_a_store(int i) { plain[i] += 1; return plain[i] + plain[(i + 1) % 4]; }
	void tally(int v) { hp = (hp * 31 + v) % 1000003; }
}
function make_bins(int n) -> array<shared_ptr<Bin>> { array<shared_ptr<Bin>> bins = []; for (int i = 0; i < n; ++i) { bins.push(make_shared<Bin>()); bins[i].hp = i; } return bins; }
function sum(array<shared_ptr<Bin>>& bins) -> int { int s = 0; for (auto& b : bins) { s = (s * 31 + b.hp + b.plain[0] + b.plain[3]) % 1000000007; } return s; }
)JAI";
			const std::string serial = defs + R"JAI(
array<shared_ptr<Bin>> bins = make_bins(64);
for (auto& each : bins) { for (int i = 0; i < 40; ++i) { each.tally(each.by_value(i % 4) + each.into_local(i % 4) + each.by_reference(i % 4) + each.beside_a_store(i % 4)); } }
sum(bins);
)JAI";
			const std::string parallel = defs + R"JAI(
array<shared_ptr<Bin>> bins = make_bins(64);
parallel_for (auto& each : bins) { for (int i = 0; i < 40; ++i) { each.tally(each.by_value(i % 4) + each.into_local(i % 4) + each.by_reference(i % 4) + each.beside_a_store(i % 4)); } }
sum(bins);
)JAI";
			const std::string expected = run(serial, 1);
			check_eq(std::string("101561912"), expected, "the serial loop");
			check_eq(expected, run(parallel, 1), "one worker");
			check_eq(expected, run(parallel, 8), "eight workers");
		});
	}
};

}

using parallel_instance_counts_tests = jai::foundry::tests::parallel_instance_counts_tests;
FOUNDRY_REGISTER(parallel_instance_counts_tests)
