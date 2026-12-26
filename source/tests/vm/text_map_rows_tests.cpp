// `m.get(k, d)` landed in a compiler temp and the statement store `m[k] = v` on a map the compiler knows holds int, float or bool values
// under string keys (a proven container, or a frame slot declared one: a reference parameter's referent included) and a key the checker
// typed a string run as one row each (vm_backend::text_map_get_row, text_map_store_row): the map, the key and the value read in place, one
// probe through the map's lane memo. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again
// with a row declined every nth time where the build carries the lever, and asks the vm's counters how many gets and stores the rows took.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class text_map_rows_tests : public suite {
public:
	text_map_rows_tests() : suite("Text Map Rows") {}

	enum class which { interp, vm, vm_reference };

	using sequence_fn = std::function<std::string(engine&)>;

	static std::string run(which w, const sequence_fn& body, bool proofs, uint32_t miss_every = 0) {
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

	void all(const sequence_fn& body, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			const std::string oracle = run(which::interp, body, proofs);
			check_eq(expected, oracle, tag + ": expected");
			check_eq(oracle, run(which::vm, body, proofs, 0), tag + ": vm");
			check_eq(oracle, run(which::vm_reference, body, proofs), tag + ": vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, body, proofs, every), tag + ": a row declined every " + std::to_string(every)); }
			}
		}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		all([script](engine& e) { return e.execute(script).to_string(); }, expected, label);
	}

	void forge_tests() override {
		test("a_counting_loop_takes_the_get_and_the_store_rows", [this]() {
			// a function over a reference parameter (the dict kernel), the program scope's own map (the text app), float and bool values,
			// a missing key's default, a literal key, a default of another kind and a non-literal default
			const std::string program = R"JAI(function count_into(map<string, int>& tab, array<string>& src) -> int {
	int best = 0;
	for (auto& s : src) {
		int c = tab.get(s, 0) + 1;
		tab[s] = c;
		if (c > best) { best = c; }
	}
	return best;
}
function weigh(const array<string>& words) -> string {
	map<string, float> f;
	map<string, bool> b;
	float start = 0.5;
	for (const string& w : words) {
		f[w] = f.get(w, start) + 1.25;
		b[w] = b.get(w, false) == false;
	}
	return to_string(f) + to_string(b);
}
array<string> words = ["x", "y", "x", "z", "x", "y"];
map<string, int> tab;
int best = count_into(tab, words);
map<string, int> counts;
for (const string& word : words) {
	counts[word] = counts.get(word, 0) + 1;
}
counts["lit"] = counts.get("lit", 40) + 2;
var none = counts.get("zz", "none") + "!";
to_string(best) + " " + to_string(tab) + " " + to_string(counts) + " " + weigh(words) + " " + none;)JAI";
			all(program,
				"3 {\"x\": 3, \"y\": 2, \"z\": 1} {\"lit\": 42, \"x\": 3, \"y\": 2, \"z\": 1} {\"x\": 4.25, \"y\": 3.0, \"z\": 1.75}{\"x\": true, \"y\": false, \"z\": true} none!",
				"counting");
		});

		test("other_maps_and_keys_take_the_general_forms", [this]() {
			// a string, int, var or enum value, an int key, a var map, a char or var key: no site offers a row, so none is tried
			const std::string program = R"JAI(enum Color { red, green, blue }
array<string> ws = ["x", "y", "x"];
map<string, Color> cm;
for (const string& w : ws) { cm[w] = cm.get(w, Color::red) == Color::red ? Color::green : Color::blue; }
map<string, var> vm2;
for (const string& w : ws) { vm2[w] = vm2.get(w, 0) + 1; }
var dm = {"x": 1};
for (const string& w : ws) { dm[w] = dm.get(w, 0) + 1; }
map<int, int> im;
array<int> ks = [3, 4, 3];
for (int k : ks) { im[k] = im.get(k, 0) + 1; }
map<string, string> sm;
for (const string& w : ws) { sm[w] = sm.get(w, "") + "+"; }
map<string, int> m;
char c = 'a';
m[c] = m.get(c, 0) + 1;
m[c] = m.get(c, 0) + 1;
string out = "";
var k = 5;
try { m[k] = m.get(k, 0) + 1; } catch (e) { out += "[" + e + "]"; }
to_string(cm) + to_string(vm2) + to_string(dm) + to_string(im) + to_string(sm) + to_string(m) + out;)JAI";
			all(program,
				"{\"x\": blue, \"y\": green}{\"x\": 2, \"y\": 1}{\"x\": 3, \"y\": 1}{3: 2, 4: 1}{\"x\": \"++\", \"y\": \"+\"}{\"a\": 2}[Cannot use 'int' as a key of type 'string']",
				"others");
		});

		test("a_declined_row_raises_the_general_texts", [this]() {
			// a key bound to an element the loop removed, a value the map converts or refuses, an enum's value stored as its int, a default
			// the inline get does not take, a map entry's value changed to another kind under a var view
			const std::string program = R"JAI(function main() -> string {
	string out = "";
	map<string, int> m;
	array<string> words = ["p", "q"];
	try { for (const string& w : words) { words.clear(); m[w] = m.get(w, 0) + 1; } } catch (e) { out += "[" + e + "]"; }
	array<string> ws = ["x", "y", "x"];
	try { for (const string& w : ws) { m[w] = m.get(w, 0) + 0.5; } } catch (e) { out += "[" + e + "]"; }
	map<string, float> f;
	for (const string& w : ws) { f[w] = f.get(w, 0) + 1; }
	enum Color { red, green, blue }
	map<string, int> ei;
	for (const string& w : ws) { ei[w] = Color::blue; }
	out += to_string(ei);
	for (const string& w : ws) { ei[w] = ei.get(w, 0) + 1; }
	array<int> xs = [1, 2];
	var got = m.get("none", xs) == xs;
	return out + to_string(m) + to_string(f) + to_string(ei) + to_string(got);
}
main();)JAI";
			all(program,
				"[Reference to a removed array element][Cannot assign 'float' to element of type 'int']{\"x\": 2, \"y\": 2}{}{\"x\": 2.0, \"y\": 1.0}{\"x\": 4, \"y\": 3}true",
				"declined");
		});

		test("entries_change_between_the_gets_and_the_stores", [this]() {
			// a copy of the map, an erase and a re-insert of the key, keys inserted while the map is iterated, the variable rebound to
			// another map, a get on one map and a store on another under the same key
			const std::string program = R"JAI(function main() -> string {
	array<string> src = ["a", "b", "a", "c", "a", "b"];
	map<string, int> t;
	for (auto& s : src) { t[s] = t.get(s, 0) + 1; }
	map<string, int> copy = t;
	for (auto& s : src) { copy[s] = t.get(s, 0) + 10; }
	for (auto& s : src) { t.erase(s); t[s] = t.get(s, 5) + 1; }
	map<string, int> grow = {"a": 1};
	for (auto& [k, v] : grow) { if (grow.size() < 4) { grow[k + "x"] = grow.get(k, 0) + 1; } }
	map<string, int> one = {"a": 100};
	map<string, int> two = {"a": 200};
	map<string, int> m = one;
	string seen = "";
	for (int i = 0; i < 4; ++i) {
		string key = "a";
		m[key] = m.get(key, 0) + 1;
		seen += to_string(m.get(key, 0)) + ",";
		if (i == 1) { m = two; }
		two[key] = one.get(key, 0) + i;
	}
	return to_string(t) + to_string(copy) + to_string(grow) + seen + to_string(one) + to_string(two) + to_string(m);
}
main();)JAI";
			all(program,
				"{\"a\": 6, \"b\": 6, \"c\": 6}{\"a\": 13, \"b\": 12, \"c\": 11}{\"a\": 1, \"ax\": 2, \"axx\": 3, \"axxx\": 4}101,102,101,102,{\"a\": 100}{\"a\": 103}{\"a\": 102}",
				"changes");
		});

		test("a_parallel_body_reads_the_map_through_the_row", [this]() {
			const std::string program = R"JAI(function main() -> string {
	map<string, int> m = {"a": 1, "b": 2, "c": 3};
	array<string> keys = [];
	for (int i = 0; i < 64; ++i) { keys.push(i % 4 == 3 ? "zz" : (i % 4 == 0 ? "a" : (i % 4 == 1 ? "b" : "c"))); }
	array<int> out(64, 0);
	parallel_for (auto& k, auto& o : keys, out) { o = m.get(k, 10) + 1; }
	int s = 0;
	for (int v : out) { s += v; }
	return to_string(s) + " " + to_string(m);
}
main();)JAI";
			all(program, "320 {\"a\": 1, \"b\": 2, \"c\": 3}", "parallel");
		});

		test("a_memory_cap_raises_at_the_same_store", [this]() {
			auto sequence = [](engine& e) {
				e.execute(R"JAI(map<string, int> counts;
function fill() -> string { try { for (int i = 0; i < 100000; ++i) { string k = "k" + to_string(i); counts[k] = counts.get(k, 0) + 1; } return "full"; } catch (e) { return "" + e; } }
0;)JAI");
				e.memory_cap(400000);
				std::string out = e.execute("fill();").to_string();
				e.memory_cap(0);
				return out + " " + e.execute("to_string(counts.size());").to_string();
			};
			// the backends charge their own storage, so the vm's general store (proofs off: no row) is the vm's oracle
			check_true(run(which::interp, sequence, true).find("Script memory cap exceeded") != std::string::npos, "the interpreter raises the cap");
			const std::string general = run(which::vm, sequence, false);
			check_true(general.find("Script memory cap exceeded") != std::string::npos, "the general store raises the cap: " + general);
			check_eq(general, run(which::vm, sequence, true, 0), "the rows raise it at the same store");
			if (engine::miss_injection_available()) { check_eq(general, run(which::vm, sequence, true, 2), "a row declined every 2"); }
		});

		test("a_breakpoint_on_the_counts_line_stops_and_steps_as_before", [this]() {
			// the rewritten get keeps its statement's line: a breakpoint there stops once a word, and steps walk the same lines
			const std::string program =
				"function count(map<string, int>& counts, const array<string>& words) -> int {\n"
				"  int n = 0;\n"
				"  for (const string& word : words) {\n"
				"    counts[word] = counts.get(word, 0) + 1;\n"
				"    n += 1;\n"
				"  }\n"
				"  return n;\n"
				"}\n"
				"map<string, int> counts;\n"
				"array<string> words = [\"a\", \"b\", \"a\"];\n"
				"int n = count(counts, words);\n"
				"counts[\"top\"] = counts.get(\"top\", 7) + 1;\n"
				"to_string(n) + to_string(counts);\n";
			std::string seen[3];
			for (int w = 0; w < 3; ++w) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(w == 0 ? backend_type::interpreter : backend_type::vm);
				if (w == 2) { e->vm_reference_mode(true); }
				stdlib::register_all(*e);
				auto& dbg = e->debugger();
				std::string stops;
				int steps = 0;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += s.reason + ":" + std::to_string(s.line) + " ";
					if (s.reason == "breakpoint" || (s.reason == "step" && ++steps % 3 != 0)) { dbg.step_over(); } else { dbg.resume(); }
				});
				dbg.set_breakpoints("<script>", {4, 12});
				dbg.set_enabled(true);
				std::string value;
				try { value = e->execute(program).to_string(); } catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				seen[w] = value + " | " + stops;
			}
			check_true(seen[0].find("breakpoint:4") != std::string::npos && seen[0].find(":12") != std::string::npos, "the interpreter stops on both lines: " + seen[0]);
			check_eq(seen[0], seen[1], "the vm stops and steps as the interpreter");
			check_eq(seen[0], seen[2], "the vm-reference stops and steps as the interpreter");
		});
	}
};

}

using text_map_rows_tests = jai::foundry::tests::text_map_rows_tests;
FOUNDRY_REGISTER(text_map_rows_tests)
