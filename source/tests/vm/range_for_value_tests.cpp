// A range-for's value step: a by-reference map binding whose body the local proof shows reads its two names only, while nothing the body
// runs can write the map, gives the names the entry's key and value where the general step binds references (detail::range_for_binds_values),
// and a by-value variable over a typed array of a scalar or a string, or a by-value map binding of them, takes its copies by the same step.
// Every case holds the interpreter, the vm, the vm without proofs, the vm without the elisions, the vm-reference backend and the miss lever
// to one stated text; each program that could tell a value from the reference is written so that it would, and the vm's counters say which
// loops took values.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/vm/reg_chunk.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class range_for_value_tests : public suite {
public:
	range_for_value_tests() : suite("Range For Values") {}

	enum class which { interp, vm, vm_no_proofs, vm_reference, vm_no_alias, registers, general_form };   // general_form: the one whose value binds the counters count

	static std::shared_ptr<engine> make(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
		if (w == which::vm_no_alias) { e->local_alias(false); }
		if (w == which::registers) { detail::engine_access::register_vm(*e, true); }
		if (w == which::general_form) { detail::engine_access::register_vm(*e, false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0, cell_counters* counted = nullptr) {
		auto e = make(w);
		if (counted && w != which::registers) { detail::engine_access::register_vm(*e, false); }   // each form counts its own rows
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string result;
		try { result = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		if (counted) { check_eq(run(w, script, miss_every), result, "the counted run"); }
		if (counted) { *counted = detail::engine_access::cells_counters(*e); }
		return result;
	}

	enum class binds { none, values, copies };

	// binds: what the vm's steps give the program's loops (values: some by-reference binding takes the entry's values; copies: some by-value
	// loop takes the step's copies and no binding takes values)
	void all(const std::string& script, const std::string& expected, const std::string& label, binds b) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		cell_counters counted{};
		check_eq(oracle, run(which::vm, script, 0, &counted), label + ": vm");
		const std::string counts = " (values " + std::to_string(counted.range_for_value_binds) + ", copies " + std::to_string(counted.range_for_copy_binds) + ")";
		check(b == binds::values ? counted.range_for_value_binds > 0 : counted.range_for_value_binds == 0, label + ": value binds" + counts);
		if (b == binds::copies) { check(counted.range_for_copy_binds > 0, label + ": copy binds" + counts); }
		cell_counters registers{};
		check_eq(oracle, run(which::registers, script, 0, &registers), label + ": registers");
		check((registers.range_for_value_binds > 0) == (b == binds::values), label + ": registers' value binds " + std::to_string(registers.range_for_value_binds));
		if (b == binds::copies) { check(registers.range_for_copy_binds > 0, label + ": registers' copy binds"); }
		check_eq(oracle, run(which::vm_no_proofs, script), label + ": vm without proofs");
		cell_counters unaliased{};
		check_eq(oracle, run(which::vm_no_alias, script, 0, &unaliased), label + ": vm without the elisions");
		check(unaliased.range_for_value_binds == 0, label + ": without the elisions no binding takes values");
		cell_counters reference{};
		check_eq(oracle, run(which::vm_reference, script, 0, &reference), label + ": vm-reference");
		check(reference.range_for_value_binds == 0 && reference.range_for_copy_binds == 0, label + ": the vm-reference backend takes neither");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a step declined every " + std::to_string(every)); }
		}
	}

	// the program's function f as the general form lists it, from its source or from a .jaibite of it; the program's own result is not judged
	static std::string listing(const std::string& program, bool proofs, bool from_bite) {
		auto e = make(which::vm);
		e->type_proofs(proofs);
		try {
			if (from_bite) {
				jai::jaibite bite = e->jaibite_load_bytes(make(which::vm)->jaibite(program).save_bytes());
				e->execute(bite);
			} else {
				e->execute(program);
			}
		} catch (const std::exception&) {}
		const script_value named = e->execute("f");
		const auto* thunk = named.as_function().target<script_callable_thunk>();
		const auto* body = thunk && thunk->payload.fn ? static_cast<const vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		return body ? vm::disassemble(*body, detail::engine_access::get_symbolizer(*e)) : std::string();
	}

	// the slots a pass of the program's one outer loop ends, from its step to its back jump; -1: no such loop was listed
	static int pass_kills(const std::string& program, bool proofs = true, bool from_bite = false) {
		const std::string text = listing(program, proofs, from_bite);
		const size_t from = text.find("ITER_NEXT");
		const size_t to = text.rfind("JUMP ->", text.rfind("ITER_POP"));
		if (from == std::string::npos || to == std::string::npos || to < from) { return -1; }
		int result = 0;
		for (size_t at = text.find("KILL_SLOT", from); at < to; at = text.find("KILL_SLOT", at + 1)) { ++result; }
		return result;
	}

	static std::string spelled(std::string text, const std::string& spelling) {
		for (size_t at = text.find("REF"); at != std::string::npos; at = text.find("REF", at + spelling.size())) { text.replace(at, 3, spelling); }
		return text;
	}

	void forge_tests() override {
		test("every_spelling_of_a_read_only_map_binding_takes_values", [this]() {
			// auto& and const auto& bindings of string, int, float, char and bool keys and values over a map parameter, a local, a global
			// and a field of a parameter's object, in a function; the body's calls write only their own locals
			all(R"JAI(class Box { map<string, float> fs = {"p": 0.5, "q": 1.5}; }
map<int, string> NAMED = {3: "c", 1: "a"};
function len(const string& s) -> int { int n = s.size(); return n; }
function walk(map<string, int>& m, const map<string, int>& c, Box& box) -> string {
	string out = "";
	int s = 0;
	for (auto& [k, v] : m) { out += k + to_string(v); s += len(k) * v; }
	for (const auto& [k, v] : c) { s += v * 10; out += k; }
	for (auto& [k, v] : box.fs) { s += cast<int>(v * 2.0); out += k; }
	for (auto& [k, v] : NAMED) { out += v + to_string(k); }
	map<char, bool> flags = {'x': true, 'y': false};
	for (const auto& [k, v] : flags) { out += v ? k : '-'; }
	return out + "|" + to_string(s);
}
map<string, int> m = {"b": 2, "a": 1};
Box box;
walk(m, {"z": 4}, box);)JAI", "a1b2zpqa1c3x-|47", "map bindings", binds::values);
		});

		// the first pass binds a map binding's names at the step, the later ones re-aim them: what the body erases, inserts, captures, breaks at or
		// suspends in, a loop entered again, a key's destructor and the refused writes are the declarations' own
		test("the_first_pass_binds_both_names", [this]() {
			const std::string once =
				"1:3 (1 13)3:7 (1 7)1:24 (1 34)3:10 (1 10)\n"
				"4 4 Reference to a removed map entry 0 ~e4 \n"
				"2 3 x2 y3 \n"
				"1=6 2=3 erased ~k1 end 1 \n"
				"a1! b7! \n"
				"Cannot mutate 'k': map keys are read-only/Cannot mutate 'k': map keys are read-only {\"0\": 3, \"a\": \"1!\", \"b\": \"7!\"}\n"
				"ok/ok [[\"zz\", 3], [\"zz\", 3]]\n"
				"x2y3 1 145 3 113 {1: 44, 3: 10}\n";
			const std::string script = R"JAI(string log = "";
class K { int n = 0; K(int a) { n = a; } ~K() { log += `~k${n} `; } bool operator<(const K& o) { return n < o.n; } }
class E { int hp = 1; E(int a) { hp = a; } ~E() { log += `~e${hp} `; } }
string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return e.message; } }
string plain(map<int, int>& m) { string out = ""; for (int r = 0; r < 2; ++r) { for (auto& [k, v] : m) { v += k; out += `${k}:${v} `; for (auto& [k2, v2] : m) { v2 += 10; out += `(${k2} ${v})`; break; } } } return out; }
string gone(map<int, E>& m) { string out = ""; log = ""; for (auto& [k, e] : m) { out += `${k} `; m.erase(k); out += `${k} ` + tried([&]() { e.hp += 1; }); break; } return out + ` ${m.size()} ${log}`; }
string held(map<string, int>& m) { array<function<int()>> f; for (auto& [k, v] : m) { f.push([&v]() { v += 1; return v; }); } string out = ""; for (auto g : f) { out += `${g()} `; } for (auto& [k, v] : m) { out += `${k}${v} `; } return out; }
string keys() { map<K, int> m; m[K(2)] = 1; m[K(1)] = 5; log = ""; string out = ""; for (auto& [k, v] : m) { v += k.n; out += `${k.n}=${v} `; if (k.n == 1) { m.erase(k); log += "erased "; } } log += "end "; out += log; log = ""; return out + `${m.size()} `; }
string grows(var& m) { string out = ""; for (auto& [k, v] : m) { if (k == "a") { m["b"] = 7; m["0"] = 8; } v = `${v}!`; out += `${k}${v} `; } return out; }
string untyped(var& u) { return tried([&]() { for (auto& [k, v] : u) { k = "z"; } }) + "/" + tried([&]() { for (auto& [k, v] : u) { v = 3; k += "z"; } }) + ` ${u}`; }
void walked(const map<string, int>& m, string& out) { for (auto& [k, v] : m) { out += k; out += to_string(v); } }
coroutine int stepped(map<int, int> m) { for (auto& [k, v] : m) { v += 100; yield k; v += k; yield v; } }
string all() {
	string out = "";
	for (int r = 0; r < 2; ++r) {
		map<int, int> a = {1: 2, 3: 4}; map<int, int> none; map<int, E> es; es[4] = E(4); map<string, int> s = {"x": 1, "y": 2}; var u = {"a": 1}; var arr = [["p", 1], ["q", 2]];
		out += plain(a) + plain(none) + "\n" + gone(es) + "\n" + held(s) + "\n" + keys() + "\n" + grows(u) + "\n" + untyped(u) + "\n" + untyped(arr) + "\n";
		walked(s, out); for (int n : stepped(a)) { out += ` ${n}`; } out += ` ${a}\n`;
	}
	return out;
}
all();)JAI";
			for (which w : { which::interp, which::vm, which::vm_no_proofs, which::vm_reference, which::vm_no_alias, which::registers, which::general_form }) {
				check_eq(once + once, run(w, script), "form " + std::to_string(static_cast<int>(w)));
			}
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(once + once, run(which::vm, script, every), "a step declined every " + std::to_string(every)); }
			}
		});

		// a scalar or a text a var array holds is what the variable takes, judged one by one: another kind converts, copies or refuses as it did, an object's
		// pass ends ahead of the next element, and the body may write, grow or replace the array
		test("a_var_arrays_elements_by_value", [this]() {
			const std::string once =
				"a.a text past sixteen bytes.yncdaa text past sixteen bytes1|own2.5|ownt|ownc|owntrue|ownnull|own[1]|own1;2.5;t;c;true;null;[1]; 18 10.0\n"
				"1,2,30,7,1,2,30,7,4,1,pale,1,pale,1,[\"other\"]\n"
				"1 Cannot initialize 'x' (declared int) with float/Cannot initialize 'x' (declared string) with int/true Cannot initialize 'x' (declared bool) with string/\n"
				"p p ~1 p p ~2 p p ~3 | q q ~1 q q ~2 q q ~3 \n"
				"56 67 \n";
			all(R"JAI(enum Shade { dark, pale = 4 }
string log = ""; class D { int n = 0; D(int a) { n = a; } ~D() { log += `~${n} `; } }
string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return e.message; } }
string scalars(var& u) {
	string out = ""; int s = 0; float t = 0.0;
	for (int x : u["ints"]) { x += 1; s += x; } for (float x : u["floats"]) { x *= 2; t += x; } for (float x : u["ints"]) { t += x; } for (string x : u["texts"]) { x += "."; out += x; } for (bool x : u["bools"]) { out += x ? "y" : "n"; } for (char x : u["chars"]) { out += x; }
	for (auto x : u["ints"]) { x += 1; s += x; } for (const auto x : u["texts"]) { out += x; } for (var x : u["mixed"]) { out += `${x}|`; x = "own"; out += x; } for (auto x : u["mixed"]) { out += `${x};`; }
	return out + ` ${s} ${t}`;
}
string changing(var& u) {
	string out = ""; for (int x : u["ints"]) { if (x == 2) { u["ints"][2] = 30; u["ints"].push(7); } out += `${x},`; } for (var x : u["ints"]) { if (x == 30) { u["ints"] = ["other"]; } out += `${x},`; }
	for (int x : u["shades"]) { out += `${x},`; } for (auto x : u["shades"]) { out += `${x},`; } for (var x : u["shades"]) { out += `${x},`; } return out + `${u["ints"]}`;
}
string wrong(var& u) {
	string out = ""; out += tried([&]() { for (int x : u["mixed"]) { out += `${x} `; } }) + "/"; out += tried([&]() { for (string x : u["mixed"]) { out += x; } }) + "/"; out += tried([&]() { for (bool x : u["bad"]) { out += `${x} `; } }) + "/"; return out;
}
string ending() {
	var u = [1, D(1), 2, D(2), "t", D(3)]; log = ""; for (auto x : u) { log += "p "; } string out = log; log = ""; for (var x : u) { if (log.size() < 9) { u[2] = "two"; } log += "q "; } return out + "| " + log;
}
string kept(var& u) { array<function<int()>> f; for (int x : u["ints2"]) { f.push([&x]() { x += 1; return x; }); } string out = ""; for (auto g : f) { out += `${g()}${g()} `; } return out; }
string all() {
	string out = "";
	for (int r = 0; r < 3; ++r) {
		var u = {"ints": [1, 2, 3], "ints2": [4, 5], "floats": [0.5, 1.5], "texts": ["a", "a text past sixteen bytes"], "bools": [true, false], "chars": ['c', 'd'], "mixed": [1, 2.5, "t", 'c', true, null, [1]], "bad": [true, "no"], "shades": [Shade.pale, 1]};
		out += scalars(u) + "\n" + changing(u) + "\n" + wrong(u) + "\n" + ending() + "\n" + kept(u) + "\n";
	}
	return out;
}
all();)JAI", once + once + once, "var arrays", binds::copies);
		});

		// each spelling in a program of its own: one loop's copies would answer for the others'
		test("auto_and_var_over_an_untyped_array", [this]() {
			for (const std::string name : { "auto", "const auto", "var", "const var" }) {
				all("string f() { array<var> xs = [1, 2.5, 'c', true]; string out = \"\"; for (int r = 0; r < 3; ++r) { for (" + name + " x : xs) { out += `${x},`; } } return out; } f();",
				    "1,2.5,c,true,1,2.5,c,true,1,2.5,c,true,", name + " over scalars", binds::copies);
				all("string f() { var u = {\"texts\": [\"a\", \"a text past sixteen bytes\", 3, null, [4]]}; string out = \"\"; for (" + name + " x : u[\"texts\"]) { out += `${x},`; } return out; } f();",
				    "a,a text past sixteen bytes,3,null,[4],", name + " over texts and others", binds::copies);
			}
			// what the variable is afterwards: a var, whatever the array's own type is
			all("string f() { array<var> xs = [1, 2]; string out = \"\"; for (var x : xs) { x = `own ${x}`; out += x; x = [x]; out += `${x},`; } return out + `${xs}`; } f();",
			    "own 1[\"own 1\"],own 2[\"own 2\"],[1, 2]", "a var is given another type", binds::copies);
			all("string f() { array<int> xs = [1, 2]; string out = \"\"; for (var x : xs) { x = `own ${x}`; out += x; } return out + `${xs}`; } f();",
			    "own 1own 2[1, 2]", "a var over a typed array", binds::none);
			all("class D { int n = 0; D(int a) { n = a; } } string f() { array<var> xs = [new D(1), 2, \"t\"]; string out = \"\"; for (auto x : xs) { out += x == 2 ? \"two,\" : \"other,\"; } array<var> none; for (auto x : none) { out += \"never\"; } return out; } f();",
			    "other,two,other,", "a record first", binds::none);
		});

		test("by_value_spellings_take_copies", [this]() {
			// string, auto, const string and int by value over typed arrays, and a by-value map binding, take the step's copies; a write
			// to the copy stays in it, a write to the container reaches the copies taken after it, and a conversion or a var keeps the
			// general step
			all(R"JAI(function through(map<string, int>& pm) -> string { string out = ""; for (auto [k, v] : pm) { v += 1; out += k + to_string(v); } return out; }
function walk() -> string {
	array<string> ws = ["a", "b", "c"];
	string out = "";
	for (string w : ws) { w += "!"; out += w; }
	for (auto w : ws) { w.to_upper(); out += w; ws[2] = "z"; }
	for (const string w : ws) { out += w; }
	array<int> ns = [1, 2, 3];
	int s = 0;
	for (int n : ns) { ns[2] = 30; n += 100; s += n; }
	for (float f : ns) { s += cast<int>(f); out += to_string(f); }
	for (var n : ns) { s += n; }
	map<string, int> m = {"a": 1, "b": 2};
	for (auto [k, v] : m) { v += 10; m["b"] = 20; out += k + to_string(v); }
	for (const auto [k, v] : m) { out += to_string(v); }
	out += through(m);
	var mixed = {"a": 1, "b": "x", "c": [1, 2]};
	for (auto [k, v] : mixed) { out += k + to_string(v); }
	return out + "|" + to_string(ws.size()) + ws[0] + to_string(m["a"]) + "|" + to_string(s);
}
walk();)JAI", "a!b!c!ABZabz1.02.030.0a11b30120a2b21a1bxc[1, 2]|3a1|399", "by value", binds::copies);
		});

		test("a_write_through_another_name_keeps_the_reference", [this]() {
			// the body writes the map (its own name, an alias, a reference parameter naming it, a global, an insert, an erase) and reads
			// the binding's value after: the reference sees the write, or raises at an erased entry
			all(R"JAI(map<string, int> G = {"a": 1, "b": 2};
function through_alias(map<string, int>& a, map<string, int>& b) -> string {
	string out = "";
	for (auto& [k, v] : a) { b[k] = v + 20; out += to_string(v) + ","; }
	return out;
}
function walk() -> string {
	string out = "";
	map<string, int> m = {"a": 1, "b": 2};
	for (auto& [k, v] : m) { m[k] = v + 10; out += k + to_string(v); }
	out += "|";
	map<string, int>& r = m;
	for (const auto& [k, v] : m) { r["b"] = 7; out += to_string(v); }
	out += "|";
	for (auto& [k, v] : G) { G["b"] = 30; out += to_string(v); }
	out += "|";
	map<string, int> e = {"a": 1, "b": 2};
	try {
		for (auto& [k, v] : e) { e.remove(k); out += k + to_string(v); }
	} catch (ex) { out += " caught"; }
	out += "|";
	map<string, int> grow = {"b": 1};
	for (auto& [k, v] : grow) { grow["a"] = 5; grow["b"] = 9; out += to_string(v); }
	out += "|";
	map<string, int> both = {"a": 1, "b": 2};
	out += through_alias(both, both);
	return out;
}
walk();)JAI", "a11b12|117|130| caught|9|21,22,", "writes", binds::none);
		});

		test("a_callee_that_writes_the_map_keeps_the_reference", [this]() {
			// a callee writes the iterated map through its reference parameter, through program state, through a handle the body passes it
			// and through a callee of its own; a callee that writes only its own locals lets the loop take values
			all(R"JAI(class Bag { map<string, int> items = {"a": 1, "b": 2}; }
map<string, int> G = {"a": 1, "b": 2};
function poke(map<string, int>& a) -> int { a["a"] = 50; a["b"] = 50; return 0; }
function poke_global() -> int { G["a"] = 60; G["b"] = 60; return 0; }
function poke_bag(shared_ptr<Bag> b) -> int { b.items["a"] = 70; b.items["b"] = 70; return 0; }
function deeper() -> int { return poke_global(); }
function pure(int v) -> int { int t = v; t += 1; return t; }
function walk() -> string {
	string out = "";
	map<string, int> m = {"a": 1, "b": 2};
	for (auto& [k, v] : m) { poke(m); out += to_string(v); }
	out += "|";
	for (auto& [k, v] : G) { poke_global(); out += to_string(v); }
	out += "|";
	shared_ptr<Bag> bag = make_shared<Bag>();
	for (auto& [k, v] : bag.items) { poke_bag(bag); out += to_string(v); }
	out += "|";
	G = {"a": 1, "b": 2};
	for (auto& [k, v] : G) { deeper(); out += to_string(v); }
	return out;
}
function quiet() -> string {
	map<string, int> m = {"a": 1, "b": 2};
	string out = "";
	for (auto& [k, v] : m) { out += k + to_string(pure(v)); }
	return out;
}
walk() + "|" + quiet();)JAI", "5050|6060|7070|6060|a2b3", "callees", binds::values);
			cell_counters counted{};
			run(which::vm, R"JAI(map<string, int> G = {"a": 1, "b": 2};
function poke_global() -> int { G["b"] = 60; return 0; }
function walk() -> string { string out = ""; for (auto& [k, v] : G) { poke_global(); out += to_string(v); } return out; }
walk();)JAI", 0, &counted);
			check(counted.range_for_value_binds == 0, "a loop whose callee writes its map takes no values: " + std::to_string(counted.range_for_value_binds));
		});

		test("a_write_through_a_name_keeps_the_reference", [this]() {
			// a store, a compound, an increment, a mutable alias, a writing reference argument, an in-place method and a lambda that
			// captures the value by reference write the entry; a reference returned from the loop names it
			all(R"JAI(function set_ref(int& v) -> int { v = 40; return 0; }
map<string, int> KEEP = {"k": 0};
function first(map<string, int>& m) -> int& { for (auto& [k, v] : m) { return v; } return KEEP["k"]; }
function walk() -> string {
	map<string, int> m = {"a": 1, "b": 2};
	for (auto& [k, v] : m) { v = v * 2; }
	for (auto& [k, v] : m) { v += 1; }
	for (auto& [k, v] : m) { ++v; }
	for (auto& [k, v] : m) { int& y = v; y = y + 100; }
	string out = to_string(m["a"]) + to_string(m["b"]);
	for (auto& [k, v] : m) { set_ref(v); }
	out += to_string(m["a"]);
	map<string, string> ws = {"a": "x", "b": "y"};
	for (auto& [k, v] : ws) { v.to_upper(); }
	for (auto& [k, v] : ws) { v += "!"; }
	out += ws["a"] + ws["b"];
	map<string, int> zs = {"a": 1};
	for (auto& [k, v] : zs) { auto bump = [&]() { v = v + 5; }; bump(); }
	out += to_string(zs["a"]);
	map<string, int> fs = {"a": 8};
	first(fs) = 80;
	out += to_string(fs["a"]);
	return out;
}
walk();)JAI", "10410640X!Y!680", "writes through", binds::none);
		});

		// A constructor writes through its T& as a function does, whether the loop's name, a derived class or an array literal hands it on
		test("a_constructor_that_writes_its_argument_keeps_the_reference", [this]() {
			const std::string classes = "class T { T(int& x) { x = 70; } T(int n, int& x) { x = 70 + n; } } class U : T { U(int& x) : T(x) {} } class S { S(string& x) { x += \"!\"; } }\n"
			                            "class R { int got = 0; R(const int& x) { got = x; } } class V { int got = 0; V(int x) { got = x; } }\n";
			const auto over = [&](const std::string& body, const std::string& after) {
				return classes + "string f() { map<int, int> c = {{0, 1}, {1, 2}}; string s = \"\"; for (auto& [k, e] : c) { " + body + " } return s + " + after + "; }\nf() + f()";
			};
			all(over("T(e);", "`${c}`"), "{0: 70, 1: 70}{0: 70, 1: 70}", "the name", binds::none);
			all(over("T(k, e);", "`${c}`"), "{0: 70, 1: 71}{0: 70, 1: 71}", "the second argument", binds::none);
			all(over("U(e);", "`${c}`"), "{0: 70, 1: 70}{0: 70, 1: 70}", "a derived class", binds::none);
			all(over("auto made = [T(e)];", "`${c}`"), "{0: 70, 1: 70}{0: 70, 1: 70}", "in an array literal", binds::none);
			all(over("T(c[0]); s += `${e} `;", "\"\""), "70 2 70 2 ", "the map's own element, the name read behind it", binds::none);
			all(classes + "string f() { map<int, int> c = {{0, 1}, {1, 2}}; array<R> rs; array<V> vs; for (auto& [k, e] : c) { rs.push(R(e)); vs.push(V(e)); } return `${rs[1].got} ${vs[0].got} ${c}`; }\nf() + f()",
			    "2 1 {0: 1, 1: 2}2 1 {0: 1, 1: 2}", "constructors that read", binds::values);
			all(classes + "string f() { map<int, string> c = {{0, \"a\"}}; for (auto& [k, e] : c) { S(e); } return `${c}`; }\nf() + f()", "{0: \"a!\"}{0: \"a!\"}", "a text", binds::none);
			all(classes + "map<int, int> c = {{0, 1}};\nstring f() { string s = \"\"; for (auto& [k, e] : c) { T(c[0]); s += `${e}`; } return s; }\nf() + f()", "7070", "a program's map", binds::none);
		});

		test("handles_class_values_and_containers_keep_the_reference", [this]() {
			// a handle's count and uniqueness and an object's identity would move with a copy of the value: maps of handles, of class
			// values and of containers keep the reference
			all(R"JAI(class C { int v = 0; C(int a) { v = a; } }
function walk() -> string {
	string out = "";
	map<string, shared_ptr<C>> hs = {"a": make_shared<C>(1), "b": make_shared<C>(2)};
	for (auto& [k, h] : hs) { out += to_string(h.use_count()) + to_string(h.unique()); }
	map<string, C> cs = {"a": C(3), "b": C(4)};
	for (const auto& [k, c] : cs) { out += to_string(c.v); }
	map<string, array<int>> rows = {"a": [1], "b": [2, 3]};
	for (const auto& [k, row] : rows) { out += to_string(row.size()); }
	map<string, shared_ptr<C>> twice = {"a": hs["a"], "b": hs["a"]};
	for (auto& [ka, a] : twice) { for (auto& [kb, b] : twice) { out += to_string(same_object(a, b)); } }
	return out;
}
walk();)JAI", "1true1true3412truetruetruetrue", "handles", binds::none);
		});

		test("a_suspended_run_and_a_coroutine_keep_the_reference", [this]() {
			// a binding's value live across a sleep that suspends the run (the host writes the map meanwhile) and across a coroutine's
			// yield (its caller writes the map between resumes) names the entry
			for (const which w : { which::interp, which::vm }) {
				auto e = make(w);
				std::chrono::nanoseconds now = std::chrono::seconds(10);
				e->time().source([&now] { return now; }, [&now] { return std::chrono::nanoseconds(1700000000000000000LL) + now; },
				                 [&now](std::chrono::nanoseconds d) { now += d; });
				e->execute(R"JAI(map<string, int> M = {"a": 1, "b": 2, "c": 3};
string OUT = "";
function walk() { for (auto& [k, v] : M) { sleep(1.0); OUT += to_string(v) + ","; } })JAI");
				script_run r = e->start("walk();");
				int guard = 0;
				while (!r.done() && ++guard < 20) {
					e->execute("M[\"b\"] = M[\"b\"] + 10; M[\"c\"] = M[\"c\"] + 10;");
					if (r.wake_at() > now) { now = r.wake_at(); }
					r.resume();
				}
				check_eq(std::string("1,22,33,"), e->execute("OUT;").to_string(), std::string("sleep ") + (w == which::vm ? "vm" : "interpreter"));
			}
			all(R"JAI(map<string, int> M = {"a": 1, "b": 2, "c": 3};
coroutine int walk() { for (auto& [k, v] : M) { yield 0; yield v; } }
function drive() -> string {
	auto co = walk();
	string out = "";
	while (true) {
		var v = co.next();
		if (co.done()) { break; }
		M["b"] = M["b"] + 5;
		out += to_string(v) + ",";
	}
	return out;
}
drive();)JAI", "0,1,0,17,0,3,", "coroutine", binds::none);
		});

		test("a_redefined_callee_moves_the_verdict", [this]() {
			// a loop proven over a callee that writes nothing takes values; the program redefines the callee to write the entry the
			// binding names, and the next run of the loop binds references again
			for (const which w : { which::interp, which::vm, which::vm_reference, which::general_form }) {
				auto e = make(w);
				e->execute(R"JAI(map<string, int> M = {"a": 1, "b": 2};
function peek(int v) -> int { return v; }
function walk() -> string { string out = ""; for (auto& [k, v] : M) { out += to_string(peek(v)) + to_string(v) + ","; } return out; })JAI");
				const std::string before = e->execute("walk();").to_string();
				const unsigned long long binds = detail::engine_access::cells_counters(*e).range_for_value_binds;
				e->execute("function peek(int v) -> int { M[\"a\"] = M[\"a\"] + 100; return v; }");
				const std::string after = e->execute("walk();").to_string();
				const std::string label = w == which::interp ? "interpreter" : w == which::vm ? "vm" : w == which::general_form ? "the general form" : "vm-reference";
				check_eq(std::string("11,22,"), before, "before: " + label);
				check_eq(std::string("1101,22,"), after, "after: " + label);
				if (w == which::general_form) { check(binds > 0, "the pure callee's loop takes values: " + std::to_string(binds)); }
			}
		});

		test("a_debugger_stop_turns_the_values_back_into_references", [this]() {
			// a breakpoint in a value-taking binding: the stop's locals show what the interpreter's do, a console store into the map reaches
			// the value's next read, and a store into the value reaches the entry
			const std::string program =
				"function walk() -> string {\n"
				"  map<string, int> m = {\"a\": 1, \"b\": 2, \"c\": 3};\n"
				"  string out = \"\";\n"
				"  for (auto& [k, v] : m) {\n"
				"    out += k + to_string(v) + \",\";\n"
				"    out += to_string(v) + \";\";\n"
				"  }\n"
				"  for (auto& [k, v] : m) {\n"
				"    out += k + to_string(v);\n"
				"    out += to_string(v) + \"/\";\n"
				"  }\n"
				"  return out + to_string(m[\"a\"]) + to_string(m[\"b\"]);\n"
				"}\n"
				"walk();\n";
			unsigned long long binds = 0;
			auto stopped = [&program, &binds](which w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string stops;
				int count = 0;
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					++count;
					stops += std::to_string(s.line) + ":";
					for (const auto& v : dbg.list_locals(0)) {
						if (v.name == "k" || v.name == "v") { stops += " " + v.name + "=" + v.value + "(" + v.type + ")"; }
					}
					stops += ";";
					if (count == 1) { dbg.evaluate("m[\"a\"] = 70", 0, jai::debug::evaluation_mode::console); }
					if (count == 2) { dbg.evaluate("v = 50", 0, jai::debug::evaluation_mode::console); }
					if (count == 4) { dbg.evaluate("m[\"b\"] = 9", 0, jai::debug::evaluation_mode::console); }
					if (count == 5) { dbg.evaluate("v = 30", 0, jai::debug::evaluation_mode::console); }
					if (count >= 6) { dbg.set_enabled(false); } else { dbg.resume(); }
				});
				dbg.set_breakpoints("<script>", {6, 10});
				dbg.set_enabled(true);
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				binds = detail::engine_access::cells_counters(*e).range_for_value_binds;
				return result + " " + stops;
			};
			const std::string oracle = stopped(which::interp);
			check(oracle.rfind("a1,70;", 0) == 0, "the console's store reaches the value's next read: " + oracle);
			check_eq(oracle, stopped(which::vm), "vm");
			check_eq(oracle, stopped(which::general_form), "the general form");
			check(binds > 0, "both loops start taking values: " + std::to_string(binds));
			check_eq(oracle, stopped(which::vm_reference), "vm-reference");
		});

		test("a_logpoint_reads_the_references", [this]() {
			// a logpoint evaluates without a stop: the binding's names read as the interpreter's do, and the loop goes on
			const std::string program =
				"function walk() -> int {\n"
				"  map<string, int> m = {\"a\": 1, \"b\": 2, \"c\": 3};\n"
				"  int s = 0;\n"
				"  for (auto& [k, v] : m) {\n"
				"    s = s * 10 + v;\n"
				"  }\n"
				"  return s;\n"
				"}\n"
				"walk();\n";
			unsigned long long binds = 0;
			auto logged = [&program, &binds](which w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string out;
				dbg.set_on_output([&](const std::string& text) { out += text; });
				dbg.set_on_stopped([&](const jai::debug::stop_info&) { dbg.resume(); });
				jai::debug::breakpoint log;
				log.line = 5;
				log.log_message = "{k}={v}";
				dbg.set_source_breakpoints("<script>", std::vector<jai::debug::breakpoint>{log});
				dbg.set_enabled(true);
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				binds = detail::engine_access::cells_counters(*e).range_for_value_binds;
				return result + " " + out;
			};
			const std::string oracle = logged(which::interp);
			check(oracle.rfind("123 ", 0) == 0 && oracle.find("b=2") != std::string::npos, "the logpoint reads each entry: " + oracle);
			check_eq(oracle, logged(which::vm), "vm");
			check_eq(oracle, logged(which::general_form), "the general form");
			check(binds > 0, "the loop starts taking values: " + std::to_string(binds));
		});

		test("a_parallel_body_and_a_parallel_region_keep_the_reference", [this]() {
			// a binding in a parallel body runs on the workers, which bind references; a parallel_for in a binding's body is no read
			all(R"JAI(function walk() -> string {
	array<map<string, int>> rows = [{"a": 1, "b": 2}, {"a": 3}, {"c": 5}, {"d": 7, "e": 1}];
	parallel_for (auto& row : rows) { int t = 0; for (auto& [k, v] : row) { t += v; } row["sum"] = t; }
	string out = "";
	for (const auto& row : rows) { out += to_string(row["sum"]); }
	map<string, int> m = {"a": 1, "b": 2};
	array<int> ys = [1, 1, 1];
	for (auto& [k, v] : m) { parallel_for (auto& y : ys) { y = y + 1; } out += to_string(v); }
	return out + to_string(ys[0]);
}
walk();)JAI", "3358123", "parallel", binds::none);
		});

		test("a_map_binding_at_program_scope_takes_slots_and_values", [this]() {
			// at program scope the binding's loop takes frame slots as a function's does: by reference it takes values where its body
			// reads only (a construction of a class whose constructor writes its own fields included), by value its copies, and a body
			// that writes the map, or constructs a class whose constructor writes it or whose destructor runs, keeps the references
			all(R"JAI(class WordCount { string word; int count = 0; WordCount(string a_word, int a_count) { word = a_word; count = a_count; } }
class Poke { Poke(int x) { M["b"] = x; } }
class Bump { int n = 0; Bump() {} ~Bump() { M["a"] = M["a"] + 1000; } }
map<string, int> M = {"a": 1, "b": 2};
array<WordCount> ranked;
array<Poke> PS;
string out = "";
for (auto& [w, c] : M) { ranked.push(WordCount(w, c)); out += w + to_string(c); }
for (const auto& [w, c] : M) { out += to_string(c * 2); }
for (auto [w, c] : M) { c += 5; out += to_string(c); }
for (const auto [w, c] : M) { out += w; }
for (auto& [w, c] : M) { M["b"] = 20; out += to_string(c); }
for (auto& [w, c] : M) { PS.push(Poke(30)); out += to_string(c); }
for (auto& [w, c] : M) { Bump(); out += to_string(c); }
out + "|" + to_string(ranked.size()) + ranked[1].word + to_string(ranked[1].count);)JAI", "a1b22467ab120130100130|2b2", "program scope", binds::values);
		});

		test("a_by_value_bindings_key_stays_read_only", [this]() {
			// a by-value binding's key is a map's key (C++'s pair<const K, V>): over a map the checker cannot type, the run time asks the
			// loop's entry cursor whether a written name is one; a debugger's console writes the binding's own copy
			all(R"JAI(function walk(var m) -> string {
	string out = "";
	try {
		for (auto [k, v] : m) { out += to_string(v); if (v > 1) { k += 5; } }
	} catch (e) { out += " caught " + e.message; }
	return out;
}
walk({1: 1, 2: 2});)JAI", "12 caught Cannot mutate 'k': map keys are read-only", "key", binds::none);
			const std::string program =
				"function walk(var m) -> string {\n"
				"  string out = \"\";\n"
				"  for (auto [k, v] : m) {\n"
				"    out += to_string(k) + to_string(v);\n"
				"  }\n"
				"  return out;\n"
				"}\n"
				"walk({1: 1, 2: 2});\n";
			auto stopped = [&program](which w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string seen;
				dbg.set_on_stopped([&](const jai::debug::stop_info&) {
					try { seen += dbg.evaluate("k += 5", 0, jai::debug::evaluation_mode::console).value + ";"; }
					catch (const std::exception& ex) { seen += std::string("threw ") + ex.what() + ";"; }
					dbg.set_enabled(false);
				});
				dbg.set_breakpoints("<script>", {4});
				dbg.set_enabled(true);
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + seen;
			};
			const std::string oracle = stopped(which::interp);
			check_eq(std::string("6122 6;"), oracle, "the console writes the binding's own copy of the key");
			check_eq(oracle, stopped(which::vm), "vm");
		});

		test("names_over_objects_follow_the_step", [this]() {
			// a by-reference binding's views over class values, handles and containers are re-aimed at each entry: a lambda that captured a name and an
			// alias keep the entry they named, a handle counts as it did, an erased entry's text and an erased key's destructor come where they came
			all(R"JAI(string LOG = "";
class V { int n = 0; array<int> xs = []; V(int a) { n = a; xs = [a, a + 1]; } void add(int d) { n += d; xs.push(d); } int sum() { int s = 0; for (int x : xs) { s += x; } return s + n; } }
class K { int v = 0; K(int a) { v = a; } int operator<=>(const K& o) { return v - o.v; } ~K() { int s = 0; for (int x : [1, 2]) { for (int y : [3, 4]) { s += x * y; } } LOG += `~${v}/${s} `; } }
map<int, V> values(int n) { map<int, V> m = {}; for (int i = 0; i < n; ++i) { m[i] = V(i * 10); } return m; }
map<int, shared_ptr<V>> handles(int n) { map<int, shared_ptr<V>> m = {}; for (int i = 0; i < n; ++i) { m[i] = make_shared<V>(i * 10); } return m; }
map<K, int> keyed(int n) { map<K, int> m = {}; for (int i = 0; i < n; ++i) { m[K(i)] = i; } return m; }
void bump(V& v, int d) { v.add(d); }
string captured(map<int, V>& m) { array<function> fs = []; for (auto& [k, v] : m) { fs.push([&]() { v.n += 1; return `${k}=${v.n} `; }); if (k == 1) { continue; } v.n += 100; } string r = ""; for (auto& f : fs) { r += f(); r += f(); } return r + to_string(m[2].n); }
string kept(map<int, V>& m) { string r = ""; for (auto& [k, v] : m) { auto& w = v; auto& j = k; w.add(j); bump(v, 5); r += `${j}:${v.sum()} `; } return r; }
string counted(map<int, shared_ptr<V>>& m) { string r = ""; shared_ptr<V> last = null; for (auto& [k, v] : m) { r += `${v.use_count()}`; last = v; r += `${v.use_count()} `; } r += `| ${last.use_count()} `; last = null; for (auto& [k, v] : m) { r += `${v.use_count()}`; if (k == 1) { v = make_shared<V>(7); r += `${v.n}${v.use_count()}`; } } return r; }
string erased(map<int, V>& m) { string r = ""; for (auto& [k, v] : m) { if (k % 2 == 1) { m.erase(k); try { r += `${v.n}`; } catch (e) { r += `<${e.message}>`; } r += `${k} `; } else { r += `${v.n} `; } } return r + to_string(m.size()); }
string grown(map<int, V>& m) { string r = ""; for (auto& [k, v] : m) { if (k < 3) { m[k + 10] = V(k); m[k - 10] = V(k); } m[k] = V(k + 1); r += `${k}:${v.n} `; } return r + to_string(m.size()); }
string nested(map<int, V>& m) { string r = ""; for (auto& [k, v] : m) { for (auto& [j, w] : m) { if (j > k) { break; } w.n += k; r += `${j}${w.n},`; } r += `${v.n};`; } return r; }
string rows(map<string, array<int>>& m) { string r = ""; for (auto& [k, v] : m) { v.push(k.size()); v[0] += 1; } for (const auto& [k, v] : m) { r += `${k}${v} `; } return r; }
string mixed(var m) { string r = ""; for (auto& [k, v] : m) { r += `${k}:${v} `; v = `${v}!`; } for (auto& [k, v] : m) { r += `${v}`; } return r; }
string numbers(map<int, int>& m) { string r = ""; for (auto& [k, v] : m) { v += k; m[k] += 1; r += `${v} `; } return r; }
coroutine string walk(map<int, V> m) { for (auto& [k, v] : m) { yield `${k}`; v.n += 1; yield `${v.n}`; } }
string dying(map<K, int>& m, int how) { LOG = ""; int seen = 0; for (auto& [k, v] : m) { int id = k.v; LOG += `[${id}`; if (seen > 0 || how == 0) { m.erase(k); } LOG += "] "; ++seen; if (how == 1 && seen == 3) { break; } if (how == 2 && seen == 3) { return LOG + "returned"; } if (how == 3 && seen == 3) { try { throw "x"; } catch (e) { LOG += "caught "; } } } LOG += "after "; return LOG; }
string all() {
	map<int, V> a = values(3); map<int, V> b = values(4); map<int, shared_ptr<V>> h = handles(3); map<int, V> c = values(5); map<int, V> d = values(4); map<int, V> e = values(3);
	map<string, array<int>> s = {"a": [1], "bcd": [2, 3]}; map<int, int> i = {1: 2, 3: 4};
	string out = captured(a) + "\n" + kept(b) + "\n" + counted(h) + "\n" + erased(c) + "\n" + grown(d) + "\n" + nested(e) + "\n" + rows(s) + "\n" + mixed({"p": 1, "q": 2.5, "r": "t"}) + "\n" + numbers(i) + "\n";
	for (string x : walk(e)) { out += x + " "; }
	for (int how = 0; how < 4; ++how) { map<K, int> k = keyed(5); out += "\n" + dying(k, how); LOG = ""; }
	return out;
}
all();)JAI", R"JAI(0=101 0=102 1=11 1=12 2=121 2=122 122
0:11 1:43 2:75 3:107 
12 12 12 | 2 11711
0 <Reference to a removed map entry>1 20 <Reference to a removed map entry>3 40 3
0:1 1:2 2:3 3:4 10:11 11:12 12:13 10
00,0;01,111,11;03,113,222,22;
a[2, 1] bcd[3, 3, 3] 
p:1 q:2.5 r:t 1!2.5!t!
4 8 
0 4 1 14 2 23 
[0] ~0/21 [1] ~1/21 [2] ~2/21 [3] ~3/21 [4] ~4/21 after 
[0] [1] ~1/21 [2] ~2/21 after 
[0] [1] ~1/21 [2] returned
[0] [1] ~1/21 [2] caught ~2/21 [3] ~3/21 [4] ~4/21 after )JAI", "names", binds::none);
		});

		test("a_const_binding_keeps_its_names_from_pass_to_pass_as_auto_does", [this]() {
			// a half of a map's entry owns no temporary, so a pass's end leaves the names of a const auto& binding for the next step to re-aim; where the
			// checker predicts no map a half may be a computed property's value, which dies with its pass
			const std::string classes = R"JAI(class P { int x = 1; }
class Q { int i = 0; string _get_first() { return `f${i}`; } P _get_second() { return P(); } }
class Box { map<string, P> items = {"a": P(), "b": P()}; }
map<string, P> made() { return {"a": P(), "b": P()}; }
map<string, P> G = made();
map<string, map<string, P>> GG = {"p": made()};
array<map<string, P>> GS = [made()];
Box BOX;
)JAI";
			struct row { const char* what; const char* head; const char* range; const char* call; bool predicted; };
			const row rows[] = {
				{"a reference parameter", "int f(map<string, P>& m) {", "m", "f(G);", true},
				{"a const reference parameter", "int f(const map<string, P>& m) {", "m", "f(G);", true},
				{"a local", "int f() { map<string, P> m = made();", "m", "f();", true},
				{"a typed reference", "int f(map<string, P>& g) { map<string, P>& m = g;", "m", "f(G);", true},
				{"a program variable", "int f() {", "G", "f();", true},
				{"a handle's field", "int f(shared_ptr<Box> b) {", "b.items", "f(make_shared<Box>());", true},
				{"a field through a reference", "int f(Box& b) {", "b.items", "f(BOX);", true},
				{"a map's value", "int f(map<string, map<string, P>>& m) {", "m[\"p\"]", "f(GG);", true},
				{"an array's element", "int f(array<map<string, P>>& m) {", "m[0]", "f(GS);", true},
				{"a call's result", "int f() {", "made()", "f();", true},
				{"a map in a var", "int f(var m) {", "m", "f(G);", false},
				{"objects with a computed second", "int f(array<Q>& m) {", "m", "f([Q(), Q()]);", false},
			};
			for (const row& r : rows) {
				const std::string program = classes + r.head + " int s = 0; for (REF [k, v] : " + r.range + ") { s += v.x; } return s; }\n" + r.call;
				const std::string constant = spelled(program, "const auto&");
				check_eq(0, pass_kills(spelled(program, "auto&")), std::string(r.what) + ": auto&");
				check_eq(r.predicted ? 0 : 1, pass_kills(constant), std::string(r.what) + ": const auto&");
				check_eq(r.predicted ? 0 : 1, pass_kills(constant, true, true), std::string(r.what) + ": const auto& from a .jaibite");
				check_eq(1, pass_kills(constant, false), std::string(r.what) + ": const auto& without proofs");
				check_eq(std::string("2"), run(which::interp, constant), std::string(r.what) + ": the interpreter's result");
				check_eq(std::string("2"), run(which::vm, constant), std::string(r.what) + ": the vm's result");
			}
			// the loop over the names of another binding: a pass of the outer loop ends the inner loop's names, once
			check_eq(1, pass_kills(classes + "int f(map<string, map<string, P>>& m) { int s = 0; for (const auto& [i, inner] : m) { for (const auto& [k, v] : inner) { s += v.x; } } return s; }\nf(GG);"),
			         "a const name of a map's value");
		});

		test("a_const_bindings_names_end_where_autos_do", [this]() {
			// a body that erases, inserts into, replaces or clears the map, a lambda that captured a name, a loop left early, a coroutine and a temporary
			// map: each entry's text and each destructor come at one place under both spellings
			const std::string script = R"JAI(string LOG = "";
class T { string n = ""; int hp = 1; T(string s) { n = s; } ~T() { LOG += `~${n} `; } }
class K { string n = ""; K(string s) { n = s; } ~K() { LOG += `~K${n} `; } bool operator<(const K& o) { return n < o.n; } }
map<string, T> values() { return {"a": T("a"), "b": T("b"), "c": T("c")}; }
map<K, int> keyed() { map<K, int> m; m[K("x")] = 1; m[K("y")] = 2; return m; }
void erased_key(map<K, int>& m) { for (REF [k, v] : m) { T t = T("local"); LOG += `${k.n}${v} `; m.erase(k); LOG += "out "; } LOG += `after${m.size()} `; }
void erased_value(map<string, T>& m) { for (REF [k, v] : m) { m.erase("a"); try { LOG += `${v.n} `; } catch (e) { LOG += `<${e.message}> `; } } }
void inserted(map<string, T>& m) { int n = 0; for (REF [k, v] : m) { LOG += `${k}${v.n} `; if (n++ < 2) { m[k + "z"] = T(k + "z"); } } LOG += `${m.size()} `; }
void replaced(map<string, T>& m) { for (REF [k, v] : m) { LOG += `${k}${v.n} `; m = {"q": T("q")}; LOG += `still${v.n} `; } LOG += `${m.size()} `; }
void cleared(map<string, T>& m) { for (REF [k, v] : m) { m.clear(); try { LOG += v.n; } catch (e) { LOG += `<${e.message}> `; } } }
void captured(map<K, int>& m, bool erases) { array<function> fs; for (REF [k, v] : m) { fs.push([&k]() { LOG += `L${k.n} `; }); if (erases) { m.erase(k); } LOG += "pass "; } LOG += "done "; for (auto& f : fs) { f(); } }
void nested(map<string, map<string, T>>& m) { for (REF [k, v] : m) { for (REF [i, w] : v) { LOG += `${k}${i}${w.n} `; } } for (REF [k, v] : m) { for (REF [a, b] : m) { LOG += `${k}${a}${b.size()} `; } } }
int left(map<K, int>& m, int how) { for (REF [k, v] : m) { T t = T(`t${how}`); if (how == 0) { break; } if (how == 1) { continue; } if (how == 2) { m.erase(k); return 5; } if (how == 3) { throw "x"; } } LOG += "past "; return 0; }
coroutine string walk(map<K, int> m) { for (REF [k, v] : m) { yield k.n; LOG += `back${k.n}${v} `; } }
void again() { for (int i = 0; i < 2; ++i) { for (REF [k, v] : keyed()) { LOG += `${k.n}${v} `; } LOG += "| "; } }
string all() {
	string out = "";
	{ map<K, int> m = keyed(); erased_key(m); } out += LOG + "\n"; LOG = "";
	{ map<string, T> m = values(); erased_value(m); } out += LOG + "\n"; LOG = "";
	{ map<string, T> m = values(); inserted(m); } out += LOG + "\n"; LOG = "";
	{ map<string, T> m = values(); replaced(m); } out += LOG + "\n"; LOG = "";
	{ map<string, T> m = values(); cleared(m); } out += LOG + "\n"; LOG = "";
	for (int i = 0; i < 2; ++i) { map<K, int> m = keyed(); captured(m, i == 1); } out += LOG + "\n"; LOG = "";
	{ map<string, map<string, T>> m; m["p"] = values(); m["q"] = {"z": T("z")}; nested(m); } out += LOG + "\n"; LOG = "";
	for (int how = 0; how < 4; ++how) { map<K, int> m = keyed(); try { LOG += `r${left(m, how)} `; } catch (e) { LOG += `caught ${e} `; } } out += LOG + "\n"; LOG = "";
	{ map<K, int> m = keyed(); for (auto s : walk(m)) { LOG += `got${s} `; } } out += LOG + "\n"; LOG = "";
	again(); out += LOG; LOG = "";
	return out;
}
all();)JAI";
			for (const char* spelling : { "auto&", "const auto&" }) { all(spelled(script, spelling), R"JAI(x1 out ~local ~Kx y2 out ~local ~Ky after0 
~a <Reference to a removed map entry> b c ~c ~b 
aa azaz azzazz bb cc 5 ~c ~b ~azz ~az ~a 
aa stilla bb ~q stillb cc ~q stillc ~c ~b ~a 1 ~q 
~c ~b ~a <Reference to a removed map entry> 
pass pass done Lx Ly ~Ky ~Kx pass pass done Lx Ly ~Ky ~Kx 
paa pbb pcc qzz pp3 pq1 qp3 qq1 ~z ~c ~b ~a 
~t0 past r0 ~Ky ~Kx ~t1 ~t1 past r0 ~Ky ~Kx ~t2 ~Kx r5 ~Ky ~t3 caught x ~Ky ~Kx 
gotx backx1 goty backy2 ~Ky ~Kx ~Ky ~Kx 
x1 y2 ~Ky ~Kx | x1 y2 ~Ky ~Kx | )JAI", spelling, binds::none); }
		});

		test("a_const_binding_over_objects_ends_a_computed_half_with_its_pass", [this]() {
			all(R"JAI(string LOG = "";
class T { string n = ""; T(string s) { n = s; } ~T() { LOG += `~${n} `; } }
class Q { int i = 0; Q(int a) { i = a; } string _get_first() { return `f${i}`; } T _get_second() { return T(`t${i}`); } }
void walk() { array<Q> qs = [Q(1), Q(2)]; for (const auto& [k, v] : qs) { LOG += `${k}${v.n} `; } LOG += "walked"; }
walk();
LOG;)JAI", "f1t1 ~t1 f2t2 ~t2 walked", "computed halves", binds::none);
			// a loop compiled over a field another unit retypes from a map to such an array: the value of each pass still ends ahead of the next one's getters
			for (const which w : { which::interp, which::vm, which::vm_no_proofs, which::vm_reference, which::registers, which::general_form }) {
				auto e = make(w);
				e->execute(R"JAI(string LOG = "";
class T { string n = ""; T(string s) { n = s; } ~T() { LOG += `~${n} `; } }
class Q { int i = 0; Q(int a) { i = a; } string _get_first() { LOG += "first "; return `f${i}`; } T _get_second() { return T(`t${i}`); } }
class Box { map<string, T> items = {"a": T("a"), "b": T("b")}; }
void walk(shared_ptr<Box> b) { for (const auto& [k, v] : b.items) { LOG += `${k}${v.n} `; } LOG += "walked "; }
walk(make_shared<Box>());)JAI");
				e->execute("class Box { array<Q> items = [Q(1), Q(2)]; }\nwalk(make_shared<Box>());");
				check_eq(std::string("aa bb walked ~b ~a first f1t1 ~t1 first f2t2 ~t2 walked "), e->execute("LOG;").to_string(), "a retyped field, way " + std::to_string(static_cast<int>(w)));
			}
		});

		test("a_write_through_a_const_bindings_name_is_refused", [this]() {
			all(R"JAI(class T { int hp = 1; }
string typed(map<string, var>& m) { for (const auto& [k, v] : m) { try { v.hp = 2; } catch (e) { return `${k} ${e.message} ${v.hp}`; } } return "none"; }
string untyped(var m) { for (const auto& [k, v] : m) { try { v.hp += 1; } catch (e) { return `${k} ${e.message} ${v.hp}`; } } return "none"; }
map<string, var> G = {"a": T()};
typed(G) + "|" + untyped(G);)JAI", "a Cannot assign to 'v.hp': it is read-only ('v' is const) 1|a Cannot assign to 'v.hp': it is read-only ('v' is const) 1", "refused writes", binds::none);
		});

		test("a_value_taking_loop_lets_its_values_go", [this]() {
			// after a value-taking binding over strings each value is held by its map alone again: a copy of one that outlives the map is
			// then the only holder, and a mutator writes it in place under a memory cap the copy a shared node takes would pass
			for (const which w : { which::interp, which::vm, which::general_form }) {
				auto e = make(w);
				e->execute(R"JAI(map<string, string> M = {};
function fill() { string s = "x"; for (int i = 0; i < 20; ++i) { s += s; } M["a"] = s; }
function scan_then_write() -> int {
	int n = 0;
	for (auto& [k, v] : M) { n += v.find("q") + 2; }
	string t = M["a"];
	M.clear();
	t.to_upper();
	array<var> polls = [0, 0];
	for (var p : polls) { n += p; }
	return t.size() + n;
}
fill();)JAI");
				e->memory_cap(1u << 19);
				std::string result;
				try { result = e->execute("scan_then_write();").to_string(); }
				catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				check_eq(std::string("1048577"), result, w == which::vm ? "vm" : w == which::general_form ? "the general form" : "interpreter");
				if (w == which::general_form) { check(detail::engine_access::cells_counters(*e).range_for_value_binds > 0, "the loop takes values"); }
			}
		});
	}
};

}

using range_for_value_tests = jai::foundry::tests::range_for_value_tests;
FOUNDRY_REGISTER(range_for_value_tests)
