// A method called from code running in another environment than the method's definition environment (a body with a scope of its own, as
// one that declares a function has, and global code calling a namespace's class, or the other way round) enters on a lean frame that stands in the definition environment and restores the caller's
// at its pop. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined
// every nth time where the build carries the lever, and asks the vm's counters whether such a frame was entered. A function C++ calls (a comparator, a
// callback, a signal's receiver, a host's own call) stands in the scope it was written in, and its caller in its own again whichever way it ends.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/signals/signal.hpp>
#include <jaiscript/signals/signal_binding.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class lean_env_entry_tests : public suite {
public:
	lean_env_entry_tests() : suite("Lean Env Entry") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	// the vm's count of lean method frames entered from another environment
	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_coroutine_body_with_a_scope_calls_methods", [this]() {
			// the body declares a function, so it runs in a scope of its own: sibling calls with and without arguments, a call on another object reached through a global, a private field, a static, a
			// method that throws into the coroutine's catch, the coroutine's own local across them and its yields; a lambda's call after
			all(R"JAI(int SCALE = 3;
class World {
	int w = 10;
	bool clear(int x, int y) { return x + y < w * SCALE; }
}
class Game { shared_ptr<World> world = null; int ticks = 0; }
shared_ptr<Game> G = make_shared<Game>();
class Enemy {
private:
	int secret = 4;
public:
	int x = 1;
	int y = 2;
	var brain = null;
	static int made = 0;
	int dist() { return x * x + y * y + secret; }
	bool sees() { return dist() < 50 && G.world.clear(x, y); }
	void step(int dx, int dy) { x = x + dx; y = y + dy; made = made + 1; }
	int risky(int v) { if (v > 2) { throw "too far " + to_string(v); } return v * SCALE; }
	coroutine int think() {
		int local = 100;
		int thousands(int v) { return v * 1000; }
		for (int i = 0; i < 4; ++i) {
			step(1, i);
			int d = dist();
			bool s = sees();
			int r = 0;
			try { r = risky(i); } catch (e) { r = -1; local = local + 1; }
			yield d * 10 + (s ? 1 : 0) + thousands(r) + local * 100000;
		}
		return -1;
	}
}
function main() -> string {
	G.world = make_shared<World>();
	shared_ptr<Enemy> e = make_shared<Enemy>();
	auto h = e.think();
	string out = "";
	for (int i = 0; i < 4; ++i) { out += to_string(h.next()) + ","; }
	auto viaLambda = [e](int k) -> int { e.step(k, k); return e.dist(); };
	out += to_string(viaLambda(2)) + "," + to_string(Enemy::made) + "," + to_string(e.x) + "," + to_string(e.y);
	return out;
}
main();
)JAI", "10000121,10003221,10006451,10099930,153,5,7,10", "coroutine and lambda");
		});

		test("a_namespace_class_called_from_global_code_sees_its_namespace", [this]() {
			// the method reads the namespace's k over the global k and calls the namespace's function, from global code and from a coroutine
			all(R"JAI(int k = 9;
namespace N {
	int k = 5;
	int twice(int v) { return v * 2; }
	class C {
		int base = 1;
		int get(int v) { return k + twice(v) + base; }
	}
}
coroutine int gen(shared_ptr<N::C> c) { for (int i = 0; i < 3; ++i) { yield c.get(i); } return 0; }
function main() -> string {
	N::C c = N::C();
	shared_ptr<N::C> h = make_shared<N::C>();
	auto g = gen(h);
	return to_string(c.get(1)) + "," + to_string(h.get(2)) + "," + to_string(g.next()) + to_string(g.next()) + to_string(g.next());
}
main();
)JAI", "8,10,6810", "namespace class");
		});

		test("a_callback_reads_its_captured_names_at_every_call", [this]() {
			// by value and by reference, other calls between, the caller's variable changed between, and a callback that raises
			all(R"JAI(int other(int v) { int w = v * 2; return w + 1; }
array<int> xs = [5, 3, 9, 1];
string run() {
	string log = ""; int bias = 10; int seen = 0;
	auto by_value = [bias](int v) -> int { return v + bias; };
	auto by_ref = [&](int v) -> int { seen += v; return other(v) + bias; };
	for (int k = 0; k < 2; ++k) { log += `${array::map(xs, by_value)} ${other(k)} ${array::map(xs, by_ref)} ${seen}; `; bias += 100; }
	auto raises = [&](int v) -> int { seen += 1; if (v == 9) { throw `no ${v} ${bias}`; } return v; };
	for (int k = 0; k < 2; ++k) { try { log += `${array::map(xs, raises)}`; } catch (e) { log += `${e} ${seen}; `; } log += `${array::map(xs, by_value)} ${bias}; `; }
	return log;
}
run() + (run() == run() ? "same" : "unlike");
)JAI", "[15, 13, 19, 11] 1 [21, 17, 29, 13] 18; [15, 13, 19, 11] 3 [121, 117, 129, 113] 36; no 9 210 39; [15, 13, 19, 11] 210; no 9 210 42; [15, 13, 19, 11] 210; same", "captured names");
			// one that holds `this`, its class's statics under a global of their name, a static as the callback and a lambda inside a static
			all(R"JAI(class Counter {
	static int made = 0;
	int total = 0; int step = 2;
	int bump(int v) { total += v * step; made += 1; return total; }
	array<int> all(const array<int>& xs) { return array::map(xs, [this](int v) -> int { return bump(v) + step + Counter::made; }); }
	array<int> bare(const array<int>& xs) { return array::map(xs, [this](int v) -> int { made += 1; return v + made + total; }); }
	static int twice(int v) { return v * 2 + made; }
	static array<int> of(const array<int>& xs) { return array::map(xs, twice); }
	static array<int> in_static(const array<int>& xs) { return array::map(xs, [](int v) -> int { return v + made; }); }
}
Counter a; Counter b; b.step = 5; array<int> xs = [1, 2, 3]; string out = "";
for (int k = 0; k < 2; ++k) { out += `${a.all(xs)}${b.all(xs)}${a.bare(xs)}${Counter::of(xs)}${Counter::in_static(xs)} ${Counter::made} ${a.total} ${b.total}; `; }
out;
)JAI", "[5, 10, 17][14, 25, 41][20, 22, 24][11, 13, 15][10, 11, 12] 9 12 30; [26, 31, 38][53, 64, 80][41, 43, 45][20, 22, 24][19, 20, 21] 18 24 60; ", "this and statics");
			// one that starts a coroutine and one that goes on with another's
			all(R"JAI(int base = 7;
coroutine int counted(int from) { for (int i = 0; i < 3; ++i) { yield from + i + base; } return -1; }
array<int> xs = [10, 20];
string run() {
	int add = 1; string out = "";
	auto starts = [&](int v) -> int { auto h = counted(v); int t = h.next(); add += 1; t += h.next(); return t + add; };
	for (int k = 0; k < 3; ++k) { out += `${array::map(xs, starts)} ${add}; `; base += 1; }
	auto h = counted(0); return out + `${array::map(xs, [&](int v) -> int { return v + h.next(); })} ${add}`;
}
run();
)JAI", "[37, 58] 3; [41, 62] 5; [45, 66] 7; [20, 31] 7", "coroutines");
		});

		test("a_comparator_reads_the_programs_and_the_callers_names", [this]() {
			all(R"JAI(class Row { int key = 0; Row(int k) { key = k; } bool operator<(const Row& o) { return key < o.key; } string to_string() { return `r${key}`; } }
int scale = -1;
bool down(int a, int b) { return a * scale < b * scale; }
array<int> xs; for (int i = 0; i < 40; ++i) { xs.push(i * 17 % 41); }
string run() {
	string out = ""; int asked = 0;
	for (int k = 0; k < 2; ++k) {
		array<int> c = xs; c.sort(down); out += `${c[0]} ${c[1]} ${c[39]}, `; scale = -scale;
		array<int> d = xs; d.sort([&](int a, int b) { asked += 1; return a % 7 < b % 7 || (a % 7 == b % 7 && a < b); }); out += `${d[0]} ${d[39]} ${asked > 0}, `;
		array<int> r = xs; try { r.sort([&](int a, int b) { if (a == 3 || b == 3) { throw `three ${scale}`; } return a < b; }); } catch (e) { out += `${e} ${scale}; `; }
	}
	array<Row> rows; for (int i = 0; i < 5; ++i) { rows.push(Row(i * 3 % 5)); }
	rows.sort(); out += `${rows}`; rows.sort([](const Row& a, const Row& b) { return b.key < a.key; }); return out + `${rows}`;
}
run();
)JAI", "40 39 0, 0 34 true, three 1 1; 0 1 40, 0 34 true, three -1 -1; [r0, r1, r2, r3, r4][r4, r3, r2, r1, r0]", "comparators");
		});

		test("a_receiver_or_a_hosts_call_leaves_its_caller_where_it_stood", [this]() {
			struct door {
				jai::signal_emitter<void(int)> open;
				jai::signal<void(int)> on_open{open};
			};
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = make_for(w);
				dynamic_binder<door>(*e, "Door").constructor<>().property("on_open", &door::on_open).build();
				auto front = std::make_shared<door>();
				e->add_global("front", front);
				engine* const raw = e.get();
				e->add_function("open", [front](int by) { front->open(by); });
				e->add_function("ask", [raw](const std::string& name, int v) { return raw->get_variable(name).as_function()({ raw->make_value(int64_t{ v }) }).value().to_string(); });
				const std::string said = e->execute(R"JAI(int bias = 100; string log = "";
int tell(int v) { int w = v + bias; return w; }
int refuse(int v) { if (v > 2) { throw `refused ${v + bias}`; } return v; }
string run() {
	int bias = 1; int calls = 0;
	front.on_open.connect("once", [&](int w) { calls += 1; front.on_open.disconnect("once"); log += `once ${w} ${bias} ${calls}, `; });
	front.on_open.connect("stays", [&](int w) { calls += 1; bias += w; log += `stays ${bias} ${tell(w)} ${calls}, `; });
	for (int k = 1; k < 4; ++k) { open(k); log += `${bias} ${ask("tell", k)} `; try { log += ask("refuse", k); } catch (e) { log += e; } log += ` ${bias} ${calls}; `; }
	front.on_open.disconnect("stays"); open(9);
	return `${log}${bias} ${::bias}`;
}
run();
)JAI").to_string();
				check_eq(std::string("once 1 1 1, stays 2 101 2, 2 101 1 2 2; stays 4 102 3, 4 102 2 4 3; stays 7 103 4, 7 103 refused 103 7 4; 7 100"), said, w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference");
			}
		});
	}
};

}

using lean_env_entry_tests = jai::foundry::tests::lean_env_entry_tests;
FOUNDRY_REGISTER(lean_env_entry_tests)
