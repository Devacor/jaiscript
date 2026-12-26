// A range-for's ITER_NEXT takes the verdict its loop's JUMP_IF_FALSE tests in the same dispatch: the loop runs, ends, breaks, continues,
// raises and rebinds its variable exactly as the two instructions do one after the other. Every case holds the interpreter, the vm and
// the vm-reference backend to one stated text, and the vm again with a row declined every nth time where the build carries the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class iteration_branch_tests : public suite {
public:
	iteration_branch_tests() : suite("Iteration Branch") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("every_container_kind_iterates_and_ends", [this]() {
			// by value and by reference over arrays of handles, ints and strings, a map, a string's characters, an empty array, a call's
			// temporary array, with break and continue, in a function and at program scope
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } }
function walk() -> string {
	array<shared_ptr<C>> hs = [make_shared<C>(1), make_shared<C>(2), make_shared<C>(3)];
	array<int> xs = [4, 5, 6, 7];
	array<string> ss = ["a", "b"];
	map<string, int> m = {"k": 1, "j": 2};
	array<int> none = [];
	string out = "";
	for (auto& c : hs) { out += to_string(c.v); }
	for (shared_ptr<C> c : hs) { if (c.v == 2) { continue; } out += to_string(c.v * 10); }
	for (int x : xs) { if (x == 6) { break; } out += to_string(x); }
	for (auto& s : ss) { s += "!"; }
	for (string s : ss) { out += s; }
	for (auto& kv : m) { out += kv.first + to_string(kv.second); }
	for (char ch : "xyz") { out += ch; }
	for (int x : none) { out += "never"; }
	for (int x : [8, 9]) { out += to_string(x); }
	return out;
}
string top = "";
for (int x : [1, 2, 3]) { top += to_string(x); }
walk() + "|" + top;)JAI", "1231030" "45a!b!j2k1xyz89|123", "kinds");
		});

		test("the_body_changes_the_container_it_walks", [this]() {
			// the body shrinks, grows and replaces the array: the loop reads the live size each step, as the two instructions do
			all(R"JAI(function walk() -> string {
	array<int> xs = [1, 2, 3, 4, 5];
	string out = "";
	for (auto& x : xs) { out += to_string(x); if (x == 2) { xs.pop(); } }
	array<int> ys = [1, 2];
	int n = 0;
	for (int y : ys) { out += to_string(y); if (n < 3) { ys.push(y + 10); } ++n; }
	array<int> zs = [7, 8, 9];
	for (int z : zs) { out += to_string(z); zs = [0]; }
	return out;
}
walk();)JAI", "1234" "12111221" "789", "mutations");
		});

		test("a_raise_or_a_destructor_inside_the_loop_keeps_its_order", [this]() {
			// a throw from the body inside a try, a destructor run by the loop variable's rebinding, a nested loop's inner exit
			all(R"JAI(array<string> log = [];
class T { int v = 0; T(int a) { v = a; } ~T() { log.push("die" + to_string(v)); } }
function walk() -> string {
	array<shared_ptr<T>> ts = [make_shared<T>(1), make_shared<T>(2)];
	try {
		for (shared_ptr<T> t : ts) { log.push("at" + to_string(t.v)); if (t.v == 2) { throw "stop"; } }
	} catch (e) { log.push("caught " + e); }
	ts = [];
	for (int i : [1, 2]) { for (int j : [3, 4]) { if (j == 4) { break; } log.push(to_string(i) + to_string(j)); } }
	for (shared_ptr<T> t : [make_shared<T>(5), make_shared<T>(6)]) { log.push("walk" + to_string(t.v)); }
	string out = "";
	for (auto& x : log) { out += x + " "; }
	return out;
}
walk();)JAI", "at1 at2 caught stop die2 die1 13 23 walk5 walk6 die6 die5 ", "order");
		});

		test("a_step_answers_its_branch_for_every_variable_and_source", [this]() {
			// auto, char and var variables over a string's and a utf8 string's characters, a string the body replaces, a step whose bind
			// raises, a coroutine that throws on a resume and one that ends, a map's bindings by value (with a break), by reference and by
			// const reference, and an auto copy of an array's strings
			all(R"JAI(coroutine int gen(int n) {
	for (int i = 0; i < n; ++i) {
		if (i == 2) { throw "gen broke"; }
		yield i * 10;
	}
}
function walk() -> string {
	string out = "";
	string word = "abc";
	for (auto c : word) { out += c; out += "."; }
	for (char c : word) { if (c == 'b') { continue; } out += c; }
	for (var c : word) { out += reflect::type_of(c); }
	string shrinking = "wxyz";
	for (auto c : shrinking) { out += c; shrinking = shrinking.substr(0, shrinking.size() - 1); }
	utf8_string wide = "hello";
	for (auto c : wide) { out += to_string(c); }
	var loose = [1, "two", 3];
	try { for (int x : loose) { out += to_string(x); } } catch (e) { out += "[" + e + "]"; }
	try { for (int x : gen(5)) { out += to_string(x); } } catch (e) { out += "[" + e + "]"; }
	for (int x : gen(2)) { out += to_string(x); }
	map<string, int> m = {"b": 2, "a": 1, "c": 3};
	for (auto [k, v] : m) { if (k == "c") { break; } out += k + to_string(v); }
	for (auto& [k, v] : m) { v *= 10; }
	for (const auto& [k, v] : m) { out += to_string(v); }
	array<string> names = ["p", "q"];
	for (auto n : names) { n += "!"; out += n; }
	out += names[0];
	return out;
}
walk();)JAI", "a.b.c.accharcharcharwxyzhello1[Cannot initialize 'x' (declared int) with string]010[gen broke]010a1b2102030p!q!p", "verdicts");
		});
	}
};

}

using iteration_branch_tests = jai::foundry::tests::iteration_branch_tests;
FOUNDRY_REGISTER(iteration_branch_tests)
