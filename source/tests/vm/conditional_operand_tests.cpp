// A compound assignment whose value is a conditional expression (`t += s < lo ? lo : (s > hi ? hi : s);`, every clamp): the
// condition's jumps and each arm's value moved into one compiler temp that the compound reads, so a loop holding the statement
// closes as a block. The arm not taken is never evaluated, the compare is the general form's (a NaN, an int against a float), the
// compound keeps its conversions and its error texts. Every case holds the interpreter, the vm, the vm without proofs and the
// vm-reference backend to one result, and the vm again under the miss lever where the build has it.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class conditional_operand_tests : public suite {
public:
	conditional_operand_tests() : suite("Conditional Operands") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	static std::string run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// every backend gives the interpreter's result, which is `expected` where one is stated
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		check(reference.rfind("throw:", 0) != 0, a_what + ": the script runs (" + reference + ")");
		check_answer(a_expected, reference, a_what + " (interpreter)");
		check_eq(reference, run(backend::vm, a_script), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	void forge_tests() override {
		test("a_clamp_added_in_a_loop_runs_in_the_block", [this]() {
			same_everywhere(R"JAI(
function march(int n) -> float {
	float t = 0.0;
	float seen = 0.0;
	for (int i = 0; i < n; ++i) {
		float stride = i * i * 0.004;
		t += stride < 0.35 ? 0.35 : (stride > 1.0 ? 1.0 : stride);
		seen += stride;
	}
	return t + seen * 0.001;
}
function steps(int n) -> int {
	int k = 0;
	for (int i = 0; i < n; ++i) { k += i < 5 ? 1 : i < 12 ? 2 : 3; k -= (i & 1) == 0 ? 0 : 1; k *= i == 7 ? 2 : 1; }
	return k;
}
to_string(march(40)) + " " + to_string(steps(20));)JAI", "", "a clamp and a ladder");
		});

		test("the_compare_is_the_general_forms", [this]() {
			// a NaN compares false on both sides and takes the last arm; an int against a float compares as the float; an int arm
			// beside a float one is the float
			same_everywhere(R"JAI(
function count(array<float>& xs) -> int { int n = 0; for (int i = 0; i < xs.size(); ++i) { float x = xs[i]; n += x < 1.0 ? 1 : (x > 2.0 ? 2 : 4); } return n; }
function mixed(int n) -> string {
	float f = 0.0; var v = 0; int k = 0;
	for (int i = 0; i < n; ++i) { f += i < 2.5 ? 1 : 0.25; v += i % 3 == 0 ? 1 : 0.5; k += i * 1.0 >= 4 ? 10 : 1; }
	return to_string(f) + " " + to_string(v) + " " + to_string(k);
}
array<float> xs = [0.5, 1.5, 2.5, math::sqrt(-1.0), -0.0, 1.0, 2.0];
to_string(count(xs)) + " " + mixed(9);)JAI", "", "a NaN, an int against a float, mixed arms");
		});

		test("the_arm_not_taken_is_never_evaluated", [this]() {
			same_everywhere(R"JAI(
function safe(array<int>& num, array<int>& den) -> int { int s = 0; for (int i = 0; i < num.size(); ++i) { int n = num[i]; int d = den[i]; s += d != 0 ? n / d : -1; s += d == 0 ? 0 : n % d; } return s; }
array<int> num = [10, 7, 9, 100, 5];
array<int> den = [2, 0, 3, 0, 5];
safe(num, den);)JAI", "7", "a division only where the divisor is not zero");
			same_everywhere(R"JAI(
function unsafe(array<int>& num, array<int>& den) -> string {
	int s = 0; int i = 0;
	try { for (i = 0; i < num.size(); ++i) { int n = num[i]; int d = den[i]; s += n > 50 ? n / d : 1; } } catch (err) { return to_string(s) + " at " + to_string(i) + ": " + to_string(err); }
	return to_string(s);
}
array<int> num = [10, 7, 9, 100, 5];
array<int> den = [2, 0, 3, 0, 5];
unsafe(num, den);)JAI", "", "the taken arm's error at its own iteration");
		});

		test("every_compound_operator_and_target_takes_it", [this]() {
			same_everywhere(R"JAI(
function ops(int n) -> string {
	int a = 1; int b = 1000; int c = 3; int d = 1 << 20; int e = 0; int f = 255; int g = 0; int h = 1; int m = 97;
	for (int i = 0; i < n; ++i) {
		a += i < 4 ? 2 : 3; b -= i < 4 ? 5 : 7; c *= i == 3 ? 2 : 1; d /= i == 5 ? 4 : 1; m %= i == 2 ? 50 : 1000;
		e |= (i & 1) == 0 ? 1 << i : 0; f &= i == 6 ? 15 : 255; g ^= i < 3 ? 5 : 9; h <<= i < 2 ? 1 : 0; d >>= i == 7 ? 2 : 0;
	}
	return to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(d) + " " + to_string(e) + " " + to_string(f) + " " + to_string(g) + " " + to_string(h) + " " + to_string(m);
}
ops(9);)JAI", "", "every compound operator");
			same_everywhere(R"JAI(
int G = 0;
namespace tune { int level = 1; }
class Meter {
public:
	int total = 0;
	static int made = 0;
	int feed(int n) { for (int i = 0; i < n; ++i) { total += i < 3 ? 10 : 1; made += i == 0 ? 1 : 0; } return total; }
}
function through(int& r, int n) -> void { for (int i = 0; i < n; ++i) { r += i < 2 ? 100 : 1; } }
function by_value(int p, int n) -> int { for (int i = 0; i < n; ++i) { p += i < 2 ? 100 : 1; } return p; }
function globals(int n) -> void { for (int i = 0; i < n; ++i) { G += i < 5 ? 2 : 3; tune::level += i == 1 ? 5 : 0; } }
function captured(int n) -> int { int acc = 0; auto step = [&acc](int i) { acc += i < 3 ? 7 : 1; }; for (int i = 0; i < n; ++i) { step(i); } return acc; }
function straight(int x) -> int { int k = 1; k += x > 3 ? 10 : 20; k *= x > 3 ? 2 : 3; return k; }
function named(int n) -> int { int x = 1; for (int i = 0; i < n; ++i) { x += x > 20 ? 1 : x; x -= i == x ? x : 0; } return x; }
Meter m = Meter();
int local = 5;
through(local, 6);
globals(8);
to_string(m.feed(6)) + " " + to_string(m.feed(2)) + " " + to_string(Meter::made) + " " + to_string(local) + " " + to_string(by_value(5, 6)) + " " + to_string(G) + " " + to_string(tune::level) +
	" " + to_string(captured(6)) + " " + to_string(straight(5)) + " " + to_string(straight(1)) + " " + to_string(named(12));)JAI", "", "a field, a static, a reference, a parameter, a global, a namespace variable, a capture, no loop, the target in an arm");
		});

		test("strings_and_objects_as_arms", [this]() {
			same_everywhere(R"JAI(
function word(int n) -> string { string s = ""; string a = "ab"; string b = "c"; for (int i = 0; i < n; ++i) { s += i % 3 == 0 ? a : (i % 3 == 1 ? b : "-"); s += i == 4 ? "!" : ""; } return s + a + b; }
word(8);)JAI", "abc-abc!-abcabc", "text arms appended");
			same_everywhere(R"JAI(
int COPIES = 0; int DEAD = 0;
class Vec {
public:
	int x = 0;
	Vec() {}
	Vec(int x_) { x = x_; }
	Vec(const Vec& o) { x = o.x; COPIES += 1; }
	~Vec() { DEAD += 1; }
	Vec& operator+=(const Vec& o) { x += o.x; return this; }
}
function sum(int n) -> string {
	Vec total = Vec(0); Vec one = Vec(1); Vec ten = Vec(10);
	for (int i = 0; i < n; ++i) { total += i < 3 ? one : ten; }
	return to_string(total.x) + " copies " + to_string(COPIES) + " dead " + to_string(DEAD);
}
sum(6);)JAI", "", "instances as arms of an operator+=");
		});

		test("an_element_read_is_an_arm", [this]() {
			// the read runs only in its arm: an index past the end or below zero in the arm not taken raises nothing and misses nothing
			same_everywhere(R"JAI(
function mix(array<int>& ga, array<int>& gb, array<int>& gm, int off) -> int {
	int idx = 0;
	for (int y = 0; y < 4; ++y) {
		for (int x = 0; x < 4; ++x) {
			int src = (x + y) % 3 == 0 ? -1 : y * 4 + x;
			gm[idx] = src >= 0 ? ga[src] : gb[idx] + off;
			++idx;
		}
	}
	int s = 0;
	for (int i = 0; i < 16; ++i) { s = s * 3 + gm[i]; s &= 1048575; }
	return s;
}
function tail(array<float>& a, int n) -> float { float s = 0.0; for (int i = 0; i < n; ++i) { s += i < a.size() ? a[i] : 0.5; s -= i >= 2 ? a[i - 2] : a[i]; } return s; }
function words(array<string>& names, int n) -> string { string s = ""; for (int i = 0; i < n; ++i) { s += i < names.size() ? names[i] : "-"; } return s; }
array<int> ga = []; array<int> gb = []; array<int> gm = [];
for (int i = 0; i < 16; ++i) { ga.push(i * 5 + 1); gb.push(100 + i); gm.push(0); }
array<float> fs = [1.5, 2.5, 4.0, 8.0];
array<string> names = ["ab", "c", "def"];
to_string(mix(ga, gb, gm, 7)) + " " + to_string(tail(fs, 4)) + " " + to_string(tail(fs, 4) == tail(fs, 4)) + " " + words(names, 5);)JAI", "", "element reads as arms");
			same_everywhere(R"JAI(
function past(array<int>& a, int n) -> string {
	int s = 0; int i = 0;
	try { for (i = 0; i < n; ++i) { s += i % 2 == 0 ? a[i] : 1; } } catch (err) { return to_string(s) + " at " + to_string(i) + ": " + to_string(err); }
	return to_string(s);
}
function loose(var& t, int n) -> string { var s = 0; for (int i = 0; i < n; ++i) { s += i < 2 ? t[i] : t[0]; } return to_string(s); }
function nested(array<array<int>>& rows, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { s += i < 2 ? rows[i][1] : rows[0][i & 1]; } return s; }
function keyed(map<string, int>& m, array<string>& keys) -> int { int s = 0; for (int i = 0; i < keys.size(); ++i) { s += m.has(keys[i]) ? m[keys[i]] : -1; } return s; }
array<int> a = [1, 2, 3, 4];
var t = [1, 2.5, 3];
array<array<int>> rows = [[1, 2], [3, 4]];
map<string, int> m = {"a": 10, "b": 20};
array<string> keys = ["a", "x", "b"];
past(a, 8) + " | " + loose(t, 4) + " | " + to_string(nested(rows, 5)) + " | " + to_string(keyed(m, keys));)JAI", "", "the taken arm's range error, an untyped table, a table of rows, a map");
		});

		test("the_compound_keeps_its_refusals", [this]() {
			same_everywhere(R"JAI(
function narrow(int n) -> string {
	int k = 0; int i = 0; var half = 0.5;
	try { for (i = 0; i < n; ++i) { k += i < 3 ? 1 : half; } } catch (err) { return to_string(k) + " at " + to_string(i) + ": " + to_string(err); }
	return to_string(k);
}
narrow(6);)JAI", "", "a float arm into an int target");
			same_everywhere(R"JAI(
function over(int n) -> string {
	int k = 9223372036854775800; int i = 0;
	try { for (i = 0; i < n; ++i) { k += i < 3 ? 1 : 100; } } catch (err) { return to_string(k) + " at " + to_string(i) + ": " + to_string(err); }
	return to_string(k);
}
over(6);)JAI", "", "an overflow at the compound");
		});
	}
};

}

using conditional_operand_tests = jai::foundry::tests::conditional_operand_tests;
FOUNDRY_REGISTER(conditional_operand_tests)
