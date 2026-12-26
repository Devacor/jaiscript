#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>

namespace {
struct elem_copy_part : jai::script_extensible {
	virtual ~elem_copy_part() = default;
	int64_t v = 3;
};
}

namespace jai::foundry::tests {

// `a[i] = v;` and `a[i] = b[j];` as statements in register form: ELEM_PUT does the whole statement over the arrays where they are kept, and leaves
// what it does not do to the words behind it. The interpreter's answer decides.
class register_elem_copy_tests : public suite {
public:
	register_elem_copy_tests() : suite("Register Element Copy") {}

	void forge_tests() override {
		// a fetch for an index runs the word behind it as its read: an element store found the container of a static, a namespace or a 256th name between the two
		test("a_static_or_a_namespaces_array_is_read_into_an_element", [this]() {
			agrees(R"(
				class B { int k; string s; B(int a) { k = a; s = `b${a}`; } }
				class C { static array<int> t = [1, 2, 3, 4]; static array<string> s = ["a", "b", "c", "d"]; static array<float> r = [1.5, 2.5, 3.5, 4.5]; static array<var> v = [1, "x", 2.5, true]; static map<int, int> m = {{0, 5}, {1, 6}, {2, 7}, {3, 8}};
					static array<B> bs = [B(1), B(2), B(3), B(4)]; static array<shared_ptr<B>> hs = [make_shared<B>(1), make_shared<B>(2), make_shared<B>(3), make_shared<B>(4)]; array<int> f = [0, 0, 0, 0];
					array<int> fill() { for (int i = 0; i < 4; ++i) { this.f[i] = C::t[i]; } return f; } array<int> bare() { for (int i = 0; i < 4; ++i) { f[i] = t[3 - i]; } return f; } }
				class D : C { }
				namespace N { array<int> t = [1, 2, 3, 4]; namespace M { array<int> t = [5, 6, 7, 8]; } }
				array<int> g = [0, 0, 0, 0];
				string numbers() {
					array<int> a = [0, 0, 0, 0]; array<int> b = [0, 0, 0, 0]; array<int> c = [0, 0, 0, 0]; array<int> d = [0, 0, 0, 0]; array<int> e = [0, 0, 0, 0, 0]; array<int> h = [0, 0, 0, 0]; array<int> l = [0, 0, 0, 0]; array<float> w = [0.0, 0.0, 0.0, 0.0];
					for (int i = 0; i < 4; ++i) { a[i] = C::t[i]; b[i] = D::t[3 - i]; c[i] = N::t[i]; d[3 - i] = N::M::t[i]; e[i + 1] = C::t[i]; h[i] = C::t[2]; l[1] = N::t[i]; w[i] = C::t[i]; g[i] = C::t[i]; }
					return `${a}${b}${c}${d}${e}${h}${l}${w}${g}`;
				}
				string others() {
					array<string> s = ["", "", "", ""]; array<float> r = [0.0, 0.0, 0.0, 0.0]; array<var> v = [0, 0, 0, 0]; array<int> m = [0, 0, 0, 0]; array<B> o = [B(9), B(9), B(9), B(9)]; array<shared_ptr<B>> h = [null, null, null, null];
					for (int i = 0; i < 4; ++i) { s[i] = C::s[i]; r[i] = C::r[i]; v[i] = C::v[i]; m[i] = C::m[i]; o[i] = C::bs[i]; h[i] = C::hs[i]; }
					o[0].s = "own"; h[1].s = "shared"; return `${s}${r}${v}${m}${o[0].s}${o[3].s}${C::bs[0].s}${C::hs[1].s}${h[3].use_count()}`;
				}
				string moved() {
					array<int> o = [0, 0, 0, 0]; for (int i = 0; i < 4; ++i) { o[i] = N::t[i]; if (i == 1) { N::t = [9, 8, 7, 6]; } } string result = `${o}`; for (int i = 0; i < 4; ++i) { o[i] = N::t[i]; N::t.push(i); }
					for (int i = 0; i < 4; ++i) { N::M::t[i] = N::t[3 - i]; } for (int i = 0; i < 4; ++i) { N::M::t[i] = N::M::t[3 - i]; } result += `${o}${N::t}${N::M::t}`; N::t = [1, 2, 3, 4]; N::M::t = [5, 6, 7, 8];
					try { for (int i = 0; i < 9; ++i) { o[0] = C::t[i]; } } catch (e) { result += `${o} ${e}`; }
					return result;
				}
				string log = ""; C made; for (int round = 0; round < 40; ++round) { log = numbers() + others() + moved() + `${made.fill()}${made.bare()}`; }
				log;
			)");
			// one call, no loop hot: into a map a var holds, and into arrays of texts and of maps, whose function handed back null
			agrees(R"(
				class T { static array<string> t = ["a", "b"]; static array<map<int, int>> m = [{1: 2}, {3: 4}]; }
				string held() { string out = "kept"; var c = {{0, "x"}, {1, "y"}}; for (int i = 0; i < 2; ++i) { c[i] = T::t[i]; } return `${out}${c}`; }
				string texts() { array<string> o = ["", ""]; for (int i = 0; i < 2; ++i) { o[i] = T::t[i]; } return `${o}`; }
				string maps() { array<map<int, int>> o = [{0: 0}, {0: 0}]; for (int i = 0; i < 2; ++i) { o[i] = T::m[i]; } return `${o}`; }
				string once(int i) { array<string> o = ["", ""]; { o[i] = T::t[i]; } return `${o}`; }
				held() + texts() + maps() + once(1) + once(1) + once(0);
			)", false, false, false);
			std::string names, sum;
			for (int i = 0; i < 300; ++i) { names += "int n" + std::to_string(i) + " = " + std::to_string(i) + "; "; sum += "s += n" + std::to_string(i) + "; "; }
			agrees(names + "array<int> last = [1, 2, 3, 4]; string run() { array<int> o = [0, 0, 0, 0]; int s = 0; " + sum + "for (int i = 0; i < 4; ++i) { o[i] = last[i]; } return `${o} ${s}`; } string r = \"\"; for (int k = 0; k < 40; ++k) { r = run(); } r;", false, false, false);
		});

		test("numbers_move_within_and_between_arrays", [this]() {
			agrees(R"(
				string run(array<int> a, array<int> b, array<float> f, array<float> g, int n) {
					for (int i = 0; i < n / 2; ++i) { int j = n - 1 - i; int t = a[i]; a[i] = a[j]; a[j] = t; }
					for (int i = 1; i < n; ++i) { a[i - 1] = a[i]; b[i] = a[i - 1]; f[i] = a[i]; g[i] = f[i]; }
					int k = 2; a[k] = a[k]; a[0] = b[k + 1]; b[k + 1] = k; f[k] = k; g[0] = 7; a[k] = -3; g[k - 2] = f[k];
					return `${a} ${b} ${f} ${g}`;
				}
				run([1, 2, 3, 4, 5], [9, 8, 7, 6, 5], [0.5, 1.5, 2.5, 3.5, 4.5], [0.0, 0.0, 0.0, 0.0, 0.0], 5);
			)");
			agrees(R"(
				enum E { A, B, C }
				string run(array<bool> a, array<char> c, array<E> e, array<int> n) {
					for (int i = 1; i < 3; ++i) { a[i - 1] = a[i]; c[i - 1] = c[i]; e[i - 1] = e[i]; }
					int k = 0; char z = 'z'; bool on = true; a[k + 2] = on; c[k + 2] = z; E last = e[0]; e[k + 2] = last; n[k] = n[k + 1];
					return `${a} ${c} ${e} ${n}`;
				}
				run([true, false, false], ['a', 'b', 'c'], [E::A, E::B, E::C], [4, 5]);
			)");
		});

		// an int widens into a float array; what an array does not take as it stands converts or refuses with the store's own text
		test("an_element_of_another_kind_converts_as_the_store_does", [this]() {
			agrees(R"(
				string run(array<int> a, array<float> f, array<string> s, array<var> v) {
					int i = 1; f[i] = a[i]; f[i + 1] = a[0]; v[i] = a[i]; v[0] = f[0]; v[i + 1] = s[i]; a[i] = v[1]; f[0] = v[1]; s[0] = v[2];
					return `${a} ${f} ${s} ${v}`;
				}
				run([3, 4, 5], [0.5, 1.5, 2.5], ["x", "y"], [1, 2, 3]);
			)");
			for (const char* body : { "a[i] = v[0];", "s[i] = v[2];", "a[i] = v[3];", "f[i] = v[0];", "s[i] = v[3];", "b[i] = v[2];", "a[i] = v[4];" }) {
				agrees(std::string("string run(array<int> a, array<float> f, array<string> s, array<bool> b, array<var> v) { int i = 1; try { ") + body +
				       " } catch (e) { return `${e}`; } return `${a} ${f} ${s} ${b}`; }\nrun([1, 2, 3], [2.5, 3.75, 4.5], [\"p\", \"q\"], [true, false], [\"word\", 2, 3, true, 2.5]);");
			}
		});

		test("each_subscript_out_of_range_raises_its_own_error", [this]() {
			for (const char* body : { "a[i] = a[j];", "a[j] = a[i];", "a[j] = b[j];", "a[i] = b[m];", "a[m] = b[i];", "a[i + 5] = b[i];", "a[i - 5] = b[i];", "a[top + 1] = b[i];", "a[i] = b[top];",
			                          "a[i + 5] = b[j];", "a[j] = 4;", "a[4] = b[i];", "a[i] = b[4];" }) {
				agrees(std::string("int run(array<int>& a, array<int>& b, int i, int j, int m) {\n\tint top = 9223372036854775807;\n\t") + body + "\n\treturn a[0];\n}\narray<int> p = [1, 2, 3]; array<int> q = [4, 5, 6];\nrun(p, q, 1, 3, -1);", true);
			}
			agrees(R"(
				string run(array<int>& a, int i, int j) { string r = ""; for (int n = 0; n < 6; ++n) { try { a[n] = a[n + 1]; r += `${a[n]} `; } catch (e) { r += `${e}; `; } } return r; }
				array<int> p = [1, 2, 3, 4]; run(p, 0, 0);
			)");
		});

		// a class value's store is a copy: the elements stay apart, and what names the written element sees the new value
		test("class_values_copy_and_stay_apart", [this]() {
			agrees(R"(
				class P { float x = 0.0; int id = 0; bool on = false; P(int i) { x = i * 1.5; id = i; on = i % 2 == 0; } string text() { return `${x}/${id}/${on}`; } }
				string run(array<P>& a, array<P>& b) {
					string r = "";
					P t = a[0]; a[0] = a[3]; a[3] = t; t.id = 99;
					P& seen = a[1]; a[1] = a[2]; r += `${seen.text()} `; seen.id = 70; r += `${a[1].id} ${a[2].id} `;
					P& from = b[2]; int k = 1; a[k + 1] = b[k + 1]; from.x = -1.0; r += `${a[2].text()} ${b[2].text()} `;
					a[k] = a[k]; b[k - 1] = from; b[k] = P(40);
					for (int i = 0; i < 4; ++i) { r += `${a[i].text()},${b[i].text()} `; }
					return r;
				}
				array<P> p; array<P> q; for (int i = 0; i < 4; ++i) { p.push(P(i)); q.push(P(10 + i)); } run(p, q);
			)");
			agrees(R"(
				class P { int id = 0; P(int i) { id = i; } }
				class Heap {
					array<P> data; int count = 0;
					void push(P p) { data.push(p); int i = count; count++; while (i > 0) { int up = (i - 1) / 2; if (data[up].id <= data[i].id) { return; } P t = data[up]; data[up] = data[i]; data[i] = t; i = up; } }
					string all() { string r = ""; for (auto& p : data) { r += `${p.id} `; } return r; }
				}
				string run() { Heap h = Heap(); for (int i = 0; i < 20; ++i) { h.push(P(i * 7 % 20)); } return h.all(); }
				run();
			)");
		});

		// a base array's element keeps the class it was given
		test("an_array_of_a_base_keeps_each_elements_class", [this]() {
			agrees(R"(
				class B { int v = 1; string who() { return `B${v}`; } }
				class D : B { int w = 5; string who() override { return `D${v}${w}`; } }
				string run(array<B>& a) {
					string r = ""; int i = 0;
					a[i] = a[i + 1]; r += `${a[0].who()} ${a[1].who()} `; a[1].v = 8; a[i + 2] = a[i + 1]; r += `${a[0].who()} ${a[2].who()} `; B t = a[0]; a[0] = a[2]; a[2] = t; r += `${a[0].who()} ${a[2].who()}`;
					return r;
				}
				array<B> a; a.push(B()); a.push(D()); a.push(B()); run(a);
			)");
		});

		// a class's own copy constructor, operator= and destructor run as often as the interpreter runs them, in its order
		test("a_class_with_its_own_copy_runs_it_as_often", [this]() {
			agrees(R"(
				string log = "";
				class C {
					int id = 0; C(int i) { id = i; } C(const C& o) { id = o.id; log += `c${id} `; } ~C() { log += `d${id} `; }
					C& operator=(const C& o) { log += `${id}=${o.id} `; id = o.id; return this; }
				}
				void run(array<C>& a, array<C>& b) { int i = 0; a[i] = a[i + 1]; log += "| "; b[i + 1] = a[i]; log += "| "; a[i] = a[i]; log += "| "; C t = a[1]; a[1] = b[0]; b[0] = t; log += "| "; }
				void twice() { array<C> p; array<C> q; for (int i = 0; i < 2; ++i) { p.push(C(i)); q.push(C(5 + i)); } log = ""; run(p, q); log += "/ "; run(q, p); }
				twice(); log;
			)");
			agrees(R"(
				class S { string name; int id = 0; S(int i) { name = `n${i}`; id = i; } }
				string run(array<S>& a) { S t = a[0]; a[0] = a[2]; a[2] = t; a[1] = a[0]; a[1].name += "!"; t.name = "gone"; int k = 1; a[k + 1] = a[k]; return `${a[0].name} ${a[1].name} ${a[2].name} ${a[2].id}`; }
				array<S> a; for (int i = 0; i < 3; ++i) { a.push(S(i)); } run(a);
			)");
		});

		// a class with a string, a handle, or a copy or a destructor of its own is kept as an object an element: ELEM_PUT copies into it where it stands
		test("boxed_class_values_move_where_they_are_kept", [this]() {
			agrees(R"(
				string log = "";
				class C { int id = 0; string s = "x"; C(int i) { id = i; } C(const C& o) { id = o.id; log += `c${id} `; } ~C() { log += `d${id} `; } C& operator=(const C& o) { log += `${id}=${o.id} `; id = o.id; return this; } }
				class P { string name; int id = 0; P(int i) { name = `n${i}`; id = i; } }
				class H { shared_ptr<C> c; int k = 0; }
				array<C> made(int n) { array<C> r; for (int i = 0; i < n; ++i) { r.push(C(100 + i)); } log += "made "; return r; }
				array<H> held(int n) { array<H> r; for (int i = 0; i < n; ++i) { H h; h.c = make_shared<C>(200 + i); r.push(h); } log += "held "; return r; }
				class Own { array<C> own; array<C> other; void put(int i, int j) { own[i] = other[j]; log += "| "; own[i + 1] = own[i]; } }
				void run(array<C>& a, array<H>& h, array<P>& p, array<P>& q) {
					int i = 0; a[i] = made(2)[i]; log += "| "; a[i + 1] = made(2)[i + 1]; log += "| "; h[i] = held(2)[i]; log += "| "; h[i + 1] = h[i]; log += "| "; h[i] = h[i + 1]; log += "| ";
					p[i] = q[i + 1]; q[i + 1].name = "other"; q[i] = p[i]; p[i].name += "!"; P t = p[i + 1]; p[i + 1] = q[i]; q[i] = t; P& r = p[i]; q[i + 1] = r; r.name = "late"; p[i] = p[i];
					log += `${p[0].name} ${p[1].name} ${q[0].name} ${q[1].name} ${h[1].c.use_count()} `;
				}
				void all() {
					array<C> a; a.push(C(1)); a.push(C(2)); array<H> h; H x; x.c = make_shared<C>(7); h.push(x); H y; y.c = make_shared<C>(8); h.push(y); x.c = nullptr; y.c = nullptr; log = "";
					array<P> p; array<P> q; for (int i = 0; i < 2; ++i) { p.push(P(i)); q.push(P(i + 10)); }
					run(a, h, p, q); log += "/ "; Own o; o.own.push(C(3)); o.own.push(C(4)); o.other.push(C(5)); log += "own "; o.put(0, 0); log += "/ ";
				}
				all(); log;
			)");
			agrees(R"(
				class P { string name; int id = 0; P(int i) { name = `n${i}`; id = i; } }
				class G { array<array<P>> cells; array<P> line; void take(int y, int x) { line[x] = cells[y][x + 1]; cells[y][x] = line[x]; } }
				string run() {
					G g; for (int y = 0; y < 3; ++y) { array<P> r; for (int x = 0; x < 4; ++x) { r.push(P(y * 10 + x)); } g.cells.push(r); g.line.push(P(-1)); }
					for (int k = 0; k < 30; ++k) { g.take(k % 3, k % 3); } g.line[0].name += "!";
					var dyn = [[1, "a", 2.5, true], ["b", 3, 'c', null]]; var row = [0, 0, 0, 0]; for (int y = 0; y < 2; ++y) { for (int x = 0; x < 4; ++x) { row[x] = dyn[y][x]; dyn[1 - y][x] = row[x]; } }
					array<int> n = [1, 2, 3]; array<float> f = [0.5, 0.5, 0.5]; array<uint8> b = [1, 2, 3]; for (int i = 0; i < 2; ++i) { f[i] = n[i + 1]; n[i] = b[i + 1]; b[i] = n[i]; }
					string s = ""; for (auto& r : g.cells) { for (auto& p : r) { s += `${p.name}/${p.id} `; } } return s + `${g.line[0].name} ${g.line[1].name} ${row} ${dyn} ${n} ${f} ${b}`;
				}
				run();
			)");
		});

		// texts, handles, containers, maps and objects of a class with no copy code of its own: each copy apart, each last handle's destructor in its place
		test("a_class_of_texts_handles_and_containers_moves_member_by_member", [this]() {
			agrees(R"(
				string log = "";
				class D { int id = 0; D(int i) { id = i; } ~D() { log += `~${id} `; if (on_end) { on_end(); on_end = null; } } }
				var on_end = null;
				class In { string t; float w = 0.5; In(string s) { t = s; } }
				class E { string name; int id = 0; shared_ptr<D> h; weak_ptr<D> seen; var any = null; array<int> list; map<string, int> table; In inner = In("in"); E(int i) { name = `n${i}`; id = i; h = make_shared<D>(i); seen = h; any = i % 2 == 0 ? `v${i}` : i; list = [i, i + 1]; table["k"] = i; inner = In(`i${i}`); } }
				string all(array<E>& a) { string r = ""; for (int i = 0; i < a.size(); ++i) { r += `[${a[i].name} ${a[i].id} ${a[i].h ? a[i].h.id : -1} ${a[i].any} ${a[i].list} ${a[i].table} ${a[i].inner.t}]`; } return r + "\n"; }
				void moves(array<E>& a, int i, int j) {
					E t = a[i]; a[i] = a[j]; a[j] = t;
					a[i].name += "!"; a[i].list.push(9); a[i].inner.t += "?"; a[i].table["z"] = 1;
					a[i] = a[i]; t.name = "gone"; t.list.clear();
					E& r = a[j]; a[j] = a[i]; r.id += 1000; a[i] = r; var v = a[i]; v.name = "var"; auto w = a[j]; w.id = 5; log += `${reflect::type_name(v)} ${v.name} ${w.id} ${a[i].name} ${a[j].id} `;
					const E c = a[i]; E only = a[j]; log += `${c.name} ${only.name} ${only.list} | `;
				}
				string run() {
					array<E> a; for (int i = 0; i < 4; ++i) { a.push(E(i)); }
					log = ""; for (int k = 0; k < 6; ++k) { moves(a, k % 4, (k * 3 + 1) % 4); log += all(a); }
					return log;
				}
				string s = run();
				array<E> pool; for (int i = 0; i < 3; ++i) { pool.push(E(i + 20)); }
				void put(int i, int j) { pool[i] = pool[j]; log += `after ${pool.size()} `; }
				log = ""; on_end = [&]() { pool.push(E(77)); }; put(0, 1);
				on_end = [&]() { pool.clear(); }; put(2, 1);
				s += log + all(pool);
				int grow(array<E>& a) { a.push(E(50)); return 0; }
				int drop(array<E>& a) { a.clear(); return 0; }
				void odd(array<E>& a) { a[0] = a[grow(a)]; E t = a[grow(a) + 1]; log += `${t.name} ${a.size()} `; a[1] = t; try { a[1] = a[drop(a)]; } catch (e) { log += `${e} `; } }
				array<E> b; b.push(E(31)); b.push(E(32)); log = ""; odd(b); s += log + all(b);
				s;
			)");
		});

		// an element stored into itself, and one whose replaced handle's destructor reads the array in the middle of the store
		test("a_store_within_one_array_is_seen_member_by_member", [this]() {
			agrees(R"(
				string log = "";
				class Probe { int id; Probe(int a) { id = a; } ~Probe() { log += `~${id}`; peek(); } }
				class Slot { string name; shared_ptr<Probe> held; array<int> marks; int f; }
				class Leaf { string text; int n; }
				array<Slot> xs;
				array<Leaf> leaves;
				void peek() { for (Slot& s : xs) { log += `[${s.name},${s.held ? s.held.id : -1},${s.marks.size()},${s.f}]`; } }
				Slot slot(string name, int id) { Slot s; s.name = name; s.held = make_shared<Probe>(id); s.marks.push(id); s.f = id; return s; }
				void stay(array<Slot>& a, int i) { a[i] = a[i]; }
				void move(array<Slot>& a, int to, int from) { a[to] = a[from]; }
				void rest(array<Leaf>& a, int i) { a[i] = a[i]; }
				string all() {
					xs.push(slot("a", 1)); xs.push(slot("b", 2)); xs.push(slot("c", 3)); log = "";
					for (int i = 0; i < 30; i++) { stay(xs, i % 3); xs[i % 3] = xs[i % 3]; }
					string r = `self:${log};`; log = "";
					move(xs, 0, 1); r += `move:${log};`; log = "";
					xs[1] = xs[2]; r += `last:${log};`; log = "";
					Slot kept = xs[2]; kept.f = 9; kept.marks.push(4); xs[2] = kept; xs[0].marks.push(7);
					r += `${xs[2].f},${xs[2].marks.size()},${xs[1].marks.size()},${xs[2].held.use_count()},${xs[0].marks.size()}`;
					peek(); r += log; log = "";
					for (int i = 0; i < 4; i++) { Leaf l; l.text = `t${i}`; l.n = i; leaves.push(l); }
					for (int i = 0; i < 60; i++) { rest(leaves, i % 4); leaves[i % 4] = leaves[i % 4]; }
					for (Leaf& l : leaves) { r += ` ${l.text}${l.n}`; }
					return r;
				}
				all();
			)");
		});

		// what a member's class, a base's slot or a bound function adds to the copy of the whole
		test("a_class_whose_copy_runs_code_somewhere_in_it", [this]() {
			agrees(R"(
				string log = "";
				class Op { string s; int n = 0; Op(int i) { n = i; s = `o${i}`; } Op& operator=(const Op& o) { log += `=${o.n} `; n = o.n; return this; } }
				class Cp { string s; int n = 0; Cp(int i) { n = i; s = `c${i}`; } Cp(const Cp& o) { log += `c${o.n} `; n = o.n; s = o.s; if (n == 13) { throw "thirteen"; } } }
				class Hop { string s; Op op = Op(0); Cp cp = Cp(0); Hop(int i) { s = `h${i}`; op = Op(i); cp = Cp(i); } }
				class Dt { string s; Dt(int i) { s = `d${i}`; } ~Dt() { log += `~${s} `; } }
				class Base { string s; Base(string t) { s = t; } string who() { return `B${s}`; } }
				class Der : Base { string more; Der(string t) : Base(t) { more = t + t; } string who() override { return `D${s}${more}`; } }
				class Kin : Der { Kin(string t) : Der(t) {} }
				class Fn { string s; function f; int n = 1; Fn(int i) { s = `f${i}`; n = i; f = [this]() { return this.n; }; } }
				void ops(array<Op>& a, int i, int j) { Op t = a[i]; a[i] = a[j]; a[j] = t; a[i] = a[i]; log += `${a[i].s} ${a[i].n} ${a[j].s} ${a[j].n} | `; }
				void cps(array<Cp>& a, int i, int j) { Cp t = a[i]; a[i] = a[j]; a[j] = t; log += `${a[i].s} ${a[j].s} | `; }
				void hops(array<Hop>& a, int i, int j) { Hop t = a[i]; a[i] = a[j]; a[j] = t; log += `${a[i].s} ${a[i].op.n} ${a[i].cp.s} ${a[j].op.s} | `; }
				void dts(array<Dt>& a, int i, int j) { Dt t = a[i]; a[i] = a[j]; a[j] = t; log += "| "; }
				void bases(array<Base>& a, int i, int j) { Base t = a[i]; a[i] = a[j]; a[j] = t; Base only = a[i]; auto o = a[j]; log += `${t.who()} ${a[i].who()} ${a[j].who()} ${only.who()} ${o.who()} | `; }
				void fns(array<Fn>& a, int i, int j) { Fn t = a[i]; a[i] = a[j]; a[j] = t; a[i].n += 100; log += `${a[i].f()} ${a[j].f()} ${t.f()} | `; }
				void run() {
					array<Op> o; array<Cp> c; array<Hop> h; array<Dt> d; array<Base> b; array<Fn> f;
					for (int i = 0; i < 3; ++i) { o.push(Op(i)); c.push(Cp(i)); h.push(Hop(i)); d.push(Dt(i)); f.push(Fn(i)); }
					b.push(Base("b")); b.push(Der("d")); b.push(Kin("k")); b.push(Der("e"));
					log = "";
					for (int k = 0; k < 4; ++k) { int i = k % 3; int j = (k + 1) % 3; ops(o, i, j); cps(c, i, j); hops(h, i, j); dts(d, i, j); bases(b, i, j); bases(b, 1, 3); fns(f, i, j); }
					c[1].n = 13; try { cps(c, 0, 1); } catch (e) { log += `${e} ${c[0].n} ${c[1].n} `; } try { cps(c, 1, 0); } catch (e) { log += `${e} ${c[0].n} ${c[1].n} `; }
				}
				run();
				log;
			)");
		});

		// the same objects under names of no type, through references and fields, and read alone
		test("untyped_names_and_read_only_locals_of_class_values", [this]() {
			agrees(R"(
				class V { string s; float w = 0.0; shared_ptr<V> next; V(int i) { s = `v${i}`; w = i * 0.5; } }
				class Bag { array<V> items; V spare = V(99); int at = 0; void swap(int i, int j) { V t = items[i]; items[i] = items[j]; items[j] = t; } void rest() { spare = items[at]; items[at] = items[at + 1]; items[at + 1] = spare; at = (at + 1) % 3; } }
				string text(var& a) { string r = ""; for (int i = 0; i < a.size(); ++i) { r += `${a[i].s}/${a[i].w} `; } return r; }
				void vars(var& a, int i, int j) { var t = a[i]; a[i] = a[j]; a[j] = t; t.s = "mine"; auto u = a[i]; u.w = 7.0; }
				float reads(array<V>& a, int reps) { float sum = 0.0; for (int r = 0; r < reps; ++r) { for (int i = 0; i < a.size(); ++i) { V t = a[i]; sum += t.w; } } return sum; }
				string beside(array<V>& a) { string r = ""; for (int i = 0; i < 3; ++i) { V t = a[i]; a[i].s = "w"; r += t.s; V u = a[i + 1]; a[i + 1] = a[i]; r += u.s; } return r; }
				void hold(array<V>& a, V& out, int i) { V& r = a[i]; out = r; r = a[i + 1]; a[i + 1] = out; }
				string run() {
					array<V> a; for (int i = 0; i < 6; ++i) { a.push(V(i)); a[i].next = i ? make_shared<V>(i * 10) : null; }
					string r = "";
					for (int k = 0; k < 9; ++k) { vars(a, k % 6, (k * 5 + 2) % 6); } r += text(a) + "\n";
					r += `${reads(a, 40)}\n`; V o = V(50); for (int k = 0; k < 8; ++k) { hold(a, o, k % 5); } r += text(a) + `${o.s}\n`;
					Bag b; for (int i = 0; i < 5; ++i) { b.items.push(a[i]); } for (int k = 0; k < 7; ++k) { b.swap(k % 5, (k + 3) % 5); b.rest(); } r += text(b.items) + b.spare.s + "\n";
					r += beside(a) + " " + text(a) + "\n";
					return r;
				}
				run();
			)");
		});

		// what pop hands out of an array of each storage kind: the element itself, an object of its own, with references, views and other owners about
		test("the_last_element_leaves_its_array", [this]() {
			agrees(R"(
				using math::vec2;
				string log = "";
				class C { int id; string s; C(int i) { id = i; s = `s${i}`; } C(const C& o) { id = o.id; s = o.s; log += `c${id} `; } ~C() { log += `~${id} `; } }
				class P { int id; string s; P(int i) { id = i; s = `p${i}`; } }
				class Q { int id; float w = 0.5; Q(int i) { id = i; } }
				class Der : P { int more = 3; Der(int i) : P(i) { more = i; } }
				class Bag { array<C> cs; array<P> ps; array<Q> qs; array<string> names; array<shared_ptr<P>> hs; array<var> vs; array<array<int>> rows; array<bool> flags; array<char> chars; array<uint8> bytes; array<function> fs; array<vec2> dots;
					C c() { return cs.pop(); } P p() { return ps.pop(); } Q q() { return qs.pop(); } string name() { return names.pop(); } shared_ptr<P> h() { return hs.pop(); } var v() { return vs.pop(); }
					int again() { Q last = qs.pop(); Q before = qs.pop(); qs.push(last); qs.push(before); return qs[qs.size() - 1].id * 10 + last.id; } }
				array<C> made(int n) { array<C> r; for (int i = 0; i < n; i++) { r.push(C(i + 30)); } log += "made "; return r; }
				void fill(Bag& b) {
					for (int i = 0; i < 6; i++) { b.cs.push(C(i)); if (i % 2) { b.ps.push(Der(i)); } else { b.ps.push(P(i)); } b.qs.push(Q(i)); b.names.push(`name${i}`); b.hs.push(make_shared<P>(i + 10)); b.rows.push([i, i + 1]); b.flags.push(i % 3 == 0); b.chars.push('a'); b.bytes.push(i * 40); int k = i; b.fs.push([k]() { return k; }); b.dots.push(vec2(i, 1.0)); }
					b.vs = [1, "two", 3.5, true, null, 'x', P(5), [1, 2], b.hs[0], 9]; }
				string drain(Bag& b) {
					string r = "";
					while (b.cs.size() > 1) { C c = b.cs.pop(); r += c.s; c.s = "mine"; } log += "| ";
					while (b.ps.size() > 0) { P p = b.ps.pop(); r += `${p.s}/${reflect::type_name(p)} `; }
					while (b.qs.size() > 2) { Q q = b.qs.pop(); q.w += 1.0; r += `${q.id}${q.w} `; }
					while (b.names.size() > 0) { string n = b.names.pop(); n += "!"; r += n; }
					while (b.hs.size() > 1) { shared_ptr<P> h = b.hs.pop(); r += `${h.s}:${h.use_count()} `; }
					while (b.vs.size() > 0) { var v = b.vs.pop(); r += `${reflect::type_name(v)}=${reflect::type_name(v) == "P" ? v.s : v} `; }
					while (b.rows.size() > 0) { array<int> w = b.rows.pop(); w.push(7); r += `${w}`; }
					while (b.flags.size() > 0) { bool f = b.flags.pop(); r += `${f}`; } while (b.chars.size() > 0) { char f = b.chars.pop(); r += `${f}`; } while (b.bytes.size() > 0) { int f = b.bytes.pop(); r += `${f} `; }
					while (b.fs.size() > 0) { function f = b.fs.pop(); r += `${f()}`; } while (b.dots.size() > 0) { vec2 d = b.dots.pop(); r += `${d.x} `; }
					return r;
				}
				string watched() {
					string r = ""; array<P> ps; for (int i = 0; i < 4; i++) { ps.push(P(i)); } array<Q> qs; for (int i = 0; i < 4; i++) { qs.push(Q(i)); }
					P& held = ps[3]; P gone = ps.pop(); gone.s = "g"; try { r += held.s; } catch (e) { r += `${e} `; }
					Q& seen = qs[3]; Q left = qs.pop(); left.w = 8.0; try { r += `${seen.w} `; } catch (e) { r += `${e} `; }
					{ Q& near = qs[0]; near.w = 4.0; } Q x = qs.pop(); Q y = qs.pop(); Q z = qs.pop(); r += `${x.id}${y.id}${z.id}${z.w} ${qs.size()} `;
					for (int i = 0; i < 40; i++) { qs.push(Q(i)); if (i % 3 == 2) { Q a = qs.pop(); Q b = qs.pop(); b.w = a.id; qs.push(b); } } for (Q& q : qs) { r += `${q.id}/${q.w} `; }
					return r;
				}
				int took(P p) { p.id += 100; return p.id; } int tookc(C c) { return c.id; } int byref(const P& p) { return p.id; }
				string uses() {
					string r = ""; array<P> ps; array<C> cs; array<int> ns; for (int i = 0; i < 12; i++) { ps.push(P(i)); ns.push(i); } for (int i = 0; i < 4; i++) { cs.push(C(i + 50)); }
					r += `${ps.pop().s} ${took(ps.pop())} ${byref(ps.pop())} `; ps.push(ps.pop()); ps[0] = ps.pop(); r += `${ps[0].s} ${ps.size()} `; P p = P(0); p = ps.pop(); r += p.s; ps.pop(); r += `${ps.size()} `; log += "[ ";
					r += `${tookc(cs.pop())} `; log += "] "; cs.pop(); log += "< "; C last = made(3).pop(); log += "> "; r += `${last.id} `; var a = ps.pop(); a.s = "a"; auto b = ps.pop(); b.s += "b"; r += `${a.s}${b.s}`;
					array<array<P>> grid; grid.push(ps); grid.push(ps); P g = grid[1].pop(); r += `${g.s}${grid[0].size()}${grid[1].size()} `; int sum = 0; while (!ns.empty()) { sum += ns.pop(); } r += `${sum} `;
					try { array<P> none; P q = none.pop(); r += "?"; } catch (e) { r += `${e} `; } try { array<string> none; string q = none.pop(); r += `[${q}]`; } catch (e) { r += `${e} `; }
					array<shared_ptr<C>> hs; hs.push(make_shared<C>(90)); hs.push(make_shared<C>(91)); { shared_ptr<C> h = hs.pop(); log += "in "; } log += "out "; hs.pop(); log += "none "; return r;
				}
				string all() {
					string r = ""; for (int k = 0; k < 3; k++) { Bag b; fill(b); log += "/ "; r += drain(b) + "\n"; fill(b); { C c = b.c(); P p = b.p(); Q q = b.q(); var v = b.v(); r += `${c.s} ${p.s} ${q.id} ${b.name()} ${b.h().s} ${v} ${b.again()}\n`; } r += watched() + "\n" + uses() + "\n"; }
					return r;
				}
				string shown = all();
				shown + log;
			)", false, false, false);   // no store of an element: no ELEM_PUT
		});

		// a local, a temporary, a call's result, an element of the array that grows, a subclass, a field, a T&, a var's, a map's and a handle's object
		test("a_pushed_class_value_is_a_copy_or_the_temporary_itself", [this]() {
			agrees(R"JAI(
				class S { string name; int f; S(int a) { f = a; name = "n" + to_string(a); } }
				class D : S { int g; D(int a) : S(a) { g = a * 10; } }
				class E { int f; int g; E(int a) { f = a; g = a; } }
				class H { S s = S(7); array<S> kept; S& there() { return s; } S copy() { return s; } }
				S made(int a) { return S(a); }
				S built(int a) { S s = S(a); s.f += 1; return s; }
				string all(array<S>& xs) { string r = ""; for (auto& x : xs) { r += `${x.name}:${x.f}:${reflect::type_of(x)} `; } return r; }
				string alle(array<E>& xs) { string r = ""; for (auto& x : xs) { r += `${x.f},${x.g} `; } return r; }
				string run() {
					string out = ""; array<S> xs; array<E> es;
					S s = S(1); xs.push(s); s.f = 50; s.name += "!"; xs.push(s); xs.push(S(2)); xs.push(made(3)); xs.push(built(4)); out += all(xs) + s.name + "|";
					for (int i = 0; i < 40; ++i) { xs.push(xs[i % 3]); es.push(E(i)); es.push(es[i / 2]); } xs[0].f = 99; es[0].f = 98; out += all(xs) + alle(es) + "|";
					D d = D(6); xs.clear(); xs.push(d); xs.push(D(7)); S base = D(8); xs.push(base); base.f = 1; d.g = 1; out += all(xs) + "|";
					H h; xs.push(h.s); xs.push(h.there()); xs.push(h.copy()); h.s.f = 3; h.kept.push(h.s); h.kept.push(h.there()); h.s.f = 4; out += all(xs) + all(h.kept) + "|";
					var v = S(11); xs.push(v); v.f = 12; var w = 5; w = S(13); xs.push(w); w.f = 14; map<string, S> m; m["k"] = S(15); xs.push(m["k"]); m["k"].f = 16; out += all(xs) + "|";
					shared_ptr<S> p = make_shared<S>(17); xs.push(p); p.f = 18; array<S> ys = [S(19), S(20)]; xs.push(ys[1]); ys[1].f = 21; for (auto& y : ys) { xs.push(y); y.f = 0; } for (S y : ys) { xs.push(y); } out += all(xs) + "|";
					array<var> vs; vs.push(s); vs.push(S(22)); s.f = 23; out += `${vs[0].f} ${vs[1].f}|`;
					S& r = xs[1]; xs.push(S(24)); xs.push(r); r.f = 25; out += all(xs) + "|";
					E& q = es[1]; es.push(E(5)); es.push(q); q.g = 77; out += alle(es) + "|";
					array<array<S>> grid; grid.push([]); grid[0].push(s); grid[0].push(S(26)); grid.push(xs); out += `${grid[0].size()} ${grid[1].size()} ${grid[0][1].f}`;
					return out;
				}
				run() + run() + run();
			)JAI", false, false, false);
		});

		test("a_pushed_class_value_whose_copy_or_death_is_seen", [this]() {
			agrees(R"JAI(
				int copies = 0; string log_ = "";
				class C { int f; string t = "t"; C(int a) { f = a; } C(const C& o) { f = o.f + 100; copies++; } }
				class N { C c = C(1); string t = "u"; }
				class X { string t; X(string a) { t = a; } ~X() { log_ += "~" + t; } }
				class B { X x = X("in"); int f = 0; }
				class F { int f = 0; string t = "x"; function<int()> get; F(int a) { f = a; get = [this]() { return f; }; } }
				class T { int f; string t = "y"; T(int a) { f = a; } T(const T& o) { f = o.f; throw "copy " + to_string(f); } }
				string run() {
					string out = "";
					array<C> cs; C c = C(1); cs.push(c); cs.push(C(2)); cs.push(cs[0]); cs.insert(0, c); cs.insert(1, C(3)); for (auto& x : cs) { out += `${x.f} `; } out += `${copies}|`; copies = 0;
					array<N> ns; N n; ns.push(n); ns.push(N()); ns.insert(1, n); for (auto& x : ns) { out += `${x.c.f} `; } out += `${copies}|`;
					array<X> xs; X x = X("a"); xs.push(x); log_ += "."; xs.push(X("b")); log_ += "."; xs.insert(0, x); log_ += "."; xs.insert(1, X("c")); log_ += "."; x.t = "z"; xs.clear(); out += log_ + "|"; log_ = "";
					array<B> bs; B b; bs.push(b); log_ += "."; bs.push(B()); log_ += "."; bs.pop(); log_ += "."; bs.clear(); out += log_ + "|"; log_ = "";
					array<F> fs; F f = F(1); fs.push(f); fs.push(F(2)); f.f = 5; fs[0].f = 7; fs[1].f = 8; fs.insert(0, f); f.f = 6; out += `${fs[0].get()} ${fs[1].get()} ${fs[2].get()} ${f.get()}|`;
					array<T> ts; T t = T(4); try { ts.push(t); } catch (e) { out += e; } try { ts.push(T(5)); } catch (e) { out += e; } try { ts.insert(0, t); } catch (e) { out += e; } out += `${ts.size()}`;
					return out;
				}
				run() + log_;
			)JAI", false, false, false);
		});

		// references stand to elements the insert moves up; an index outside is the builtin's to refuse
		test("a_class_value_is_inserted_where_its_index_says", [this]() {
			agrees(R"JAI(
				class S { string name; int f; S(int a) { f = a; name = "n" + to_string(a); } }
				class D : S { D(int a) : S(a) {} }
				class E { int f; int g; E(int a) { f = a; g = a; } }
				string all(array<S>& xs) { string r = ""; for (auto& x : xs) { r += `${x.name}:${x.f}:${reflect::type_of(x)} `; } return r; }
				string alle(array<E>& xs) { string r = ""; for (auto& x : xs) { r += `${x.f},${x.g} `; } return r; }
				string run() {
					string out = ""; array<S> xs; array<E> es; S s = S(1); E e = E(1);
					xs.insert(0, s); xs.insert(1, S(2)); xs.insert(0, S(3)); xs.insert(1, xs[2]); xs.insert(xs.size(), D(4)); s.f = 50; out += all(xs) + "|";
					es.insert(0, e); es.insert(1, E(2)); es.insert(0, E(3)); es.insert(1, es[2]); e.f = 50; out += alle(es) + "|";
					for (int i = 0; i < 30; ++i) { xs.insert(i % (xs.size() + 1), xs[i % xs.size()]); es.insert(i % (es.size() + 1), es[i % es.size()]); } out += all(xs) + alle(es) + "|";
					S& r = xs[3]; E& q = es[3]; xs.insert(2, S(60)); es.insert(2, E(60)); xs.insert(9, r); es.insert(9, q); r.f = 61; q.f = 61; out += all(xs) + alle(es) + "|";
					for (int at : [-1, 1000]) { try { xs.insert(at, s); } catch (x) { out += `${x} `; } try { es.insert(at, E(1)); } catch (x) { out += `${x} `; } } out += `${xs.size()} ${es.size()}|`;
					array<int> ns = [1, 2]; ns.insert(1, 9); array<string> ts = ["a"]; ts.insert(0, "b"); array<shared_ptr<S>> hs; hs.insert(0, make_shared<S>(5)); hs.insert(0, hs[0]); array<var> vs = [1]; vs.insert(0, s); vs.insert(0, "x"); s.f = 4;
					out += `${ns} ${ts} ${hs[0].use_count()} ${vs[1].f} ${vs.size()}|`;
					array<S> big; for (int i = 0; i < 1500; ++i) { big.push(s); } big.insert(3, S(70)); big.insert(1400, S(71)); out += `${big.size()} ${big[3].f} ${big[4].f} ${big[1400].f} ${big[1401].f}|`;
					map<string, array<S>> by; by["a"] = []; by["b"] = []; for (int i = 0; i < 6; ++i) { by[i % 2 == 0 ? "a" : "b"].push(S(i)); by["a"].insert(0, s); } out += all(by["a"]) + all(by["b"]);
					return out;
				}
				run() + run() + run();
			)JAI", false, false, false);
		});

		test("lanes_of_a_parallel_loop_push_and_insert", [this]() {
			agrees(R"JAI(
				class S { string name; int f; S(int a) { f = a; name = "n" + to_string(a); } }
				class E { int f; int g; E(int a) { f = a; g = a; } }
				string lane(const array<S>& given, int i) {
					array<S> xs; array<E> es; S s = S(i % 3); E e = E(i % 3);
					for (int k = 0; k < 9; ++k) { xs.push(s); s.f++; xs.push(S(k)); xs.push(given[k % given.size()]); xs.insert(k % 2, s); es.push(e); es.push(E(k)); es.insert(1, e); }
					string r = ""; for (auto& x : xs) { r += `${x.f}${x.name} `; } for (auto& x : es) { r += `${x.f} `; } return r;
				}
				string run() {
					array<S> given; for (int i = 0; i < 4; ++i) { given.push(S(i)); } array<string> out; for (int i = 0; i < 48; ++i) { out.push(""); }
					parallel_for (int i = 0; i < 48; ++i) { out[i] = lane(given, i); }
					int same = 0; for (int i = 0; i < 48; ++i) { if (out[i] == out[i % 3]) { same++; } } return `${same} ${out[0]} ${out[1]}`;
				}
				run() + run() + run();
			)JAI", false, false, false);
		});

		// a nocopy class; an object that pushes itself, once as its base; a class that holds an array of itself
		test("what_a_push_cannot_take_goes_to_the_builtin", [this]() {
			agrees(R"JAI(
				nocopy class O { string t = "o"; }
				class S { string name; int f; S(int a) { f = a; name = "n"; } void into(array<S>& xs) { f++; xs.push(this); f++; } }
				class K { array<K> seen; string t = "k"; int f = 0; K() { f = 1; } }
				class P { string t = "p"; int f = 0; P() {} }
				class Q : P { int g = 5; Q(array<P>& xs) : P() { xs.push(this); g = 6; xs.push(this); } }
				string run() {
					string out = ""; array<S> xs; S s = S(1); s.into(xs); s.into(xs); for (auto& x : xs) { out += `${x.f} `; }
					array<P> ps; Q q = Q(ps); for (auto& p : ps) { out += `${reflect::type_of(p)}${p.f} `; }
					array<K> ks; K k; ks.push(k); ks.push(ks[0]); k.seen.push(k); k.seen.push(ks[1]); ks.push(k); k.seen[0].f = 9; out += `${ks[2].seen.size()} ${ks[2].seen[0].f} ${k.seen[0].f}|`;
					array<O> os; try { os.push(O()); } catch (e) { out += `${e} `; } try { os.insert(0, O()); } catch (e) { out += `${e} `; } out += to_string(os.size());
					return out;
				}
				run() + run() + run();
			)JAI", false, false, false);
		});

		test("a_push_whose_result_is_returned", [this]() {
			agrees(R"JAI(
				class S { string name; int f; S(int a) { f = a; name = "n"; } }
				array<S> xs; S s = S(1);
				auto keep = [&](S v) { return xs.push(v); };
				void add(S v) { return xs.push(v); }
				keep(s); add(S(2)); s.f = 3; add(s);
				string r = ""; for (auto& x : xs) { r += `${x.f} `; } r;
			)JAI", false, false, false);
		});

		test("a_pushed_object_with_a_host_part", [this]() {
			agrees(R"JAI(
				class Layer : Part { string t = "l"; int extra = 2; Layer() : super() {} }
				string run() { array<Layer> xs; Layer l; l.v = 5; xs.push(l); l.v = 6; l.extra = 3; xs.push(l); xs.push(Layer()); xs.insert(1, l); string r = ""; for (auto& x : xs) { r += `${x.v} ${x.extra} `; } return r; }
				run() + run();
			)JAI", false, true, false);
		});

		test("a_class_that_gains_a_field_between_two_pushes", [this]() {
			agrees(R"JAI(
				class P { string s; int id = 0; P(int i) { id = i; s = `p${i}`; } }
				class Q { int id = 0; Q(int i) { id = i; } }
				array<P> ps; array<Q> qs;
				void add(int act) {
					P p = P(1); Q q = Q(1);
					for (int k = 0; k < 4; ++k) {
						ps.push(p); ps.push(P(k)); ps.insert(1, p); qs.push(q); qs.push(Q(k)); qs.insert(1, q);
						if (k == act) { reload("class P { string s; int id = 0; int more = 7; P(int i) { id = i; s = `p${i}`; } } class Q { int id = 0; string more = \"m\"; Q(int i) { id = i; } }"); }
						p.id += 10; q.id += 10;
					}
				}
				add(-1); add(1); add(-1); string r = "";
				reload("for (auto& p : ps) { r += `${p.s}/${p.id}/${p.more} `; p.more = p.id; } for (auto& q : qs) { r += `${q.id}/${q.more} `; }"); add(-1);
				reload("for (auto& p : ps) { r += `${p.id}/${p.more} `; }"); r;
			)JAI", false, false, false);
		});

		// the copies charge what they take, the push that takes too much raises, and the array gives it back
		test("pushed_class_values_count_against_the_memory_cap", [this]() {
			for (const char* const add : { "xs.push(s);", "xs.push(S(i));", "xs.insert(0, s);", "return xs.push(s);" }) {
				auto eng = engine_for(way::shipped);
				eng->add_function("mem", [raw = eng.get()]() { return static_cast<int64_t>(detail::engine_access::execution_limits(*raw).memory_used); });
				eng->execute(std::string("class S { string t = \"t\"; int f; S(int a) { f = a; } } array<S> xs; S s = S(1); void add(int i) { ") + add + R"JAI( }
					string fill() { try { for (int i = 0; i < 100000; ++i) { add(i); } return "full"; } catch (e) { return "" + e; } }
					int before = 0; int during = 0; string said = "";)JAI");
				eng->memory_cap(1000000);
				eng->execute("add(0); xs.clear(); before = mem(); said = fill(); during = mem(); xs = [];");
				const std::string ended = eng->execute("`${said} ${during > before + 500000} ${mem() - before < 20000}`;").as_string();
				eng->memory_cap(0);
				check_eq(std::string("Script memory cap exceeded (1000000 bytes) - raise engine::memory_cap or break up the work true true"), ended, add);
			}
		});

		test("pushes_while_a_debugger_is_attached", [this]() {
			const std::string source = R"JAI(
				class S { string t; int f; S(int a) { f = a; t = `t${a}`; } }
				string run() { array<S> xs; S s = S(1); for (int i = 0; i < 6; ++i) { xs.push(s); s.f++; xs.push(S(i)); xs.insert(1, s); } string r = ""; for (auto& x : xs) { r += `${x.f}${x.t} `; } return r; }
				run();
			)JAI";
			auto watched = engine_for(way::shipped);
			watched->debugger().set_enabled(true);
			const std::string answer = watched->execute(source).as_string();
			watched->debugger().detach();
			check_eq(engine_for(way::interpreter)->execute(source).as_string(), answer);
		});

		// a by-value return of an element, an entry, a member, a local, a parameter or part of a temporary: one copy, made before what it is read from goes
		test("an_element_is_returned_by_value", [this]() {
			agrees(R"(
				string log = "";
				class C { int id; string s; C(int i) { id = i; s = `s${i}`; } C(const C& o) { id = o.id; s = o.s; log += `c${id} `; } ~C() { log += `~${id} `; } }
				class D { int id; string s; D(int i) { id = i; s = `d${i}`; } ~D() { log += `~${id} `; } }
				class P { int id; string s; P(int i) { id = i; s = `p${i}`; } }
				class Q { int id; float w = 0.5; Q(int i) { id = i; } }
				class Box { array<C> cs; array<D> ds; array<P> ps; array<Q> qs; array<array<int>> rows; map<string, P> table; map<string, array<int>> lists; P one = P(70);
					C c(int i) { return cs[i]; } D d(int i) { return ds[i]; } P p(int i) { return ps[i]; } Q q(int i) { return qs[i]; }
					P either(bool b) { return b ? ps[0] : one; } P field() { return one; } array<int> row(int i) { return rows[i]; } int cell(int i, int j) { return rows[i][j]; }
					P entry(string k) { return table[k]; } array<int> list(string k) { return lists[k]; } var any(int i) { return ps[i]; } auto same(int i) { return ps[i]; } P& place(int i) { return ps[i]; }
					Box self() { return this; } P last() { P x = ps[1]; x.s += "+"; return x; } P given(P x) { return x; } C cgiven(C x) { return x; } C clocal() { C x = cs[1]; x.id += 100; return x; } C& cplace(int i) { return cs[i]; } C through(int i) { return cplace(i); } }
				class Pick { array<P> ps; P operator[](int i) { return ps[i]; } }
				class PickRef { array<P> ps; P& operator[](int i) { return ps[i]; } }
				array<C> made() { array<C> r; r.push(C(1)); r.push(C(2)); log += "made "; return r; }
				C first() { return made()[0]; }
				C late() { array<C> xs = made(); log += "| "; return xs[1]; }
				D dlate() { array<D> xs; xs.push(D(11)); xs.push(D(12)); log += "| "; return xs[1]; }
				P tried(array<P>& a, int i) { try { return a[i]; } catch (e) { log += `${e} `; } return a[0]; }
				P picked(Pick& p, int i) { return p[i]; }
				P pickedref(PickRef& p, int i) { return p[i]; }
				var untyped(var& a, int i) { return a[i]; }
				P past(array<P>& a, int i) { return a[i]; }
				function lam = [](array<P>& a) -> P { return a[1]; };
				class Base { int n; string t; Base(int i) { n = i; t = "b"; } string who() { return `B${n}`; } }
				class Der : Base { string more; Der(int i) : Base(i) { more = "m"; } string who() override { return `D${n}${more}`; } }
				Base based(array<Base>& a, int i) { return a[i]; }
				string all() {
					Box b; string r = "";
					for (int i = 0; i < 3; i++) { b.cs.push(C(i)); b.ds.push(D(i)); b.ps.push(P(i)); b.qs.push(Q(i)); b.rows.push([i, i + 1]); b.table[`k${i}`] = P(i + 20); b.lists[`k${i}`] = [i]; }
					log = "";
					for (int k = 0; k < 4; k++) {
						C c = b.c(1); c.id = 50; D d = b.d(2); d.id = 60; log += "/ ";
						P p = b.p(0); p.s = "changed"; P p2 = b.either(true); p2.s += "x"; P p3 = b.either(false); p3.s += "y"; P f = b.field(); f.s = "f"; Q q = b.q(1); q.w = 9.0;
						array<int> row = b.row(1); row.push(9); P en = b.entry("k1"); en.s += "e"; array<int> li = b.list("k2"); li.push(5); var v = b.any(1); v.s = "v"; auto sm = b.same(2); sm.s = "sm"; b.place(2).id = 200 + k;
						P la = b.last(); P g = b.given(b.ps[0]); g.s += "g"; C cg = b.cgiven(b.cs[0]); log += "g "; C cl = b.clocal(); log += "l "; C th = b.through(2); th.id = 90; log += "t ";
						r += `${b.ps[0].s} ${b.ps[1].s} ${b.ps[2].id} ${b.one.s} ${b.qs[1].w} ${b.rows[1]} ${b.cell(1, 1)} ${b.table["k1"].s} ${b.lists["k2"]} ${la.s} ${g.s} ${p2.s} ${p3.s} ${en.s} ${v.s} ${sm.s} ${cl.id} ${b.cs[1].id} ${row.size()} ${li.size()}\n`;
					}
					r += log + "\n"; log = "";
					{ C a = first(); log += "first "; C l = late(); log += "late "; D dl = dlate(); log += "dlate "; }
					r += log + "\n"; log = "";
					Pick pk; PickRef pr; for (int i = 0; i < 2; i++) { pk.ps.push(P(i)); pr.ps.push(P(i)); }
					for (int k = 0; k < 3; k++) { P a = picked(pk, 1); a.s = "z"; P c = pickedref(pr, 1); c.s = "z"; P t = tried(b.ps, 1); t.s = "z"; P u = tried(b.ps, 9); var w = untyped(b.ps, 1); w.s = "z"; P l = lam(b.ps); l.s = "z"; try { P q = past(b.ps, 7); } catch (e) { log += `${e} `; } r += `${pk.ps[1].s} ${pr.ps[1].s} ${b.ps[1].s} ${u.s} `; }
					array<Base> bs; bs.push(Base(1)); bs.push(Der(2)); for (int k = 0; k < 4; k++) { Base x = based(bs, k % 2); x.n += 10; r += `${x.who()} ${bs[k % 2].who()} ${reflect::type_name(x)} `; }
					Box me = b.self(); me.one.s = "mine"; r += `${b.one.s} ${b.one.id}\n`;
					return r + log;
				}
				all();
			)", false, false, false);   // no store of an element: no ELEM_PUT
		});

		// what an untyped, a deduced and a typed return make of a container's element, and the errors of those that do not convert
		test("a_returned_value_keeps_its_type", [this]() {
			agrees(R"(
				using math::vec3;
				class P { int id; P(int i) { id = i; } }
				class Bag { array<var> any; map<string, var> table; array<vec3> dots; vec3 one = vec3(1.0, 2.0, 3.0); array<array<P>> grid; map<int, array<P>> buckets;
					var get(int i) { return any[i]; } auto deduced(int i) { return any[i]; } var look(string k) { return table[k]; } vec3 dot(int i) { return dots[i]; } vec3 field() { return one; } vec3 sum(int i) { return dots[i] + one; } vec3 local(int i) { vec3 v = dots[i]; v.x = 9.0; return v; } vec3 given(vec3 v) { return v; }
					array<P> line(int y) { return grid[y]; } P cell(int y, int x) { return grid[y][x]; } array<P> bucket(int k) { return buckets[k]; } P second(int k) { return buckets[k][1]; } array<P> built(int n) { array<P> r; for (int i = 0; i < n; i++) { r.push(P(i)); } return r; } map<string, int> tally(int n) { map<string, int> m; for (int i = 0; i < n; i++) { m[`k${i}`] = i; } return m; } map<string, var> all() { return table; } }
				int whole(array<var>& a, int i) { return a[i]; }
				float real(array<var>& a, int i) { return a[i]; }
				string text(array<var>& a, int i) { return a[i]; }
				P object(array<var>& a, int i) { return a[i]; }
				array<int> ints(array<var>& a, int i) { return a[i]; }
				P branch(array<P>& a, bool b, int i) { if (b) { return a[i]; } P made = P(7); return made; }
				P whichever(array<P>& a, bool b, int i) { return b ? a[i] : P(8); }
				P nested(array<P>& a, int i) { return branch(a, true, i); }
				string kind(var v) { return reflect::type_name(v); }
				string run() {
					Bag b; b.any = [1, 2.5, "t", P(3), [1, 2], null, true, 'c']; b.table["a"] = 5; b.table["p"] = P(6); b.table["l"] = [7]; for (int i = 0; i < 3; i++) { b.dots.push(vec3(i, i, i)); b.grid.push([P(i), P(i + 1)]); b.buckets[i] = [P(i * 2), P(i * 3)]; }
					string r = "";
					for (int k = 0; k < 5; k++) {
						for (int i = 0; i < b.any.size(); i++) { var v = b.get(i); auto a = b.deduced(i); r += `${kind(v)} ${kind(a)} ${kind(b.get(i))}, `; }
						var free = b.get(0); free = "now text"; var copy = b.get(3); copy.id = 40; auto same = b.get(3); same.id = 41; var list = b.get(4); list.push(3); r += `${free} ${b.any[3].id} ${b.any[4]} ${copy.id} ${same.id} ${list.size()} `;
						var la = b.look("a"); var lp = b.look("p"); lp.id = 60; var ll = b.look("l"); ll.push(8); r += `${la} ${b.table["p"].id} ${b.table["l"]} ${lp.id} ${ll.size()} `;
						vec3 d = b.dot(1); d.y = 5.0; vec3 f = b.field(); f.x = 7.0; vec3 s = b.sum(2); vec3 l = b.local(2); vec3 g = b.given(b.dots[0]); g.z = 4.0; r += `${b.dots[1]} ${b.one} ${s} ${l} ${b.dots[2]} ${b.dots[0]} ${d} ${f} ${g} `;
						array<P> line = b.line(1); line[0].id = 90; line.push(P(5)); P cell = b.cell(2, 1); cell.id = 91; array<P> bucket = b.bucket(1); bucket[1].id = 92; P second = b.second(2); second.id = 93; r += `${b.grid[1][0].id} ${b.grid[1].size()} ${b.grid[2][1].id} ${b.buckets[1][1].id} ${b.buckets[2][1].id} ${line.size()} ${cell.id} ${second.id} ${b.built(3)[2].id} ${b.tally(4)["k3"]} `;
						map<string, var> all = b.all(); all["a"] = 0; r += `${b.table["a"]} ${all["a"]} ${whole(b.any, 0)} ${real(b.any, 0)} ${text(b.any, 2)} ${object(b.any, 3).id} ${ints(b.any, 4)} `;
						try { P bad = object(b.any, 0); r += `${bad.id} `; } catch (e) { r += `${e} `; } try { array<int> bad = ints(b.any, 3); r += "?"; } catch (e) { r += `${e} `; } try { r += `${whole(b.any, 1)} `; } catch (e) { r += `${e} `; }
						P x = branch(b.grid[0], true, 1); x.id = 70; P y = branch(b.grid[0], false, 1); P z = whichever(b.grid[0], true, 1); z.id = 71; P w = whichever(b.grid[0], false, 0); P n = nested(b.grid[0], 1); n.id = 72; r += `${b.grid[0][1].id} ${x.id} ${y.id} ${z.id} ${w.id} ${n.id}\n`;
					}
					return r;
				}
				run();
			)", false, false, false);   // no store of an element: no ELEM_PUT
		});

		// a copy constructor that raises in a return: a catch around the return goes on, and the return behind it is the result
		test("a_copy_that_throws_leaves_its_return", [this]() {
			agrees(R"(
				string log = "";
				class T { int id; T(int i) { id = i; } T(const T& o) { log += `c${o.id} `; id = o.id; if (id == 13) { throw "thirteen"; } } ~T() { log += `~${id} `; } }
				class Own { T one = T(1); array<T> many; T field() { try { return one; } catch (e) { log += `caught ${e} `; } return T(2); } var loose() { try { return one; } catch (e) { log += `caught ${e} `; } return T(3); }
					T at(int i) { try { return many[i]; } catch (e) { log += `caught ${e} `; } return T(4); } var any(int i) { try { return many[i]; } catch (e) { log += `caught ${e} `; } return T(5); } T bare(int i) { return many[i]; } var barevar(int i) { return many[i]; } }
				T param(T t) { try { return t; } catch (e) { log += `caught ${e} `; } return T(6); }
				var paramvar(T t) { try { return t; } catch (e) { log += `caught ${e} `; } return T(7); }
				string run() {
					Own o; o.many.push(T(8)); o.many.push(T(9));
					for (int k = 0; k < 4; k++) {
						if (k == 2) { o.one.id = 13; o.many[1].id = 13; }
						log += `[${k} `; { T a = o.field(); log += `${a.id} `; } { var a = o.loose(); log += `${a.id} `; } { T a = o.at(1); log += `${a.id} `; } { var a = o.any(1); log += `${a.id} `; }
						try { T a = o.bare(1); log += `${a.id} `; } catch (e) { log += `out ${e} `; } try { var a = o.barevar(1); log += `${a.id} `; } catch (e) { log += `out ${e} `; }
						{ T a = param(o.many[0]); log += `${a.id} `; } { var a = paramvar(o.many[0]); log += `${a.id} `; } log += "] ";
					}
					return log;
				}
				run();
			)", false, false, false);   // no store of an element: no ELEM_PUT
		});

		// the array an element was read from is let go before the store, so what the store destroys or calls finds it gone, or ends it itself
		test("the_array_an_element_came_from_goes_before_the_store", [this]() {
			agrees(R"(
				string log = "";
				class C { int id = 0; C(int i) { id = i; } ~C() { log += `d${id} `; } }
				array<shared_ptr<C>> made(int n) { array<shared_ptr<C>> r; for (int i = 0; i < n; ++i) { r.push(make_shared<C>(100 + i)); } return r; }
				void run(array<shared_ptr<C>>& a) { int i = 0; a[i] = made(3)[i + 1]; log += "| "; a[i + 1] = made(2)[i]; log += "| "; }
				void all() { array<shared_ptr<C>> a; a.push(make_shared<C>(1)); a.push(make_shared<C>(2)); run(a); log += "end "; }
				all(); log;
			)");
			agrees(R"(
				string log = "";
				class C { int id = 0; int act = 0; C(int i, int k) { id = i; act = k; } ~C() { log += `d${id} `; if (act == 1) { src = []; log += "cleared "; } } }
				array<shared_ptr<C>> src;
				class S { int id = 0; string pad = "p"; S(int i) { id = i; } S(const S& o) { id = o.id; } ~S() { log += `s${id} `; } S& operator=(const S& o) { id = o.id; if (o.id == 21) { from = []; log += "emptied "; } return this; } }
				array<S> from;
				void run(array<shared_ptr<C>>& a, array<shared_ptr<C>>& b, array<S>& p, array<S>& q) { int i = 0; a[i] = b[i + 1]; log += "| "; p[i] = q[i + 1]; log += "| "; }
				void all() {
					array<shared_ptr<C>> a; a.push(make_shared<C>(1, 1)); for (int i = 0; i < 3; ++i) { src.push(make_shared<C>(10 + i, 0)); }
					array<S> p; p.push(S(1)); for (int i = 0; i < 3; ++i) { from.push(S(20 + i)); }
					log = ""; run(a, src, p, from); log += "end ";
				}
				all(); log;
			)");
		});

		// a site that keeps finding what it does not take goes to the words behind it for good, and answers as before when it is given what it takes
		test("a_site_that_keeps_missing_stops_asking", [this]() {
			agrees(R"(
				class P { int id = 0; string s = "p"; P(int i) { id = i; } }
				class Box {
					map<int, shared_ptr<P>> m; array<array<int>> rows; array<uint8> b; array<char> c; var any = [];
					void put(int k, shared_ptr<P> p, array<int>& r, int v, char z) { m[k] = p; rows[k] = r; b[k] = v; c[k] = z; any[k] = r; }
				}
				void store(var& a, int i, var v) { a[i] = v; }
				void move(var& a, var& b, int i) { a[i] = b[i + 1]; }
				string run() {
					Box x; shared_ptr<P> p = make_shared<P>(4); array<int> r = [1, 2]; for (int i = 0; i < 40; ++i) { x.rows.push([]); x.b.push(0); x.c.push('a'); x.any.push(0); }
					for (int k = 0; k < 40; ++k) { x.put(k, p, r, k * 3, 'z'); r[0] = k; }
					string s = `${p.use_count()} ${x.m.size()} ${x.rows[39][0]} ${x.rows[5][0]} ${x.b[39]} ${x.c[7]} ${x.any[20][0]} `;
					try { x.put(3, p, r, 300, 'y'); } catch (e) { s += `${e} `; }
					var a = [1, 2, 3, 4]; var b = [P(7), P(8), 9, "ten"]; var t = "t";
					for (int k = 0; k < 40; ++k) { store(a, k % 4, b[k % 2]); a[0].id += k; }
					s += `${a[0].id} ${b[0].id} `;
					for (int k = 0; k < 40; ++k) { store(a, k % 4, k); }
					for (int k = 0; k < 30; ++k) { try { move(a, b, k % 5); } catch (e) { s += k < 5 ? `${e} ` : ""; } }
					return s + `${a[0].id} ${a[1]} ${a[2]} ${a[3]}`;
				}
				run();
			)");
			// a class's own copy that comes to the same site again and has it stop asking
			agrees(R"(
				int depth = 0; string log = "";
				class S { string name; int id = 0; S(int i) { name = `n${i}`; id = i; }
					S& operator=(const S& o) { id = o.id; name = o.name; if (depth < 1) { ++depth; for (int k = 0; k < 40; ++k) { poke(k); } --depth; } return this; } }
				class B { array<S> own; array<array<S>> rows; }
				B box;
				var any = [0, 0]; var from = [[1, 2], [3, 4]];
				void put(var& to, var& rows, int y, int i) { to[i] = rows[y][i + 1]; }
				void poke(int k) { put(any, from, k % 2, 0); any[1] = k; }
				string run() {
					array<S> to; array<array<S>> rows; for (int y = 0; y < 2; ++y) { array<S> r; for (int x = 0; x < 3; ++x) { r.push(S(y * 10 + x)); } rows.push(r); to.push(S(-1)); }
					string s = ""; for (int k = 0; k < 6; ++k) { put(to, rows, k % 2, k % 2); s += `${to[0].id} ${to[1].id} ${any[0]} ${rows[0].size()} | `; }
					return s + `${to[0].name} ${to[1].name} ${rows[1][2].name} ${rows.size()}`;
				}
				run();
			)");
		});

		// a handle's store shares: the count follows it, and the object it replaced dies at the store when that was its last
		test("handles_share_and_the_last_one_replaced_dies_at_the_store", [this]() {
			agrees(R"(
				string log = "";
				class N { int id = 0; N(int i) { id = i; } ~N() { log += `~${id} `; } }
				void run(array<shared_ptr<N>>& a, array<shared_ptr<N>>& b) {
					int i = 0; shared_ptr<N> t = a[i]; a[i] = a[i + 1]; a[i + 1] = t; log += `${t.use_count()} `;
					a[i] = b[i]; log += `${a[0].use_count()} `; a[i] = a[i]; log += `${b[0].use_count()} `; a[i + 1] = null; log += `${t.use_count()} `; t = null; log += "| ";
					b[i + 1] = a[i + 1]; log += `${b[1] == null} `; a[i + 1] = make_shared<N>(30); log += `${a[1].id} ${a[1].use_count()} `; a[i + 1] = b[i]; log += "end ";
				}
				{ array<shared_ptr<N>> p; array<shared_ptr<N>> q; for (int i = 0; i < 2; ++i) { p.push(make_shared<N>(i)); q.push(make_shared<N>(10 + i)); } run(p, q); }
				log;
			)");
			agrees(R"(
				class B { int v = 1; string who() { return `B${v}`; } }
				class D : B { string who() override { return `D${v}`; } }
				string run(array<shared_ptr<B>>& a, array<shared_ptr<D>>& d, array<weak_ptr<B>>& w) {
					int i = 0; a[i] = d[i]; a[i + 1] = a[i]; d[0].v = 6; w[i] = a[i]; w[i + 1] = w[i]; string r = `${a[0].who()} ${a[1].who()} ${d[0].use_count()} ${w[1].lock().who()}`; return r;
				}
				array<shared_ptr<B>> a = [make_shared<B>(), make_shared<B>()]; array<shared_ptr<D>> d = [make_shared<D>()]; array<weak_ptr<B>> w = [a[0], a[1]]; run(a, d, w);
			)");
		});

		// the destructor a store runs may grow the array, empty it, or read the element just written
		test("a_replaced_handles_destructor_may_touch_the_array", [this]() {
			for (const char* act : { "for (int i = 0; i < 100; ++i) { kept.push(null); }", "kept.clear();", "kept = [];", "log += `${kept[0] == null} ${kept.size()} `;", "kept[0] = null;" }) {
				agrees(std::string("string log = \"\"; int depth = 0; array<shared_ptr<N>> kept;\nclass N { int id = 0; N(int i) { id = i; } ~N() { log += `~${id} `; if (id == 1) { ") + act + R"( } } }
					void run(array<shared_ptr<N>>& b) { int i = 0; kept[i] = b[i]; log += `${kept.size()} ${b[0].use_count()} `; if (kept.size() > 1) { kept[i + 1] = b[i]; log += `${kept[1].id} `; } }
					class H { array<shared_ptr<N>> own; void put(shared_ptr<N> n) { int i = 0; own[i] = n; log += `${own[0].id} `; } }
					{ kept.push(make_shared<N>(1)); kept.push(make_shared<N>(2)); array<shared_ptr<N>> q = [make_shared<N>(3)]; run(q); H h = H(); h.own.push(make_shared<N>(4)); h.put(q[0]); }
					log += `${kept.size()}`; log;)");
			}
		});

		// the store that let go a last handle whose destructor raises is the statement that raised: nothing behind it runs
		test("a_replaced_handles_destructor_may_raise", [this]() {
			agrees(R"(
				class D { int id = 0; D(int i) { id = i; } ~D() { if (id % 10 == 0) { throw `${id} died`; } } }
				string run(array<shared_ptr<D>>& a, array<shared_ptr<D>>& b, map<string, int>& m, int i) {
					int n = 0; string k = "k";
					try { a[i] = b[i + 1]; n = n + 1; n = n * 10; } catch (e) { return `caught ${e} n=${n} ${a[i].id}`; }
					try { shared_ptr<D> d = b[0]; b[0] = nullptr; a[i + 1] = d; d = nullptr; m[k] = n; n = n + 5; b[i] = a[i]; a[i + 1] = b[i]; n = n + 7; } catch (e) { return `later ${e} n=${n} ${a[i + 1].id}`; }
					return `not caught n=${n}`;
				}
				string all() {
					string r = "";
					for (int first = 10; first < 13; ++first) {
						array<shared_ptr<D>> p; array<shared_ptr<D>> q; map<string, int> m;
						for (int i = 0; i < 3; ++i) { p.push(make_shared<D>(first + i * 100 + (i == 0 ? 0 : 1))); q.push(make_shared<D>(first == 11 && i == 0 ? 20 : 31 + i)); }
						r += run(p, q, m, 0) + "; ";
					}
					return r;
				}
				all();
			)");
		});

		// a text is shared until one of its holders is written
		test("texts_share_until_one_is_written", [this]() {
			agrees(R"(
				string run(array<string>& a, array<string>& b) {
					int i = 0; string t = a[i]; a[i] = a[i + 2]; a[i + 2] = t; t += "?"; string& seen = a[1]; a[i + 1] = b[i]; string r = `${seen} `;
					seen += "!"; r += `${a[1]} ${b[0]} `; b[i] = a[i]; b[0][0] = 'Z'; a[i + 1] = a[i + 1]; string word = "local"; a[i] = word; word += "s"; b[i + 1] = "literal";
					return r + `${a} ${b} ${t} ${word}`;
				}
				array<string> p = ["one long enough to live on the heap", "two", "three"]; array<string> q = ["four", "five"]; run(p, q);
			)");
		});

		test("untyped_elements_take_any_value", [this]() {
			agrees(R"(
				enum E { A, B }
				class V { int n = 0; V(int i) { n = i; } }
				class A { int n = 0; A(int i) { n = i; } A& operator=(int v) { n = v * 100; return this; } }
				string run(array<var>& v, var& w) {
					string r = "";
					for (int i = 0; i + 1 < v.size(); ++i) { var t = v[i]; v[i] = v[i + 1]; v[i + 1] = t; }
					int k = 0; v[k] = 5; v[k + 1] = "text"; v[k + 2] = null; v[k + 3] = 2.5; v[k + 4] = E::B; v[k] = v[k + 1]; r += `${v[0]} ${v[1]} ${v[2] == null} ${v[3]} ${v[4]} `;
					V one = V(1); v[k] = one; one.n = 2; r += `${v[0].n} `; v[k + 1] = v[k]; v[0].n = 9; r += `${v[1].n} `; v[k] = 3; r += `${v[0]} `;
					A a = A(4); v[k + 2] = a; v[k + 2] = 7; r += `${v[2].n} `; v[k + 3] = [1, 2]; v[k + 4] = v[k + 3]; v[3].push(3); r += `${v[3]} ${v[4]} `;
					w[k] = v[k]; w[k + 1] = w[k]; w[k] = 'c'; return r + `${w}`;
				}
				array<var> v = [1, "two", 3.5, true, 'x', [7]]; var w = [1, 2, 3]; run(v, w);
			)");
			agrees(R"(
				string run(var& v) { array<int>& typed = v; string r = ""; int i = 0; try { typed[i] = typed[i + 1]; r += `${v} `; typed[i + 1] = 5; r += `${v} `; typed[i] = typed[i + 2]; } catch (e) { r += `${e}`; } return r + ` ${v}`; }
				var v = [1, 2, "three"]; run(v);
			)", false, true);
		});

		// the containers a statement may name: a parameter, a reference, a field, another object's field, a global, an element that is an array
		test("a_container_is_read_where_its_name_leads", [this]() {
			agrees(R"(
				array<int> g = [1, 2, 3];
				class Box {
					array<int> data; array<int> other;
					Box() { data = [1, 2, 3, 4]; other = [5, 6, 7, 8]; }
					void move(int i, int j) { data[i] = data[j]; other[i] = data[j]; data[j] = other[0]; data[i + 1] = i; other[3] = j; g[i] = data[i]; data[j] = g[i + 1]; }
					void own(array<int>& out, int i) { out[i] = data[i]; data[i + 1] = out[i]; array<int>& alias = data; alias[i] = alias[i + 3]; data[0] = alias[2]; }
				}
				string run(array<int> mine, array<int>& ours, const array<int>& read, array<array<int>>& rows) {
					Box b = Box(); b.move(1, 2); b.own(ours, 0); b.data[1] = read[0]; int i = 0;
					mine[i] = ours[i]; ours[i + 1] = mine[i + 1]; mine[i + 2] = read[i + 1]; rows[i][i + 1] = rows[i + 1][i]; rows[i + 1] = rows[i]; rows[0][0] = 77; auto held = make_shared<Box>(); held.data[i] = held.other[i + 1];
					array<int>& row = rows[1]; row[i] = row[i + 1]; row[i + 1] = i;
					return `${b.data} ${b.other} ${mine} ${ours} ${rows} ${held.data} ${g}`;
				}
				array<int> a = [10, 20, 30]; array<int> c = [40, 50, 60]; array<array<int>> rows = [[1, 2], [3, 4]]; `${run(a, c, a, rows)} ${a}`;
			)");
			agrees(R"(
				class Grid { array<int> cells = [1, 2, 3]; int& operator[](int i) { return cells[(i + 3) % 3]; } }
				string run(map<int, int>& m, map<string, int>& names, string s, Grid& g) {
					int i = 1; m[i] = m[i + 1]; m[i + 5] = i; string key = "k"; names[key] = names["j"]; s[i] = s[i + 1]; g[i] = g[i + 1]; g[i + 1] = 9;
					return `${m} ${names} ${s} ${g.cells}`;
				}
				map<int, int> m = {1: 10, 2: 20}; map<string, int> n = {"j": 3}; Grid g = Grid(); run(m, n, "abc", g);
			)");
		});

		// a map's entry through a fetched container: made, replaced, converted or refused as its own store does, a class's operator= in place
		test("a_map_in_a_field_takes_its_entries", [this]() {
			agrees(R"(
				string log = "";
				class A { int n = 0; A(int i) { n = i; } A& operator=(int v) { log += `=${v} `; n = v * 10; return this; } }
				class Counts {
					map<string, int> words; map<int, float> wide; map<string, var> any;
					void take(string key, int n, var loose) { words[key] = n; wide[n] = n; words[key] = words[key] + 1; any[key] = loose; any[key] = n; any[key] = key; }
				}
				string run(Counts& c, map<int, string>& names, map<string, var>& held) {
					c.take("a", 3, true); c.take("b", 4, 'x'); int k = 5; string s = "five"; names[k] = s; s += "!"; names[k + 1] = s; string at = "obj"; held[at] = A(1); held[at] = k; at = "new"; held[at] = k;
					try { var bad = "text"; c.words[at] = bad; map<string, int>& w = c.words; w[at] = bad; } catch (e) { log += `${e} `; }
					try { map<string, int>& w = c.words; var key = 7; w[key] = k; } catch (e) { log += `${e} `; }
					return `${c.words} ${c.wide} ${c.any} ${names} ${held["obj"].n} ${held["new"]} ${log}`;
				}
				Counts c = Counts(); map<int, string> names; map<string, var> held; run(c, names, held);
			)");
		});

		// `T x = a[i]` takes the element's value: a copy of a class value or an array, a share of a handle or a text, converted where T asks
		test("a_declaration_takes_the_elements_value", [this]() {
			agrees(R"(
				enum E { A, B }
				class N { int id = 0; N(int i) { id = i; } }
				class S { string name = "s"; }
				string run(array<var>& v, array<E>& e, array<shared_ptr<N>>& h, array<string>& s, array<N>& n, array<S>& boxed, array<array<int>>& rows, array<bool>& b, array<char>& c, array<int>& num) {
					string r = "";
					for (int i = 0; i < 2; ++i) {
						var x = v[i]; r += `${x} `; x = 9; float f = num[i]; f += 0.5; var from = e[i]; E kind = e[i]; shared_ptr<N> p = h[i]; r += `${f} ${from} ${kind} ${p == null} ${h[0].use_count()} `;
						string t = s[i]; t += "+"; N one = n[i]; one.id = 50; S big = boxed[i]; big.name += "!"; array<int> row = rows[i]; row.push(8); bool on = b[i]; char letter = c[i]; var word = s[i]; var number = num[i]; number = "changed";
						r += `${t} ${s[i]} ${n[i].id} ${boxed[i].name} ${row} ${rows[i]} ${on} ${letter} ${word} ${number} ${num[i]}; `;
					}
					var object = v[2]; object.id = 77; var list = v[3]; list.push(4); float widened = v[0]; var none = v[4]; r += `${v[2].id} ${v[3]} ${widened} ${none == null} `;
					try { int refused = v[1]; r += `${refused}`; } catch (e) { r += `${e} `; }
					try { int i = 5; string gone = s[i]; } catch (e) { r += `${e}`; }
					return r;
				}
				array<var> v = [1, "two", N(3), [1, 2], null]; array<E> e = [E::B, E::A]; array<shared_ptr<N>> h = [make_shared<N>(5), null]; array<string> s = ["p", "q"]; array<N> n = [N(1), N(2)];
				array<S> boxed = [S(), S()]; array<array<int>> rows = [[1], [2]]; array<bool> b = [true, false]; array<char> c = ['y', 'z']; array<int> num = [6, 7];
				run(v, e, h, s, n, boxed, rows, b, c, num);
			)", false, false, false);
		});

		test("a_declaration_takes_an_untyped_elements_plain_value", [this]() {
			agrees(R"(
				enum Suit { clubs = 3, hearts };
				string tried(var& xs, int i, int way) {
					try {
						if (way == 0) { var x = xs[i]; string was = `${reflect::type_name(x)} ${x}`; x = "own"; return `${was} ${reflect::type_name(xs[i])}`; }
						if (way == 1) { auto x = xs[i]; return `${reflect::type_name(x)} ${x}`; }
						if (way == 2) { const var x = xs[i]; return `${reflect::type_name(x)} ${x}`; }
						if (way == 3) { int x = xs[i]; x += 1; return `${reflect::type_name(x)} ${x}`; }
						if (way == 4) { float x = xs[i]; x += 0.5; return `${reflect::type_name(x)} ${x}`; }
						if (way == 5) { bool x = xs[i]; return `${reflect::type_name(x)} ${x}`; }
						var x = xs[i]; xs[i] = 9; string was = `${reflect::type_name(x)} ${x} ${xs[i]}`; xs[i] = x; return was;
					} catch (e) { return `${e}@${e.line}`; }
					return "";
				}
				string log = "";
				array<var> xs = [1, 2.5, true, 'c', null, "text", Suit::hearts, 7];
				for (int round = 0; round < 3; ++round) { for (int way = 0; way < 7; ++way) { for (int i = -1; i < 9; ++i) { log += tried(xs, i, way) + "\n"; } } }
				log + `${xs}`;
			)", false, false, false);
		});
		test("an_element_named_by_two_fields_is_read_typed", [this]() {
			const std::string source = R"(
				class Echo {
					array<float> line; array<int> marks; array<var> loose; array<string> names; int position = 0; float mix = 0.5;
					Echo(int n) { for (int i = 0; i < n; ++i) { line.push(i * 0.5); marks.push(i); loose.push(i); names.push(`n${i}`); } }
					float process(float a_in) {
						float old = line[position];
						line[position] = a_in + old * mix;
						int mark = marks[position];
						position = (position + 1) % line.size();
						return old + mark;
					}
					string word() { var l = loose[position]; return names[position] + `${l}`; }
				}
				string log = "";
				Echo e = Echo(7);
				float sum = 0.0;
				for (int i = 0; i < 40; ++i) { sum += e.process(i * 0.25); log += e.word(); }
				e.position = 9;
				try { e.process(1.0); } catch (x) { log += `${x}@${x.line}`; }
				e.position = 2; e.line.clear();
				try { e.process(1.0); } catch (x) { log += `${x}@${x.line}`; }
				`${sum} ${log}`;
			)";
			agrees(source, false, false, false);
			std::string listed;
			auto eng = engine_for(way::registers);
			eng->disassembly_sink([&](const std::string& listing, const std::string&) { listed += listing; });
			eng->execute(source);
			for (const char* const word : { "ARR_GET_SF", "ARR_GET_SI", "THIS_INDEX_T" }) { check_true(listed.find(word) != std::string::npos, std::string(word) + " in " + listed); }
		});
		// what a subscript's own code does to the arrays happens before the store, in the statement's order
		test("a_subscript_that_calls_is_read_in_order", [this]() {
			agrees(R"(
				string log = ""; array<int> g = [1, 2, 3, 4];
				int say(int i) { log += `${i} `; return i; }
				int grow(int i) { g.push(100 + i); return i; }
				int drop(int i) { g.pop(); return i; }
				string run() { g[say(0)] = g[say(1)]; g[grow(4)] = g[grow(0)]; g[grow(1)] = g[grow(6)]; g[say(2) + 1] = g[drop(0)]; int i = 0; g[i] = grow(9); try { g[g.size() - 1] = g[drop(1)]; g[say(3)] = g[say(40)]; } catch (e) { log += `${e}`; } return `${log} ${g}`; }
				run();
			)", false, false, false);   // a global array is no register's
		});

		test("a_const_array_refuses_the_store", [this]() {
			for (const char* body : { "void run(const array<int>& a) { int i = 0; a[i] = a[i + 1]; } array<int> p = [1, 2]; run(p); `${p}`;",
			                          "void put(var& a, int i) { a[i] = a[i + 1]; } string run() { const array<int> p = [1, 2]; var f = put; f(p, 0); return `${p}`; } run();",
			                          "class K { const array<int> a = [1, 2]; void run() { int i = 0; a[i] = a[i + 1]; } } K k = K(); k.run(); 1;" }) {
				agrees(body, true, true, false);
			}
		});

		// the assignment's value, where something reads it, is the stored element
		test("a_store_whose_value_is_used_gives_the_element", [this]() {
			agrees("string run(array<float>& a, array<int>& b) { int i = 0; float x = (a[i] = b[i + 1]); a[i + 1] = a[i + 2] = b[i]; b[i] = b[i + 1] = 7; return `${x} ${a} ${b}`; } array<float> p = [1.5, 2.5, 3.5]; array<int> q = [4, 5]; run(p, q);", false, false, false);
		});

		// each lane of a parallel loop writes its own elements
		test("lanes_of_a_parallel_loop_write_their_elements", [this]() {
			agrees(R"(
				string run() {
					array<int> from; array<int> to; array<float> wide; for (int i = 0; i < 400; ++i) { from.push(i * 3); to.push(0); wide.push(0.0); }
					parallel_for (int i = 0; i < 400; ++i) { to[i] = from[i]; wide[i] = from[i]; }
					int sum = 0; float total = 0.0; for (int i = 0; i < 400; ++i) { sum += to[i] * (i % 7); total += wide[i]; } return `${sum} ${total}`;
				}
				run();
			)", false, false, false);
		});

		// a class that gains a field, a destructor or an operator= on reload: the arrays and the statements over them follow it
		test("a_reloaded_class_keeps_its_elements_moving", [this]() {
			agrees(R"(
				class P { int id = 0; P(int i) { id = i; } }
				array<P> a; for (int i = 0; i < 3; ++i) { a.push(P(i)); }
				void turn(array<P>& p) { P t = p[0]; p[0] = p[2]; p[2] = t; for (int k = 0; k < 1; ++k) { p[k + 1] = p[k]; } }
				string all() { string r = ""; for (auto& p : a) { r += `${p.id} `; } return r; }
				turn(a); string r = all();
				reload("class P { int id = 0; int more = 7; P(int i) { id = i; } }"); a[1].id = 5; turn(a); r += all(); reload("r += `${a[1].more} `;");
				reload("string log = \"\"; class P { int id = 0; int more = 7; P(int i) { id = i; } P& operator=(const P& o) { id = o.id + 10; return this; } }"); turn(a); r + all();
			)");
		});

		// the value of a store named by a parameter: a local, an element of the same array or of another, a field, the written element itself
		test("a_value_is_stored_through_the_reference_that_names_it", [this]() {
			agrees(R"(
				class E { int f = 0; bool on = false; E(int i) { f = i; on = i % 2 == 0; } }
				class S { string name; int f = 0; S(int i) { name = `s${i}`; f = i; } }
				class Box { array<E> es; array<shared_ptr<E>> hs; array<string> ts; array<var> vs; E one = E(9); string word = "word";
					void put(int i, const E& e, const shared_ptr<E>& h, const string& t, const var& v) { es[i] = e; hs[i] = h; ts[i] = t; vs[i] = v; }
					void own(int i) { put(i, one, hs[i], word, vs[i + 1]); put(i + 1, es[i + 1], hs[i], ts[i], word); put(i, es[i + 1], hs[i + 1], ts[i], vs[i]); }
					string all() { string r = ""; for (int i = 0; i < es.size(); ++i) { r += `${es[i].f}/${es[i].on}/${hs[i] == null ? -1 : hs[i].f}/${ts[i]}/${vs[i]} `; } return r; }
				}
				string run() {
					Box b; for (int i = 0; i < 3; ++i) { b.es.push(E(i)); b.hs.push(i == 1 ? null : make_shared<E>(10 + i)); b.ts.push(`t${i}`); b.vs.push(i == 2 ? "two" : i); }
					string r = b.all(); E e = E(20); shared_ptr<E> h = make_shared<E>(21); string t = "a text"; var v = 2.5;
					for (int i = 0; i < 2; ++i) { b.own(i); r += `| ${b.all()}`; b.put(i, e, h, t, v); e.f += 1; t += "+"; v = "later"; r += `| ${b.all()} ${h.use_count()} `; }
					b.es[0].f = 77; r += `${e.f} ${b.one.f}`; return r;
				}
				run();
			)");
		});

		// `t = v` through a reference to an element, and a store along a path of fields: what a[i] = v puts there
		test("a_reference_to_an_element_takes_a_whole_value", [this]() {
			agrees(R"(
				class E { int f = 0; bool on = false; E(int i) { f = i; on = i % 2 == 0; } }
				class S { string name; int f = 0; S(int i) { name = `s${i}`; f = i; } }
				class In { array<E> es; array<string> ts; array<shared_ptr<E>> hs; array<S> ss; }
				class Out { In in; }
				void put(Out& o, int i, E e, string t, shared_ptr<E> h, S s) { o.in.es[i] = e; o.in.ts[i] = t; o.in.hs[i] = h; o.in.ss[i] = s; }
				string run() {
					Out o; for (int i = 0; i < 3; ++i) { o.in.es.push(E(i)); o.in.ts.push(`t${i}`); o.in.hs.push(null); o.in.ss.push(S(i)); }
					string r = ""; array<E>& es = o.in.es;
					for (int i = 0; i < 3; ++i) {
						E& t = es[i]; E v = E(30 + i); t = v; v.f = 0; r += `${es[i].f} `; t = es[(i + 1) % 3]; r += `${es[i].f} ${es[(i + 1) % 3].f} `; t = t; t.f += 1;
						string& w = o.in.ts[i]; w = "whole"; string& u = o.in.ts[(i + 1) % 3]; w = u; u += "?"; r += `${w} ${u} `;
						put(o, i, es[i], w, make_shared<E>(40 + i), o.in.ss[(i + 1) % 3]); r += `${es[i].f} ${o.in.ts[i]} ${o.in.hs[i].f} ${o.in.hs[i].use_count()} ${o.in.ss[i].name} | `;
					}
					return r;
				}
				run();
			)", false, false, false);
		});

		// the array a reference declares array<int> may hold anything: each declaration from it is judged
		test("an_untyped_array_named_by_a_typed_reference_is_judged_an_element_at_a_time", [this]() {
			agrees(R"(
				string run(var& v) {
					array<int>& typed = v; string r = "";
					for (int i = 0; i < 4; ++i) {
						try { var any = typed[i]; r += `${any} `; } catch (e) { r += `<${e}> `; }
						try { int n = typed[i]; r += `${n} `; } catch (e) { r += `<${e}> `; }
						try { float f = v[i]; f += 0.5; r += `${f} `; } catch (e) { r += `<${e}> `; }
						try { string s = v[i]; r += `${s} `; } catch (e) { r += `<${e}> `; }
					}
					return r;
				}
				var v = [1, "two", 3.5, null]; run(v);
			)", false, false, false);
		});

		// arr[i].field by value: a number, a text, a handle, an object, of an inline element and a boxed one, of a subclass, out of an array nothing else holds
		test("a_field_of_an_element_is_read_where_it_is_kept", [this]() {
			agrees(R"(
				class E { int f = 0; bool on = false; E(int i) { f = i; on = i % 2 == 0; } }
				class S { string name; int f = 0; S(int i) { name = `s${i}`; f = i; } }
				class Tok { int kind = 0; string text; shared_ptr<E> h; S inner = S(0); array<int> list; Tok(int i) { kind = i; text = `tok${i}`; h = make_shared<E>(i); inner = S(i + 1); list = [i, i]; } }
				class Wide : Tok { int more = 5; Wide(int i) : Tok(i) { kind = i * 100; } }
				class Lexer {
					array<Tok> toks; array<E> es; int pos = 0;
					int kind() { return toks[pos].kind; }
					string text() { string t = toks[pos].text; t += "!"; return t; }
					bool on() { return es[pos].on; }
					string step() { string r = `${kind()} ${text()} ${toks[pos].text} ${on()} ${es[pos].f} `; S s = toks[pos].inner; s.name += "!"; array<int> l = toks[pos].list; l.push(1); shared_ptr<E> h = toks[pos].h; pos++; return r + `${s.name} ${l} ${toks[pos - 1].inner.name} ${toks[pos - 1].list} ${h.use_count()} | `; }
				}
				array<Tok> made(int n) { array<Tok> r; for (int i = 0; i < n; ++i) { r.push(Tok(i)); } return r; }
				string run() {
					Lexer l; for (int i = 0; i < 4; ++i) { l.toks.push(i % 2 == 0 ? Tok(i) : Tok(i + 1)); l.es.push(E(i)); }
					string r = ""; for (int i = 0; i < 4; ++i) { r += l.step(); }
					for (int i = 0; i < 3; ++i) { int k = made(3)[i].kind; string t = made(3)[i].text; shared_ptr<E> h = made(3)[i].h; r += `${k} ${t} ${h.f} ${h.use_count()} `; }
					array<Tok> mixed; mixed.push(Tok(1)); mixed.push(Wide(2)); mixed.push(Tok(3)); int sum = 0; for (int n = 0; n < 9; ++n) { sum += mixed[n % 3].kind; r += mixed[n % 3].text; }
					try { l.pos = 9; r += `${l.kind()}`; } catch (e) { r += ` ${e}`; }
					return r + ` ${sum}`;
				}
				run();
			)", false, false, false);
		});

		// the locals of a pass die last first, before the next one's are made, whatever leaves the pass; the array a destructor grows is the one the next pass reads
		test("a_class_local_dies_at_the_end_of_its_pass", [this]() {
			agrees(R"(
				string log = ""; array<shared_ptr<D>> kept;
				class D { int id = 0; D(int i) { id = i; } D(const D& o) { id = o.id + 100; } ~D() { log += `~${id} `; if (id == 201) { for (int i = 0; i < 50; ++i) { kept.push(null); } } } }
				class E { int f = 0; E(int i) { f = i; } }
				void run(array<D>& ds, array<E>& es) {
					for (int i = 0; i < 4; ++i) {
						E a = es[i]; D d = ds[i]; E b = es[(i + 1) % 4]; shared_ptr<D> h = make_shared<D>(50 + i); es[i] = b; es[(i + 1) % 4] = a;
						if (i == 1) { log += "next "; continue; } if (i == 3) { log += "out "; break; } D last = d; log += `${a.f} ${b.f} | `;
					}
					log += "end ";
				}
				string all() { array<D> ds; array<E> es; for (int i = 0; i < 4; ++i) { ds.push(D(i)); es.push(E(i)); } log = ""; run(ds, es); string r = log; for (auto& e : es) { r += `${e.f} `; } return r + `${kept.size()}`; }
				all();
			)");
		});

		// a reload between a read and the stores that follow it: the local, the array and the statement hold the new class
		test("a_class_that_gains_a_field_between_two_stores", [this]() {
			agrees(R"(
				class P { int id = 0; P(int i) { id = i; } }
				array<P> a; for (int i = 0; i < 3; ++i) { a.push(P(i)); }
				void turn(array<P>& p, int act) { for (int k = 0; k < 2; ++k) { P t = p[k]; if (act == k) { reload("class P { int id = 0; int more = 7; P(int i) { id = i; } }"); t.id += 10; } p[k] = p[k + 1]; p[k + 1] = t; } }
				string all() { string r = ""; for (auto& p : a) { r += `${p.id} `; } return r; }
				turn(a, -1); string r = all(); turn(a, 1); r += all(); reload("for (auto& p : a) { r += `${p.more} `; p.more = p.id * 2; }"); turn(a, -1); reload("for (auto& p : a) { r += `${p.id}/${p.more} `; }"); r;
			)");
		});

		test("a_class_with_a_text_that_gains_a_field_or_an_assignment", [this]() {
			agrees(R"(
				string log = "";
				class P { string s; int id = 0; P(int i) { id = i; s = `p${i}`; } }
				array<P> a; for (int i = 0; i < 3; ++i) { a.push(P(i)); }
				void turn(array<P>& p, int act) { for (int k = 0; k < 2; ++k) { P t = p[k]; if (act == k) { reload("class P { string s; int id = 0; string more = \"m\"; P(int i) { id = i; s = `p${i}`; } }"); t.id += 10; } p[k] = p[k + 1]; p[k + 1] = t; } }
				string all() { string r = ""; for (auto& p : a) { r += `${p.s}/${p.id} `; } return r; }
				turn(a, -1); string r = all(); turn(a, 1); r += all(); a.push(P(8)); turn(a, -1); a[1] = a[3]; a[3] = a[0]; r += all();
				reload("for (auto& p : a) { r += `${p.more} `; p.more += `${p.id}`; }"); turn(a, -1); reload("for (auto& p : a) { r += `${p.id}/${p.more} `; }");
				reload("class P { string s; int id = 0; string more = \"m\"; P(int i) { id = i; s = `p${i}`; } P& operator=(const P& o) { id = o.id + 100; return this; } }"); turn(a, -1); r += all();
				r;
			)");
		});

		// a worker swaps and sorts arrays it made, of every element kind, and reads those of the program
		test("a_parallel_body_moves_the_elements_of_its_own_arrays", [this]() {
			agrees(R"(
				class E { int f = 0; bool on = false; E(int i) { f = i; on = i % 2 == 0; } }
				class S { string name; int f = 0; S(int i) { name = `s${i}`; f = i; } }
				string sorted(const array<S>& given, int seed) {
					array<E> es; array<string> ts; array<var> vs; array<S> ss; array<shared_ptr<E>> hs;
					for (int i = 0; i < 12; ++i) { int k = (i * 7 + seed) % 12; es.push(E(k)); ts.push(`${k + 10}`); vs.push(k); ss.push(given[k]); hs.push(make_shared<E>(k)); }
					for (int i = 1; i < 12; ++i) {
						for (int j = i; j > 0 && es[j].f < es[j - 1].f; --j) {
							E e = es[j]; es[j] = es[j - 1]; es[j - 1] = e; string t = ts[j]; ts[j] = ts[j - 1]; ts[j - 1] = t; var v = vs[j]; vs[j] = vs[j - 1]; vs[j - 1] = v;
							S s = ss[j]; ss[j] = ss[j - 1]; ss[j - 1] = s; shared_ptr<E> h = hs[j]; hs[j] = hs[j - 1]; hs[j - 1] = h;
						}
					}
					string r = ""; for (int i = 0; i < 12; ++i) { r += `${es[i].f}${ts[i]}${vs[i]}${ss[i].name}${hs[i].f}${given[i].f} `; } return r;
				}
				string run() {
					array<S> given; array<string> out; for (int i = 0; i < 12; ++i) { given.push(S(i)); } for (int i = 0; i < 64; ++i) { out.push(""); }
					parallel_for (int i = 0; i < 64; ++i) { out[i] = sorted(given, i); }
					int same = 0; for (int i = 0; i < 64; ++i) { if (out[i] == out[0]) { same++; } } return `${same} ${out[0]}`;
				}
				run();
			)", false, false, false);
		});
	}

private:
	enum class way { interpreter, shipped, registers, loops_in_registers };

	static std::shared_ptr<engine> engine_for(way w) {
		auto eng = make_default_engine();
		eng->set_backend(w == way::interpreter ? backend_type::interpreter : backend_type::vm);
		if (w == way::registers || w == way::loops_in_registers) { jai::detail::engine_access::register_vm(*eng, true); }
		if (w == way::loops_in_registers) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		stdlib::register_all(*eng);
		dynamic_binder<elem_copy_part>(*eng, "Part").constructor<>().property("v", &elem_copy_part::v).build();
		engine* const self = eng.get();
		eng->add_function("reload", [self](const std::string& source) { self->execute(source); });
		return eng;
	}

	// source's answer (its value, or its error and trace) is the interpreter's on the VM and in register form. raises: that is an error; either: it
	// may be one or a value; puts: a body has an ELEM_PUT
	void agrees(const std::string& source, bool raises = false, bool either = false, bool puts = true) {
		bool raised = false;
		auto answer = [&source, &raised](engine& eng) -> std::string {
			raised = false;
			try {
				return eng.execute(source).as_string();
			} catch (const std::exception& error) {
				raised = true;
				return std::string("raised: ") + error.what() + "\n" + eng.format_stack_trace();
			}
		};
		const std::string expected = answer(*engine_for(way::interpreter));
		if (!either) { check_eq(raises, raised, expected + " of " + source); }
		check_eq(expected, answer(*engine_for(way::shipped)), "the shipped vm: " + source);
		check_eq(expected, answer(*engine_for(way::registers)), "registers: " + source);
		auto looped = engine_for(way::loops_in_registers);
		bool put = false;
		looped->disassembly_sink([&](const std::string& listing, const std::string&) { put = put || listing.find("ELEM_PUT") != std::string::npos; });
		check_eq(expected, answer(*looped), "loops in registers: " + source);
		if (puts) { check_true(put, "no ELEM_PUT: " + source); }
	}
};

}
using register_elem_copy_tests = jai::foundry::tests::register_elem_copy_tests;
FOUNDRY_REGISTER(register_elem_copy_tests)
