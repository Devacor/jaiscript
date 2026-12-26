// A reference declared over an element (`T& x = a[i]`, `const T& x = a[i]`, `auto& x = a[i]`) in a frame slot binds as a by-reference
// range-for binds its variable: the view the slot already holds moves to the new element when nothing else shares it
// (vm_backend::bind_element_declaration, script_value::repoint_element_cursor), else a view is made. Every case holds the interpreter,
// the vm, the vm without proofs, the vm-reference backend and the miss lever to one stated text; the vm's counter pins the re-point.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/debug/controller.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_declaration_tests : public suite {
public:
	element_declaration_tests() : suite("Element Declarations") {}

	enum class which { interp, vm, vm_no_proofs, vm_reference };

	static std::shared_ptr<engine> make(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
		std::string result;
		try { result = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	// the stated text on every backend
	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_no_proofs, script), label + ": vm without proofs");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a binding declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("every_spelling_over_scalars_strings_and_class_values", [this]() {
			all(R"JAI(class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } }
function walk() -> string {
	array<int> ns = [1, 2, 3, 4];
	array<string> ws = ["a", "bb", "ccc"];
	array<P> ps = [P(1, 2), P(3, 4), P(5, 6)];
	string out = "";
	for (int i = 0; i < ns.size(); ++i) { auto& n = ns[i]; n = n * 10; }
	for (int i = 0; i < ns.size(); ++i) { int& n = ns[i]; n += 1; }
	for (int i = 0; i < ns.size(); ++i) { const int& n = ns[i]; out += to_string(n) + ","; }
	for (int i = 0; i < ws.size(); ++i) { string& w = ws[i]; w += "!"; }
	for (int i = 0; i < ws.size(); ++i) { const string& w = ws[i]; out += w; }
	for (int i = 0; i < ps.size(); ++i) { P& p = ps[i]; p.x += p.y; }
	for (int i = 0; i < ps.size(); ++i) { const auto& p = ps[i]; out += "|" + to_string(p.x); }
	int j = ps.size() - 1;
	while (j >= 0) { auto& p = ps[j]; out += to_string(p.y); j = j - 1; }
	return out;
}
walk();)JAI", "11,21,31,41,a!bb!ccc!|3|7|11642", "spellings");
		});

		test("growth_keeps_each_element_and_a_call_that_pushes_too", [this]() {
			// the buffer moves under the reference (a push in the body, a callee's pushes), and the reference names its element
			all(R"JAI(class P { int x = 0; P(int a) { x = a; } }
function push_more(array<int>& a) { for (int k = 0; k < 50; ++k) { a.push(k); } }
function grow() -> string {
	array<int> a = [1, 2, 3];
	array<string> ws = ["a", "b"];
	array<P> ps = [P(1), P(2)];
	string out = "";
	for (int i = 0; i < 3; ++i) {
		int& x = a[i];
		for (int k = 0; k < 40; ++k) { a.push(k); }
		x += 100;
		out += to_string(a[i]) + ",";
	}
	for (int i = 0; i < 3; ++i) { int& x = a[i]; push_more(a); x *= 7; out += to_string(a[i]) + ","; }
	for (int i = 0; i < 2; ++i) { string& w = ws[i]; for (int k = 0; k < 30; ++k) { ws.push("z"); } w += "!"; out += ws[i]; }
	for (int i = 0; i < 2; ++i) { P& p = ps[i]; for (int k = 0; k < 30; ++k) { ps.push(P(k)); } p.x += 10; out += to_string(ps[i].x); }
	return out + ";" + to_string(a.size()) + "," + to_string(ws.size()) + "," + to_string(ps.size());
}
grow();)JAI", "101,102,103,707,714,721,a!b!1112;273,62,62", "growth");
		});

		test("an_insert_or_a_remove_at_or_below_the_index_raises_above_it_holds", [this]() {
			// above: the reference still names its element; at or below: the next use raises the moved or removed text and the
			// interrupted store writes nothing; the next iteration's declaration binds afresh
			all(R"JAI(function edits() -> string {
	string out = "";
	array<int> a = [0, 1, 2, 3, 4, 5, 6, 7];
	for (int i = 0; i < 4; ++i) {
		auto& x = a[i];
		if (i == 1) { a.insert(6, 60); }
		if (i == 2) { a.remove(7); }
		x += 10;
	}
	for (int v : a) { out += to_string(v) + " "; }
	out += ";";
	for (int i = 1; i < 5; ++i) {
		int& x = a[i];
		try {
			if (i == 1) { a.insert(1, 99); }
			if (i == 2) { a.insert(0, 98); }
			if (i == 3) { a.remove(i); }
			if (i == 4) { a.remove(0); }
			x = -1;
			out += "stored;";
		} catch (e) { out += e + ";"; }
	}
	for (int v : a) { out += to_string(v) + " "; }
	out += ";";
	for (int i = 0; i < 3; ++i) {
		const int& x = a[i];
		try {
			if (i == 1) { a.pop(); }
			if (i == 2) { a.resize(2); }
			out += to_string(x) + ",";
		} catch (e) { out += e + ";"; }
	}
	return out + to_string(a.size());
}
edits();)JAI", "10 11 12 13 4 5 60 7 ;stored;stored;Reference to a removed array element;stored;10 99 12 -1 4 5 60 7 ;10,99,Reference to a removed array element;2", "edits");
		});

		test("a_moved_view_binds_afresh_in_a_range_for_and_in_a_declaration", [this]() {
			// the loop variable's cursor and the declaration's view, once marked moved, name their next element live: a later insert
			// below it marks them again
			all(R"JAI(function walk() -> string {
	array<int> a = [1, 2, 3, 4, 5, 6];
	string out = "";
	int n = 0;
	for (auto& x : a) {
		n += 1;
		try {
			if (n == 2 || n == 4) { a.insert(0, 0); }
			x += 100;
			out += "s";
		} catch (e) { out += "m"; }
	}
	out += ";";
	array<int> b = [1, 2, 3, 4, 5, 6];
	for (int i = 0; i < 5; ++i) {
		int& y = b[i];
		try {
			if (i == 1 || i == 3) { b.insert(0, 0); }
			y += 100;
			out += "s";
		} catch (e) { out += "m"; }
	}
	for (int v : a) { out += to_string(v) + " "; }
	for (int v : b) { out += to_string(v) + " "; }
	return out;
}
walk();)JAI", "ssssssss;sssss0 0 101 202 203 104 105 106 0 0 101 202 203 4 5 6 ", "moved views");
		});

		test("a_declaration_that_names_an_element_of_another_array_each_time", [this]() {
			// rows of one shape, a map's arrays, arrays that end with their pass and arrays of other kinds
			const std::string source = R"JAI(class Cell { float v = 0.0; string s = ""; Cell(float a, string b) { v = a; s = b; } }
class Board {
	array<array<Cell>> rows;
	array<array<int>> marks;
	map<string, array<Cell>> named;
	Board() {
		for (int r = 0; r < 3; ++r) {
			array<Cell> row;
			array<int> mark;
			for (int c = 0; c < 3; ++c) { row.push(Cell(r * 10.0 + c, "x")); mark.push(r * 10 + c); }
			rows.push(row);
			marks.push(mark);
			named["n" + to_string(r)] = row;
		}
	}
}
function walk() -> string {
	Board b;
	string out = "";
	for (int i = 0; i < 14; ++i) {
		Cell& c = b.rows[i % b.rows.size()][(i + 1) % 3];
		int& m = b.marks[(i * 2) % 3][i % 3];
		const Cell& n = b.named["n" + to_string(i % 3)][i % 2];
		if (i == 5) { b.rows[i % 3].insert(0, Cell(99.0, "n")); }
		if (i == 6) { b.marks[0].push(7); b.rows[1].push(Cell(5.0, "p")); }
		if (i == 8) { b.marks[(i * 2) % 3].insert(0, 3); }
		if (i == 9) { b.rows.remove(0); }
		try { c.v += 100.0; c.s += "c"; out += "s"; } catch (e) { out += "m"; }
		try { m += 1000; out += to_string(m % 1000); } catch (e) { out += "m"; }
		out += to_string(n.v) + n.s + " ";
	}
	for (auto& row : b.rows) { for (auto& c : row) { out += to_string(c.v) + c.s + " "; } }
	for (auto& row : b.marks) { for (int m : row) { out += to_string(m) + " "; } }
	return out;
}
function dying() -> string {
	string out = "";
	for (int i = 0; i < 6; ++i) {
		array<Cell> t;
		t.push(Cell(i * 1.0, "t"));
		t.push(Cell(i * 2.0, "u"));
		Cell& c = t[i % 2];
		if (i == 3) { t.clear(); }
		try { c.v += 1.0; out += to_string(c.v) + c.s + " "; } catch (e) { out += e + " "; }
	}
	return out;
}
function kinds() -> string {
	string out = "";
	array<var> all = [[1, 2], [1.5, 2.5], ["a", "b"], [3, 4], [true, false]];
	for (int i = 0; i < 10; ++i) {
		auto& x = all[i % 5][i % 2];
		out += to_string(x) + " ";
		if (i % 5 == 3) { x += 1; }
	}
	return out + to_string(all);
}
)JAI";
			all(source + "walk();", "s00.0x s2111.0x s1220.0x s01.0x s2110.0x s1221.0x s00.0x s2111.0x s1220.0x m01.0x s2110.0x s1121.0x s00.0x s2111.0x 10.0x 111.0xc 412.0xcccc 5.0p 299.0ncc 220.0xcc 121.0xc 22.0x 5000 1 2 7 3 10 1011 3012 20 5021 22 ", "rows");
			all(source + "dying();", "1.0t 3.0u 3.0t Reference to a removed array element 5.0t 11.0u ", "arrays that end");
			all(source + "kinds();", "1 2.5 a 4 true 2 1.5 b 3 false [[1, 2], [1.5, 2.5], [\"a\", \"b\"], [4, 5], [true, false]]", "kinds");
		});

		test("a_sort_or_a_reverse_keeps_the_reference_on_its_slot", [this]() {
			all(R"JAI(function order() -> string {
	array<int> a = [5, 3, 9, 1];
	array<string> ws = ["d", "b", "c", "a"];
	string out = "";
	for (int i = 0; i < 2; ++i) {
		int& x = a[i];
		a.sort();
		out += to_string(x) + ",";
		a.reverse();
		out += to_string(x) + ";";
		x = x + 1000;
	}
	for (int i = 0; i < 3; ++i) { const string& w = ws[i]; ws.sort(); out += w; }
	return out + to_string(a[0]) + "," + to_string(a[1]);
}
order();)JAI", "1,9;3,5;abc1009,1005", "order");
		});

		test("a_view_another_holder_shares_is_never_moved", [this]() {
			// a lambda capturing the reference (kept in an array and in a field), a second alias of it, and a reference a callee returns
			// out of its loop: each keeps the element it named, so the next declaration makes its own view
			all(R"JAI(class Holder { function f; }
int& first_big(array<int>& a) {
	for (int i = 0; i < a.size(); ++i) { int& x = a[i]; if (x > 2) { return x; } }
	return a[0];
}
function capture() -> string {
	array<int> a = [1, 2, 3, 4];
	array<function> fs = [];
	Holder h;
	for (int i = 0; i < 4; ++i) {
		int& x = a[i];
		fs.push([&x]() { return x; });
		if (i == 2) { h.f = [&x]() { return x * 100; }; }
		x += 10;
	}
	a[0] = 7;
	string out = "";
	for (auto& f : fs) { out += to_string(f()) + ","; }
	out += to_string(h.f()) + ";";
	array<int> b = [1, 5, 9];
	for (int i = 0; i < 3; ++i) { int& x = b[i]; int& y = x; y += 1; x += 1; }
	int& big = first_big(b);
	for (int i = 0; i < 3; ++i) { int& x = b[i]; x += 100; }
	big = big * 2;
	out += to_string(b[0]) + "," + to_string(b[1]) + "," + to_string(b[2]);
	return out;
}
capture();)JAI", "7,12,13,14,1300;206,107,111", "shared views");
		});

		test("a_coroutine_parks_with_the_reference_bound", [this]() {
			// the coroutine's loop yields while its element reference is bound; the caller grows the array and inserts below the index
			// between two resumes, so the reference names its element across the growth and raises after the insert
			all(R"JAI(array<int> data = [1, 2, 3, 4];
coroutine int walk_all() {
	int t = 0;
	for (int i = 0; i < data.size(); ++i) {
		int& x = data[i];
		yield x;
		x += 100;
		t += x;
	}
	return t;
}
function drive() -> string {
	auto h = walk_all();
	string out = "";
	int n = 0;
	try {
		while (!h.done()) {
			out += to_string(h.next()) + ",";
			n += 1;
			if (n == 1) { for (int k = 0; k < 40; ++k) { data.push(0); } }
			if (n == 3) { data.insert(0, 50); }
		}
	} catch (e) { out += e; }
	return out + ";" + to_string(data[0]) + to_string(data[1]) + to_string(data[2]) + to_string(data[3]);
}
drive();)JAI", "1,2,3,103,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4613,;50101102203", "coroutine");
		});

		test("a_debugger_reads_and_writes_through_the_reference", [this]() {
			// a session armed mid-loop stops in the body, lists the reference and stores through it; the loop goes on from the view
			// the stores left
			const std::string program =
				"function walk() -> string {\n"
				"  array<int> a = [1, 2, 3, 4];\n"
				"  int s = 0;\n"
				"  for (int i = 0; i < a.size(); ++i) {\n"
				"    int& x = a[i];\n"
				"    if (i == 1) { arm(); }\n"
				"    s = s * 10 + x;\n"
				"  }\n"
				"  return to_string(s) + \":\" + to_string(a[0]) + to_string(a[1]) + to_string(a[2]) + to_string(a[3]);\n"
				"}\n"
				"walk();\n";
			auto stopped = [&program](which w) {
				auto e = make(w);
				auto& dbg = e->debugger();
				std::string stops;
				int count = 0;
				engine* raw = e.get();
				dbg.set_on_stopped([&](const jai::debug::stop_info& s) {
					stops += std::to_string(s.line) + ":";
					for (const auto& v : dbg.list_locals(0)) { if (v.name == "x" || v.name == "i") { stops += " " + v.name + "=" + v.value; } }
					if (count == 0) { dbg.set_variable("x", raw->make_value(9)); stops += " set x=" + dbg.get_variable("x").to_string(); }
					stops += ";";
					if (++count == 2) { dbg.set_enabled(false); } else { dbg.resume(); }
				});
				jai::debug::controller* d = &dbg;
				e->add_function("arm", [d, raw]() { d->set_breakpoints("<script>", {7}); d->set_enabled(true); raw->execute("0;"); });
				std::string result;
				try { result = e->execute(program).to_string(); } catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
				dbg.set_enabled(false);
				return result + " " + stops;
			};
			const std::string oracle = stopped(which::interp);
			check_eq(std::string("1934:1934 7: i=1 x=2 set x=9;7: i=2 x=3;"), oracle, "the interpreter stops twice, reads and writes x");
			check_eq(oracle, stopped(which::vm), "vm");
			check_eq(oracle, stopped(which::vm_reference), "vm-reference");
		});

		test("a_class_reference_over_an_untyped_array_is_judged_where_the_general_binding_judges_it", [this]() {
			// a class reference over an untyped array's element carries its declared type (judged at each use) and is admitted at its
			// binding, so a Dog& over a Cat raises the declaration's text; an auto& and an Animal& after it take every element
			all(R"JAI(class Animal { string say() { return "..."; } }
class Dog : Animal { string say() override { return "woof"; } }
class Cat : Animal { string say() override { return "meow"; } }
function zoo() -> string {
	var pets = [Dog(), Cat(), Dog()];
	string out = "";
	for (int i = 0; i < 3; i += 2) { Dog& d = pets[i]; out += d.say(); }
	for (int i = 0; i < 3; ++i) { auto& a = pets[i]; out += a.say(); }
	for (int i = 0; i < 3; ++i) { Animal& a = pets[i]; out += a.say(); }
	{ Dog& d = pets[2]; out += d.say(); }
	try { for (int i = 0; i < 3; ++i) { Dog& d = pets[i]; out += d.say(); } } catch (e) { out += "|" + e; }
	return out;
}
zoo();)JAI", "woofwoofwoofmeowwoofwoofmeowwoofwoofwoof|Cannot initialize 'd' (declared Dog&) with Cat", "slot reuse");
		});

		test("const_references_bind_the_element_and_converting_ones_a_temporary", [this]() {
			// a const T& over an element of T binds the element (a later store shows through it); over another kind it binds a temporary
			// made from the element, which a store to the element does not change and which dies with the reference each iteration
			all(R"JAI(string LOG = "";
class T { int v = 0; T(int a) { v = a; } ~T() { LOG += "~" + to_string(v); } }
function consts() -> string {
	array<int> ns = [1, 2, 3];
	array<T> ts = [T(1), T(2)];
	LOG = "";
	for (int i = 0; i < 3; ++i) { const int& n = ns[i]; ns[i] = n * 10; LOG += to_string(n) + ","; }
	for (int i = 0; i < 3; ++i) { const float& f = ns[i]; ns[i] = 0; LOG += to_string(f) + ","; }
	for (int i = 0; i < 2; ++i) { const T& t = ts[i]; ts[i].v += 5; LOG += to_string(t.v) + ","; }
	ns[0] = 4;
	ns[1] = 8;
	for (int i = 0; i < 2; ++i) { const T& t = ns[i]; LOG += "t" + to_string(t.v) + ","; }
	return LOG + "end";
}
consts();)JAI", "10,20,30,10.0,20.0,30.0,6,7,t4,~4t8,~8end", "const");
		});

		test("an_element_alias_is_a_builtin_receiver_as_the_loop_variable_is", [this]() {
			// an alias of a typed array's element holds the element's kind: its string methods and the text map gets and stores it keys take
			// the rows a by-reference loop variable over the same array takes, over a parameter and over a local
			const std::string program = R"JAI(int count(map<string, int>& tab, array<string>& src) {
	tab.clear();
	int best = 0;
	for (int i = 0; i < src.size(); ++i) {
		auto& s = src[i];
		int c = tab.get(s, 0) + 1;
		tab[s] = c;
		if (c > best) { best = c; }
	}
	return best;
}
function words() -> string {
	array<string> ws = ["a1", "bb", "a1", "c", "bb", "a1"];
	string out = "";
	for (int i = 0; i < ws.size(); ++i) { const string& w = ws[i]; out += to_string(w.size()) + to_string(w.find("1")) + (w.starts_with("b") ? "y" : "n") + ","; }
	map<string, int> tab = {};
	int best = 0;
	for (int k = 0; k < 50; ++k) { best = count(tab, ws); }
	return out + to_string(best) + ":" + to_string(tab.size()) + ":" + to_string(tab["a1"]);
}
words();)JAI";
			all(program, "21n,2-1y,21n,1-1n,2-1y,21n,3:3:3", "aliases as receivers");
		});

		test("a_typed_reference_is_its_builtins_receiver", [this]() {
			// array<T>&, const string& and map<K, V>& parameters call their builtins as by-value ones do; bound to a var's cell they work while
			// it holds the type, and once a callee stores another kind into it the next read raises the reference's text
			all(R"JAI(var held = [1, 2, 3];
function retype() { held = "text"; }
function sum(array<int>& a) -> int { int t = 0; for (int i = 0; i < a.size(); ++i) { t += a[i]; } a.push(t); return t; }
function sizes(const string& s, map<string, int>& m) -> string { m["k"] = s.size(); return to_string(s.size()) + to_string(s.find("x")) + to_string(m.size()) + (m.has("k") ? "y" : "n"); }
function walk(array<int>& a) -> string {
	string out = "";
	for (int i = 0; i < a.size(); ++i) { out += to_string(a[i]); if (i == 1) { retype(); } }
	return out;
}
function run() -> string {
	array<int> xs = [4, 5, 6];
	map<string, int> m = {};
	string out = to_string(sum(xs)) + "," + to_string(xs.size()) + "," + sizes("abxd", m) + ",";
	out += to_string(sum(held)) + ",";
	try { out += walk(held); } catch (e) { out += "|" + e; }
	string& local = out;
	return out + ";" + to_string(local.size());
}
run();)JAI", "15,4,421y,6,|Reference to an 'array<int>' now names a 'string';62", "typed reference receivers");
		});
	}
};

// A method call's receiver and a reference parameter's argument that name a container element are taken where they are evaluated: they
// follow the element while the later arguments run (growth, an insert or a removal before it) and the call raises, the callee not
// entered, once the element, entry or object is gone (transient_read_marker::takes_receiver, detail/arg_capture.hpp). Every case
// holds the interpreter, the vm (with and without proofs, with boxed elements, a cell binding declined), the vm-reference backend
// and the register form of both to one stated text.
class call_place_tests : public suite {
public:
	call_place_tests() : suite("Call Places") {}

	enum class which { interp, vm, vm_no_proofs, vm_boxed, vm_reference, vm_registers, vm_reference_registers };

	static std::shared_ptr<engine> make(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference || w == which::vm_reference_registers) { e->vm_reference_mode(true); }
		if (w == which::vm_registers || w == which::vm_reference_registers) { detail::engine_access::register_vm(*e, true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
		if (w == which::vm_boxed) { detail::engine_access::inline_elements(*e, false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(engine& e, const std::string& script) {
		try { return e.execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return run(*e, script);
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": the interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_no_proofs, script), label + ": vm without proofs");
		check_eq(expected, run(which::vm_boxed, script), label + ": vm, boxed elements");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
		check_eq(expected, run(which::vm_registers, script), label + ": register form");
		check_eq(expected, run(which::vm_reference_registers, script), label + ": vm-reference, register form");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 3u }) { check_eq(expected, run(which::vm, script, every), label + ": a binding declined every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_receiver_follows_its_element_in_inline_boxed_and_handle_arrays", [this]() {
			// every way an argument can restructure the receiver's array, over an inline class (P), a boxed one (Q: its string field) and handles:
			// an insert before or after, a removal before, of itself, a pop, a clear, a resize, growth past the buffer and a sort (its slot)
			all(R"JAI(class P { int v = 0; int take(int x) { return v * 100 + x; } void bump(int x) { v += x; } }
class Q { string n = "q"; int v = 0; int take(int x) { return v * 100 + x; } void bump(int x) { v += x; } }
array<P> A = [];
array<Q> B = [];
array<shared_ptr<P>> H = [];
function fill() {
	A = []; B = []; H = [];
	for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); Q q; q.v = i; B.push(q); H.push(new P()); H[i - 1].v = i; }
}
int a_ins0() { P p; p.v = 9; A.insert(0, p); return 7; }
int a_insl() { P p; p.v = 9; A.insert(A.size(), p); return 7; }
int a_rem0() { A.remove(0); return 7; }
int a_rem1() { A.remove(1); return 7; }
int a_pop() { A.pop(); return 7; }
int a_clr() { A.clear(); return 7; }
int a_rsz() { A.resize(1); return 7; }
int a_grow() { for (int i = 0; i < 100; ++i) { P p; p.v = 50; A.push(p); } return 7; }
int a_sort() { A.sort((const P& x, const P& y) => x.v > y.v); return 7; }
int b_ins0() { Q q; q.v = 9; B.insert(0, q); return 7; }
int b_insl() { Q q; q.v = 9; B.insert(B.size(), q); return 7; }
int b_rem0() { B.remove(0); return 7; }
int b_rem1() { B.remove(1); return 7; }
int b_pop() { B.pop(); return 7; }
int b_clr() { B.clear(); return 7; }
int b_rsz() { B.resize(1); return 7; }
int b_grow() { for (int i = 0; i < 100; ++i) { Q q; q.v = 50; B.push(q); } return 7; }
int b_sort() { B.sort((const Q& x, const Q& y) => x.v > y.v); return 7; }
int h_ins0() { shared_ptr<P> p = new P(); p.v = 9; H.insert(0, p); return 7; }
int h_insl() { shared_ptr<P> p = new P(); p.v = 9; H.insert(H.size(), p); return 7; }
int h_rem0() { H.remove(0); return 7; }
int h_rem1() { H.remove(1); return 7; }
int h_pop() { H.pop(); return 7; }
int h_clr() { H.clear(); return 7; }
int h_rsz() { H.resize(1); return 7; }
int h_grow() { for (int i = 0; i < 100; ++i) { shared_ptr<P> p = new P(); p.v = 50; H.push(p); } return 7; }
int h_sort() { H.sort((const shared_ptr<P>& x, const shared_ptr<P>& y) => x.v > y.v); return 7; }
function va() -> string { string s = ""; for (int i = 0; i < A.size() && i < 6; ++i) { s += to_string(A[i].v) + " "; } return s; }
function vb() -> string { string s = ""; for (int i = 0; i < B.size() && i < 6; ++i) { s += to_string(B[i].v) + " "; } return s; }
function vh() -> string { string s = ""; for (int i = 0; i < H.size() && i < 6; ++i) { s += to_string(H[i].v) + " "; } return s; }
function w(function f) -> string { fill(); string r = ""; try { r = to_string(f()); } catch (e) { r = "E:" + e; } return r + " | " + va() + "| " + vb() + "| " + vh(); }
function run() -> string {
	string o = "";
	o += "a ins0: " + w(() => A[1].take(a_ins0())) + "\n";
	o += "a insl: " + w(() => A[1].take(a_insl())) + "\n";
	o += "a rem0: " + w(() => A[1].take(a_rem0())) + "\n";
	o += "a rem1: " + w(() => A[1].take(a_rem1())) + "\n";
	o += "a pop3: " + w(() => A[3].take(a_pop())) + "\n";
	o += "a pop1: " + w(() => A[1].take(a_pop())) + "\n";
	o += "a clr:  " + w(() => A[1].take(a_clr())) + "\n";
	o += "a rsz2: " + w(() => A[2].take(a_rsz())) + "\n";
	o += "a rsz0: " + w(() => A[0].take(a_rsz())) + "\n";
	o += "a grow: " + w(() => A[1].take(a_grow())) + "\n";
	o += "a sort: " + w(() => A[1].take(a_sort())) + "\n";
	o += "a bump: " + w(() => { A[1].bump(a_ins0()); return 0; }) + "\n";
	o += "a bmp0: " + w(() => { A[1].bump(a_rem0()); return 0; }) + "\n";
	o += "b ins0: " + w(() => B[1].take(b_ins0())) + "\n";
	o += "b insl: " + w(() => B[1].take(b_insl())) + "\n";
	o += "b rem0: " + w(() => B[1].take(b_rem0())) + "\n";
	o += "b rem1: " + w(() => B[1].take(b_rem1())) + "\n";
	o += "b pop3: " + w(() => B[3].take(b_pop())) + "\n";
	o += "b pop1: " + w(() => B[1].take(b_pop())) + "\n";
	o += "b clr:  " + w(() => B[1].take(b_clr())) + "\n";
	o += "b rsz2: " + w(() => B[2].take(b_rsz())) + "\n";
	o += "b rsz0: " + w(() => B[0].take(b_rsz())) + "\n";
	o += "b grow: " + w(() => B[1].take(b_grow())) + "\n";
	o += "b sort: " + w(() => B[1].take(b_sort())) + "\n";
	o += "b bump: " + w(() => { B[1].bump(b_ins0()); return 0; }) + "\n";
	o += "b bmp0: " + w(() => { B[1].bump(b_rem0()); return 0; }) + "\n";
	o += "h ins0: " + w(() => H[1].take(h_ins0())) + "\n";
	o += "h insl: " + w(() => H[1].take(h_insl())) + "\n";
	o += "h rem0: " + w(() => H[1].take(h_rem0())) + "\n";
	o += "h rem1: " + w(() => H[1].take(h_rem1())) + "\n";
	o += "h pop3: " + w(() => H[3].take(h_pop())) + "\n";
	o += "h pop1: " + w(() => H[1].take(h_pop())) + "\n";
	o += "h clr:  " + w(() => H[1].take(h_clr())) + "\n";
	o += "h rsz2: " + w(() => H[2].take(h_rsz())) + "\n";
	o += "h rsz0: " + w(() => H[0].take(h_rsz())) + "\n";
	o += "h grow: " + w(() => H[1].take(h_grow())) + "\n";
	o += "h sort: " + w(() => H[1].take(h_sort())) + "\n";
	o += "h bump: " + w(() => { H[1].bump(h_ins0()); return 0; }) + "\n";
	o += "h bmp0: " + w(() => { H[1].bump(h_rem0()); return 0; }) + "\n";
	return o;
}
run();)JAI",
				"a ins0: 207 | 9 1 2 3 4 | 1 2 3 4 | 1 2 3 4 \n"
				"a insl: 207 | 1 2 3 4 9 | 1 2 3 4 | 1 2 3 4 \n"
				"a rem0: 207 | 2 3 4 | 1 2 3 4 | 1 2 3 4 \n"
				"a rem1: E:Reference to a removed array element | 1 3 4 | 1 2 3 4 | 1 2 3 4 \n"
				"a pop3: E:Reference to a removed array element | 1 2 3 | 1 2 3 4 | 1 2 3 4 \n"
				"a pop1: 207 | 1 2 3 | 1 2 3 4 | 1 2 3 4 \n"
				"a clr:  E:Reference to a removed array element | | 1 2 3 4 | 1 2 3 4 \n"
				"a rsz2: E:Reference to a removed array element | 1 | 1 2 3 4 | 1 2 3 4 \n"
				"a rsz0: 107 | 1 | 1 2 3 4 | 1 2 3 4 \n"
				"a grow: 207 | 1 2 3 4 50 50 | 1 2 3 4 | 1 2 3 4 \n"
				"a sort: 307 | 4 3 2 1 | 1 2 3 4 | 1 2 3 4 \n"
				"a bump: 0 | 9 1 9 3 4 | 1 2 3 4 | 1 2 3 4 \n"
				"a bmp0: 0 | 9 3 4 | 1 2 3 4 | 1 2 3 4 \n"
				"b ins0: 207 | 1 2 3 4 | 9 1 2 3 4 | 1 2 3 4 \n"
				"b insl: 207 | 1 2 3 4 | 1 2 3 4 9 | 1 2 3 4 \n"
				"b rem0: 207 | 1 2 3 4 | 2 3 4 | 1 2 3 4 \n"
				"b rem1: E:Reference to a removed array element | 1 2 3 4 | 1 3 4 | 1 2 3 4 \n"
				"b pop3: E:Reference to a removed array element | 1 2 3 4 | 1 2 3 | 1 2 3 4 \n"
				"b pop1: 207 | 1 2 3 4 | 1 2 3 | 1 2 3 4 \n"
				"b clr:  E:Reference to a removed array element | 1 2 3 4 | | 1 2 3 4 \n"
				"b rsz2: E:Reference to a removed array element | 1 2 3 4 | 1 | 1 2 3 4 \n"
				"b rsz0: 107 | 1 2 3 4 | 1 | 1 2 3 4 \n"
				"b grow: 207 | 1 2 3 4 | 1 2 3 4 50 50 | 1 2 3 4 \n"
				"b sort: 307 | 1 2 3 4 | 4 3 2 1 | 1 2 3 4 \n"
				"b bump: 0 | 1 2 3 4 | 9 1 9 3 4 | 1 2 3 4 \n"
				"b bmp0: 0 | 1 2 3 4 | 9 3 4 | 1 2 3 4 \n"
				"h ins0: 207 | 1 2 3 4 | 1 2 3 4 | 9 1 2 3 4 \n"
				"h insl: 207 | 1 2 3 4 | 1 2 3 4 | 1 2 3 4 9 \n"
				"h rem0: 207 | 1 2 3 4 | 1 2 3 4 | 2 3 4 \n"
				"h rem1: E:Reference to a removed array element | 1 2 3 4 | 1 2 3 4 | 1 3 4 \n"
				"h pop3: E:Reference to a removed array element | 1 2 3 4 | 1 2 3 4 | 1 2 3 \n"
				"h pop1: 207 | 1 2 3 4 | 1 2 3 4 | 1 2 3 \n"
				"h clr:  E:Reference to a removed array element | 1 2 3 4 | 1 2 3 4 | \n"
				"h rsz2: E:Reference to a removed array element | 1 2 3 4 | 1 2 3 4 | 1 \n"
				"h rsz0: 107 | 1 2 3 4 | 1 2 3 4 | 1 \n"
				"h grow: 207 | 1 2 3 4 | 1 2 3 4 | 1 2 3 4 50 50 \n"
				"h sort: 307 | 1 2 3 4 | 1 2 3 4 | 4 3 2 1 \n"
				"h bump: 0 | 1 2 3 4 | 1 2 3 4 | 9 1 9 3 4 \n"
				"h bmp0: 0 | 1 2 3 4 | 1 2 3 4 | 9 3 4 \n",
				"receivers over arrays");
		});


		test("a_receiver_in_a_local_a_field_a_parameter_and_ahead_of_several_arguments", [this]() {
			// the array a global, a local a lambda captures, a field by its bare name and through this, a reference parameter; two code-running
			// arguments, one in the middle, a lambda's call, a computed index, a receiver inside an argument; and an argument that runs nothing
			all(R"JAI(class P { int v = 0; int take(int x) { return v * 100 + x; } int take3(int x, int y, int z) { return v * 1000 + x * 100 + y * 10 + z; } }
array<P> G = [];
function make() -> array<P> { array<P> r = []; for (int i = 1; i <= 4; ++i) { P p; p.v = i; r.push(p); } return r; }
function nine() -> P { P p; p.v = 9; return p; }
int g_ins0() { G.insert(0, nine()); return 7; }
int g_pop() { G.pop(); return 7; }
class Bag {
	array<P> items = [];
	int shift() { items.insert(0, nine()); return 7; }
	int drop() { items.pop(); return 7; }
	int run_ins() { return items[1].take(shift()); }
	int run_this_ins() { return this.items[1].take(this.shift()); }
	int run_pop() { return items[3].take(drop()); }
}
function via_ref(array<P>& arr) -> int { return arr[1].take(g_ins0()); }
function via_ref_pop(array<P>& arr) -> int { return arr[3].take(g_pop()); }
function vals(const array<P>& a) -> string { string s = ""; for (int i = 0; i < a.size() && i < 6; ++i) { s += to_string(a[i].v) + " "; } return s; }
function w(function f) -> string { G = make(); string r = ""; try { r = to_string(f()); } catch (e) { r = "E:" + e; } return r; }
function run() -> string {
	string o = "";
	o += "global ins: " + w(() => G[1].take(g_ins0())) + " | " + vals(G) + "\n";
	o += "global pop: " + w(() => G[3].take(g_pop())) + " | " + vals(G) + "\n";
	o += "local ins:  " + w(() => { array<P> L = make(); auto ins = [&L]() { L.insert(0, nine()); return 7; }; int r = L[1].take(ins()); return to_string(r) + " | " + vals(L); }) + "\n";
	o += "local pop:  " + w(() => { array<P> L = make(); auto pop = [&L]() { L.pop(); return 7; }; int r = L[3].take(pop()); return to_string(r) + " | " + vals(L); }) + "\n";
	o += "field ins:  " + w(() => { Bag b; b.items = make(); int r = b.run_ins(); return to_string(r) + " | " + vals(b.items); }) + "\n";
	o += "this. ins:  " + w(() => { Bag b; b.items = make(); int r = b.run_this_ins(); return to_string(r) + " | " + vals(b.items); }) + "\n";
	o += "field pop:  " + w(() => { Bag b; b.items = make(); return b.run_pop(); }) + "\n";
	o += "outer field:" + w(() => { Bag b; b.items = make(); int r = b.items[1].take(b.shift()); return to_string(r) + " | " + vals(b.items); }) + "\n";
	o += "ref ins:    " + w(() => via_ref(G)) + " | " + vals(G) + "\n";
	o += "ref pop:    " + w(() => via_ref_pop(G)) + " | " + vals(G) + "\n";
	o += "two later:  " + w(() => G[1].take3(g_ins0(), g_ins0(), 5)) + " | " + vals(G) + "\n";
	o += "mid later:  " + w(() => G[1].take3(1, g_ins0(), 5)) + " | " + vals(G) + "\n";
	o += "lambda arg: " + w(() => { auto ins = () => { G.insert(0, nine()); return 7; }; return G[1].take(ins()); }) + " | " + vals(G) + "\n";
	o += "computed i: " + w(() => { int i = 0; return G[i + 1].take(g_ins0()); }) + " | " + vals(G) + "\n";
	o += "nested:     " + w(() => G[1].take(G[2].take(g_ins0()))) + " | " + vals(G) + "\n";
	o += "no code:    " + w(() => { int k = 3; return G[1].take(k + 4); }) + " | " + vals(G) + "\n";
	return o;
}
run();)JAI",
				"global ins: 207 | 9 1 2 3 4 \n"
				"global pop: E:Reference to a removed array element | 1 2 3 \n"
				"local ins:  207 | 9 1 2 3 4 \n"
				"local pop:  E:Reference to a removed array element\n"
				"field ins:  207 | 9 1 2 3 4 \n"
				"this. ins:  207 | 9 1 2 3 4 \n"
				"field pop:  E:Reference to a removed array element\n"
				"outer field:207 | 9 1 2 3 4 \n"
				"ref ins:    207 | 9 1 2 3 4 \n"
				"ref pop:    E:Reference to a removed array element | 1 2 3 \n"
				"two later:  2775 | 9 9 1 2 3 4 \n"
				"mid later:  2175 | 9 1 2 3 4 \n"
				"lambda arg: 207 | 9 1 2 3 4 \n"
				"computed i: 207 | 9 1 2 3 4 \n"
				"nested:     507 | 9 1 2 3 4 \n"
				"no code:    207 | 1 2 3 4 \n",
				"receiver homes");
		});


		test("a_reference_argument_binds_where_it_is_evaluated_for_every_callee", [this]() {
			// T&, const T&, auto& and var& parameters of a function, a constructor (by its name and through new), a method and a lambda; two
			// reference arguments; a map entry; a field of an element; a by-value parameter, a coroutine's and a builtin's take the value
			all(R"JAI(class P { int v = 0; }
array<P> A = [];
map<string, P> M = {};
string LOG = "";
function fill() { A = []; M = {}; LOG = ""; for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); M["k" + to_string(i)] = p; } }
function nine() -> P { P p; p.v = 9; return p; }
int ins0() { A.insert(0, nine()); return 7; }
int rem0() { A.remove(0); return 7; }
int rem1() { A.remove(1); return 7; }
int popl() { A.pop(); return 7; }
int mer() { M.erase("k2"); return 7; }
int mput() { M["k0"] = nine(); return 7; }
function vals() -> string { string s = ""; for (int i = 0; i < A.size() && i < 6; ++i) { s += to_string(A[i].v) + " "; } return s; }
function two(P& p, int x) -> int {
	LOG += "two;";
	p.v += 1000;
	return p.v + x;
}
function rd(const P& p, int x) -> int {
	LOG += "rd;";
	return p.v * 10 + x;
}
function any(auto& p, int x) -> int {
	LOG += "any;";
	return p.v * 10 + x;
}
function dyn(var& p, int x) -> int {
	LOG += "dyn;";
	return p.v * 10 + x;
}
function val(P p, int x) -> int {
	LOG += "val;";
	return p.v * 10 + x;
}
function three(P& a, P& b, int x) -> int {
	LOG += "three;";
	return a.v * 100 + b.v * 10 + x;
}
function fld(int& f, int x) -> int {
	LOG += "fld;";
	f += 30;
	return f + x;
}
class K { int got = 0; K(P& p, int x) { LOG += "K;"; p.v += 1000; got = p.v + x; } }
class R { int m(P& p, int x) { LOG += "m;"; p.v += 1000; return p.v + x; } }
coroutine int gen(P p, int x) { LOG += "gen;"; yield p.v + x; }
function w(function f) -> string { fill(); string r = ""; try { r = to_string(f()); } catch (e) { r = "E:" + e + "@" + to_string(e.line); } return r + " | " + LOG + " | " + vals(); }
function run() -> string {
	string o = "";
	int i = 1;
	o += "fn ins:      " + w(() => two(A[1], ins0())) + "\n";
	o += "fn rem0:     " + w(() => two(A[1], rem0())) + "\n";
	o += "fn pop:      " + w(() => two(A[3], popl())) + "\n";
	o += "fn rem1:     " + w(() => two(A[1], rem1())) + "\n";
	o += "fn computed: " + w(() => two(A[i], ins0())) + "\n";
	o += "fn cmp pop:  " + w(() => two(A[i + 2], popl())) + "\n";
	o += "const ins:   " + w(() => rd(A[1], ins0())) + "\n";
	o += "const pop:   " + w(() => rd(A[3], popl())) + "\n";
	o += "auto ins:    " + w(() => any(A[1], ins0())) + "\n";
	o += "auto pop:    " + w(() => any(A[3], popl())) + "\n";
	o += "var ins:     " + w(() => dyn(A[1], ins0())) + "\n";
	o += "var pop:     " + w(() => dyn(A[3], popl())) + "\n";
	o += "value ins:   " + w(() => val(A[1], ins0())) + "\n";
	o += "value pop:   " + w(() => val(A[3], popl())) + "\n";
	o += "two refs:    " + w(() => three(A[1], A[2], ins0())) + "\n";
	o += "two refs pop:" + w(() => three(A[1], A[3], popl())) + "\n";
	o += "map put:     " + w(() => two(M["k2"], mput())) + "\n";
	o += "map erase:   " + w(() => two(M["k2"], mer())) + "\n";
	o += "field ins:   " + w(() => fld(A[1].v, ins0())) + "\n";
	o += "field rem1:  " + w(() => fld(A[1].v, rem1())) + "\n";
	o += "ctor ins:    " + w(() => { K k = K(A[1], ins0()); return k.got; }) + "\n";
	o += "ctor pop:    " + w(() => { K k = K(A[3], popl()); return k.got; }) + "\n";
	o += "new ins:     " + w(() => { shared_ptr<K> k = new K(A[1], ins0()); return k.got; }) + "\n";
	o += "new pop:     " + w(() => { shared_ptr<K> k = new K(A[3], popl()); return k.got; }) + "\n";
	o += "method ins:  " + w(() => { R r; return r.m(A[1], ins0()); }) + "\n";
	o += "method pop:  " + w(() => { R r; return r.m(A[3], popl()); }) + "\n";
	o += "lambda ins:  " + w(() => { auto f = (P& p, int x) => { LOG += "lam;"; p.v += 1000; return p.v + x; }; return f(A[1], ins0()); }) + "\n";
	o += "lambda pop:  " + w(() => { auto f = (P& p, int x) => { LOG += "lam;"; p.v += 1000; return p.v + x; }; return f(A[3], popl()); }) + "\n";
	o += "coro ins:    " + w(() => { auto c = gen(A[1], ins0()); return c.next(); }) + "\n";
	o += "coro pop:    " + w(() => { auto c = gen(A[3], popl()); return c.next(); }) + "\n";
	o += "builtin:     " + w(() => { array<int> ns = [0, 0, 0, 0, 0]; ns.insert(A[1].v, ins0()); return ns[2] * 10 + ns.size(); }) + "\n";
	return o;
}
run();)JAI",
				"fn ins:      1009 | two; | 9 1 1002 3 4 \n"
				"fn rem0:     1009 | two; | 1002 3 4 \n"
				"fn pop:      E:Reference to a removed array element@53 |  | 1 2 3 \n"
				"fn rem1:     E:Reference to a removed array element@54 |  | 1 3 4 \n"
				"fn computed: 1009 | two; | 9 1 1002 3 4 \n"
				"fn cmp pop:  E:Reference to a removed array element@56 |  | 1 2 3 \n"
				"const ins:   27 | rd; | 9 1 2 3 4 \n"
				"const pop:   E:Reference to a removed array element@58 |  | 1 2 3 \n"
				"auto ins:    27 | any; | 9 1 2 3 4 \n"
				"auto pop:    E:Reference to a removed array element@60 |  | 1 2 3 \n"
				"var ins:     27 | dyn; | 9 1 2 3 4 \n"
				"var pop:     E:Reference to a removed array element@62 |  | 1 2 3 \n"
				"value ins:   27 | val; | 9 1 2 3 4 \n"
				"value pop:   47 | val; | 1 2 3 \n"
				"two refs:    237 | three; | 9 1 2 3 4 \n"
				"two refs pop:E:Reference to a removed array element@66 |  | 1 2 3 \n"
				"map put:     1009 | two; | 1 2 3 4 \n"
				"map erase:   E:Reference to a removed map entry@68 |  | 1 2 3 4 \n"
				"field ins:   39 | fld; | 9 1 32 3 4 \n"
				"field rem1:  E:Reference to a removed array element@70 |  | 1 3 4 \n"
				"ctor ins:    1009 | K; | 9 1 1002 3 4 \n"
				"ctor pop:    E:Reference to a removed array element@72 |  | 1 2 3 \n"
				"new ins:     1009 | K; | 9 1 1002 3 4 \n"
				"new pop:     E:Reference to a removed array element@74 |  | 1 2 3 \n"
				"method ins:  1009 | m; | 9 1 1002 3 4 \n"
				"method pop:  E:Reference to a removed array element@76 |  | 1 2 3 \n"
				"lambda ins:  1009 | lam; | 9 1 1002 3 4 \n"
				"lambda pop:  E:Reference to a removed array element@78 |  | 1 2 3 \n"
				"coro ins:    9 | gen; | 9 1 2 3 4 \n"
				"coro pop:    11 | gen; | 1 2 3 \n"
				"builtin:     76 |  | 9 1 2 3 4 \n",
				"reference arguments");
		});


		test("a_field_of_an_element_a_row_a_string_and_a_map_entry_as_receivers", [this]() {
			// a receiver that is a field of an element (a value, an array, a handle, a string a mutator writes), reached through a handle
			// element, a row of an array of arrays, a string element and a map entry: each follows what it names, and raises at the call once it is gone
			all(R"JAI(string LOG = "";
class Inner { int w = 0; int get(int x) { return w * 10 + x; } void add(int x) { w += x; } }
class O { Inner inner; int v = 0; array<int> items = []; string name = "n"; shared_ptr<Inner> link = null; }
class P { int v = 0; int take(int x) { return v * 100 + x; } }
array<O> C = [];
array<shared_ptr<O>> HC = [];
array<array<int>> R = [];
array<string> S = [];
map<string, P> M = {};
map<string, array<int>> MR = {};
function fresh(int i) -> O { O o; o.v = i; o.inner.w = i; o.items = [i]; o.name = "n" + to_string(i); o.link = new Inner(); o.link.w = i * 10; return o; }
function fill() {
	C = []; HC = []; R = [[1], [2, 2], [3, 3, 3]]; S = ["a", "bb", "ccc"]; M = {}; MR = {};
	for (int i = 1; i <= 3; ++i) { C.push(fresh(i)); HC.push(new O()); HC[i - 1].v = i; HC[i - 1].inner.w = i; P p; p.v = i; M["k" + to_string(i)] = p; MR["k" + to_string(i)] = [i]; }
	LOG = "";
}
int c_ins0() { C.insert(0, fresh(9)); return 7; }
int c_rem1() { C.remove(1); LOG += "removed;"; return 7; }
int hc_ins0() { shared_ptr<O> o = new O(); o.v = 9; o.inner.w = 9; HC.insert(0, o); return 7; }
int hc_rem1() { HC.remove(1); LOG += "removed;"; return 7; }
int r_ins0() { R.insert(0, [9, 9, 9, 9]); return 7; }
int r_pop() { R.pop(); return 7; }
int s_ins0() { S.insert(0, "zzzz"); return 7; }
int s_pop() { S.pop(); return 7; }
int m_put() { P p; p.v = 9; M["k0"] = p; return 7; }
int m_erase() { M.erase("k2"); return 7; }
int m_clear() { M.clear(); return 7; }
int mr_put() { MR["k0"] = [9, 9]; return 7; }
int mr_erase() { MR.erase("k2"); return 7; }
function rows() -> string { string s = ""; for (int i = 0; i < R.size(); ++i) { s += to_string(R[i].size()); } return s; }
function strs() -> string { string s = ""; for (int i = 0; i < S.size(); ++i) { s += S[i] + ","; } return s; }
function w(function f) -> string { fill(); string r = ""; try { r = to_string(f()); } catch (e) { r = "E:" + e + "@" + to_string(e.line); } return r + " | " + LOG; }
function run() -> string {
	string o = "";
	o += "inner ins:   " + w(() => C[1].inner.get(c_ins0())) + "\n";
	o += "inner rem:   " + w(() => C[1].inner.get(c_rem1())) + "\n";
	o += "inner add:   " + w(() => { C[1].inner.add(c_ins0()); return C[2].inner.w; }) + "\n";
	o += "items ins:   " + w(() => { C[1].items.push(c_ins0()); return C[2].items.size() * 10 + C[1].items.size(); }) + "\n";
	o += "items rem:   " + w(() => { C[1].items.push(c_rem1()); return C[1].items.size(); }) + "\n";
	o += "link ins:    " + w(() => C[1].link.get(c_ins0())) + "\n";
	o += "link rem:    " + w(() => C[1].link.get(c_rem1())) + "\n";
	o += "name ins:    " + w(() => { C[1].name.append(to_string(c_ins0())); return C[2].name + C[1].name; }) + "\n";
	o += "name rem:    " + w(() => { C[1].name.append(to_string(c_rem1())); return C[1].name; }) + "\n";
	o += "h inner ins: " + w(() => HC[1].inner.get(hc_ins0())) + "\n";
	o += "h inner rem: " + w(() => HC[1].inner.get(hc_rem1())) + "\n";
	o += "row push:    " + w(() => { R[1].push(r_ins0()); return rows(); }) + "\n";
	o += "row pop:     " + w(() => { R[2].push(r_pop()); return rows(); }) + "\n";
	o += "row size:    " + w(() => R[1].size() * 10 + r_ins0()) + "\n";
	o += "str append:  " + w(() => { S[1].append(to_string(s_ins0())); return strs(); }) + "\n";
	o += "str pop:     " + w(() => { S[2].append(to_string(s_pop())); return strs(); }) + "\n";
	o += "str find:    " + w(() => S[1].find(to_string(s_ins0()).substr(1) + "b")) + "\n";
	o += "map put:     " + w(() => M["k2"].take(m_put())) + "\n";
	o += "map erase:   " + w(() => M["k2"].take(m_erase())) + "\n";
	o += "map clear:   " + w(() => M["k2"].take(m_clear())) + "\n";
	o += "map row put: " + w(() => { MR["k2"].push(mr_put()); return MR["k2"].size(); }) + "\n";
	o += "map row del: " + w(() => { MR["k2"].push(mr_erase()); return MR.size(); }) + "\n";
	return o;
}
run();)JAI",
				"inner ins:   27 | \n"
				"inner rem:   E:Reference to a removed array element@36 | removed;\n"
				"inner add:   9 | \n"
				"items ins:   21 | \n"
				"items rem:   E:Reference to a removed array element@39 | removed;\n"
				"link ins:    207 | \n"
				"link rem:    E:Reference to a removed array element@41 | removed;\n"
				"name ins:    n27n1 | \n"
				"name rem:    E:Reference to a removed array element@43 | removed;\n"
				"h inner ins: 27 | \n"
				"h inner rem: E:Reference to a destroyed object@45 | removed;\n"
				"row push:    4133 | \n"
				"row pop:     E:Reference to a removed array element@47 | \n"
				"row size:    27 | \n"
				"str append:  zzzz,a,bb7,ccc, | \n"
				"str pop:     E:Reference to a removed array element@50 | \n"
				"str find:    0 | \n"
				"map put:     207 | \n"
				"map erase:   E:Reference to a removed map entry@53 | \n"
				"map clear:   E:Reference to a removed map entry@54 | \n"
				"map row put: 2 | \n"
				"map row del: E:Reference to a removed map entry@56 | \n",
				"parts and builtin receivers");
		});


		test("what_a_taken_reference_named_dies_where_it_is_removed_and_a_yield_keeps_the_receiver", [this]() {
			// a view owns nothing: the receiver's object dies inside the argument that removes it (an argument's dies when its call raises),
			// and a receiver taken ahead of a yield in its argument is the same element after the resume
			all(R"JAI(string LOG = "";
class P { int v = 0; int take(int x) { return v * 100 + x; } ~P() { LOG += "~" + to_string(v) + ";"; } }
class Q { string n = "q"; int v = 0; int take(int x) { return v * 100 + x; } ~Q() { LOG += "~" + to_string(v) + ";"; } }
array<shared_ptr<P>> H = [];
array<Q> B = [];
function fill() { H = []; B = []; for (int i = 1; i <= 3; ++i) { H.push(new P()); H[i - 1].v = i; Q q; q.v = i; B.push(q); } LOG = ""; }
int h_rem1() { LOG += "rem("; H.remove(1); LOG += ")"; return 7; }
int h_ins0() { LOG += "ins("; shared_ptr<P> p = new P(); p.v = 9; H.insert(0, p); LOG += ")"; return 7; }
int b_rem1() { LOG += "rem("; B.remove(1); LOG += ")"; return 7; }
int two(P& p, int x) { LOG += "two;"; return p.v + x; }
int twoq(Q& q, int x) { LOG += "twoq;"; return q.v + x; }
int pick(var v) { return h_ins0(); }
coroutine int co() { int r = H[1].take(pick(yield 1)); yield r; }
function w(function f) -> string { fill(); string r = ""; try { r = to_string(f()); } catch (e) { r = "E:" + e + "@" + to_string(e.line); } return r + " | " + LOG; }
function run() -> string {
	string o = "";
	o += "handle receiver dies in the argument: " + w(() => H[1].take(h_rem1())) + "\n";
	o += "value receiver dies in the argument:  " + w(() => B[1].take(b_rem1())) + "\n";
	o += "handle argument dies in the argument: " + w(() => two(H[1], h_rem1())) + "\n";
	o += "value argument dies in the argument:  " + w(() => twoq(B[1], b_rem1())) + "\n";
	o += "a yield in the argument:              " + w(() => { auto c = co(); int a = c.next(); shared_ptr<P> p = new P(); p.v = 8; H.insert(0, p); int b = c.next(); return a * 10000 + b; }) + "\n";
	return o;
}
run();)JAI",
				"handle receiver dies in the argument: E:Reference to a removed array element@17 | rem(~2;)\n"
				"value receiver dies in the argument:  E:Reference to a removed array element@18 | rem(~2;)\n"
				"handle argument dies in the argument: E:Reference to a removed array element@19 | rem()~2;\n"
				"value argument dies in the argument:  E:Reference to a removed array element@20 | rem()~2;\n"
				"a yield in the argument:              10207 | ins()\n",
				"lifetimes");
		});


		test("a_reference_variable_that_names_nothing_raises_at_the_call", [this]() {
			// a reference whose element, entry or object went before the call, or goes in a later argument: the call raises at its own line and
			// the callee does not run, grafted (small) or called (big), typed, auto& or var&, a parameter passed on, a loop variable
			all(R"JAI(class P { int v = 0; }
array<P> B = [];
map<string, P> M = {};
shared_ptr<P> h = null;
string LOG = "";
function small(P& p) -> int { LOG += "small;"; return 5; }
function big(P& p) -> string { LOG += "big;"; return "b"; }
function anyp(auto& p) -> string { LOG += "anyp;"; return "a"; }
function dynp(var& p) -> string { LOG += "dynp;"; return "d"; }
function byval(P p) -> int { LOG += "byval;"; return p.v; }
function smalli(int& n) -> int { LOG += "smalli;"; return 5; }
function small2(P& p, int x) -> int { LOG += "small2;"; return x; }
function big2(P& p, int x) -> string { LOG += "big2;"; return "b"; }
function any2(auto& p, int x) -> string { LOG += "any2;"; return "a"; }
function val2(P p, int x) -> int { LOG += "val2;"; return p.v + x; }
function pop_b() -> int { B.pop(); return 7; }
function fill() { B = []; M = {}; for (int i = 1; i <= 3; ++i) { P p; p.v = i; B.push(p); } P z; z.v = 4; M["a"] = z; h = new P(); h.v = 8; LOG = ""; }
function element() -> string {
	fill();
	P& q = B[2];
	B.pop();
	string r = "";
	try { r += to_string(small(q)); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	try { r += big(q); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	try { r += anyp(q); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	try { r += dynp(q); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	try { r += to_string(byval(q)); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	return r + " | " + LOG;
}
function entry() -> string {
	fill();
	P& q = M["a"];
	M.erase("a");
	string r = "";
	try { r += to_string(small(q)); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	try { r += anyp(q); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	return r + " | " + LOG;
}
function field() -> string {
	fill();
	int& n = B[2].v;
	B.pop();
	string r = "";
	try { r += to_string(smalli(n)); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	return r + " | " + LOG;
}
function object() -> string {
	fill();
	P& q = h;
	int& n = h.v;
	h = null;
	string r = "";
	try { r += to_string(small(q)); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	try { r += to_string(smalli(n)); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	return r + " | " + LOG;
}
function pass_on(P& p) -> string {
	B.pop();
	string r = "";
	try { r += to_string(small(p)); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	try { r += big(p); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	try { r += anyp(p); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	return r;
}
function parameter() -> string {
	fill();
	return pass_on(B[2]) + " | " + LOG;
}
function later() -> string {
	string r = "";
	fill();
	P& a = B[2];
	try { r += to_string(small2(a, pop_b())); } catch (e) { r += "E" + to_string(e.line) + ":" + e + ";"; }
	fill();
	P& b = B[2];
	try { r += big2(b, pop_b()); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	fill();
	P& c = B[2];
	try { r += any2(c, pop_b()); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	fill();
	P& d = B[2];
	try { r += to_string(val2(d, pop_b())); } catch (e) { r += "E" + to_string(e.line) + ";"; }
	return r + " | " + LOG;
}
function loop() -> string {
	fill();
	string r = "";
	for (auto& e : B) {
		if (e.v == 2) { B.clear(); }
		try { r += to_string(small(e)); } catch (x) { r += "E" + to_string(x.line) + ";"; }
		if (B.empty()) { break; }
	}
	return r + " | " + LOG;
}
function run() -> string {
	return element() + "\n" + entry() + "\n" + field() + "\n" + object() + "\n" + parameter() + "\n" + later() + "\n" + loop() + "\n";
}
run();)JAI",
				"E23:Reference to a removed array element;E24;E25;E26;E27; | \n"
				"E35:Reference to a removed map entry;E36; | \n"
				"E44:Reference to a removed array element; | \n"
				"E53:Reference to a destroyed object;E54:Reference to a destroyed object; | \n"
				"E60;E61;E62; | \n"
				"E73:Reference to a removed array element;E76;E79;10 | val2;\n"
				"5E90; | small;\n",
				"dead reference variables");
		});


		test("the_probes_of_the_ruling", [this]() {
			// the four probe programs the rule was stated over
			all(R"JAI(class P {
	int v = 0;
	int take(int x) { return v * 100 + x; }
	void bump(int x) { v += x; }
}
array<P> A = [];
function fill() { A = []; for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); } }
int ins0() { P p; p.v = 9; A.insert(0, p); return 7; }
int rem0() { A.remove(0); return 7; }
int popl() { A.pop(); return 7; }
int clr() { A.clear(); return 7; }
int grow() { for (int i = 0; i < 100; ++i) { P p; p.v = 50; A.push(p); } return 7; }
int rsz() { A.resize(1); return 7; }
function vals() -> string { string s = ""; for (int i = 0; i < A.size() && i < 6; ++i) { s += to_string(A[i].v) + " "; } return s; }
function t1() -> string { fill(); string r = ""; try { r = to_string(A[1].take(ins0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t2() -> string { fill(); string r = ""; try { r = to_string(A[1].take(rem0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t3() -> string { fill(); string r = ""; try { r = to_string(A[3].take(popl())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t4() -> string { fill(); string r = ""; try { r = to_string(A[1].take(clr())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t5() -> string { fill(); string r = ""; try { r = to_string(A[1].take(grow())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t6() -> string { fill(); string r = ""; try { r = to_string(A[2].take(rsz())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t7() -> string { fill(); string r = ""; try { A[1].bump(ins0()); r = "ok"; } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t8() -> string { fill(); string r = ""; try { A[1].bump(rem0()); r = "ok"; } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function t9() -> string { fill(); string r = ""; try { A[3].bump(popl()); r = "ok"; } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function run() -> string {
	string out = "";
	for (int k = 0; k < 3; ++k) {
		out = t1() + "\n" + t2() + "\n" + t3() + "\n" + t4() + "\n" + t5() + "\n" + t6() + "\n" + t7() + "\n" + t8() + "\n" + t9() + "\n";
	}
	return out;
}
run();)JAI",
				"207 | 9 1 2 3 4 \n"
				"207 | 2 3 4 \n"
				"E:Reference to a removed array element | 1 2 3 \n"
				"E:Reference to a removed array element | \n"
				"207 | 1 2 3 4 50 50 \n"
				"E:Reference to a removed array element | 1 \n"
				"ok | 9 1 9 3 4 \n"
				"ok | 9 3 4 \n"
				"E:Reference to a removed array element | 1 2 3 \n",
				"recv");
			all(R"JAI(class P { int v = 0; int take(int x) { return v * 100 + x; } void bump(int x) { v += x; } }
array<P> A = [];
array<shared_ptr<P>> H = [];
map<string, P> M = {};
array<string> S = [];
array<array<int>> R = [];
function fill() {
	A = []; H = []; M = {}; S = ["a", "bb", "ccc"]; R = [[1], [2, 2], [3, 3, 3]];
	for (int i = 1; i <= 3; ++i) { P p; p.v = i; A.push(p); H.push(new P()); H[i - 1].v = i; M["k" + to_string(i)] = p; }
}
int hins() { H.insert(0, new P()); return 7; }
int hpop() { H.pop(); return 7; }
int mer() { M.erase("k2"); return 7; }
int sins() { S.insert(0, "zzzz"); return 7; }
int rins() { R.insert(0, [9, 9, 9, 9]); return 7; }
int rpop() { R.pop(); return 7; }
int ains() { P p; p.v = 9; A.insert(0, p); return 7; }
function w(function f) -> string { fill(); try { return to_string(f()); } catch (e) { return "E:" + e; } }
function run() -> string {
	string o = "";
	o += "handle insert: " + w(() => H[1].take(hins())) + "\n";
	o += "handle pop:    " + w(() => H[2].take(hpop())) + "\n";
	o += "map erase:     " + w(() => M["k2"].take(mer())) + "\n";
	o += "string insert: " + w(() => S[1].size() + sins()) + "\n";
	o += "row insert:    " + w(() => R[1].size() * 10 + rins()) + "\n";
	o += "row push:      " + w(() => { R[1].push(rins()); return R[1].size() * 10 + R[2].size(); }) + "\n";
	o += "row pop:       " + w(() => { R[2].push(rpop()); return R.size(); }) + "\n";
	o += "value insert:  " + w(() => A[1].take(ains())) + "\n";
	o += "field of elem: " + w(() => { A[1].v += ains(); return A[0].v * 10000 + A[1].v * 100 + A[2].v; }) + "\n";
	o += "elem assign:   " + w(() => { A[1].v = ains(); return A[0].v * 10000 + A[1].v * 100 + A[2].v; }) + "\n";
	o += "index assign:  " + w(() => { R[1][0] = rins(); return R[1][0] * 100 + R[2][0]; }) + "\n";
	return o;
}
run();)JAI",
				"handle insert: 207\n"
				"handle pop:    E:Reference to a removed array element\n"
				"map erase:     E:Reference to a removed map entry\n"
				"string insert: 9\n"
				"row insert:    27\n"
				"row push:      13\n"
				"row pop:       E:Reference to a removed array element\n"
				"value insert:  207\n"
				"field of elem: 90802\n"
				"elem assign:   90702\n"
				"index assign:  702\n",
				"recv2");
			all(R"JAI(class P { int v = 0; }
array<P> A = [];
function fill() { A = []; for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); } }
int ins0() { P p; p.v = 9; A.insert(0, p); return 7; }
int rem0() { A.remove(0); return 7; }
int popl() { A.pop(); return 7; }
int rem1() { A.remove(1); return 7; }
function vals() -> string { string s = ""; for (int i = 0; i < A.size() && i < 6; ++i) { s += to_string(A[i].v) + " "; } return s; }
int two(P& p, int x) { p.v += 1000; return p.v + x; }
int rd(const P& p, int x) { return p.v * 10 + x; }
int inner(P& p) { ins0(); p.v += 500; rem0(); rem0(); p.v += 500; return p.v; }
int gone(P& p) { rem1(); return p.v; }
int fld(int& f, int x) { f += 30; return f + x; }
function u1() -> string { fill(); string r = ""; try { r = to_string(two(A[1], ins0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u2() -> string { fill(); string r = ""; try { r = to_string(two(A[1], rem0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u3() -> string { fill(); string r = ""; try { r = to_string(two(A[3], popl())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u4() -> string { fill(); string r = ""; try { r = to_string(rd(A[1], ins0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u5() -> string { fill(); string r = ""; try { r = to_string(inner(A[2])); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u6() -> string { fill(); string r = ""; try { r = to_string(gone(A[1])); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u7() -> string { fill(); string r = ""; try { r = to_string(fld(A[1].v, ins0())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u8() -> string { fill(); string r = ""; try { r = to_string(fld(A[1].v, rem1())); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function u9() -> string { fill(); string r = ""; try { r = to_string(A[1].v + ins0() + A[1].v); } catch (e) { r = "E:" + e; } return r + " | " + vals(); }
function run() -> string {
	string out = "";
	for (int k = 0; k < 3; ++k) {
		out = u1() + "\n" + u2() + "\n" + u3() + "\n" + u4() + "\n" + u5() + "\n" + u6() + "\n" + u7() + "\n" + u8() + "\n" + u9() + "\n";
	}
	return out;
}
run();)JAI",
				"1009 | 9 1 1002 3 4 \n"
				"1009 | 1002 3 4 \n"
				"E:Reference to a removed array element | 1 2 3 \n"
				"27 | 9 1 2 3 4 \n"
				"1003 | 2 1003 4 \n"
				"E:Reference to a removed array element | 1 3 4 \n"
				"39 | 9 1 32 3 4 \n"
				"E:Reference to a removed array element | 1 3 4 \n"
				"10 | 9 1 2 3 4 \n",
				"arg");
			all(R"JAI(class P { int v = 0; }
array<P> B = [];
string LOG = "";
function use(P& p) -> int { LOG += "in use;"; return p.v; }
function keep(P& p) -> int { LOG += "in keep;"; return 5; }
function go() -> string {
	for (int i = 1; i <= 3; ++i) { P p; p.v = i; B.push(p); }
	P& q = B[2];
	B.pop();
	string r = "";
	try { r += to_string(use(q)); } catch (e) { r += "E1:" + e + "@" + to_string(e.line); }
	try { r += " " + to_string(keep(q)); } catch (e) { r += " E2:" + e + "@" + to_string(e.line); }
	return r + " | " + LOG;
}
go();)JAI",
				"E1:Reference to a removed array element@11 E2:Reference to a removed array element@12 | ",
				"deadarg");
		});

		test("a_host_function_as_the_later_argument", [this]() {
			// the argument that moves the array is a host function, which the capture stamp takes for code that may run anything
			const std::string program = R"JAI(class P { int v = 0; int take(int x) { return v * 100 + x; } }
array<P> A = [];
function fill() { A = []; for (int i = 1; i <= 4; ++i) { P p; p.v = i; A.push(p); } }
function shift() { P p; p.v = 9; A.insert(0, p); }
function drop() { A.pop(); }
int two(P& p, int x) { p.v += 1000; return p.v + x; }
function vals() -> string { string s = ""; for (int i = 0; i < A.size(); ++i) { s += to_string(A[i].v) + " "; } return s; }
function run() -> string {
	string o = "";
	fill(); o += to_string(A[1].take(host_shift())) + " | " + vals() + "\n";
	fill(); try { o += to_string(A[3].take(host_drop())); } catch (e) { o += "E:" + e + "@" + to_string(e.line); } o += " | " + vals() + "\n";
	fill(); o += to_string(two(A[1], host_shift())) + " | " + vals() + "\n";
	fill(); try { o += to_string(two(A[3], host_drop())); } catch (e) { o += "E:" + e + "@" + to_string(e.line); } o += " | " + vals() + "\n";
	return o;
}
run();)JAI";
			const std::string expected =
				"207 | 9 1 2 3 4 \n"
				"E:Reference to a removed array element@11 | 1 2 3 \n"
				"1009 | 9 1 1002 3 4 \n"
				"E:Reference to a removed array element@13 | 1 2 3 \n";
			for (which w : { which::interp, which::vm, which::vm_no_proofs, which::vm_boxed, which::vm_reference, which::vm_registers, which::vm_reference_registers }) {
				auto e = make(w);
				engine* raw = e.get();
				e->add_function("host_shift", [raw]() -> script_int { raw->execute("shift();"); return 7; });
				e->add_function("host_drop", [raw]() -> script_int { raw->execute("drop();"); return 7; });
				check_eq(expected, run(*e, program), "mode " + std::to_string(static_cast<int>(w)));
			}
		});

		test("a_call_whose_arguments_run_nothing_keeps_the_plain_read", [this]() {
			// the decision is the compiler's: a receiver ahead of arguments that run no code is read as ever (no capture), one ahead of a
			// call is captured; a reference argument's capture carries its place only ahead of a later argument that may run code
			auto listing_of = [](const std::string& program) {
				auto e = make(which::vm);
				std::string listing;
				e->disassembly_sink([&listing](const std::string& a_listing, const std::string&) { listing += a_listing; });
				e->execute(program);
				return listing;
			};
			const std::string classes = "class P { int v = 0; int take(int x) { return v * 100 + x; } }\narray<P> A = [P(), P()];\nint seven() { return 7; }\nint two(P& p, int x) { return p.v + x; }\n";
			const std::string plain = listing_of(classes + "function f(int k) -> int { return A[1].take(k + 4) + A[0].take(3) + two(A[1], k * 2); }\nf(1);");
			check(plain.find("== f (") != std::string::npos && plain.find("CAPTURE_ARG") == std::string::npos, "no capture where no argument runs code: " + plain);
			const std::string taken = listing_of(classes + "function g() -> int { return A[1].take(seven()); }\ng();");
			check(taken.find("== g (") != std::string::npos && taken.find("CAPTURE_ARG") != std::string::npos, "the receiver is captured ahead of a call: " + taken);
		});

		test("a_dead_reference_argument_raises_at_the_call_whatever_the_parameters_type", [this]() {
			// a later argument drops the object a field argument belongs to, for each kind of reference parameter: none enters its callee (LOG)
			all(R"JAI(string NOTES = ""; class N { int x = 1; string s = "s"; shared_ptr<N> left; array<int> xs = [1, 2]; N() { } }
int kill(shared_ptr<N>& o) { o = null; return 1; }
string LOG = "";
string h(shared_ptr<N>& f, int k) { LOG += "in "; try { f = new N(); return "stored"; } catch (e) { return `inner ${e}`; } }
string hc(const shared_ptr<N>& f, int k) { LOG += "in "; try { return f == null ? "null" : "live"; } catch (e) { return `inner ${e}`; } }
string i(int& f, int k) { LOG += "in "; try { f += 1; return "stored"; } catch (e) { return `inner ${e}`; } }
string st(string& f, int k) { LOG += "in "; try { f += "z"; return "stored"; } catch (e) { return `inner ${e}`; } }
string ar(array<int>& f, int k) { LOG += "in "; try { f.push(1); return "stored"; } catch (e) { return `inner ${e}`; } }
string au(auto& f, int k) { LOG += "in "; try { return to_string(f); } catch (e) { return `inner ${e}`; } }
string va(var& f, int k) { LOG += "in "; try { return to_string(f); } catch (e) { return `inner ${e}`; } }
string ob(N& f, int k) { LOG += "in "; try { return to_string(f.x); } catch (e) { return `inner ${e}`; } }
string w(function f) { LOG = ""; string r; try { r = to_string(f()); } catch (e) { r = `call ${e} @${e.line}`; } return `${r} | ${LOG}`; }
shared_ptr<N> mk() { shared_ptr<N> a = new N(); a.left = new N(); return a; }
NOTES += "handle  " + w(() => { shared_ptr<N> a = mk(); return h(a.left, kill(a)); }) + "\n";
NOTES += "chandle " + w(() => { shared_ptr<N> a = mk(); return hc(a.left, kill(a)); }) + "\n";
NOTES += "int     " + w(() => { shared_ptr<N> a = mk(); return i(a.x, kill(a)); }) + "\n";
NOTES += "string  " + w(() => { shared_ptr<N> a = mk(); return st(a.s, kill(a)); }) + "\n";
NOTES += "array   " + w(() => { shared_ptr<N> a = mk(); return ar(a.xs, kill(a)); }) + "\n";
NOTES += "auto    " + w(() => { shared_ptr<N> a = mk(); return au(a.x, kill(a)); }) + "\n";
NOTES += "var     " + w(() => { shared_ptr<N> a = mk(); return va(a.x, kill(a)); }) + "\n";
NOTES += "object  " + w(() => { shared_ptr<N> a = mk(); return ob(a, kill(a)); }) + "\n";
NOTES += "object l" + w(() => { shared_ptr<N> a = mk(); return ob(a.left, kill(a)); }) + "\n";
NOTES += "elem of " + w(() => { shared_ptr<N> a = mk(); return i(a.xs[0], kill(a)); }) + "\n";
NOTES += "refvar h" + w(() => { shared_ptr<N> a = mk(); auto& r = a.left; kill(a); return h(r, 1); }) + "\n";
NOTES += "refvar i" + w(() => { shared_ptr<N> a = mk(); int& r = a.x; kill(a); return i(r, 1); }) + "\n";
string fn() { shared_ptr<N> a = mk(); return h(a.left, kill(a)); }
string fi() { shared_ptr<N> a = mk(); return i(a.x, kill(a)); }
for (int k = 0; k < 2; ++k) { NOTES += "fn " + w(() => fn()) + " / " + w(() => fi()) + "\n"; }
NOTES;)JAI",
				"handle  call Reference to a destroyed object @14 | \n"
				"chandle call Reference to a destroyed object @15 | \n"
				"int     call Reference to a destroyed object @16 | \n"
				"string  call Reference to a destroyed object @17 | \n"
				"array   call Reference to a destroyed object @18 | \n"
				"auto    call Reference to a destroyed object @19 | \n"
				"var     call Reference to a destroyed object @20 | \n"
				"object  call Reference target is null @11 | \n"
				"object lcall Reference to a destroyed object @22 | \n"
				"elem of call Reference to a removed array element @23 | \n"
				"refvar hcall Reference to a destroyed object @24 | \n"
				"refvar icall Reference to a destroyed object @25 | \n"
				"fn call Reference to a destroyed object @26 |  / call Reference to a destroyed object @27 | \n"
				"fn call Reference to a destroyed object @26 |  / call Reference to a destroyed object @27 | \n", "a dead reference argument raises at the call whatever the parameters type");
		});

		test("a_callee_inlined_in_a_loop_takes_no_dead_reference", [this]() {
			// a leaf the vm inlines binds no T& parameter: its argument is read where the call would bind it, and a loop's block holds that at its
			// entry and after each call it makes. Dead before the loop, during it, and dead but never read again
			all(R"JAI(string NOTES = ""; class P { int v = 0; }
array<P> B = []; array<int> N = []; array<string> S = [];
int keep(P& p) { return 5; }
int keepn(int& p) { return 1; }
int width(string& s) { return s.size(); }
int get(P& p) { return p.v; }
int nothing() { return 0; }
int popn(int i) { if (i == 2) { N.pop(); } return 0; }
void fill() { B = []; N = []; S = []; for (int i = 0; i < 4; ++i) { P p; p.v = i; B.push(p); N.push(i); S.push("ab"); } }
string w(function f) { fill(); try { return to_string(f()); } catch (e) { return `${e} @${e.line}`; } }
int before(int n) { P& q = B[3]; B.pop(); int t = 0;
	for (int i = 0; i < n; ++i) {
		t += keep(q);
	}
	return t; }
int beforen(int n) { int& q = N[3]; N.pop(); int t = 0;
	for (int i = 0; i < n; ++i) {
		t += keepn(q);
	}
	return t; }
int during(int n) { int& q = N[3]; int t = 0;
	for (int i = 0; i < n; ++i) {
		t += popn(i);
		t += keepn(q);
	}
	return t; }
int live(int n) { int& q = N[3]; string& s = S[1]; P& p = B[2]; int t = 0;
	for (int i = 0; i < n; ++i) { t += keepn(q); t += width(s); t += get(p); }
	return t; }
int inner(int n) { int t = 0;
	for (int k = 0; k < 3; ++k) { int& q = N[k]; for (int i = 0; i < n; ++i) { t += keepn(q) + q; } }
	return t; }
int parm(int& q, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += keepn(q); } return t; }
for (int r = 0; r < 2; ++r) {
	NOTES += w(() => before(6)) + "|" + w(() => beforen(6)) + "|" + w(() => during(6)) + "|" + w(() => live(20)) + "|" + w(() => inner(5)) + "|" + w(() => parm(N[1], 7)) + "|" + w(() => { int& d = N[3]; N.pop(); return parm(d, 7); }) + "\n";
}
int kills(int i, int at) { if (i == at) { B.pop(); N.pop(); } return i; }
int twice(int n, int at) { P& q = B[3]; int& m = N[3]; int t = 0;
	for (int i = 0; i < n; ++i) {
		t += keep(q) + i * 2;
		int a = kills(i, at);
		t += a * 3 + i;
		if (i > 8) { t += keepn(m); }
	}
	return t; }
int never(int n) { P& q = B[3]; int t = 0;
	for (int i = 0; i < n; ++i) { if (i < 2) { t += keep(q); } int a = kills(i, 4); t += a * 3 + i * 2; t = t & 65535; }
	return t; }
for (int r = 0; r < 2; ++r) { NOTES += w(() => twice(12, 3)) + "|" + w(() => twice(12, 99)) + "|" + w(() => twice(12, 11)) + "|" + w(() => never(12)) + "\n"; }
NOTES;)JAI",
				"Reference to a removed array element @13|Reference to a removed array element @18|Reference to a removed array element @24|100|30|7|Reference to a removed array element @35\n"
				"Reference to a removed array element @13|Reference to a removed array element @18|Reference to a removed array element @24|100|30|7|Reference to a removed array element @35\n"
				"Reference to a removed array element @40|459|Reference to a removed array element @43|340\n"
				"Reference to a removed array element @40|459|Reference to a removed array element @43|340\n", "a callee inlined in a loop takes no dead reference");
		});
	}
};

}   // namespace jai::foundry::tests

using element_declaration_tests = jai::foundry::tests::element_declaration_tests;
FOUNDRY_REGISTER(element_declaration_tests)
using call_place_tests = jai::foundry::tests::call_place_tests;
FOUNDRY_REGISTER(call_place_tests)
