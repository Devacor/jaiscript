// A callee whose return stands inside its own loop grafts at a call a block may run (inside a caller's loop): the return stores the result
// and leaves every loop between it and the graft's join, popping each counted loop's state (a graft has no frame whose teardown would), so
// the caller's loops go on with their own state and a nested loop's return leaves both levels. Elsewhere the call stays (its own frame runs
// the loop as a block), and so does a callee whose locals or result the block cannot land, whose early path the call's frame destroys.
// Every case holds the interpreter, the vm, the vm without proofs and the vm-reference backend to one stated text, the vm again with a row
// declined every nth time where the build carries the lever, and asks the listing whether the call grafted.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class graft_loop_return_tests : public suite {
public:
	graft_loop_return_tests() : suite("Graft Loop Returns") {}

	enum class which { interp, vm, vm_no_proofs, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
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

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_no_proofs, script), label + ": vm, no proofs");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static constexpr const char* k_find =
		"int find(array<int>& a, int v) { for (int i = 0; i < 4; ++i) { if (a[i] == v) { return i; } } return -1; }\n";

	void forge_tests() override {
		test("the_callers_counted_loop_goes_on_with_its_own_state", [this]() {
			// the caller's loop is a counted one: a state the callee's loop left behind would be the one its back edge steps
			const std::string closed = std::string(k_find) +
				"int run() { array<int> a = [4, 5, 6, 7]; int s = 0; int hits = 0; for (int k = 0; k < 9; ++k) { int f = find(a, k); s = s + f; if (f >= 0) { ++hits; } } return s * 100 + hits; }\n";
			all(closed + "run();", "104", "a caller's loop its block closes");
			// the same loop with a try in its body runs on the general form, which keeps the counted states on the vm's stack
			const std::string general = std::string(k_find) +
				"int run() { array<int> a = [4, 5, 6, 7]; int s = 0; int hits = 0; for (int k = 0; k < 9; ++k) { try { int f = find(a, k); s = s + f; if (f >= 0) { ++hits; } } catch (e) { s = 0; } } return s * 100 + hits; }\n";
			all(general + "run();", "104", "a caller's loop on the general form");
			// two callers' loops around the call, the outer one counted over the callee's results
			const std::string twice = std::string(k_find) +
				"int run() { array<int> a = [4, 5, 6, 7]; int s = 0; for (int r = 0; r < 3; ++r) { for (int k = 3; k < 6; ++k) { s = s * 3 + find(a, k) + 1; } } return s; }\n";
			all(twice + "run();", "3785", "two callers' loops");
			// a program-scope loop over environment values
			const std::string top = std::string(k_find) + "array<int> A = [4, 5, 6, 7]; int S = 0; for (int k = 0; k < 9; ++k) { S = S * 2 + find(A, k) + 1; } S;";
			all(top, "52", "a program-scope loop");
		});

		test("the_result_is_the_early_return_or_the_final_one", [this]() {
			// outside any caller's loop the call stays: its own frame runs the loop as a block
			const std::string script = std::string(k_find) +
				"string run() { array<int> a = [4, 5, 6, 7]; int x = find(a, 6); int y = find(a, 9); int z = find(a, 4); return to_string(x) + \",\" + to_string(y) + \",\" + to_string(z); }\n"
				"run();";
			all(script, "2,-1,0", "three calls outside a loop");
			// the return's value an expression over the loop's variable and a parameter, a bool result in a condition
			const std::string place =
				"bool is_place_ok(array<int>& a, int n, int c) { for (int i = 1; i < n; ++i) { int ai = a[i]; if (ai == c || ai - i == c - n || ai + i == c + n) { return false; } } return true; }\n"
				"int solutions = 0;\n"
				"void add_queen(array<int>& a, int n) { if (n > 6) { ++solutions; return; } for (int c = 1; c <= 6; ++c) { if (is_place_ok(a, n, c)) { a[n] = c; add_queen(a, n + 1); } } }\n"
				"int run() { solutions = 0; array<int> a = [0, 0, 0, 0, 0, 0, 0]; add_queen(a, 1); return solutions; }\n"
				"run();";
			all(place, "4", "six queens");
			const std::string scaled = std::string(k_find) +
				"int scaled(array<int>& a, int v, int k) { for (int i = 0; i < 4; ++i) { if (a[i] == v) { return i * k + v; } } return k; }\n"
				"int run() { array<int> a = [4, 5, 6, 7]; int s = 0; for (int k = 0; k < 9; ++k) { s = s + scaled(a, k, 10); } return s; }\n"
				"run();";
			all(scaled, "132", "a computed return value");
		});

		test("a_return_inside_a_nested_loop_leaves_both_levels", [this]() {
			const std::string prelude =
				"int find2(array<int>& a, int v) { for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) { if (a[i * 3 + j] == v) { return i * 10 + j; } } } return -1; }\n"
				"int findw(array<int>& a, int v) { int i = 0; while (i < 9) { for (int j = 0; j < 1; ++j) { if (a[i + j] == v) { return i; } } i = i + 1; } return -1; }\n";
			const std::string looped = prelude +
				"int run() { array<int> a = [1, 2, 3, 4, 5, 6, 7, 8, 9]; int s = 0; for (int k = 0; k < 11; ++k) { s = s + find2(a, k) + findw(a, k) * 1000; } return s; }\n"
				"run();";
			all(looped, "34097", "nested loops in a caller's loop");
			// outside any caller's loop the call stays
			const std::string alone = prelude +
				"string run() { array<int> a = [1, 2, 3, 4, 5, 6, 7, 8, 9]; int x = find2(a, 8); int y = find2(a, 0); int w = findw(a, 5); int s = 0; for (int k = 0; k < 3; ++k) { s = s + k; } return to_string(x) + \",\" + to_string(y) + \",\" + to_string(w) + \",\" + to_string(s); }\n"
				"run();";
			all(alone, "21,-1,4,3", "nested loops outside a caller's loop");
			// a caller's loop on the general form under both levels
			const std::string general = prelude +
				"int run() { array<int> a = [1, 2, 3, 4, 5, 6, 7, 8, 9]; int s = 0; for (int k = 0; k < 11; ++k) { try { s = s + find2(a, k) + findw(a, k) * 1000; } catch (e) { s = 0; } } return s; }\n"
				"run();";
			all(general, "34097", "nested loops in a caller's loop on the general form");
		});

		test("the_callees_locals_die_on_the_early_path", [this]() {
			// the last handles of the loop's local and of the body's local die at the return, innermost first, before the caller's next
			// statement; on the final path every iteration's local died at its iteration's end. The call stays outside a loop and in one (a handle
			// local is no form a loop's graft takes), and the call's frame destroys them
			const std::string prelude =
				"string LOG = \"\";\n"
				"class Tracker { int id = 0; Tracker(int n) { id = n; } ~Tracker() { LOG = LOG + to_string(id) + \";\"; } }\n"
				"int take(array<shared_ptr<Tracker>>& xs, int v) { shared_ptr<Tracker> keep = xs[3]; xs[3] = null; for (int i = 0; i < 3; ++i) { shared_ptr<Tracker> t = xs[i]; xs[i] = null; if (t.id == v) { return i; } } return -1; }\n";
			const std::string script = prelude +
				"string run() {\n"
				"	array<shared_ptr<Tracker>> xs = [make_shared<Tracker>(0), make_shared<Tracker>(1), make_shared<Tracker>(2), make_shared<Tracker>(3)];\n"
				"	array<shared_ptr<Tracker>> ys = [make_shared<Tracker>(10), make_shared<Tracker>(11), make_shared<Tracker>(12), make_shared<Tracker>(13)];\n"
				"	int r = take(xs, 1); LOG = LOG + \"r\" + to_string(r) + \";\"; int m = take(ys, 9); LOG = LOG + \"m\" + to_string(m) + \";\"; return LOG;\n"
				"}\n"
				"run();";
			all(script, "0;1;3;r1;10;11;12;13;m-1;", "destructors on the early and the final path");
			const std::string looped = prelude +
				"string run() { string out = \"\"; for (int k = 0; k < 2; ++k) { array<shared_ptr<Tracker>> xs = [make_shared<Tracker>(k * 10), make_shared<Tracker>(k * 10 + 1), make_shared<Tracker>(k * 10 + 2), make_shared<Tracker>(k * 10 + 3)]; out = out + to_string(take(xs, k * 10 + 1)) + \"|\"; } return out + LOG; }\n"
				"run();";
			all(looped, "1|1|0;1;3;2;10;11;13;12;", "destructors of a call in a loop");
		});

		test("a_handle_or_a_reference_returned_from_inside_a_loop", [this]() {
			// a handle local moved out as the result from inside the loop: its count is the caller's and the element's, nothing more
			const std::string handle =
				"string LOG = \"\";\n"
				"class Node { int v = 0; Node(int x) { v = x; } ~Node() { LOG = LOG + \"~\" + to_string(v) + \";\"; } }\n"
				"shared_ptr<Node> pick(array<shared_ptr<Node>>& xs, int v) { int n = xs.size(); for (int i = 0; i < n; ++i) { shared_ptr<Node> x = xs[i]; if (x.v == v) { return x; } } return null; }\n"
				"string run() { array<shared_ptr<Node>> xs = [make_shared<Node>(1), make_shared<Node>(2), make_shared<Node>(3)]; shared_ptr<Node> p = pick(xs, 2); shared_ptr<Node> q = pick(xs, 5); xs = []; return to_string(p.v) + \",\" + to_string(p.use_count()) + \",\" + to_string(q == null) + \",\" + LOG; }\n"
				"run() + LOG;";
			all(handle, "2,1,true,~3;~1;~3;~1;~2;", "a handle returned from inside a loop");
			// a reference return keeps the call (a graft returns no reference); the store through it is the caller's element
			const std::string reference =
				"int& at(array<int>& a, int v) { for (int i = 0; i < 4; ++i) { if (a[i] == v) { return a[i]; } } return a[0]; }\n"
				"string run() { array<int> a = [4, 5, 6, 7]; for (int k = 5; k < 8; ++k) { at(a, k) = k * 10; } at(a, 9) = 1; return to_string(a); }\n"
				"run();";
			all(reference, "[1, 50, 60, 70]", "a reference returned from inside a loop");
		});
	}
};

}

using graft_loop_return_tests = jai::foundry::tests::graft_loop_return_tests;
FOUNDRY_REGISTER(graft_loop_return_tests)
