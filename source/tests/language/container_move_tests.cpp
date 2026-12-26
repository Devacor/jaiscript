// A temporary array or map nothing else holds moves into the slot it initializes or replaces, as a std::vector temporary does
// (detail::container_moves_in): "a temporary that initializes a slot is that object" (the guide's Classes). V's copy constructor
// adds 1000, so every element copy shows; an assignment expression whose value is used yields a copy of what the target holds.
// Every case is one text on the interpreter, the vm and the vm's reference mode; a region's at one worker and at four.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class container_move_tests : public suite {
public:
	container_move_tests() : suite("Container Moves") {}

	static constexpr const char* k_prelude = R"JAI(
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; } }
class W { public: array<V> items; var any; W() {} }
class N { public: int v = 0; N(int v_) { v = v_; } }
function row(int i) -> array<V> { array<V> out = []; out.push(V(i)); return out; }
function mrow(int i) -> map<string, V> { map<string, V> out; out["a"] = V(i); return out; }
function rowh(shared_ptr<N> h) -> array<shared_ptr<N>> { array<shared_ptr<N>> out = []; out.push(h); return out; }
)JAI";

	static std::string run_on(int mode, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
		if (mode == 2) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		try { return e->execute(std::string(k_prelude) + script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what, bool region = false) {
		static constexpr const char* k_modes[] = { "interpreter", "vm", "vm-reference" };
		for (const size_t workers : region ? std::initializer_list<size_t>{ 1, 4 } : std::initializer_list<size_t>{ 0 }) {
			for (int mode = 0; mode < 3; ++mode) {
				const std::string tag = what + ": " + k_modes[mode] + (workers ? " at " + std::to_string(workers) + " workers" : "");
				check_eq(expected, run_on(mode, script, workers), tag);
			}
		}
	}

	void forge_tests() override {
		test("a_store_through_a_reference_takes_a_temporary_container", [this]() {
			everywhere(R"JAI(
array<array<V>> outs = [[]];
for (auto& e : outs) { e = row(1); }
string s = to_string(outs[0][0].x);
array<V>& rr = outs[0]; rr = row(2);
s += " " + to_string(outs[0][0].x);
function fill(array<V>& t) -> void { t = row(3); }
array<V> t0; fill(t0);
s += " " + to_string(t0[0].x);
function typed_local() -> int { array<array<V>> o = [[]]; array<V>& r = o[0]; r = row(4); return o[0][0].x; }
function auto_local() -> int { array<array<V>> o = [[]]; auto& r = o[0]; r = row(5); return o[0][0].x; }
s += " " + to_string(typed_local()) + " " + to_string(auto_local());
s
)JAI", "1001 1002 1003 1004 1005", "a range-for element, a reference local, a reference parameter, a typed and an auto reference in a function");
			everywhere(R"JAI(
W w;
array<V>& fr = w.items; fr = row(1);
var& ar = w.any; ar = row(2);
map<string, array<V>> m; m["k"] = row(0);
array<V>& mr = m["k"]; mr = row(3);
var v; var& vr = v; vr = row(4);
map<string, V> mm; map<string, V>& mmr = mm; mmr = mrow(5);
array<var> untyped = [0]; var& ur = untyped[0]; ur = row(6);
function items() -> array<V>& { return w.items; }
W w2;
cast<array<V>&>(w2.items) = row(8);
to_string(w.items[0].x) + " " + to_string(w.any[0].x) + " " + to_string(m["k"][0].x) + " " + to_string(v[0].x) + " " +
	to_string(mm["a"].x) + " " + to_string(untyped[0][0].x) + " " + to_string(w2.items[0].x)
)JAI", "1001 1002 1003 1004 5 1006 1008", "a field, a var field, a map entry, a var, a map, an untyped element, a cast target");
			everywhere(R"JAI(
W w;
function items() -> array<V>& { return w.items; }
items() = row(7);
to_string(w.items[0].x)
)JAI", "1007", "a reference a call returns");
		});

		test("a_store_through_a_reference_copies_a_held_container_once", [this]() {
			everywhere(R"JAI(
array<array<V>> outs = [[]];
array<V>& rr = outs[0];
array<V> held = row(1);
rr = held; held[0].x = 7;
function typed_local(array<V> h) -> string { array<array<V>> o = [[]]; array<V>& r = o[0]; r = h; return to_string(o[0][0].x) + " " + to_string(h[0].x); }
to_string(outs[0][0].x) + " " + to_string(held[0].x) + " " + typed_local(row(2))
)JAI", "2001 7 2002 1002", "a named source is copied, once");
			everywhere(R"JAI(
function make() -> W { W w; w.items = row(3); return w; }
array<array<V>> outs = [[]];
array<V>& rr = outs[0];
rr = make().items;
var v; var& vr = v; vr = make().items;
function local_ref() -> int { array<array<V>> o = [[]]; auto& r = o[0]; r = make().items; return o[0][0].x; }
to_string(outs[0][0].x) + " " + to_string(v[0].x) + " " + to_string(local_ref())
)JAI", "1003 1003 1003", "a member of a temporary nothing else holds is taken");
		});

		test("an_assignment_through_a_reference_yields_a_copy_of_its_target", [this]() {
			everywhere(R"JAI(
array<array<V>> outs = [[]];
array<V>& rr = outs[0];
var got = (rr = row(1));
string s = to_string(got[0].x) + " " + to_string(outs[0][0].x) + " " + to_string(same_object(got, outs[0]));
got[0].x = 5;
s += " " + to_string(outs[0][0].x);
function inside() -> string {
	array<array<V>> o = [[]];
	array<V>& r = o[0];
	var g = (r = row(2));
	g[0].x = 9;
	return to_string(g[0].x) + " " + to_string(o[0][0].x) + " " + to_string(same_object(g, o[0]));
}
W w;
array<V>& fr = w.items;
var gf = (fr = row(3));
var v; var& vr = v;
var gv = (vr = row(4));
var gc = (cast<array<V>&>(w.items) = row(5));
s + " | " + inside() + " | " + to_string(gf[0].x) + " " + to_string(same_object(gf, w.items)) + " | " + to_string(gv[0].x) + " " +
	to_string(v[0].x) + " " + to_string(same_object(gv, v)) + " | " + to_string(gc[0].x) + " " + to_string(w.items[0].x) + " " + to_string(same_object(gc, w.items))
)JAI", "2001 1001 false 1001 | 9 1002 false | 2003 false | 2004 1004 false | 2005 1005 false", "the expression's value is the target's, copied");
		});

		test("a_taken_container_of_handles_keeps_one_count_per_holder", [this]() {
			everywhere(R"JAI(
shared_ptr<N> h = new N(1);
array<array<shared_ptr<N>>> outs = [[]];
array<shared_ptr<N>>& rr = outs[0];
rr = rowh(h);
string s = to_string(h.use_count()) + " " + to_string(same_object(rr[0], h));
var got = (rr = rowh(h));
s += " " + to_string(h.use_count()) + " " + to_string(same_object(got, rr));
got.push(h);
s + " " + to_string(got.size()) + " " + to_string(rr.size())
)JAI", "2 true 3 false 2 1", "use_count and identity");
		});

		test("a_regions_store_through_its_zipped_reference_takes_a_temporary_container", [this]() {
			everywhere(R"JAI(
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
array<array<V>> outs = [[], [], [], [], [], [], [], []];
parallel_for (int i, array<V>& o : xs, outs) { o = row(i); }
array<array<V>> held = [[], [], [], [], [], [], [], []];
parallel_for (int i, array<V>& o : xs, held) { array<V> t = row(i); o = t; }
array<array<V>> autos = [[], [], [], [], [], [], [], []];
parallel_for (int i, auto& o : xs, autos) { o = row(i); }
to_string(outs[0][0].x) + " " + to_string(outs[7][0].x) + " " + to_string(held[0][0].x) + " " + to_string(held[7][0].x) + " " +
	to_string(autos[0][0].x) + " " + to_string(autos[7][0].x)
)JAI", "1001 1008 2001 2008 1001 1008", "a typed and an auto zipped reference; a named source copied once", true);
		});

		test("a_transforms_chunk_takes_the_container_its_function_returns", [this]() {
			everywhere(R"JAI(
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
var rows = parallel_transform(xs, row);
string seen = "";
for (int i = 0; i < 8; ++i) { seen += to_string(rows[i][0].x) + " "; }
seen
)JAI", "1001 1002 1003 1004 1005 1006 1007 1008 ", "each element's row, uncopied", true);
		});

		test("a_field_store_takes_a_temporary_container", [this]() {
			everywhere(R"JAI(
class U { public: var any; map<string, array<V>> m; array<V> items; static array<V> st; function set(int i) -> int { items = row(i); return items[0].x; } }
U u; u.items = row(1);
string s = to_string(u.items[0].x);
u.any = row(2); u.m = {"a": row(3)};
s += " " + to_string(u.any[0].x) + " " + to_string(u.m["a"][0].x);
array<U> us = [U()]; us[0].items = row(4);
shared_ptr<U> h = new U(); h.items = row(5);
s += " " + to_string(us[0].items[0].x) + " " + to_string(h.items[0].x) + " " + to_string(u.set(6));
U::st = row(7);
function in_function() -> int { U v; v.items = row(8); return v.items[0].x; }
s += " " + to_string(U::st[0].x) + " " + to_string(in_function());
var keep = u.items; u.items = row(9);
s + " " + to_string(keep[0].x) + " " + to_string(u.items[0].x)
)JAI", "1001 1002 1003 1004 1005 1006 1007 1008 2006 1009", "a typed, a var and a map field, an element's and a handle's field, a bare field, a static");
			everywhere(R"JAI(
namespace store { array<V> items; }
store::items = row(1);
to_string(store::items[0].x)
)JAI", "1001", "a namespace variable");
		});

		test("a_field_store_of_a_literal_moves_its_elements", [this]() {
			everywhere(R"JAI(
W w; w.items = [V(1)];
string s = to_string(w.items[0].x);
w.any = [V(2), V(3)];
w.items = [V(4), V(5)];
array<V> lit = [V(6)];
s + " " + to_string(w.any[0].x) + " " + to_string(w.any[1].x) + " " + to_string(w.items[0].x) + " " + to_string(w.items[1].x) + " " + to_string(lit[0].x)
)JAI", "1 2 3 4 5 6", "as the literal initializing a declaration");
		});

		test("push_takes_a_temporary_container_and_copies_an_instance", [this]() {
			everywhere(R"JAI(
array<array<V>> r; r.push(row(1));
function inside() -> int { array<array<V>> q; q.push(row(2)); return q[0][0].x; }
class L { public: array<array<V>> lists; }
L l; l.lists.push(row(3));
array<array<array<V>>> nest = [[]]; nest[0].push(row(4));
function lists() -> array<array<V>>& { return l.lists; }
lists().push(row(5));
var untyped = []; untyped.push(row(6));
array<map<string, V>> ms; ms.push(mrow(7));
auto f = function() -> int { array<array<V>> q; q.push(row(8)); return q[0][0].x; };
array<array<V>>& rr = r; rr.push(row(9));
to_string(r[0][0].x) + " " + to_string(inside()) + " " + to_string(l.lists[0][0].x) + " " + to_string(nest[0][0][0].x) + " " +
	to_string(l.lists[1][0].x) + " " + to_string(untyped[0][0].x) + " " + to_string(ms[0]["a"].x) + " " + to_string(f()) + " " + to_string(r[1][0].x)
)JAI", "1001 1002 1003 1004 1005 1006 7 1008 1009", "a call's result into a local, a field, an element, a returned reference, an untyped array, a lambda's local");
			everywhere(R"JAI(
function mk(int i) -> V { V v = V(i); return v; }
array<array<V>> r;
array<V> held = row(1); r.push(held);
array<V> p = []; p.push(mk(2)); p.push(V(3));
to_string(r[0][0].x) + " " + to_string(held[0].x) + " " + to_string(p[0].x) + " " + to_string(p[1].x)
)JAI", "2001 1001 1002 1003", "a named array is copied; an instance keeps its copy constructor");
			everywhere(R"JAI(
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
array<array<array<V>>> outs = [[], [], [], [], [], [], [], []];
parallel_for (int i, array<array<V>>& o : xs, outs) { o.push(row(i)); }
to_string(outs[0][0][0].x) + " " + to_string(outs[7][0][0].x)
)JAI", "1001 1008", "in a region's body", true);
		});

		test("a_field_static_or_namespace_store_that_took_its_source_yields_a_copy_of_its_target", [this]() {
			everywhere(R"JAI(
class U { public: array<V> items; static array<V> st; }
U u;
var g3 = (u.items = row(4));
var g4 = (U::st = row(5));
namespace store { array<V> items; }
var g5 = (store::items = row(6));
to_string(g3[0].x) + " " + to_string(u.items[0].x) + " " + to_string(same_object(g3, u.items)) + " | " + to_string(g4[0].x) + " " +
	to_string(same_object(g4, U::st)) + " | " + to_string(g5[0].x) + " " + to_string(store::items[0].x) + " " + to_string(same_object(g5, store::items))
)JAI", "2004 1004 false | 2005 false | 2006 1006 false", "a field, a static and a namespace variable");
		});

		test("a_setters_by_value_parameter_takes_a_temporary_container", [this]() {
			everywhere(R"JAI(
class S { public: array<V> items; void _set_items(array<V> v) { items = v; } }
class M { public: map<string, V> items; void _set_items(map<string, V> v) { items = v; } }
class R { public: array<V> items; void _set_items(array<V>& v) { items = v; } }
S s; s.items = row(1);
string out = to_string(s.items[0].x);
array<V> named = row(2); s.items = named;
out += " " + to_string(s.items[0].x) + " " + to_string(named[0].x);
M m; m.items = mrow(3);
R r; r.items = row(4);
out += " " + to_string(m.items["a"].x) + " " + to_string(r.items[0].x);
var got = (s.items = row(5));
out += " " + to_string(got[0].x) + " " + to_string(s.items[0].x);
function in_function() -> int { S t; t.items = row(6); return t.items[0].x; }
shared_ptr<S> h = new S(); h.items = row(7);
array<S> ss = [S()]; ss[0].items = row(8);
s.items = [V(9)];
out + " " + to_string(in_function()) + " " + to_string(h.items[0].x) + " " + to_string(ss[0].items[0].x) + " " + to_string(s.items[0].x)
)JAI", "2001 3002 1002 1003 2004 3005 2005 2006 2007 2008 1009", "a call's result, a named array copied once, a map, a reference parameter, a consumed store, a handle's and an element's field, a literal");
			everywhere(R"JAI(
array<string> log;
class D { public: int x = 0; D(int x_) { x = x_; } D(const D& o) { x = o.x + 100; log.push("copy " + to_string(o.x)); } ~D() { log.push("drop " + to_string(x)); } }
class S { public: array<D> items; void _set_items(array<D> v) { log.push("set"); items = v; } }
function drow(int i) -> array<D> { array<D> out = []; out.push(D(i)); return out; }
S s; s.items = drow(1);
log.push("next");
s.items = drow(2);
log.push("end");
string out = "";
for (auto& line : log) { out += line + ","; }
out
)JAI", "copy 1,drop 1,set,copy 101,drop 101,next,copy 2,drop 2,set,copy 102,drop 201,drop 102,end,", "the parameter dies with the setter's call");
		});

		test("a_member_of_a_temporary_moves_into_a_global_and_a_declaration", [this]() {
			everywhere(R"JAI(
class T { public: array<V> items; map<string, V> m; }
function make(int i) -> T { T t; t.items = row(i); t.m = mrow(i); return t; }
function nested(int i) -> array<array<V>> { array<array<V>> out = [row(i)]; return out; }
array<V> g; g = make(1).items;
map<string, V> gm; gm = make(2).m;
array<V> gn; gn = nested(3)[0];
string out = to_string(g[0].x) + " " + to_string(gm["a"].x) + " " + to_string(gn[0].x);
array<V> d = make(4).items; auto da = make(5).items; var dv = make(6).items; map<string, V> dm = make(7).m; auto dn = nested(8)[0];
out += " | " + to_string(d[0].x) + " " + to_string(da[0].x) + " " + to_string(dv[0].x) + " " + to_string(dm["a"].x) + " " + to_string(dn[0].x);
function decls() -> string { array<V> a = make(9).items; auto b = make(10).items; return to_string(a[0].x) + " " + to_string(b[0].x); }
class C { public: array<V> f = make(11).items; static array<V> st = make(12).items; array<V> held;
	function bare() -> int { held = make(13).items; return held[0].x; } static function static_bare() -> int { st = make(14).items; return st[0].x; } }
C c;
out += " | " + decls() + " " + to_string(c.f[0].x) + " " + to_string(C::st[0].x) + " " + to_string(c.bare()) + " " + to_string(C::static_bare());
::g = make(15).items;
function in_loop() -> int { int sum = 0; for (int i = 0; i < 3; ++i) { array<V> t = make(16).items; sum += t[0].x; } return sum; }
out + " " + to_string(g[0].x) + " " + to_string(in_loop())
)JAI", "1001 2 2003 | 1004 1005 1006 7 2008 | 1009 1010 1011 1012 1013 1014 1015 3048", "a global store, a declaration, a field and a static initializer, a bare field and static store; an element is copied");
			everywhere(R"JAI(
class T { public: array<V> items; }
function make(int i) -> T { T t; t.items = row(i); return t; }
T named; named.items = row(1);
shared_ptr<T> keep = new T(); keep.items = row(2);
function get() -> shared_ptr<T> { return keep; }
array<V> g; g = named.items;
array<V> d = named.items;
array<V> k = get().items;
array<V> k2; k2 = get().items;
array<array<V>> rows = [row(3)];
array<V> e = rows[0];
array<V> e2; e2 = rows[0];
auto t = true ? named.items : row(4);
var tg = (g = make(5).items);
to_string(g[0].x) + " " + to_string(d[0].x) + " " + to_string(named.items[0].x) + " " + to_string(k[0].x) + " " + to_string(k2[0].x) + " " +
	to_string(keep.items[0].x) + " " + to_string(e[0].x) + " " + to_string(e2[0].x) + " " + to_string(rows[0][0].x) + " " + to_string(t[0].x) + " " +
	to_string(tg[0].x) + " " + to_string(same_object(tg, g))
)JAI", "1005 2001 1001 2002 2002 1002 2003 2003 1003 2001 2005 false", "a member of a named object or of a held one, a held element and a conditional copy; a consumed store yields a copy");
			everywhere(R"JAI(
array<string> log;
class D { public: int x = 0; D(int x_) { x = x_; } D(const D& o) { x = o.x + 100; log.push("copy " + to_string(o.x)); } ~D() { log.push("drop " + to_string(x)); } }
class T { public: array<D> items; ~T() { log.push("drop T"); } }
function make(int i) -> T { T t; t.items.push(D(i)); return t; }
array<D> g; g = make(1).items;
log.push("next");
g = make(2).items;
log.push("decl");
array<D> d = make(3).items;
log.push("end");
string out = "";
for (auto& line : log) { out += line + ","; }
out
)JAI", "copy 1,drop 1,copy 101,drop T,drop 101,next,copy 2,drop 2,copy 102,drop 201,drop T,drop 102,decl,copy 3,drop 3,copy 103,drop T,drop 103,end,",
				"a destructor finds its object whole; the replaced array dies at the store, then the temporary");
		});

		// a call that returns T& lends the caller's own container or object: every plain store copies it, wherever the name lives
		test("a_store_of_a_lent_container_or_object_copies_it", [this]() {
			const std::string lent = R"JAI(
class F { array<int> v = [1]; map<string, int> m = {"k": 1}; array<int>& at() { return v; } map<string, int>& entries() { return m; } static array<int>& pass(array<int>& a) { return a; } array<int>& operator()() { return v; } }
F f; array<array<int>> z = [[1]]; string out = "";
V kept = V(1); V& lend() { return kept; }
function again() { f.v.push(2); f.m["l"] = 2; z[0].push(2); kept.x += 1; }
)JAI";
			const auto one = [&](const std::string& declared, const std::string& source, const std::string& expected) {
				everywhere(lent + declared + " a; a = " + source + "; again(); to_string(a)", expected, "a program's " + declared + " = " + source);
				everywhere(lent + "{ " + declared + " a; a = " + source + "; again(); out = to_string(a); } out", expected, "a block's " + declared + " = " + source);
				everywhere(lent + "for (int i = 0; i < 1; ++i) { " + declared + " a; a = " + source + "; again(); out = to_string(a); } out", expected, "a loop's " + declared + " = " + source);
				everywhere(lent + "function t() -> string { " + declared + " a; a = " + source + "; again(); return to_string(a); } t()", expected, "a function's " + declared + " = " + source);
				everywhere(lent + declared + " a; auto l = [&]() { a = " + source + "; }; l(); again(); to_string(a)", expected, "a captured " + declared + " = " + source);
				everywhere(lent + "{ " + declared + " a; auto l = [&]() { a = " + source + "; }; l(); again(); out = to_string(a); } out", expected, "a block's captured " + declared + " = " + source);
				everywhere(lent + "class C { " + declared + " a; string set() { a = " + source + "; again(); return to_string(a); } } C c; c.set()", expected, "a bare field " + declared + " = " + source);
				everywhere(lent + "class C { static " + declared + " a; static string set() { a = " + source + "; again(); return to_string(a); } } C::set()", expected, "a bare static " + declared + " = " + source);
				everywhere(lent + "class C { static " + declared + " a; string set() { a = " + source + "; again(); return to_string(a); } } C c; c.set()", expected, "a method's bare static " + declared + " = " + source);
			};
			for (const std::string declared : { "array<int>", "var" }) {
				for (const char* source : { "f.at()", "(f.at())", "true ? f.at() : z[0]", "f?.at()", "z.back()", "f()", "F::pass(f.v)", "cast<array<int>&>(f.v)" }) { one(declared, source, "[1]"); }
			}
			one("map<string, int>", "f.entries()", "{\"k\": 1}");
			one("var", "f.entries()", "{\"k\": 1}");
			everywhere(lent + "var a; a ??= f.at(); array<int> b; array<int> c; c = b = f.at(); again(); b.push(9); to_string(a) + to_string(b) + to_string(c)", "[1][1, 9][1]", "??= and a chained store");
			everywhere(lent + "var a; a = lend(); var b = 1; { b = lend(); } class C { var k; static var s; void set() { k = lend(); s = lend(); } } C c; c.set(); again(); "
				"to_string(a.x) + \" \" + to_string(b.x) + \" \" + to_string(c.k.x) + \" \" + to_string(C::s.x) + \" \" + to_string(kept.x)", "1001 1001 1001 1001 2", "an object into a var, copied once");
			everywhere("function mk(int i) -> V { V v = V(i); return v; } class Q { V q; } function mq(int i) -> Q { Q r; r.q = V(i); return r; } var a; a = mk(1); var b; b = V(2); var c; c = mq(3).q; to_string(a.x) + \" \" + to_string(b.x) + \" \" + to_string(c.x)", "1 2 1003", "a call's result and a construction move in, a temporary's member is copied");
		});

		test("a_literals_element_takes_a_member_of_a_temporary", [this]() {
			everywhere(R"JAI(
class T { public: array<V> items; map<string, V> m; }
class F { public: array<array<V>> lists; }
function make(int i) -> T { T t; t.items = row(i); t.m = mrow(i); return t; }
function nested(int i) -> array<array<V>> { array<array<V>> out = [row(i)]; return out; }
array<array<V>> a = [make(1).items, nested(2)[0], row(3)];
map<string, array<V>> m = {"a": make(4).items, "b": nested(5)[0]};
var u = [make(6).m];
T named; named.items = row(7);
array<array<V>> held = [named.items];
F f; f.lists = [make(8).items];
function returned() -> array<array<V>> { return [make(9).items]; }
to_string(a[0][0].x) + " " + to_string(a[1][0].x) + " " + to_string(a[2][0].x) + " | " + to_string(m["a"][0].x) + " " + to_string(m["b"][0].x) + " | " +
	to_string(u[0]["a"].x) + " | " + to_string(held[0][0].x) + " " + to_string(named.items[0].x) + " | " + to_string(f.lists[0][0].x) + " " + to_string(returned()[0][0].x)
)JAI", "1001 2002 1003 | 1004 2005 | 6 | 2007 1007 | 1008 1009", "an array and a map literal, a field's and a returned literal; a named object's member and an element are copied");
		});
	}
};

}

using container_move_tests = jai::foundry::tests::container_move_tests;
FOUNDRY_REGISTER(container_move_tests)
