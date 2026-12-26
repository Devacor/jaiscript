// A loop reads its bound and its step every pass as the program wrote them: the body, a callee or an alias may store another value or
// another kind into either one, grow or shrink the array whose size bounds the loop, or write the member that does, and the loop goes on
// as the interpreter's does. Every program runs on the interpreter, the vm (with and without type proofs), the vm's reference mode and,
// in a lever build, under injected misses; a loop whose head reads its bound with one instruction keeps one fused back edge.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class loop_bound_tests : public suite {
public:
	loop_bound_tests() : suite("Loop Bounds") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	// a loop that reads a stale bound never ends: the rail turns that into a failed check
	static constexpr double k_hang_rail_seconds = 10.0 * k_test_slow_build_factor * k_test_unoptimized_factor;

	static std::string run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(k_hang_rail_seconds);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// the interpreter's result is the expected one, and every other backend's
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		if (a_expected.rfind("throw:", 0) == 0) { check(reference.find(a_expected.substr(6)) != std::string::npos && reference.rfind("throw:", 0) == 0, a_what + " (interpreter): " + reference); }
		else { check_eq(a_expected, reference, a_what + " (interpreter)"); }
		check_eq(reference, run(backend::vm, a_script), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	// every backend gives the interpreter's result, which is no raise; a_expected pins it where given
	void agree_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		check(reference.rfind("throw:", 0) != 0, a_what + " runs on the interpreter: " + reference);
		same_everywhere(a_script, a_expected.empty() ? reference : a_expected, a_what);
	}

	struct change { const char* name; const char* declares; const char* head; const char* when; const char* stores; const char* expected; };
	// `declares` ahead of the loop (or as fields), `stores` on the pass `when` names; the loop counts its passes in c
	static std::vector<change> changes() {
		return {
			{"the bound turns float", "var n = 10; var k = 1;", "for (int i = 0; i < n; ++i)", "i == 3", "n = 5.5;", "6"},
			{"the bound turns string", "var n = 10; var k = 1;", "for (int i = 0; i < n; ++i)", "i == 3", "n = \"zz\";", "throw:Invalid operands for < operator"},
			{"the step turns float", "var n = 10; var k = 1;", "for (int i = 0; i < n; i += k)", "i == 3", "k = 2.5;", "throw:Cannot assign float to 'i' (declared int)"},
			{"the step turns string", "var n = 10; var k = 1;", "for (int i = 0; i < n; i += k)", "i == 3", "k = \"zz\";", "throw:"},
			{"the bound grows", "var n = 10; var k = 1;", "for (int i = 0; i < n; ++i)", "i == 3", "n = 20;", "20"},
			{"the bound shrinks", "var n = 10; var k = 1;", "for (int i = 0; i < n; ++i)", "i == 3", "n = 5;", "5"},
			{"the step grows", "var n = 10; var k = 1;", "for (int i = 0; i < n; i += k)", "i == 3", "k = 3;", "6"},
			{"a downward bound turns float", "var n = 0; var k = 1;", "for (int i = 9; i > n; --i)", "i == 8", "n = 6.5;", "3"},
			{"a downward step turns float", "var n = 0; var k = 1;", "for (int i = 9; i > n; i -= k)", "i == 8", "k = 1.5;", "throw:Cannot assign float to 'i' (declared int)"},
		};
	}
	// a_general: beside a member's method call under a dynamic compare
	static std::string body(const change& a_change, bool a_general) {
		return std::string("{ ") + (a_general ? "if (BOX.vals.size() < 0) { c = 100; } " : "") + "if (" + a_change.when + ") { " + a_change.stores + " } c += 1; }";
	}
	static constexpr const char* k_box = "class Box { array<int> vals; } Box BOX;\n";

	void forge_tests() override {
		test("a_bound_or_step_that_changes_kind_in_a_function", [this]() {
			for (const change& ch : changes()) {
				for (const bool general : {false, true}) {
					const std::string script = std::string(k_box) + "int run() { " + ch.declares + " int c = 0; " + ch.head + " " + body(ch, general) + " return c; }\nrun();";
					same_everywhere(script, ch.expected, std::string(ch.name) + (general ? ", beside a method call" : ""));
				}
			}
		});
		test("a_bound_or_step_that_changes_kind_at_program_scope", [this]() {
			for (const change& ch : changes()) {
				for (const bool general : {false, true}) {
					const std::string script = std::string(k_box) + ch.declares + " int c = 0; " + ch.head + " " + body(ch, general) + "\nc;";
					same_everywhere(script, ch.expected, std::string(ch.name) + (general ? ", beside a method call" : ""));
				}
			}
		});
		test("a_bound_or_step_that_changes_kind_in_a_method", [this]() {
			for (const change& ch : changes()) {
				for (const bool general : {false, true}) {
					const std::string local = std::string(k_box) + "class P { int run() { " + ch.declares + " int c = 0; " + ch.head + " " + body(ch, general) + " return c; } }\nP p; p.run();";
					same_everywhere(local, ch.expected, std::string(ch.name) + ", a method's local" + (general ? ", beside a method call" : ""));
					const std::string field = std::string(k_box) + "class P { " + ch.declares + " int run() { int c = 0; " + ch.head + " " + body(ch, general) + " return c; } }\nP p; p.run();";
					same_everywhere(field, ch.expected, std::string(ch.name) + ", the receiver's field" + (general ? ", beside a method call" : ""));
				}
			}
		});
		test("a_bound_that_keeps_its_kind", [this]() {
			const change steady{"steady", "var n = 10; var k = 1;", "for (int i = 0; i < n; ++i)", "i == 3", "c += 0;", "10"};
			for (const bool general : {false, true}) {
				const std::string in_function = std::string(k_box) + "int run() { " + steady.declares + " int c = 0; " + steady.head + " " + body(steady, general) + " return c; }\nrun();";
				const std::string in_method = std::string(k_box) + "class P { " + steady.declares + " int run() { int c = 0; " + steady.head + " " + body(steady, general) + " return c; } }\nP p; p.run();";
				for (const std::string& script : {in_function, in_method}) { same_everywhere(script, steady.expected, general ? "a member's method call in the loop" : "a plain loop"); }
			}
		});
		test("a_var_bound_or_step_that_starts_as_another_kind", [this]() {
			same_everywhere("int run() { var n = 5.5; int c = 0; for (int i = 0; i < n; ++i) { c += 1; } return c; }\nrun();", "6", "a float bound from the start");
			same_everywhere("int run() { var n = 5.5; int c = 0; for (int i = 0; i < n; ++i) { if (i == 1) { n = 3; } c += 1; } return c; }\nrun();", "3", "a float bound that turns int");
			same_everywhere("int run() { var n = 5.5; int c = 0; for (int i = 0; i < n; ++i) { if (i == 1) { n = 8; } if (i == 4) { n = 6.5; } c += 1; } return c; }\nrun();", "7",
			                "a float bound that turns int and float again");
			same_everywhere("int run() { var k = 1.5; int c = 0; for (int i = 0; i < 10; i += k) { c += 1; } return c; }\nrun();", "throw:Cannot assign float to 'i' (declared int)", "a float step from the start");
			same_everywhere("int run() { var k = 1.5; int c = 0; for (float x = 0.0; x < 6.0; x += k) { c += 1; } return c; }\nrun();", "4", "a float variable and step");
			same_everywhere("int run() { var n = \"zz\"; int c = 0; for (int i = 0; i < n; ++i) { c += 1; } return c; }\nrun();", "throw:Invalid operands for < operator", "a string bound from the start");
		});
		test("a_bound_or_step_a_callee_changes", [this]() {
			// through a program-scope name the callee writes, through a var& parameter, through the receiver's field in a sibling method
			for (const bool general : {false, true}) {
				const std::string guard = general ? "if (BOX.vals.size() < 0) { c = 100; } " : "";
				const std::string tier = general ? ", general tier" : ", block";
				same_everywhere(std::string(k_box) + "var LIMIT = 10;\nvoid cut() { LIMIT = 5.5; }\nint run() { int c = 0; for (int i = 0; i < LIMIT; ++i) { " + guard + "if (i == 3) { cut(); } c += 1; } return c; }\nrun();",
				                "6", "a callee turns a program-scope bound float" + tier);
				same_everywhere(std::string(k_box) + "var LIMIT = 10;\nvoid cut() { LIMIT = 4; }\nint run() { int c = 0; for (int i = 0; i < LIMIT; ++i) { " + guard + "if (i == 2) { cut(); } c += 1; } return c; }\nrun();",
				                "4", "a callee shrinks a program-scope bound" + tier);
				same_everywhere(std::string(k_box) + "var STEP = 1;\nvoid widen() { STEP = 2.5; }\nint run() { int c = 0; for (int i = 0; i < 10; i += STEP) { " + guard + "if (i == 3) { widen(); } c += 1; } return c; }\nrun();",
				                "throw:Cannot assign float to 'i' (declared int)", "a callee turns a program-scope step float" + tier);
				same_everywhere(std::string(k_box) + "void cut(var& a_n) { a_n = 5.5; }\nint run() { var n = 10; int c = 0; for (int i = 0; i < n; ++i) { " + guard + "if (i == 3) { cut(n); } c += 1; } return c; }\nrun();",
				                "6", "a callee turns the bound float through a var&" + tier);
				same_everywhere(std::string(k_box) + "void grow(var& a_n) { a_n = 14; }\nint run() { var n = 10; int c = 0; for (int i = 0; i < n; ++i) { " + guard + "if (i == 3) { grow(n); } c += 1; } return c; }\nrun();",
				                "14", "a callee grows the bound through a var&" + tier);
				same_everywhere(std::string(k_box) + "class P { var n = 10; void cut() { n = 5.5; } int run() { int c = 0; for (int i = 0; i < n; ++i) { " + guard + "if (i == 3) { cut(); } c += 1; } return c; } }\nP p; p.run();",
				                "6", "a sibling method turns the field bound float" + tier);
				same_everywhere(std::string(k_box) + "class P { var n = 10; }\nvoid cut(P& a_p) { a_p.n = \"zz\"; }\nclass Q { int run(P& a_p) { int c = 0; for (int i = 0; i < a_p.n; ++i) { " + guard + "if (i == 3) { cut(a_p); } c += 1; } return c; } }\nP p; Q q; q.run(p);",
				                "throw:Invalid operands for < operator", "a callee turns another object's field bound string" + tier);
			}
		});
		test("a_reference_bound_whose_referent_changes_kind", [this]() {
			same_everywhere("int run() { var limit = 10; var& n = limit; int c = 0; for (int i = 0; i < n; ++i) { if (i == 3) { limit = 5.5; } c += 1; } return c; }\nrun();", "6", "the referent turns float");
			same_everywhere("int run() { var limit = 10; var& n = limit; int c = 0; for (int i = 0; i < limit; ++i) { if (i == 3) { n = 5.5; } c += 1; } return c; }\nrun();", "6", "the reference stores a float");
			same_everywhere("int run() { array<var> a = [10, 1]; int c = 0; for (int i = 0; i < a[0]; ++i) { if (i == 3) { a[0] = 5.5; } c += 1; } return c; }\nrun();", "6", "an element bound turns float");
		});
		test("nested_loops_keep_their_own_bounds", [this]() {
			same_everywhere("int run() { var n = 6; var m = 4; int c = 0; for (int i = 0; i < n; ++i) { for (int j = 0; j < m; ++j) { if (i == 2 && j == 1) { m = 2.5; } if (i == 3 && j == 0) { n = 4.5; } c += 1; } } return c; }\nrun();",
			                "17", "an inner and an outer bound turn float");
		});
		test("a_counted_loop_is_recognised_by_what_it_means_not_how_it_is_written", [this]() {
			// the initializer any int expression, the variable on either side of the comparison, the step written ++, +=, or i = i + k either
			// way round: one CFOR_PREP each, the same results everywhere; a variable the checker knows is no int, a bound that is an expression
			// and a step that is no literal or name stay the general loop
			const std::string defs = R"(
				class Box { array<int> vals; }
				Box BOX;
				int LO = 2;
				function named(int lo, int n) -> int { int s = 0; for (int i = lo; i < n; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function computed(int base, int n) -> int { int s = 0; for (int i = base + 1; i < n; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function negative(int n) -> int { int s = 0; for (int i = -3; i < n; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function global_start(int n) -> int { int s = 0; for (int i = LO; i < n; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function mirrored(int n) -> int { int s = 0; for (int i = 0; n > i; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function mirrored_down(int n) -> int { int s = 0; for (int i = 9; n <= i; --i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function literal_left(int n) -> int { int s = 0; for (int i = n; 3 < i; --i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function plus_one(int n) -> int { int s = 0; for (int i = 0; i < n; i = i + 1) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function plus_two(int n) -> int { int s = 0; for (int i = 0; i < n; i = i + 2) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function commuted(int n, int k) -> int { int s = 0; for (int i = 0; i < n; i = k + i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function minus(int n, int k) -> int { int s = 0; for (int i = n; i > 0; i = i - k) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function all_three(int lo, int n, int k) -> int { int s = 0; for (auto i = lo * 2; n >= i; i = i + k) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function dynamic(int lo, int n) -> int { int s = 0; for (var i = lo; i != n; i = i + 1) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function floats(int n) -> int { int c = 0; for (float x = 0; x < n; x += 1) { if (BOX.vals.size() < 0) { c = 100; } c += 1; } return c; }
				function float_auto(int n) -> int { int c = 0; for (auto x = 0.5; x < n; x += 1) { if (BOX.vals.size() < 0) { c = 100; } c += 1; } return c; }
				function expression_bound(int n) -> int { int s = 0; for (int i = 0; i < n - 1; ++i) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function wrong_way(int n) -> int { int s = 0; for (int i = 0; i < n; i = 1 - i + 2) { if (BOX.vals.size() < 0) { s = 100; } s += i; if (s > 50) { break; } } return s; }
				function times(int n) -> int { int s = 0; for (int i = 1; i < n; i = i * 2) { if (BOX.vals.size() < 0) { s = 100; } s += i; } return s; }
				function aliased(int n) -> int { int x = 0; int t = 0; for (int& i = x; i < n; i = i + 1) { if (BOX.vals.size() < 0) { t = 100; } t += x; } return t * 100 + x; }
				function aliased_auto(int n) -> int { int x = 0; int t = 0; for (auto& i = x; i < n; i = i + 1) { if (BOX.vals.size() < 0) { t = 100; } t += x; } return t * 100 + x; }
			)";
			const std::string calls = "to_string(named(2, 7)) + \",\" + to_string(computed(1, 7)) + \",\" + to_string(negative(3)) + \",\" + to_string(global_start(7)) + \",\" + to_string(mirrored(6)) + \",\" + "
			                          "to_string(mirrored_down(5)) + \",\" + to_string(literal_left(8)) + \",\" + to_string(plus_one(6)) + \",\" + to_string(plus_two(9)) + \",\" + to_string(commuted(10, 3)) + \",\" + "
			                          "to_string(minus(10, 4)) + \",\" + to_string(all_three(1, 11, 3)) + \",\" + to_string(dynamic(3, 8)) + \",\" + to_string(floats(4)) + \",\" + to_string(float_auto(4)) + \",\" + "
			                          "to_string(expression_bound(6)) + \",\" + to_string(wrong_way(40)) + \",\" + to_string(times(40)) + \",\" + to_string(aliased(4)) + \",\" + to_string(aliased_auto(4));";
			agree_everywhere(defs + calls, "20,20,-3,20,15,35,30,15,20,18,18,26,25,4,4,10,51,63,604,604", "every spelling");
		});
		test("a_counted_loops_step_overflow_is_the_written_operators", [this]() {
			const std::string defs = R"(
				class Box { array<int> vals; }
				Box BOX;
				int HITS = 0;
				int pre(int n) { int s = 0; for (int i = 9223372036854775805; s < n; ++i) { s += 1; HITS += 1; } return s; }
				int counted_pre() { int s = 0; for (int i = 9223372036854775805; i > 0; ++i) { s += 1; HITS += 1; } return s; }
				int counted_post() { int s = 0; for (int i = 9223372036854775805; i > 0; i++) { s += 1; HITS += 1; } return s; }
				int counted_compound(int k) { int s = 0; for (int i = 9223372036854775800; i > 0; i += k) { s += 1; HITS += 1; } return s; }
				int counted_plain(int k) { int s = 0; for (int i = 9223372036854775800; i > 0; i = i + k) { s += 1; HITS += 1; } return s; }
				int counted_commuted(int k) { int s = 0; for (int i = 9223372036854775800; i > 0; i = k + i) { s += 1; HITS += 1; } return s; }
				int down_pre() { int s = 0; for (int i = -9223372036854775806; i < 0; --i) { s += 1; HITS += 1; } return s; }
				int down_compound(int k) { int s = 0; for (int i = -9223372036854775800; i < 0; i -= k) { s += 1; HITS += 1; } return s; }
				int down_plain(int k) { int s = 0; for (int i = -9223372036854775800; i < 0; i = i - k) { s += 1; HITS += 1; } return s; }
				int general_tier(int k) { int s = 0; for (int i = 9223372036854775800; i > 0; i = i + k) { if (BOX.vals.size() < 0) { s = 100; } s += 1; HITS += 1; } return s; }
				function probe(int which) -> string {
					string out = "";
					try {
						out = to_string(which == 0 ? counted_pre() : which == 1 ? counted_post() : which == 2 ? counted_compound(3) : which == 3 ? counted_plain(3) : which == 4 ? counted_commuted(3)
						              : which == 5 ? down_pre() : which == 6 ? down_compound(5) : which == 7 ? down_plain(5) : general_tier(4));
					} catch (err) { out = "throw:" + err; }
					return out + "|" + to_string(HITS);
				}
			)";
			struct row { const char* call; const char* expected; };
			const row rows[] = {
				{"probe(0);", "throw:Integer overflow in '++'|3"}, {"probe(1);", "throw:Integer overflow in '++'|3"}, {"probe(2);", "throw:Integer overflow in '+='|3"},
				{"probe(3);", "throw:Integer overflow in '+'|3"}, {"probe(4);", "throw:Integer overflow in '+'|3"}, {"probe(5);", "throw:Integer overflow in '--'|3"},
				{"probe(6);", "throw:Integer overflow in '-='|2"}, {"probe(7);", "throw:Integer overflow in '-'|2"}, {"probe(8);", "throw:Integer overflow in '+'|2"},
			};
			for (const row& r : rows) { same_everywhere(defs + r.call, r.expected, r.call); }
		});
		test("a_widened_counted_loop_keeps_continue_break_and_the_variables_own_writes", [this]() {
			const std::string defs = R"(
				function skips(int lo, int n) -> int { int s = 0; for (int i = lo; n > i; i = i + 1) { if (i % 3 == 0) { continue; } s += i; } return s; }
				function leaves(int lo, int n) -> int { int s = 0; for (int i = lo + 1; n > i; i = i + 2) { if (i > 9) { break; } s += i; } return s; }
				function writes(int lo, int n) -> int { int s = 0; for (int i = lo; n > i; i = i + 1) { if (i == 4) { i = 7; } s += i; } return s; }
				function bound_moves(int lo, int n) -> int { int s = 0; for (int i = lo; n > i; i = i + 1) { if (i == 3) { n = n - 2; } s += i; } return s; }
				function step_moves(int lo, int n) -> int { int s = 0; int k = 1; for (int i = lo; n > i; i = i + k) { if (i == 3) { k = 4; } s += i; } return s; }
				function turns_float(int lo) -> int { var n = 10; int c = 0; for (int i = lo; n > i; i = i + 1) { if (i == 3) { n = 5.5; } c += 1; } return c; }
				function nested(int lo, int n) -> int { int s = 0; for (int y = lo; n > y; y = y + 1) { for (int x = y; n > x; x = x + 2) { s += x * y; } } return s; }
				coroutine yields(int lo, int n) -> int { for (int i = lo; n > i; i = i + 2) { yield i * 10; } }
				function drained(int lo, int n) -> int { int s = 0; for (auto v : yields(lo, n)) { s += v; } return s; }
				function captured(int lo, int n) -> int { int s = 0; array<var> fs = []; for (int i = lo; n > i; i = i + 1) { fs.push([&]() { return i; }); } for (auto f : fs) { s = s * 10 + f(); } return s; }
			)";
			struct row { const char* call; const char* expected; };
			const row rows[] = {
				{"to_string(skips(1, 11)) + \",\" + to_string(leaves(0, 20)) + \",\" + to_string(writes(1, 10)) + \",\" + to_string(bound_moves(0, 9)) + \",\" + to_string(step_moves(0, 14));", "37,25,30,21,24"},
				{"to_string(turns_float(0)) + \",\" + to_string(nested(1, 6));", "6,86"},
				{"to_string(drained(1, 8));", "160"},
				{"to_string(captured(1, 4));", "123"},
			};
			for (const row& r : rows) { agree_everywhere(defs + r.call, r.expected, r.call); }
		});
		test("a_region_passes_a_counted_loops_head_and_leaves_the_loop_its_state", [this]() {
			// a straight span runs through a counted loop's head where the loop's body starts no region of its own, as it runs through a
			// compare-headed loop's: the region then ends inside the loop (an element copy, a continue onto the back edge, a return), and
			// the general form's back edge finds the counted state the region's exit pushed; a head that fails leaves past the loop's pop
			const std::string defs = R"(
				class TileDef { int res = 0; int station = 0; }
				array<TileDef> TILES = [];
				for (int i = 0; i < 4; i++) { TileDef t; t.res = i; t.station = 3 - i; TILES.push(t); }
				array<int> GRID = []; for (int i = 0; i < 64 * 64; i++) { GRID.push(i % 4); }
				int iabs(int v) { return v < 0 ? -v : v; }
				function scan(int cx, int cy, int maxr, int want) -> int {
					int hits = 0;
					for (int r = 1; r <= maxr; ++r) {
						for (int dy = -r; dy <= r; ++dy) {
							for (int dx = -r; dx <= r; ++dx) {
								if (iabs(dx) != r && iabs(dy) != r) { continue; }
								int x = cx + dx;
								int y = cy + dy;
								if (x < 0 || y < 0 || x >= 64 || y >= 64) { continue; }
								TileDef td = TILES[GRID[y * 64 + x]];
								if (td.res == want) { hits += 1; if (hits > 40) { return hits * 1000 + r; } }
							}
						}
					}
					return hits;
				}
				function strips(int n, int w) -> int {
					int acc = 0;
					for (int row = 0; row < n; ++row) {
						int lo = row * 3;
						int hi = lo + w - row;
						int a = lo + 1; int b = a * 2; int c = b - lo; int d = c + a; int e = d ^ b; int f = e & 255; int g = f + c; int h = g - a;
						int p = h + lo; int q = p * 3; int s = q - hi; int t = s & 1023; int u = t + a; int v = u ^ c; int z = v + d;
						for (int k = lo; k < hi; ++k) {
							int m = (k + z) & 4095;
							TileDef td = TILES[GRID[m]];
							acc += td.res + h;
						}
					}
					return acc;
				}
			)";
			struct row { const char* call; const char* expected; };
			const row rows[] = {
				{"to_string(scan(20, 20, 3, 2)) + \",\" + to_string(scan(0, 0, 4, 1)) + \",\" + to_string(scan(20, 20, 0, 2)) + \",\" + to_string(scan(30, 30, 12, 3));", "14,5,0,41007"},
				{"to_string(strips(9, 5)) + \",\" + to_string(strips(3, 0)) + \",\" + to_string(strips(0, 4)) + \",\" + to_string(strips(2, 40));", "55,0,0,275"},
			};
			for (const row& r : rows) { agree_everywhere(defs + r.call, r.expected, r.call); }
			// the same behind a straight run of locals, and with a loop that makes no pass
			agree_everywhere(R"(
				function sums(int n, int seed) -> int {
					int a = seed + 1; int b = a * 2; int c = b - seed; int d = c + a; int e = d ^ b; int f = e & 255; int g = f + c; int h = g - a;
					int p = h + seed; int q = p * 3; int s = q - n; int t = s & 1023; int u = t + a; int v = u ^ c; int z = v + d; int y = z - e;
					int total = y;
					for (int i = 0; i < n; ++i) { total += (i ^ z) & 7; }
					return total;
				}
				to_string(sums(40, 3)) + "," + to_string(sums(0, 3));)", "1154,30", "sums");
		});
		test("an_arm_that_bails_inside_a_counted_loop_leaves_past_the_loops_pop", [this]() {
			// a block whose arm bails inside an inner counted loop goes on at that loop's exit, past its pop, as it goes on past a compare-headed
			// loop: the loop around a graft whose nest holds a kept call keeps its block whichever way the nest's loops are written
			const std::string defs = R"(
				array<int> heat = [];
				for (int i = 0; i < 4096; ++i) { heat.push(0); }
				int mix32(int a, int b) { return ((a * 31) ^ (b + 7)) & 0xFFFF; }
				void fire_step(int w, int rows, int tick) {
					for (int r = rows - 2; r < rows; ++r) {
						for (int x = 0; x < w; ++x) {
							int n = (mix32(mix32(tick, x), 17 + r) >> 9) & 255;
							heat[r * w + x] = n < 90 ? 60 : 255;
						}
					}
				}
				function run(int steps, int w, int rows) -> int {
					for (int s = 0; s < steps; ++s) { fire_step(w, rows + 2, s); }
					int sum = 0;
					for (int i = 0; i < 4096; ++i) { sum += heat[i] * (1 + (i & 3)); }
					return sum;
				}
			)";
			struct row { const char* call; const char* expected; };
			const row rows[] = {
				{"to_string(run(5, 64, 30));", "19200"}, {"to_string(run(3, 0, 30));", "0"}, {"to_string(run(0, 64, 30));", "0"}, {"to_string(run(2, 8, 1)) + \",\" + to_string(run(1, 1, 2));", "2400,2820"},
			};
			for (const row& r : rows) { agree_everywhere(defs + r.call, r.expected, r.call); }
		});
		test("a_var_loop_variable_that_starts_as_an_enums_value_in_blocks_and_regions", [this]() {
			// the enum on its first pass and a plain int from its second whichever form the compiler gives the loop: a block with a compare
			// head, a counted block, an outer block that holds the loop's head, a straight region's span; a body that gives the variable an
			// enum's value; a declaration of the enum's type takes the value on the first pass and raises from the second. No block entry takes
			// a var holding an enum's value today, so the general forms answer
			const std::string prelude = R"(
				enum Bits { none = 0, a = 1, b = 2, c = 4 }
				string kind(var v) { string decl = "int"; try { Bits r = v; decl = "Bits"; } catch (e) { decl = "int"; } return reflect::type_of(v) + "/" + decl + "/" + to_string(v); }
				class TileDef { int res = 0; int station = 0; }
				array<TileDef> TILES = [];
				for (int i = 0; i < 4; i++) { TileDef t; t.res = i; t.station = 3 - i; TILES.push(t); }
				array<int> GRID = []; for (int i = 0; i < 64 * 64; i++) { GRID.push(i % 4); }
				int iabs(int v) { return v < 0 ? -v : v; }
				var FIRST = 0; var LATER = 0; int SEEN = 0; int PASSES = 0;
			)";
			struct row { const char* what; const char* script; const char* expected; };
			const row rows[] = {
				{"a compare-headed block", R"(
				string run(int n) {
					var first = 0; var later = 0; int passes = 0; int s = 0; int t = 1; int u = 2;
					for (var d = Bits.a; d <= Bits.c; ++d) {
						s += n; t = s * 3; u = t - s; s = (u + t) & 1023; t ^= 7; u += t;
						if (passes == 0) { first = d; } else { later = d; }
						passes += 1;
					}
					return kind(first) + " " + kind(later) + " " + to_string(passes) + " " + to_string(s + t + u);
				}
				run(3);)", "Bits/Bits/a int/int/4 4 4034"},
				{"a counted block", R"(
				string run(int n) {
					var first = 0; var later = 0; int passes = 0; int s = 0; int t = 1; int u = 2;
					var hi = Bits.c;
					for (var d = Bits.a; d <= hi; ++d) {
						s += n; t = s * 3; u = t - s; s = (u + t) & 1023; t ^= 7; u += t;
						if (passes == 0) { first = d; } else { later = d; }
						passes += 1;
					}
					return kind(first) + " " + kind(later) + " " + to_string(passes) + " " + to_string(s + t + u);
				}
				run(3);)", "Bits/Bits/a int/int/4 4 4034"},
				{"an outer block holding the loop's head", R"(
				function run(int n, int w) -> int {
					int acc = 0;
					var start = Bits.a; var top = Bits.c;
					for (int row = 0; row < n; ++row) {
						int lo = row * 3;
						int hi = lo + w - row;
						int a = lo + 1; int b = a * 2; int c = b - lo; int d = c + a; int e = d ^ b; int f = e & 255; int g = f + c; int h = g - a;
						int p = h + lo; int q = p * 3; int s = q - hi; int t = s & 1023; int u = t + a; int v = u ^ c; int z = v + d;
						for (var k = start; k <= top; ++k) {
							int m = (k + z) & 4095;
							TileDef td = TILES[GRID[m]];
							acc += td.res + h;
							if (SEEN == 0) { FIRST = k; } else { LATER = k; }
							SEEN += 1;
						}
					}
					return acc;
				}
				int r = run(3, 5); kind(FIRST) + " " + kind(LATER) + " " + to_string(SEEN) + " " + to_string(r);)", "Bits/Bits/a int/int/4 12 42"},
				{"a straight region's span", R"(
				function scan(int cx, int cy, int maxr, int want) -> int {
					int hits = 0;
					var from = Bits.a;
					for (int r = 1; r <= maxr; ++r) {
						for (int dy = -r; dy <= r; ++dy) {
							for (var dx = from; dx <= r; ++dx) {
								if (iabs(dx) != r && iabs(dy) != r) { continue; }
								int x = cx + dx;
								int y = cy + dy;
								if (x < 0 || y < 0 || x >= 64 || y >= 64) { continue; }
								TileDef td = TILES[GRID[y * 64 + x]];
								if (SEEN == 0) { FIRST = dx; } else { LATER = dx; }
								SEEN += 1;
								if (td.res == want) { hits += 1; if (hits > 40) { return hits * 1000 + r; } }
							}
						}
					}
					return hits;
				}
				int r = scan(20, 20, 3, 2); kind(FIRST) + " " + kind(LATER) + " " + to_string(SEEN) + " " + to_string(r);)", "Bits/Bits/a int/int/3 21 7"},
				{"a body that gives the variable an enum's value", R"(
				string run(int n) {
					var v = Bits.b; var seen = 0; var after = 0; int s = 0; int t = 1;
					for (var i = 0; i < n; ++i) {
						s += i; t = s * 3; s = (t + s) & 1023; t ^= 5;
						if (i == 1) { i = v; seen = i; }
						after = i;
					}
					return kind(seen) + " " + kind(after) + " " + to_string(s + t);
				}
				run(8);)", "Bits/Bits/b int/int/7 772"},
				{"a declaration of the enum's type in a compare-headed loop", R"(
				int run(int n) {
					int s = 0; int t = 1; int u = 2;
					for (var d = Bits.a; d <= Bits.c; ++d) {
						s += n; t = s * 3; u = t - s; s = (u + t) & 1023; t ^= 7; u += t;
						Bits r = d;
						PASSES += 1;
					}
					return s + t + u;
				}
				string attempt() { try { run(3); return "no raise " + to_string(PASSES); } catch (e) { return to_string(PASSES) + " " + e; } }
				attempt();)", "1 Cannot initialize 'r' (declared Bits) with int"},
				{"a declaration of the enum's type in a counted loop", R"(
				int run(int n) {
					int s = 0; int t = 1; int u = 2;
					var hi = Bits.c;
					for (var d = Bits.a; d <= hi; ++d) {
						s += n; t = s * 3; u = t - s; s = (u + t) & 1023; t ^= 7; u += t;
						Bits r = d;
						PASSES += 1;
					}
					return s + t + u;
				}
				string attempt() { try { run(3); return "no raise " + to_string(PASSES); } catch (e) { return to_string(PASSES) + " " + e; } }
				attempt();)", "1 Cannot initialize 'r' (declared Bits) with int"},
			};
			for (const row& r : rows) { agree_everywhere(prelude + r.script, r.expected, r.what); }
		});
	}
};

}

using loop_bound_tests = jai::foundry::tests::loop_bound_tests;
FOUNDRY_REGISTER(loop_bound_tests)
