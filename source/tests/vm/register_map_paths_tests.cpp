#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// m[k]["a"][i] read, stored to and compounded by one walk to its last step (FIELD_PATH, FIELD_PATH_SET), the first key computed or a variable's, the others
// variables and literals: against the interpreter, the VM over its stack and in reference mode, and the register form with its loops as blocks once hot, at once and never
class register_map_paths_tests : public suite {
public:
	register_map_paths_tests() : suite("Register Map Paths") {}

	void forge_tests() override {
		test("every_kind_of_key_and_value_at_every_depth", [this]() {
			agree(R"(
				enum Shade { dark, pale = 4 }
				map<string, map<string, int>> typed = {"a": {"hp": 1, "a key past sixteen bytes": 2}, "b": {"hp": 3, "a key past sixteen bytes": 4}};
				var cfg = {"units": {"a": {"hp": 5, "speed": 2.0, "name": "ann", "on": true, "mark": 'x', "cost": {"gold": 3}, "list": [1, 2.5, "t"]}, "b": {"hp": 7, "speed": 3.0, "name": "bob", "on": false, "mark": 'y', "cost": {"gold": 4}, "list": [4, 5, 6]}}, "k": 4};
				map<int, map<int, string>> ints = {0: {5: "x"}, 1: {5: "y"}}; map<char, map<bool, float>> odd = {'c': {true: 1.5, false: 2.5}}; map<Shade, map<Shade, int>> shades = {Shade.dark: {Shade.pale: 6}, Shade.pale: {Shade.pale: 8}};
				map<float, map<string, int>> floats = {0.0: {"z": 1}, 1.5: {"z": 2}}; array<string> names = ["a", "b"]; map<string, var> loose = {"a": {"n": 1}, "b": {"n": 2}};
				string far = "a key past sixteen bytes";
				string of(int i) {
					string k = names[i & 1]; string hp = "hp"; string s = ""; Shade sh = i % 2 == 0 ? Shade.dark : Shade.pale; float z = -0.0; char c = 'c'; bool yes = true; int five = 5;
					typed[k]["hp"] = i; typed[k][hp] += 10; typed[names[i & 1]][far] -= 1; typed["a"]["hp"] *= 2; typed[k][far] = typed[k]["hp"] + typed["b"][far] * 2;
					var& units = cfg["units"];
					units[k]["hp"] = i * 3; units[names[i & 1]]["hp"] += 2; units[k]["speed"] *= 1.5; units[k]["speed"] += 1; units[k]["name"] += "!"; units[k]["name"] = `${k}${i}` + units[k]["name"]; units[k]["on"] = !units[k]["on"]; units[k]["mark"] = 'q';
					cfg["units"][k]["cost"]["gold"] += i; cfg["units"][names[i & 1]]["cost"]["gold"]++; cfg["units"]["b"]["cost"]["gold"] -= 1; units[k]["list"][1] = i; units[names[i & 1]]["list"][0] += 1; units[k]["list"][2] = `v${i}`;
					units[k]["hp"] = 2.5; s += `${units[k]["hp"]} `; units[k]["hp"] = "text"; s += units[k]["hp"]; units[k]["hp"] = null; if (units[k]["hp"] == null) { s += " null "; } units[k]["hp"] = i;
					ints[i & 1][5] += "."; ints[i & 1][five] += k; s += ints[i % 2][5]; odd['c'][true] += 0.5; odd[c][yes] *= 2.0; odd[c][false] = i; s += ` ${odd['c'][yes]} ${odd[c][false]} `; shades[sh][Shade.pale] += 1; shades[Shade.dark][sh] = i; s += `${shades[sh][Shade.pale]} `;
					floats[0.0]["z"] += 1; floats[z]["z"] += 1; floats[i % 2 * 1.5]["z"] *= 2; s += `${floats[z]["z"]} ${loose[k]["n"]}`; loose[k]["n"] = s.size(); loose[names[i & 1]]["n"] += 1;
					int got = typed[k]["hp"]; got += units[k]["cost"]["gold"] + cfg["units"][k]["cost"]["gold"] * 2; var v = units[k]["list"][2]; string t = typed["a"]["hp"] > got ? "more" : "less"; if (units[k]["name"] == "a" || cfg["k"] == 4) { t += "="; }
					return s + ` ${got} ${v} ${t} ${units[k]["list"][1]} ${typed[names[i & 1]][far]}`;
				}
				for (int r = 0; r < 8; ++r) { note(of(r)); }
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } } var both = {"c": {'d': 1}, 'e': {"f": 2}}; map<char, map<char, int>> chars = {'c': {'d': 1}};
				void letters(string c, char d) { both["c"]["d"] += 1; both[c]['d'] += 1; both["e"][`f`] = both['c'][d]; both["e"]['f'] += 1; chars["c"]["d"] += 1; chars[c][d] += 1; chars['c']["d"] = chars[c]["d"] * 2; note(tried([&]() { note(chars[c + c]["d"]); }) + tried([&]() { chars[c + c]["d"] += 1; }) + tried([&]() { chars[c][c + c] = 1; }) + `${both} ${chars}`); } for (int r = 0; r < 4; ++r) { letters("c", 'd'); }
				note(typed); note(cfg); note(ints); note(odd); note(shades); note(floats); note(loose);
			)");
		});

		test("a_container_anywhere_and_a_key_from_anywhere", [this]() {
			agree(R"(
				namespace world { map<string, map<string, int>> table = {"a": {"n": 1}, "b": {"n": 2}}; var loose = {"a": {"n": [1, 2]}, "b": {"n": [3, 4]}}; }
				map<string, map<string, int>> table = {"a": {"n": 1}, "b": {"n": 2}}; string key = "a"; int at = 1;
				class Unit { map<string, int> stats = {"hp": 1}; var bag = {"gold": 5}; string id = "hp"; int hits = 0; array<int> row = [1, 2, 3]; }
				class Store {
					map<string, map<string, int>> table = {"a": {"n": 1}, "b": {"n": 2}}; var loose = {"a": {"n": 1}, "b": {"n": 2}}; map<string, Unit> units = {"a": Unit(), "b": Unit()}; map<string, shared_ptr<Unit>> held = {"a": make_shared<Unit>(), "b": make_shared<Unit>()};
					string k = "a"; static map<string, map<string, int>> all = {"a": {"n": 7}, "b": {"n": 8}}; array<string> names = ["a", "b"]; int i = 0;
					int step(string j) {
						table[k]["n"] += 1; this.table[j]["n"] += table[k]["n"]; this.loose[k]["n"] = table[j]["n"]; loose[j]["n"] += 1; all[k]["n"] += 1; Store::all[j]["n"] = all[k]["n"] * 2;
						units[k].stats["hp"] += 1; this.units[j].stats["hp"] = units[k].stats["hp"]; units[k].bag["gold"] -= 1; units[names[i]].hits = i; units[names[i]].hits += 2; held[j].stats["hp"] *= 3; held[k].bag["silver"] = 1; held[names[i]].row[i] += 1; units[k].row[2] = 9;
						i = 1 - i; k = names[i];
						return table[k]["n"] * 100 + this.table[names[i]]["n"] + loose[j]["n"] + all[k]["n"] + units[k].stats["hp"] + units[k].bag["gold"] + units[names[i]].hits + held[k].stats["hp"] + held[names[i]].row[i] + units[k].row[2] + units[k].stats[units[k].id];
					}
				}
				int free(int i, array<string>& names) {
					table[key]["n"] += 1; table[names[i]]["n"] = table[key]["n"] + i; world::table[names[i]]["n"] += 1; world::table[key]["n"] *= 2; world::loose[key]["n"][at] += 1; world::loose[names[i]]["n"][i] = world::table["a"]["n"]; Store::all[key]["n"] -= 1; Store::all[names[i]]["n"] += 1;
					return table["b"]["n"] + world::table[names[i]]["n"] + world::loose[names[i]]["n"][at] + Store::all[names[i]]["n"];
				}
				Store s; array<string> names = ["a", "b"];
				for (int r = 0; r < 8; ++r) { note(s.step(names[r % 2])); note(free(r % 2, names)); }
				note(s.table); note(s.loose); note(Store::all); note(s.units["a"].stats); note(s.held["b"].bag); note(table); note(world::table); note(world::loose);
				function<int(string)> kept() { map<string, map<string, int>> own = {"a": {"n": 1}, "b": {"n": 2}}; string first = "a"; return [own, first](string k) { own[k]["n"] += 1; own[first]["n"] = own[k]["n"] + own[first]["n"]; return own["a"]["n"] * 10 + own["b"]["n"]; }; }
				var f = kept(); for (int r = 0; r < 6; ++r) { note(f(names[r % 2])); }
				void refs(map<string, map<string, int>>& m, var& v) { for (auto& [k, e] : m) { e["n"] += 1; m[k]["n"] += e["n"]; v[k]["n"] = m[k]["n"]; var& w = v[k]; w["n"] += 1; const string& c = k; m[c]["n"] -= 2; note(`${k} ${e["n"]} ${v[c]["n"]} ${m[k]["n"]}`); } }
				var other = {"a": {"n": 0}, "b": {"n": 0}}; for (int r = 0; r < 4; ++r) { refs(table, other); } note(other);
				int leaf(const map<string, map<string, int>>& m, const string& k) { return m[k]["n"] * 2; } void put(map<string, map<string, int>>& m, const string& k, int v) { m[k]["n"] = v; } int put_it(var& m, array<string>& names, int i, int v) { m[names[i]]["n"] = v; return m[names[i]]["n"]; }
				int calls(int n) { int s = 0; for (int i = 0; i < n; ++i) { put(table, names[i % 2], i); s += leaf(table, names[i % 2]) + put_it(other, names, i % 2, i); } return s; } note(calls(40)); note(table); note(other);
			)");
		});

		test("a_missing_key_a_wrong_kind_and_the_order_of_two_errors", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				int bad(string t) { throw t; } string log = ""; int say(int v) { log += `v${v} `; return v; } string key(string k) { log += `k${k} `; return k; }
				map<string, map<string, int>> T = {"a": {"n": 1}}; var V = {"a": {"n": 1}, "i": 5, "t": "text", "z": null, "l": [1, 2]}; map<int, map<string, int>> I = {1: {"n": 1}}; map<string, array<int>> L = {"a": [1, 2, 3]};
				void run(string k, string j, int i) {
					note(tried([&]() { note(T[k][j]); }) + tried([&]() { T[k][j] = 1; }) + tried([&]() { T[k][j] += 1; }) + tried([&]() { T[k][j]++; }));
					note(tried([&]() { note(V[k][j]); }) + tried([&]() { V[k][j] = 1; }) + tried([&]() { V[k][j] += 1; }) + tried([&]() { note(V[k][j][k]); }) + tried([&]() { V[k][j][k] = 1; }));
					note(tried([&]() { note(L[k][i]); }) + tried([&]() { L[k][i] = 1; }) + tried([&]() { L[k][i] += 1; }) + tried([&]() { note(I[i][k]); }) + tried([&]() { I[i][k] = 4; }));
					note(tried([&]() { T[k][j] = bad("value first"); }) + tried([&]() { T["none"][j] = bad("value first"); }) + tried([&]() { T["none"]["x"] += bad("value"); }) + tried([&]() { V["none"][key("x")]["y"] = say(1); }) + tried([&]() { V[key("none")][key("x")] = bad("v"); }) + log); log = "";
					var any = i; note(tried([&]() { note(T[any]["n"]); }) + tried([&]() { T[any]["n"] = 1; }) + tried([&]() { note(V["a"][any]); }) + tried([&]() { V["a"][any] = 1; }) + tried([&]() { T["a"][any] += 1; })); any = null; note(tried([&]() { note(V[any]["n"]); }) + tried([&]() { V["a"][any] = 1; }));
					var text = "text"; var part = 2.5; note(tried([&]() { T["a"]["n"] = text; }) + tried([&]() { T["a"]["n"] = part; }) + tried([&]() { T["a"]["new"] = text; }) + tried([&]() { T["a"]["n"] += text; }) + tried([&]() { L["a"][0] = text; }) + tried([&]() { L["a"][0] = part; }));
					for (string w : ["i", "t", "z", "l"]) { note(tried([&]() { note(V[w]["n"]); }) + tried([&]() { V[w]["n"] = 1; }) + tried([&]() { V[w]["n"] += 1; }) + tried([&]() { note(V[w][i]); }) + tried([&]() { V[w][i] = 'c'; }) + tried([&]() { V[w][i]["q"] = 1; }) + tried([&]() { note(V[w][i][i]); })); }
				}
				for (int r = 0; r < 4; ++r) { run("a", "n", 1); run("a", `new${r}`, 7); run(`far${r}`, "n", -1); run("a", "n", 0); }
				note(T); note(V); note(I); note(L);
				string big() { map<string, map<string, int>> m = {"a": {"n": 9223372036854775807}}; string s = ""; for (int i = 0; i < 3; ++i) { try { m["a"]["n"] += 1; } catch (e) { s += e.message; } try { m["a"]["n"] /= 0; } catch (e) { s += e.message; } } return s + `${m}`; } note(big());
				void wild() { for (int r = 0; r < 3; ++r) { V["nowhere"]["n"] = 1; } } wild();
			)");
		});

		test("a_reference_into_an_entry_stands_as_the_map_changes", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; var V = {"a": {"n": 1}, "b": {"n": 2}};
				void typed(string k) {
					map<string, int>& e = T[k]; int& n = T[k]["n"];
					T[k]["n"] = 5; note(`${e["n"]} ${n}`); n = 6; e["n"] += 1; note(T[k]["n"]);
					for (int i = 0; i < 40; ++i) { T[k][`g${i}`] = i; T[`g${i}`] = {"n": i}; } n += 1; e["n"] += 1; note(`${n} ${T[k]["n"]} ${e.size()}`);
					T[k].erase("n"); note(tried([&]() { note(n); }) + tried([&]() { n = 1; })); T[k]["n"] = 3; note(tried([&]() { note(n); }) + `${e["n"]}`);
					T[k] = {"n": 11}; note(tried([&]() { note(e["n"]); }) + tried([&]() { note(n); }) + `${T[k]["n"]}`);
					T.erase(k); note(tried([&]() { note(e["n"]); }) + tried([&]() { e["n"] = 1; }) + tried([&]() { T[k]["n"] = 1; }) + tried([&]() { note(T[k]["n"]); })); T[k] = {"n": 4}; note(tried([&]() { note(e["n"]); }) + `${T[k]["n"]}`);
					T.clear(); note(tried([&]() { e["n"] = 1; }) + tried([&]() { note(T[k]["n"]); })); T = {"a": {"n": 1}, "b": {"n": 2}}; T[k]["n"] += 1; note(T);
				}
				void loose(string k) {
					var& e = V[k]; var& n = V[k]["n"];
					V[k]["n"] = "five"; note(`${e["n"]} ${n}`); n = 6; e["n"] += 1; for (int i = 0; i < 40; ++i) { V[k][`g${i}`] = i; } n += 1; note(`${n} ${V[k]["n"]} ${e.size()}`);
					V[k].erase("n"); note(tried([&]() { note(n); })); V[k]["n"] = 3; V[k] = 5; note(tried([&]() { note(e); }) + tried([&]() { V[k]["n"] = 1; }) + tried([&]() { note(n); })); V[k] = {"n": 2}; V.erase(k); note(tried([&]() { note(e["n"]); })); V[k] = {"n": 1};
				}
				for (int r = 0; r < 3; ++r) { typed("a"); typed("b"); loose("a"); loose("b"); } note(V);
				map<string, map<string, int>> twice = T; map<string, map<string, int>>& same = T; var copy = V; for (int r = 0; r < 4; ++r) { twice["a"]["n"] += 10; same["a"]["n"] += 1; copy["a"]["n"] = r; map<string, int> inner = T["a"]; inner["n"] = -1; var got = V["a"]; got["n"] = -2; note(`${inner["n"]} ${got["n"]} ${twice["a"]["n"]} ${T["a"]["n"]} ${copy["a"]["n"]} ${V["a"]["n"]}`); }
				class Box { map<string, int> m = {"n": 1}; } map<string, shared_ptr<Box>> P = {"a": make_shared<Box>()}; shared_ptr<Box> p = P["a"]; for (int r = 0; r < 4; ++r) { P["a"].m["n"] += 2; p.m["n"] = P["a"].m["n"] * 2; note(`${P["a"].m["n"]} ${p.m["n"]} ${p.use_count()}`); }
			)");
		});

		test("a_key_or_a_right_side_that_changes_the_map", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; var V = {"a": {"n": 1}, "b": {"n": 2}}; int turn = 0;
				int grow(int v) { for (int i = 0; i < 20; ++i) { T[`g${turn}_${i}`] = {"n": i}; T["a"][`g${turn}_${i}`] = i; } ++turn; return v; }
				int drop(int v) { T.erase("a"); return v; } int swap(int v) { T["a"] = {"n": 100}; V["a"] = {"n": 200}; return v; } int inner(int v) { T["a"].erase("n"); return v; } int set(int v) { T["a"]["n"] = 50; V["a"]["n"] = 60; return v; }
				string kgrow(string k) { grow(0); return k; } string kdrop(string k) { T.erase("a"); V.erase("a"); return k; } string kswap(string k) { swap(0); return k; } string kset(string k) { set(0); return k; }
				void back() { T = {"a": {"n": 1}, "b": {"n": 2}}; V = {"a": {"n": 1}, "b": {"n": 2}}; }
				void run(string k) {
					T[k]["n"] = grow(5); note(`${T[k]["n"]} ${T.size()}`); T[k]["n"] += grow(5); note(`${T[k]["n"]} ${T.size()}`); back();
					note(tried([&]() { T[k]["n"] = drop(5); }) + `${T.size()}`); back(); note(tried([&]() { T[k]["n"] += drop(5); }) + `${T.size()}`); back(); note(tried([&]() { T[k]["n"] += inner(5); }) + `${T}`); back();
					T[k]["n"] = swap(5); V[k]["n"] = swap(6); note(`${T} ${V}`); back(); T[k]["n"] += swap(5); V[k]["n"] += swap(6); note(`${T} ${V}`); back(); T[k]["n"] += set(5); V[k]["n"] += set(6); note(`${T} ${V}`); back(); T[k]["n"] *= set(2) + set(3); note(T); back();
					T[kgrow(k)]["n"] = 7; T[kgrow("b")]["n"] += 7; note(`${T[k]["n"]} ${T["b"]["n"]}`); back(); note(tried([&]() { T[kdrop(k)]["n"] = 7; }) + tried([&]() { V[kdrop(k)]["n"] += 7; })); back();
					note(tried([&]() { T[k][kdrop("n")] = 7; }) + `${T}`); back(); note(tried([&]() { V[k][kdrop("n")] += 7; }) + `${V}`); back(); T[k][kswap("n")] = 7; note(T); back(); V[k][kswap("n")] += 7; note(V); back(); T[k][kset("n")] += 7; V[k][kset("m")] = 7; note(`${T} ${V}`); back();
					int got = T[k]["n"] + T[kset(k)]["n"] + T[k]["n"]; got += V[k]["n"]; note(got); back(); note(T[k][kset("n")] + V[kset(k)]["n"]); back();
				}
				for (int r = 0; r < 4; ++r) { run("a"); }
			)");
		});

		test("keys_of_a_class_and_values_that_run_code", [this]() {
			agree(R"(
				string log = ""; string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				array<int> watched = [1, 2, 3];
				class K { int v = 0; K(int a) { v = a; } int hash() { log += "h"; watched = [v, v, v]; return v % 2; } bool operator==(const K& o) { log += "="; return v == o.v; } }
				class S { int x = 0; S(int a) { x = a; } S(const S& o) { x = o.x; log += `c${x} `; } S& operator=(const S& o) { x = o.x + 100; log += `=${x} `; return this; } ~S() { log += `~${x} `; } }
				class M { int at = 0; map<string, int> own = {"n": 1}; int& operator[](string k) { log += `[${k}]`; ++at; return own[k]; } }
				map<K, map<string, int>> byk = {K(1): {"n": 1}, K(2): {"n": 2}}; map<string, map<K, int>> tok = {"a": {K(1): 1, K(3): 3}}; map<string, map<string, S>> objs = {"a": {"s": S(1)}}; map<string, map<string, shared_ptr<S>>> ptrs = {"a": {"s": make_shared<S>(2)}}; var any = {"a": {"s": S(3), "m": M()}, "m": M()}; map<string, M> ms = {"a": M()};
				int held(int n) { int s = 0; K one = K(1); for (int i = 0; i < n; ++i) { s += watched[i % 3]; s += byk[one]["n"]; s += watched[i % 3] * 10; byk[K(2)]["n"] += watched[1]; tok["a"][one] += 1; tok["a"][K(3)] = i; s += tok["a"][K(1)] + watched[2]; } return s; }
				for (int r = 0; r < 3; ++r) { note(held(4)); note(log); log = ""; }
				void run(string k) {
					S given = S(7); objs[k]["s"] = given; note(`${objs[k]["s"].x}`); objs[k]["s"] = S(8); objs[k]["s"].x += 1; objs[k]["s"].x = objs[k]["s"].x * 2; note(objs[k]["s"].x); objs[k]["t"] = given; objs[k].erase("t"); note(log); log = "";
					ptrs[k]["s"].x += 1; ptrs[k]["s"] = make_shared<S>(9); shared_ptr<S> p = ptrs[k]["s"]; p.x = 4; note(`${ptrs[k]["s"].x} ${p.use_count()}`); ptrs[k]["s"] = null; note(log + tried([&]() { note(ptrs[k]["s"].x); })); log = ""; ptrs[k]["s"] = p;
					any[k]["s"] = 5; any[k]["s"] += 1; note(`${any[k]["s"]} ${log}`); log = ""; any[k]["s"] = S(6); any[k]["s"].x += 1; note(`${any[k]["s"].x} ${log}`); log = "";
					any[k]["m"]["n"] = 3; any[k]["m"]["n"] += 4; any["m"]["n"] = any[k]["m"]["n"]; ms[k]["n"] += any["m"]["n"]; note(`${ms[k]["n"]} ${any[k]["m"]["n"]} ${any[k]["m"].at} ${log}`); log = "";
				}
				for (int r = 0; r < 4; ++r) { run("a"); } note(tok["a"][K(3)]); note(byk[K(2)]["n"]); log = "";
			)");
		});

		test("a_container_only_the_expression_holds", [this]() {
			agree(R"(
				string log = ""; string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class P { int v = 0; P(int a) { v = a; } ~P() { log += `~${v} `; } } class Loud { int v = 0; Loud(int a) { v = a; } ~Loud() { log += "!"; for (int i = 0; i < 9; ++i) { kept[`k${kept.size()}`] = {"n": 1}; } } }
				map<string, map<string, int>> kept = {"a": {"n": 1}};
				var made(int i) { return {"a": {"n": i, "p": P(i), "l": [i, i + 1], "t": `t${i}`}, "b": [P(i + 100)]}; } map<string, map<string, int>> typed(int i) { return {"a": {"n": i}}; } var loud(int i) { return {"a": {"n": i, "x": Loud(i)}}; } string key(string k) { log += `(${k})`; return k; }
				var pass(var v) { return v; } map<string, map<string, int>>& ref() { return kept; }
				string of(int i, string k) {
					string s = tried([&]() { made(i)["a"]["n"] = 4; }) + tried([&]() { made(i)[k]["n"] += 4; }) + tried([&]() { made(i)[key("a")]["l"][1] = 4; }) + tried([&]() { typed(i)[k]["n"] += 1; }) + tried([&]() { loud(i)[k]["n"] = 1; }) + tried([&]() { ref()[k]["n"] += 1; }) + log + "|"; log = "";
					s += `${made(i)[k]["n"]} ${made(i)[key(k)]["l"][1]} ${made(i)["a"]["t"].size()} ${made(i)["a"]["p"].v} ${typed(i)[k]["n"]} `; s += log + "|"; log = ""; P p = made(i)[k]["p"]; s += `${p.v} ` + log; log = "";
					int before = kept[k]["n"]; s += `${before + loud(i)[k]["n"] + loud(i)["a"]["n"] + kept[k]["n"]} ${log}`; log = ""; kept[k]["n"] = ref()[key("a")]["n"] + ref()[k]["n"]; s += `${kept["a"]["n"]} ${kept.size()} ${pass(kept)[k]["n"]} ${(i % 2 == 0 ? kept : typed(i))[k]["n"]} `; (i % 2 == 0 ? kept : kept)[k]["n"] = 100 + i; (i % 2 == 0 ? kept : kept)[key(k)]["n"] += 1; s += `${kept["a"]["n"]}`;
					s += tried([&]() { made(i)["zz"]["n"] = 1; }) + log; log = ""; s += tried([&]() { note(made(i)[k]["zz"]); }) + log; log = ""; s += tried([&]() { made(i)[k]["n"]["x"] = 1; }) + log; log = ""; return s;
				}
				for (int r = 0; r < 5; ++r) { note(of(r, "a")); }
				class S { int x = 0; S(int a) { x = a; } S& operator=(const S& o) { x = o.x + 100; log += `=${x} `; return this; } } var parts(int i) { return {"a": {"l": [S(i), 5], "p": P(i), "d": {"in": [1, 2]}}}; } var row(int i) { return [[S(i), P(i)], [P(i + 10), 1]]; }
				void ends(int i, string k) {
					S s = S(i); string at = "l"; note(tried([&]() { parts(i)[k][at][0] = s; }) + tried([&]() { parts(i)[key(k)]["l"][0] = S(i + 1); }) + tried([&]() { parts(i)[key(k)]["l"][i % 2] = s; }) + tried([&]() { parts(i)[key(k)]["d"][key("in")][1] = i; }) + tried([&]() { row(i)[i % 2][0] = s; }) + tried([&]() { row(i)[i % 2][i % 2] = i; }) + log + "|"); log = "";
					note(tried([&]() { parts(i)[key(k)]["l"][0] = s; }) + tried([&]() { parts(i)[key(k)]["d"]["in"][i % 2] = i; }) + log); log = ""; note(tried([&]() { parts(i)[k]["l"][5] = s; }) + tried([&]() { row(i)[1][7] = 1; }) + log); log = "";
				}
				for (int r = 0; r < 4; ++r) { ends(r, "a"); }
			)");
		});

		test("a_nested_array_is_stored_to_by_any_index", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				array<array<int>> G = [[1, 2, 3], [4, 5, 6], [7, 8, 9]]; array<array<float>> F = [[1.0, 2.0], [3.0, 4.0]]; array<array<array<int>>> Q = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]]; var L = [[1, "a"], [2.5, [3, 4]]]; array<map<string, int>> M = [{"n": 1}, {"n": 2}]; array<int> order = [2, 0, 1]; map<string, int> where = {"x": 1, "y": 0}; array<array<string>> S = [["a", "b"], ["c", "d"]];
				int at(int i) { return i % 3; }
				int run(int i) {
					int j = (i + 1) % 3; G[i % 3][j] = i; G[order[j]][at(i)] += 2; G[at(i)][j] = G[j][at(i)] + 1; G[order[i % 3]][order[j]]--; F[i % 2][j % 2] = i; F[order[1 + i % 2]][1] *= 0.5; Q[i % 2][j % 2][(i + j) % 2] += i; Q[where["x"]][where["y"]][1] = i; L[i % 2][0] = i; L[1][i % 2] = `s${i}`; L[where["y"]][1] += "!"; M[i % 2]["n"] = j; M[order[1 + i % 2]]["n"] += 5; M[where["x"]][`k${i % 3}`] = i; S[i % 2][j % 2] = `t${i}`; S[where["x"]][0] += "?";
					return G[order[j]][j] + Q[i % 2][1][where["y"]] + M[i % 2]["n"] + G[where["x"]][at(j)];
				}
				for (int r = 0; r < 9; ++r) { note(run(r)); } note(G); note(F); note(Q); note(L); note(M); note(S);
				void edges(int far) { for (int r = 0; r < 3; ++r) { note(tried([&]() { G[far + 0][1] = 1; }) + tried([&]() { G[1][far + 0] = 1; }) + tried([&]() { G[at(1)][-far] += 1; }) + tried([&]() { L[1][0][0] = 1; }) + tried([&]() { M[far * 1]["n"] = 1; }) + tried([&]() { note(M[1][`none${far}`]); }) + tried([&]() { note(G[at(1)][far]); })); var t = "x"; note(tried([&]() { G[at(1)][1] = t; }) + tried([&]() { G[t][1] = 1; }) + tried([&]() { F[at(1)][0] = t; }) + tried([&]() { M[at(1)]["n"] = t; })); } } edges(9); note(G);
				string text(int i) { var w = {"s": "hello", "l": ["abc", "def"]}; w["s"][i] = 'X'; w["l"][i % 2][1] = 'Y'; w["l"][at(i) % 2][0] = 'Z'; char c = w["s"][at(i)]; return `${w} ${c} ${w["l"][1][i % 3]}`; } for (int r = 0; r < 4; ++r) { note(text(r)); }
			)");
		});

		test("what_a_declared_value_takes_and_what_it_becomes", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				enum Shade { dark, pale = 4 } enum_flags Bits { a, b, c }
				map<string, map<string, float>> F = {"a": {"n": 1.0}}; map<string, map<string, int>> I = {"a": {"n": 1}}; map<string, map<string, string>> S = {"a": {"n": "x"}}; map<string, map<string, char>> C = {"a": {"n": 'x'}}; map<string, map<string, bool>> B = {"a": {"n": true}}; map<string, map<string, Shade>> E = {"a": {"n": Shade.dark}}; map<string, map<string, var>> A = {"a": {"n": 1}}; class Q { int v = 1; } map<string, map<string, shared_ptr<Q>>> P = {"a": {"n": make_shared<Q>()}}; map<string, map<string, Bits>> W = {"a": {"n": Bits.a}};
				string kind(var v) { return `${[v]}`; }
				void store(string k, var v) {
					string s = tried([&]() { F[k]["n"] = v; }) + kind(F[k]["n"]) + tried([&]() { I[k]["n"] = v; }) + kind(I[k]["n"]) + tried([&]() { S[k]["n"] = v; }) + kind(S[k]["n"]) + tried([&]() { C[k]["n"] = v; }) + kind(C[k]["n"]);
					s += tried([&]() { B[k]["n"] = v; }) + kind(B[k]["n"]) + tried([&]() { E[k]["n"] = v; }) + kind(E[k]["n"]) + tried([&]() { A[k]["n"] = v; }) + kind(A[k]["n"]) + tried([&]() { W[k]["n"] = v; }) + kind(W[k]["n"]) + tried([&]() { P[k]["n"] = v; });
					s += tried([&]() { F[k]["n"] += v; }) + kind(F[k]["n"]) + tried([&]() { I[k]["n"] += v; }) + kind(I[k]["n"]) + tried([&]() { S[k]["n"] += v; }) + kind(S[k]["n"]) + tried([&]() { E[k]["n"] += v; }) + kind(E[k]["n"]) + tried([&]() { A[k]["n"] += v; }) + kind(A[k]["n"]);
					note(s);
				}
				for (int r = 0; r < 2; ++r) { for (var v : [2, 2.5, "t", 'c', true, Shade.pale, Bits.b, null]) { store("a", v); } }
				void known(string k) { F[k]["n"] = 3; F[k]["n"] += 1; I[k]["n"] = 7; A[k]["n"] = Shade.pale; A[k]["n"] += 1; E[k]["n"] = Shade.pale; W[k]["n"] = Bits.a | Bits.c; W[k]["n"] |= Bits.b; W[k]["n"] &= Bits.b; A[k]["n"] = 1.5; A[k]["n"] = "s"; A[k]["n"] = [1]; A[k]["n"] = 2; note(`${F} ${I} ${A} ${E} ${W} ${P[k]["n"].v}`); } P["a"]["n"] = make_shared<Q>(); for (int r = 0; r < 3; ++r) { known("a"); }
			)");
		});

		test("a_builtin_is_called_on_what_a_path_reaches", [this]() {
			agree(R"(
				var cfg = {"units": {"a": {"list": [1, 2], "tags": {"x": 1}, "name": "ann"}, "b": {"list": [3], "tags": {}, "name": "bob"}}}; map<string, map<string, array<int>>> T = {"a": {"l": [1]}, "b": {"l": []}}; array<string> names = ["a", "b"];
				string of(int i) {
					string k = names[i & 1]; cfg["units"][k]["list"].push(i); cfg["units"][names[i & 1]]["list"].push(i * 2); T[k]["l"].push(i); T[names[i & 1]]["l"].push(cfg["units"][k]["list"].size()); cfg["units"][k]["tags"][`t${i}`] = i; if (i > 3) { cfg["units"][names[i & 1]]["tags"].erase(`t${i - 2}`); T[k]["l"].erase(0); }
					string s = `${cfg["units"][names[i & 1]]["list"].size()} ${cfg["units"][k]["tags"].size()} ${cfg["units"][k]["name"].size()} ${cfg["units"][k]["tags"].has("t2")} ${T[k]["l"].size()} ${cfg["units"][k].size()} ${cfg["units"][k]["name"].find("b")} `;
					for (var v : cfg["units"][k]["list"]) { s += `${v},`; } for (auto& v : T[names[i & 1]]["l"]) { v += 1; } for (const auto& [t, v] : cfg["units"][k]["tags"]) { s += `${t}=${v} `; } return s;
				}
				for (int r = 0; r < 8; ++r) { note(of(r)); } note(cfg); note(T);
			)");
		});

		test("a_const_map_is_read_and_refuses_a_store", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				var V = {"a": {"n": 1, "l": [1, 2]}}; const map<string, map<string, int>> C = {"a": {"n": 3}};
				int reads(const var& v, const map<string, map<string, int>>& t, string k) { int s = 0; for (int i = 0; i < 4; ++i) { s += v[k]["n"] + v[k]["l"][i % 2] + t[k]["n"] + C["a"]["n"] + C[k]["n"]; } return s; }
				void one(const var& v, string k) { v[k]["n"] = 1; } void two(const var& v, string k) { v[k]["n"] += 1; } void three(const var& v, string k) { v["a"]["l"][0] = 1; } void four(const var& v) { for (const auto& [k, e] : v) { e["n"] = 1; } }
				for (int r = 0; r < 4; ++r) { note(reads(V, C, "a")); note(tried([&]() { one(V, "a"); }) + tried([&]() { two(V, "none"); }) + tried([&]() { three(V, "a"); }) + tried([&]() { four(V); })); note(tried([&]() { note(reads(V, C, "none")); })); } note(V);
			)");
		});

		test("workers_walk_their_own_maps", [this]() {
			agree(R"(
				var cfg = {"units": {"a": {"hp": 5, "name": "ann", "l": [1, 2]}, "b": {"hp": 7, "name": "bob", "l": [3, 4]}}}; map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; array<string> names = ["a", "b"]; array<int> turns = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]; array<int> out = []; array<string> texts = [];
				for (int i : turns) { out.push(0); texts.push(""); } array<map<string, map<string, int>>> rows = []; for (int i : turns) { rows.push({"a": {"n": i}}); }
				parallel_for (int i : turns) { string k = names[i & 1]; int s = 0; for (int j = 0; j < 20; ++j) { s += cfg["units"][k]["hp"] + T[names[j & 1]]["n"] + cfg["units"][names[i & 1]]["l"][j & 1]; } out[i] = s; texts[i] = cfg["units"][k]["name"]; map<string, map<string, int>> own = {"a": {"n": 0}}; for (int j = 0; j < 20; ++j) { own["a"]["n"] += j; own["a"][`k${j % 3}`] = own["a"]["n"]; } out[i] += own["a"]["n"] + own["a"]["k1"]; }
				note(out); note(texts); parallel_for (auto& row : rows) { for (int j = 0; j < 20; ++j) { row["a"]["n"] += T["b"]["n"]; row["a"]["m"] = row["a"]["n"]; } } note(rows); note(cfg); note(T);
			)");
		});

		test("a_name_bound_to_one_entry_after_another", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				array<string> names = ["a", "b"]; map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; var V = {"a": {"n": 1, "t": "x"}, "b": {"n": 2, "t": "y"}}; map<int, int> ints = {0: 1, 1: 2}; map<string, float> floats = {"a": 1.5, "b": 2.5}; map<string, string> texts = {"a": "p", "b": "q"};
				map<string, array<int>> lists = {"a": [1, 2], "b": [3, 4]}; class Unit { int hp = 1; string id = "u"; Unit(int a) { hp = a; } int hit(int by) { hp -= by; return hp; } } map<string, Unit> units = {"a": Unit(10), "b": Unit(20)}; map<string, shared_ptr<Unit>> held = {"a": make_shared<Unit>(30), "b": make_shared<Unit>(40)};
				int reads(map<string, map<string, int>>& m, var& v, int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						map<string, int>& a = m[names[i & 1]]; s += a["n"]; a["n"] += 1; const map<string, int>& c = m[names[i & 1]]; s += c["n"]; auto& d = m["a"]; d["n"] = s; s += d["n"] % 7; const auto& e = m[names[i & 1]]; s += e["n"] % 5;
						var& w = v[names[i & 1]]; s += w["n"]; w["n"] = s % 11; w["t"] += "!"; const var& x = v["b"]; s += x["n"]; int& deep = m["a"]["n"]; deep += 1; deep = deep * 2 % 97; s += deep; var& far = v[names[i & 1]]["n"]; far += 1; s += far;
						int& k = ints[i & 1]; k += i; ++k; s += k; float& f = floats[names[i & 1]]; f *= 1.5; f = f > 100.0 ? 1.0 : f; s += int(f); string& t = texts[names[i & 1]]; t += "."; t = t.size() > 6 ? "z" : t; s += t.size(); array<int>& l = lists[names[i & 1]]; l[i & 1] += 1; l.push(i); s += l[1] + l.size();
						Unit& u = units[names[i & 1]]; s += u.hit(1) + u.hp; u.hp += 2; Unit& h = held[names[i & 1]]; s += h.hit(1) + h.hp; shared_ptr<Unit>& p = held["a"]; s += p.hp; const Unit& cu = units["b"]; s += cu.hp + cu.id.size();
					}
					return s;
				}
				for (int r = 0; r < 4; ++r) { note(reads(T, V, 3 + r * 9)); } note(T); note(V); note(ints); note(floats); note(texts); note(lists); note(`${units["a"].hp} ${units["b"].hp} ${held["a"].hp} ${held["b"].hp} ${held["a"].use_count()}`);
				void changed(map<string, map<string, int>>& m, var& v, int how) {
					string s = "";
					for (int i = 0; i < 4; ++i) {
						string k = names[i & 1]; map<string, int>& a = m[k]; var& w = v[k]; int& n = m[k]["n"]; a["n"] = i; w["n"] = i;
						if (how == 1) { m.erase(k); v.erase(k); } else if (how == 2) { m.clear(); v.clear(); } else if (how == 3) { m = {"a": {"n": 50}, "b": {"n": 60}}; v = {"a": {"n": 50}, "b": {"n": 60}}; } else if (how == 4) { m[k] = {"n": 70}; v[k] = 5; }
						else if (how == 5) { m.erase(k); m[k] = {"n": 80}; v.erase(k); v[k] = {"n": 90}; } else if (how == 6) { for (int j = 0; j < 40; ++j) { m[`g${i}_${j}`] = {"n": j}; v[`g${i}_${j}`] = j; } } else if (how == 7) { m[k].clear(); v[k].clear(); } else if (how == 8) { map<string, map<string, int>> other = m; m = other; var o = v; v = o; }
						s += tried([&]() { s += `${a["n"]} `; }) + tried([&]() { s += `${w["n"]} `; }) + tried([&]() { s += `${n} `; }) + tried([&]() { a["n"] += 5; }) + tried([&]() { w["n"] = 6; }) + tried([&]() { n = 7; }) + tried([&]() { s += `${m[k]} ${v[k]} `; }) + "|";
						if (how != 0) { m = {"a": {"n": 1}, "b": {"n": 2}}; v = {"a": {"n": 1}, "b": {"n": 2}}; }
					}
					note(s);
				}
				void in_place(map<string, map<string, int>>& m, var& v, int how) {
					string s = "";
					try {
						for (int i = 0; i < 6; ++i) {
							string k = names[i & 1]; map<string, int>& a = m[k]; a["n"] += i; var& w = v[k]; w["n"] = i; s += `${a["n"]} ${w["n"]} `; if (i < 3) { continue; }
							if (how == 1) { m.erase(k); } else if (how == 2) { m.clear(); } else if (how == 3) { m = {"a": {"n": 50}, "b": {"n": 60}}; } else if (how == 4) { m[k] = {"n": 70}; } else if (how == 5) { m.erase(k); m[k] = {"n": 80}; } else if (how == 6) { for (int j = 0; j < 40; ++j) { m[`g${j}`] = {"n": j}; } } else if (how == 7) { v.erase(k); } else if (how == 8) { v = 5; } else if (how == 9) { v[k] = "s"; } else if (how == 10) { v = {"a": {"n": 7}, "b": {"n": 8}}; }
							s += `${w["n"]} `; w["n"] += 1; s += `${a["n"]} `; a["n"] += 1; a["n"] = a["n"] * 2; s += `${a["n"]} ${a.size()} `;
						}
					} catch (e) { s += `[${e.message}]`; }
					note(s); m = {"a": {"n": 1}, "b": {"n": 2}}; v = {"a": {"n": 1}, "b": {"n": 2}};
				}
				T = {"a": {"n": 1}, "b": {"n": 2}}; V = {"a": {"n": 1}, "b": {"n": 2}}; for (int r = 0; r < 3; ++r) { for (int how = 0; how <= 8; ++how) { changed(T, V, how); } for (int how = 0; how <= 10; ++how) { in_place(T, V, how); } }
				class Elf : Unit { int bow = 2; Elf(int a) : Unit(a) {} }
				void objects(map<string, shared_ptr<Unit>>& m) {
					string s = "";
					for (int i = 0; i < 8; ++i) {
						Unit& u = m[names[i & 1]]; u.hp += i; s += `${u.hp} `; const Unit& same = m["a"]; s += `${same.hp} ${m["a"].use_count()} `;
						if (i == 3) { m[names[i & 1]] = make_shared<Elf>(5); s += tried([&]() { s += `${u.hp} `; }); } if (i == 4) { shared_ptr<Unit> keep = m["a"]; m.erase("a"); s += `${u.hp} ${same.hp} `; m["a"] = keep; } if (i == 5) { m["b"] = null; s += tried([&]() { s += `${u.hp} `; }) + tried([&]() { Unit& none = m["b"]; s += `${none.hp} `; }); m["b"] = make_shared<Unit>(6); }
					}
					note(s);
				}
				for (int r = 0; r < 4; ++r) { objects(held); }
				void missing(map<string, map<string, int>>& m, var& v) { for (int i = 0; i < 4; ++i) { note(tried([&]() { map<string, int>& a = m[`z${i}`]; a["n"] = i; }) + tried([&]() { var& w = v[`z${i}`]; w["n"] = i; }) + tried([&]() { int& n = m["a"][`y${i}`]; n = i; }) + tried([&]() { const map<string, int>& c = m["none"]; note(c); })); } note(`${m} ${v}`); } missing(T, V);
				void walk(var& root) { var& at = root; string s = ""; for (int i = 0; i < 3; ++i) { var& next = at["next"]; next["seen"] = i; s += `${next["id"]} `; for (int j = 0; j < 2; ++j) { var& deeper = next["next"]; if (deeper == null) { s += "end "; break; } s += `${deeper["id"]} `; } } note(`${s}${root}`); } var chain = {"id": 0, "next": {"id": 1, "next": {"id": 2, "next": null}}}; for (int r = 0; r < 3; ++r) { walk(chain); }
			)");
		});

		test("an_entry_given_to_a_parameter", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				array<string> names = ["a", "b"]; map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; var V = {"a": {"n": 1}, "b": {"n": 2}}; map<string, int> ints = {"a": 1, "b": 2}; map<string, string> texts = {"a": "p", "b": "q"}; map<string, map<string, map<string, int>>> deep = {"a": {"x": {"n": 5}}, "b": {"x": {"n": 6}}};
				class Unit { int hp = 1; Unit(int a) { hp = a; } int worth() { return hp * 2; } } class Elf : Unit { int bow = 3; Elf(int a) : Unit(a) {} int worth() override { return hp * 3 + bow; } } map<string, Unit> units = {"a": Unit(10), "b": Unit(20)}; map<string, shared_ptr<Unit>> held = {"a": make_shared<Unit>(30), "b": make_shared<Elf>(40)}; map<string, shared_ptr<Elf>> elves = {"a": make_shared<Elf>(1), "b": make_shared<Elf>(2)};
				int take(const map<string, int>& u) { return u["n"]; } int put(map<string, int>& u, int v) { u["n"] += v; return u["n"]; } int takes(var& u) { u["n"] += 1; return u["n"]; } int any(const var& u) { return u["n"]; } int autos(auto& u) { return u["n"]; } int copy(map<string, int> u) { u["n"] = -1; return u["n"]; } int copied(var u) { u["n"] = -2; return u["n"]; }
				void bump(int& n, int by) { n += by; } void join(string& s, const string& t) { s += t; s = s.size() > 9 ? t : s; } int look(const int& n) { return n * 2; } void loose(var& v, int i) { if (i % 3 == 0) { v = i; } else if (i % 3 == 1) { v = `t${i}`; } else { v = {"n": i}; } }
				int hit(Unit& u) { u.hp -= 1; return u.hp + u.worth(); } int by_handle(shared_ptr<Unit>& p) { p.hp += 1; return p.hp; } int elf(const Elf& e) { return e.bow + e.worth(); } void swap_two(map<string, int>& a, map<string, int>& b) { map<string, int> t = a; a = b; b = t; } void reseat(shared_ptr<Unit>& p, int v) { p = make_shared<Unit>(v); }
				int on(map<string, int>& u, int n) { return n == 0 ? put(u, 1) : on(u, n - 1); } int twice(map<string, int>& u) { return take(u) + put(u, 2) + take(u); } int nested(map<string, map<string, int>>& m, string k) { return take(m[k]) + put(m[k], 1) + any(m[k]); }
				struct_of of_(int i) { return struct_of(T[names[i & 1]], i); }
				int run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						string k = names[i & 1]; s += take(T[k]) + put(T[names[i & 1]], i) + takes(V[k]) + any(V["a"]) + any(T[k]) + autos(T[k]) + autos(V[k]) + copy(T[k]) + copied(V[k]) + take(deep[k]["x"]) + put(deep[names[i & 1]]["x"], 1);
						bump(ints[k], i); bump(T["b"]["n"], 2); bump(deep["a"]["x"]["n"], 1); join(texts[k], "z"); join(texts["a"], texts["b"]); s += look(ints[k]) + look(T[k]["n"]) + texts[k].size(); s += hit(units[k]) + hit(held[k]) + hit(elves[k]) + elf(elves[k]) + by_handle(held["a"]); swap_two(T["a"], T["b"]); if (i % 4 == 0) { reseat(held["a"], i); }
						s += on(T[k], i % 4) + twice(T[k]) + nested(deep[k], "x");
					}
					return s;
				}
				class struct_of { int v = 0; struct_of(const map<string, int>& u, int i) { v = u["n"] + i; } }
				for (int r = 0; r < 4; ++r) { note(run(2 + r * 7)); note(of_(r).v); } note(T); note(V); note(ints); note(texts); note(deep); note(`${units["a"].hp} ${held["a"].hp} ${held["a"].use_count()} ${elves["b"].hp}`);
				for (int r = 0; r < 7; ++r) { loose(V["a"], r); note(V); } V = {"a": {"n": 1}, "b": {"n": 2}};
				function<int()> keep(map<string, int>& u) { return [&u]() { u["n"] += 1; return u["n"]; }; } map<string, int>& same(map<string, int>& u) { return u; } for (int r = 0; r < 4; ++r) { var f = keep(T["a"]); note(f() + f()); same(T["b"])["n"] += 3; map<string, int>& back = same(T[names[r & 1]]); back["n"] += 1; note(T); }
				coroutine int steps(string k) { map<string, int>& u = T[k]; for (int i = 0; i < 3; ++i) { u["n"] += 1; yield take(u); int& n = T[k]["n"]; n += 1; yield n; } } void walk(int r) { auto c = steps(names[r & 1]); for (int j = 0; j < 6; ++j) { int got = c.next(); T[`c${got}`] = {"n": got}; if (r == 3 && got % 5 == 0) { T.erase(names[r & 1]); } note(got); } } for (int r = 0; r < 4; ++r) { note(tried([&]() { walk(r); })); }
			)");
		});

		test("a_whole_vector_under_a_key_of_every_kind", [this]() {
			agree(R"(
				class Unit { math::vec3 at = math::vec3(0, 0, 0); map<string, math::ivec2> cells = {}; }
				map<string, math::vec3> places = {}; map<string, Unit> units = {"a": Unit(), "b": Unit()};
				void put(map<string, math::ivec2>& cells, const string& k, int n) { cells[k] = math::ivec2(n, n + 1); }
				string of(int i, array<string>& names) {
					map<string, math::ivec2> cells = {}; map<int, math::vec2> rows = {}; map<char, math::color> tints = {}; array<math::ivec2> line = [math::ivec2(0, 0), math::ivec2(0, 0)]; string k = names[i & 1];
					for (int r = 0; r < 3; ++r) { cells[k] = math::ivec2(r, i); cells[`${k}${r}`] = math::ivec2(i, r); cells["b"] = math::ivec2(r, r); rows[r & 1] = math::vec2(r, 0.5); tints['x'] = math::color(0.5, 0.25, 0.0, 1.0); line[r & 1] = math::ivec2(r, i); }
					put(cells, k, i); put(cells, "new", i); places[k] = math::vec3(i, 1, 2); places[names[i & 1] + "!"] = math::vec3(1, i, 2); units[k].at = math::vec3(i, i, i); units[names[i & 1]].cells[k] = math::ivec2(i, 7);
					return `${cells} ${rows} ${tints} ${line} ${units[k].at} ${units[k].cells}`;
				}
				array<string> names = ["a", "a key past sixteen bytes"]; units[names[1]] = Unit();
				for (int r = 0; r < 6; ++r) { note(of(r, names)); }
				note(places);
			)");
		});

		test("a_later_argument_or_the_callee_changes_the_map", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } } string log = "";
				map<string, map<string, int>> T = {}; var V = {}; map<string, int> I = {}; void back() { T = {"a": {"n": 1}, "b": {"n": 2}}; V = {"a": {"n": 1}, "b": {"n": 2}}; I = {"a": 1, "b": 2}; }
				int change(int how) {
					if (how == 1) { T.erase("a"); V.erase("a"); I.erase("a"); } else if (how == 2) { T.clear(); V.clear(); I.clear(); } else if (how == 3) { T = {"a": {"n": 50}}; V = {"a": {"n": 50}}; I = {"a": 50}; } else if (how == 4) { T["a"] = {"n": 70}; V["a"] = {"n": 70}; I["a"] = 70; }
					else if (how == 5) { T.erase("a"); T["a"] = {"n": 80}; V.erase("a"); V["a"] = {"n": 80}; I.erase("a"); I["a"] = 80; } else if (how == 6) { for (int j = 0; j < 40; ++j) { T[`g${j}`] = {"n": j}; V[`g${j}`] = j; I[`g${j}`] = j; } } else if (how == 7) { T.erase("b"); V.erase("b"); I.erase("b"); } return how;
				}
				int ahead(map<string, int>& u, int how) { u["n"] += 1; return u["n"] * 10 + how; } int aheadv(var& u, int how) { u["n"] += 1; return u["n"] * 10 + how; } int aheadi(int& u, int how) { u += 1; return u * 10 + how; } int two(map<string, int>& u, int how, map<string, int>& w) { u["n"] += 1; w["n"] += 1; return u["n"] * 100 + w["n"]; }
				int within(map<string, int>& u, int how) { int first = u["n"]; change(how); u["n"] += 1; return first * 100 + u["n"]; } int withinv(var& u, int how) { int first = u["n"]; change(how); u["n"] += 1; return first * 100 + u["n"]; } int withini(int& u, int how) { int first = u; change(how); u += 1; return first * 100 + u; }
				for (int r = 0; r < 3; ++r) { for (int how = 0; how <= 7; ++how) {
					back(); note(`${how}` + tried([&]() { note(ahead(T["a"], change(how))); }) + `${T}`); back(); note(tried([&]() { note(aheadv(V["a"], change(how))); }) + `${V}`); back(); note(tried([&]() { note(aheadi(I["a"], change(how))); }) + `${I}`); back(); note(tried([&]() { note(two(T["a"], change(how), T["b"])); }) + `${T}`);
					back(); note(tried([&]() { note(within(T["a"], how)); }) + `${T}`); back(); note(tried([&]() { note(withinv(V["a"], how)); }) + `${V}`); back(); note(tried([&]() { note(withini(I["a"], how)); }) + `${I}`);
				} }
				class P { int v = 0; P(int a) { v = a; } P(const P& o) { v = o.v; log += `c${v} `; } ~P() { log += `~${v} `; } } map<string, P> ps = {}; void fill() { ps = {}; ps["a"] = P(1); ps["b"] = P(2); log = ""; } int drop(int how) { if (how == 1) { ps.erase("a"); } else if (how == 2) { ps.clear(); } else if (how == 3) { ps = {}; } else if (how == 4) { ps["a"] = P(9); } log += "dropped "; return how; }
				int of(P& p, int how) { log += "in "; return p.v; } int inside(P& p, int how) { int v = p.v; drop(how); log += "after "; return v + p.v; } for (int r = 0; r < 3; ++r) { for (int how = 0; how <= 4; ++how) { fill(); note(tried([&]() { note(of(ps["a"], drop(how))); }) + log); fill(); note(tried([&]() { note(inside(ps["a"], how)); }) + log); } }
				map<string, P> made(int i) { map<string, P> m; m["a"] = P(i); log += "made "; return m; } for (int r = 0; r < 4; ++r) { log = ""; note(of(made(r)["a"], 0)); note(log); log = ""; { const P& kept = made(r)["a"]; log += `kept ${kept.v} `; } note(log); }
			)");
		});

		test("what_a_reference_to_an_entry_leaves_alive", [this]() {
			agree(R"(
				string log = ""; class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; log += `c${n} `; } ~C() { log += `~${n} `; } } array<string> names = ["a", "b"];
				map<string, C> two(int i) { map<string, C> m; m["a"] = C(i); m["b"] = C(i + 1); log = ""; return m; }
				map<string, C> back() { map<string, C> m = two(1); int s = 0; for (int i = 0; i < 4; ++i) { C& c = m[names[i & 1]]; s += c.n; } log += `s${s} `; return m; } var backv() { var m = two(3); int s = 0; for (int i = 0; i < 4; ++i) { var& c = m[names[i & 1]]; s += c.n; } log += `s${s} `; return m; }
				map<string, map<string, C>> inner() { map<string, map<string, C>> m; m["a"] = two(5); log = ""; int s = 0; for (int i = 0; i < 3; ++i) { map<string, C>& c = m["a"]; s += c["b"].n; } log += `s${s} `; return m; }
				void popped() { array<map<string, C>> rows; rows.push(two(7)); log = ""; int s = 0; for (int i = 0; i < 3; ++i) { C& c = rows[0]["a"]; s += c.n; } log += "pop "; map<string, C> last = rows.pop(); log += `got ${last.size()} ${s} `; }
				void blocks(int n) { for (int r = 0; r < n; ++r) { map<string, C> m = two(10 * r); for (int i = 0; i < 3; ++i) { C& c = m[names[i & 1]]; c.n += 1; } log += "end "; } log += "out "; } void given() { map<string, C> m = two(30); C& c = m["a"]; log += "x "; m = two(40); log += "y "; try { log += `${c.n} `; } catch (e) { log += `[${e.message}] `; } }
				void taken() { map<string, C> m = two(50); for (int i = 0; i < 2; ++i) { C& c = m["a"]; c.n += 1; } map<string, C> into = m; log += `copied ${into.size()} ${m.size()} `; C copy = into["a"]; C& r = into["a"]; r = copy; log += "assigned "; } int down(map<string, C>& m, int n) { C& c = m[names[n & 1]]; c.n += 1; if (n == 0) { return c.n; } return down(m, n - 1); } int tail(int n, int s) { map<string, C> m = two(60 + n); C& c = m["a"]; s += c.n; if (n == 0) { return s; } return tail(n - 1, s); }
				for (int r = 0; r < 4; ++r) {
					{ map<string, C> a = back(); log += "| "; } note(log); { var b = backv(); log += "| "; } note(log); { var d = inner(); log += "| "; } note(log); popped(); note(log); log = ""; blocks(3); note(log); given(); note(log); taken(); note(log); { map<string, C> m = two(70); log += `${down(m, 5)} `; } note(log); log = ""; log += `${tail(3, 0)} `; note(log);
				}
				function<int()> captured() { map<string, C> m = two(80); C& c = m["a"]; log += "x "; return [c]() { return c.n; }; } function<int()> by_map() { map<string, C> m = two(90); C& c = m["a"]; c.n += 1; return [m]() { return m["a"].n; }; } for (int r = 0; r < 3; ++r) { { var f = captured(); log += `${f()} `; } note(log); { var g = by_map(); log += `${g()} `; } note(log); }
			)");
		});

		// a name's reference stays in its slot past the name, and owns nothing: the container is its owner's alone all the while, and moves where C++ moves it
		test("a_reference_makes_no_copy_of_its_container", [this]() {
			agree(R"(
				string log = ""; class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; log += `c${n} `; } ~C() { log += `~${n} `; } } class Rows { array<C> kept; Rows(array<C> a) { kept = a; } } class Table { map<int, C> kept; Table(map<int, C> a) { kept = a; } } class Hold { var kept; }
				array<C> row(int i) { array<C> t; t.push(C(i)); t.push(C(i + 1)); log = ""; return t; } map<int, C> table(int i) { map<int, C> t; t[0] = C(i); t[1] = C(i + 1); log = ""; return t; }
				array<var> loose() { array<C> t = row(1); int s = 0; for (int i = 0; i < 2; ++i) { const C& c = t[i]; s += c.n; } log += `s${s} `; return t; } map<int, var> loose_map() { map<int, C> t = table(1); int s = 0; for (int i = 0; i < 2; ++i) { const C& c = t[i]; s += c.n; } log += `s${s} `; return t; }
				Rows made() { array<C> t = row(3); int s = 0; for (int i = 0; i < 2; ++i) { C& c = t[i]; s += c.n; } log += `s${s} `; return t; } Table made_map() { map<int, C> t = table(3); int s = 0; for (int i = 0; i < 2; ++i) { C& c = t[i]; s += c.n; } log += `s${s} `; return t; }
				array<C> typed() { var t = [C(5), C(6)]; log = ""; int s = 0; for (int i = 0; i < 2; ++i) { var& c = t[i]; s += c.n; } log += `s${s} `; return t; } map<int, C> typed_map() { var t = {0: C(5), 1: C(6)}; log = ""; int s = 0; for (int i = 0; i < 2; ++i) { var& c = t[i]; s += c.n; } log += `s${s} `; return t; }
				array<var> block(bool early) { array<C> t = row(7); { const C& c = t[0]; log += `b${c.n} `; } for (int i = 0; i < 2; ++i) { const C& c = t[i]; if (early && i == 1) { break; } log += `${c.n} `; } return t; } map<int, var> block_map(bool early) { map<int, C> t = table(7); { const C& c = t[0]; log += `b${c.n} `; } for (int i = 0; i < 2; ++i) { const C& c = t[i]; if (early && i == 1) { break; } log += `${c.n} `; } return t; }
				array<var> nested(int n) { array<C> t = row(9); int s = 0; for (int i = 0; i < 2; ++i) { const C& c = t[i]; s += c.n; if (n > 0) { array<var> under = nested(n - 1); s += under.size(); } } log += `s${s} `; return t; } map<int, var> nested_map(int n) { map<int, C> t = table(9); int s = 0; for (int i = 0; i < 2; ++i) { const C& c = t[i]; s += c.n; if (n > 0) { map<int, var> under = nested_map(n - 1); s += under.size(); } } log += `s${s} `; return t; }
				array<var> again() { array<C> t = row(11); int s = 0; for (int r = 0; r < 3; ++r) { for (int i = 0; i < 2; ++i) { C& c = t[i]; c.n += 1; s += c.n; } array<C> copy = t; log += `r${copy.size()} `; } log += `s${s} `; return t; } map<int, var> again_map() { map<int, C> t = table(11); int s = 0; for (int r = 0; r < 3; ++r) { for (int i = 0; i < 2; ++i) { C& c = t[i]; c.n += 1; s += c.n; } map<int, C> copy = t; log += `r${copy.size()} `; } log += `s${s} `; return t; }
				Hold held(bool which) { Hold h; array<C> t = row(13); map<int, C> m = table(15); int s = 0; for (int i = 0; i < 2; ++i) { C& c = t[i]; C& d = m[i]; s += c.n + d.n; } log += `s${s} `; if (which) { h.kept = t; } else { h.kept = m; } log += "kept "; return h; }
				array<var> live() { array<C> t = row(17); const C& c = t[0]; log += `l${c.n} `; return t; } map<int, var> live_map() { map<int, C> t = table(17); C& c = t[0]; log += `l${c.n} `; return t; } array<C> live_typed() { var t = [C(17), C(18)]; log = ""; var& c = t[0]; log += `l${c.n} `; return t; } map<int, C> live_typed_map() { var t = {0: C(17), 1: C(18)}; log = ""; var& c = t[0]; log += `l${c.n} `; return t; }
				function<int()> peek; array<var> seen() { array<C> t = row(19); C& c = t[0]; peek = [&c]() { c.n += 1; return c.n; }; return t; } map<int, var> seen_map() { map<int, C> t = table(19); C& c = t[0]; peek = [&c]() { c.n += 1; return c.n; }; return t; } array<C> seen_typed() { var t = [C(19)]; log = ""; var& c = t[0]; peek = [&c]() { return c.n; }; return t; } map<int, C> seen_typed_map() { var t = {0: C(19)}; log = ""; var& c = t[0]; peek = [&c]() { return c.n; }; return t; }
				string peeked() { try { return `p${peek()} `; } catch (e) { return `[${e.message}] `; } }
				for (int r = 0; r < 4; ++r) {
					{ var a = live(); log += `| ${a.size()} `; } note(log); { var a = live_map(); log += `| ${a.size()} `; } note(log); { var a = live_typed(); log += `| ${a.size()} `; } note(log); { var a = live_typed_map(); log += `| ${a.size()} `; } note(log);
					{ var a = seen(); log += peeked(); log += `| ${a[0].n} `; } note(log + peeked()); { var a = seen_map(); log += peeked(); log += `| ${a[0].n} `; } note(log + peeked()); { var a = seen_typed(); log += peeked() + "| "; } note(log + peeked()); { var a = seen_typed_map(); log += peeked() + "| "; } note(log + peeked());
					{ var a = loose(); log += `| ${a.size()} `; } note(log); { var a = loose_map(); log += `| ${a.size()} `; } note(log); { Rows a = made(); log += `| ${a.kept.size()} `; } note(log); { Table a = made_map(); log += `| ${a.kept.size()} `; } note(log); { var a = typed(); log += `| ${a.size()} `; } note(log); { var a = typed_map(); log += `| ${a.size()} `; } note(log);
					{ var a = block(r % 2 == 0); log += `| ${a.size()} `; } note(log); { var a = block_map(r % 2 == 0); log += `| ${a.size()} `; } note(log); { var a = nested(2); log += `| ${a.size()} `; } note(log); { var a = nested_map(2); log += `| ${a.size()} `; } note(log); { var a = again(); log += `| ${a.size()} `; } note(log); { var a = again_map(); log += `| ${a.size()} `; } note(log); { Hold a = held(r % 2 == 0); log += "| "; } note(log);
				}
			)");
			for (const std::string made : { "array<C> t; t.push(C(1)); t.push(C(2));", "map<int, C> t; t[0] = C(1); t[1] = C(2);" }) {
				for (const std::string named : { "{ C& c = t[0]; log += `${c.n} `; }", "const C& c = t[0]; log += `${c.n} `;", "for (int i = 0; i < 1; ++i) { const C& c = t[i]; log += `${c.n} `; }" }) {
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					const std::string to = made[0] == 'a' ? "array<var>" : "map<int, var>";
					check_eq(std::string("1 | ~2 ~1 "), e->execute("string log = \"\"; class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; log += `c${n} `; } ~C() { log += `~${n} `; } }\n" +
						to + " made() { " + made + " log = \"\"; " + named + " return t; } { var a = made(); log += \"| \"; } log;").to_string(), made + " " + named);
				}
			}
		});

		test("what_is_stored_through_a_reference_to_an_entry", [this]() {
			agree(R"(
				string tried(function<void()> f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } } string log = ""; using math::vec2;
				class S { int x = 0; S(int a) { x = a; } S(const S& o) { x = o.x; log += `c${x} `; } S& operator=(const S& o) { x = o.x + 100; log += `=${x} `; return this; } ~S() { log += `~${x} `; } } class Plain { int x = 0; Plain(int a) { x = a; } } enum Shade { dark, pale = 4 }
				map<string, int> ints = {"a": 1}; map<string, float> floats = {"a": 1.5}; map<string, string> texts = {"a": "t"}; map<string, bool> bools = {"a": true}; map<string, char> chars = {"a": 'c'}; map<string, Shade> shades = {"a": Shade.dark}; map<string, S> objs = {"a": S(1), "b": S(2)}; map<string, Plain> plains = {"a": Plain(1), "b": Plain(2)}; map<string, shared_ptr<Plain>> ptrs = {"a": make_shared<Plain>(1), "b": make_shared<Plain>(2)}; map<string, array<int>> lists = {"a": [1]}; map<string, vec2> places = {"a": vec2(1, 2)}; var any = {"a": 1, "o": S(5), "p": make_shared<Plain>(7)}; map<string, var> loose = {"a": 1};
				void run(string k, int i) {
					int& n = ints[k]; n = i; n += 2; n -= 1; n *= 3; n++; --n; n = int(2.5); note(tried([&]() { var v = "s"; n = v; }) + tried([&]() { var v = 2.5; n = v; }) + `${n} ${ints}`); float& f = floats[k]; f = i; f += 1; f *= 0.5; note(`${f} ${floats}`); string& t = texts[k]; t = "new"; t += `${i}`; t += 'x'; string u = t; u += "own"; note(`${t} ${u} ${texts} ${t.size()}`); bool& b = bools[k]; b = !b; char& c = chars[k]; c = 'z'; Shade& s = shades[k]; s = Shade.pale; note(`${bools} ${chars} ${shades}`);
					var& v = any[k]; v = "text"; v += "!"; note(any[k]); v = 2.5; v *= 2; note(any[k]); v = {"n": 1}; v["n"] += 1; v["m"] = v["n"]; note(any[k]); v = null; note(any[k]); v = [1, 2]; v[0] += 1; v.push(3); note(any[k]); v = 5; v += 1; v++; note(any[k]); var& w = loose[k]; w = "x"; w += "y"; w = i; w += 1; note(loose);
					S& o = objs[k]; log = ""; o = S(i); o.x += 1; objs["b"] = o; o = objs["b"]; note(`${o.x} ${objs["b"].x} ${log}`); log = ""; var& q = any["o"]; q.x = i; q = S(9); note(`${any["o"].x} ${log}`); log = ""; S out = o; out.x = -1; note(`${o.x} ${log}`);
					Plain& p = plains[k]; p = plains["b"]; p.x += i; note(`${plains["a"].x} ${plains["b"].x}`); shared_ptr<Plain>& h = ptrs[k]; h = ptrs["b"]; h.x += 1; note(`${ptrs["a"].x} ${ptrs["b"].x} ${h.use_count()}`); h = make_shared<Plain>(i); note(`${ptrs["a"].x} ${ptrs["b"].x}`); h = null; note(tried([&]() { note(ptrs[k].x); })); ptrs[k] = make_shared<Plain>(1); note(h.x); Plain& object = ptrs[k]; object.x = 8; ptrs[k] = make_shared<Plain>(2); note(tried([&]() { note(object.x); }));
					array<int>& l = lists[k]; l = [i, i + 1]; l.push(9); l[0] = l[1] + l[2]; note(lists); l = l; note(lists[k].size()); vec2& at = places[k]; at.x = i; at.y += 1; at += vec2(1, 1); note(places); int& first = lists[k][0]; first += 1; float& x = floats["a"]; x = x + ints["a"]; note(`${lists} ${floats}`);
				}
				for (int r = 0; r < 4; ++r) { run("a", r); } log = "";
				void both(map<string, int>& m) { int& a = m["a"]; int& b = m["b"]; for (int i = 0; i < 5; ++i) { int t = a; a = b; b = t + i; int& again = m["a"]; again += b; b -= again; } note(m); } map<string, int> pair = {"a": 1, "b": 2}; for (int r = 0; r < 3; ++r) { both(pair); }
			)");
		});

		test("a_reference_to_an_entry_beside_workers", [this]() {
			agree(R"(
				map<string, map<string, int>> T = {"a": {"n": 1}, "b": {"n": 2}}; var V = {"a": {"n": 1}, "b": {"n": 2}}; array<string> names = ["a", "b"]; array<int> turns = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]; array<int> out = []; for (int i : turns) { out.push(0); }
				int take(const map<string, int>& u, int i) { return u["n"] + i; } int put(map<string, int>& u, int i) { u["n"] += i; return u["n"]; }
				void run() {
					map<string, int>& a = T["a"]; var& v = V["b"]; int& n = T["b"]["n"]; a["n"] += 1; v["n"] += 1; n += 1;
					parallel_for (int i : turns) { int s = 0; map<string, map<string, int>> own = {"a": {"n": i}, "b": {"n": 1}}; for (int j = 0; j < 20; ++j) { const map<string, int>& shared = T[names[j & 1]]; s += shared["n"] + take(T[names[j & 1]], j) + V[names[j & 1]]["n"]; map<string, int>& mine = own[names[j & 1]]; mine["n"] += j; s += put(own["a"], 1) + take(own[names[j & 1]], 1); if (j == 9) { own.erase("b"); own["b"] = {"n": 0}; } } out[i] = s; }
					a["n"] += 1; v["n"] += 1; n += 1; map<string, int>& again = T["a"]; again["n"] += 1; note(`${a["n"]} ${v["n"]} ${n} ${T} ${V}`); note(out);
				}
				for (int r = 0; r < 3; ++r) { run(); }
			)");
		});

		// each chain one instruction, whatever its first key is, with no value made of the steps between
		test("a_chain_of_keys_is_one_word", [this]() {
			const std::string source = R"(
				int reads(var& u, map<string, map<string, int>>& m, array<string>& names, string k, int i) { int s = 0; for (int r = 0; r < 3; ++r) { s += u[k]["hp"]; s += u[names[i]]["hp"]; s += m[k]["hp"]; s += m["a"]["hp"]; s += u["a"]["list"][i]; s += u[names[i]]["list"][1]; } return s; }
				void stores(var& u, map<string, map<string, int>>& m, array<string>& names, array<array<int>>& g, string k, int i, int n) { for (int r = 0; r < 3; ++r) { u[k]["hp"] = n; u[names[i]]["hp"] += n; m[k]["hp"] = n * 2 + r; m[names[i]]["hp"] = n; u["a"]["list"][i] = n; g[i + 1][i] = n; } }
				var U = {"a": {"hp": 1, "list": [1, 2]}, "b": {"hp": 2, "list": [3, 4]}}; map<string, map<string, int>> M = {"a": {"hp": 1}, "b": {"hp": 2}}; array<string> N = ["a", "b"]; array<array<int>> G = [[1, 2], [3, 4]];
				note(reads(U, M, N, "b", 1)); stores(U, M, N, G, "b", 0, 5); note(reads(U, M, N, "a", 0)); note(`${U} ${M} ${G}`);
			)";
			agree(source);
			const std::string read = listing(source, "reads"), stored = listing(source, "stores");
			for (const char* text : { "= s0[s3][\"hp\"]", "][\"hp\"]", "= s1[s3][\"hp\"]", "= s1[\"a\"][\"hp\"]", "= s0[\"a\"][\"list\"][s4]", "][\"list\"][1]" }) { check_true(read.find(text) != std::string::npos, std::string(text) + " in " + read); }
			for (const char* text : { "FIELD_PATH_SET s0[s4][\"hp\"] = s6", "FIELD_PATH_SET s1[s4][\"hp\"] = ", "][\"hp\"] += s6", "FIELD_PATH_SET s0[\"a\"][\"list\"][s5] = s6" }) { check_true(stored.find(text) != std::string::npos, std::string(text) + " in " + stored); }
			size_t sets = 0;
			for (size_t at = stored.find("FIELD_PATH_SET"); at != std::string::npos; at = stored.find("FIELD_PATH_SET", at + 1)) { ++sets; }
			check_true(sets >= 6, "every store of stores is one: " + stored);
		});

		test("a_program_that_is_run_again_after_a_change_keeps_its_tables", [this]() {
			std::string expected;
			for (const bool oracle : { true, false }) {
				auto e = make_default_engine();
				e->set_backend(oracle ? backend_type::interpreter : backend_type::vm);
				std::string got;
				e->add_function("note", [&got](const script_value& a_value) { got += a_value.to_string() + "\n"; });
				e->execute("var T = {\"a\": {\"n\": 1, \"m\": 5}, \"b\": {\"n\": 2, \"m\": 6}}; array<string> names = [\"a\", \"b\"];");
				for (const char* key : { "n", "m", "a key past sixteen bytes", "n" }) {
					e->execute(std::string("int step(int i) { T[names[i & 1]][\"") + key + "\"] = i; T[\"a\"][\"" + key + "\"] += 2; return T[names[i & 1]][\"" + key + "\"]; }");
					e->execute("for (int i = 0; i < 200; ++i) { step(i); } note(step(1)); note(T);");
				}
				if (oracle) { expected = got; } else { check_eq(expected, got); }
			}
		});

		// a breakpoint on each store stops there once a pass, and the store runs once
		test("a_debugger_stops_at_each_store", [this]() {
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			eng->execute("int walk(var& t, array<string>& names, int i) {\n t[names[i]][\"n\"] = i;\n t[\"a\"][\"n\"] += 2;\n t[names[i]][\"m\"] = 7;\n return t[\"a\"][\"n\"] * 100 + t[names[i]][\"m\"];\n}\nvar T = {\"a\": {\"n\": 1, \"m\": 1}, \"b\": {\"n\": 1, \"m\": 1}}; array<string> N = [\"a\", \"b\"];\n");
			for (int i = 0; i < 50; ++i) { check_eq(int64_t{207}, eng->execute("walk(T, N, 0);").as_int()); }
			auto& dbg = eng->debugger();
			std::mutex m;
			std::condition_variable cv;
			std::vector<int> lines;
			dbg.set_on_stopped([&](const jai::debug::stop_info& stop) {
				const std::lock_guard<std::mutex> held(m);
				lines.push_back(stop.line);
				cv.notify_all();
			});
			dbg.set_breakpoints("<script>", { 2, 3, 4 });
			dbg.set_enabled(true);
			int64_t result = 0;
			std::thread run([&] { result = eng->execute("walk(T, N, 1);").as_int(); });
			for (size_t stop = 1; stop <= 3; ++stop) {
				std::unique_lock<std::mutex> held(m);
				check_true(cv.wait_for(held, std::chrono::seconds(5), [&] { return lines.size() >= stop; }), "the breakpoint on a store stops");
				held.unlock();
				dbg.resume();
			}
			run.join();
			dbg.set_enabled(false);
			check_true(lines == std::vector<int>{ 2, 3, 4 }, "one stop at each store");
			check_eq(int64_t{ 407 }, result);
		});
	}

private:
	std::string listing(const std::string& a_source, const std::string& a_function) {
		std::string result;
		auto e = make_default_engine();
		e->set_backend(backend_type::vm);
		jai::detail::engine_access::register_vm(*e, true);
		jai::stdlib::register_all(*e);
		e->add_function("note", [](const script_value&) {});
		e->disassembly_sink([&](const std::string& a_listing, const std::string&) {
			const size_t at = a_listing.find("== reg " + a_function + " (");
			if (at != std::string::npos) { result = a_listing.substr(at, a_listing.find("\n== ", at) - at); }
		});
		e->execute(a_source);
		return result;
	}

	// one answer (what note() was given, and an error and its trace) on every backend and every way a register body's loops run
	void agree(const std::string& a_source, void (*a_bind)(jai::engine&) = nullptr) {
		using loops = jai::detail::engine_access::loops;
		auto answer = [&a_source, a_bind](backend_type a_backend, bool a_registers, bool a_reference, loops a_loops) {
			std::string result;
			auto e = make_default_engine();
			e->set_backend(a_backend);
			if (a_reference) { e->vm_reference_mode(true); }
			jai::detail::engine_access::register_vm(*e, a_registers);   // before the library: the VM reads it as it is made
			if (a_registers) { jai::detail::engine_access::register_loops(*e, a_loops); }
			jai::stdlib::register_all(*e);
			e->add_function("note", [&result](const script_value& a_value) { result += a_value.to_string() + "\n"; });
			if (a_bind) { a_bind(*e); }
			try {
				e->execute(a_source);
			} catch (const parse_error&) {   // a program no engine takes agrees with itself
				throw;
			} catch (const std::exception& error) {
				result += std::string(error.what()) + "\n" + e->format_stack_trace();
			}
			return result;
		};
		const std::string expected = answer(backend_type::interpreter, false, false, loops::when_hot);
		check_true(!expected.empty(), "the program notes its answers");
		check_eq(expected, answer(backend_type::vm, false, false, loops::when_hot), "the vm");
		check_eq(expected, answer(backend_type::vm, false, true, loops::when_hot), "the vm's reference mode");
		for (const loops way : { loops::when_hot, loops::at_once, loops::never }) {
			for (const bool reference : { false, true }) {
				check_eq(expected, answer(backend_type::vm, true, reference, way), "register form, loops " + std::to_string(static_cast<int>(way)) + (reference ? " over the reference mode" : ""));
			}
		}
	}
};
}
using register_map_paths_tests = jai::foundry::tests::register_map_paths_tests;
FOUNDRY_REGISTER(register_map_paths_tests)
