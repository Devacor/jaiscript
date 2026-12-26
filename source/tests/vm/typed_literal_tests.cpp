// An array literal initializing a declaration of array<E> builds E's representation at once when every element is one the declaration
// would store unconverted (int, float and string buffers, a handle or null for shared_ptr<T>, any kind when empty), and an array
// temporary stamped with the declared type moves into the slot. An element the declaration refuses or converts through script keeps
// the var literal, so the declaration converts it with its own texts and runs its constructors as before. Every case holds the
// interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build
// carries the lever, and asks the vm's counters how many literals took the declared representation.
// A literal of any size, array or map, keeps its body in registers and means what a small one means: order, copies, lifetimes and texts.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class typed_literal_tests : public suite {
public:
	typed_literal_tests() : suite("Typed Literals") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	static std::string chunk_listing(const std::string& script, const std::string& name) {
		auto e = make_for(which::vm);
		std::string out;
		e->disassembly_sink([&out, &name](const std::string& text, const std::string&) { if (text.rfind("== " + name + " ", 0) == 0) { out += text; } });
		try { e->execute(script); } catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	static size_t count(const std::string& text, const std::string& what) {
		size_t n = 0;
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) { ++n; }
		return n;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// text(0), text(1) and on, `n` of them, each followed by ", "
	template<typename Text>
	static std::string listed(int n, Text text) {
		std::string out;
		for (int i = 0; i < n; ++i) { out += text(i) + ", "; }
		return out;
	}
	static std::string number(int i) { return std::to_string(i); }
	static std::string number_entry(int i) { return std::to_string(i) + ": " + std::to_string(i); }

	void in_registers(const std::string& script, const std::string& name) {
		check_eq(size_t(1), count(chunk_listing(script, "reg " + name), "== reg " + name + " ("), name + " is in register form: " + script.substr(0, 400));
	}

	// a class whose constructions, copies and deaths take() reports
	static std::string logged() {
		return R"JAI(string LOG = "";
class T {
	int id = 0;
	T(int a) { id = a; }
	T(const T& o) { id = o.id + 1000; LOG += "c" + to_string(o.id) + " "; }
	~T() { LOG += "~" + to_string(id) + " "; }
}
int calls = 0;
int next() { calls += 1; return calls; }
T made(int a) { return T(a); }
int bad() { throw "bad"; return 0; }
string take() { string out = LOG; LOG = ""; return out; }
)JAI";
	}

	void forge_tests() override {
		test("a_literal_of_any_size_keeps_its_body_in_registers", [this]() {
			// at the edges of what leaves the stack at a time, and past what a register can number
			for (int n : { 63, 64, 65, 128, 129, 260, 1000 }) {
				const std::string calls = listed(n - 1, [](int) { return std::string("next()"); }) + "next()";
				const std::string script = logged() + "string run() {\n\tarray<int> typed = [" + calls + "];\n\tvar mixed = [" + calls + ", 2.5, \"x\"];\n\tvar keyed = {" +
					listed(n, [](int i) { return "\"k" + std::to_string(i) + "\": next()"; }) + "\"last\": [" + calls + "]};\n\tint sum = 0;\n\tfor (auto v : typed) { sum += v; }\n" +
					"\treturn `${typed.size()} ${sum} ${mixed[0]} ${mixed.size()} ${mixed.back()} ${keyed[\"k0\"]} ${keyed.size()} ${keyed[\"last\"][" + number(n - 1) + "]}`;\n}\nrun();\n";
				const std::string expected = number(n) + " " + number(n * (n + 1) / 2) + " " + number(n + 1) + " " + number(n + 2) + " x " + number(2 * n + 1) + " " + number(n + 1) + " " + number(4 * n);
				all(script, expected, number(n) + " elements");
				in_registers(script, "run");
			}
			const std::string row = "[" + listed(299, number) + "0]";
			const std::string nested = "int run() { var rows = [" + listed(99, [&row](int) { return row; }) + row + "]; int sum = 0; for (auto& r : rows) { for (auto v : r) { sum += v; } } return sum; }\nrun();\n";
			all(nested, number(100 * 298 * 299 / 2), "rows of rows");
			in_registers(nested, "run");
			const std::string table = "int run() { array<int> t = [" + listed(20000, number) + "1]; return t.size() + t[19999]; }\nrun();\n";
			check_eq(std::string("40000"), run(which::vm, table), "20001 elements");
			in_registers(table, "run");
		});

		test("a_throw_in_a_large_literal_releases_its_elements_last_to_first", [this]() {
			const int n = 150;
			const std::string script = logged() + "void in_array() { var x = [" + listed(n, [](int i) { return "made(" + std::to_string(i) + ")"; }) + "bad(), made(999)]; }\n" +
				"void in_map() { var x = {" + listed(n, [](int i) { return std::to_string(i) + ": made(" + std::to_string(i) + ")"; }) + "5000: bad(), 6000: made(999)}; }\n" + R"JAI(
string run() {
	try { in_array(); } catch (e) { LOG += e + " "; }
	try { in_map(); } catch (e) { LOG += e + " "; }
	return take();
}
run();
)JAI";
			std::string released;
			for (int i = n - 1; i >= 0; --i) { released += "~" + std::to_string(i) + " "; }
			all(script, released + "bad " + released + "bad ", "the thrown literal's elements");
			in_registers(script, "in_array");
			in_registers(script, "in_map");
		});

		test("a_large_literal_copies_and_reads_as_a_small_one", [this]() {
			for (int n : { 0, 62, 150 }) {
				const std::string numbers = listed(n, number);
				const std::string entries = listed(n, number_entry);
				const std::string script = logged() + R"JAI(T& same(T& a) { return a; }
int grow(int& v) { v += 1; return v; }
int add(array<int>& xs) { xs.push(1); return xs.size(); }
string run() {
	T a = T(1);
	T b = T(2);
	shared_ptr<T> h = make_shared<T>(3);
	array<T> held = [T(4), T(5)];
	{
		var x = [a, h, held[1], )JAI" + numbers + R"JAI(b, made(6), same(b), held[0]];
		LOG += "| ";
		var y = {"a": a, )JAI" + entries + R"JAI("h": h, "e": held[1], "m": made(7)};
		LOG += "| " + to_string(h.use_count()) + " ";
	}
	{
		var x = [a, )JAI" + numbers + R"JAI(next(), b, made(8)];
		LOG += "| ";
	}
	int v = 1;
	array<int> xs = [0];
	var early = [v, xs, )JAI" + numbers + R"JAI(v, xs, grow(v), add(xs), v, xs, grow(v), add(xs), v, xs];
	xs.push(1);
	const int at = early.size();
	LOG += `${early[0]}${early[1].size()} ${early[at - 10]}${early[at - 9].size()} ${early[at - 6]}${early[at - 5].size()} ${early[at - 2]}${early[at - 1].size()} | `;
	return take();
}
run();
)JAI";
				all(script, "c1 c5 c2 c2 c4 | c1 c5 | 3 ~7 ~1005 ~1001 ~1004 ~1002 ~6 ~1002 ~1005 ~1001 c1 c2 | ~8 ~1002 ~1001 11 11 22 33 | ", number(n) + " more operands");
				in_registers(script, "run");
			}
		});

		// a conditional, ?? and the names of a static, a namespace's variable, this, a parameter and a reference to one are existing objects; a construction, a call's value and text are not
		test("a_literal_copies_each_operand_that_names_an_object_and_takes_the_others", [this]() {
			const std::string script = R"JAI(
string LOG = "";
string take() { string s = LOG; LOG = ""; return s; }
class T {
	int v = 0;
	T(int a) : v(a) {}
	T(const T& o) : v(o.v + 100) { LOG += `c${o.v} `; }
	bool operator<(const T& o) { return v < o.v; }
	var both() { return [this, 1, this]; }
	var table() { return {"me": this, "v": v}; }
};
class Keep { static T only = T(9); };
class Pair { T lead = T(3); array<T> pair = [lead, lead]; map<string, T> named = {"a": lead}; };
namespace art { T piece = T(8); }
T& same(T& a) { return a; }
var two(const T& a, T b) { return [a, b, a]; }
string shapes(int n) {
	T a = T(1); T b = T(2); bool yes = n % 2 == 0; T none = T(0); shared_ptr<T> h = make_shared<T>(4); shared_ptr<T> gone = null; string k = `k${n}`; array<string> ks = [k, k + "!", ks_of(k)];
	string s = "";
	var x = [yes ? a : b, h ?? gone, yes ? T(5) : a, Keep::only, art::piece, same(b), n]; s += take() + `${x.size()}|`;
	x[0].v = 50; x[3].v = 60; x[4].v = 70; s += `${a.v}${b.v}${Keep::only.v}${art::piece.v} ${h.use_count()}|`;
	var m = {(yes ? "p" : ks[1]): a, (k): yes ? b : a, "h": h, "s": Keep::only}; s += take() + `${m.size()} ${h.use_count()}|`;
	m[k].v = 7; s += `${a.v}${b.v}|`;
	map<T, int> byClass = {(a): 1, (b): 2, T(3): 3}; s += take() + `${byClass.size()} ${byClass[T(101)]}|`; take();
	s += `${a.both().size()} ` + take() + `${b.table().size()} ` + take() + "|";
	s += `${two(a, b).size()} ` + take() + "|";
	array<T> typed = [a, yes ? b : a, T(6)]; array<shared_ptr<T>> handles = [h, h, make_shared<T>(7)]; array<string> texts = [k, ks[1], k + "x"]; array<float> widened = [n, n * 2, 1.5]; s += take() + `${typed.size()} ${h.use_count()} ${texts[0]}${texts[1]}${texts[2]} ${widened[1]}|`;
	ks[1] = "new"; k += "?"; s += `${texts[1]}${texts[0]}|`;
	Pair q = Pair(); s += take() + `${q.pair.size()}${q.named.size()}|`; take();
	return s;
}
string ks_of(const string& k) { return k + "~"; }
string all = ""; for (int i = 0; i < 40; ++i) { all = shapes(i & 1); take(); } shapes(0) + all;
)JAI";
			all(script, "c1 c9 c8 c2 7|1298 2|c1 c2 c9 4 3|12|c1 c2 3 1|3 c1 c1 2 c2 |3 c2 c1 c102 c1 |c1 c2 3 5 k0k0!k0x 0.0|k0!k0|c3 c3 c3 21|"
				"c2 c1 c9 c8 c2 7|1298 2|c1 c1 c9 4 3|12|c1 c2 3 1|3 c1 c1 2 c2 |3 c2 c1 c102 c1 |c1 c1 3 5 k1k1!k1x 2.0|k1!k1|c3 c3 c3 21|", "operands");
		});

		test("a_coroutine_yields_inside_a_large_literal", [this]() {
			const std::string script = logged() + "coroutine int g(int n) {\n\tT local = T(n);\n\tvar x = [made(1), local, " + listed(100, number) + "(yield 1), " + listed(100, number) + "(yield 2), made(2)];\n" +
				"\tyield x.size();\n\tvar y = {\"a\": made(3), " + listed(100, number_entry) + R"JAI("b": (yield 3), "c": local};
	return y.size();
}
string run() {
	string out = "";
	auto whole = g(50);
	while (!whole.done()) { out += to_string(whole.next()) + " " + take() + "/ "; }
	auto dropped = g(60);
	dropped.next();
	dropped.next();
	dropped = g(61);
	out += take() + "/ ";
	dropped.next();
	try { string s = to_json(dropped); out += s; } catch (e) { out += e; }
	return out;
}
run();
)JAI";
			all(script, "1 / 2 / 205 c50 / 3 / 103 c50 ~1050 ~3 ~2 ~1050 ~1 ~50 / ~60 ~1 / Cannot save coroutine 'g': it is paused inside an expression, and only a yield "
				"that is its own statement is saved", "suspended literals");
			in_registers(script, "g");
		});

		test("a_large_literal_is_typed_and_refused_as_a_small_one", [this]() {
			const std::string numbers = listed(100, number);
			const std::string script = "string run() {\n\tstring out = \"\";\n\tvar text = \"x\";\n\tauto ints = [" + numbers + "7];\n\tarray<float> floats = [" + numbers + "2.5];\n\tarray<string> words = [" +
				listed(100, [](int i) { return "\"w" + std::to_string(i) + "\""; }) + "text];\n\tvar mixed = [" + numbers + R"JAI(2.5, text, null];
	try { var& erased = ints; erased.push(text); out += "pushed "; } catch (e) { out += e + " "; }
	try { array<int> refused = [)JAI" + numbers + "text]; out += to_string(refused.size()); } catch (e) { out += e + \" \"; }\n" +
				"\treturn `${out}${floats[1]} ${floats[100]} ${words[99]} ${words[100]} ${mixed[100]} ${mixed[101]} ${mixed[102] == null}`;\n}\nrun();\n";
			all(script, "Cannot push 'string' to array<int> Cannot store string in array<int> 1.0 2.5 w99 x 2.5 x true", "types of 101 elements");
			check_eq(size_t(4), count(chunk_listing(script, "run"), " typed"), "the auto's and the three declarations' literals build their types");
			in_registers(script, "run");
		});

		test("literals_build_the_declared_representation", [this]() {
			// seven typed literals a loop declares three times, each pushed into and read back; the handles shared, the buffers typed
			static const std::string script = R"JAI(class C { int v = 0; C(int a) { v = a; } }
class D : C { D(int a) : super(a) {} }
array<int> twice(int i) { return [i, i]; }
array<int> G = [7, 8];
string run() {
	string out = "";
	shared_ptr<C> c = make_shared<C>(1);
	shared_ptr<C> d = make_shared<D>(2);
	string word = "w";
	for (int i = 0; i < 3; ++i) {
		array<int> a = [i, 2, 3];
		array<float> f = [i, 2.5];
		array<string> s = [word, "b"];
		array<shared_ptr<C>> h = [c, null, d];
		array<int> e = [];
		array<C> oe = [];
		array<shared_ptr<C>> he = [];
		a.push(4); f.push(1); s.push("z"); he.push(c); e.push(i);
		h[0].v += 1;
		array<int> t = twice(i);
		array<int> b = a;
		b.push(9);
		out += to_string(a) + to_string(f) + to_string(s) + to_string(h.size()) + to_string(h[2].v) + to_string(e) + to_string(oe.size()) +
		       to_string(he.size()) + to_string(t) + to_string(b.size()) + " ";
	}
	G.push(9);
	return out + to_string(c.v) + to_string(G);
}
run();
)JAI";
			all(script,
				"[0, 2, 3, 4][0.0, 2.5, 1.0][\"w\", \"b\", \"z\"]32[0]01[0, 0]5 [1, 2, 3, 4][1.0, 2.5, 1.0][\"w\", \"b\", \"z\"]32[1]01[1, 1]5 "
				"[2, 2, 3, 4][2.0, 2.5, 1.0][\"w\", \"b\", \"z\"]32[2]01[2, 2]5 4[7, 8, 9]", "typed literals");
			const std::string listing = chunk_listing(script, "run");
			check_eq(size_t(7), count(listing, " typed"), "run's seven literals build their declarations' types:\n" + listing);
		});

		test("a_refused_element_keeps_the_declarations_text", [this]() {
			static const std::string script = R"JAI(class C { int v = 0; C(int a) { v = a; } }
class O { int w = 0; }
string run() {
	string out = "";
	shared_ptr<C> c = make_shared<C>(1);
	var sx = "x";
	var fx = 2.5;
	var cv = C(5);
	var oh = make_shared<O>();
	var tb = true;
	var ch = 'c';
	try { array<int> a = [1, sx]; out += to_string(a); } catch (e) { out += "1:" + e + " "; }
	try { array<int> a = [1, fx]; out += to_string(a); } catch (e) { out += "2:" + e + " "; }
	try { array<shared_ptr<C>> h = [c, cv]; out += to_string(h.size()); } catch (e) { out += "3:" + e + " "; }
	try { array<shared_ptr<C>> h = [c, oh]; out += to_string(h.size()); } catch (e) { out += "4:" + e + " "; }
	try { array<float> f = [1.5, tb]; out += to_string(f); } catch (e) { out += "5:" + e + " "; }
	try { array<string> s = ["a", ch]; out += to_string(s) + " "; } catch (e) { out += "6:" + e + " "; }
	return out;
}
run();
)JAI";
			all(script, "1:Cannot store string in array<int> 2:Cannot store float in array<int> 3:A C value does not become a handle: "
				"make_shared<C>(value) copies it into a new one 4:Cannot store shared_ptr<O> in array<shared_ptr<C>> 5:Cannot store bool in array<float> "
				"[\"a\", \"c\"] ", "refused elements");
		});

		test("a_converting_constructor_element_converts_through_the_declaration", [this]() {
			static const std::string script = R"JAI(string LOG = "";
class M {
	int v = 0;
	M(int x) { v = x; LOG += "m" + to_string(x) + " "; }
	M(const M& o) { v = o.v; LOG += "copy" + to_string(v) + " "; }
}
string run() {
	shared_ptr<M> mh = make_shared<M>(7);
	LOG += "| ";
	array<M> mv = [mh];
	mv[0].v = 8;
	LOG += to_string(mh.v) + " ";
	var one = 1;
	var two = 2;
	try { array<M> ms = [one, two]; LOG += to_string(ms.size()) + " "; } catch (e) { LOG += "x:" + e + " "; }
	return LOG;
}
run();
)JAI";
			all(script, "m7 | copy7 7 x:Cannot store int in array<M> ", "converting elements");
		});
	}
};

}

using typed_literal_tests = jai::foundry::tests::typed_literal_tests;
FOUNDRY_REGISTER(typed_literal_tests)
