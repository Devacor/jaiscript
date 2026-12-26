// The right operand of an operator binds as a call's argument does (docs/site/guide/04-operators.html): each row runs through the operator and
// through a method that takes the same T&, five calls each, on the interpreter, the vm and the vm's reference mode, its functions in registers too, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class operand_reference_tests : public suite {
public:
	operand_reference_tests() : suite("Operand Reference") {}

	enum class mode { interpreter, vm, vm_reference, reference_registers };

	static std::string run_on(mode m, const std::vector<std::string>& units, bool proofs) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
		if (m == mode::vm_reference || m == mode::reference_registers) { e->vm_reference_mode(true); }
		if (m != mode::interpreter) { jai::detail::engine_access::register_vm(*e, m != mode::vm_reference); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		std::string result;
		try { for (const std::string& unit : units) { result = e->execute(unit).to_string(); } }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	void everywhere(const std::vector<std::string>& units, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, run_on(mode::interpreter, units, proofs), tag + ": the interpreter");
			check_eq(expected, run_on(mode::vm, units, proofs), tag + ": the vm");
			check_eq(expected, run_on(mode::vm_reference, units, proofs), tag + ": the vm's reference mode");
			check_eq(expected, run_on(mode::reference_registers, units, proofs), tag + ": the reference mode in registers");
		}
	}

	void refused(const std::string& script, const std::string& expected, const std::string& what) {
		for (mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
			const std::string text = run_on(m, { script }, true);
			check(text.find(expected) != std::string::npos, what + ": " + text);
		}
	}

	static std::string placed(std::string text, const std::string& place) {
		for (size_t at = text.find('@'); at != std::string::npos; at = text.find('@', at + place.size())) { text.replace(at, 1, place); }
		return text;
	}
	static std::string repeated(const std::string& value, size_t times) {
		std::string result;
		for (size_t i = 0; i < times; ++i) { result += value + " "; }
		return result;
	}

	static constexpr const char* k_int_classes = R"JAI(
int G = 1;
class O { int f = 1; }
class B {
	int n = 0;
	int by_field = 1;
	void set(int& x) { x = 70; }
	void operator+=(int& x) { x = 70; }
	int operator+(int& x) { x = 70; return 1; }
	bool operator<(int& x) { x = 70; return true; }
	bool operator==(int& x) { x = 70; return true; }
	int operator[](int& x) { x = 70; return 1; }
	int own_field() { by_field = 1; auto b = B(); b += by_field; return by_field; }
}
B b = B();
)JAI";

	static constexpr const char* k_class_classes = R"JAI(
int COPIES = 0;
class P { int a = 1; P() {} P(int x) { a = x; } P(const P& o) { a = o.a; COPIES += 1; } }
class K {
	void set(P& x) { x = P(70); }
	void operator+=(P& x) { x = P(70); }
	int operator+(P& x) { x = P(70); return 1; }
	bool operator<(P& x) { x = P(70); return true; }
	int operator[](P& x) { x = P(70); return 1; }
	void operator-=(P& x) { x.a = 70; }
}
class V { int operator+(P p) { return p.a; } void operator+=(const P& p) { } int operator-(P& p) { return p.a; } }
K k = K();
P g = P();
P make() { return P(); }
array<P> ps = [P(), P()];
var vs = [P(), P()];
)JAI";

	// {the declaration, the operand, what is read back}
	struct place { const char* declared; const char* operand; const char* read; };

	void table(const char* classes, const std::vector<const char*>& operations, const std::vector<place>& places, const char* parameter, const char* argument, const std::string& reset) {
		for (const char* operation : operations) {
			std::string script = classes, expected;
			for (size_t i = 0; i < places.size(); ++i) {
				script += "string row" + std::to_string(i) + "(" + parameter + ") { " + places[i].declared + " " + placed(operation, places[i].operand) + " return `${" + places[i].read + "}`; }\n";
			}
			script += "string s = \"\";\n";
			for (size_t i = 0; i < places.size(); ++i) {
				script += "for (int c = 0; c < 5; ++c) { " + reset + " s += row" + std::to_string(i) + "(" + argument + ") + \" \"; }\n";
				expected += repeated("70", 5);
			}
			everywhere({ script + "s" }, expected, operation);
		}
	}

	void forge_tests() override {
		test("an_int_operand_at_every_place", [this]() {
			table(k_int_classes, { "b.set(@);", "b += @;", "int q = b + @;", "bool q = b < @;", "bool q = b == @;", "int q = b[@];" }, {
				{ "int v = 1;", "v", "v" },
				{ "var v = 1;", "v", "v" },
				{ "array<int> a = [1, 1];", "a[1]", "a[1]" },
				{ "var a = [1, 1];", "a[1]", "a[1]" },
				{ "map<string, int> m = {\"k\": 1};", "m[\"k\"]", "m[\"k\"]" },
				{ "O o;", "o.f", "o.f" },
				{ "auto h = make_shared<O>();", "h.f", "h.f" },
				{ "array<O> os = [O(), O()];", "os[1].f", "os[1].f" },
				{ "G = 1;", "G", "G" },
				{ "int w = 1; int& v = w;", "v", "w" },
				{ "int v = 1;", "cast<int&>(v)", "v" },
				{ "int v = 1; int w = 5; bool first = true;", "(first ? v : w)", "v" },
			}, "", "", "");
		});

		test("a_class_operand_at_every_place", [this]() {
			table(k_class_classes, { "k.set(@);", "k += @;", "int q = k + @;", "bool q = k < @;", "int q = k[@];", "k -= @;" }, {
				{ "P x = P();", "x", "x.a" }, { "auto x = P();", "x", "x.a" }, { "auto x = g;", "x", "x.a" }, { "auto x = pr;", "x", "x.a" }, { "auto x = ps[0];", "x", "x.a" },
				{ "auto x = make();", "x", "x.a" }, { "var x = P();", "x", "x.a" }, { "var x = g;", "x", "x.a" }, { "var x = pr;", "x", "x.a" }, { "var x = vs[0];", "x", "x.a" },
				{ "auto& x = g;", "x", "g.a" }, { "var& x = g;", "x", "g.a" }, { "P& y = pr; auto x = y;", "x", "x.a" }, { "", "pr", "pr.a" }, { "", "g", "g.a" },
				{ "array<P> own = [P(), P()];", "own[1]", "own[1].a" }, { "map<string, P> m = {\"k\": P()};", "m[\"k\"]", "m[\"k\"].a" },
			}, "P& pr", "g", "g = P();");
		});

		test("the_variable_of_a_loop_and_of_a_field", [this]() {
			everywhere({ std::string(k_int_classes) + R"JAI(
string typed(array<int> a) { int s = 0; for (int x : a) { b += x; s += x; } return `${s} ${a}`; }
string untyped(array<int> a) { int s = 0; for (auto x : a) { b += x; s += x; } return `${s} ${a}`; }
string in_place(array<int> a) { int s = 0; for (auto& x : a) { b += x; s += x; } return `${s} ${a}`; }
string spelled(array<int> a) { int s = 0; for (int x : a) { b += cast<int&>(x); s += x; } return `${s}`; }
string bound(map<string, int> m) { int s = 0; for (auto& [key, e] : m) { b += e; s += e; } return `${s} ${m["x"]} ${m["y"]}`; }
string copied(map<string, int> m) { int s = 0; for (auto [key, e] : m) { b += e; s += e; } return `${s} ${m["x"]}`; }
string declared(int n) { int s = 0; for (int i = 0; i < n; ++i) { int w = i; b += w; s += w; } return `${s}`; }
string counted(int n) { int passes = 0; for (int i = 0; i < n; ++i) { b += i; ++passes; } return `${passes}`; }
string given(int w) { b += w; int s = w + 1; return `${s}`; }
string s = "";
for (int c = 0; c < 3; ++c) { s = `${typed([1, 2])}|${untyped([1, 2])}|${in_place([1, 2])}|${spelled([1, 2])}|${bound({"x": 1, "y": 2})}|${copied({"x": 1, "y": 2})}|${declared(3)}|${counted(9)}|${given(4)}|${b.own_field()}`; }
s)JAI" }, "140 [1, 2]|140 [1, 2]|140 [70, 70]|140|140 70 70|140 1|210|1|71|70", "loops");
		});

		test("an_operator_for_a_reference_and_for_a_const_reference", [this]() {
			everywhere({ R"JAI(
class P { int a = 1; }
class M {
	int n = 0;
	int operator+(P& p) { p.a = 70; return 1; }
	int operator+(const int& x) { return x + 1; }
	void operator+=(int& x) { n += x; x = 70; }
	void operator+=(const string& t) { n += t.length(); }
}
class R { int n = 0; int operator+(int& x) { return x + n; } }
string f() {
	M m; R r; P p; int v = 1; string t = "abc";
	int q = m + p + (m + 5) + (m + v);
	m += t; m += "de"; m += v;
	return `${q} ${p.a} ${v} ${m.n} ${t} ${r + 4} ${r + v}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
s)JAI" }, "9 70 70 6 abc 4 70", "overloads");
		});

		test("the_operand_is_evaluated_once_and_after_the_left", [this]() {
			everywhere({ std::string(k_int_classes) + R"JAI(
string LOG = "";
B left() { LOG += "L"; return B(); }
int at(int i) { LOG += `R${i}`; return i; }
string f() {
	LOG = "";
	array<int> a = [1, 1, 1];
	int q = left() + a[at(1)];
	bool r = left() < a[at(2)];
	b += a[at(0)];
	return `${LOG} ${a}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
s)JAI" }, "LR1LR2R0 [70, 70, 70]", "order");
		});

		test("beside_such_a_class_other_operands_stay_values", [this]() {
			everywhere({ std::string(k_int_classes) + R"JAI(
int X = 1;
int bump() { X = 50; return 0; }
int& gref() { return G; }
string f() {
	X = 1; G = 3;
	array<int> a = [10, 20];
	O o;
	a[bump()] += X;
	o.f += gref();
	a[1] += cast<int&>(X);
	int total = 0;
	for (int i = 0; i < 4; ++i) { total += i; total = total + a[0]; }
	var v = 2; v += a[0];
	string t = "x"; t += `${X}`;
	return `${a} ${o.f} ${G} ${X} ${total} ${v} ${t}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
s)JAI" }, "[11, 70] 4 3 50 50 13 x50", "values");
		});

		test("a_value_overload_takes_the_same_copies", [this]() {
			everywhere({ std::string(k_class_classes) + R"JAI(
string f() {
	V v; P p = P(3);
	COPIES = 0;
	int q = v + P(3); int temporary = COPIES;
	q += v + p; int named = COPIES - temporary;
	v += p; v += P(4); q += v - p; int referred = COPIES - named;
	return `${q} ${temporary} ${named} ${referred}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
s)JAI" }, "9 0 1 0", "copies");
			everywhere({ R"JAI(
int COPIES = 0;
class P { int a = 1; P() {} P(int x) { a = x; } P(const P& o) { a = o.a; COPIES += 1; } }
class E { int n = 1; int operator==(P x) { return x.a; } bool operator!=(P x) { return x.a != n; } }
class W { bool operator==(int& x) { x = 70; return true; } bool operator!=(int& x) { x = 70; return true; } }
string f(var e) {
	P p = P(1);
	COPIES = 0; string s = `${e == P(1)} ${COPIES}`; s += ` ${e != P(3)} ${COPIES}`;
	COPIES = 0; s += ` ${e != p} ${COPIES} ${e == p} ${COPIES}`;
	return s;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(E()); }
s)JAI" }, "true 0 true 0 false 1 true 2", "copies of a comparison");
		});

		test("a_temporary_operand_becomes_the_parameter", [this]() {
			const std::string writer = "class W { V operator+(V& x) { x = V(9); return V(1); } int operator[](V& x) { x = V(9); return 1; } }\n";
			const std::string script = R"JAI(string LOG = "";
class V {
	int v = 0;
	V(int x) { v = x; }
	V(const V& o) { v = o.v; LOG += `c${v} `; }
	~V() { LOG += `~${v} `; }
	V operator+(V o) { return V(v + o.v); }
	bool operator<(const V& o) { return v < o.v; }
}
V make(int x) { return V(x); }
string f(var k) {
	V a = V(1); V b = V(2); V c = V(3);
	LOG = "";
	{ V d = a + V(4); LOG += "| "; }
	{ V d = a + make(5); LOG += "| "; }
	{ V d = a + (b + c); LOG += "| "; }
	{ V d = a + b; LOG += "| "; }
	{ var d = k + make(5); LOG += "| "; }
	{ map<V, int> m; m[make(7)] = 1; LOG += "| "; m[V(7)] += 1; LOG += "| "; int q = m[make(7)]; LOG += `${q} | `; }
	return LOG;
}
string s = "";
for (int i = 0; i < 5; ++i) { s = f(V(1)); }
)JAI";
			const std::string expected = "~4 | ~5 ~5 | ~6 c3 ~3 ~5 | ~6 c2 ~2 | ~3 ~5 | ~6 | ~7 | ~7 2 | ~7 ";
			everywhere({ script + "s" }, expected, "no class writes through an operand");
			everywhere({ script + writer + "s" }, expected, "a class does");
			const std::string sum = "int G = 0;\nclass V { int v = 0; V(int x) { v = x; } V operator+(V o) { G = G + 1; return V(v + o.v); } ~V() { G = G + 100; } }\n"
			                        "int leaf(int x) { V a = V(x); V b = a + V(1); return b.v; }\n";
			const std::string key = "string LOG = \"\";\nclass K { string n = \"\"; K(string s) { n = s; } ~K() { LOG += `~K${n} `; } bool operator<(const K& o) { return n < o.n; } }\n"
			                        "void f() { map<K, int> m; m[K(\"x\")] = 1; LOG += \"| \"; m[K(\"x\")] += 1; LOG += \"| \"; int a = m[K(\"x\")]; LOG += `${a} | `; }\n";
			for (const std::string& more : { std::string(), std::string("class W { int operator+(int& x) { x = 9; return 1; } int operator[](int& x) { x = 9; return 1; } }\n") }) {
				everywhere({ sum + more + "int r = leaf(1); `${r} ${G}`" }, "2 301", "three objects");
				everywhere({ key + more + "f(); LOG" }, "| ~Kx | ~Kx 2 | ~Kx ", "a stored key moves in");
			}
		});

		test("a_class_declared_after_the_code_that_uses_it", [this]() {
			const std::string use = "class Q { int n = 0; void operator+=(int x) { n += x; } }\n"
			                        "int use(var k, int n) { int w = n; k += w; return w; }\nint sum(var k, int n) { int s = 0; for (int i = 0; i < n; ++i) { int w = i; k += w; s += w; } return s; }\n"
			                        "Q q; int s = 0; for (int c = 0; c < 9; ++c) { s += use(q, 1) + sum(q, 3); }\ns";
			everywhere({ use, "class B { void operator+=(int& x) { x = 70; } }\nB b; string s2 = \"\"; for (int c = 0; c < 3; ++c) { s2 += `${use(b, 1)} ${sum(b, 3)} ${use(q, 2)} `; }\ns2" },
			           "70 210 2 70 210 2 70 210 2 ", "later unit");
		});

		test("an_operand_the_operator_removes_ends_as_an_argument_does", [this]() {
			// A: a removed array element, M: a removed map entry; in brackets where the operator and the method that spells it differ. The ways, in order: clear, pop, remove, assign, none
			everywhere({ R"JAI(class Item { public: int price = 5; Item() {} Item(int p) { price = p; } }
array<Item> items; map<string, Item> table; array<array<Item>> grid; int how = 0;
void drop() { switch (how) { case 0: items.clear(); table.clear(); grid.clear(); break; case 1: items.pop(); table.remove("b"); grid.pop(); break; case 2: items.remove(1); table.remove("b"); grid.remove(1); break; case 3: items = [Item(1)]; table = {"z": Item(1)}; grid = [[Item(1)]]; break; default: break; } }
class Total { public: int sum = 0;
	void operator+=(const Item& o) { drop(); sum = o.price; } void add(const Item& o) { drop(); sum = o.price; }
	int operator+(const Item& o) { drop(); return o.price; } int plus(const Item& o) { drop(); return o.price; }
	bool operator==(const Item& o) { drop(); return o.price == 5; } bool same(const Item& o) { drop(); return o.price == 5; }
	bool operator<(const Item& o) { drop(); return o.price < 6; } bool less(const Item& o) { drop(); return o.price < 6; }
	int operator[](const Item& o) { drop(); return o.price; } int nth(const Item& o) { drop(); return o.price; }
}
Item& at(int i) { return items[i]; }
string told(function<string()> f) { try { return f(); } catch (e) { return to_string(e) == "Reference to a removed array element" ? "A" : to_string(e) == "Reference to a removed map entry" ? "M" : to_string(e); } }
void fill() { items = [Item(4), Item(5)]; table = {"a": Item(4), "b": Item(5)}; grid = [[Item(4)], [Item(5), Item(7)]]; }
string one(Total& t, bool op, int operation, int form) {
	switch (operation * 10 + form) {
		case 0: if (op) { t += items[1]; } else { t.add(items[1]); } return `${t.sum}`;
		case 1: if (op) { t += table["b"]; } else { t.add(table["b"]); } return `${t.sum}`;
		case 2: if (op) { t += grid[1][1]; } else { t.add(grid[1][1]); } return `${t.sum}`;
		case 3: if (op) { t += at(1); } else { t.add(at(1)); } return `${t.sum}`;
		case 4: if (op) { t += cast<Item&>(items[1]); } else { t.add(cast<Item&>(items[1])); } return `${t.sum}`;
		case 5: if (op) { t += how < 9 ? items[1] : items[0]; } else { t.add(how < 9 ? items[1] : items[0]); } return `${t.sum}`;
		case 10: return op ? `${t + items[1]}` : `${t.plus(items[1])}`;
		case 11: return op ? `${t + table["b"]}` : `${t.plus(table["b"])}`;
		case 12: return op ? `${t + grid[1][1]}` : `${t.plus(grid[1][1])}`;
		case 13: return op ? `${t + at(1)}` : `${t.plus(at(1))}`;
		case 14: return op ? `${t + cast<Item&>(items[1])}` : `${t.plus(cast<Item&>(items[1]))}`;
		case 15: return op ? `${t + (how < 9 ? items[1] : items[0])}` : `${t.plus(how < 9 ? items[1] : items[0])}`;
		case 20: return op ? `${t == items[1]}` : `${t.same(items[1])}`;
		case 21: return op ? `${t == table["b"]}` : `${t.same(table["b"])}`;
		case 23: return op ? `${t == at(1)}` : `${t.same(at(1))}`;
		case 30: return op ? `${t < items[1]}` : `${t.less(items[1])}`;
		case 33: return op ? `${t < at(1)}` : `${t.less(at(1))}`;
		case 40: return op ? `${t[items[1]]}` : `${t.nth(items[1])}`;
		case 43: return op ? `${t[at(1)]}` : `${t.nth(at(1))}`;
		case 16: { Item& named = items[1]; return op ? `${t + named}` : `${t.plus(named)}`; }
		default: return "";
	}
}
Total t; string s = "";
for (int operation = 0; operation < 5; ++operation) { for (int form = 0; form < 7; ++form) {
	string row = "";
	for (how = 0; how < 5; ++how) {
		fill(); string call = told([&]() { return one(t, false, operation, form); });
		bool same = true;
		for (int turn = 0; turn < 4; ++turn) { fill(); if (told([&]() { return one(t, true, operation, form); }) != call) { same = false; } }
		row += same ? call : `(${call})`;
	}
	if (row != "") { s += row + " "; }
} }
s)JAI" }, "AAAA5 MMMM5 AAAA7 AAAA5 AAAA5 AAAA5 AAAA5 MMMM5 AAAA7 AAAA5 AAAA5 AAAA5 AAAA5 AAAAtrue MMMMtrue AAAAtrue AAAAtrue AAAAtrue AAAA5 AAAA5 ", "a removed operand");
			const std::string late = "class Late { public: int operator+(const Item& o) { items.clear(); return o.price; } }\n";
			everywhere({ R"JAI(class Item { public: int price = 5; }
array<Item> items;
int run(var t) { return t + items[1]; }
class Early { public: int operator+(Item o) { items.clear(); return o.price; } }
string s = "";
for (int i = 0; i < 4; ++i) { items = [Item(), Item()]; try { s += `${run(Early())} `; } catch (e) { s += `${e} | `; } }
s)JAI", late + R"JAI(s = "";
for (int i = 0; i < 4; ++i) { items = [Item(), Item()]; try { s += `${run(Late())} `; } catch (e) { s += `${e} | `; } }
s)JAI" }, repeated("Reference to a removed array element |", 4), "an operator declared after the code that uses it");
			for (const char* use : { "t + items[1]", "t.plus(items[1])" }) {
				refused(R"JAI(class Item { public: int price = 5; }
array<Item> items;
class Total { public:
	int plus(const Item& o) { items.clear();
		return o.price; }
	int operator+(const Item& o) { items.clear(); return o.price; } }
items = [Item(), Item()]; Total t;
)JAI" + std::string(use), "Reference to a removed array element", use);
			}
		});

		test("an_operand_that_is_a_name_ends_as_an_argument_does", [this]() {
			// + - == [] += and a += whose target is evaluated, each four ways: the containers emptied, the values assigned, a captured name written, nothing. The method that spells
			// the operator says what is right: a name of a removed element (A), of a removed entry (M), of a destroyed object (D); in brackets where the operator differs. The names, in order: a
			// T& parameter of an element, of an entry, of a handle's object; an auto& local; a captured handle and object; a program's variables; a loop's; a captured T&
			everywhere({ R"JAI(class Item { public: int price = 5; Item() {} Item(int p) { price = p; } }
class Total { public: int sum = 0;
	void operator+=(const Item& o) { act(); sum = o.price; } void add(const Item& o) { act(); sum = o.price; }
	int operator+(const Item& o) { act(); return o.price; } int plus(const Item& o) { act(); return o.price; }
	int operator-(Item& o) { act(); return o.price; } int less(Item& o) { act(); return o.price; }
	bool operator==(const Item& o) { act(); return o.price == 5; } bool same(const Item& o) { act(); return o.price == 5; }
	int operator[](const Item& o) { act(); return o.price; } int nth(const Item& o) { act(); return o.price; } }
class Hold { public: Total t; }
array<Item> items; map<string, Item> table; array<shared_ptr<Item>> handles; shared_ptr<Item> loose; Item lone; Hold hold; function<void()> hook; int how = 0;
Hold& held() { return hold; }
void act() { switch (how) { case 0: items.clear(); table.clear(); handles.clear(); loose = null; break; case 1: items = [Item(7), Item(7)]; lone = Item(7); break; case 2: hook(); break; default: break; } }
void fill() { items = [Item(4), Item(5)]; table = {"b": Item(5)}; handles = [make_shared<Item>(5)]; loose = make_shared<Item>(5); lone = Item(5); hook = []() {}; }
int by(Total& t, bool op, int operation, const Item& o) { switch (operation) {
	case 0: return op ? t + o : t.plus(o);
	case 1: return op ? t - o : t.less(o);
	case 2: return (op ? t == o : t.same(o)) ? 5 : 1;
	case 3: return op ? t[o] : t.nth(o);
	case 4: if (op) { t += o; } else { t.add(o); } return t.sum;
	default: if (op) { held().t += o; } else { held().t.add(o); } return hold.t.sum; } }
int local(Total& t, bool op, int operation) { auto& r = items[1]; switch (operation) {
	case 0: return op ? t + r : t.plus(r);
	case 1: return op ? t - r : t.less(r);
	case 2: return (op ? t == r : t.same(r)) ? 5 : 1;
	case 3: return op ? t[r] : t.nth(r);
	case 4: if (op) { t += r; } else { t.add(r); } return t.sum;
	default: if (op) { held().t += r; } else { held().t.add(r); } return hold.t.sum; } }
int handle(Total& t, bool op, int operation, shared_ptr<Item> g) { hook = [&g]() { g = null; }; switch (operation) {
	case 0: return op ? t + g : t.plus(g);
	case 1: return op ? t - g : t.less(g);
	case 2: return (op ? t == g : t.same(g)) ? 5 : 1;
	case 3: return op ? t[g] : t.nth(g);
	case 4: if (op) { t += g; } else { t.add(g); } return t.sum;
	default: if (op) { held().t += g; } else { held().t.add(g); } return hold.t.sum; } }
int own(Total& t, bool op, int operation) { Item o = Item(5); hook = [&o]() { o = Item(7); }; switch (operation) {
	case 0: return op ? t + o : t.plus(o);
	case 1: return op ? t - o : t.less(o);
	case 2: return (op ? t == o : t.same(o)) ? 5 : 1;
	case 3: return op ? t[o] : t.nth(o);
	case 4: if (op) { t += o; } else { t.add(o); } return t.sum;
	default: if (op) { held().t += o; } else { held().t.add(o); } return hold.t.sum; } }
int global(Total& t, bool op, int operation) { switch (operation) {
	case 0: return op ? t + loose : t.plus(loose);
	case 1: return op ? t - lone : t.less(lone);
	case 2: return (op ? t == loose : t.same(loose)) ? 5 : 1;
	case 3: return op ? t[loose] : t.nth(loose);
	case 4: if (op) { t += lone; } else { t.add(lone); } return t.sum;
	default: if (op) { held().t += loose; } else { held().t.add(loose); } return hold.t.sum; } }
int loop(Total& t, bool op, int operation) { int s = 0; for (Item& r : items) { s = operation == 1 ? (op ? t - r : t.less(r)) : op ? t + r : t.plus(r); break; } return s; }
int inner(Total& t, bool op, int operation) { Item& r = items[1]; auto f = [&r](Total& u, bool op) { return op ? u + r : u.plus(r); }; return f(t, op); }
int one(Total& t, bool op, int operation, int form) { switch (form) {
	case 0: return by(t, op, operation, items[1]); case 1: return by(t, op, operation, table["b"]); case 2: return by(t, op, operation, handles[0]);
	case 3: return local(t, op, operation); case 4: return handle(t, op, operation, make_shared<Item>(5)); case 5: return own(t, op, operation);
	case 6: return global(t, op, operation); case 7: return loop(t, op, operation); default: return inner(t, op, operation); } }
string told(function<int()> f) { try { return to_string(f()); } catch (e) { switch (to_string(e)) { case "Reference to a removed array element": return "A"; case "Reference to a removed map entry": return "M"; case "Reference to a destroyed object": return "D"; default: return to_string(e); } } }
Total t; string s = "";
for (int form = 0; form < 9; ++form) { for (int operation = 0; operation < 6; ++operation) {
	for (how = 0; how < 4; ++how) {
		fill(); string call = told([&]() { return one(t, false, operation, form); });
		bool same = true;
		for (int turn = 0; turn < 5; ++turn) { fill(); if (told([&]() { return one(t, true, operation, form); }) != call) { same = false; } }
		s += same ? call : `(${call})`;
	}
	s += operation < 5 ? " " : " | ";
} }
s)JAI" }, "AA55 AA55 AA55 AA55 AA55 AA55 | M555 M555 M555 M555 M555 M555 | D555 D555 D555 D555 D555 D555 | AA55 AA55 AA55 AA55 AA55 AA55 | 55D5 55D5 55D5 55D5 55D5 55D5 | 5575 5575 5515 5575 5575 5575 | D555 5755 D555 D555 5755 D555 | A444 A444 A444 A444 A444 A444 | AA55 AA55 AA55 AA55 AA55 AA55 | ", "a named operand");
		});

		test("an_operand_given_another_object_while_the_operator_runs", [this]() {   // each row is the method's, which reads what the place holds then
			struct place { const char* declared; const char* operand; const char* given; const char* object; const char* reads; };
			static constexpr const char* value = "R", * handle = "make_shared<R>";
			static constexpr const char* anew = "102 203 304 405 ", * gone = "Reference to a destroyed object", * old = "101 202 303 404 ";
			const place places[] = {
				{ "", "b", "b", value, anew }, { "", "gb", "gb", value, anew }, { "var& r = b;", "r", "b", value, anew }, { "auto u = R(1);", "u", "u", value, anew },
				{ "", "t", "t", value, anew }, { "", "gt", "gt", value, anew }, { "R& q = t;", "q", "t", value, anew }, { "", "lent()", "gt", value, anew },
				{ "array<var> l = [R(1)];", "l[0]", "l[0]", value, anew }, { "array<R> l = [R(1)];", "l[0]", "l[0]", value, anew },
				{ "map<int, var> m = {0: R(1)};", "m[0]", "m[0]", value, anew }, { "map<int, R> m = {0: R(1)};", "m[0]", "m[0]", value, anew },
				{ "", "f.b", "f.b", value, anew }, { "", "gf.b", "gf.b", value, anew }, { "", "H::s", "H::s", value, anew }, { "", "f.t", "f.t", value, anew },
				{ "array<H> l = [H()];", "l[0].b", "l[0].b", value, anew }, { "H& r = f;", "r.b", "f.b", value, anew },
				{ "", "h", "h", handle, gone }, { "", "gh", "gh", handle, gone }, { "var k = make_shared<R>(1);", "k", "k", handle, gone }, { "", "f.b", "f.b", handle, gone },
				{ "array<shared_ptr<R>> l = [h];", "l[0]", "l[0]", handle, gone }, { "array<var> l = [h];", "l[0]", "l[0]", handle, gone },
				{ "map<int, shared_ptr<R>> m = {0: h};", "m[0]", "m[0]", handle, gone }, { "map<int, var> m = {0: h};", "m[0]", "m[0]", handle, gone },
				{ "", "(yes ? b : t)", "b", value, anew }, { "", "(yes ? f.b : t)", "f.b", value, anew }, { "", "(yes ? gb : lent())", "gb", value, anew },
				{ "bool no = false;", "(yes ? (no ? t : b) : t)", "b", value, anew }, { "", "(yes ? h : gh)", "h", handle, gone },
				{ "", "(yes ? b : R(9))", "b", value, old }, { "", "(yes ? h : make_shared<R>(9))", "h", handle, old },   // one arm a temporary: a value
			};
			static constexpr const char* operations[] = { "a + @", "a - @", "a < @", "a == @", "a[@]", "a(@)", "a += @", "a *= @", "w.a += @; a.got = w.a.got", "l3[0] += @; a.got = l3[0].got" };
			std::string script = R"JAI(class R { int v = 1; int got = 0; R(int i) { v = i; }
	int plus(const R& o) { int x = o.v; again(x); got = x * 100 + o.v; return got; }
	int operator+(const R& o) { return plus(o); } int operator-(R& o) { int x = o.v; again(x); got = x * 100 + o.v; return got; } int operator[](const R& o) { return plus(o); } int operator()(const R& o) { return plus(o); }
	bool operator<(const R& o) { plus(o); return true; } bool operator==(const R& o) { plus(o); return true; }
	void operator+=(const R& o) { int x = o.v; again(x); got = x * 100 + o.v; } R& operator*=(const R& o) { plus(o); return this; } }
class H { static var s = R(1); var b = R(1); R t = R(1); }
class W { R a = R(1); }
function<void(int)> again;
R a = R(1); var gb = R(1); R gt = R(1); shared_ptr<R> gh = make_shared<R>(1); H gf = H(); R& lent() { return gt; }
string row(function<void()> first, function<void()> f) {
	string s = ""; first(); try { for (int i = 0; i < 4; ++i) { f(); s += `${a.got} `; } } catch (e) { return to_string(e); } return s; }
)JAI";
			std::string calls, expected;
			for (const place& p : places) {
				const std::string number = std::to_string(&p - places), store = std::string(p.given) + " = " + p.object;
				script += "string p" + number + "() {\n\tvar b = R(1); R t = R(1); shared_ptr<R> h = make_shared<R>(1); H f = H(); W w = W(); array<R> l3 = [R(1)]; bool yes = true; " + p.declared +
				          "\n\tagain = [&](int i) { " + store + "(i + 1); }; auto first = [&]() { " + store + "(1); };\n\tstring want = row(first, [&]() { " + placed("a.plus(@)", p.operand) + "; }); string s = \"\"; string is = \"\";\n";
				for (const char* operation : operations) {
					const std::string code = placed(operation, p.operand), differs = "if (is != want) { s += ` " + std::string(operation).substr(0, 8) + ": ${is}`; }\n";
					script += "\tis = row(first, [&]() { " + code + "; }); " + differs;
					script += "\tfirst(); is = \"\"; try { for (int i = 0; i < 4; ++i) { " + code + "; is += `${a.got} `; } } catch (e) { is = to_string(e); } " + differs;
				}
				script += "\treturn `${want}${s}`;\n}\n";
				calls += (calls.empty() ? "`" : "") + std::string(p.operand) + ": ${p" + number + "()}\n";
				expected += std::string(p.operand) + ": " + p.reads + "\n";
			}
			everywhere({ script + calls + "`" }, expected, "given anew");
		});

		test("a_temporary_operand_lives_on_and_a_by_value_parameter_has_its_copy", [this]() {
			// the operator empties the array, nulls the handle that share() copied and assigns the variable. First a const T& and a T& over temporaries, then a T by value over places
			everywhere({ R"JAI(class Item { public: int price = 5; Item() {} Item(int p) { price = p; } }
class Box { public: Item it; }
array<Item> items; shared_ptr<Item> loose; Item lone;
void act() { items.clear(); loose = null; lone = Item(7); }
class Total { public: int sum = 0;
	int operator+(const Item& o) { act(); return o.price; } int operator-(Item& o) { act(); return o.price; } bool operator==(const Item& o) { act(); return o.price == 5; }
	int operator[](const Item& o) { act(); return o.price; } void operator+=(const Item& o) { act(); sum = o.price; } int operator*(Item o) { act(); return o.price; } void operator*=(Item o) { act(); sum = o.price; } }
class Hold { public: Total t; }
Hold hold; Hold& held() { return hold; }
Item make() { return Item(); } shared_ptr<Item> share() { return loose; } Box box() { return Box(); } bool yes = true;
int over(Total& t, int form) { switch (form) {
	case 0: return t + make();
	case 1: return t + share();
	case 2: return t - make_shared<Item>();
	case 3: return t - share();
	case 4: return t + box().it;
	case 5: return t + (yes ? make() : lone);
	case 6: return t == share() ? 5 : 1;
	case 7: return t[share()];
	case 8: t += make(); return t.sum;
	case 9: t += share(); return t.sum;
	case 10: held().t += share(); return hold.t.sum;
	default: held().t += box().it; return hold.t.sum; } }
int valued(Total& t, int form, const Item& r, shared_ptr<Item> g) { auto& e = items[0]; switch (form) {
	case 0: return t * items[1];
	case 1: return t * r;
	case 2: return t * e;
	case 3: return t * loose;
	case 4: return t * g;
	case 5: return t * lone;
	case 6: t *= r; return t.sum;
	case 7: t *= items[1]; return t.sum;
	case 8: held().t *= r; return hold.t.sum;
	default: held().t *= loose; return hold.t.sum; } }
Total t; string s = "";
void fill() { items = [Item(), Item()]; loose = make_shared<Item>(); lone = Item(); }
string told(function<int()> f) { try { return to_string(f()); } catch (e) { return "!"; } }
for (int form = 0; form < 12; ++form) { for (int turn = 0; turn < 5; ++turn) { fill(); s += told([&]() { return over(t, form); }); } s += " "; }
s += "| ";
for (int form = 0; form < 10; ++form) { for (int turn = 0; turn < 5; ++turn) { fill(); s += told([&]() { return valued(t, form, items[1], loose); }); } s += " "; }
s)JAI" }, "55555 55555 55555 55555 55555 55555 55555 55555 55555 55555 55555 55555 | 55555 55555 55555 55555 55555 55555 55555 55555 55555 55555 ", "temporaries");
		});

		test("a_compound_over_a_field_or_an_element_binds_its_operand_as_an_argument", [this]() {
			// each form four times, the operator emptying the containers and leaving them. A: a removed array element, M: a removed map entry. 0 to 7 a field, 10 to 17 an element,
			// 20 and 21 a target whose own index empties the array, 30 to 34 a class with a + alone, 40 and 41 an operator that takes a copy
			everywhere({ R"JAI(class Item { public: int price = 5; Item() {} Item(int p) { price = p; } }
array<Item> items; map<string, Item> table; bool drops = true; int taken = 0;
void drop() { if (drops) { items.clear(); table.clear(); } }
class Total { public: int sum = 0; void operator+=(const Item& o) { drop(); sum = o.price; } }
class Purse { public: int sum = 0; Purse() {} Purse(int s) { sum = s; } Purse operator+(const Item& o) { drop(); return Purse(o.price); } }
class Copier { public: int sum = 0; void operator+=(Item o) { drop(); o.price += 1; sum = o.price; } }
class Box { public: array<Total> many = [Total(), Total()]; Total one; array<Purse> purses = [Purse(), Purse()]; Purse purse; array<Copier> copiers = [Copier(), Copier()]; }
class Maker { public: Item made() { return Item(6); } Item& at(int i) { return items[i]; } }
class Lender : Maker { public: Item made() override { return Item(8); } }
int late() { items.clear(); return 1; }
Item& at(int i) { return items[i]; }
void fill() { items = [Item(4), Item(5)]; table = {"b": Item(5)}; }
int one(Box& b, Maker& m, int form) {
	switch (form) {
		case 0: b.one += items[1]; return b.one.sum;
		case 1: b.one += at(1); return b.one.sum;
		case 2: b.one += m.at(1); return b.one.sum;
		case 3: b.one += table["b"]; return b.one.sum;
		case 4: b.one += drops ? items[1] : items[0]; return b.one.sum;
		case 5: b.one += cast<Item&>(items[1]); return b.one.sum;
		case 6: b.one += m.made(); return b.one.sum;
		case 7: b.one += Item(7); return b.one.sum;
		case 10: b.many[1] += items[1]; return b.many[1].sum;
		case 11: b.many[1] += at(1); return b.many[1].sum;
		case 12: b.many[1] += m.at(1); return b.many[1].sum;
		case 13: b.many[1] += table["b"]; return b.many[1].sum;
		case 14: b.many[1] += drops ? items[1] : items[0]; return b.many[1].sum;
		case 15: b.many[1] += cast<Item&>(items[1]); return b.many[1].sum;
		case 16: b.many[1] += m.made(); return b.many[1].sum;
		case 17: b.many[1] += Item(7); return b.many[1].sum;
		case 20: b.many[late()] += items[1]; return b.many[1].sum;
		case 21: b.many[late()] += at(1); return b.many[1].sum;
		case 30: b.purse += items[1]; return b.purse.sum;
		case 31: b.purse += at(1); return b.purse.sum;
		case 32: b.purses[1] += items[1]; return b.purses[1].sum;
		case 33: b.purses[1] += at(1); return b.purses[1].sum;
		case 34: b.purses[1] += m.made(); return b.purses[1].sum;
		case 40: b.copiers[1] += items[1]; return b.copiers[1].sum * 100 + (items.size() > 1 ? items[1].price : 0);
		case 41: b.copiers[1] += at(1); return b.copiers[1].sum * 100 + (items.size() > 1 ? items[1].price : 0);
		default: return -1;
	}
}
string told(function<int()> f) { try { return to_string(f()); } catch (e) { return to_string(e) == "Reference to a removed array element" ? "A" : to_string(e) == "Reference to a removed map entry" ? "M" : to_string(e); } }
Box b; Lender m; string s = "";
for (int form = 0; form < 42; ++form) {
	string row = "";
	for (int turn = 0; turn < 4; ++turn) { for (int k = 0; k < 2; ++k) { drops = k == 0; fill(); string got = told([&]() { return one(b, m, form); }); if (got != "-1") { row += got + " "; } } }
	if (row != "") { s += `${form}: ${row}`; }
}
s)JAI" }, "0: A 5 A 5 A 5 A 5 1: A 5 A 5 A 5 A 5 2: A 5 A 5 A 5 A 5 3: M 5 M 5 M 5 M 5 4: A 4 A 4 A 4 A 4 5: A 5 A 5 A 5 A 5 6: 8 8 8 8 8 8 8 8 7: 7 7 7 7 7 7 7 7 10: A 5 A 5 A 5 A 5 11: A 5 A 5 A 5 A 5 12: A 5 A 5 A 5 A 5 13: M 5 M 5 M 5 M 5 14: A 4 A 4 A 4 A 4 15: A 5 A 5 A 5 A 5 16: 8 8 8 8 8 8 8 8 17: 7 7 7 7 7 7 7 7 20: A A A A A A A A 21: A A A A A A A A 30: A 5 A 5 A 5 A 5 31: A 5 A 5 A 5 A 5 32: A 5 A 5 A 5 A 5 33: A 5 A 5 A 5 A 5 34: 8 8 8 8 8 8 8 8 40: 600 605 600 605 600 605 600 605 41: 600 605 600 605 600 605 600 605 ", "a compound's operand");
		});

		test("a_method_that_returns_by_value_gives_its_operator_no_place", [this]() {   // unless an override returns a T&
			everywhere({ R"JAI(class P { public: int v = 1; }
array<P> all; float level = 0.0;
class Q { public: int r = 0; void operator+=(const P& o) { all.clear(); r += o.v; } Q operator+(const P& o) { all.clear(); Q n; n.r = r + o.v; return n; } }
class A { public: P give() { return P(); } float height(float k) { return k * 0.5; } string name() { return "n"; } }
class B : A { public: P& give() override { return all[0]; } }
class C { public: P give() { return P(); } }
void fill() { all.push(P()); all[0].v = 5; }
int compound() { A a = B(); Q q; fill(); q += a.give(); return q.r; }
int sum() { A a = B(); Q q; fill(); return (q + a.give()).r; }
int value() { C c; Q q; fill(); q += c.give(); return (q + c.give()).r; }
string told(function<int()> f) { try { return to_string(f()); } catch (e) { return "gone"; } }
string s = "";
for (int i = 0; i < 4; ++i) { s += told(compound) + told(sum) + told(value) + " "; all.clear(); }
string text() { A a; float up = 1.0; string t = ""; for (int i = 0; i < 3; ++i) { up += a.height(1.0); level += a.height(up); t += a.name(); } return `${up} ${level} ${t}`; }
s + text())JAI" }, "gonegone2 gonegone2 gonegone2 gonegone2 2.5 3.0 nnn", "an operand a method returns");
		});

		test("a_builtin_holds_the_element_itself", [this]() {
			// sort, sort by, index_of, contains, find twice, find_index, array == and the size after it; the operator empties, shortens, replaces or grows the array it runs over. The callback's a is a T&: as the operand it is gone with its element
			everywhere({ R"JAI(class Item { int price = 5; string name = "a longer name than the small buffer"; Item() {} Item(int p) { price = p; }
	bool operator==(const Item& o) { ++calls; if (calls == at) { drop(); } return price == o.price; } bool operator<(const Item& o) { ++calls; if (calls == at) { drop(); } return price < o.price; } }
array<Item> items; map<Item, int> keyed; int calls = 0; int at = 0; int how = 0;
void drop() { switch (how) { case 0: items.clear(); break; case 1: items.pop(); break; case 2: items.remove(0); break; case 3: items = [Item(1)]; break; default: items.push(Item(9)); break; } }
string told(function<string()> f) { try { return f(); } catch (e) { return "raised " + to_string(e); } }
void fill() { items.clear(); for (int i = 0; i < 6; ++i) { items.push(Item((i * 5) % 7)); } calls = 0; }
Item probe = Item(4);
string s = "";
for (how = 0; how < 5; ++how) { for (at = 1; at < 4; at += 2) {
	fill(); s += told([]() { items.sort(); return `${items.size()}`; }) + " ";
	fill(); s += told([]() { items.sort([](const Item& a, const Item& b) { return a < b; }); return `${items.size()}`; }) + " ";
	fill(); s += told([]() { return `${items.index_of(probe)}`; }) + " ";
	fill(); s += told([]() { return `${items.contains(probe)}`; }) + " ";
	fill(); s += told([]() { return `${items.find([](const Item& a) { return a == probe; }) != null}`; }) + " ";
	fill(); s += told([]() { return `${items.find([](const Item& a) { return probe == a; }) != null}`; }) + " ";
	fill(); s += told([]() { return `${items.find_index([](const Item& a) { return probe == a; })}`; }) + " ";
	fill(); s += told([]() { array<Item> other = [Item(0), Item(5), Item(3), Item(1), Item(6), Item(4)]; return `${items == other} ${items.size()}`; }) + " ";
} }
s)JAI" }, "6 6 -1 false false raised Reference to a removed array element raised Reference to a removed array element false 0 6 6 -1 false false raised Reference to a removed array element raised Reference to a removed array element false 0 6 6 -1 false false false -1 false 5 6 6 -1 false false false -1 false 5 6 6 4 true true raised Reference to a removed array element raised Reference to a removed array element false 5 6 6 4 true true true 4 false 5 1 1 5 true true true 5 true 1 1 1 5 true true true 5 true 1 6 6 5 true true true 5 true 7 6 6 5 true true true 5 true 7 ", "a builtin over an array its operator changes");
		});

		test("a_subscript_whose_index_is_written", [this]() {
			everywhere({ R"JAI(
class T { array<int> held = [0, 0, 0]; int& operator[](int& i) { int at = i; i = i + 1; return held[at]; } }
string f() {
	T t; int i = 0;
	t[i] = 5; t[i] += 2; int last = t[i] + 1;
	return `${t.held} ${i} ${last}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
s)JAI" }, "[5, 2, 0] 3 1", "subscript");
		});

		test("a_field_of_an_element_is_its_place_beside_an_operator_that_writes_an_index", [this]() {
			for (const char* const writer : { "", "class R { int v = 0; int operator[](R& o) { o.v += 1; return o.v; } }\n" }) {
				everywhere({ std::string(writer) + R"JAI(class C { int b = 0; array<int> xs = [1, 2]; C(int p) { b = p; } void up(int& r) { r += 1; } }
void ref(int& r) { r += 5; } void grow(array<int>& a) { a.push(3); }
var a = [C(1), C(2)]; var m = {"k": C(1)}; var n = [[C(1), C(2)], [C(3), C(4)]]; array<C> t = [C(1), C(2)];
int local(var xs, int i) { ref(xs[i].b); return xs[i].b; }
int key(var xs, var k) { ref(xs[k].b); return xs[k].b; }
int nested(var xs, int i, int j) { ref(xs[i][j].b); return xs[i][j].b; }
int array_field(var xs, int i) { grow(xs[i].xs); return xs[i].xs.size(); }
int alias(var xs, int i) { auto& r = xs[i].b; r += 2; return xs[i].b; }
int method(var xs, int i) { xs[i].up(xs[i].b); return xs[i].b; }
int captured(var xs, int i) { auto g = [&]() { ref(xs[i].b); }; g(); return xs[i].b; }
int picked(var xs, int i) { ref(i == 0 ? xs[0].b : xs[i].b); return xs[i].b; }
int typed(int i) { ref(t[i].b); return t[i].b; }
string s = "";
for (int k = 0; k < 3; ++k) { s += `${local(a, 1)} ${key(m, "k")} ${nested(n, 1, 0)} ${array_field(a, 1)} ${alias(a, 1)} ${method(a, 1)} ${captured(a, 1)} ${picked(a, 1)} ${typed(1)} | `; }
s)JAI", "s" }, "7 6 8 3 4 3 7 7 7 | 7 6 8 3 4 3 7 7 12 | 7 6 8 3 4 3 7 7 17 | ", *writer ? "beside the operator" : "without it");
			}
		});

		test("a_stream_reads_into_variables", [this]() {
			everywhere({ R"JAI(
class Reader { array<int> xs = [4, 5, 6]; int at = 0; Reader& operator>>(int& out) { out = xs[at]; at += 1; return this; } }
class Pair { int a = 0; int b = 0; void read(Reader& r) { r >> a; r >> b; } }
string f() {
	Reader r; int a = 0; int b = 0;
	r >> a; r >> b;
	Reader q; int c = 0; array<int> d = [0, 0];
	q >> c >> d[0] >> d[1];
	Reader t; Pair p; p.read(t);
	return `${a} ${b} ${c} ${d} ${p.a} ${p.b}`;
}
string s = "";
for (int c = 0; c < 5; ++c) { s = f(); }
Reader r; int a = 0; int b = 0;
r >> a; r >> b;
s += ` ${a} ${b}`;
s)JAI" }, "4 5 4 [5, 6] 4 5 4 5", "extraction");
		});

		// a handle's object is a place, a temporary handle's too, as *make_shared<V>() is: it lives past the operator's return, to the read of what that names
		test("a_temporary_handle_names_its_object", [this]() {
			everywhere({ R"JAI(string LOG = "";
class V {
	float x = 2.0; V(float a) { x = a; } ~V() { LOG += `~${x} `; }
	V& operator|(V& o) { return o; } float operator+(V& o) { o.x += 1.0; return o.x; } void operator+=(V& o) { o.x += 1.0; x = o.x; } bool operator<(V& o) { o.x += 1.0; return x < o.x; } float operator/(V& o) { o = V(3.0); return o.x; }
}
class D : V { D(float a) : V(a) {} }
class I { V& operator[](V& o) { o.x += 1.0; return o; } }
shared_ptr<V> made(float x) { return make_shared<V>(x); }
var any(float x) { return make_shared<V>(x); }
string f(var k) {
	V v(1.0); I n; string s = ""; LOG = "";
	float a = (v | make_shared<V>(6.0)).x; s += `${a} ${LOG}| `; LOG = "";
	a = n[made(7.0)].x; s += `${a} ${LOG}| `; LOG = "";
	a = v + make_shared<D>(3.0); s += `${a} ${LOG}| `; LOG = "";
	a = v + any(3.0); s += `${a} ${LOG}| `; LOG = "";
	a = v / made(4.0); s += `${a} ${LOG}| `; LOG = "";
	a = k + made(8.0); s += `${a} ${LOG}| `; LOG = "";
	a = (k | made(8.0)).x; s += `${a} ${LOG}| `; LOG = "";
	bool b = v < made(4.0); s += `${b} ${LOG}| `; LOG = "";
	v += make_shared<V>(5.0); s += `${v.x} ${LOG}| `; LOG = "";
	a = v + (b ? made(1.0) : made(2.0)); s += `${a} ${LOG}| `; LOG = "";
	(v | made(7.0)).x = 9.0; s += LOG; LOG = "";
	return s;
}
string s = ""; for (int i = 0; i < 5; ++i) { s = f(V(1.0)); }
)JAI", "s" }, "6.0 ~6.0 | 8.0 ~8.0 | 4.0 ~4.0 | 4.0 ~4.0 | 3.0 ~3.0 ~3.0 | 9.0 ~9.0 | 8.0 ~8.0 | true ~5.0 | 6.0 ~6.0 | 2.0 ~2.0 | ~9.0 ", "a class's reference");
			const std::string handles = "class V { float x = 2.0; } class S { int operator+(shared_ptr<V>& h) { h = make_shared<V>(); return 1; } int operator-(var& h) { h = 1; return 1; } }\nS s = S();\n";
			refused(handles + "void f() { int q = s + make_shared<V>(); }\nf();", "Cannot pass non-lvalue to reference parameter 'h' of '+'", "a reference to the handle itself");
			refused(handles + "void f() { int q = s - make_shared<V>(); }\nf();", "Cannot pass non-lvalue to reference parameter 'h' of '-'", "a var&");
		});

		test("a_number_read_as_a_place_among_a_call_s_arguments_leaves_the_call_its_callee", [this]() {
			const std::string adds = "class V { float x = 1.0; V operator+(const V& o) { return this; } }\nint k(int a, int b) { return a * 5 + b; }\n";
			const auto five = [&](const std::string& body, const std::string& expected, const std::string& what) {
				everywhere({ adds + body + "\nint s = 0;\nfor (int i = 0; i < 5; ++i) { s = s * 3 + f(i); }\ns" }, expected, what);
			};
			five("int f(int u) { int v = u * 2; return k(v + u, v); }", "986", "a function");
			five("int f(int u) { int v = u * 2; return k(v, k(v + u, u + v)) + 1; }", "1745", "a call among the arguments of one");
			five("class M { int n = 3; int m(int a, int b) { return a * n + b; } int g(int u) { int v = u * 2; return m(v + u, v) + 1; } } M o; int f(int u) { return o.g(u); }", "759", "a method of its own object");
			five("class C { int n; C(int a, int b) { n = a * 3 + b; } } int f(int u) { int v = u * 2; C c = C(v + u, v); return c.n; }", "638", "a constructor");
			five("int f(int u) { auto g = [](int a, int b) { return a * 7 + b; }; int v = u * 2; int r = g(v + u, v); return r; }", "1334", "a lambda");
			five("int g(int& a, int b) { a += b; return a; } int f(int u) { int v = u * 2; return g(v, v + u) + v; }", "580", "a T& ahead of it");
		});

		// a var holds a handle, then an object: the operator's shared_ptr<T>& says at its use what a method's says there, though the operator only reads
		test("an_object_out_of_a_var_at_a_handles_reference_is_judged_as_an_argument_is", [this]() {
			const std::string unit = R"JAI(class C { float r = 0.0; C(float v) { r = v; } }
class S {
	int n = 1;
	int operator+(shared_ptr<C>& k) { n += int(k.r); return n; }
	int operator[](shared_ptr<C>& k) { n += int(k.r); return n; }
	int plus(shared_ptr<C>& k) { n += int(k.r); return n; }
	int own(var v) { int t = 0; t += (this + v); return t; }
}
int by_place(S& s, shared_ptr<C>& k) { s.n += int(k.r); return s.n; }
int by_value(S& s, shared_ptr<C> k) { s.n += int(k.r); return s.n; }
array<var> vs;
for (int i = 0; i < 6; ++i) { if (i == 3) { vs.push(C(10.0)); } else { vs.push(make_shared<C>(i * 1.0)); } }
)JAI";
			const auto row = [&unit](const std::string& call) {
				return unit + "string run() { S s; string out = \"\"; for (int i = 0; i < 6; ++i) { var v = vs[i]; try { out += `${" + call + "} `; } catch (e) { out += `[${e}] `; } } return out; }\nrun();";
			};
			for (const char* call : { "s + v", "s[v]", "s.own(v)", "s.plus(v)", "by_place(s, v)" }) { everywhere({ row(call) }, "1 2 4 [Reference to a 'shared_ptr<C>' now names a 'C'] 8 13 ", call); }
			everywhere({ row("by_value(s, v)") }, "1 2 4 [A C value does not become a handle: make_shared<C>(value) copies it into a new one] 8 13 ", "a handle by value");
			everywhere({ unit + "S s; var o = C(10.0); s + o;" }, "throw:Reference to a 'shared_ptr<C>' now names a 'C'", "a program's var");
		});

		test("a_temporary_is_refused_as_an_argument_is", [this]() {
			const std::string ints = k_int_classes, classes = k_class_classes;
			refused(ints + "void f() { b.set(1); }\nf();", "'set' writes through parameter 'x' (line 7); pass a variable", "a call");
			refused(ints + "void f() { b += 1; }\nf();", "'operator+=' writes through parameter 'x' (line 8); pass a variable", "a literal");
			refused(ints + "int one() { return 1; }\nvoid f() { int q = b + one(); }\nf();", "'operator+' writes through parameter 'x' (line 9); pass a variable", "a result");
			refused(ints + "void f() { int q = b[1]; }\nf();", "'operator[]' writes through parameter 'x' (line 12); pass a variable", "an index");
			refused(classes + "void f() { k += P(); }\nf();", "'operator+=' writes through parameter 'x' (line 6); pass a variable", "an object");
			refused(classes + "void f() { k += make(); }\nf();", "'operator+=' writes through parameter 'x' (line 6); pass a variable", "an object a function returns");
			refused(ints + "void f(var v) { v += 1; }\nf(b);", "Cannot pass non-lvalue to reference parameter 'x' of '+='", "a literal through a var");
			refused(classes + "void f(var v) { v += P(); }\nf(k);", "Cannot pass non-lvalue to reference parameter 'x' of '+='", "an object through a var");
			refused(classes + "void f(var v) { int q = v + make(); }\nf(k);", "Cannot pass non-lvalue to reference parameter 'x' of '+'", "a result through a var");
			refused(ints + "void f(var v, bool first) { int w = 1; v += (first ? w : 2); }\nf(b, true);", "Cannot pass non-lvalue to reference parameter 'x' of '+='", "a conditional with a literal side");
		});

		test("a_const_is_refused_as_an_argument_is", [this]() {
			const std::string ints = k_int_classes, classes = k_class_classes;
			refused(ints + "void f() { const int c = 1; b += c; }\nf();", "'operator+=' writes through parameter 'x' (line 8); 'c' is const", "an int");
			refused(ints + "void f() { const int c = 1; int q = b + c; }\nf();", "'operator+' writes through parameter 'x' (line 9); 'c' is const", "an int in a binary operation");
			refused(classes + "void f() { const P c = P(); k += c; }\nf();", "'operator+=' writes through parameter 'x' (line 6); 'c' is const", "an object");
			refused(ints + "void f(var v) { const int c = 1; v += c; }\nf(b);", "Cannot pass const 'c' to parameter 'x' of '+=': '+=' writes through it (line 8)", "an int through a var");
			refused(classes + "void f(var v) { const P c = P(); v += c; }\nf(k);", "Cannot pass const 'c' to parameter 'x' of '+=': '+=' writes through it (line 6)", "an object through a var");
			everywhere({ classes + "int f() { const P c = P(4); V v; return v - c; }\nf();\nf()" }, "4", "an operator that reads its T& takes a const");
		});

		test("a_worker_binds_what_is_its_own", [this]() {
			everywhere({ std::string(k_int_classes) + R"JAI(
class C { int n = 1; int operator+(int& x) { return x + n; } }
string f() {
	array<int> in_place = [1, 2, 3, 4]; array<int> own = [1, 2, 3, 4]; array<int> read = [1, 2, 3, 4];
	int c = 5;
	parallel_for (auto& x : in_place) { B q = B(); q += x; }
	parallel_for (auto& x : own) { B q = B(); int w = x; q += w; x = w + x; }
	parallel_for (auto& x : read) { C q = C(); x = q + c; }
	return `${in_place} ${own} ${read} ${c}`;
}
string s = "";
for (int i = 0; i < 3; ++i) { s = f(); }
s)JAI" }, "[70, 70, 70, 70] [71, 72, 73, 74] [6, 6, 6, 6] 5", "parallel");
			everywhere({ "class D { int n = 0; int operator+(int& x) { x = 70; return 1; } void operator+=(int x) { n += x; } }\n"
			             "string f() { int c = 5; array<int> a = [1, 2, 3, 4]; parallel_for (auto& x : a) { D q; q += c; x += q.n; } return `${a} ${c}`; }\nf();\nf()" },
			           "[6, 7, 8, 9] 5", "a compound asks the operator that runs");
			refused(std::string(k_int_classes) + "void f() { int c = 5; array<int> a = [1, 2, 3, 4]; parallel_for (auto& x : a) { B q = B(); q += c; } }\nf();",
			        "argument passes enclosing state 'c' to reference parameter 'x' of 'B::operator+", "a captured operand");
		});
	}
};

} // namespace jai::foundry::tests

using operand_reference_tests = jai::foundry::tests::operand_reference_tests;
FOUNDRY_REGISTER(operand_reference_tests)
