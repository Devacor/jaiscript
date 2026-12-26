// `a + b` over strings takes a left string nothing else holds (a call's result) and appends b into it; a left string anything else
// still holds (a variable, a field a call returned, a literal) is copied. Every case holds the interpreter, the vm and its reference
// mode to one text, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class text_take_tests : public suite {
public:
	text_take_tests() : suite("Text Takes") {}

	enum class mode { interp, vm, reference };

	static std::string run_on(mode m, const std::string& script, bool proofs, size_t cap = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (cap) { e->memory_cap(cap); }
		auto capture = std::make_shared<std::ostringstream>();
		e->set_output_stream(capture);
		try { e->execute(script); }
		catch (const std::exception& ex) { *capture << "throw:" << ex.what(); }
		return capture->str();
	}

	void three(const std::string& script, const std::string& expected, const std::string& what, size_t cap = 0) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			const std::string interp = run_on(mode::interp, script, proofs, cap);
			check_eq(expected, interp, tag + ": the interpreter");
			check_eq(interp, run_on(mode::vm, script, proofs, cap), tag + ": the vm");
			check_eq(interp, run_on(mode::reference, script, proofs, cap), tag + ": the reference mode");
		}
	}

	void forge_tests() override {
		test("a_text_joined_where_its_result_goes_leaves_every_other_holder_its_own", [this]() {
			const std::string source = R"JAI(
class Page {
	string line = "x"; string other = "o"; var any = "v";
	void put(string a, string b) { line = a + b; }
	void own(string a) { line = line + a; other = a + other; line = other + line; line = line + line; }
	void app(string a) { line += a; line += 'c'; line += line; any += a; any = any + a; }
	string both(string a) { return line + a; }
}
string longer(string s) { return s + " and thirty characters more of it"; }
string words(int n) {
	Page p = Page(); Page q = Page(); string s = "ab"; string u = "c"; string w = "w"; string all = ""; array<string> xs = ["p", "q", "r"]; map<string, int> m; const string k = "k";
	for (int i = 0; i < n; ++i) {
		string made = s + u;                     // the variable of the pass before is gone: its storage is nobody's
		string kept = made;
		made = made + "1"; made = "0" + made; made = made + made; made = s + made; made = made + 'z'; made = 'y' + made;
		auto same = kept + w; var any = kept + u; any = any + s; any = "n" + u;
		w = s + u; string shared = w; w = w + u; w = u + w; w = w + w;
		string& r = w; r = r + "!"; w = r + u; w = u + r;
		p.put(s, u); p.own(u); string field = p.line; p.app(u); q.line = p.line + u; q.line += "e"; q.other = s + u;
		xs[i] = s + u; string element = xs[i]; xs[i] += "f"; xs[0] = xs[0] + xs[i];
		m[s + u] = i; m[longer(s)] = i;
		string t = longer(made) + longer(k) + u; string v = t; t += t; v = v + t; t = longer(u);
		if (s + u == shared && u + s != shared) { all += "eq "; }
		all += `${made} ${kept} ${same} ${any} ${shared} ${w} ${field} ${p.line} ${p.any} ${q.line} ${q.other} ${element} ${xs} ${t} ${v} ${p.both(u)} ${m.size()} ${k}\n`;
		w = "w"; p = Page();
	}
	return all;
}
string caught(int n) {
	string out = ""; string s = "a";
	for (int i = 0; i < n; ++i) { try { string t = s + `${i}`; if (i == 1) { throw t + "!"; } s = t + s; out += t; } catch (e) { out += e; } }
	return out + s;
}
print(words(3)); print(caught(4)); print(words(1).size());
)JAI";
			three(source, run_on(mode::interp, source, true), "joins into variables, fields and elements");
		});

		test("a_text_read_from_or_appended_in_its_array_or_map_leaves_every_other_holder_its_own", [this]() {
			const std::string source = R"JAI(
class Bin { string t = "b"; array<string> ts = ["p", "q"]; map<string, string> ms = {"k": "m", "n": "0"};
	void put(string u, int i) { ts[i] += u; ts[i] += 'c'; ts[i] += ts[1 - i]; ts[i] += ts[i]; ms["k"] += u; ms["k"] += ms["k"]; ms["n"] = u; ms["n"] += '!'; }
	string show() { return `${t} ${ts} ${ms["k"]} ${ms["n"]}`; } }
class End { string n = ""; End(string s) { n = s; } }
array<string> made(string u) { return [u + "1", u + "2"]; }
string word(string s) { return s + "."; }
string held(const array<string>& xs, int i) { string s = xs[i]; string t = xs[i] + s; s += "h"; return s + t + xs[i]; }
string run(int n) {
	string all = ""; array<string> xs = ["a", "b", "a"]; array<var> vs = ["v", 1, [2, 3], "d"]; array<array<string>> g = [["g"], ["h", "i"]]; map<int, string> mi = {1: "one"}; map<string, var> mv = {"t": "x", "n": 1};
	array<shared_ptr<End>> hs = [make_shared<End>("e"), make_shared<End>("f")]; string u = "u"; Bin b = Bin(); array<string> kept = [];
	for (int i = 0; i < n; ++i) {
		int k = i % 3; string s = xs[k]; string before = s; s += u; xs[k] += u; xs[k] += 'c'; xs[k] += xs[k]; xs[k] += s; string after = xs[k]; xs[k] += "!"; array<string> shared = xs; xs[k] += "?";
		kept.push(xs[k]); kept.push(xs[(i + 1) % 3]); kept.push(made(u)[i & 1]); kept.push(word(xs[k])); kept[0] += u; xs[k] = "r"; xs[k] += kept[0];
		vs[0] += u; vs[0] += 'e'; var v = vs[0]; vs[0] += vs[0]; vs[1] += 2; var w = vs[1]; vs[2] = [i]; var nested = vs[2]; vs[3] = "d"; vs[3] += "text"; vs[3] += u;
		g[i & 1][0] += u; string cell = g[i & 1][0]; g[i & 1][0] += cell; array<string> row = g[i & 1]; row[0] += "z"; g[0].push(g[1][1]); g[1][1] += "j";
		mi[1] += u; mi[1] += 'm'; string entry = mi[1]; mi[1] += entry; mi[2] = "two"; mi[2] += mi[1]; mv["t"] += u; mv["n"] += 1; string key = "t"; mv[key] += 'q';
		shared_ptr<End> h = hs[i & 1]; auto same = hs[i & 1]; h.n += u; hs[i & 1].n += 'n'; string& r = xs[(i + 1) % 3]; r += "r"; xs[(i + 1) % 3] += "s"; string joined = r + xs[k];
		b.put(u, i & 1); b.ts[0] += "x"; b.t += b.ts[0]; if (b.t.size() > 60) { b = Bin(); }
		string twice = (xs[k] += "2"); int c = 0; xs[c++] += u;
		all += `${s} ${before} ${after} ${shared} ${xs} ${v} ${w} ${nested} ${vs} ${cell} ${row} ${g} ${entry} ${mi[1]} ${mi[2]} ${mv["t"]} ${mv["n"]} ${same.n} ${hs[0].use_count()} ${joined} ${b.show()} ${twice} ${c} ${held(xs, k)}\n`;
		if (xs[k].size() > 40) { xs[k] = ""; mi[1] = "o"; vs[0] = "v"; mv["t"] = "x"; g[i & 1][0] = "g"; b = Bin(); }
	}
	return all + `${kept}`;
}
string refused(int k) {
	array<string> xs = ["a"]; map<string, string> m = {"a": "b"}; string u = "u"; string out = "";
	array<var> vs = ['d']; try { vs[0] += u; } catch (e) { out += e.message; }
	try { xs[k] += u; out += xs[0]; } catch (e) { out += e.message; } try { string s = xs[k]; out += s; } catch (e) { out += e.message; } try { m[k == 0 ? "a" : "z"] += u; out += `${m}`; } catch (e) { out += e.message; }
	return out;
}
print(run(7)); print(refused(0) + refused(1) + refused(-1) + refused(0));
)JAI";
			three(source, run_on(mode::interp, source, true), "elements and entries read, declared from and appended to");
		});

		test("a_call_result_on_the_left_of_plus_takes_the_right_text", [this]() {
			three(R"JAI(
class Named {
	string name = "Ada";
	string get() { return name; }
	string& ref() { return name; }
}
string capitalized(const string& word) { return string::to_upper(word.substr(0, 1)) + word.substr(1); }
string shared_left(Named& n) { return n.get() + "!"; }
void f() {
	array<string> parts = ["a", "b"];
	string line = string::join(parts, " ") + ".";
	string s = "keep";
	string t = s + "+";
	Named n;
	string u = n.get() + "?";
	string w = n.ref() + "#";
	string lit = "lit" + "eral";
	print(capitalized("word"), " ", line, " ", s, " ", t, " ", n.name, " ", u, " ", w, " ", shared_left(n), " ", n.name, " ", lit, " ", reflect::type_of(line));
}
f();
)JAI", "Word a b. keep keep+ Ada Ada? Ada# Ada! Ada literal string\n", "takes, copies, a field returned by value and by reference");
		});

		// the taken left string is a string like the copy the general + makes: an auto declared from the sum holds its later stores to
		// string, a global, a local and a field alike, in a loop, from a var and from a template's joined text
		test("a_taken_left_string_is_the_string_an_auto_locks_to", [this]() {
			three(R"JAI([[warn_mode]];
function shown(function f) -> string { try { f(); return "stored"; } catch (e) { return e; } }
int x = 3;
auto g1 = to_string(4) + "5";
print(shown([]() { g1 = 1.5; }));
auto g2 = (to_string(4) + ("" + to_string(5)));
print(shown([]() { for (int i = 0; i < 2; i++) { g2 = 1.5 + i; } }));
auto g3 = "a" + to_string(1) + "b";
print(shown([]() { g3 = 2; }));
auto g4 = to_string(4);
for (int i = 0; i < 2; i++) { g4 = to_string(i) + "x"; }
var w = 1.5;
print(shown([]() { for (int i = 0; i < 2; i++) { g4 = w + i; } }));
auto g5 = "${x}${x}" + to_string(2) + "${x}";
print(shown([]() { g5 = 1.5; }));
auto g6 = `a${x}b${to_string(x)}`;
print(shown([]() { g6 = 1.5; }));
function local() -> string { auto d = to_string(4) + "5"; return shown([&]() { d = 1.5; }); }
print(local());
class K { auto f = to_string(4) + "5"; }
K k = K();
print(shown([]() { k.f = 1.5; }));
print(g1, " ", g2, " ", g3, " ", g4, " ", g5, " ", g6, " ", k.f, " ", reflect::type_of(g1));
)JAI", "Cannot assign float to 'g1' (declared string)\nCannot assign float to 'g2' (declared string)\nCannot assign int to 'g3' (declared string)\n"
			   "Cannot assign float to 'g4' (declared string)\nCannot assign float to 'g5' (declared string)\nCannot assign float to 'g6' (declared string)\n"
			   "Cannot assign float to 'd' (declared string)\n"
			   "Cannot assign float to field 'f' of K (declared string)\n45 45 a1b 1x ${x}${x}2${x} a3b3 45 string\n", "an auto from a taken sum");
		});

		// a sum whose taken left operand passes the cap meets it at the next concatenation, as the copy did
		test("a_taken_left_string_raises_the_memory_cap_where_the_copy_did", [this]() {
			three(R"JAI(
string grow(int n) { return string::repeat("x", n); }
void f() {
	string tail = string::repeat("y", 400000);
	try { string s = grow(400000) + tail; string t = s + "!"; print(t.size()); } catch (e) { print(e.kind, " ", e); }
}
f();
)JAI", "limit Script memory cap exceeded (1048576 bytes) - raise engine::memory_cap or break up the work\n", "the cap's raise", 1024 * 1024);
		});

		// a string declaration from an element read copies the element's handle; either side's later write copies its text first
		test("a_string_declaration_from_an_element_takes_a_copy_of_its_handle", [this]() {
			three(R"JAI(
class C { string to_string() { return "cee"; } }
class Rng { int state = 7; int next() { state = state * 3 + 1; return state; } }
void f() {
	Rng rng;
	array<string> a = ["x", "q"];
	string s = a[rng.next() % 2];
	a[0] += "y";
	a[1] += "y";
	s += "z";
	print(a[0], " ", a[1], " ", s);
	array<string> b = ["m"];
	string t = b[rng.next() % 1];
	b[0] = "n";
	print(t, " ", b[0]);
	var v = [1, "two"];
	string u = v[rng.next() % 1 + 1];
	print(u);
	try { string w = v[rng.next() % 1]; print(w); } catch (e) { print(e.kind, " ", e); }
	array<C> cs;
	cs.push(C());
	string fromc = cs[rng.next() % 1];
	print(fromc);
	try { string oob = a[rng.next()]; print(oob); } catch (e) { print(e.kind, " ", e); }
	map<string, string> m = {"k": "v"};
	string mv = m["k"];
	m["k"] += "w";
	print(mv, " ", m["k"]);
}
f();
)JAI", "xy qy xz\nm n\ntwo\ntype Cannot initialize 'w' (declared string) with int\ncee\nbounds Array index 5467 out of bounds for array of size 2\nv vw\n",
				"copies of string elements");
		});
	}
};

}

using text_take_tests = jai::foundry::tests::text_take_tests;
FOUNDRY_REGISTER(text_take_tests)
