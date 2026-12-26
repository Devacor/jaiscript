// A free function's graft guard answered by the definition epoch it validated the callee at: in a frame no member scope answers names in,
// and in a method frame whose class takes no member of the callee's name while the frame's layout holds. What moves the binding moves the
// epoch (a definition, a reload of the callee's unit) or the layout (a class that gains a member of the name, a receiver of a class that has
// one), and then the guard looks again. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, and the vm
// again with a row declined every nth time where the build carries the lever.
// A leaf whose body reads a program-scope name asks also, each time, that the caller's environment reads the program's names.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class graft_guard_epoch_tests : public suite {
public:
	graft_guard_epoch_tests() : suite("Graft Guard Epoch") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// the steps on an engine `setup` gave host functions: the interpreter's text on the vm, the vm-reference backend and under the lever
	void all_steps_with(const std::vector<std::string>& steps, const std::function<void(engine&)>& setup, const std::string& label) {
		auto run = [&](which w, uint32_t miss_every) {
			auto e = make_for(w, miss_every);
			e->execution_budget(0);
			setup(*e);
			std::string values;
			for (const std::string& step : steps) {
				try { values += e->execute(step).to_string() + "|"; }
				catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
			}
			return values;
		};
		const std::string oracle = run(which::interp, 0);
		check(oracle.find("throw:") == std::string::npos, label + " runs on the interpreter: " + oracle);
		check_eq(oracle, run(which::vm, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, 0), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_free_function_grafted_in_a_method_holds_by_the_epoch", [this]() {
			const std::vector<std::string> steps = {
				R"JAI(
int clamp(int v) { return v > 9 ? 9 : v; }
int sign(int v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }
class Mover {
	int x = 0;
	int vx = 0;
	int step(int dx) { vx = clamp(vx + 4 * sign(dx)); x += vx; return x; }
}
function loop(int a) -> int { int s = 0; for (int i = 0; i < 6; ++i) { s += sign(a - i) * clamp(i * 3); } return s; }
shared_ptr<Mover> m = make_shared<Mover>();
string out = "";
for (int k = 0; k < 4; ++k) { out += to_string(m.step(5 - 3 * k)) + ","; }
out + to_string(loop(3));)JAI",
				// a definition moves the epoch: the sites' guards look again and graft the callee they hold, or take the new one's call
				"int clamp(int v) { return v > 2 ? 2 : v; }\nm.vx = 0;\nto_string(m.step(1)) + \",\" + to_string(loop(3));",
			};
			all_steps(steps, "4,12,16,16,-9|18,0|", "the epoch");
		});

		// piece 5: a raw-entered frame program's leaf guard is its probe's (vm_backend::raw_grafts_hold). A definition of the leaf's name moves the
		// epoch, so the probe's verdict goes stale and the call takes the door, whose general entry finds the new callee and runs the graft's
		// fallback call; with the old body back the guard holds again and the program enters raw
		test("a_raw_entered_programs_grafted_leaf_follows_a_definition_of_its_name", [this]() {
			const std::vector<std::string> steps = {
				R"JAI(
int leaf(int v) { return (v * 3 + 1) & 1023; }
int work(int k) { if (k < 0) { return work(k + 1) + 1; } int a = k; int s = 0; for (int i = 0; i < 4; ++i) { s += leaf(a + i); a = a * 5 + 1; } return s; }
int drive(int n) { int t = 0; for (int j = 0; j < n; ++j) { t += work(j); } return t; }
to_string(drive(30));)JAI",
				"int leaf(int v) { return v % 97; }\nto_string(drive(30));",
				"to_string(drive(30));",
				"int leaf(int v) { return (v * 3 + 1) & 1023; }\nto_string(drive(30));",
			};
			all_steps(steps, "37676|4578|4578|37676|", "the leaf redefined and back");
		});

		// A later unit that declares the leaf again while the stamped declaration lives on in its unit (register O43): a caller compiled
		// after keeps the call, and one compiled before compiles again at the declaration, so no graft is left whose guard fails at every call
		test("a_leaf_another_unit_declares_again_leaves_no_graft_its_guard_always_refuses", [this]() {
			const std::string units = "int leaf(int a) { return a * 2 + 1; }\nint caller(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + leaf(i); } return s; }\n";
			const std::string again = "int leaf(int a) { return a * 3; }\n";
			all_steps({ units + "caller(6);", again + "caller(6);", "caller(6);" }, "36|45|45|", "compiled before the declaration");
			all_steps({ units + "0;", again + "caller(6);", "caller(6);" }, "0|45|45|", "compiled after the declaration");
		});

		// ...and one whose frame runs while the leaf is declared again keeps its code to the end of that run, and compiles again at the
		// next execute that finds it idle
		test("a_caller_running_while_its_leaf_is_declared_again_compiles_again_at_the_next_execute", [this]() {
			const std::string units = "int leaf(int a) { return a * 2 + 1; }\n"
			                          "int caller(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + leaf(i); if (i == 2) { redefine(); } } return s; }\n";
			const auto setup = [](engine& e) { e.add_function("redefine", [&e]() { e.execute("int leaf(int a) { return a * 10; }"); }); };
			all_steps_with({ units + "caller(6);", "caller(6);" }, setup, "the run that declares it again, then the next");
			auto e = make_for(which::vm);
			setup(*e);
			std::string out;
			check_eq(std::string("129"), e->execute(units + "caller(6);").to_string(), "the old leaf to the declaration, the new one after");
			e->disassembly_sink([&out](const std::string& text, const std::string&) { out += text; out += "\n"; });
			check_eq(std::string("150"), e->execute("caller(6);").to_string(), "the next execute");
		});

		// ...as does a coroutine paused while the leaf is declared again (register O102): it resumes where it paused in the code it paused in,
		// calls the new leaf, and runs to its end
		test("a_coroutine_paused_while_its_leaf_is_declared_again_resumes_where_it_paused", [this]() {
			const std::string units = "int leaf(int a) { int r = a * a; return r; }\n"
			                          "coroutine int co(int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + leaf(i) + 5; yield acc; } }\n"
			                          "var c = co(4);\n";
			all_steps({ units + "c.next(); c.next();", "int leaf(int a) { int r = a * a + 1; return r; }\nc.next();", "c.next();",
			            "to_string(c.done()) + \" \" + to_string(c.next()) + \" \" + to_string(c.done()) + \" \" + to_string(co(3).next());" },
			          "11|21|36|false null true 6|", "declared again between executes");
			const auto setup = [](engine& e) { e.add_function("redefine", [&e]() { e.execute("int leaf(int a) { int r = a * a + 1; return r; }"); }); };
			all_steps_with({ units + "string log = to_string(c.next()) + \",\" + to_string(c.next()); redefine(); log + \",\" + to_string(c.next()) + \",\" + to_string(c.next());",
			                 "to_string(c.done()) + \" \" + to_string(c.next()) + \" \" + to_string(c.done());" },
			               setup, "declared again inside the run that resumes it");
		});

		test("a_receiver_class_with_a_member_of_the_callee_name_takes_the_call", [this]() {
			// a subclass declares a method named like the free function: in a frame whose receiver is of that class the frame's layout no
			// longer answers the name, and the guard resolves it as the call does
			const std::vector<std::string> steps = {
				R"JAI(
int bump(int v) { return v + 1; }
class Base {
	int n = 0;
	int run() { n = bump(n); return n; }
}
shared_ptr<Base> b = make_shared<Base>();
to_string(b.run()) + to_string(b.run());)JAI",
				R"JAI(
class Shadow : Base { int bump(int v) { return v + 100; } }
shared_ptr<Base> s = make_shared<Shadow>();
to_string(s.run()) + "," + to_string(b.run()) + "," + to_string(s.run());)JAI",
			};
			const std::string oracle = run_steps(which::interp, steps);
			all_steps(steps, oracle, "the shadow");
		});

		// a function's by-value parameter of a plain value class, its argument the caller's private local of that class: the call's
		// read-only alias binds the local's object, so the graft reads the local in the parameter's place
		test("a_by_value_class_argument_the_callee_only_reads_is_the_callers_local", [this]() {
			const std::string script = R"JAI(
class Box { int w = 0; int h = 0; Box(int a_w, int a_h) { w = a_w; h = a_h; } }
class Stats { int attack = 0; int defense = 0; int crit = 0; Stats(int a, int d, int c) { attack = a; defense = d; crit = c; } }
int area(Box b, int scale) { return b.w * b.h * scale; }
int mitigate(int raw, const Stats& target) { int reduced = raw - target.defense / 2; return reduced < 1 ? 1 : reduced; }
int roll(const Stats& source, Stats target, int r) { int raw = source.attack + r % 6; if (r % 100 < source.crit) { raw *= 2; } return mitigate(raw, target); }
function run(Box box, Stats hero, Stats ogre) -> string {
	int sum = 0;
	int hp = 0;
	for (int i = 0; i < 200; ++i) {
		sum += area(box, i & 7);
		hp += roll(hero, ogre, i * 37);
		hp -= roll(ogre, hero, i * 11);
	}
	return to_string(sum) + "," + to_string(hp) + "," + to_string(box.w) + to_string(ogre.defense);
}
run(Box(3, 4), Stats(40, 12, 15), Stats(55, 20, 5));)JAI";
			all_steps({script}, "8400,-3104,320|", "read-only value parameters");
		});

		// the cases the call copies: a body that writes its parameter, a class with a destructor or a copy constructor, an argument another
		// argument names or a later argument writes, a definition that makes the body write it, a subclass the local may hold
		test("a_by_value_class_argument_the_call_would_copy_stays_a_copy", [this]() {
			all_steps({R"JAI(
string log = "";
class Box { int w = 0; Box(int a) { w = a; } }
class Loud { int w = 0; Loud(int a) { w = a; } ~Loud() { log += "~"; } }
class Copied { int w = 0; Copied(int a) { w = a; } Copied(const Copied& o) { w = o.w; log += "c"; } }
int peek(Box b) { return b.w; }
int poke(Box b) { b.w += 10; return b.w; }
int loud(Loud b) { return b.w; }
int copied(Copied b) { return b.w; }
int both(Box b, Box& o) { o.w = 7; return b.w; }
int bump(Box& o) { o.w += 1; return 0; }
int later(Box b, int k) { return b.w + k; }
int look(const Box& b) { return b.w; }
int fwd_write(Box b) { return poke(b) + b.w; }
int fwd_read(Box b) { return look(b) + peek(b) + b.w; }
function run() -> string {
	Box box = Box(1);
	Loud l = Loud(2);
	Copied c = Copied(3);
	int s = 0;
	for (int i = 0; i < 3; ++i) { s += peek(box) + poke(box) + loud(l) + copied(c) + both(box, box) + later(box, bump(box)) + fwd_write(box) + fwd_read(box); }
	return to_string(s) + "," + to_string(box.w) + "," + log;
}
run();)JAI",
				R"JAI(int peek(Box b) { b.w = 100; return b.w; }
run();)JAI",
				R"JAI(class Sub : Box { int extra = 5; Sub(int a) : super(a) {} }
function held() -> int { Box box = Sub(4); int s = 0; for (int i = 0; i < 3; ++i) { s += later(box, i); } return s; }
held();)JAI",
			}, "267,8,~c~c~c|826,8,~c~c~c~~c~c~c|15|", "copies");
		});

		test("a_leaf_that_reads_a_global_holds_by_the_epoch_outside_a_method_frame", [this]() {
			const std::string script = R"JAI(
int BASE = 7;
int plain(int a) { return a + 1; }
int reads(int a) { return a + BASE; }
class Vec2 { float x = 0.0; float y = 0.0; Vec2() {} Vec2(float a_x, float a_y) { x = a_x; y = a_y; } }
Vec2 vsub(const Vec2& a, const Vec2& b) { return Vec2(a.x - b.x, a.y - b.y); }
function free_loop(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); s += plain(i); } return s; }
function values(int n) -> float { Vec2 a = Vec2(9.0, 4.0); Vec2 b = Vec2(1.0, 0.5); float s = 0.0; for (int i = 0; i < n; ++i) { Vec2 d = vsub(a, b); s += d.x + d.y; } return s; }
class Holder { int k = 3; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); s += plain(i); } return s + k; } }
Holder h = Holder();
to_string(free_loop(6)) + "," + to_string(h.run(6)) + "," + to_string(values(4));)JAI";
			all_steps({script}, "78,81,46.0|", "a leaf reading a global, in a function and in a method");
		});

		test("a_leaf_that_reads_a_global_is_the_call_wherever_its_guard_must_look_again", [this]() {
			const std::string defs = R"JAI(
int BASE = 7; var LOOSE = 2;
int reads(int a) { return a + BASE; }
int loose(int a) { return a * LOOSE; }
function tick(int i) -> int { if (i == 3) { change(); } return i; }
function free_loop(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); int a = tick(i); s += loose(a); s += reads(a); } return s; }
class Holder { int k = 3; int BASE = 1000; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); int a = tick(i); s += reads(a); } return s + k; } }
Holder h = Holder();
function guarded(int n) -> string { try { return to_string(free_loop(n)) + "," + to_string(h.run(n)); } catch (err) { return "caught|" + err; } }
guarded(8);)JAI";
			struct change { const char* what; const char* code; };
			// what the door's callee runs while the block that grafted the leaves stands at the call
			for (const change& c : {change{"nothing", "0;"}, change{"the leaf defined again", "int reads(int a) { return a * 2 + BASE; }"}, change{"the global declared again", "int BASE = 40;"},
			                        change{"the global retyped", "float BASE = 2.5;"}, change{"the global assigned", "BASE = BASE + 5;"}, change{"a var global given another kind", "LOOSE = 1.5;"},
			                        change{"the leaf no function", "var reads = 5;"}}) {
				const std::string code = c.code;
				const auto setup = [code](engine& e) { engine* raw = &e; e.add_function("change", [raw, code]() { raw->execute(code); }); };
				// under a landing, then by a later execute between calls
				all_steps_with({ defs, "guarded(8);", std::string(c.code) + "\nguarded(8);", "guarded(8);" }, setup, std::string("under a landing and between calls: ") + c.what);
			}
			// the caller's environment does not read the program's names: a block that declares the global's name calls through the same sites
			all_steps_with({ defs, "string out = \"\"; { int BASE = 100; var LOOSE = 9; out = guarded(8); } out;", "guarded(8);" },
			               [](engine& e) { e.add_function("change", []() {}); }, "a caller standing in a scope that declares the names");
			// the same sites, validated in one frame, then run under the same epoch where their two remaining questions answer otherwise: a
			// frame reached from a method whose class has a member of the global's name, and a scope that declares it
			all_steps_with({ defs, R"JAI(
class Via { int BASE = 500; int through(int n) { return free_loop(n); } int direct(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); } return s; } }
Via v = Via();
string seen = to_string(free_loop(8)) + "/" + to_string(v.through(8)) + "/" + to_string(v.direct(8)) + "/" + to_string(free_loop(8));
{ int BASE = 100; var LOOSE = 9; seen = seen + "/" + to_string(free_loop(8)); }
seen + "/" + to_string(free_loop(8));)JAI", "guarded(8);" },
			               [](engine& e) { e.add_function("change", []() {}); }, "a frame under a method and a scope that declares the names, one epoch");
			// workers take the call
			all_steps_with({ defs, R"JAI(
var ns = []; var outs = [];
for (int i = 0; i < 32; ++i) { ns.push(i % 3 + 5); outs.push(0); }
parallel_for (auto& n, auto& o : ns, outs) { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); s += loose(i); } o = s; }
int par = 0; for (int i = 0; i < 32; ++i) { par = par + outs[i]; }
to_string(par);)JAI" }, [](engine& e) { e.parallel_thread_count(4); e.add_function("change", []() {}); }, "workers");
			// a session armed under a landing: the guard takes the call, where the leaf's breakpoint stops
			const std::string program =
				"int BASE = 7;\n"
				"int reads(int a) {\n"
				"  return a + BASE;\n"
				"}\n"
				"function tick(int i) -> int { if (i == 3) { arm(); } return i; }\n"
				"function free_loop(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); int a = tick(i); s += reads(a); } return s; }\n"
				"free_loop(6);\n";
			auto stopped = [&program](which w) {
				auto e = make_for(w);
				auto& dbg = e->debugger();
				std::string stops;
				dbg.set_on_stopped([&](const jai::debug::stop_info& stop) {
					stops += std::to_string(stop.line) + ":";
					for (const auto& v : dbg.list_locals(0)) { if (v.name == "a") { stops += " a=" + v.value; } }
					stops += ";";
					dbg.set_enabled(false);
				});
				jai::debug::controller* d = &dbg;
				engine* raw = e.get();
				e->add_function("arm", [d, raw]() { d->set_breakpoints("<script>", {3}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			const std::string oracle = stopped(which::interp);
			check(oracle.find("3: a=3;") != std::string::npos, "the interpreter stops in the leaf after the session is armed: " + oracle);
			check_eq(oracle, stopped(which::vm), "a session armed under a landing: vm");
			check_eq(oracle, stopped(which::vm_reference), "a session armed under a landing: vm-reference");
		});

		// near_any forwards its parameter to nearest, which forwards it to span: both guards ask those callees once an epoch, in their verdict
		test("a_leaf_that_forwards_its_parameter_asks_its_callees_in_its_verdict", [this]() {
			all_steps({stamp_defs(), "to_string(pair(6) + lone(6) + reader(6) + mixed(9) + h.run(6) + forwarder(6));"}, "0|495|", "loops over plain, reading and forwarding leaves");
		});

		// Under one epoch the frame's member scope, the caller's environment and the depth gate are asked at every guard
		test("a_guard_asks_its_frame_its_environment_and_the_depth_gate_each_time", [this]() {
			const std::string defs = stamp_defs() + R"JAI(
function deep(int n) -> int { int s = 0; for (int i = 0; i < 3; ++i) { s += one(i); s += two(i); s += reads(i); } if (n <= 0) { return s; } return s + deep(n - 1); }
function probe() -> string { string out = ""; for (int k = 56; k <= 66; ++k) { try { deep(k); out += "+"; } catch (e) { out += "-"; } } return out; }
0;)JAI";
			all_steps_with({ defs,
				// the caller's environment gains a name between two entries of one epoch: from there it does not read the program's names
				"string seen = \"\"; { seen = to_string(reader(6)) + \",\" + to_string(mixed(9)); int BASE = 100; seen = seen + \"/\" + to_string(reader(6)) + \",\" + to_string(mixed(9)); } seen;",
				// a frame reached from a method whose class has a member of the global's name, between two frames that have none
				"class Via { int BASE = 500; int through(int n) { return reader(n) * 1000 + mixed(n + 3) + pair(n); } }\nVia v = Via();\nto_string(reader(6)) + \"/\" + to_string(v.through(6)) + \"/\" + to_string(reader(6)) + \"/\" + to_string(mixed(9));",
				// the depth gate reached inside a block: a grafted leaf raises where its call would
				"probe();", "to_string(pair(6) + reader(6) + mixed(9) + h.run(6) + forwarder(6));",
				// a forwarded callee defined again below a landing and by a later execute: the leaf that forwards to it looks again
				"function swap(int i) -> int { if (i == 2) { change(); } return i; }\nfunction relay(int n) -> int { int c = 0; for (int i = 0; i < n; ++i) { if (near_any(i, 2)) { c += 1; } int a = swap(i); if (near_any(a + 9, 2)) { c += 10; } } return c; }\nto_string(relay(6));",
				"int span(int a, int b) { return 99; }\nto_string(relay(6)) + \"/\" + to_string(forwarder(6));" },
				[](engine& e) { engine* raw = &e; e.add_function("change", [raw]() { raw->execute("int span(int a, int b) { return 0; }"); }); e.max_call_depth(backend_type::interpreter, 64); e.max_call_depth(backend_type::vm, 64); },
				"one epoch, the frame, the environment and the depth moving");
		});
	}

	// free functions whose loops hold two plain leaves, one plain leaf, one reading leaf, and three covered leaves beside a method on a
	// local with a door call between them; a method whose loop holds two plain leaves; a loop over a leaf that forwards its parameter
	// to a leaf that forwards it again
	static std::string stamp_defs() {
		return R"JAI(
int BASE = 7;
int one(int a) { return a + 1; }
int two(int a) { return a + 2; }
int reads(int a) { return a + BASE; }
class Gen { int k = 3; int bump(int a) { return a + k; } }
function door(int i) -> int { switch (i & 3) { case 0: return i + 1; default: return i + 2; } }
function pair(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += one(i); s += two(i); } return s; }
function lone(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += one(i); } return s; }
function reader(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += reads(i); } return s; }
function mixed(int n) -> int { Gen g; int s = 0; for (int i = 0; i < n; ++i) { s += one(i); s += g.bump(i); s += reads(i); s += door(i); s += two(i); } return s; }
class Holder { int k = 3; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += one(i); s += two(i); } return s + k; } }
Holder h = Holder();
array<int> XS = [1, 2, 3, 4, 5, 6, 7, 8];
int span(int a, int b) { int d = a - b; return d < 0 ? -d : d; }
int nearest(int x, int r) { int best = -1; int bestd = r + 1; for (int s = 0; s < XS.size(); ++s) { int d = span(x, XS[s]); if (d < bestd) { bestd = d; best = s; } } return best; }
function near_any(int x, int r) -> bool { return nearest(x, r) >= 0; }
function forwarder(int n) -> int { int c = 0; for (int i = 0; i < n; ++i) { if (near_any(i, 2)) { c += 1; } } return c; }
0;)JAI";
	}
};

}

using graft_guard_epoch_tests = jai::foundry::tests::graft_guard_epoch_tests;
FOUNDRY_REGISTER(graft_guard_epoch_tests)
