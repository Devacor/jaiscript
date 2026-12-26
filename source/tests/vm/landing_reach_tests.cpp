// What a block holds across a call it re-reads at the call's landing, each landing checking what the block reaches from it before the next
// landing that is sure to run. A call that enters its callee raw comes back without a landing, so a landing ahead of one answers for
// everything behind it too: a container a door callee replaced, an alias's table, an instance, a size,
// a push's receiver, a graft's callee. Every case holds the interpreter, the vm, the vm without proofs and the vm-reference backend to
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

class landing_reach_tests : public suite {
public:
	landing_reach_tests() : suite("Landing Reach") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	static void bind_host(engine& a_engine) {
		a_engine.add_function("host_same", [](script_int x) -> script_int { return x; });
	}

	static std::string run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		bind_host(*e);
		engine* raw = e.get();
		e->add_function("redeclare", [raw](const std::string& a_source) { raw->execute(a_source); });   // a later unit replaces a function
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// every backend gives the interpreter's result, which is `expected`
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		check_eq(a_expected, reference, a_what + " (interpreter)");
		check_eq(reference, run(backend::vm, a_script), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	// `between` stands between the door call and the use: a call that enters raw, or a host function's call
	static std::string with_between(const std::string& a_script, bool a_host) {
		std::string result = a_script;
		const std::string from = "between(";
		const std::string to = a_host ? "host_same(" : "raw_sum(";
		for (size_t at = result.find(from); at != std::string::npos; at = result.find(from, at + to.size())) { result.replace(at, from.size(), to); }
		return result;
	}

	void both_betweens(const std::string& a_script, const std::string& a_raw_expected, const std::string& a_host_expected, const std::string& a_what) {
		same_everywhere(with_between(a_script, false), a_raw_expected, a_what + ", behind a raw call");
		same_everywhere(with_between(a_script, true), a_host_expected, a_what + ", behind a host function's call");
	}

	// kept a call by its switch, a frame program a block enters raw
	static constexpr const char* k_raw_callee = "function raw_sum(int n) -> int { int s = 0; for (int k = 0; k < 100; ++k) { int d = k - n; switch (d) { case 0: return s; default: break; } s += k; } return s; }\n";

	// a method's block enters no callee raw (its member scope may hold the callee's name): a host function named past that scope (::name)
	// and the script function between are both door calls
	void both_betweens_in_a_method(const std::string& a_script, const std::string& a_script_expected, const std::string& a_host_expected, const std::string& a_what) {
		std::string scoped = a_script;
		const std::string from = "between(";
		const std::string to = "::host_same(";
		for (size_t at = scoped.find(from); at != std::string::npos; at = scoped.find(from, at + to.size())) { scoped.replace(at, from.size(), to); }
		same_everywhere(with_between(a_script, false), a_script_expected, a_what + ", behind a script function's call");
		same_everywhere(scoped, a_host_expected, a_what + ", behind a host function's call");
	}

	// field arrays their own methods index, with the methods that replace them; K and KK take the memory a replaced array gave back
	static constexpr const char* k_grid = R"JAI(
array<float> K = [0.0]; array<array<float>> KK = [[0.0]];
class Grid {
public:
	array<float> cells = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0];
	array<array<float>> tables = [[1.0, 2.0], [3.0, 4.0]];
	int replace(int i) { switch (i) { case 5: cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
	int grow(int i) { switch (i) { case 5: cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0, 90.0, 100.0, 110.0, 120.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
	int retable(int i) { switch (i) { case 5: tables = [[10.0, 20.0], [30.0, 40.0]]; KK = [[100.0, 200.0], [300.0, 400.0]]; break; default: break; } return i; }
	float sum() { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); s += cells[i]; s += b; } return s; }
	string fill() { float v = 0.5; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); cells[i] = v; cells[i] += v; } return to_string(cells) + to_string(K); }
	int count() { int s = 0; for (int k = 0; k < cells.size(); ++k) { int a = grow(k); int b = between(a); s += b; s += 1; } return s; }
	float rows() { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = retable(i); int b = between(a); auto& row = tables[i & 1]; s += row[0]; s += row[1]; s += b; } return s; }
}
)JAI";

	void forge_tests() override {
		test("an_element_read_follows_the_array_a_door_callee_replaced", [this]() {
			// the replaced array's node is freed and another array takes its memory: a stale site reads that one's elements
			both_betweens(std::string(k_raw_callee) + R"JAI(
var G = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0]; var H = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; var K = [0.0];
function replace(int i) -> int { switch (i) { case 5: G = H; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); s += G[i]; s += b; } return s; }
run();)JAI", "281.0", "253.0", "a var global in a function's loop");
			both_betweens(std::string(k_raw_callee) + R"JAI(
array<float> G = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0]; array<float> K = [0.0];
function replace(int i) -> int { switch (i) { case 5: G = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0, 90.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> string { float s = 0.0; string tag = "s="; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); s += G[i]; s += b; } return tag + to_string(s); }
run();)JAI", "s=281.0", "s=253.0", "a typed global in a function that is no frame program");
			both_betweens(std::string(k_raw_callee) + R"JAI(
function replace(array<int>& t, int i) -> int { switch (i) { case 5: t = [10, 20, 30, 40, 50, 60, 70, 80, 90]; break; default: break; } return i; }
function run() -> int { array<int> t = [1, 2, 3, 4, 5, 6, 7, 8]; int s = 0; string tag = "t"; for (int i = 0; i < 8; ++i) { int a = replace(t, i); int b = between(a); s += t[i] + b; } return s; }
run();)JAI", "281", "253", "a local a reference parameter replaces");
		});

		test("an_element_store_lands_in_the_array_a_door_callee_replaced", [this]() {
			both_betweens(std::string(k_raw_callee) + R"JAI(
var G = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0]; var H = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; var K = [0.0];
function replace(int i) -> int { switch (i) { case 5: G = H; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> string { float v = 0.5; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); G[i] = v; G[i] += v; } return to_string(G) + to_string(H) + to_string(K); }
run();)JAI", "[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]", "[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]", "a store and a compound store");
		});

		test("a_push_and_a_size_follow_the_array_a_door_callee_replaced", [this]() {
			both_betweens(std::string(k_raw_callee) + R"JAI(
function replace(array<int>& t, int i) -> int { switch (i) { case 5: t = [10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120]; break; default: break; } return i; }
function run() -> string { array<int> t = [1, 2, 3, 4]; int s = 0; for (int i = 0; i < 8; ++i) { int a = replace(t, i); int b = between(a); s += t.size(); t.push(i); } return to_string(s) + to_string(t); }
run();)JAI", "69[10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 5, 6, 7]", "69[10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 5, 6, 7]", "a size and a push");
		});

		test("an_alias_follows_the_table_a_door_callee_replaced", [this]() {
			both_betweens(std::string(k_raw_callee) + R"JAI(
var T = [[1.0, 2.0], [3.0, 4.0]]; var U = [[10.0, 20.0], [30.0, 40.0]]; var K = [[0.0]];
function replace(int i) -> int { switch (i) { case 5: T = U; K = [[100.0, 200.0], [300.0, 400.0]]; break; default: break; } return i; }
function run() -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = replace(i); int b = between(a); var& row = T[i & 1]; s += row[0]; s += row[1]; s += b; } return s; }
run();)JAI", "249.0", "221.0", "an alias declared behind the call");
		});

		test("a_member_read_follows_the_instance_a_door_callee_replaced", [this]() {
			both_betweens(std::string(k_raw_callee) + R"JAI(
class P { float x = 1.0; int n = 2; }
function replace(shared_ptr<P>& h, int i) -> int { switch (i) { case 5: h = make_shared<P>(P()); h.x = 50.0; h.n = 7; break; default: break; } return i; }
function run() -> float { shared_ptr<P> p = make_shared<P>(P()); float s = 0.0; for (int i = 0; i < 8; ++i) { int a = replace(p, i); int b = between(a); s += p.x + p.n + b; p.n += 1; } return s; }
run();)JAI", "255.0", "227.0", "a handle local");
		});

		test("a_graft_follows_the_name_a_door_callee_redeclared", [this]() {
			both_betweens(std::string(k_raw_callee) + R"JAI(
function leaf(int x) -> int { return x + 1; }
function rebind(int i) -> int { switch (i) { case 5: redeclare("function leaf(int x) -> int { return x + 1000; }"); break; default: break; } return i; }
function run() -> int { int s = 0; for (int i = 0; i < 8; ++i) { int a = rebind(i); int b = between(a); s += leaf(i) + b; } return s; }
run();)JAI", "3089", "3061", "an inlined leaf");
		});

		test("a_range_and_an_environment_value_hold_across_the_same_calls", [this]() {
			// what no landing narrows: a range head keeps the array its loop began over, and an environment value is read again at every landing
			both_betweens(std::string(k_raw_callee) + R"JAI(
var G = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0]; var H = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; var K = [0.0];
function replace(int i) -> int { switch (i) { case 5: G = H; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> float { float s = 0.0; int i = 0; for (float v : G) { int a = replace(i); int b = between(a); s += v; s += G[i]; s += b; i += 1; } return s; }
run();)JAI", "317.0", "289.0", "a range over the replaced array");
			both_betweens(std::string(k_raw_callee) + R"JAI(
int E = 1; float F = 0.5;
function retune(int i) -> int { switch (i) { case 5: E = 50; F = 8.0; break; default: break; } return i; }
function run() -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = retune(i); int b = between(a); s += E + F + b; } return s; }
run();)JAI", "237.5", "209.5", "two globals the door callee wrote");
		});

		test("a_field_array_in_a_method_follows_the_array_a_door_callee_replaced", [this]() {
			// reached through the member scope: no slot and no binding names it, so the landing reaches it again and compares
			const std::string prelude = std::string(k_raw_callee) + k_grid;
			both_betweens_in_a_method(prelude + "Grid g = Grid(); g.sum();", "281.0", "253.0", "a field array read in a method");
			both_betweens_in_a_method(prelude + "Grid g = Grid(); g.fill();",
				"[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]",
				"[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]", "a field array stored into in a method");
			both_betweens_in_a_method(prelude + "Grid g = Grid(); g.count();", "232", "78", "the size of a field array at a method's loop head");
			both_betweens_in_a_method(prelude + "Grid g = Grid(); g.rows();", "249.0", "221.0", "an alias of a field table's row in a method");
		});

		test("a_member_array_follows_the_array_a_door_callee_replaced", [this]() {
			// reached through a member of a handle local, of a handle a callee binds again and of a global instance
			const std::string prelude = std::string(k_raw_callee) + k_grid;
			both_betweens(prelude + R"JAI(
function swap(shared_ptr<Grid> g, int i) -> int { switch (i) { case 5: g.cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> float { shared_ptr<Grid> g = make_shared<Grid>(Grid()); float s = 0.0; for (int i = 0; i < 8; ++i) { int a = swap(g, i); int b = between(a); s += g.cells[i]; s += b; } return s; }
run();)JAI", "281.0", "253.0", "a handle's array read");
			both_betweens(prelude + R"JAI(
function swap(shared_ptr<Grid> g, int i) -> int { switch (i) { case 5: g.cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> string { shared_ptr<Grid> g = make_shared<Grid>(Grid()); float v = 0.5; for (int i = 0; i < 8; ++i) { int a = swap(g, i); int b = between(a); g.cells[i] = v; g.cells[i] += v; } return to_string(g.cells) + to_string(K); }
run();)JAI", "[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]",
				"[10.0, 20.0, 30.0, 40.0, 50.0, 1.0, 1.0, 1.0][100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]", "a handle's array stored into");
			both_betweens(prelude + R"JAI(
function rebind(shared_ptr<Grid>& g, int i) -> int { switch (i) { case 5: g = make_shared<Grid>(Grid()); g.cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> float { shared_ptr<Grid> g = make_shared<Grid>(Grid()); float s = 0.0; for (int i = 0; i < 8; ++i) { int a = rebind(g, i); int b = between(a); s += g.cells[i]; s += b; } return s; }
run();)JAI", "281.0", "253.0", "a handle a callee binds to another instance");
			both_betweens(prelude + R"JAI(
Grid WORLD = Grid();
function swap(int i) -> int { switch (i) { case 5: WORLD.cells = [10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0]; K = [100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0]; break; default: break; } return i; }
function run() -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { int a = swap(i); int b = between(a); s += WORLD.cells[i]; s += b; } return s; }
run();)JAI", "281.0", "253.0", "a global instance's array read");
		});
	}
};

}

using landing_reach_tests = jai::foundry::tests::landing_reach_tests;
FOUNDRY_REGISTER(landing_reach_tests)
