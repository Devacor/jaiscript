// An engine keeps the blocks of the instances it frees, by size, and builds the next instance of that size in one of them
// (detail::instance_block_acquire). Each case recycles blocks and holds the instances to what a fresh block gives: field
// defaults, construction and destruction order, a constructor that throws part-way, and the pool's thread rules (a block a host
// drops on another thread, instances that outlive their engine, a parallel region's workers, each with pools of its own).
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class instance_block_pool_tests : public suite {
public:
	instance_block_pool_tests() : suite("Instance Block Pool") {}

	static std::string run_on(bool vm, const std::string& script, size_t workers = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void both(const std::string& script, const std::string& expected, const std::string& what, size_t workers = 0) {
		const std::string interp = run_on(false, script, workers), vm = run_on(true, script, workers);
		check_eq(interp, vm, what + ": both backends");
		check_answer(expected, vm, what + ": the value");
		check(vm.rfind("throw:", 0) != 0, what + ": runs (" + vm + ")");
	}

	static constexpr const char* k_classes = R"JAI(
int LIVE = 0;
class Small { int a = 1; }
class Wide { int a = 1; int b = 2; float c = 3.5; string d = "four"; int e = 5; int f = 6; int g = 7; int h = 8; }
class Counted { int id = 0; Counted(int x) : id(x) { LIVE += 1; } ~Counted() { LIVE -= 1; } }
)JAI";

	void forge_tests() override {
		test("a_reused_block_holds_a_fresh_instance", [this]() {
			both(std::string(k_classes) + R"JAI(
function churn() -> string {
	int sum = 0;
	array<shared_ptr<Small>> kept = [];
	for (int i = 0; i < 2000; ++i) {
		Small s = Small();
		s.a = s.a + i;
		Wide w = Wide();
		w.d = w.d + "!";
		w.h = w.h + s.a;
		shared_ptr<Small> h = new Small();
		h.a = 40 + (i % 3);
		if (i % 97 == 0) { kept.push(h); }
		Counted c = Counted(i);
		sum += s.a + w.h + w.d.size() + h.a + c.id + LIVE;
	}
	int held = 0;
	for (auto k : kept) { held += k.a; }
	return to_string(sum) + " " + to_string(held) + " " + to_string(LIVE);
}
churn()
)JAI", "6110999 861 0", "reuse");
		});

		test("a_constructor_that_throws_part_way_gives_its_block_back", [this]() {
			both(std::string(k_classes) + R"JAI(
class Pair {
	Counted first;
	Counted second;
	Pair(int x) : first(Counted(x)), second(Counted(x + 1)) { if (x % 3 == 0) { throw "third"; } }
}
function run() -> string {
	int made = 0; int thrown = 0; int sum = 0;
	for (int i = 0; i < 600; ++i) {
		try { Pair p = Pair(i); made += 1; sum += p.first.id + p.second.id + LIVE; } catch (e) { thrown += 1; sum += LIVE; }
	}
	Pair last = Pair(1);
	return to_string(made) + " " + to_string(thrown) + " " + to_string(sum) + " " + to_string(last.second.id) + " " + to_string(LIVE);
}
run()
)JAI", "400 200 241200 2 2", "a throwing constructor");
		});

		// a copy is made holding its source's fields up to the first whose copy is a new object, and takes the rest one by one
		test("a_copy_takes_each_field_in_its_turn", [this]() {
			both(R"JAI(
string LOG = "";
class Inner { int v = 1; Inner() {} Inner(const Inner& o) { v = o.v + 1; LOG = LOG + "c "; SRC.before = 66; SRC.after = 77; } }
class Outer { int before = 5; string name = "n"; Inner mid; int after = 7; string tail = "t"; }
Outer SRC = Outer();
function run() -> string { Outer copy = SRC; return LOG + `${copy.before} ${copy.name} ${copy.mid.v} ${copy.after} ${copy.tail}`; }
run();
)JAI", "c 5 n 2 77 t", "a copy constructor between two fields");
			both(R"JAI(
enum Color { red, green }
class Empty { }
class Leaf { int n = 1; }
class Mixed {
	int i = 1; string s = "s"; float f = 2.5; shared_ptr<Leaf> h = null; array<int> a = [1, 2]; bool b = true; char c = 'x'; var v = null;
	Color e = Color::green; Leaf by; map<string, int> m = {"k": 1};
}
function show(Mixed& m) -> string { return `${m.i} ${m.s} ${m.f} ${m.h.n} ${m.a} ${m.b} ${m.c} ${m.v} ${to_string(m.e)} ${m.by.n} ${m.m}|`; }
function run() -> string {
	Mixed one = Mixed();
	one.h = new Leaf(); one.v = "text";
	Mixed two = one;
	two.i = 9; two.s = "t"; two.h.n = 4; two.a.push(3); two.by.n = 8; two.m["z"] = 5; two.v = 3;
	Empty none = Empty();
	Empty also = none;
	return show(one) + show(two) + to_string(one.h.use_count());
}
run();
)JAI", "1 s 2.5 4 [1, 2] true x text green 1 {\"k\": 1}|9 t 2.5 4 [1, 2, 3] true x 3 green 8 {\"k\": 1, \"z\": 5}|2", "every kind of field");
			both(R"JAI(
class P { int x = 1; float y = 2.0; }
function run() -> string {
	array<P> ps = [P(), P()];
	P& named = ps[1];
	named.x = 5;
	P through = named;
	through.x = 6;
	P direct = ps[1];
	direct.y = 3.5;
	string held = `${ps[1].x} ${ps[1].y}|`;
	ps.clear();
	return held + `${through.x} ${through.y}|${direct.x} ${direct.y}`;
}
run();
)JAI", "5 2.0|6 2.0|5 3.5", "an array's element");
		});

		test("a_copy_of_a_migrated_instance_holds_the_fields_its_class_has_now", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute("class R { int a = 1; string s = \"s\"; } R one = R(); one.a = 4;");
				e->execute("class R { float f = 2.5; string s = \"s\"; array<int> xs = [1]; int a = 1; }");
				const std::string got = e->execute("R two = one; two.xs.push(2); two.s = \"t\"; R three = two; three.a = 8; three.f = 9.5;"
				                                   "`${one.f} ${one.s} ${one.xs} ${one.a}|${two.f} ${two.s} ${two.xs} ${two.a}|${three.f} ${three.s} ${three.xs} ${three.a}`").to_string();
				check_eq(std::string("2.5 s [1] 4|2.5 t [1, 2] 4|9.5 t [1, 2] 8"), got, vm ? "vm" : "interpreter");
			}
		});

		// the instances a region's workers destroy were made before it: each leaves its class's list under the region's lock
		test("instances_a_region_destroys_leave_the_class_to_the_ones_alive", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->parallel_thread_count(4);
				e->execute(R"JAI(
class Leaf { int n = 1; Leaf() {} Leaf(int x) : n(x) {} }
array<shared_ptr<Leaf>> made = [];
function run() -> array<shared_ptr<Leaf>> {
	array<shared_ptr<Leaf>> leaves = [];
	for (int i = 0; i < 3000; ++i) { leaves.push(new Leaf(i)); }
	parallel_for (int i = 0; i < 3000; ++i) { leaves[i] = new Leaf(leaves[i].n + 1); }
	return leaves;
}
made = run();
)JAI");
				e->execute("class Leaf { int n = 1; int extra = 5; Leaf() {} Leaf(int x) : n(x) {} }");
				check_eq(std::string("4501500 15000"), e->execute("int sum = 0; int extras = 0; for (auto& leaf : made) { sum += leaf.n; extras += leaf.extra; } `${sum} ${extras}`").to_string(),
				         vm ? "vm" : "interpreter");
			}
		});

		test("an_instance_a_host_drops_on_another_thread_stays_off_the_free_list", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execution_budget(0);
				const std::string tag = vm ? "vm" : "interpreter";
				e->execute(k_classes);
				std::vector<script_value> handed;
				for (int i = 0; i < 500; ++i) { handed.push_back(e->execute(i % 2 ? "new Small()" : "new Wide()")); }
				e->execute("shared_ptr<Wide> mine = new Wide(); 0");   // the engine's last result is a number, not an instance handed over
				std::thread host([&handed]() { handed.clear(); });   // the engine is idle: its values may die on another thread
				host.join();
				std::string got;
				try {
					got = e->execute("int s = 0; for (int i = 0; i < 3000; ++i) { Wide w = Wide(); Small t = Small(); shared_ptr<Wide> h = new Wide(); s += w.e + t.a + h.h; } s").to_string();
				} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
				check_eq(std::string("42000"), got, tag + ": the engine constructs on after another thread freed its instances");
				check_eq(std::string("four"), e->execute("mine.d").to_string(), tag + ": an instance the engine kept reads as it was");
			}
		});

		test("instances_that_outlive_their_engine_free_their_blocks", [this]() {
			for (bool vm : { false, true }) {
				std::vector<script_value> kept;
				{
					auto e = jai::foundry::make_default_engine();
					e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
					stdlib::register_all(*e);
					e->execute(k_classes);
					e->execute("for (int i = 0; i < 200; ++i) { Small s = Small(); Wide w = Wide(); }");   // blocks parked in the pool at teardown
					for (int i = 0; i < 64; ++i) { kept.push_back(e->execute(i % 2 ? "new Small()" : "new Wide()")); }
				}
				const size_t half = kept.size() / 2;
				std::vector<script_value> elsewhere(kept.begin() + static_cast<std::ptrdiff_t>(half), kept.end());
				kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(half), kept.end());
				std::thread other([&elsewhere]() { elsewhere.clear(); });
				other.join();
				kept.clear();
				check_true(kept.empty() && elsewhere.empty(), std::string(vm ? "vm" : "interpreter") + ": the last instances freed their blocks after the engine");
			}
		});

		test("a_worker_builds_in_the_blocks_it_freed", [this]() {
			if (JAI_ASAN_FREES_RECYCLED_BLOCKS) { return; }
			for (bool vm : { false, true }) {
				for (size_t workers : { size_t(1), size_t(4) }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
					stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					e->add_function("block_of", [](const script_value& held) {   // where an instance's pooled block stands, 0 for a plain one
						const auto* instance = static_cast<const class_instance*>(held.get_object_holder()->object());
						return detail::instance_pooled_block_bytes(instance) ? static_cast<int64_t>(reinterpret_cast<intptr_t>(instance)) : int64_t(0);
					});
					const std::string at = std::string(vm ? "vm, " : "interpreter, ") + std::to_string(workers) + " workers";
					e->execute(std::string(k_classes) + R"JAI(
array<int> same = [];
for (int i = 0; i < 64; ++i) { same.push(0); }
function round() -> int {
	parallel_for (int& s : same) {
		int first = 0;
		int again = 0;
		{ Wide w = Wide(); w.a = 5; first = block_of(w); }
		{ Wide w = Wide(); again = w.a == 1 ? block_of(w) : 0; }
		s = first != 0 && first == again ? 1 : 0;
	}
	int sum = 0;
	for (int s : same) { sum += s; }
	return sum;
}
0;
)JAI");
					for (int round = 0; round < 3; ++round) { check_eq(std::string("64"), e->execute("round();").to_string(), at); }
					e->parallel_thread_count(workers + 2);   // another thread pool: the slots' pools go to its threads
					check_eq(std::string("64"), e->execute("round();").to_string(), at + ", then two more");
				}
			}
		});

		test("a_parallel_regions_instances_outlive_it", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				both(std::string(k_classes) + R"JAI(
function make(int i) -> Wide { Wide w = Wide(); w.a = i; Small s = Small(); w.b = w.b + s.a; return w; }
array<int> xs = [];
for (int i = 0; i < 64; ++i) { xs.push(i); }
int total = 0;
for (int round = 0; round < 3; ++round) {
	var made = parallel_transform(xs, make);
	for (auto w : made) { total += w.a + w.b + w.h; }
	for (int i = 0; i < 100; ++i) { Wide w = Wide(); Small s = Small(); total += w.e + s.a; }
}
total
)JAI", "9960", "a region's instances (" + std::to_string(workers) + " workers)", workers);
			}
		});

		test("an_instance_wider_than_the_pools_sizes_takes_a_plain_block", [this]() {
			std::string big = "class Big {";
			for (int member = 0; member < 60; ++member) { big += " int m" + std::to_string(member) + " = " + std::to_string(member) + ";"; }
			big += " }\n";
			both(std::string(k_classes) + big + R"JAI(
function churn() -> string {
	int sum = 0;
	array<shared_ptr<Big>> kept = [];
	for (int i = 0; i < 300; ++i) {
		Big b = Big();
		b.m59 = b.m59 + i;
		Small s = Small();
		shared_ptr<Big> h = new Big();
		h.m0 = i;
		if (i % 50 == 0) { kept.push(h); }
		sum += b.m59 + b.m30 + s.a + h.m0 + h.m59;
	}
	int held = 0;
	for (auto k : kept) { held += k.m0 + k.m58; }
	return to_string(sum) + " " + to_string(held);
}
churn()
)JAI", "134400 1098", "a wide instance");
		});

		test("more_freed_blocks_than_a_size_keeps_go_back_to_the_heap", [this]() {
			both(std::string(k_classes) + R"JAI(
function run() -> string {
	int sum = 0;
	for (int round = 0; round < 3; ++round) {
		{
			array<shared_ptr<Small>> held = [];
			for (int i = 0; i < 1000; ++i) { shared_ptr<Small> h = new Small(); h.a = h.a + i; held.push(h); }
			for (auto h : held) { sum += h.a; }
		}
		for (int i = 0; i < 400; ++i) { Small s = Small(); sum += s.a + LIVE; }
	}
	return to_string(sum);
}
run()
)JAI", "1502700", "a thousand freed at once");
		});

		// The pool's word rides in the bytes the heap rounds a plain class's layout up by: a layout change that loses the fit makes
		// every instance a step larger, which only a program that keeps many instances would show
		test("a_pooled_block_takes_the_heap_block_its_layout_took", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				const std::string tag = vm ? "vm" : "interpreter";
				e->execute(R"JAI(
int GONE = 0;
class Entity { int x = 0; int y = 0; int vx = 0; int vy = 0; Entity(int a, int b) { x = a; y = b; } }
class Tracked { int a = 0; int b = 0; int c = 0; int d = 0; ~Tracked() { GONE += 1; } }
)JAI");
				script_value plain = e->execute("new Entity(1, 2)");
				script_value tracked = e->execute("new Tracked()");
				e->execute("0");
				const size_t plain_block = detail::instance_pooled_block_bytes(static_cast<class_instance*>(plain.get_object_holder()->object()));
				const size_t tracked_block = detail::instance_pooled_block_bytes(static_cast<class_instance*>(tracked.get_object_holder()->object()));
				const auto heap = [](size_t bytes) { return (bytes + 15) / 16 * 16; };
				const size_t layout = sizeof(detail::control_block<class_instance>) + 4 * sizeof(script_value);
				const size_t pinned_layout = detail::object_block::pin_bytes + layout;
				check_eq(heap(layout + sizeof(uint64_t)), plain_block, tag + ": a plain instance's block is its layout behind the pool's word");
				check_eq(heap(pinned_layout + sizeof(uint64_t)), tracked_block, tag + ": a destructor class's block is its layout behind the pool's word");
#if defined(NDEBUG) && !defined(JAISCRIPT_DIAG_XTHREAD_RC)
				if (sizeof(void*) == 8) {
					check_eq(heap(layout), plain_block, tag + ": a plain instance's pooled block is the heap block its layout took without the pool");
					check_eq(heap(pinned_layout) + 16, tracked_block, tag + ": a destructor class's pooled block is one step larger");
				}
#endif
			}
		});

#if !defined(NDEBUG) && !defined(JAISCRIPT_ASAN)   // an AddressSanitizer build parks no block: the allocator's quarantine holds it
		test("a_parked_block_reads_as_freed_memory", [this]() {
			for (bool vm : { false, true }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute(k_classes);
				const unsigned char* bytes = nullptr;
				{
					script_value held = e->execute("new Wide()");
					e->execute("0");
					bytes = reinterpret_cast<const unsigned char*>(held.get_object_holder()->object());
					check_true(bytes[0] != 0xDD || bytes[sizeof(class_instance) - 1] != 0xDD, "the live instance is not fill");
				}
				bool filled = true;
				for (size_t at = 0; at < sizeof(class_instance) + 8 * sizeof(script_value); ++at) { filled = filled && bytes[at] == 0xDD; }
				check_true(filled, std::string(vm ? "vm" : "interpreter") + ": the instance and its cells read 0xDD once the block is parked");
				check_eq(std::string("8"), e->execute("Wide again = Wide(); again.h").to_string(), "the parked block builds the next instance");
			}
		});
#endif
	}
};

}

using instance_block_pool_tests = jai::foundry::tests::instance_block_pool_tests;
FOUNDRY_REGISTER(instance_block_pool_tests)
