#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <array>
#include <string>

namespace jai::foundry::tests {

// What the register loop reads out of a map by itself, a reference it binds to an entry and an element a builtin is called on answer as the interpreter does
class register_map_read_tests : public suite {
public:
	register_map_read_tests() : suite("Register Map Reads") {}

	void forge_tests() override {
		test("a_map_is_read_by_every_kind_of_key_and_value", [this]() {
			agree(R"(
				enum Shade { dark, pale = 4 }
				class P { int v = 0; P(int a) { v = a; } ~P() { gone += `~${v} `; } }
				string gone = "";
				map<string, int> by_text = {"a": 1, "a key past sixteen bytes": 2}; map<int, string> by_int = {1: "one", 2: "two"}; map<char, float> by_char = {'x': 1.5};
				map<string, P> values = {"p": P(1)}; map<string, shared_ptr<P>> handles = {"h": make_shared<P>(2)}; map<string, array<int>> lists = {"l": [1, 2, 3]};
				map<string, map<string, int>> nested = {"in": {"gold": 7}}; var any = {"n": 1, "s": "text", "m": {"d": [4, 5]}, "z": null}; map<string, Shade> shades = {"e": Shade.pale};
				map<float, int> by_float = {0.0: 5, 1.0: 6}; map<bool, int> by_bool = {true: 1};
				string of(int i, string k, string far, map<string, int> own) {
					string s = `${by_text[k]} ${by_text[far]} ${by_int[1 + i % 2]} ${by_char['x']} ${values["p"].v} ${handles["h"].v} ${lists["l"][i % 3]} ${nested["in"]["gold"]}`;
					s += ` ${any["n"]} ${any["s"]} ${any["m"]["d"][i % 2]} ${any["z"] == null} ${shades["e"] == Shade.pale} ${by_float[-0.0]} ${by_float[1.0]} ${by_bool[true]} ${own["o"]}`;
					string t = by_int[2]; t += "!"; array<int> ys = lists["l"]; ys.push(9); var v = any["s"]; v += "?"; P p = values["p"]; p.v = 50; shared_ptr<P> h = handles["h"]; h.v += 1;
					int sum = by_text[k] + by_text[far] * 2 - by_text["a"]; sum += nested["in"]["gold"]; if (any["s"] == "text" && by_int[1] < by_int[2]) { sum += 100; }
					return s + ` ${t} ${ys} ${v} ${p.v} ${h.v} ${h.use_count()} ${sum} ${by_int} ${lists} ${any["s"]} ${values["p"].v};`;
				}
				string all = ""; for (int i = 0; i < 4; ++i) { all += of(i, "a", "a key past sixteen bytes", {"o": i}); } all + gone;
			)");
		});

		test("a_key_no_entry_has_raises_as_ever", [this]() {
			agree(R"(
				map<string, int> m = {"a": 1}; map<int, int> n = {1: 1}; var any = {"a": {"b": 1}}; string all = "";
				string at(string k) { try { return `${m[k]}`; } catch (e) { return `${e}`; } }
				string by(int k) { try { int got = n[k]; return `${got}`; } catch (e) { return `${e}`; } }
				string in(string k, string j) { try { return `${any[k][j]}`; } catch (e) { return `${e}`; } }
				string bound(string k) { try { int& r = m[k]; r += 1; return `${r}`; } catch (e) { return `${e}`; } }
				string wrong(var k) { try { return `${any[k]}`; } catch (e) { return `${e}`; } }
				for (int i = 0; i < 3; ++i) { all += at("a") + at("none") + by(1) + by(7) + in("a", "b") + in("a", "c") + in("x", "b") + bound("a") + bound("no") + wrong("a") + wrong(1) + wrong(null) + wrong(1.5); }
				all;
			)");
		});

		test("a_map_only_the_expression_holds", [this]() {
			agree(R"(
				string gone = "";
				class P { int v = 0; P(int a) { v = a; } ~P() { gone += `~${v} `; } }
				map<string, shared_ptr<P>> made(int i) { return {"a": make_shared<P>(i), "b": make_shared<P>(i + 100)}; }
				map<string, string> texts(string t) { return {"k": t + "!"}; }
				string of(int i) {
					string s = `${made(i)["a"].v} `; s += gone; shared_ptr<P> held = made(i + 10)["b"]; s += `${held.v} ${held.use_count()} ` + gone; s += texts(`t${i}`)["k"]; s += `${texts("ab")["k"].size()}`;
					const auto lent = made(i + 20); const shared_ptr<P>& r = lent["a"]; s += `${r.v} ${r.use_count()} `;
					return s + gone;
				}
				of(1) + of(2) + of(3) + gone;
			)");
		});

		test("a_reference_names_its_entry", [this]() {
			agree(R"(
				string gone = "";
				class P { int v = 0; P(int a) { v = a; } P(const P& o) { v = o.v + 1000; } ~P() { gone += `~${v} `; } }
				map<string, int> m = {"a": 1, "b": 2, "c": 3}; map<string, map<string, int>> mm = {"x": {"gold": 1}, "y": {"gold": 2}}; map<string, P> ps = {"p": P(1), "q": P(2)};
				map<string, shared_ptr<P>> hs = {"p": make_shared<P>(5), "q": make_shared<P>(6)}; var d = {"cost": {"gold": 5, "wood": 6}, "list": [1, 2], "n": 1}; map<int, float> f = {1: 1.0, 2: 2.0};
				array<string> keys = ["a", "b", "c"]; array<string> names = ["x", "y"]; array<string> pq = ["p", "q"];
				string of(int n) {
					string s = "";
					for (int i = 0; i < n; ++i) {
						int& r = m[keys[i % 3]]; r += 10; const map<string, int>& u = mm[names[i % 2]]; s += `${r} ${u["gold"]} `; map<string, int>& w = mm[names[i % 2]]; w["gold"] += 1; w[`n${i}`] = i; s += `${u.size()} `;
						P& p = ps[pq[i % 2]]; p.v += 1; P& o = hs[pq[i % 2]]; o.v += 1; shared_ptr<P>& h = hs[pq[i % 2]]; h.v += 1; if (i == 3) { h = make_shared<P>(50); } s += `${p.v} ${o.v} ${h.v} ${h.use_count()} `;
						var& c = d["cost"]; c["gold"] += 1; auto& l = d["list"]; l.push(i); var& n1 = d["n"]; n1 = i % 2 == 0 ? "text" : i; float& x = f[1 + i % 2]; x *= 2; x += 1;
						s += `${c["gold"]} ${l.size()} ${n1} ${x} ${d["n"]};`;
					}
					return s + `${m} ${mm} ${ps["p"].v} ${hs["p"].v} ${d} ${f}`;
				}
				of(7) + gone;
			)");
		});

		test("a_reference_whose_entry_goes_raises", [this]() {
			agree(R"(
				map<string, int> m = {}; map<string, map<string, int>> mm = {}; string all = "";
				string of(int i) {
					string s = ""; m = {"a": 1, "b": 2};
					int& r = m["a"]; if (i % 4 == 1) { m.erase("a"); } if (i % 4 == 2) { m.clear(); } if (i % 4 == 3) { m = {"a": 9}; }
					try { r += 1; s += `${r}`; } catch (e) { s += `${e}`; }
					if (i % 2 == 0) { m["a"] = 70; } try { s += `${r} ${m}`; } catch (e) { s += `${e}`; }
					mm = {"k": {"g": 1}}; const map<string, int>& u = mm["k"]; if (i % 3 == 1) { mm.erase("k"); } try { s += `${u["g"]}`; } catch (e) { s += `${e}`; }
					return s + ";";
				}
				for (int i = 0; i < 12; ++i) { all += of(i); } all;
			)");
		});

		test("one_declaration_names_entries_and_elements_in_turn", [this]() {
			agree(R"(
				var table = {"a": 1, "b": 2}; var list = [10, 20]; var deep = {"a": {"v": 1}, "b": {"v": 2}};
				string of(var where, var at, int n) { string s = ""; for (int i = 0; i < n; ++i) { var& r = where[at]; r += 1; s += `${r} `; } return s; }
				string both(int n) { string s = ""; for (int i = 0; i < n; ++i) { var from = i % 2 == 0 ? table : list; var at = i % 2 == 0 ? "a" : 1; var& r = from[at]; r += 1; s += `${r} ${table} ${list} `; } return s; }
				string kept(int n) { string s = ""; array<string> ks = ["a", "b"]; for (int i = 0; i < n; ++i) { var& r = deep[ks[i % 2]]; auto held = [&r]() { r["v"] += 1; return r["v"]; }; s += `${held()} ${held()} `; } return s; }
				of(table, "a", 3) + of(list, 0, 3) + of(table, "b", 2) + both(6) + kept(5) + `${deep}`;
			)");
		});

		test("a_builtin_reads_the_element_it_is_called_on", [this]() {
			agree(R"(
				class Sized { int n = 3; int size() { n += 1; return n; } bool empty() { return n > 5; } bool starts_with(string s) { n += 10; return s == "b"; } }
				array<string> k = ["", "a", "abc"]; map<string, string> m = {"x": "ab"}; map<string, array<int>> ml = {"x": [1, 2]}; array<array<int>> aa = [[1, 2], []]; array<var> any = ["ab", [1], {"q": 1}, 3, null];
				array<Sized> own = [Sized(), Sized()]; map<string, Sized> named = {"x": Sized()}; array<shared_ptr<Sized>> held = [make_shared<Sized>()]; array<utf8_string> us = [utf8_string("héé")];
				string of(int i) {
					string s = `${k[i % 3].size()} ${k[i % 3].empty()} ${m["x"].size()} ${ml["x"].size()} ${aa[i % 2].size()} ${aa[i % 2].empty()} ${us[0].size()} `;
					s += `${own[i % 2].size()} ${own[i % 2].empty()} ${named["x"].size()} ${held[0].size()} ${own[0].starts_with("b")} `; try { s += `${any[i % 5].size()} `; } catch (e) { s += `${e} `; }
					s += `${k[2].starts_with("ab")} ${k[2].find("c")} ${k[2].substr(1)} ${k[1].starts_with(k[1] = "b")} ${k[1]} ${m["x"].starts_with(m["x"] = "zz")} ${m["x"]} `; k[1] = "a"; m["x"] = "ab";
					k[1].append("!"); s += `${k[1]} ${k[1].size()}`; k[1] = "a"; ml["x"].push(i); s += ` ${ml["x"].back()} ${ml["x"].size()};`;
					return s;
				}
				string all = ""; for (int i = 0; i < 10; ++i) { all += of(i); } all + `${own[0].n} ${named["x"].n} ${held[0].n}`;
			)");
		});

		test("keys_of_a_class_and_an_enum", [this]() {
			agree(R"(
				enum Shade { dark, pale = 4 }
				class K { int a = 0; int b = 0; K(int x, int y) { a = x; b = y; } bool operator<(const K& o) { asked += 1; return a < o.a || (a == o.a && b < o.b); } }
				int asked = 0; map<K, int> m = {}; m[K(1, 2)] = 5; m[K(2, 1)] = 6; map<Shade, string> names = {Shade.dark: "dark", Shade.pale: "pale"}; map<var, int> mixed = {1: 1, "1": 2, 'c': 3};
				string of(int i) { K k = K(1 + i % 2, 2 - i % 2); int& r = m[k]; r += 1; string s = `${m[k]} ${r} ${names[Shade.pale]} ${mixed[1]} ${mixed["1"]} ${mixed['c']} `; var& v = mixed["1"]; v += 1; const string& n = names[Shade.dark]; return s + n + `${v} `; }
				string all = ""; for (int i = 0; i < 4; ++i) { all += of(i); } all + `${asked > 0}`;
			)");
		});

		test("workers_read_a_map", [this]() {
			agree(R"(
				map<string, int> m = {"a": 1, "b": 2}; map<string, map<string, int>> mm = {"x": {"gold": 3}}; array<string> ks = ["a", "b"]; array<int> out = []; for (int i = 0; i < 400; ++i) { out.push(i); }
				int at(int i) { const map<string, int>& u = mm["x"]; return m[ks[i % 2]] + u["gold"] + ks[i % 2].size() + mm["x"].size(); }
				array<int> got = parallel_transform(out, [](int i) { return at(i); }); int sum = 0; for (int g : got) { sum += g; } `${sum} ${got[0]} ${got[399]}`;
			)");
		});

		test("an_operator_takes_the_operands_the_general_operation_gives_it", [this]() {
			const std::string kinds = "[V(2.0), null, 3, 2.5, \"s\", 'c', true, N(), D(4.0), make_shared<V>(5.0), [1, 2], {\"a\": 1}, make_shared<D>(6.0), V(7.0)]";
			for (const std::string& taken : { std::string("V"), std::string("const V&"), std::string("shared_ptr<V>"), std::string("const shared_ptr<V>&"), std::string("float"), std::string("const float&"), std::string("string"),
			                                  std::string("const string&"), std::string("array<int>&"), std::string("const array<int>&"), std::string("var"), std::string("bool") }) {
				const std::string value = taken.find('V') != std::string::npos ? "o.x" : taken.find("float") != std::string::npos ? "o" : taken.find("array") != std::string::npos ? "o.size()" : "1.0";
				std::string program = "string all = \"\"; class N { float x = 9.0; } class V { float x = 0.0; V(float a) { x = a; } void operator+=(" + taken + " o) { x += " + value + "; } V operator-(" + taken + " o) { return V(x - " + value +
				                      "); } bool operator<(" + taken + " o) { return x < " + value + "; } bool operator==(" + taken + " o) { return x == " + value + "; } } class D : V { D(float a) : V(a) {} }\n";
				for (const std::string& step : { std::string("v += r; all += `${v.x} `;"), std::string("v = v - r; all += `${v.x} `;"), std::string("v -= r; all += `${v.x} `;"), std::string("all += `${v < r} `;"), std::string("all += `${v == r} `;"), std::string("all += `${v != r} `;") }) {
					const std::string name = "each" + std::to_string(program.size());
					program += "void " + name + "(array<var>& rs, int warm) { for (int i = 0; i < rs.size() * warm; ++i) { var r = rs[i / warm]; V v = V(1.0); try { " + step + " } catch (e) { all += `${i} ${e} `; } } }\n" +
					           "array<var> r" + name + " = " + kinds + "; " + name + "(r" + name + ", 1); " + name + "(r" + name + ", 3);\n";
				}
				agree(program + "all;", taken);
			}
		});

		// a remembered call of an operator with a T& parameter once named the caller's variable, and a store into the parameter reached it
		test("an_operator_is_given_its_operands_value_and_never_the_variable", [this]() {
			agree(R"(
				class A { int s = 0; A() {} A(int n) { s = n; }
					void operator*=(shared_ptr<A>& h) { h = make_shared<A>(77); } void operator|=(A& o) { o.s += 1; s += 2; } void operator&=(A& o) { o = A(9); } void operator^=(var& v) { v = 5; }
					void operator-=(array<int>& x) { x = [7]; } void operator+=(int& n) { n += 1; } void operator%=(string& t) { t += "!"; } int operator-(const int& n) { return s - n; } }
				string all = "";
				string w(A& a, int n) {
					shared_ptr<A> h = make_shared<A>(); A own; A val; var v = 3; array<int> xs = [1]; int k = 1; string t = "t"; string r = "";
					for (int i = 0; i < n; ++i) { a *= h; a |= own; a &= val; a *= h; a ^= v; a |= own; r += `${a - k}`; }
					r += ` ${h.s} ${own.s} ${val.s} ${v} `;
					for (int i = 0; i < n; ++i) { try { a -= xs; } catch (e) { r += `${e}`; } a |= own; try { a += k; } catch (e) { r += `${e}`; } try { a %= t; } catch (e) { r += `${e}`; } }
					return r + `${xs} ${k} ${t};`;
				}
				A a; w(a, 1) + w(a, 6) + w(a, 6);
			)");
			for (const auto& [type, first, second] : std::vector<std::array<std::string, 3>>{
				{"int", "5", "99"}, {"float", "1.5", "9.5"}, {"bool", "false", "true"}, {"char", "'a'", "'z'"}, {"string", "\"one\"", "\"two\""}, {"var", "5", "\"late\""}, {"array<int>", "[1, 2]", "[3]"}}) {
				agree(type + " G = " + first + "; class B { " + type + " x = " + first + "; " + type + " operator+(const " + type + "& o) { G = " + second + "; return o; } " + type + " operator-(const " + type + "& o) { x = " + second + "; return o; } " +
				      type + " own() { x = " + first + "; return this - x; } } string w(B& b, int n) { string r = \"\"; for (int i = 0; i < n; ++i) { G = " + first + "; r += `${b + G}`; b.x = " + first + "; r += `${b - b.x} ${b.own()};`; } return r; } B b; w(b, 1) + w(b, 6) + w(b, 6);", type);
			}
		});

		test("a_var_reference_operand_is_the_operands_object", [this]() {
			agree(R"JAI(
				string all = ""; void say(string s) { all += s + ";"; }
				class C {
					int n = 0;
					C(int i) { n = i; }
					~C() { all += `~${n} `; }
					var operator*(var& o) { o.n = o.n + 10; return n * o.n; }
					var operator-(var& o) { o = C(77); return n - o.n; }
					var operator/(var& o) { o = 5; string w = ""; try { w = `${o.n}`; } catch (e) { w = "int"; } return w; }
					var operator|(var& o) { o = make_shared<C>(66); return o.n; }
					var operator+(var& o) { return o; }
					var operator%(var& o) { auto f = [o]() { return o.n; }; return f; }
					var operator^(var& o) { auto f = [&o]() { o.n += 1; return o.n; }; return f() + f(); }
					var operator<(var& o) { return n < o.n; }
					var writes(var& q) { return this * q; }
					var reseats(var& q) { return this - q; }
					var narrows(var& q) { return this / q; }
					var seats(var& q) { return this | q; }
					var passes(var& q) { return this + q; }
					var keeps(var& q) { return this % q; }
					var shares(var& q) { return this ^ q; }
					var less(var& q) { return this < q; }
					var self() { return this * this; }
					var made() { try { return `${this * C(3)}`; } catch (e) { return e; } }
				}
				shared_ptr<C> held() { return make_shared<C>(9); }
				void turn() {
					C a(2); C b(5); var v = C(6); var w = held(); shared_ptr<C> h = make_shared<C>(8); array<C> xs = [C(20), C(21)]; array<shared_ptr<C>> hs = [h]; map<string, C> m; m["x"] = C(30);
					say(`${a.writes(b)} ${b.n} ${a.reseats(b)} ${b.n} ${a.narrows(b)} ${b.n} ${a.seats(b)} ${b.n} ${a.shares(b)} ${b.n} ${a.self()} ${a.n} ${a.made()} ${a.less(b)} ${a.less(a)}`);
					var p = a.passes(b); p.n = 100; var k = a.keeps(b); b.n = 41; say(`${b.n} ${p.n} ${k()}`);
					say(`${a.writes(v)} ${v.n} ${a.reseats(v)} ${v.n} ${a.narrows(v)} ${v} ${a.seats(v)} ${v.n} ${v * a} ${a.n}`);
					say(`${a.writes(w)} ${w.n} ${a.seats(w)} ${w.n}`);
					say(`${a.writes(h)} ${h.n} ${a.seats(h)} ${h.n} ${h.use_count()} ${a.passes(h).n}`);
					try { a.reseats(h); } catch (e) { say(e); } try { a.narrows(h); } catch (e) { say(e); }
					say(`${a.writes(xs[0])} ${xs[0].n} ${a.reseats(xs[1])} ${xs[1].n} ${a.writes(hs[0])} ${a.seats(hs[0])} ${hs[0].n} ${a.writes(m["x"])} ${a.reseats(m["x"])} ${m["x"].n}`);
					for (var o : [3, "s", null, 2.5]) { try { a.writes(o); } catch (e) { say(e); } try { say(a.narrows(o)); } catch (e) { say(e); } }
				}
				for (int i = 0; i < 4; ++i) { turn(); }
				all;
			)JAI");
		});
	}

private:
	static std::shared_ptr<engine> engine_for(bool interpreted, uint32_t slots) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(interpreted ? backend_type::interpreter : backend_type::vm);
		if (!interpreted) { jai::detail::engine_access::register_slot_limit(*eng, slots); }
		return eng;
	}
	static std::string answer(engine& eng, const std::string& source) {
		try {
			const script_value result = eng.execute(source);
			return result.is_string() ? result.as_string() : std::string("no text");
		} catch (const std::exception& error) {
			return std::string(error.what());
		}
	}
	void agree(const std::string& source, const std::string& label = {}) {
		const std::string expected = answer(*engine_for(true, 0), source);
		check_true(expected.find("parse failed") == std::string::npos && expected.find("static check failed") == std::string::npos && expected != "no text", label + expected.substr(0, 900));
		for (const uint32_t slots : { 0u, 2u }) { check_eq(expected, answer(*engine_for(false, slots), source), label + " " + std::to_string(slots) + " in registers"); }
	}
};

} // namespace jai::foundry::tests

using register_map_read_tests = jai::foundry::tests::register_map_read_tests;
FOUNDRY_REGISTER(register_map_read_tests)
