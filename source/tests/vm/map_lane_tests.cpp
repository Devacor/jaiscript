// Map stores, reads and probes across every key kind: the interpreter, the vm (proofs on and off), the vm's reference mode and, where the
// build carries the lever, the vm with injected misses print one text. A store into a map the checker proves, or into one an unproven
// container turns out to be at run time, reads its value, container and key once (vm_backend::map_store_row); everything else is the
// general store's.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <new>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class map_lane_tests : public suite {
public:
	map_lane_tests() : suite("Map Lane") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };

	static std::string run_on(form a_form, const std::vector<std::string>& a_steps, uint32_t a_miss_every = 0, size_t a_cap = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		std::string result;
		for (size_t i = 0; i < a_steps.size(); ++i) {
			if (i == 1 && a_cap) { e->memory_cap(a_cap); }
			try { result += e->execute(a_steps[i]).to_string(); }
			catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
			result += "\n";
		}
		return result;
	}

	void agrees(const std::vector<std::string>& a_steps, const std::string& a_expected, const std::string& a_what) {
		const std::string interp = run_on(form::interpreter, a_steps);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, run_on(form::vm, a_steps), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_steps), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_steps), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_on(form::vm, a_steps, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	static constexpr const char* k_classes = R"JAI(
enum Color { red, green, blue }
class P { int v = 0; P(int a) { v = a; } int operator<=>(P o) { return v - o.v; } }
0;)JAI";

	void forge_tests() override {
		test("stores_through_an_unproven_container_take_every_key_kind", [this]() {
			agrees({ k_classes, R"JAI(
function fill(var& m, var& keys) { var n = 0; for (var& k : keys) { n = n + 1; m[k] = n; } return n; }
function fill_float(var& m, var& keys) { for (var& k : keys) { var x = 0.5; m[k] = x; } }
function fill_bool(var& m, var& keys) { for (var& k : keys) { var b = true; m[k] = b; } }
function fill_text(var& m, var& keys) { for (var& k : keys) { var s = "v"; m[k] = s; } }
function used(var& m, var& k) { var v = 9; var r = (m[k] = v); return r; }
function fold(var& m, int n) { for (int i = 0; i < n; ++i) { var c = i; m[i * 2 + 1] = c; } }
function lit(var& m) { var c = 7; m["lit"] = c; m[3] = 8; m[Color.blue] = 2.5; }
function local_map() { var m = {}; for (int i = 0; i < 6; ++i) { var c = i * i; m[i % 4] = c; } return to_string(m); }
string out = "";
var keys = [3, -1, 0, 3, "short", "a much longer key than sixteen bytes", "short", 1.5, -0.0, 0.0, math::nan, -math::nan, true, false, 'c', "c", Color.green, Color.red, P(2), P(1), P(2)];
var m = {};
out += to_string(fill(m, keys)) + " " + to_string(m.size()) + "|";
string walk = "";
for (auto [k, v] : m) { walk += to_string(v) + ","; }
out += walk + "|";
var f = {}; fill_float(f, keys);
var b = {}; fill_bool(b, keys);
var t = {}; fill_text(t, keys);
out += to_string(f.size()) + " " + to_string(b.size()) + " " + to_string(t.size()) + " " + to_string(t["short"]) + "|";
var k1 = "short";
out += to_string(used(m, k1)) + " " + to_string(m["short"]) + "|";
var fm = {}; fold(fm, 5); lit(fm);
out + to_string(fm) + "|" + local_map();
)JAI" }, "0\n21 14|2,18,17,4,10,8,12,6,16,7,14,13,20,21,|14 14 14 v|9 9|{1: 0, blue: 2.5, 3: 8, 5: 2, 7: 3, 9: 4, \"lit\": 7}|{0: 16, 1: 25, 2: 4, 3: 9}\n", "unproven containers");
		});

		test("stores_into_a_proven_map_take_every_key_and_value_kind", [this]() {
			agrees({ k_classes, R"JAI(
function ii(map<int, int>& m, int n) { for (int i = 0; i < n; ++i) { int c = i * 3; m[i % 7] = c; } }
function ss(map<string, string>& m, array<string>& keys) { for (string& k : keys) { string v = k + "!"; m[k] = v; } }
function is(map<int, string>& m, int n) { for (int i = 0; i < n; ++i) { string v = "n" + to_string(i); m[i * 2 + 1] = v; } }
function sf(map<string, float>& m, array<string>& keys) { int one = 1; for (string& k : keys) { m[k] = one; } }
function fi(map<float, int>& m) { float k = 2.0; m[k] = 1; float z = -0.0; m[z] = 2; m[0.0] = 3; m[math::nan] = 4; float q = -math::nan; m[q] = 5; }
function bi(map<bool, int>& m) { bool t = true; m[t] = 1; m[false] = 2; m[t] = 3; }
function ci(map<char, int>& m) { char c = 'x'; m[c] = 1; m['y'] = 2; }
function ei(map<Color, int>& m) { Color c = Color.green; m[c] = 1; m[Color.red] = 2; m[c] = 3; }
function pi(map<P, int>& m) { m[P(4)] = 1; m[P(2)] = 2; m[P(4)] = 3; }
function sv(map<string, var>& m) { var x = 1; m["a"] = x; var y = "two"; m["b"] = y; m["c"] = 3.5; }
function ia(map<int, array<int>>& m) { array<int> a = [1, 2]; m[1] = a; m[2] = [3]; }
function result_used(map<int, string>& m) -> string { string v = "r"; string r = (m[5] = v); return r + to_string(m[5]); }
map<int, int> a = {}; ii(a, 20);
array<string> keys = ["b", "a", "a much longer key than sixteen bytes", "c", "a"];
map<string, string> b = {}; ss(b, keys);
map<int, string> c = {}; is(c, 4);
map<string, float> d = {}; sf(d, keys);
map<float, int> e = {}; fi(e);
map<bool, int> g = {}; bi(g);
map<char, int> h = {}; ci(h);
map<Color, int> j = {}; ei(j);
map<P, int> k = {}; pi(k);
string pw = "";
for (auto& [pk, pv] : k) { pw += to_string(pk.v) + ":" + to_string(pv) + " "; }
map<string, var> l = {}; sv(l);
map<int, array<int>> n = {}; ia(n);
to_string(a) + "|" + to_string(b) + "|" + to_string(c) + "|" + to_string(d) + "|" + to_string(e.size()) + " " + to_string(e[0.0]) + " " + to_string(e[math::nan]) + "|" +
	to_string(g) + " " + to_string(h) + " " + to_string(j) + " " + pw + "|" + to_string(l) + " " + to_string(n) + " " + result_used(c);
)JAI" }, "0\n{0: 42, 1: 45, 2: 48, 3: 51, 4: 54, 5: 57, 6: 39}|{\"a\": \"a!\", \"a much longer key than sixteen bytes\": \"a much longer key than sixteen bytes!\", \"b\": \"b!\", \"c\": \"c!\"}|{1: \"n0\", 3: \"n1\", 5: \"n2\", 7: \"n3\"}|{\"a\": 1.0, \"a much longer key than sixteen bytes\": 1.0, \"b\": 1.0, \"c\": 1.0}|3 3 5|{false: 2, true: 3} {'x': 1, 'y': 2} {red: 2, green: 3} 2:2 4:3 |{\"a\": 1, \"b\": \"two\", \"c\": 3.5} {1: [1, 2], 2: [3]} rr\n", "proven maps");
		});

		test("a_store_a_map_refuses_and_a_missing_key_keep_their_texts", [this]() {
			agrees({ R"JAI(
function wrong_key(map<string, int>& m) -> string { try { var k = 1; m[k] = 1; return "stored"; } catch (e) { return "" + e; } }
function wrong_value(map<int, int>& m) -> string { try { var v = "x"; m[1] = v; return "stored"; } catch (e) { return "" + e; } }
function wrong_float_key(map<float, int>& m) -> string { try { var k = 2; m[k] = 1; return "stored"; } catch (e) { return "" + e; } }
function int_into_float(map<int, float>& m) -> string { int v = 3; m[1] = v; return to_string(m); }
function missing(var& m) -> string { try { var k = "nope"; var c = m[k] + 1; return to_string(c); } catch (e) { return "" + e; } }
function missing_typed(map<int, int>& m) -> string { try { int k = 99; int c = m[k] + 1; return to_string(c); } catch (e) { return "" + e; } }
function get_default(var& m) -> string { var k = "nope"; return to_string(m.get(k, 41) + 1); }
map<string, int> a = {}; map<int, int> b = {}; map<float, int> c = {}; map<int, float> d = {}; var u = {"x": 1};
wrong_key(a) + " | " + wrong_value(b) + " | " + wrong_float_key(c) + " | " + int_into_float(d) + " | " + missing(u) + " | " + missing_typed(b) + " | " + get_default(u) + " | " + to_string(a) + to_string(b);
)JAI" }, "Cannot use 'int' as a key of type 'string' | Cannot assign 'string' to element of type 'int' | Cannot use 'int' as a key of type 'float' | {1: 3.0} | Key \"nope\" not found in map | Key 99 not found in map | 42 | {}{}\n", "refusals");
		});

		test("stores_while_walking_after_erases_and_clears_keep_the_key_order", [this]() {
			agrees({ R"JAI(
function grow_while_walking(var& m) -> string { string s = ""; for (auto [k, v] : m) { s += to_string(k) + ","; if (k < 40) { var c = v + 1; m[k + 25] = c; } if (k % 3 == 0) { m.remove(k + 1); } } return s; }
function typed_walk(map<int, int>& m) -> string { string s = ""; for (auto [k, v] : m) { s += to_string(k) + ","; if (k < 40) { int c = v + 1; m[k + 25] = c; } if (k % 3 == 0) { m.remove(k + 1); } } return s; }
function refill(var& m, int n) { m.clear(); for (int i = n; i > 0; --i) { var c = i; m[i * 7 % 11] = c; } }
function text_refill(map<string, int>& m, int n) { m.clear(); for (int i = 0; i < n; ++i) { int c = i; m["k" + to_string(i % 5)] = c; } }
var m = {};
for (int i = 0; i < 12; ++i) { m[i] = i; }
map<int, int> t = {};
for (int i = 0; i < 12; ++i) { t[i] = i; }
string out = grow_while_walking(m) + " " + to_string(m.size()) + "|" + typed_walk(t) + " " + to_string(t.size()) + "|";
refill(m, 9);
out += to_string(m) + "|";
for (int i = 0; i < 11; i += 2) { m.remove(i); }
refill(m, 4);
out += to_string(m) + "|";
map<string, int> w = {};
text_refill(w, 9);
w.remove("k2");
text_refill(w, 3);
out + to_string(w);
)JAI" }, "0,2,3,5,6,8,9,11,25,27,30,33,36,50,52,55,58,61, 18|0,2,3,5,6,8,9,11,25,27,30,33,36,50,52,55,58,61, 18|{1: 8, 2: 5, 3: 2, 5: 7, 6: 4, 7: 1, 8: 9, 9: 6, 10: 3}|{3: 2, 6: 4, 7: 1, 10: 3}|{\"k0\": 0, \"k1\": 1, \"k2\": 2}\n", "walks");
		});

		test("a_reload_of_a_key_class_rekeys_what_the_stores_put", [this]() {
			agrees({ R"JAI(
class K { int v = 0; K(int a) { v = a; } bool operator<(K o) { return v < o.v; } }
var m = {};
function put(var& target, int from, int n) { for (int i = from; i < from + n; ++i) { var c = i; target[K(i)] = c; } }
function walk() -> string { string s = ""; for (auto& [k, v] : m) { s += to_string(k.v) + ":" + to_string(v) + " "; } return s; }
put(m, 0, 6);
walk();)JAI", "class K { int v = 0; K(int a) { v = a; } bool operator<(K o) { return v > o.v; } }\nput(m, 4, 4);\nwalk();",
				"class K { int v = 0; K(int a) { v = a; } int hash() { return v % 2; } bool operator==(K o) { return v % 4 == o.v % 4; } }\nput(m, 9, 1);\nwalk();" },
				"0:0 1:1 2:2 3:3 4:4 5:5 \n7:7 6:6 5:5 4:4 3:3 2:2 1:1 0:0 \n6:6 4:4 7:7 5:9 \n", "reload");
		});

		test("parallel_reads_of_a_map_agree", [this]() {
			agrees({ R"JAI(
function main() -> string {
	map<string, int> m = {"a": 1, "b": 2, "c": 3};
	var u = {1: 10, 2: 20};
	array<string> keys = [];
	array<int> ik = [];
	for (int i = 0; i < 64; ++i) { keys.push(i % 4 == 3 ? "zz" : (i % 4 == 0 ? "a" : (i % 4 == 1 ? "b" : "c"))); ik.push(i % 3); }
	array<int> out(64, 0);
	array<int> out2(64, 0);
	parallel_for (auto& k, auto& o : keys, out) { o = m.get(k, 10) + (m.has(k) ? m[k] : 0); }
	parallel_for (auto& k, auto& o : ik, out2) { o = u.get(k, 5) + (u.contains(k) ? u[k] : 0); }
	int s = 0;
	for (int v : out) { s += v; }
	for (int v : out2) { s += v; }
	return to_string(s) + " " + to_string(m) + to_string(u);
}
main();)JAI" }, "1722 {\"a\": 1, \"b\": 2, \"c\": 3}{1: 10, 2: 20}\n", "parallel");
		});

		test("a_map_growing_past_the_memory_cap_stops_at_the_same_store", [this]() {
			const std::vector<std::string> steps = { R"JAI(
map<int, int> G = {};
var U = {};
map<string, string> T = {};
function fill(map<int, int>& m, int n) { for (int i = 0; i < n; ++i) { int c = i; m[i * 3] = c; } }
function fill_open(var& m, int n) { for (int i = 0; i < n; ++i) { var c = i; m[i * 3] = c; } }
function fill_text(map<string, string>& m, int n) { for (int i = 0; i < n; ++i) { string k = "k" + to_string(i); m[k] = k; } }
function capped(int n) -> string { try { fill(G, n); } catch (e) { return "caught|" + e + "|" + to_string(G.size()); } return "no cap " + to_string(G.size()); }
function capped_open(int n) -> string { try { fill_open(U, n); } catch (e) { return "caught|" + e + "|" + to_string(U.size()); } return "no cap " + to_string(U.size()); }
function capped_text(int n) -> string { try { fill_text(T, n); } catch (e) { return "caught|" + e + "|" + to_string(T.size()); } return "no cap " + to_string(T.size()); }
0;)JAI", "capped(50);", "capped(1000000);", "capped_open(1000000);", "capped_text(1000000);" };
			// the backends charge their own storage, so the vm's reference mode is the vm's oracle; the interpreter only raises the cap too
			const std::string reference = run_on(form::vm_reference, steps, 0, 262144);
			check_eq(reference, run_on(form::vm, steps, 0, 262144), "the vm");
			check_eq(reference, run_on(form::vm_unproven, steps, 0, 262144), "the vm without proofs");
			check(reference.find("caught|Script memory cap exceeded") != std::string::npos, "the cap raised and was caught: " + reference);
			check(run_on(form::interpreter, steps, 0, 262144).find("caught|Script memory cap exceeded") != std::string::npos, "and on the interpreter");
		});

		test("a_store_after_a_get_that_missed_inserts_the_key_once", [this]() {
			// the get remembers its miss (the key's hash) and the store of the same key right after it inserts under that hash; another map's
			// miss, a store between, a char and its one-character string, keys past sixteen bytes, floats and a growing map keep their rules
			agrees({ R"JAI(
function count_words(var& m, var& words) { for (var& w : words) { var c = m.get(w, 0) + 1; m[w] = c; } return m.size(); }
function count_typed(map<string, int>& m, array<string>& words) -> int { for (string& w : words) { m[w] = m.get(w, 0) + 1; } return m.size(); }
function count_ints(map<int, int>& m, int n) -> int { for (int i = 0; i < n; ++i) { int k = (i * 7) % 13; m[k] = m.get(k, 0) + 1; } return m.size(); }
function cross(var& a, var& b) -> string { var q = "q"; var x = "x"; var g1 = a.get(q, 0); var g2 = b.get(x, 0); a[x] = 5; return to_string(a) + to_string(b); }
function moved(var& a) -> string { var k = "k"; var g = a.get(k, 0); a["other"] = 1; a[k] = 2; a.remove("other"); var g2 = a.get(k, 0); a.remove(k); a[k] = 3; return to_string(a); }
function char_then_text(var& a) -> string { var c = 'c'; var g = a.get(c, 0); var s = "c"; a[s] = 7; return to_string(a.size()) + to_string(a); }
function floats(var& a) -> string { var f = 1.5; var g = a.get(f, 0); a[f] = 1; var z = -0.0; var g2 = a.get(0.0, 0); a[z] = 2; var n = math::nan; var g3 = a.get(n, 0); a[n] = 3; a[-math::nan] = 4; return to_string(a.size()); }
function grows(var& a) -> string { for (int i = 0; i < 200; ++i) { var k = "key" + to_string(i % 150); var c = a.get(k, 0) + 1; a[k] = c; } int s = 0; for (auto [k, v] : a) { s += v; } return to_string(a.size()) + " " + to_string(s); }
function long_keys(var& a) -> string { for (int i = 0; i < 40; ++i) { var k = "a long key of more than sixteen bytes " + to_string(i % 9); var c = a.get(k, 0) + 1; a[k] = c; } return to_string(a.size()) + " " + to_string(a["a long key of more than sixteen bytes 3"]); }
var words = ["the", "cat", "the", "a much longer word than sixteen", "hat", "cat", "the", "a much longer word than sixteen", 'x', "x"];
array<string> tw = ["b", "a", "b", "c", "a", "b"];
var m = {}; map<string, int> t = {}; map<int, int> ints = {};
string out = to_string(count_words(m, words)) + to_string(m) + "|" + to_string(count_typed(t, tw)) + to_string(t) + "|" + to_string(count_ints(ints, 40)) + to_string(ints) + "|";
var a = {"x": 1}; var b = {};
out += cross(a, b) + "|";
var c = {}; out += moved(c) + "|";
var d = {}; out += char_then_text(d) + "|";
var e = {}; out += floats(e) + "|";
var g = {}; out += grows(g) + "|";
var h = {}; out += long_keys(h) + "|";
m.clear(); out += to_string(count_words(m, words)) + to_string(m);
out;
)JAI" }, "5{\"a much longer word than sixteen\": 2, \"cat\": 2, \"hat\": 1, \"the\": 3, 'x': 2}|3{\"a\": 2, \"b\": 3, \"c\": 1}|13{0: 4, 1: 3, 2: 3, 3: 3, 4: 3, 5: 3, 6: 3, 7: 3, 8: 3, 9: 3, 10: 3, 11: 3, 12: 3}|{\"x\": 5}{}|{\"k\": 3}|1{\"c\": 7}|3|150 200|9 5|5{\"a much longer word than sixteen\": 2, \"cat\": 2, \"hat\": 1, \"the\": 3, 'x': 2}\n", "a remembered miss");
		});

		test("a_remembered_miss_whose_insert_grows_the_map_takes_its_slot_after_the_growth", [this]() {
			// the index doubles when an insert passes 7/8 of it (4 slots hold 3, 8 hold 7, 16 hold 14): the store after the get is that insert
			agrees({ R"JAI(
function boundary(var& m, int n) -> string { for (int i = 0; i < n; ++i) { var c = i; m[i] = c; } var k = 1000; var g = m.get(k, -1); m[k] = g; string s = ""; for (auto [key, v] : m) { s += to_string(key) + ","; } return to_string(m.size()) + " " + to_string(m[1000]) + " " + to_string(m.has(n - 1)) + " " + s; }
function text_boundary(var& m, int n) -> string { for (int i = 0; i < n; ++i) { var c = i; m["k" + to_string(i)] = c; } var k = "new"; var g = m.get(k, -1); m[k] = g; return to_string(m.size()) + " " + to_string(m["new"]) + " " + to_string(m.has("k0")); }
var a = {}; var b = {}; var c = {}; var d = {}; var e = {}; var f = {};
boundary(a, 3) + "|" + boundary(b, 7) + "|" + boundary(c, 14) + "|" + text_boundary(d, 3) + "|" + text_boundary(e, 7) + "|" + text_boundary(f, 14);
)JAI" }, "4 -1 true 0,1,2,1000,|8 -1 true 0,1,2,3,4,5,6,1000,|15 -1 true 0,1,2,3,4,5,6,7,8,9,10,11,12,13,1000,|4 -1 true|8 -1 true|15 -1 true\n", "growth at the store");
		});

		test("a_reference_to_an_entry_takes_the_entry_its_lookup_found", [this]() {
			// a reference made from a lookup's entry reads and writes it after other inserts and erases, over every key kind; its own entry's erase
			// or the map's clear leaves the removed-entry text
			agrees({ R"JAI(
enum Color { red, green, blue }
class P { int v = 0; P(int a) { v = a; } int operator<=>(P o) { return v - o.v; } }
function through(var& m, var& keys) -> string {
	string s = "";
	for (var& k : keys) {
		var& r = m[k];
		r = r + 1;
		m[100] = 1;
		m.remove(100);
		s += to_string(m[k]) + ",";
	}
	return s;
}
function typed(map<int, array<int>>& m, int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 5; if (m.contains(k)) { array<int>& b = m[k]; b.push(i); for (int x : b) { s += x; } } } return s; }
function gone(map<string, int>& m) -> string { int& r = m["a"]; r = 5; m.remove("a"); try { int x = r + 1; return "read " + to_string(x); } catch (e) { return "" + e; } }
function cleared(map<string, int>& m) -> string { int& r = m["b"]; m.clear(); m["b"] = 9; try { return to_string(r); } catch (e) { return "" + e; } }
var keys = [3, "short", "a much longer key than sixteen bytes", 1.5, -0.0, math::nan, true, 'c', Color.green, P(2)];
var m = {};
for (var& k : keys) { m[k] = 10; }
string out = through(m, keys) + "|";
map<int, array<int>> t = {}; for (int i = 0; i < 5; i += 2) { t[i] = []; }
out += to_string(typed(t, 20)) + " " + to_string(t) + "|";
map<string, int> g = {"a": 1}; out += gone(g) + "|";
map<string, int> c = {"b": 1}; out += cleared(c);
out;
)JAI" }, "11,11,11,11,11,11,11,11,11,11,|210 {0: [0, 5, 10, 15], 2: [2, 7, 12, 17], 4: [4, 9, 14, 19]}|Reference to a removed map entry|Reference to a removed map entry\n", "entry references");
		});

		// a number or a bool over one of its own kind is written where the entry holds it; everything else is the store it was
		test("a_store_over_an_entry_that_is_there", [this]() {
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; } enum E { lo, hi } class D { int i = 0; D(int a) { i = a; } }";
			struct store_row { std::string what, expected, source; };
			const std::vector<store_row> stores = {
				{ "a number over a number", "6 2.5 true z \n", "map<string,int> a; map<string,float> b; map<string,bool> c; map<string,char> d; for (int i = 0; i < 3; ++i) { a[\"k\"] = i * 3; b[\"k\"] = 0.5 + i; c[\"k\"] = i > 1; d[\"k\"] = 'z'; } say(a[\"k\"]); say(b[\"k\"]); say(c[\"k\"]); say(d[\"k\"]);" },
				{ "an int into a float entry", "2.0 1 \n", "map<string,float> b; for (int i = 0; i < 3; ++i) { b[\"k\"] = i; } say(b[\"k\"]); say(b.size());" },
				{ "an enum's value and an int", "1 hi 1 \n", "map<string,var> m; m[\"k\"] = 1; m[\"k\"] = E::hi; say(m[\"k\"] == E::hi ? 1 : 0); say(`${m[\"k\"]}`); m[\"k\"] = 1; say(m[\"k\"]);" },
				{ "a map of an enum", "hi 2 \n", "map<string,E> m; for (int i = 0; i < 3; ++i) { m[\"k\"] = E::lo; m[\"j\"] = E::hi; m[\"k\"] = E::hi; } say(`${m[\"k\"]}`); say(m.size());" },
				{ "the result used", "4 4 \n", "map<string,int> m; int r = 0; for (int i = 0; i < 5; ++i) { r = (m[\"k\"] = i); } say(r); say(m[\"k\"]);" },
				{ "a copy", "0 2 \n", "map<string,int> a; a[\"k\"] = 0; auto b = a; for (int i = 0; i < 3; ++i) { b[\"k\"] = i; } say(a[\"k\"]); say(b[\"k\"]);" },
				{ "a reference to the entry", "2 7 \n", "map<string,int> a; a[\"k\"] = 0; int& r = a[\"k\"]; for (int i = 0; i < 3; ++i) { a[\"k\"] = i; } say(r); r = 7; say(a[\"k\"]);" },
				{ "a var entry of each kind", "1 2.5 true x 3 \n", "map<string,var> m; for (var v : [1, 2.5, true, \"x\", 3]) { m[\"k\"] = v; say(m[\"k\"]); }" },
				{ "an object in a var entry", "4 1 \n", "map<string,var> m; D d = D(4); m[\"k\"] = d; d.i = 5; say(m[\"k\"].i); m[\"k\"] = 1; say(m[\"k\"]);" },
				{ "int keys in a loop", "10 45 \n", "map<int,int> m; for (int j = 0; j < 3; ++j) { for (int i = 0; i < 10; ++i) { m[i] = i; } } int s = 0; for (auto [k, v] : m) { s += v; } say(m.size()); say(s);" },
				{ "a refused key that is there", "caught 1 \n", "map<E,int> m; m[E::lo] = 1; var k = 0; try { m[k] = 5; } catch (e) { say(\"caught\"); } say(m[E::lo]);" },
				{ "an int in a var for a float key", "Cannot use 'int' as a key of type 'float' 1 1 \n", "map<float,int> m; m[1.0] = 1; var k = 1; try { m[k] = 5; } catch (e) { say(e); } say(m[1.0]); say(m.size());" },
				{ "a bool in a var for an int key", "Cannot use 'bool' as a key of type 'int' 1 1 \n", "map<int,int> m; m[1] = 1; var k = true; try { m[k] = 5; } catch (e) { say(e); } say(m[1]); say(m.size());" },
				{ "a char for a string key", "5 1 \n", "map<string,int> m; m[\"k\"] = 1; var k = 'k'; m[k] = 5; say(m[\"k\"]); say(m.size());" },
				{ "a refused value", "caught 1 \n", "map<string,int> m; m[\"k\"] = 1; var v = \"x\"; try { m[\"k\"] = v; } catch (e) { say(\"caught\"); } say(m[\"k\"]);" },
			};
			for (const auto& [what, expected, source] : stores) {
				agrees({ head + "\n" + source + "\no;" }, expected, what);
				agrees({ head + "\nvoid run() { " + source + " }\nrun();\no;" }, expected, what + ", in a body");
			}
		});

		// a map's has, contains and get under a key the checker knows to be the map's own enum's ask it nothing; any other key is still asked
		test("a_key_of_the_maps_own_enum", [this]() {
			const std::string head = R"JAI(enum T { a, b, c } enum U { p, q } enum_flags F { x, y, z } namespace N { enum T { p, q } T one() { return T::q; } } map<T, int> m = {T::a: 1, T::b: 2}; string o = ""; void say(var v) { o += `${v} `; })JAI";
			struct key_row { std::string what, expected, declarations, body; };
			const std::vector<key_row> rows = {
				{ "a parameter's, a field's, an element's, a result's and a constant's key", "2 false 2 2 2 -1 2 1 true 2 false 2 2 2 2 -1 1 true 2 false 2 2 2 -1 2 1 false \n",
				  R"JAI(class K { T k = T::b; T& r() { return k; } T v() { return k; } } T give(int i) { return i % 2 == 0 ? T::b : T::c; } int look(map<T, int>& r, T k) { return r.get(k, -1); } bool has(T k) { return m.contains(k) && m.has(k); })JAI",
				  R"JAI(K k; array<T> ks = [T::c, T::b]; const T fixed = T::a; for (int i = 0; i < 3; ++i) { say(look(m, T::b)); say(has(T::c)); say(m.get(k.k, -1)); say(m.get(k.r(), -1)); say(m.get(k.v(), -1)); say(m.get(ks[i % 2], -1)); say(m.get(give(i), -1)); say(m.get(fixed, -1)); say(m.contains(cast<T>(i))); })JAI" },
				{ "a walk's keys", "107 \n",
				  R"JAI()JAI",
				  R"JAI(int n = 0; map<string, T> names = {"a": T::a, "c": T::c}; for (auto& [w, k] : names) { n += m.get(k, 100); } for (auto& e : m) { n += m.get(e.first, 1000); } for (auto [k, v] : m) { n += m.get(k, 10000); } say(n);)JAI" },
				{ "what the map holds", "text none 1.5 0.5 q null 7 3 [1, 2] [] 4 9 1 text none 1.5 0.5 q null 7 3 [1, 2] [] 4 9 1 \n",
				  R"JAI(class P { int v = 0; P(int a) { v = a; } })JAI",
				  R"JAI(map<T, string> s = {T::b: "text"}; map<T, float> f = {T::b: 1.5}; map<T, U> u = {T::b: U::q}; map<T, var> w = {T::b: null, T::c: 7}; map<T, array<int>> l = {T::b: [1, 2]}; map<T, P> p; p[T::b] = P(4); map<T, map<T, int>> mm; mm[T::b] = m; for (int i = 0; i < 2; ++i) { say(s.get(T::b, "none")); say(s.get(T::a, "none")); say(f.get(T::b, 0.5)); say(f.get(T::a, 0.5)); say(u.get(T::b, U::p)); say(w.get(T::b, 3)); say(w.get(T::c, 3)); say(w.get(T::a, 3)); say(l.get(T::b, [])); say(l.get(T::a, [])); say(p.get(T::b, P(9)).v); say(p.get(T::a, P(9)).v); say(mm.get(T::b, m).get(T::a, 0)); })JAI" },
				{ "a key asked before, between and after its store and its removal", "10 0 true false 10 1 true false 10 2 true false 5 false \n",
				  R"JAI()JAI",
				  R"JAI(for (int i = 0; i < 3; ++i) { say(m.get(T::c, 10)); m[T::c] = i; say(m.get(T::c, 10)); say(m.contains(T::c)); m.remove(T::c); say(m.contains(T::c)); } m.clear(); say(m.get(T::b, 5)); say(m.has(T::b));)JAI" },
				{ "flags joined", "4 -1 true false 4 -1 true false \n",
				  R"JAI()JAI",
				  R"JAI(map<F, int> f; f[F::x | F::y] = 4; for (int i = 0; i < 2; ++i) { say(f.get(F::y | F::x, -1)); say(f.get(F::x, -1)); say(f.contains(~F::z)); say(f.contains(F::z)); })JAI" },
				{ "an auto and a var that change", "2 2 -1 Cannot use 'int' as a key of type 'T' -1 Cannot use 'U' as a key of type 'T' -1 Cannot use 'int' as a key of type 'T' \n",
				  R"JAI()JAI",
				  R"JAI(auto k = T::b; var v = T::b; for (int i = 0; i < 4; ++i) { say(m.get(k, -1)); k = T::c; try { say(m.get(v, -1)); } catch (e) { say(e); } if (i == 1) { v = U::q; } else { v = i; } })JAI" },
				{ "another enum's value, an int and a namespace's enum of the same name", "2 Cannot use 'U' as a key of type 'T' Cannot use 'int' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'N::T' as a key of type 'T' Cannot use 'N::T' as a key of type 'T' 2 Cannot use 'U' as a key of type 'T' Cannot use 'int' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'N::T' as a key of type 'T' Cannot use 'N::T' as a key of type 'T' \n",
				  R"JAI(int by(var k) { return m.get(k, -1); } bool has(var k) { return m.contains(k); })JAI",
				  R"JAI(var other = U::q; var number = 1; for (int i = 0; i < 2; ++i) { try { say(by(T::b)); say(by(other)); } catch (e) { say(e); } try { say(by(number)); } catch (e) { say(e); } try { say(has(other)); } catch (e) { say(e); } try { say(m.get(N::one(), -1)); } catch (e) { say(e); } try { say(m.contains(N::one())); } catch (e) { say(e); } })JAI" },
				{ "a generic's parameter that names another enum", "2 2 2 2 6 Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' 2 2 2 2 6 Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' Cannot use 'U' as a key of type 'T' \n",
				  R"JAI(int look<K>(K k) { return m.get(k, -1); } int hidden<T>(T k) { return m.get(k, -1); } class Box<T> { T key; Box(T k) { key = k; } int look() { return m.get(key, -1); } bool has(T k) { return m.contains(k); } } int own<K>(map<K, int>& r, K k) { return r.get(k, -1); })JAI",
				  R"JAI(map<U, int> u; u[U::q] = 6; for (int i = 0; i < 2; ++i) { say(look(T::b)); say(hidden(T::b)); say(Box<T>(T::b).look()); say(own(m, T::b)); say(own(u, U::q)); try { say(look(U::q)); } catch (e) { say(e); } try { say(hidden(U::q)); } catch (e) { say(e); } try { say(Box<U>(U::q).look()); } catch (e) { say(e); } try { say(Box<U>(U::p).has(U::q)); } catch (e) { say(e); } })JAI" },
				{ "a reference whose var takes another map", "1202 2 Reference to a 'map<T,int>' now names a 'map<U,int>' Cannot pass map to parameter 'r' of 'look' (declared map<T,int>&) 203 3 Reference to a 'map<T,int>' now names a map keyed by an 'U' Reference to a 'map<T,int>' now names a map keyed by an 'U' Reference to a 'map<T,int>' now names a map keyed by an 'int' Reference to a 'map<T,int>' now names a map keyed by an 'int' 199 -1 Reference to a 'map<T,int>' now names an 'int' Reference to a 'map<T,int>' now names an 'int' \n",
				  R"JAI(map<U, int> u = {U::q: 6}; int past(var other) { var x = m; map<T, int>& r = x; int n = r.get(T::b, -1); x = other; return n * 100 + r.get(T::b, -1) + (r.contains(T::a) ? 1000 : 0); } int look(map<T, int>& r, T k) { return r.get(k, -1); })JAI",
				  R"JAI(array<var> others = [m, u, {T::b: 3}, {U::q: 4}, {1: 5}, {"x": 1}, 7]; for (var other : others) { try { say(past(other)); } catch (e) { say(e); } try { say(look(other, T::b)); } catch (e) { say(e); } })JAI" },
				{ "workers", "[101, 102, 9, 101, 102, 9, 101, 102, 9, 101, 102, 9, 101, 102, 9, 101] \n",
				  R"JAI()JAI",
				  R"JAI(array<int> out(16, 0); parallel_for (int i = 0; i < 16; ++i) { T k = i % 3 == 0 ? T::a : i % 3 == 1 ? T::b : T::c; out[i] = m.get(k, 9) + (m.contains(k) ? 100 : 0); } say(out);)JAI" },
			};
			for (const auto& [what, expected, declarations, body] : rows) {
				agrees({ head + "\n" + declarations + "\n" + body + "\no;" }, expected, what);
				agrees({ head + "\n" + declarations + "\nvoid run() { " + body + " }\nrun();\no;" }, expected, what + ", in a body");
			}
		});

		test("a_reload_that_declares_the_key_enum_again_finds_its_kept_keys_by_number", [this]() {
			const std::string first = R"JAI(enum T { a, b, c }
map<T, int> m = {T::a: 1, T::b: 2};
T kept = T::b;
class H { map<T, int> own = {T::b: 7}; T key = T::b; int mine() { return own.get(key, -1); } bool has(T k) { return own.contains(k); } }
H h;
int look(map<T, int>& r, T k) { return r.get(k, -1); }
string t() { string s = ""; for (int i = 0; i < 3; ++i) { s = `${look(m, T::b)} ${look(m, kept)} ${m.get(kept, -1)} ${m.contains(kept)} ${h.mine()} ${h.has(kept)} ${h.has(T::b)} ${look(h.own, h.key)}`; } return s; }
t();)JAI";
			const std::string again = R"JAI(map<T, int> fresh = {T::a: 10, T::b: 20}; `${t()} | ${look(m, T::b)} ${m.get(T::a, -1)} | ${fresh.get(kept, -1)} ${look(fresh, h.key)} ${fresh.get(T::b, -1)}`;)JAI";
			agrees({ first, "enum T { a, b, c } " + again }, "2 2 2 true 7 true true 7\n2 2 2 true 7 true true 7 | 2 1 | 20 20 20\n", "the same text");
			agrees({ first, "enum T { a, b, c, d } " + again }, "2 2 2 true 7 true true 7\n2 2 2 true 7 true true 7 | 2 1 | 20 20 20\n", "one value more");
			agrees({ first, "enum T { b, a, c } " + again }, "2 2 2 true 7 true true 7\n1 2 2 true 7 true false 7 | 1 2 | 10 10 20\n", "other numbers");
		});

		test("a_proven_enum_key_takes_the_row_an_int_key_takes", [this]() {
			const auto calls = [](std::string a_program, const std::string& a_key, const std::string& a_given, const std::string& a_value) {
				for (const auto& [name, text] : { std::pair{ std::string("KEY"), a_key }, std::pair{ std::string("GIVEN"), a_given }, std::pair{ std::string("VALUE"), a_value } }) {
					for (size_t at = 0; (at = a_program.find(name, at)) != std::string::npos; at += text.size()) { a_program.replace(at, name.size(), text); }
				}
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				std::string result;
				e->disassembly_sink([&result](const std::string&, const std::string& a_manifest) {
					for (size_t at = a_manifest.find("CALL_BUILTIN"); at != std::string::npos; at = a_manifest.find("CALL_BUILTIN", at + 1)) { result += a_manifest.substr(at, a_manifest.find(" stmt", at) - at) + ";"; }
				});
				e->execute(a_program);
				return result;
			};
			const std::vector<std::pair<std::string, std::string>> programs = {   // each one source: its enum's type is not marked as one while the code compiles
				{ "the enum ahead of the map", "enum T { a, b } map<KEY, int> m; int look(map<KEY, int>& r, GIVEN k) { return r.get(k, -1); } bool has(map<KEY, int>& r, GIVEN k) { return r.contains(k); } look(m, VALUE); has(m, VALUE);" },
				{ "the enum behind the functions", "int look(map<KEY, int>& r, GIVEN k) { return r.get(k, -1); } bool has(map<KEY, int>& r, GIVEN k) { return r.contains(k); } enum T { a, b } map<KEY, int> m; look(m, VALUE); has(m, VALUE);" },
				{ "the enum behind the class", "class K { map<KEY, int> m; int look() { return m.get(VALUE, -1); } bool has() { return m.contains(VALUE); } } enum T { a, b } K k; k.look(); k.has();" },
				{ "the enum of a namespace", "namespace N { enum T { a, b } map<KEY, int> m; int look(GIVEN k) { return m.get(k, -1); } bool has(GIVEN k) { return m.contains(k); } void go() { look(VALUE); has(VALUE); } } N::go();" },
			};
			for (const auto& [place, program] : programs) {
				const std::string by_int = calls(program, "int", "int", "1");
				check_true(!by_int.empty(), "the calls stand in the manifest");
				check_eq(by_int, calls(program, "T", "T", "T::b"), place);
			}
			const std::string& first = programs[0].second;
			check_true(calls(first, "int", "int", "1") != calls(first, "T", "var", "T::b"), "a var's value is asked");
		});

		// every call of the key's hash, == or < needs a deeper stack than the one before it: the fallback is read where it stands afterwards
		test("a_class_key_whose_operators_grow_the_stack_leaves_get_its_fallback", [this]() {
			const std::vector<std::string> steps{R"jai(
				int calls = 0;
				int depth(int n) { return n == 0 ? 0 : depth(n - 1); }
				int more() { calls += 1; return depth(calls); }
				class Hashed { int id; Hashed(int i) { id = i; } int hash() { return id + more(); } bool operator==(const Hashed& o) { return id == o.id; } }
				class Ordered { int id; Ordered(int i) { id = i; } bool operator<(const Ordered& o) { return id + more() < o.id; } }
				map<var, int> hashed; map<var, var> ordered;
				hashed[Hashed(1)] = 44; ordered[Ordered(1)] = 55;
				string look(const map<var, int>& h, const map<var, var>& o) {
					int sum = 0;
					for (int i = 0; i < 3; ++i) { sum += h.get(Hashed(3), 5) + h.get(Hashed(1), 6); if (o.has(Ordered(1)) && !o.has(Ordered(4))) { sum += o.get(Ordered(4), 7) * 1000; } }
					return `${sum} ${h.get(Hashed(2), 8)} ${o.get(Ordered(1), 9)}`;
				}
			)jai", "look(hashed, ordered);", "look(hashed, ordered);"};
			for (form f : {form::interpreter, form::vm, form::vm_unproven, form::vm_reference}) {
				const std::string printed = run_on(f, steps);
				check_eq(std::string("21147 8 55\n21147 8 55\n"), printed.substr(printed.find('\n') + 1));
			}
		});
	}
};

} // namespace jai::foundry::tests

using map_lane_tests = jai::foundry::tests::map_lane_tests;
FOUNDRY_REGISTER(map_lane_tests)
