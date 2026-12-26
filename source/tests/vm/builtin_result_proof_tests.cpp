// A builtin method on a proven builtin receiver (a string, an array, a map the checker proved) returns the kind its catalog rule
// gives, so the arithmetic, comparisons and receivers after it take the typed rows; a typed map's get and subscript read and a
// typed reference's container prove the operand class the same way; an open receiver, a fallback of another kind and an element of
// an untyped array or map keep the general form. Every case holds the interpreter, the vm and its reference mode to
// one text, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class builtin_result_proof_tests : public suite {
public:
	builtin_result_proof_tests() : suite("Builtin Result Proofs") {}

	enum class mode { interp, vm, reference };
	struct outcome { std::string text; std::string listing; };

	static outcome run_on(mode m, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		outcome result;
		if (m == mode::vm) { e->disassembly_sink([&result](const std::string& listing, const std::string&) { result.listing += listing; result.listing += "\n"; }); }
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	static std::string listing_of(const std::string& listing, const std::string& function) {
		const size_t at = listing.find("== " + function + " (");
		if (at == std::string::npos) { return {}; }
		const size_t end = listing.find("\n== ", at);
		return listing.substr(at, end == std::string::npos ? std::string::npos : end - at);
	}

	outcome three(const std::string& script, const std::string& expected, const std::string& what) {
		outcome proven;
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(mode::interp, script, proofs);
			const outcome vm = run_on(mode::vm, script, proofs);
			const outcome reference = run_on(mode::reference, script, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, interp.text, tag + ": the interpreter");
			check_eq(interp.text, vm.text, tag + ": the vm");
			check_eq(interp.text, reference.text, tag + ": the reference mode");
			if (proofs) { proven = vm; }
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp.text, run_on(mode::vm, script, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
		return proven;
	}

	void forge_tests() override {
		test("int_results_on_a_proven_string_take_the_typed_add", [this]() {
			three(R"JAI(
int found(string s, string t) { int r = s.find(t) + 1; return r; }
int counted(string s, string t) { int r = s.count(t) + s.rfind(t) + s.compare(t) * 10; return r; }
found("abc b", "b") * 1000 + counted("abc b", "b");
)JAI", "1996", "find, count, rfind, compare");
		});

		test("array_results_on_a_typed_array_take_the_typed_rows", [this]() {
			const outcome vm = three(R"JAI(
int at_ends(array<int> xs) { int b = xs.back() * 100; int f = xs.front() * 10; int i = xs.index_of(7) - 1; return b + f + i; }
float floats(array<float> fs) { float r = fs.last() + 0.5; return r; }
int joined(array<string> ss) { int r = ss.join(",").size() + 1; return r; }
to_string(at_ends([2, 7, 9])) + " " + to_string(floats([1.0, 2.0])) + " " + to_string(joined(["a", "bc"]));
)JAI", "920 2.5 5", "back, front, index_of, last, join");
			check_true(listing_of(vm.listing, "joined").find("kind=1 inline=1") != std::string::npos, "join's string result is a proven receiver:\n" + listing_of(vm.listing, "joined"));
		});

		test("a_proven_result_is_a_proven_receiver_and_a_bool_operand", [this]() {
			const outcome vm = three(R"JAI(
int chained(string s) { int r = s.substr(1).size() + s.substr(1).find("c"); return r; }
int flags(string s, array<int> xs) {
	int r = 0;
	if (s.contains("b") == true) { r += 1; }
	if (xs.contains(3) == s.starts_with("a")) { r += 10; }
	bool same = s.at(0) == 'a';
	if (same) { r += 100; }
	return r;
}
chained("abcd") * 1000 + flags("abc", [1, 3]);
)JAI", "4111", "substr chain, contains, starts_with, at");
			const std::string chain = listing_of(vm.listing, "chained");
			check_true(chain.find("kind=1 inline=1") != std::string::npos && chain.find("kind=1 inline=3") != std::string::npos && chain.find("kind=5") == std::string::npos,
			           "substr's result is a proven string receiver:\n" + chain);
		});

		test("open_receivers_other_fallbacks_and_untyped_elements_keep_the_general_form", [this]() {
			three(R"JAI(
int open_receiver(var s) { int r = s.find("b") + 1; return r; }
int other_fallback(string s) { var r = s.to_int("none"); return r == "none" ? -1 : r + 1; }
int same_fallback(string s) { int r = s.to_int(0) + 1; return r; }
int untyped(array<var> xs) { int r = xs.back() + 1; return r; }
class Sized { int size() { return 41; } }
int instance(var o) { return o.size() + 1; }
open_receiver("abc b") * 10000 + other_fallback("x") * 1000 + same_fallback("12") * 10 + untyped([1, 2]) + instance(Sized());
)JAI", "19175", "open receiver, string fallback, var elements, an instance's size");
		});

		test("a_typed_maps_get_and_subscript_take_the_typed_rows", [this]() {
			three(R"JAI(
int by_get(map<string, int> m, string k) { int c = m.get(k, 0) + 1; return c; }
int by_subscript(map<string, int> m, string k) { int c = m[k] + 1; return c; }
int ref_get(map<string, int>& m, string& k) { int c = m.get(k, 0) + 1; return c; }
int ref_subscript(map<int, int>& m, int k) { int c = m[k] * 2 - m.get(0, 3); return c; }
float ref_float(map<int, float>& m, int k) { float a = m.get(k, 0.5) + 1.0; float b = m[k] * 2.0; float c = a + b; return c; }
int local_map() { map<string, int> m = {"a": 4}; int c = m.get("a", 0) + 1; int d = m["a"] * 2; int e = m.get("b", 9) + 1; int r = c + d; r = r + e; return r; }
int walked(map<string, int>& m, array<string>& keys) { int most = 0; for (auto& k : keys) { int c = m.get(k, 0) + 1; m[k] = c; if (c > most) { most = c; } } return most; }
map<string, int> text = {"a": 4};
map<int, int> ints = {1: 20};
map<int, float> floats = {1: 1.25};
string key = "a"; string missing = "z";
array<string> keys = ["a", "b", "a", "a"];
to_string(by_get(text, "a") * 10 + by_get(text, "z")) + " " + to_string(by_subscript(text, "a")) + " " + to_string(ref_get(text, key) * 10 + ref_get(text, missing)) + " " +
	to_string(ref_subscript(ints, 1)) + " " + to_string(ref_float(floats, 1)) + " " + to_string(local_map()) + " " + to_string(walked(text, keys));
)JAI", "51 5 51 37 4.75 23 7", "get and the subscript on typed maps");
		});

		test("a_typed_references_array_results_take_the_typed_rows", [this]() {
			three(R"JAI(
int at_ends(array<int>& xs) { int b = xs.back() * 100; int f = xs.front() * 10; int i = xs.index_of(7) - 1; return b + f + i; }
int popped(array<int>& xs) { int p = xs.pop() + 1; return p * 10 + xs.size(); }
float floats(array<float>& fs) { float r = fs.last() + 0.5; return r; }
array<int> xs = [2, 7, 9]; array<float> fs = [1.0, 2.0];
to_string(at_ends(xs)) + " " + to_string(popped(xs)) + " " + to_string(floats(fs));
)JAI", "920 102 2.5", "back, front, index_of, pop, last through a reference");
		});

		test("a_typed_maps_other_reads_keep_the_general_form_and_their_texts", [this]() {
			// a default of another kind, a get with no default and an untyped map are not proven; a deduction reads no type off get
			three(R"JAI(
float other_default(map<string, int>& m, string k) { float c = m.get(k, 0.5) + 1; return c; }
bool no_default(map<string, int>& m, string k) { return m.get(k) == null; }
int untyped(var& m, string k) { int c = m.get(k, 0) + 1; return c; }
string deduced(map<string, int>& m) { auto c = m.get("a", 0); c = "text"; return c; }
map<string, int> text = {"a": 4};
var open = {"a": 4};
to_string(other_default(text, "a")) + " " + to_string(other_default(text, "z")) + " " + to_string(no_default(text, "z")) + " " + to_string(untyped(open, "a")) + " " + deduced(text);
)JAI", "5.0 1.5 true 5 text", "other defaults, no default, an untyped map, a deduction");
			// a missing key on the subscript read, a pop of an empty array and a wrong kind stored through an untyped view raise what they raised
			three(R"JAI(
int read(map<string, int>& m, string k) { int c = m[k] + 1; return c; }
map<string, int> text = {"a": 4};
read(text, "z");
)JAI", run_on(mode::interp, "map<string, int> text = {\"a\": 4}; var c = text[\"z\"]; c;", true).text, "a missing key on the subscript read");
			three(R"JAI(
int popped(array<int>& xs) { int p = xs.pop() + 1; return p; }
array<int> none = [];
popped(none);
)JAI", run_on(mode::interp, "array<int> none = []; var p = none.pop() + 1; p;", true).text, "a pop of an empty array");
			three(R"JAI(
int read(map<string, int>& m, string k) { int c = m.get(k, 0) + m[k]; return c; }
map<string, int> text = {"a": 4};
void poke(var& view) { view["a"] = "wrong"; }
string raised = "";
try { poke(text); } catch (e) { raised = "refused"; }
raised + " " + to_string(read(text, "a"));
)JAI", "refused 8", "a wrong kind stored through an untyped view");
		});

		test("a_reload_that_declares_the_map_with_another_value_type_keeps_every_backend_on_one_answer", [this]() {
			// the first unit's reader was compiled with typed rows over map<string, int>; the second unit declares the name again with float
			// values and adds a reader of its own: what each reader answers is the same on every backend, proofs on and off
			auto run = [](mode m, bool proofs) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
				if (m == mode::reference) { e->vm_reference_mode(true); }
				stdlib::register_all(*e);
				if (!proofs) { e->type_proofs(false); }
				std::string text;
				try {
					text = e->execute("map<string, int> counts = {\"a\": 4}; int read(string k) { int c = counts.get(k, 0) + 1; int d = counts[k] * 2; return c * 100 + d; } to_string(read(\"a\"));").to_string();
					text += " " + e->execute("map<string, float> counts = {\"a\": 1.25}; float read_float(string k) { float c = counts.get(k, 0.5) + 1.0; return c; } to_string(read(\"a\")) + \" \" + to_string(read_float(\"a\"));").to_string();
				} catch (const std::exception& ex) { text += std::string(" throw:") + ex.what(); }
				return text;
			};
			for (bool proofs : { true, false }) {
				const std::string interp = run(mode::interp, proofs);
				check_true(interp.rfind("508 ", 0) == 0 && interp.find("throw:") == std::string::npos, "both units ran: " + interp);
				check_eq(interp, run(mode::vm, proofs), proofs ? "the vm" : "the vm (proofs off)");
				check_eq(interp, run(mode::reference, proofs), proofs ? "the reference mode" : "the reference mode (proofs off)");
			}
		});

		test("the_proof_changes_no_diagnostic", [this]() {
			// a by-value parameter overwritten with a builtin's result loads as it did; the lost-write analysis never reads the proof
			three(R"JAI(
void f(string s) { s = s.substr(1); }
int g(string s) { int k = s.find("a"); k = s.count("b"); return k; }
f("abc");
g("abcb");
)JAI", "2", "a store of a builtin result");
		});

		test("a_typed_maps_keys_and_values_are_arrays_of_its_key_and_value_types", [this]() {
			// keys() and values() return array<K> and array<V>: an auto takes that type, its elements prove as a typed array's, and the
			// array is a copy the map never sees; a var side, a var map and an enum's own table give the untyped array they gave
			three(R"JAI(
int COPIES = 0;
class Unit { int hp = 1; Unit() {} Unit(int h) : hp(h) {} Unit(const Unit& o) : hp(o.hp) { COPIES += 1; } }
enum Color { Red, Green }
int doubled(map<string, int> m) { auto vs = m.values(); int r = 0; for (int i = 0; i < vs.size(); ++i) { r += vs[i] * 2; } return r; }
int keyed(map<int, string> m) { auto ks = m.keys(); int r = 0; for (int i = 0; i < ks.size(); ++i) { r += ks[i] * 10; } return r; }
map<string, int> m = {"b": 2, "a": 1};
auto vs = m.values();
vs[0] = 10;
vs.push(3);
auto ws = vs;
ws.push(4);
auto ks = m.keys();
ks.push("c");
map<string, Unit> units = {"a": Unit(5), "b": Unit(6)};
COPIES = 0;
auto us = units.values();
us[0].hp = 9;
map<string, map<string, int>> nested = {"x": {"y": 1}};
auto inner = nested.values();
inner[0]["z"] = 2;
auto deep = inner[0].values();
var open = {"a": 1};
auto ov = open.values();
ov.push("s");
var held = m;
var hv = held.values();
map<string, var> mixed = {"a": 1, "b": "two"};
string out = reflect::type_name(vs) + " " + to_string(vs) + " " + to_string(ws.size()) + " " + reflect::type_name(ks) + " " + to_string(ks) + " " + to_string(m) + "; ";
out += reflect::type_name(us) + " " + to_string(COPIES) + " " + to_string(us[0].hp) + " " + to_string(units["a"].hp) + "; ";
out += reflect::type_name(inner) + " " + to_string(nested["x"].size()) + " " + reflect::type_name(deep) + "; ";
out += reflect::type_name(ov) + " " + to_string(ov) + " " + reflect::type_name(hv) + " " + reflect::type_name(mixed.values()) + " " + reflect::type_name(mixed.keys()) + " " + reflect::type_name(Color.values()) + " " + to_string(Color.values()) + "; ";
out + to_string(doubled(m)) + " " + to_string(keyed({2: "b", 1: "a"}));
)JAI", "array<int> [10, 2, 3] 4 array<string> [\"a\", \"b\", \"c\"] {\"a\": 1, \"b\": 2}; array<Unit> 2 9 5; array<map<string,int>> 1 array<int>; "
			       "array [1, \"s\"] array<int> array array<string> array [Green, Red]; 6 30", "keys() and values() of typed, nested, var and enum maps");
			// a store of another kind fails the load, and raises at run time through a var, with the texts a spelled array gives
			for (const char* store : { "vs.push(\"x\");", "vs[0] = \"x\";", "var x = \"x\"; vs.push(x);" }) {
				const std::string tail = std::string("\n") + store + "\nvs;";
				three("map<string, int> m = {\"a\": 1};\nauto vs = m.values();" + tail,
				      run_on(mode::interp, "map<string, int> m = {\"a\": 1};\narray<int> vs = m.values();" + tail, true).text, std::string("auto vs = m.values(); ") + store);
			}
			three("map<int, string> m = {1: \"a\"};\nauto ks = m.keys();\nks.push(\"x\");",
			      run_on(mode::interp, "map<int, string> m = {1: \"a\"};\narray<int> ks = m.keys();\nks.push(\"x\");", true).text, "auto ks = m.keys(); ks.push(\"x\")");
		});

		test("a_strings_pieces_are_an_array_of_strings", [this]() {
			// explode, split, utf8_chars, lines and partition make an array<string>: an auto takes it, a proven array receiver as a spelled
			// array<string> is, and a store of another kind fails the load as the spelled one's does; a var receiver's stays open
			three(R"JAI(
int counted(string s) { auto parts = s.explode(" "); int r = parts.size() * 2; return r; }
int lined(string s) { auto rows = s.lines(); int r = rows.size() * 3; return r; }
string s = "ab cd\nef";
auto a = s.explode(" "); auto b = s.split(" "); auto c = s.utf8_chars(); auto d = s.lines(); auto e = s.partition(" ");
var open = "x y";
auto o = open.explode(" ");
`${reflect::type_name(a)} ${reflect::type_name(b)} ${reflect::type_name(c)} ${reflect::type_name(d)} ${reflect::type_name(e)} ${reflect::type_name(o)} ${counted(s)} ${lined(s)}`;
)JAI", "array<string> array<string> array<string> array<string> array<string> array<string> 4 6", "the pieces' arrays");
			for (const char* call : { "explode(\" \")", "split(\" \")", "utf8_chars()", "lines()", "partition(\" \")" }) {
				const std::string tail = std::string(call) + ";\nv.push(5);\nv;";
				three("string s = \"a b\";\nauto v = s." + tail, run_on(mode::interp, "string s = \"a b\";\narray<string> v = s." + tail, true).text, std::string("auto v = s.") + call + "; v.push(5)");
			}
		});
	}
};

}

using builtin_result_proof_tests = jai::foundry::tests::builtin_result_proof_tests;
FOUNDRY_REGISTER(builtin_result_proof_tests)
