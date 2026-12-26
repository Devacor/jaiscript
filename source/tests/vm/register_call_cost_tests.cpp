#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/vm/reg_chunk.hpp>

#include <chrono>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// A script call in register form: what its arguments, its frame and its return leave where a callee, a destructor or a later argument looks
class register_call_cost_tests : public suite {
public:
	register_call_cost_tests() : suite("Register Call Cost") {}

	void forge_tests() override {
		test("a_plain_local_is_placed_by_its_own_word_once_the_call_has_bound_it", [this]() {
			const std::string source = R"(
				class P { int v = 3; int plus(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } return n + v; } }
				void bump(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } }
				int read(const shared_ptr<P>& h, const P& p, const string& s) { int r = 0; for (int i = 0; i < 1; ++i) { r += h.v + p.v; } return r + s.size(); }
				void twice(int& n) { for (int i = 0; i < 3; ++i) { bump(n, i); } }
				int next(int& n) { for (int i = 0; i < 1; ++i) { n += 1; } return n; }
				string plain() { int n = 1; shared_ptr<P> h = make_shared<P>(); P p = P(); string s = "ab"; int sum = 0; for (int i = 0; i < 4; ++i) { bump(n, i); sum += read(h, p, s) + p.plus(n, i); } return `${n} ${sum}`; }
				string changed() { int n = 1; for (int i = 0; i < 4; ++i) { bump(n, next(n)); bump(n, ++n); bump(n, n = i); } return `${n}`; }
				string run() { int n = 1; twice(n); return `${plain()} ${n} ${changed()}`; }
				run();
			)";
			agree(source, "13 68 4 6");
			check_eq(size_t(5), placed_words(source, "plain"));
			check_eq(size_t(1), placed_words(source, "twice"));
			check_eq(size_t(1), placed_words(source, "changed"), "n of next(n); a later argument writes the others' n");
		});

		test("a_site_stays_placed_past_every_call_the_tick_or_a_first_deeper_frame_sends_the_general_way", [this]() {
			const std::string source = R"(
				class P { int v = 1; }
				int of(const shared_ptr<P>& q) { int r = 0; for (int k = 0; k < 1; ++k) { r = q.v; } return r; }
				int down(const shared_ptr<P>& q, int d) { if (d == 0) { return q.v; } int r = down(q, d - 1); return r + 1; }
				int often(int n) { shared_ptr<P> p = make_shared<P>(); int s = 0; for (int i = 0; i < n; ++i) { s = s + of(p); } s = s + of(p); for (int i = 0; i < n; ++i) { s = s + of(p); } return s; }
				int deeper(int n) { shared_ptr<P> p = make_shared<P>(); int s = 0; for (int d = 1; d < n; ++d) { s = s + down(p, d); } return s + down(p, 3); }
				string run() { return `${often(140000)} ${deeper(300)}`; }
				run();
			)";
			check_eq(std::string("280001 45153"), answer(*engine_for(4), source));
			check_eq(size_t(2), placed_words(source, "often"), "the tick falls on the call in one loop or the other");
			check_eq(size_t(1), placed_words(source, "down"));
		});

		test("a_site_stays_placed_however_often_its_callee_changes_to_an_override", [this]() {
			const std::string source = R"(
				class World { int n = 0; array<shared_ptr<Beast>> all; void turn() { World& self = this; for (auto& b : all) { b.step(self); } } }
				void tick(World& w) { int own = 0; for (auto& b : w.all) { b.step(w); } for (auto& b : w.all) { b.count(own); } w.n += own; }
				class Beast { int k = 1; void step(World& w) { for (int i = 0; i < 1; ++i) { w.n += k; } } void count(int& c) { for (int i = 0; i < 1; ++i) { c += 1; } } }
				class Cat : Beast { void step(World& w) override { for (int i = 0; i < 1; ++i) { w.n += 2 * k; } } void count(int& c) override { for (int i = 0; i < 1; ++i) { c += 10; } } }
				string run() { World w; for (int i = 0; i < 4; ++i) { if (i % 2 == 0) { w.all.push(make_shared<Beast>()); } else { w.all.push(make_shared<Cat>()); } } for (int i = 0; i < 200; ++i) { tick(w); w.turn(); } return `${w.n}`; }
				run();
			)";
			agree(source, "6800");
			check_eq(size_t(2), placed_words(source, "tick"));
		});

		test("a_site_stays_placed_for_a_variable_others_share_too", [this]() {
			const std::string source = R"(
				class Beast { int k = 1; void step(World& w) { for (int i = 0; i < 1; ++i) { w.n += k; } } void count(int& c) { for (int i = 0; i < 1; ++i) { c += 1; } } }
				class Cat : Beast { void step(World& w) override { for (int i = 0; i < 1; ++i) { w.n += 2 * k; } } void count(int& c) override { for (int i = 0; i < 1; ++i) { c += 10; } } }
				class World { int n = 0; }
				int shared(const array<shared_ptr<Beast>>& all, int turns) { int own = 0; World w; auto more = [&]() { own += 1; w.n += 1; }; for (int i = 0; i < turns; ++i) { for (auto& b : all) { b.count(own); } for (auto& b : all) { b.step(w); } more(); } return own * 10000 + w.n; }
				string run() { array<shared_ptr<Beast>> all; for (int i = 0; i < 4; ++i) { if (i % 2 == 0) { all.push(make_shared<Beast>()); } else { all.push(make_shared<Cat>()); } } return `${shared(all, 200)}`; }
				run();
			)";
			agree(source, "46001400");
			check_eq(size_t(2), placed_words(source, "shared"));
		});

		test("a_row_that_took_a_reference_handed_on_takes_each_other_argument_as_its_first_bind_does", [this]() {
			agree(R"(
				class P { int v = 1; } class Q : P { int q = 5; }
				class A { int take(P& p, int& n) { for (int i = 0; i < 1; ++i) { p.v += 1; n += 1; } return p.v; } }
				class B { int take(const P& p, const int& n) { int r = 0; for (int i = 0; i < 1; ++i) { r = p.v + n; } return r; } }
				class D { int take(auto& p, var& n) { for (int i = 0; i < 1; ++i) { p.v += 3; n += 3; } return p.v; } }
				class E { int take(Q& p, int& n) { for (int i = 0; i < 1; ++i) { p.q += 1; n += 2; } return p.q; } }
				class G { int take(P& p, float n) { for (int i = 0; i < 1; ++i) { p.v += 2; } return p.v; } }
				string handed(const array<var>& all, P& p, P& q, int& n, var& loose, int seed) {
					int sum = 0; string out = ""; P own; Q sub; int m = 0; int kept = 0; P shared; var any = 1; var open = 1;
					auto more = [&]() { kept += 1; shared.v += 1; any = kept; };
					for (int i = 0; i < 700; ++i) {
						var o = all[(i * seed + i / 9) % all.size()];
						try { sum += o.take(p, n); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(q, n); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(own, m); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(sub, open); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(shared, kept); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(p, any); } catch (e) { sum += `${e}`.size(); }
						try { sum += o.take(q, loose); } catch (e) { sum += `${e}`.size(); }
						if (i % 5 == 0) { more(); } if (i % 97 == 0) { open = 1; loose = 2; } sum %= 1000003;
						if (i % 100 == 99) { out += `${sum} ${p.v} ${q.v} ${n} ${m} ${own.v} ${sub.v} ${sub.q} ${kept} ${shared.v} ${any} ${open} ${loose}; `; }
					}
					return out;
				}
				string run() { array<var> all = [A(), B(), D(), E(), G()]; string out = ""; for (int seed = 1; seed < 5; ++seed) { P p; Q q; int n = 0; var loose = 1; out += handed(all, p, q, n, loose, seed); } return out; }
				run();
			)");
		});

		test("a_callee_that_takes_a_placed_argument_another_way_is_bound_anew", [this]() {
			agree(R"(
				class P { int v = 1; } class Q : P { int q = 5; } class R { int v = 9; }
				class A { int take(P& p, int& n) { for (int i = 0; i < 1; ++i) { p.v += 1; n += 1; } return p.v; } }
				class B { int take(const P& p, const int& n) { int r = 0; for (int i = 0; i < 1; ++i) { r = p.v + n; } return r; } }
				class C { int take(P p, int n) { for (int i = 0; i < 1; ++i) { p.v += 100; n += 100; } return p.v + n; } }
				class D { int take(auto& p, var& n) { for (int i = 0; i < 1; ++i) { p.v += 3; n += 3; } return p.v; } }
				class E { int take(Q& p, int& n) { for (int i = 0; i < 1; ++i) { p.q += 1; n += 2; } return p.q; } }
				class F { int take(shared_ptr<P>& p, int& n) { for (int i = 0; i < 1; ++i) { p = make_shared<P>(); n += 7; } return p.v; } }
				class G { int take(P& p, float n) { for (int i = 0; i < 1; ++i) { p.v += 2; } return p.v; } }
				string tried(var o, var kind, P& given) {
					string out = ""; P own; Q sub; shared_ptr<P> held = make_shared<P>(); int n = 0;
					try { out += `${o.take(own, n)} `; } catch (e) { out += `${e} `; }
					try { out += `${o.take(sub, n)} `; } catch (e) { out += `${e} `; }
					try { out += `${o.take(held, n)} `; } catch (e) { out += `${e} `; }
					try { out += `${o.take(given, n)} `; } catch (e) { out += `${e} `; }
					return out + `${own.v} ${sub.v} ${sub.q} ${held.v} ${given.v} ${n}`;
				}
				string changing(int seed) {
					array<var> all = [A(), B(), C(), D(), E(), F(), G()]; array<P> stored = [P(), P()]; array<shared_ptr<P>> handles = [make_shared<P>(), make_shared<Q>()];
					P own; Q sub; int n = 0; string out = ""; int sum = 0;
					for (int i = 0; i < 700; ++i) {
						var o = all[(i * seed + i / 9) % 7]; const int way = i / 3 % 4;
						try { if (way == 0) { sum += o.take(own, n); } else if (way == 1) { sum += o.take(sub, n); } else if (way == 2) { sum += o.take(stored[i % 2], n); } else { sum += o.take(handles[i % 2], n); } }
						catch (e) { sum += `${e}`.size(); }
						for (auto& s : stored) { try { sum += o.take(s, n); } catch (e) { sum += `${e}`.size(); } }
						for (auto& h : handles) { try { sum += o.take(h, n); } catch (e) { sum += `${e}`.size(); } }
						sum %= 1000003; if (i % 100 == 99) { out += `${sum} ${n} ${own.v} ${sub.v} ${sub.q} ${stored[0].v} ${handles[1].v}; `; }
					}
					return out;
				}
				string run() {
					string out = ""; Q given; array<var> all = [A(), B(), C(), D(), E(), F(), G()];
					for (int i = 0; i < 40; ++i) { out += tried(all[(i * 3 + i / 5) % 7], i, given) + "; "; }
					return out + changing(1) + changing(2) + changing(3);
				}
				run();
			)");
		});

		test("a_placed_site_whose_override_or_argument_is_declared_again_meets_the_new_class", [this]() {
			const std::string source = R"(
				class World { int n = 0; }
				class Beast { int k = 1; int step(World& w) { for (int i = 0; i < 1; ++i) { w.n += k; } return w.n; } }
				class Cat : Beast { int step(World& w) override { for (int i = 0; i < 1; ++i) { w.n += 2; } return w.n; } }
				string walk(array<shared_ptr<Beast>>& all, World& w, int n) { int sum = 0; for (int i = 0; i < n; ++i) { for (auto& b : all) { sum += b.step(w); if (i == 6) { change(i); } } } return `${sum} ${w.n}`; }
				int changes = 0;
				void change(int i) { if (changes++ == 1) { again("@AGAIN"); } }
				string run() { array<shared_ptr<Beast>> all = [make_shared<Beast>(), make_shared<Cat>(), make_shared<Beast>()]; World w; return walk(all, w, 12) + " " + walk(all, w, 300); }
				run();
			)";
			agree(filled(source, "@AGAIN", "class Cat : Beast { int step(World& w) override { for (int i = 0; i < 1; ++i) { w.n += 5; } return w.n; } }"), "1008 63 1002750 2163");
			agree(filled(source, "@AGAIN", "class World { int m = 4; int n = 0; }"));
		});

		test("a_count_is_the_callers_handle_alone_through_a_reference_and_one_more_by_value", [this]() {
			agree(R"(
				class P { int v = 3; }
				string by_value(shared_ptr<P> q, int i) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${q.use_count()}`; } return s; }
				string by_ref(const shared_ptr<P>& q, int i) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${q.use_count()}`; } return s; }
				string passed_on(const shared_ptr<P>& q, int i) { string s = by_ref(q, i) + by_value(q, i); for (int k = 0; k < 1; ++k) { s += "."; } return s + by_ref(q, i); }
				class C {
					string value(shared_ptr<P> q) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${q.use_count()}`; } return s; }
					string ref(shared_ptr<P>& q) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${q.use_count()}`; } return s; }
					string both(shared_ptr<P> own) { string s = ""; for (int k = 0; k < 2; ++k) { s += ref(own) + value(own); } return s; }
				}
				string run() {
					shared_ptr<P> p = make_shared<P>(); C c = C(); string out = "";
					for (int i = 0; i < 3; ++i) { out += by_ref(p, i) + by_value(p, i) + c.ref(p) + c.value(p) + " " + passed_on(p, i) + " " + c.both(p) + ";"; }
					return out + `${p.use_count()}`;
				}
				run();
			)", "1212 12.1 2323;1212 12.1 2323;1212 12.1 2323;1");
		});

		// `return xs[i]` and `return xs[i + 0]` name one element: stored into, handed on, returned once more, read after its container grew or let go of it, whatever
		// the container declares
		test("a_returned_element_is_the_same_whether_its_key_is_a_name_or_worked_out", [this]() {
			const std::string program = R"JAI(
				string out = "";
				class D { int n = 0; D() {} D(int v) { n = v; } ~D() { if (n > 900) { out += `~${n} `; } } void bump() { n += 1; } }
				class E : D { int extra = 5; E(int v) : D(v) {} }
				class Key { int k = 0; Key(int v) { k = v; } bool operator<(const Key& o) { out += "<"; return k < o.k; } }
				enum Kind { a, b }
				class Row { array<D> ds; Row(int v) { ds.push(D(v)); ds.push(D(v + 1)); } }

				class Clearing { ~Clearing() { empty_all(); } }
				class Shifting { ~Shifting() { drop_first(); } }
				class Shelf {
					array<D> ds = [D(1), D(2)]; array<int> is = [1, 2]; array<string> ss = ["p", "q"]; array<Kind> ks = [Kind::a, Kind::a]; array<math::vec2> vs = [math::vec2(1.0, 2.0), math::vec2(3.0, 4.0)];
					array<shared_ptr<D>> hs = [make_shared<D>(7), null]; array<var> any = [5, "text"]; var loose = [5, "text"]; array<E> es = [E(3), E(4)]; array<Row> rows = [Row(10), Row(20)]; array<array<int>> grid = [[1, 2], [3, 4]];
					map<int, D> md = {0: D(8), 1: D(9)}; map<string, int> mi = {"0": 1, "1": 2}; map<Key, D> mk; shared_ptr<Row> far = make_shared<Row>(30); D one = D(40);
					Shelf() { mk[Key(0)] = D(50); mk[Key(1)] = D(51); }
					D& d(int i) { return ds[i@]; } D& own(int i) { return this.ds[i@]; } int& i(int i) { return is[i@]; } string& s(int i) { return ss[i@]; } Kind& k(int i) { return ks[i@]; } math::vec2& v(int i) { return vs[i@]; }
					D& behind(int i) { return hs[i@]; } shared_ptr<D>& handle(int i) { return hs[i@]; } int& any_int(int i) { return any[i@]; } int& loose_int(int i) { return loose[i@]; } var& any_var(int i) { return any[i@]; } auto& any_auto(int i) { return ds[i@]; }
					D& base(int i) { return es[i@]; } D& row(int z, int i) { return rows[z@].ds[i@]; } int& cell(int z, int i) { return grid[z@][i@]; } array<int>& line(int z) { return grid[z@]; } D& there(int i) { return far.ds[i@]; }
					D& entry(int i) { return md[i@]; } int& text_entry(string t) { return mi[t@S]; } D& keyed(Key& t) { return mk[t]; }
					D& either(int i) { if (i > 5) { return one; } return ds[i@]; } D& again(int i) { return d(i); } D& bound(int i) { D& x = ds[i@]; return x; } D& found(int n) { for (D& x : ds) { if (x.n == n) { return x; } } return one; }
					D& beside(int i) { D mine(901 + i); return ds[i@]; } D& tried(int i) { try { return ds[i@]; } catch (e) { out += `(${e}) `; return one; } }
					D& cleared(int i) { Clearing ends; return ds[i@]; } D& shifted(int i) { Shifting ends; return ds[i@]; } D& cleared_entry(int i) { Clearing ends; return md[i@]; }
					int& lent(int& r = is[0@]) { return r; }
				}
				D& of_array(array<D>& xs, int i) { return xs[i@]; } D& of_copy(array<D> xs, int i) { return xs[i@]; } D& of_local(int i) { array<D> xs = [D(60), D(61)]; return xs[i@]; } int& of_map(map<string, int>& m, string t) { return m[t@S]; }
				shared_ptr<Shelf> S = null; void empty_all() { S.ds.clear(); S.md.clear(); } void drop_first() { S.ds.remove(0); }
				void add(D& d) { d.n += 100; } void more(int& i) { i += 100; } D copied(D d) { return d; }
				void row(string name, function<void()> f) { try { f(); } catch (e) { out += `[${e}]`; } out += ` ${name}\n`; }
				string all() {
					out = "";
					for (int turn = 0; turn < 3; ++turn) {
						S = make_shared<Shelf>(); Shelf& h = S; const Shelf fixed;
						for (int i : [0, 1, 2]) {
							out += `-- ${i}\n`;
							row("read", [&]() { out += `${h.d(i).n} ${h.own(i).n} ${h.i(i)} ${h.s(i)} ${h.v(i)}`; });
							row("named", [&]() { D& d = h.d(i); d.n += 10; int& n = h.i(i); n += 10; string& t = h.s(i); t += "!"; math::vec2& v = h.v(i); v.x += 1.0; Kind& k = h.k(i); k = Kind::b; out += `${h.ds[i].n} ${h.is[i]} ${h.ss[i]} ${h.vs[i]} ${h.ks[i] == Kind::b}`; });
							row("stored", [&]() { h.d(i) = D(70); h.i(i) = 71; h.i(i) += 1; ++h.i(i); h.s(i) = "z"; h.k(i) = Kind::a; h.v(i) = math::vec2(0.0, 0.0); h.d(i).bump(); out += `${h.ds[i].n} ${h.is} ${h.ss} ${h.vs[i]} ${h.ks[i] == Kind::a}`; });
							row("handed", [&]() { add(h.d(i)); add(h.again(i)); more(h.i(i)); D c = h.d(i); c.n = 0; D e = copied(h.d(i)); e.n = 0; auto a = h.d(i); a.n = 0; var u = h.d(i); u.n = 0; out += `${h.ds[i].n} ${h.is[i]}`; });
							row("again", [&]() { D& d = h.again(i); d.n = 5; D& e = h.bound(i); e.n += 1; D& f = h.found(6); f.n += 1; out += `${h.ds[i].n} ${d.n} ${h.either(i).n} ${h.either(9).n}`; });
							row("behind", [&]() { D& d = h.behind(i); d.n += 1; out += `${h.hs[i].n}`; });
							row("handle", [&]() { shared_ptr<D>& p = h.handle(i); p = make_shared<D>(80 + i); h.handle(i).n += 1; out += `${h.hs[i].n} ${p.use_count()}`; h.handle(i) = null; out += ` ${p == null}`; });
							row("var as int", [&]() { h.any_int(i) += 1; out += `${h.any}`; });
							row("loose as int", [&]() { h.loose_int(i) += 1; out += `${h.loose}`; });
							row("var", [&]() { h.any_var(i) = "now"; D& d = h.any_auto(i); d.n = 3; out += `${h.any} ${h.ds[i].n}`; });
							row("base", [&]() { D& d = h.base(i); d.n += 1; out += `${h.es[i].n} ${h.es[i].extra}`; h.base(i) = D(1); });
							row("deep", [&]() { h.row(i, 0).n += 1; h.cell(i, 1) += 1; h.line(i).push(9); out += `${h.rows[i].ds[0].n} ${h.grid[i]} ${h.there(i).n}`; });
							row("entry", [&]() { h.entry(i).n += 1; D& d = h.entry(i); d.n += 1; h.text_entry(`${i}`) += 1; out += `${h.md[i].n} ${h.mi[`${i}`]} ${h.md.size()}`; });
							row("no entry", [&]() { h.text_entry(`${i}`) += 1; });
							row("keyed", [&]() { Key k(i); D& d = h.keyed(k); d.n += 1; out += `|${d.n}|`; });
							row("fixed", [&]() { const D& d = fixed.d(i); out += `${d.n} ${fixed.i(i)} ${fixed.base(i).n} ${fixed.entry(i).n}`; });
							row("fixed through a var", [&]() { const var c = fixed; c.d(i).bump(); });
							row("beside a local", [&]() { D& d = h.beside(i); out += `${d.n} ${h.beside(i).n}`; });
							row("tried", [&]() { h.tried(i).n += 1; out += `${h.one.n}`; });
							row("lent", [&]() { h.lent() += 1; int& r = h.lent(h.i(i)); r += 1; out += `${h.is}`; });
							row("free", [&]() { of_array(h.ds, i).n += 1; int& m = of_map(h.mi, `${i}`); m += 1; D& c = of_copy(h.ds, i); c.n += 1; out += `${h.ds[i].n} ${h.mi} ${c.n} ${of_copy(h.ds, i).n}`; });
							row("of a local", [&]() { D& d = of_local(i); d.n += 1; out += `${d.n} ${of_local(i).n}`; });
							row("of a temporary", [&]() { D& d = Shelf().d(i); out += `${Shelf().d(i).n} `; out += `${d.n}`; });
						}
						row("grown", [&]() { D& d = h.d(1); D& e = h.entry(1); int& n = h.i(1); shared_ptr<D>& p = h.handle(0); p = make_shared<D>(6); for (int i = 0; i < 40; ++i) { h.ds.push(D(i)); h.is.push(i); h.hs.push(null); h.md[i + 5] = D(i); } h.ds.insert(0, D(0)); d.n = 33; e.n = 34; n = 35; p.n = 36; out += `${h.ds[2].n} ${h.md[1].n} ${h.is[1]} ${h.hs[0].n}`; });
						row("removed", [&]() { D& d = h.d(1); h.ds.remove(1); out += `${d.n}`; }); row("entry removed", [&]() { D& e = h.entry(1); h.md.erase(1); out += `${e.n}`; }); row("row removed", [&]() { D& e = h.row(0, 1); h.rows.remove(0); out += `${e.n}`; });
						row("handle removed", [&]() { shared_ptr<D>& p = h.handle(0); h.hs.clear(); out += `${p == null}`; }); row("removed, then returned again", [&]() { D& d = h.d(0); h.ds.clear(); D& e = d; add(e); });
						S = make_shared<Shelf>(); row("shifted under the return", [&]() { D& d = S.shifted(0); out += `${d.n}`; }); row("cleared under the return", [&]() { D& d = S.cleared(0); out += `${d.n}`; });
						S = make_shared<Shelf>(); row("shifted and read", [&]() { out += `${S.shifted(1).n}`; }); row("an entry cleared under the return", [&]() { D& d = S.cleared_entry(0); out += `${d.n}`; });
						row("the owner gone", [&]() { S = make_shared<Shelf>(); D& d = S.d(0); D& t = S.there(0); S = null; out += `${t.n}`; }); row("the owner gone, an element", [&]() { S = make_shared<Shelf>(); D& d = S.d(0); S = null; out += `${d.n}`; });
					}
					return out;
				}
				all();
			)JAI";
			std::string told;
			for (const auto& [number, text] : {std::pair{"", ""}, {" + 0", " + \"\""}}) {
				const std::string source = filled(filled(program, "@S", text), "@", number), answered = answer(*engine_for(0), source);
				if (told.empty()) { told = answered; }
				check_eq(told, answered, number);
				agree(source);
			}
			for (const char* row : {"33 34 35 36 grown", "[Reference to a removed array element] removed", "[Reference to a removed map entry] entry removed", "[Cannot return reference to 'string' from a function returning 'int&'] var as int"}) {
				check_true(told.find(row) != std::string::npos, std::string(row) + "\n" + told);
			}
			std::string listing;
			auto eng = engine_for(3);
			eng->disassembly_sink([&listing](const std::string& a_text, const std::string&) { listing += a_text; });
			check_eq(std::string("21"), answer(*eng, "class K { array<int> xs = [1, 2]; int& at(int i) { return xs[i]; } int& own(int i) { return this.xs[i]; } } K k; `${k.at(1)}${k.own(0)}`;"));
			check_true(listing.find("THIS_INDEX") != std::string::npos && listing.find("REF_RETURN_LVALUE") == std::string::npos, listing);
		});

		test("a_receiver_is_not_kept_where_its_key_only_counts_and_reads_a_container_behind_a_reference", [this]() {
			auto eng = make_default_engine();
			std::string listing;
			eng->disassembly_sink([&listing](const std::string& a_text, const std::string&) { listing += a_text; });
			check_eq(std::string("6 6"), eng->execute(R"(
				int pick(var& r, const array<string>& keys, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += r[keys[i % keys.size()]]; } return s; }
				var r = {"a": 1, "b": 2, "c": 3}; array<string> keys = ["a", "b", "c"];
				`${pick(r, keys, 3)} ${pick(r, keys, 3)}`)").as_string());
			// nor is an element that is the container, which its key's exits read again: it needs no step behind the key either
			check_eq(std::string("6 60 600 6 60 600"), eng->execute(R"(
				int of_map(var& r, const array<string>& keys, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += r["in"][keys[i % keys.size()]]; } return s; }
				int of_typed(const map<string, map<string, int>>& r, const array<string>& keys, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += r["in"][keys[i % keys.size()]]; } return s; }
				int of_grid(const array<array<int>>& r, const array<int>& at, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += r[0][at[i % at.size()]]; } return s; }
				var nested = {"in": {"a": 1, "b": 2, "c": 3}}; map<string, map<string, int>> typed = {"in": {"a": 10, "b": 20, "c": 30}}; array<array<int>> grid = [[100, 200, 300]]; array<int> order = [2, 0, 1];
				string once() { return `${of_map(nested, keys, 3)} ${of_typed(typed, keys, 3)} ${of_grid(grid, order, 3)}`; }
				`${once()} ${once()}`)").as_string());
			for (const char* const function : { "pick", "of_map", "of_typed", "of_grid" }) {
				const size_t at = listing.find(std::string("== reg ") + function + " (");
				check_true(at != std::string::npos, listing);
				const std::string body = listing.substr(at, listing.find("kind exits:", at) - at);
				check_true(body.find("EXTENDED receiver") == std::string::npos, body);
				check_true(function == std::string_view("pick") || body.find("CAPTURE_ARG") == std::string::npos, body);
			}
		});

		test("a_loop_over_an_element_holds_the_container_whatever_its_body_does_to_the_element", [this]() {
			agree(R"(
				string o = "";
				class N { int v = 0; N(int x) { v = x; } ~N() { o += `~${v} `; } }
				class O { array<int> xs = [1, 2, 3]; int asked = 0; array<int>& operator[](string k) { asked += 1; return xs; } }
				class V { array<int> xs = [1, 2, 3]; int asked = 0; array<int> operator[](string k) { asked += 1; return xs; } }
				class F { var held = {"a": [1, 2, 3]}; map<string, array<int>> typed = {"a": [1, 2, 3]}; }
				var M = {}; map<string, array<int>> T = {}; array<array<int>> G = []; map<string, map<string, int>> K = {}; map<string, array<N>> D = {}; map<string, array<shared_ptr<N>>> H = {}; var A = O(); var B = V(); F f;
				void reset() {
					M = {"a": [1, 2, 3], "m": {"x": 1, "y": 2}, "t": "ab", "n": null}; T = {"a": [1, 2, 3]}; G = [[1, 2, 3], [4]]; K = {"a": {"x": 1, "y": 2}};
					D = {"a": [N(1), N(2), N(3)]}; H = {"a": [make_shared<N>(1), make_shared<N>(2)]}; A = O(); B = V(); f = F(); o = "";
				}
				void declared(map<string, array<int>>& m) { for (int x : m["a"]) { o += `${x} `; } }
				string all = "";
				void row(function<void()> body) {
					string first = "";
					for (int k = 0; k < 3; ++k) {
						reset();
						try { body(); } catch (e) { o += `! ${e}`; }
						if (k == 0) { first = o; } else if (first != o) { o += " BUT FIRST " + first; }
					}
					all += o + "|";
				}
				row([]() { for (int x : M["a"]) { o += `${x} `; } for (int x : T["a"]) { o += `${x} `; } for (int i = 0; i < 2; ++i) { for (int x : G[i]) { o += `${x} `; } } });
				row([]() { for (int x : f.held["a"]) { o += `${x} `; } for (int x : f.typed["a"]) { o += `${x} `; } });
				row([]() { for (int& x : T["a"]) { x *= 10; } for (var& x : M["a"]) { x += 5; } for (int& x : G[0]) { x -= 1; } o += `${T} ${M["a"]} ${G}`; });
				row([]() { for (auto& [k, v] : K["a"]) { v += 1; o += `${k}${v} `; } for (auto [k, v] : M["m"]) { o += `${k}${v} `; } for (auto kv : K["a"]) { o += `${kv.first}${kv.second} `; } });
				row([]() { for (auto c : M["t"]) { o += `${c}.`; } for (var& c : M["t"]) { o += `${c} `; } });
				row([]() { for (int x : M["a"]) { M.remove("a"); o += `${x} `; } for (int x : T["a"]) { T.remove("a"); o += `${x} `; } o += `${M.has("a")} ${T}`; });
				row([]() { for (int x : G[0]) { G.erase(0); o += `${x} `; if (G.size() == 0) { break; } } o += `${G}`; });
				row([]() { for (int x : M["a"]) { M["a"] = [7, 8, 9]; o += `${x} `; } for (int x : T["a"]) { T["a"] = [7, 8, 9]; o += `${x} `; } o += `${M["a"]} ${T}`; });
				row([]() { for (int& x : G[0]) { G[0] = [7, 8, 9]; x += 1; o += `${x} `; } for (int x : T["a"]) { T = {"a": [7]}; o += `${x} `; } o += `${G} ${T}`; });
				row([]() { for (int x : M["a"]) { if (M["a"].size() < 5) { M["a"].push(x * 10); } o += `${x} `; } for (int x : T["a"]) { T["a"].clear(); o += `${x} `; } });
				row([]() { for (N& n : D["a"]) { o += `${n.v} `; if (n.v == 1) { D.remove("a"); o += "gone "; } } o += "end "; });
				row([]() { for (N& n : D["a"]) { o += `${n.v} `; if (n.v == 1) { D["a"] = [N(8)]; o += "set "; } } o += "end "; });
				row([]() { for (auto& h : H["a"]) { o += `${h.v} `; if (h.v == 1) { H.remove("a"); o += "gone "; } } o += "end "; });
				row([]() { for (N& n : D["a"]) { if (n.v == 2) { break; } o += `${n.v} `; } D.remove("a"); o += "end "; });
				row([]() { for (int x : A["a"]) { o += `${x} `; } for (int x : B["a"]) { o += `${x} `; } o += `${A.asked} ${B.asked}`; });
				row([]() { for (int x : M["zz"]) { o += `${x} `; } });
				row([]() { for (int x : G[9]) { o += `${x} `; } });
				row([]() { for (int x : M["n"]) { o += `${x} `; } });
				row([]() { M["a"] = [1, "two", 3]; for (int x : M["a"]) { o += `${x} `; } });
				row([]() { declared(T); var raw = {"a": [1, 2.5, 3]}; declared(raw); });
				all;
			)", "1 2 3 1 2 3 1 2 3 4 |1 2 3 1 2 3 |{\"a\": [10, 20, 30]} [6, 7, 8] [[0, 1, 2], [4]]|x2 y3 x1 y2 x2 y3 |"
			    "a.b.! Cannot iterate a string by reference: its chars are not lvalues (use for (auto c : s))|1 2 3 1 2 3 false {}|1 2 []|1 2 3 1 2 3 [7, 8, 9] {\"a\": [7, 8, 9]}|"
			    "2 3 4 1 2 3 [[7, 8, 9], [4]] {\"a\": [7]}|1 2 3 10 20 1 |1 gone 2 3 ~3 ~2 ~1 end |1 set 2 3 ~3 ~2 ~1 end |1 gone 2 ~2 ~1 end |1 ~3 ~2 ~1 end |1 2 3 1 2 3 1 1|"
			    "! Key \"zz\" not found in map|! Array index 9 out of bounds for array of size 2|! Cannot iterate null: not an array, map, string or coroutine|"
			    "1 ! Cannot initialize 'x' (declared int) with string|1 2 3 ! Reference to a 'map<string,array<int>>' now names a map holding a 'float'|");
		});

		test("a_later_argument_that_changes_the_local_finds_the_value_the_earlier_one_took", [this]() {
			agree(R"(
				class N { int v = 0; N(int a) { v = a; } ~N() { gone += v; } }
				int gone = 0;
				shared_ptr<N> held = null;
				int drop() { held = null; for (int k = 0; k < 1; ++k) { gone += 1000; } return gone; }
				string by_ref(const shared_ptr<N>& q, int x) { string s = ""; for (int k = 0; k < 1; ++k) { s += q ? `${q.v}` : "null"; } return s + `:${x} `; }
				string by_value(shared_ptr<N> q, int x) { string s = ""; for (int k = 0; k < 1; ++k) { int held_by = q.use_count(); s += q ? `${q.v}:${held_by}` : "null"; } return s + `:${x} `; }
				string two(const shared_ptr<N>& a, const shared_ptr<N>& b) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${a ? a.v : -1}`; } return s + `,${b ? b.v : -1} `; }
				string two_values(shared_ptr<N> a, shared_ptr<N> b) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${a ? a.v : -1}`; } return s + `,${b ? b.v : -1} `; }
				string ints(int& a, int b) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${a}`; } a += 100; return s + `,${b} `; }
				string int_values(int a, int b) { string s = ""; for (int k = 0; k < 1; ++k) { s += `${a}`; } return s + `,${b} `; }
				int bump(int& n) { for (int k = 0; k < 1; ++k) { n += 7; } return n; }
				string run() {
					string out = "";
					for (int i = 1; i < 4; ++i) {
						shared_ptr<N> p = make_shared<N>(i); shared_ptr<N> other = make_shared<N>(i * 10); held = p;
						out += by_ref(p, 0) + by_value(p, 0) + two(p, p) + two_values(p, other);
						out += by_ref(p, drop()) + by_value(p, drop());
						out += two(p, p = other) + two_values(p, p = make_shared<N>(i * 100));
						int n = i;
						out += ints(n, 1) + int_values(n, 1) + ints(n, ++n) + int_values(n, n++) + ints(n, n = 5) + int_values(n, n = 6) + ints(n, bump(n)) + int_values(n, bump(n)) + `${n};`;
					}
					return out + `${gone}`;
				}
				run();
			)");
		});

		// `f(a[i], g())` where g changes a: a by-value parameter has the element as it was at its argument's turn, a reference what it is once g ran, whatever
		// the element's kind, the callee and its other parameters
		test("an_element_given_to_a_parameter_is_the_one_of_its_turn_unless_the_parameter_refers_to_it", [this]() {
			const std::string source = R"(
				enum Hue { RED, GREEN, BLUE }
				class P { int v = 0; P(int x) { v = x; } }
				class D { string n = ""; D(string s) { n = s; } ~D() { log += n; } }
				string log = "";
				array<int> ai = [1, 2, 3]; array<float> af = [1.5, 2.5, 3.5]; array<bool> ab = [true, false, true]; array<string> as = ["a", "b", "c"]; array<Hue> ah = [Hue::RED, Hue::GREEN, Hue::BLUE];
				array<shared_ptr<P>> ap = [make_shared<P>(1), make_shared<P>(2), make_shared<P>(3)]; array<P> ac = [P(1), P(2), P(3)]; array<array<int>> an = [[1], [2], [3]]; array<var> av = [1, "b", 2.5]; string text = "xyz"; map<int, int> mi = {0: 5, 1: 6, 2: 7};
				void fresh() { ai = [1, 2, 3]; af = [1.5, 2.5, 3.5]; ab = [true, false, true]; as = ["a", "b", "c"]; ah = [Hue::RED, Hue::GREEN, Hue::BLUE]; ap = [make_shared<P>(1), make_shared<P>(2), make_shared<P>(3)]; ac = [P(1), P(2), P(3)]; an = [[1], [2], [3]]; av = [1, "b", 2.5]; text = "xyz"; mi = {0: 5, 1: 6, 2: 7}; }
				int ch(int i) { ai[i] = 70; af[i] = 70.5; ab[i] = !ab[i]; as[i] = "z"; ah[i] = Hue::BLUE; ap[i] = make_shared<P>(70); ac[i] = P(70); an[i] = [70]; av[i] = "w"; text = "www"; mi[i] = 70; return i; }
				string fi(int p, int q) { return `${p}${q}`; } string ff(float p, int q) { return `${p}${q}`; } string fb(bool p, int q) { return `${p}${q}`; } string fs(string p, int q) { p += "!"; return `${p}${q}`; } string fh(Hue p, int q) { return `${int(p)}${q}`; }
				string fp(shared_ptr<P> p, int q) { return `${p.v}${q}`; } string fc(P p, int q) { p.v += 1; return `${p.v}${q}`; } string fn(array<int> p, int q) { p[0] += 1; return `${p[0]}${q}`; } string fv(var p, int q) { return `${p}${q}`; } string ft(char p, int q) { return `${p}${q}`; }
				string fa(auto p, int q) { p = p + p; return `${p}${q}`; } string wide(array<int> g, int p, int q) { return `${g.size()}${p}${q}`; } string many(int a, int b, int c, int d, int e, int f, int p, int q) { return `${a + b + c + d + e + f}${p}${q}`; } string rest(int p, int q, int r = 4) { return `${p}${q}${r}`; }
				string ri(const int& p, int q) { return `${p}${q}`; } string rs(const string& p, int q) { return `${p}${q}`; } string rp(const shared_ptr<P>& p, int q) { return `${p.v}${q}`; } string rc(const P& p, int q) { return `${p.v}${q}`; } string wr(int& p, int q) { p += q; return `${p}${q}`; }
				class M {
					string s = ""; array<int> own = [4, 5, 6];
					M(int p, int q) { s = `${p}${q}`; }
					string m(int p, int q) { return `${p}${q}`; } string r(const int& p, int q) { return `${p}${q}`; } string t(string p, int q) { return `${p}${q}`; }
					string o(int p, int q) { return `i${p}${q}`; } string o(string p, int q) { return `s${p}${q}`; }
					int mine(int i) { own[i] = 90; return i; }
					string all(int i) {
						string w = ""; own = [4, 5, 6]; w += m(own[i], mine(i)); own = [4, 5, 6]; w += r(own[i], mine(i)); own = [4, 5, 6]; w += o(own[i], mine(i));
						fresh(); w += m(ai[i], ch(i)); fresh(); w += t(as[i], ch(i)); fresh(); w += o(as[i], ch(i)); return w;
					}
				}
				array<var> made() { return [7, make_shared<D>("d")]; }
				int seen() { log += "s"; return 1; }
				string run(int n) {
					string o = ""; M k = M(0, 0); auto lam = [](int p, int q) { return `${p}${q}`; };
					for (int j = 0; j < n; ++j) {
						int i = j % 3; string w = "";
						fresh(); w += fi(ai[i], ch(i)) + " "; fresh(); w += ff(af[i], ch(i)) + " "; fresh(); w += fb(ab[i], ch(i)) + " "; fresh(); w += fs(as[i], ch(i)) + " ";
						fresh(); w += fh(ah[i], ch(i)) + " "; fresh(); w += fp(ap[i], ch(i)) + " "; fresh(); w += fc(ac[i], ch(i)) + " "; fresh(); w += fn(an[i], ch(i)) + " ";
						fresh(); w += fv(av[i], ch(i)) + " "; fresh(); w += ft(text[i], ch(i)) + " "; fresh(); w += fi(mi[i], ch(i)) + " "; fresh(); w += fa(ai[i], ch(i)) + " ";
						fresh(); w += wide(an[i], ai[i], ch(i)) + " "; fresh(); w += many(1, 2, 3, 4, 5, 6, ai[i], ch(i)) + " "; fresh(); w += rest(ai[i], ch(i)) + " "; fresh(); w += ff(ai[i], ch(i)) + " ";
						fresh(); w += fv(ap[i].v, ch(i)) + " "; fresh(); w += lam(ai[i], ch(i)) + " "; fresh(); w += M(ai[i], ch(i)).s + " "; fresh(); w += k.m(ai[i], ch(i)) + " ";
						fresh(); w += k.o(ai[i], ch(i)) + " "; fresh(); w += k.o(as[i], ch(i)) + " "; fresh(); w += ri(ai[i], ch(i)) + " "; fresh(); w += rs(as[i], ch(i)) + " ";
						fresh(); w += rp(ap[i], ch(i)) + " "; fresh(); w += rc(ac[i], ch(i)) + " "; fresh(); w += wr(ai[i], ch(i)) + `${ai[i]}` + " "; fresh(); w += k.r(ai[i], ch(i)) + " ";
						fresh(); w += k.all(i) + " "; log = "";
						w += fi(made()[0], seen()) + log; log = "";
						try { fresh(); w += fi(av[1], ch(i)); } catch (e) { w += `[${e.message}]`; }
						o = j < 3 ? o + w + "\n" : `${o.size() % 9973}${w}`;
					}
					return o;
				}
			)";
			const std::string first =
				"10 1.50 true0 a!0 00 10 20 20 10 x0 50 20 110 2110 104 1.00 10 10 10 10 i10 sa0 700 z0 700 700 70070 700 40900i4010a0sa0 71s[Cannot pass string to parameter 'p' of 'fi' (declared int)]\n"
				"21 2.51 false1 b!1 11 21 31 31 b1 y1 61 41 121 2121 214 2.01 21 21 21 21 i21 sb1 701 z1 701 701 71171 701 51901i5121b1sb1 71s[Cannot pass string to parameter 'p' of 'fi' (declared int)]\n"
				"32 3.52 true2 c!2 22 32 42 42 2.52 z2 72 62 132 2132 324 3.02 32 32 32 32 i32 sc2 702 z2 702 702 72272 702 62902i6232c2sc2 71s[Cannot pass string to parameter 'p' of 'fi' (declared int)]\n";
			std::string later;
			for (int way = 0; way <= k_ways; ++way) {   // the last: every loop a chunk of its own at once
				auto eng = engine_for(way < k_ways ? way : 3);
				if (way == k_ways) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::at_once); }
				const std::string where = way < k_ways ? way_name(way) : "loops at once";
				eng->execute(source);
				check_eq(first, answer(*eng, "run(3);"), where);
				const std::string got = answer(*eng, "run(400);");
				if (way == 0) { later = got; } else { check_eq(later, got, where); }
			}
		});

		test("a_default_that_is_worked_out_runs_once_where_its_argument_is_left_out_and_costs_a_given_one_nothing", [this]() {
			const std::string source = R"(
				string log = "";
				class P { int v = 0; P(int n) { v = n; } ~P() { log += `~${v}`; } }
				int k = 3; int made = 0;
				int next(int n) { ++made; log += `n${n}`; return n + made; }
				int sum(int x, int y = k * 2) { int r = 0; for (int i = 0; i < 1; ++i) { r += x * 10 + y; } return r; }
				int late(int x, int y = next(k), int z = next(1)) { return x * 100 + y * 10 + z; }
				int fixed(int x, int y = 4, int z = next(k + 1)) { return x * 100 + y * 10 + z; }
				int held(int x, shared_ptr<P> p = make_shared<P>(next(k))) { return x + p.v; }
				int whole(int x, P p = P(next(k))) { p.v += 1; return x + p.v; }
				string loose(int x, var y = [k, k + 1]) { return `${x}${y}`; }
				string text(string s, string t = `${k}!`) { s += "."; return s + t; }
				int called(int x, function<int(int)> f = [](int q) { return q * 2; }) { return f(x); }
				int through(int& n, int by = k + 1) { n += by; return n; }
				int also(int by, int& n = k) { n += by; return n; }
				int reads(const P& p, int by = k * 3) { return p.v * by; }
				int many(int a, int b, int c, int d, int e, int f, int g = k * 2) { return a + b + c + d + e + f + g; }
				class C {
					int own = 5;
					int m(int x, int y = own * 2) { return x * 100 + y; }
					int r(int& n, int by = own + k) { n += by; own = own == 5 ? 6 : 5; return n; }
					static int s(int x, int y = k * 7) { return x * 100 + y; }
					int both(int x) { return m(x) + m(x, 9) + s(x) + s(x, 9); }
				}
				class D { int v = 0; D(int x, int y = k * 2) { v = x * 100 + y; } }
				string given(int n) {
					string o = ""; C c = C(); shared_ptr<C> h = make_shared<C>();
					for (int i = 0; i < n; ++i) {
						int j = i % 4; int t = j; P p = P(j + 1); function<int(int)> tripled = [](int q) { return q * 3; };
						o = `${sum(j, 6)} ${late(j, 5, 6)} ${fixed(j, 5, 6)} ${held(j, make_shared<P>(8))} ${whole(j, p)} ${loose(j, "v")} ${text("a", "b")} ${called(j, tripled)} `;
						o += `${through(t, 7)} ${also(2, t)} ${t} ${reads(p, 5)} ${many(1, 2, 3, 4, 5, 6, j)} ${c.m(j, 8)} ${c.r(t, 9)} ${h.m(j, 8)} ${h.r(t, 1)} ${C::s(j, 3)} ${D(j, 4).v} ${t}`;
					}
					return o;
				}
				string left(int n) {
					string o = ""; C c = C(); shared_ptr<C> h = make_shared<C>();
					for (int i = 0; i < n; ++i) {
						int j = i % 4; int t = j; P p = P(j + 1); made = 0; k = 3 + (i & 1);
						o = `${sum(j)} ${late(j)} ${late(j, 5)} ${fixed(j)} ${fixed(j, 5)} ${held(j)} ${whole(j)} ${loose(j)} ${text("a")} ${called(j)} `;
						o += `${through(t)} ${also(2)} ${k} ${t} ${reads(p)} ${many(1, 2, 3, 4, 5, 6)} ${c.m(j)} ${c.r(t)} ${h.m(j)} ${h.r(t)} ${C::s(j)} ${c.both(j)} ${D(j).v} ${t}`;
					}
					return o;
				}
				string turns(int n) { string o = ""; for (int i = 0; i < n; ++i) { made = 0; int j = i % 4; o = i % 3 == 0 ? `${sum(j)}` : `${sum(j, i % 7)}`; o += i % 5 < 2 ? `${late(j)}` : i % 5 < 4 ? `${late(j, 1)}` : `${late(j, 1, 2)}`; } return o; }
				string refused(int n) { string o = ""; var w = "no"; for (int i = 0; i < n; ++i) { var y = i; if (i == n - 1) { y = w; } try { o = `${sum(1, y)}`; } catch (e) { o += "[" + e.message + "]"; } } return o; }
				string all(int n) { string o = given(n) + "\n"; o += `${log.size()}\n`; log = ""; o += left(n) + "\n"; o += log.size() < 400 ? log : `${log.size()}`; log = ""; o += "\n" + turns(n) + "\n" + refused(n); k = 3; log = ""; return o; }
			)";
			const std::string first =
				"26 256 256 10 6 2v a.b 6 9 11 11 15 23 208 20 208 21 203 204 21\n"
				"18\n"
				"26 243 254 248 259 11 13 2[3, 4] a.3! 4 6 5 5 6 45 31 210 16 210 26 235 865 210 26\n"
				"n3n1n1n4n4n3~9n3~11~1n4n1n1n5n5n4~10n4~12~2n3n1n1n4n4n3~9n3~11~3\n"
				"22212\n"
				"11[Cannot pass string to parameter 'y' of 'sum' (declared int)]";
			std::string later;
			for (int way = 0; way <= k_ways; ++way) {   // the last: every loop a chunk of its own at once
				auto eng = engine_for(way < k_ways ? way : 3);
				if (way == k_ways) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::at_once); }
				const std::string where = way < k_ways ? way_name(way) : "loops at once";
				eng->execute(source);
				check_eq(first, answer(*eng, "all(3);"), where);
				const std::string got = answer(*eng, "all(400);");
				if (way == 0) { later = got; } else { check_eq(later, got, where); }
				if (way == 0 || eng->vm_reference_mode()) { continue; }   // the reference mode's bodies keep a frame environment, which no table binds into
				for (const auto& [name, least, most] : {std::tuple{"sum", 2, 2}, {"late", 3, 3}, {"fixed", 3, 3}, {"held", 2, 2}, {"loose", 2, 2}, {"through", 2, 2}, {"also", 2, 2}, {"many", 7, 7}}) {
					const auto [fewest, all] = arguments_bound_by_table(*eng, name);
					if (all == -1 && way > 1) { continue; }   // a leaf ran in place at every call
					check_eq(most, all, where + ", " + name);
					check_eq(least, fewest, where + ", " + name);
				}
			}
		});

		test("a_reference_to_an_element_of_an_array_of_any_kind_names_it_through_every_change_of_the_array", [this]() {
			over_every_element(R"(
				string local@N(int w) { string s = ""; auto& t = xs[w]; s += `@S`; @O s += ` @S ${shown(t)} ${taken(t)}`; return s; }
				string moved@N(int n) { string s = ""; array<array<@T>> two = [xs, ys]; for (int i = 0; i < n; ++i) { int w = i % 3; auto& xs = two[i & 1]; @T& t = xs[w]; s += `@S`; @O s += ` @S ${shown(t)} ${taken(t)},`; } return s; }
				string each@N() { string s = ""; int w = 1; for (auto& t : xs) { s += `@S`; @O s += ` @S ${shown(t)} ${taken(t)},`; if (s.size() > 200) { break; } } return s; }
				string run@N() {
					string all = "";
					for (int k = 0; k < 5; ++k) {
						xs = @X; try { all += local@N(k % 3); } catch (e) { all += e.message; }
						xs = @X; try { all += "; " + moved@N(4); } catch (e) { all += e.message; }
						xs = @X; try { all += "; " + each@N(); } catch (e) { all += e.message; }
						all += "; " + gone + "\n"; gone = "";
					}
					return all;
				}
			)");
		});

		test("a_range_for_names_or_copies_each_element_of_an_array_of_any_kind_through_every_change_of_the_array", [this]() {
			over_every_element(R"(
				string nested@N() { string s = ""; int w = 1; for (auto& a : xs) { for (auto& t : xs) { @O s += `@S `; if (s.size() > 300) { break; } } auto& t = a; s += `|@S|`; if (s.size() > 300) { break; } } return s; }
				string kept@N(int n) { string s = ""; int w = 0; array<function<string()>> all = []; int i = 0; for (auto& t : xs) { if (i % 2 == n) { all.push([&t]() { return `@S`; }); } @O if (++i > 5) { break; } } for (auto& f : all) { s += f() + " "; } return s; }
				string copies@N() { string s = ""; int w = 2; int i = 0; for (auto t : xs) { @O s += `@S `; if (++i > 7) { break; } } i = 0; for (@T t : xs) { s += `@S `; @O s += `@S,`; if (++i > 7) { break; } } for (var t : xs) { s += `@S;`; } return s; }
				string named@N(array<@T>& xs, int w) { string s = ""; int i = 0; for (@T& t : xs) { @O s += `@S ${taken(t)} `; if (++i > 7) { break; } } for (const @T& t : xs) { s += `@S,`; } for (auto& t : ys) { s += `@S;`; } return s; }
				coroutine string walk@N(int w) { string s = ""; int i = 0; for (auto& t : xs) { yield `@S`; @O yield `${s}@S`; if (++i > 4) { break; } } }
				string slept@N() { string s = ""; auto one = walk@N(0); auto two = walk@N(1); for (int k = 0; k < 6; ++k) { if (!one.done()) { s += `${one.next()} `; } if (!two.done()) { s += `${two.next()} `; } } return s; }
				string first@N(int n) { string s = ""; int w = 1; int i = 0; for (auto& t : xs) { if (i++ < n) { continue; } @O return `${s}@S`; } return "none"; }
				string thrown@N(int n) { string s = ""; int w = 0; int i = 0; for (int k = 0; k < 2; ++k) { try { for (auto& t : xs) { for (auto& u : ys) { if (++i % 3 == n) { @O throw `@S`; } } s += `@S `; if (i > 40) { break; } } } catch (e) { s += `!${e} `; } } return s; }
				string run@N() {
					string all = "";
					for (int k = 0; k < 4; ++k) {
						xs = @X; try { all += nested@N(); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + kept@N(k & 1); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + copies@N(); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + named@N(xs, k % 3); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + slept@N(); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + first@N(k); } catch (e) { all += `${e}`; }
						xs = @X; try { all += "; " + thrown@N(k % 3); } catch (e) { all += `${e}`; }
						all += "; " + gone + "\n"; gone = "";
					}
					return all;
				}
			)");
		});

		test("a_value_written_or_a_text_counted_through_a_range_fors_name_leaves_it_the_place_it_was", [this]() {
			const std::string source = R"(
				enum Kind { a, b, c }
				array<int> is = [1, 2, 3]; array<float> fs = [1.5, 2.5, 3.5]; array<string> ss = ["a", "bc", "def"]; array<var> vs = [1, 2.5, 3];
				array<float> gs = [0.5, 0.25, 0.125]; array<bool> bs = [true, false, true]; array<char> cs = ['a', 'b', 'c']; array<string> ts = ["x", "y", "z"];
				array<math::vec2> ps = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)]; array<uint8> us = [1, 2, 3]; array<Kind> ks = [Kind::a, Kind::b, Kind::c];
				int seen = 0;
				int ints() { int s = 0; int i = 0; for (auto& t : is) { t += 4; ++t; s += t; t = i; ++i; seen += places(); } return s; }
				float floats() { float s = 0.0; for (auto& t : fs) { t += 4; t -= 0.5; s += t; t = 7.25; seen += places(); } return s; }
				int texts() { int n = 0; for (auto& t : ss) { n += t.size(); seen += places(); } return n; }
				void vars() { for (auto& t : vs) { t += 1; seen += places(); } }
				void widened() { int k = 2; for (float& t : gs) { t = k; ++k; seen += places(); } }
				void truths() { for (auto& t : bs) { t = !t; seen += places(); } }
				void letters() { for (char& t : cs) { t = 'k'; seen += places(); } }
				void words() { string s = "w"; for (auto& t : ts) { t = s; s += "o"; seen += places(); } }
				void points() { for (auto& t : ps) { t = math::vec2(8, 9); seen += places(); } }
				string bytes() { string s = ""; int k = 100; for (auto& t : us) { try { t = k; } catch (e) { s += e.message; } k += 100; } for (auto& t : ks) { t = Kind::b; } for (auto& t : is) { t = Kind::c; } return s; }
				string others() { widened(); truths(); letters(); words(); points(); return `${gs} ${bs} ${cs} ${ts} ${ps} ${bytes()} ${us} ${ks} ${is}`; }
				string run() { vars(); return `${ints()} ${floats()} ${texts()} | ${is} ${fs} ${ss} ${vs} | ${others()}`; }
				run();
			)";
			std::string first;
			for (int way = 0; way < k_ways; ++way) {
				auto eng = engine_for(way);
				eng->add_function("places", [host = eng.get()]() { return static_cast<int64_t>(jai::detail::engine_access::cells_counters(*host).element_places); });
				const std::string got = answer(*eng, source);
				if (way == 0) { first = got; } else { check_eq(first, got, way_name(way)); }
				if (way == 4) { check_eq((int64_t)27, eng->execute("seen").as_int(), "a holder took the place's position"); }
			}
		});

		test("a_reference_argument_names_an_element_of_an_array_of_any_kind_through_every_change_of_the_array", [this]() {
			over_every_element(R"(
				int grow@N() { if (xs.size() < 9) { xs.push(@V); } return xs.size() - 1; }
				int shrink@N() { if (xs.size() > 1) { xs.erase(0); } return 0; }
				string through@N(@T& t, int w) { string s = `@S`; @O s += ` @S;`; return s; }
				string looked@N(const @T& t, int w) { string s = `@S`; grow@N(); return s + `@S;`; }
				string loose@N(auto& t, int w) { string s = ""; @O s += `@S;`; return s; }
				string both@N(@T& a, @T c, @T& b, int w) { string s = ""; { @T t = c; s += `@S`; } { auto& t = a; @O s += `@S`; } { @T& t = b; s += `@S;`; } return s; }
				string down@N(@T& t, int w) { if (w <= 0) { string s = ""; @O return s + `@S;`; } return down@N(t, w - 1) + down@N(xs[w % xs.size()], w - 1); }
				function<string()> held@N(@T& t) { return [&t]() { return `@S;`; }; }
				class M@N { string log = ""; @T f = @V; M@N(@T& t, int w) { string s = ""; @O log += s + `@S`; } string m(@T& t, int w) { string s = ""; @O return s + `@S;`; } string own(int w) { return through@N(f, w) + this.m(f, w); } }
				string calls@N(int k) {
					string s = ""; array<array<@T>> two = [xs, ys]; M@N m = M@N(ys[0], 0);
					for (int i = 0; i < 4; ++i) {
						int w = (i + k) % 3; if (w >= xs.size()) { w = 0; }
						s += through@N(xs[w], w); s += looked@N(xs[0], w); s += loose@N(xs[w % xs.size()], w); s += both@N(xs[0], xs[0], ys[w], w);
						s += through@N(two[i & 1][0], 0); s += m.m(xs[0], 0) + m.own(0) + m.log; M@N made = M@N(xs[0], 0); s += made.log;
						s += through@N(xs[0], grow@N()); s += through@N(xs[xs.size() - 1], shrink@N());
						if (s.size() > 900) { break; }
					}
					return s;
				}
				string run@N() {
					string all = "";
					for (int k = 0; k < 4; ++k) {
						xs = @X; ys = @Y; try { all += calls@N(k); } catch (e) { all += `${e}`; }
						xs = @X; ys = @Y; try { all += "; " + down@N(xs[1], 2); } catch (e) { all += `${e}`; }
						xs = @X; ys = @Y; try { auto f = held@N(xs[1]); all += "; " + f(); xs[1] = @V; all += f(); xs.insert(0, @V); all += f(); xs.clear(); all += f(); } catch (e) { all += `${e}`; }
						all += "; " + gone + "\n"; gone = "";
					}
					return all;
				}
			)", false);   // the interpreter counts a handle by its argument list too
		});

		test("a_callee_that_ends_or_rebinds_the_callers_local_reads_it_as_it_is_then", [this]() {
			agree(R"(
				class N { int v = 0; N(int a) { v = a; } ~N() { gone += v; if (on_gone) { on_gone(); } } }
				int gone = 0; function<void()> on_gone = null;
				string lose(const shared_ptr<N>& q, shared_ptr<N>& victim, int i) {
					string s = `${q ? q.v : -1}`;
					for (int k = 0; k < 1; ++k) { victim = null; s += `,${q ? q.v : -1},${victim ? victim.v : -1}`; }
					return s + ` `;
				}
				string over(shared_ptr<N>& r, int i) { string s = ""; for (int k = 0; k < 2; ++k) { r = make_shared<N>(r.v * 2); s += `${r.v}:${gone} `; } return s; }
				class V {
					int x = 1; string log = "";
					string add(const V& o) { string s = ""; for (int k = 0; k < 2; ++k) { x += o.x; s += `${x},${o.x} `; } return s; }
					string swap_with(V& o) { string s = ""; for (int k = 0; k < 1; ++k) { V t = o; o = this; x = t.x; s += `${x},${o.x} `; } return s; }
				}
				class M { int v = 1; string same(const shared_ptr<M>& o, int k) { string s = ""; for (int i = 0; i < k; ++i) { v += o.v; s += `${o.v} `; } return s; } }
				string run(int turn) {
					string out = ""; gone = 0; on_gone = null;
					shared_ptr<N> p = make_shared<N>(1 + turn); shared_ptr<N> keep = make_shared<N>(50);
					V a = V(); V b = V(); b.x = 5; shared_ptr<M> m = make_shared<M>();
					for (int i = 0; i < 4; ++i) {
						out += over(p, i) + lose(p, p, i) + lose(p, keep, i);
						if (i == 1) { on_gone = [&p]() { shared_ptr<N> back = make_shared<N>(1000); if (!p) { p = back; } else { back.v = 0; } on_gone = null; }; }
						if (!p) { p = make_shared<N>(3 + i); }
						keep = p;
						out += a.add(a) + a.add(b) + a.swap_with(b) + m.same(m, 2) + ";";
					}
					return out + `${gone}`;
				}
				`${run(0)}|${run(0)}|${run(1)}`;
			)");
		});

		test("a_parameter_that_is_captured_shares_the_callers_variable", [this]() {
			agree(R"(
				function<int()> kept = null;
				int grab(int& r) { kept = [&r]() { return r; }; for (int k = 0; k < 1; ++k) { r = r + 1; } return r; }
				class G { int k = 0; int grab(int& r) { kept = [&r]() { r += 1; return r; }; for (int i = 0; i < 1; ++i) { r += 2; } return r; } }
				int down(int& r, int depth) { r += 1; if (depth == 0) { kept = [&r]() { return r * 2; }; return r; } int own = depth; int below = down(own, depth - 1); return below + own + down_same(r, depth); }
				int down_same(int& r, int depth) { for (int k = 0; k < 1; ++k) { r += depth; } return r; }
				coroutine int walk(int from) { int own = from; for (int i = 0; i < 4; ++i) { down_same(own, 1); down_same(own, i); yield own; down_same(own, 10); } }
				int once(int a) { int s = 0; for (int i = 0; i < 3; ++i) { s = s * 10 + down_same(a, 1); } return s; }
				string run() {
					string out = ""; G g = G();
					for (int t = 0; t < 3; ++t) {
						int a = 5; int s = 0;
						for (int i = 0; i < 3; ++i) { s = s + down_same(a, 1) + grab(a); }
						a = 40; out += `${s} ${kept()} `;
						int b = 1; for (int i = 0; i < 3; ++i) { down_same(b, 2); if (i == t) { g.grab(b); } }
						out += `${b} `; out += `${kept()} `; out += `${b} `;
						int c = 1; out += `${down(c, 3)} ${c} ${kept()} `;
						int d = 0; auto w = walk(t); for (int i = 0; i < 3; ++i) { out += `${w.next()} ${down_same(d, 1)} ${d} `; }
						out += `${once(t)};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_reference_is_handed_on_to_its_own_type_and_to_a_base", [this]() {
			agree(R"(
				class Animal { int legs = 4; string name() { return "animal"; } }
				class Dog : Animal { string name() override { return "dog"; } }
				class Cat : Animal { int lives = 9; string name() override { return "cat"; } }
				string feed(Animal& a, int by) { string s = ""; for (int i = 0; i < 1; ++i) { a.legs += by; s += a.name(); } return s + `${a.legs} `; }
				string walk(Animal& a, int depth) { if (depth == 0) { return feed(a, 1); } return feed(a, depth) + walk(a, depth - 1); }
				string walk_dog(Dog& d, int depth) { string s = feed(d, 1); for (int i = 0; i < depth; ++i) { s += feed(d, i); } return s; }
				string peek(const shared_ptr<Animal>& h) { string s = ""; for (int i = 0; i < 1; ++i) { s += h ? h.name() : "none"; } return s + " "; }
				string any(var& v) { string s = ""; for (int i = 0; i < 1; ++i) { s += `${v}`; } return s + " "; }
				string inferred(const auto& v) { string s = ""; for (int i = 0; i < 1; ++i) { s += `${v}`; } return s + " "; }
				void bump(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } }
				void twice(int& n) { bump(n, 1); bump(n, n); for (int i = 0; i < 1; ++i) { bump(n, i); } }
				class Box { int n = 1; Animal pet = Dog(); void grow() { bump(n, 2); twice(n); for (int i = 0; i < 2; ++i) { bump(this.n, i); } } string look() { string s = feed(pet, 1); return s + walk(pet, 1); } }
				string run() {
					string out = "";
					Animal x = Dog(); Dog d = Dog(); Cat c = Cat(); shared_ptr<Animal> h = null; Box box = Box(); array<int> xs = [1, 2, 3]; array<Animal> zoo = [Dog(), Cat(), Animal()]; var v = 1; int n = 1;
					for (int i = 0; i < 6; ++i) {
						out += feed(x, 1) + walk(x, 2) + walk(d, 1) + walk_dog(d, 2) + feed(c, 1) + feed(zoo[i % 3], 1) + walk(zoo[i % 3], 1);
						x = i % 2 == 0 ? cast<Animal>(c) : cast<Animal>(d);
						out += peek(h); if (i % 2 == 0) { h = make_shared<Cat>(); } else { h = i == 3 ? null : make_shared<Animal>(); }
						box.grow(); out += box.look() + `${box.n} `;
						bump(xs[i % 3], i); bump(n, xs[0]); twice(n); if (n > 1000) { n = 1; }
						out += any(v) + inferred(n) + inferred(x.legs) + `${xs} ${n};`; v = i % 2 == 0 ? "t" : i;
					}
					return out;
				}
				run();
			)");
		});

		test("a_site_whose_callees_differ_in_what_they_take_by_reference", [this]() {
			agree(R"(
				class A { string take(int& n, string s) { for (int i = 0; i < 1; ++i) { n += 1; } return `a${n}${s} `; } }
				class B { string take(int n, string s) { for (int i = 0; i < 1; ++i) { n += 100; } return `b${n}${s} `; } }
				class C { string take(const int& n, string& s) { for (int i = 0; i < 1; ++i) { s += "c"; } return `c${n}${s} `; } }
				class D { string take(const int& n, const string& s) { string o = ""; for (int i = 0; i < 1; ++i) { o += s; } return `d${n}${o} `; } }
				class Base { int k = 0; string go(int& n) { return "base"; } string call(int times) { string out = ""; int own = 1; for (int i = 0; i < times; ++i) { out += go(own) + `${own} `; } return out; } }
				class Up : Base { string go(int& n) override { for (int i = 0; i < 1; ++i) { n += 2; } return "up"; } }
				class Down : Base { string go(int& n) override { for (int i = 0; i < 1; ++i) { n -= 3; k += 1; } return `down${k}`; } }
				string each(var o, int& shared) { int n = 5; string s = "s"; string out = ""; for (int i = 0; i < 2; ++i) { out += o.take(n, s); out += o.take(shared, s); } return out + `${n}${s} `; }
				string run() {
					string out = ""; int shared = 1000; array<var> all = [A(), B(), C(), D()];
					for (int i = 0; i < 9; ++i) { out += each(all[(i * 3 + i / 4) % 4], shared); }
					array<shared_ptr<Base>> bases = [make_shared<Up>(), make_shared<Down>(), make_shared<Base>()];
					for (int i = 0; i < 7; ++i) { out += bases[i % 3].call(2 + i % 2) + ";"; }
					return out + `${shared}`;
				}
				run();
			)");
		});

		// `[r.back(), Runs(1)]`: a call's reference ahead of an element that runs code is copied as the interpreter copies it, and a result of its own is taken
		test("a_literal_copies_what_a_call_hands_back_by_reference", [this]() {
			agree(R"(
				int copies = 0;
				class Runs { int v = 0; Runs(int a) { v = a; } Runs(const Runs& o) { v = o.v + 100; ++copies; } }
				class Plain { int v = 0; Plain(int a) { v = a; } }
				array<Runs> r = [Runs(3), Runs(4)]; array<Plain> p = [Plain(3), Plain(4)]; array<array<int>> n = [[1], [2]]; map<string, Runs> m = {"k": Runs(8)};
				Runs& named(int i) { return r[i]; }
				Plain& plain(int i) { return p[i]; }
				Runs made(int v) { return Runs(v); }
				int one() { return 1; }
				string builtins() { array<Runs> l = [r.back(), r.front(), m.get("k", Runs(0)), Runs(1)]; for (Runs& x : l) { x.v += 50; } return `${l[0].v} ${l[1].v} ${l[2].v} ${l[3].v} `; }
				string functions() { array<Runs> l = [named(1), Runs(1)]; array<Plain> k = [plain(1), Plain(1)]; l[0].v += 50; k[0].v += 50; return `${l[0].v} ${k[0].v} `; }
				string open() { function f = named; var l = [f(1), one()]; l[0].v += 50; return `${l[0].v} `; }
				string nested() { array<array<Runs>> l = [[named(1), Runs(0)], [Runs(2), named(0)]]; l[0][0].v += 50; l[1][1].v += 50; return `${l[0][0].v} ${l[1][1].v} `; }
				string keyed() { map<string, Runs> l = {"a": r.back(), "b": named(0), "c": Runs(1)}; l["a"].v += 50; l["b"].v += 50; return `${l["a"].v} ${l["b"].v} `; }
				string lists() { array<array<int>> l = [n.back(), [one()]]; l[0].push(9); return `${l[0].size()} `; }
				string handles() { shared_ptr<Runs> s = make_shared<Runs>(6); array<shared_ptr<Runs>> hs = [s]; array<shared_ptr<Runs>> l = [hs.back(), make_shared<Runs>(1)]; l[0].v += 50; return `${s.v} `; }
				string taken() { copies = 0; array<Runs> l = [made(5), made(6), Runs(7)]; return `${l[0].v} ${l[1].v} ${copies} `; }
				string all() { return builtins() + functions() + open() + nested() + keyed() + lists() + handles() + taken(); }
				string s = ""; for (int i = 0; i < 3; ++i) { s = all(); }
				s + `| ${r[0].v} ${r[1].v} ${p[1].v} ${n[1].size()} ${m["k"].v}`;
			)", "154 153 158 51 154 54 154 154 153 154 153 2 56 5 6 0 | 3 4 4 1 8");
		});

		// what stands ahead of an element or a field in its call is read as it stands: the element's copy constructor runs where the parameter is bound or
		// the container stores it, once every argument was evaluated, and may let go of what stood there
		test("an_element_whose_copy_runs_code_is_copied_once_every_argument_was_evaluated", [this]() {
			const std::string program = R"(
				string gone = "";
				class H { int id = 0; array<Evil> items; map<int, Evil> named; P p = P(1); H(int i) { id = i; p = P(i); } ~H() { gone += `~H${id}`; } }
				class P { int n = 0; P(int i) { n = i; } int operator+(Evil e) { return n * 1000 + e.v; } int operator[](Evil e) { return n * 10000 + e.v; } }
				shared_ptr<H> h = null; bool armed = false; array<Evil> g; array<Evil> a;
				void hit() { if (armed) { armed = false; h = @N; g = [Evil(70), Evil(71)]; } }
				class Evil { int v = 0; Evil(int k) { v = k; } Evil(const Evil& other) { v = other.v + 100; hit(); } }
				class O { Evil e = Evil(5); int plain = 6; }
				O o;
				int ahead(shared_ptr<H> x, Evil e, int k) { int s = 0; for (int i = 0; i < 1; ++i) { s += (x ? x.id : -1) * 1000 + e.v + k; } return s; }
				int behind(Evil e, shared_ptr<H> x, int k) { int s = 0; for (int i = 0; i < 1; ++i) { s += (x ? x.id : -1) * 1000 + e.v + k; } return s; }
				string push() { h.items.push(@R); return ""; }
				string insert() { h.items.insert(0, @R); return ""; }
				string store() { h.named[3] = @R; return ""; }
				string global() { g.push(@R); return ""; }
				string calls() { return `${ahead(h, @R, o.plain)} `; }
				string later() { return `${behind(@R, h, o.plain)} `; }
				string plus() { return `${h.p + @R} `; }
				string at() { return `${h.p[@R]} `; }
				string run(string which, bool on) {
					armed = false; h = make_shared<H>(1); shared_ptr<H> kept = which == "push" ? h : null; h.items = [Evil(9)]; g = [Evil(1)]; a = [Evil(3), Evil(4)]; gone = ""; armed = on;
					string s = "";
					for (int i = 0; i < 1; ++i) { s += which == "push" ? push() : which == "insert" ? insert() : which == "store" ? store() : which == "global" ? global() : which == "calls" ? calls() : which == "later" ? later() : which == "plus" ? plus() : at(); }
					armed = false;
					return s + `${h ? h.id : -1}${h ? h.items.size() : -1}${kept ? kept.items.size() : -1}${g.size()}${gone}; `;
				}
				string s = "";
				for (string which : ["push", "insert", "store", "global", "calls", "later", "plus", "at"]) { for (int i = 0; i < 4; ++i) { string r = run(which, i == 3); if (i > 1) { s += r; } } }
				s;
			)";
			for (const char* element : {"a[0]", "a.back()", "a.front()", "o.e"}) {
				for (const char* next : {"make_shared<H>(2)", "null"}) { agree(filled(filled(program, "@R", element), "@N", next)); }
			}
		});

		// a method reads its field once the arguments ran, and a reload one of them made dropped it: the field's error is the one raised, not a later argument's
		test("a_field_a_reload_dropped_is_missed_ahead_of_its_arguments_error", [this]() {
			const auto program = [](const char* use) {
				return filled("class I { array<int> g = [1]; } class C { int n = 1; int q = 1; array<int> f = [1]; I i = I(); shared_ptr<C> h = null; map<int, int> m; string run(int z, bool swap) { array<int> xs = [1, 2]; string s = \"ran\"; if (!h) { h = make_shared<C>(); } "
				              "for (int i = 0; i < 1; ++i) { if (swap) { again(\"class C { int n = 1; string run(int z, bool swap) { return \\\"new\\\"; } }\"); } "
				              "try { @U } catch (e) { s = `${e}`; } } return s; } }\n", "@U", use) +
				       "C c; string s = \"\"; for (int i = 0; i < 3; ++i) { s += c.run(1, false) + c.run(0, false); } s + c.run(0, true);";
			};
			for (const char* use : {"f.push(1 / z);", "int k = m.get(1 / z, 2);", "f.push(xs[z + 3]);", "f.insert(0, 1 / z);", "f.push(n / z);", "var w = z; f.push(1 / w);", "this.f.push(1 / z);",
			                        "C& o = this; o.f.push(1 / z);", "this.i.g.push(1 / z);", "f.push(m.get(1 / z, 2));", "f.push(1); f.push(1 / z);", "var w = z; f.push(q / w);", "int g = q + m.get(1 / z, 2);", "h.f.push(1 / z);"}) {
				agree(program(use));
			}
			// behind a call among the arguments: the reference mode (2) knows no builtin's from one that runs script, and tells the argument's error
			for (const char* use : {"f.push(xs.back() / z);", "f.push(xs.size() / z);", "f.push(s.size() / z);", "array<int> e = []; f.push(e.back());", "this.i.g.push(xs.size() / z);"}) {
				const std::string source = program(use), expected = answer(*engine_for(0), source);
				check_true(expected.find("Undefined variable 'f'") != std::string::npos || expected.find("no member 'i'") != std::string::npos, expected);
				for (const int way : {1, 3, 4}) { check_eq(expected, answer(*engine_for(way), source), std::string(way_name(way)) + ": " + use); }
			}
		});

		// `f(h, o.v)`: the read of a plain field runs nothing, so a handle or a T& ahead of it is bound as it stands. One that a getter of the class, or of
		// one derived from it, may answer runs code, and a class value's copy is made ahead of a read that raises
		test("an_argument_ahead_of_a_plain_field_is_taken_as_it_stands", [this]() {
			const std::string program = R"(
				string gone = "";
				class N { int v = 1; shared_ptr<N> next = null; ~N() { gone += `~${v}`; } }
				shared_ptr<N> held = null;
				class B { int plain = 5; shared_ptr<N> link = null; int _get_got() { held = null; return 6; } }
				class D : B { int own = 7; }
				class E : B { int own = 9; @G }
				class M { int by_ref(shared_ptr<N>& h, int k) { int s = 0; for (int i = 0; i < 1; ++i) { s += h ? h.v : -1; } return s * 100 + k; } }
				string by_ref(shared_ptr<N>& h, int k) { string s = ""; for (int i = 0; i < 1; ++i) { s += h ? `${h.v}` : "null"; } return s + `:${k} `; }
				string by_value(shared_ptr<N> h, int k) { string s = ""; for (int i = 0; i < 1; ++i) { s += h ? `${h.v}` : "null"; if (h) { int c = h.use_count(); s += `/${c}`; } } return s + `:${k} `; }
				string of_class(N& n, array<int>& xs, int k) { for (int i = 0; i < 1; ++i) { n.v += 1; xs[0] += k; } return `${n.v}:${xs[0]} `; }
				string copied(N n, int k) { string s = ""; for (int i = 0; i < 1; ++i) { s += `${n.v}`; } return s + `:${k} `; }
				string alike(shared_ptr<N>& h, @T o, N& n, array<int>& xs) { return by_ref(h, @R) + by_value(h, @R) + by_ref(o.link, @R) + of_class(n, xs, @R); }
				string value(N& n, @T o) { return copied(n, @R); }
				string method(shared_ptr<N>& h, @T o, M& m) { return `${m.by_ref(h, @R)} `; }
				string run(@T o, int which) {
					N n; n.v = 4; M m; array<int> xs = [1]; held = make_shared<N>(); if (o) { o.link = held; }
					string r = "";
					for (int i = 0; i < 3; ++i) { try { r += which == 0 ? alike(held, o, n, xs) : which == 1 ? value(n, o) : method(held, o, m); } catch (e) { r += `${e} `; } }
					return r + `${held == null} ${gone};`;
				}
				string all(int which) { return run(make_shared<D>(), which) + run(make_shared<E>(), which) + run(null, which); }
				`${all(0)} ${all(1)} ${all(2)}`;
			)";
			struct row { const char *type, *read, *getter; bool plain; };
			for (const row& r : {row{"shared_ptr<B>", "o.plain", "", true}, row{"shared_ptr<B>", "o.plain", "int _get_plain() { held = null; return 8; }", false}, row{"shared_ptr<B>", "o.got", "", false},
			                     row{"shared_ptr<B>", "o.link.v", "", true}, row{"shared_ptr<B>", "o.plain + o.link.v * 2", "", true}, row{"var", "o.plain", "", false}}) {
				std::string source = program;
				for (const auto& [mark, text] : {std::pair{"@T", r.type}, {"@R", r.read}, {"@G", r.getter}}) { source = filled(source, mark, text); }
				agree(source);
				const std::string where = std::string(r.type) + ", " + r.read + ", " + r.getter;
				check_true((words(source, "alike", "\tCAPTURE_ARG ") == 0) == r.plain, where + ": a capture where the read runs code, and only there");
				check_true(words(source, "value", "\tCAPTURE_ARG ") == 1, where + ": a class value's stays");
			}
			// the class gains the getter once its callers have run
			agree_over({filled(filled(filled(program, "@T", "shared_ptr<B>"), "@R", "o.plain"), "@G", ""),
			            "again(\"class E : B { int own = 9; int _get_plain() { held = null; return 8; } }\"); `${all(0)} ${all(1)} ${all(2)}`;"});
		});

		// `f(c.r, c.g, c.b)`: a number for a parameter that takes a value is taken as it is read, whatever the function, the method or the constructor. One with
		// code behind it is what it was at its turn, and a getter behind a name runs once and there
		test("a_number_given_to_a_parameter_that_takes_a_value_needs_no_capture", [this]() {
			const std::string kinds = R"JAI(
				string log = "";
				class Src {
					float r = 0.5; float g = 1.5; float b = 2.5; int n = 3;
					float _get_w() { log += "w"; r += 10.0; return r + 0.25; }
				}
				class Color { float r = 0.0; float g = 0.0; float b = 0.0; Color(float x, float y, float z) { r = x; g = y; b = z; } string text() { return `${r},${g},${b}`; } }
				class Slow { string t = ""; Slow(float x, float y, float z) { for (int j = 0; j < 2; ++j) { t += `${x}/${y}/${z}.`; } } string text() { return t; } }
				class Put { float now = 0.0; Put(float& x, float y, float z) { x += y; now = x * 10.0 + z; } string text() { return `${now}`; } }
				class Two { string t = ""; Two(float x, float y, float z) { t = `f${x},${y},${z}`; } Two(float& x, string y, float z) { x += 1.0; t = `r${x}${y}`; } string text() { return t; } }
				class Any { string t = ""; Any(var x, auto y, float z) { t = `${x},${y},${z}`; } string text() { return t; } }
				class Kid : Color { Kid(float x, float y, float z) : Color(x, y, z) {} }
				class O { float k = 1.0; string mix(float x, float y, float z) { return `${x * k},${y},${z}`; } string put(float& x, float y, float z) { x += y; return `${x},${z}`; } static string st(float x, float y, float z) { return `${x},${y},${z}`; } }
				string take(float x, float y, float z) { return `${x},${y},${z}`; } string slow(float x, float y, float z) { string t = ""; for (int j = 0; j < 2; ++j) { t += `${x}/${y}/${z}.`; } return t; }
				string put(float& x, float y, float z) { x += y; return `${x},${z}`; } string any(var x, auto y, float z) { return `${x},${y},${z}`; }
				float bump(Src& c) { c.r += 100.0; c.g += 100.0; c.b += 100.0; return c.g; } float fails(Src& c) { c.r += 5.0; if (c.r > 50.0) { throw `no ${c.r}`; } return c.r; }
			)JAI";
			const std::string body = R"JAI(
				string run@N(int n) {
					Src c; shared_ptr<Src> h = make_shared<Src>(); O o; array<float> vs = [4.5, 5.5, 6.5, 7.5]; string s = "";
					for (int i = 0; i < n; ++i) { if (i == 7) { h = null; } try { @C } catch (e) { s += `<${e}>`; } s += ` ${c.r} ${c.g} ${c.b} ${vs[0]} ${log};`; log = ""; }
					return s + "\n";
				}
			)JAI";
			const std::vector<std::string> plain = {"c.r, c.g, c.b", "vs[i % 3], c.g, c.b", "c.r, vs[1], c.b", "c.r * 2.0, c.g + c.b, c.b", "c.g, c.g, c.g", "vs[i], vs[i], vs[i]", "c.n, c.n, c.n"};
			std::vector<std::string> rows = plain;
			rows.insert(rows.end(), {"c.r, bump(c), c.b", "c.r, c.g, bump(c)", "c.w, c.r, c.b", "c.r, c.w, c.r", "c.r, c.r, c.w", "c.r, vs[i + 1], c.b", "c.r, c.g, vs[i + 1]", "c.r, fails(c), c.b", "vs[i % 3], bump(c), vs[i % 3]", "h.r, h.g, h.b", "c.r, h.g, c.b", "bump(c), c.g, c.b"});
			for (const std::string call : {"s += Color(@A).text();", "Color d(@A); s += d.text();", "s += Slow(@A).text();", "s += Kid(@A).text();", "s += make_shared<Color>(@A).text();", "s += Put(@A).text();", "s += Two(@A).text();", "s += Any(@A).text();",
			                               "s += take(@A);", "s += slow(@A);", "s += put(@A);", "s += any(@A);", "s += o.mix(@A);", "s += o.put(@A);", "s += O::st(@A);"}) {
				const bool refers = call.find("ut(") != std::string::npos;   // a T& takes no int and no call's result
				std::string source = kinds, all = "string all = \"\";";
				for (size_t n = 0; n < rows.size(); ++n) {
					if (refers && (rows[n].rfind("c.n", 0) == 0 || rows[n].rfind("bump", 0) == 0)) { continue; }
					source += filled(filled(body, "@C", filled(call, "@A", rows[n])), "@N", std::to_string(n));
					all += " all += run" + std::to_string(n) + "(10);";
				}
				source += all + " all;";
				agree(source);
				if (call.find("Two(") != std::string::npos) { continue; }   // an overload set is asked at each argument
				for (size_t n = 0; n < plain.size(); ++n) {
					if ((refers && rows[n].rfind("c.n", 0) == 0) || (call.find("ny(") != std::string::npos && rows[n].find("vs[") != std::string::npos)) { continue; }   // an auto's element goes by its place
					check_eq(size_t{0}, words(source, "run" + std::to_string(n), "CAPTURE_ARG "), filled(call, "@A", rows[n]));
				}
			}
		});

		// `o.count(b, clear(b))`: the bind lets go of what b held, whose destructor raises: the function's body does not run, wherever the argument stood
		test("a_destructor_that_raises_as_an_argument_is_bound_keeps_the_body_from_running", [this]() {
			const std::string program = R"(
				bool armed = false; int ran = 0; string log = "";
				class Bomb { int tag = 0; Bomb(int t) { tag = t; } ~Bomb() { log += `~${tag}`; if (armed && tag == 1) { throw "BOOM"; } } }
				@T held = @I; array<@T> list = [@I];
				class B { @T kept = @I; int hits = 0; int count(@T& b, int k) { hits += 1; ++ran; int s = 0; for (int i = 0; i < 1; ++i) { s += k; } return s; } }
				B box;
				int count(@T& b, int k) { ++ran; int s = 0; for (int i = 0; i < 1; ++i) { s += k; } return s; }
				int mixed(@T& b, @T& c, const float& y, int k) { ++ran; int s = 0; for (int i = 0; i < 1; ++i) { s += k; } return s; }
				int clear(@T& b) { b = @I; return 5; }
				string run(int tag) {
					string s = ""; @T b = @I; @T c = @I; float y = 2.5;
					for (int way = 0; way < 6; ++way) {
						ran = 0; log = "";
						b = @N; held = @N; box.kept = @N; list[0] = @N; c = @I;
						try {
							if (way == 0) { s += `${count(b, clear(b))}`; }
							if (way == 1) { s += `${count(held, clear(held))}`; }
							if (way == 2) { s += `${count(box.kept, clear(box.kept))}`; }
							if (way == 3) { s += `${count(list[0], clear(list[0]))}`; }
							if (way == 4) { s += `${box.count(b, clear(b))}`; }
							if (way == 5) { s += `${mixed(c, b, y, clear(b))}`; }
						} catch (e) { s += `${e}`; }
						bool was = armed; armed = false; s += `/${ran}${log} `; b = @I; held = @I; box.kept = @I; list[0] = @I; armed = was;
					}
					return s + `${box.hits};`;
				}
				string s = ""; for (int i = 0; i < 12; ++i) { run(1); } s += run(1); armed = true; s += run(1) + run(2) + run(1); armed = false;
				s;
			)";
			struct row { const char *type, *none, *made; };
			for (const row& r : {row{"var", "null", "Bomb(tag)"}, row{"shared_ptr<Bomb>", "null", "make_shared<Bomb>(tag)"}, row{"shared_ptr<Bomb>", "make_shared<Bomb>(7)", "make_shared<Bomb>(tag)"}}) {
				agree(filled(filled(filled(program, "@T", r.type), "@I", r.none), "@N", r.made));
			}
		});

		// ... and what an argument held when it was evaluated, replaced by a later one, goes as the parameter is bound, ahead of the body, wherever it stood
		test("what_a_later_argument_replaced_goes_ahead_of_the_body", [this]() {
			agree(R"(
				string log = "";
				class Tag { int tag = 0; Tag(int t) { tag = t; } ~Tag() { log += `~${tag}`; } }
				class Box { var kept = null; shared_ptr<Tag> typed = null; }
				Box box; array<var> list = [0]; array<shared_ptr<Tag>> handles = [null];
				int open(var& b, int k) { log += "["; for (int i = 0; i < 1; ++i) { k += 1; } log += "]"; return k; }
				int typed(shared_ptr<Tag>& b, int k) { log += "["; for (int i = 0; i < 1; ++i) { k += 1; } log += "]"; return k; }
				int clear(var& b) { for (int i = 0; i < 1; ++i) { b = null; } return 5; }
				int drop(shared_ptr<Tag>& b) { for (int i = 0; i < 1; ++i) { b = null; } return 5; }
				string run() {
					string s = ""; int k = 0;
					box.kept = Tag(1); log = ""; open(box.kept, clear(box.kept)); s += `${log} `;
					list[0] = Tag(1); log = ""; open(list[0], clear(list[0])); s += `${log} `;
					list[k] = Tag(1); log = ""; open(list[k], clear(list[k])); s += `${log} `;
					box.typed = make_shared<Tag>(1); log = ""; typed(box.typed, drop(box.typed)); s += `${log} `;
					handles[0] = make_shared<Tag>(1); log = ""; typed(handles[0], drop(handles[0])); s += `${log} `;
					return s;
				}
				string s = ""; for (int i = 0; i < 12; ++i) { s = run(); }
				s;
			)", "~1[] ~1[] ~1[] ~1[] ~1[] ");
		});

		// a by-value handle beside a T&: a null that carries no type and a handle to a derived class are the parameter's as they are where no T& stands
		// beside them, and a handle to another class is refused
		test("a_by_value_handle_beside_a_reference_takes_a_null_and_a_derived_handle_where_it_stands", [this]() {
			const std::string program = R"(
				class B { int v = 1; shared_ptr<B> next = null; }
				class D : B { int w = 2; }
				class Q { int v = 9; }
				int behind(@P r, shared_ptr<B> p) { int s = 0; for (int i = 0; i < 1; ++i) { s += p ? p.v : 5; if (p) { int c = p.use_count(); s += c * 10; } } p = r2; for (int i = 0; i < 1; ++i) { s += p.v; } return s; }
				int ahead(shared_ptr<B> p, @P r) { int s = 0; for (int i = 0; i < 1; ++i) { s += p ? p.v : 5; if (p) { int c = p.use_count(); s += c * 10; } } p = r2; for (int i = 0; i < 1; ++i) { s += p.v; } return s; }
				shared_ptr<B> r2 = make_shared<B>();
				string run() {
					int n = 1; shared_ptr<B> h = make_shared<B>(); shared_ptr<D> d = make_shared<D>(); B b; int s = 0; var other = make_shared<Q>();
					for (int i = 0; i < 60; ++i) { s += behind(@R, @V) + ahead(@V, @R); }
					return `${s} ${d.use_count()} ${h.use_count()} ${h.next == null}`;
				}
				run();
			)";
			for (const auto& [parameter, argument] : {std::pair{"int&", "n"}, {"shared_ptr<B>&", "h"}, {"B&", "b"}, {"int&", "b.v"}, {"shared_ptr<B>&", "h.next"}}) {
				for (const char* value : {"null", "h.next", "d", "h", "other"}) {
					const std::string source = filled(filled(filled(program, "@P", parameter), "@R", argument), "@V", value);
					agree(source);
					const std::string where = std::string(parameter) + " " + argument + ", " + value;
					if (std::string(value) == "other") {
						check_true(answer(*engine_for(4), source).find("Cannot pass Q to parameter 'p'") != std::string::npos, where + ": refused: " + answer(*engine_for(4), source));
						continue;
					}
					for (const int way : {3, 4}) {
						auto eng = engine_for(way);
						(void)answer(*eng, source);
						const auto general = jai::detail::engine_access::cells_counters(*eng).general_named_calls;
						check_true(general <= 12, std::string(way_name(way)) + ", " + where + ": " + std::to_string(general) + " of 120 general");
					}
				}
			}
		});

		// `q.c.add(o.x)`: the read of a plain field runs nothing, so nothing is staged for the receiver ahead of it: it is read, and its error raised, as ahead of
		// a local. A getter, and a copy constructor that the binding runs, still find the receiver their call was made on
		test("a_receiver_ahead_of_a_plain_field_is_read_as_ahead_of_a_local", [this]() {
			const std::string program = R"(
				string log = ""; bool armed = false;
				class V { int v = 1; V() {} V(const V& o) { v = o.v + 10; log += "c"; if (armed) { armed = false; hit(); } } }
				class P { int x = 1; int z = 0; string s = "k"; V v; }
				class R : P { @G }
				class C { int n = 0; int add(int a) { for (int i = 0; i < 1; ++i) { n += a; } return n; } int val(V a) { for (int i = 0; i < 1; ++i) { n += a.v; } return n; } }
				class D : C { int add(int a) override { n += 100 * a; return n; } }
				class Q { shared_ptr<C> c = make_shared<C>(); C w; var any = make_shared<C>(); array<int> xs = [1, 2]; array<V> vs = []; map<string, int> m; string t = "kk"; array<shared_ptr<C>> cs = [make_shared<C>()]; }
				shared_ptr<Q> held = null;
				void hit() { log += "!"; held.c = make_shared<D>(); held.w = C(); held.any = make_shared<D>(); held.xs = [9]; held.vs = []; held.m.clear(); held.t = "zz"; held.cs = [make_shared<D>()]; }
				string via(@Q q, shared_ptr<P> o) { string r = ""; for (int i = 0; i < 2; ++i) { @C; r += "; "; } return r; }
				string run(shared_ptr<P> o, bool on, bool gone) {
					held = make_shared<Q>(); held.m["k"] = 5; log = ""; armed = false;
					if (gone) { held.c = null; held.any = null; held.cs = [null]; }
					string r = ""; armed = on;
					try { r = via(held, o); } catch (e) { r = `${e}`; }
					armed = false; int left = held.c ? held.c.n : -1;
					return r + `${log} ${left} ${held.w.n} ${held.xs} ${held.vs.size()} ${held.t}\n`;
				}
				string all() { string r = ""; for (int k = 0; k < 8; ++k) { r += run(k % 2 == 0 ? make_shared<P>() : null, k % 4 > 1, k > 3); } return r + run(make_shared<R>(), false, false) + run(make_shared<R>(), true, false); }
				all() + all();
			)";
			for (const char* q : {"shared_ptr<Q>", "Q&", "const shared_ptr<Q>&"}) {
				for (const char* c : {"r += `${q.c.add(o.x)}`", "r += `${q.w.add(o.x)}`", "r += `${q.any.add(o.x)}`", "r += `${q.cs[0].add(o.x)}`",
				                     "r += `${q.xs.contains(o.x)}`", "q.xs.push(o.x)", "r += `${q.m.get(o.s, o.x)}`", "r += `${q.t.find(o.s)}`",
				                     "r += `${q.t.substr(o.x)}`", "r += `${q.c.add(o.x / o.z)}`", "r += `${q.c.val(o.v)}`", "q.vs.push(o.v)"}) {
					const std::string source = filled(filled(program, "@Q", q), "@C", c);
					const std::string plain = filled(source, "@G", ""), got = filled(source, "@G", "int _get_x() { log += \"g\"; if (armed) { armed = false; hit(); } return 2; }");
					agree(plain);
					agree(got);
					const size_t own = std::string(c).find("(o.s, ") != std::string::npos ? 1 : 0;   // a text argument is copied ahead of the next one
					check_eq(own, words(plain, "via", "CAPTURE_ARG "), std::string(q) + ", " + c + ": nothing taken ahead of a plain field");
				}
			}
			// the class gains the getter once its callers have run
			agree_over({filled(filled(filled(program, "@Q", "Q&"), "@C", "r += `${q.c.add(o.x)}`"), "@G", ""),
			            "again(\"class R : P { int _get_x() { log += \\\"g\\\"; if (armed) { armed = false; hit(); } return 2; } }\"); all();"});
		});

		// `f(o.x)`: the call finds its callee itself, as ahead of a local, and an argument that raises still leaves the callee's own error ahead of its
		test("a_callee_ahead_of_a_plain_field_is_found_at_the_call", [this]() {
			const std::string program = R"(
				class P { int x = 1; int z = 0; shared_ptr<P> next = null; }
				class R : P { @G }
				var over = null; var held = null;
				int plain(int a) { for (int i = 0; i < 1; ++i) { a += 1; } return a; }
				int handed(shared_ptr<P>& p, int a, shared_ptr<P> q) { for (int i = 0; i < 1; ++i) { a += q ? q.x : 10; } if (a > 5) { p = q; } return a; }
				string called(shared_ptr<P> o) { string r = ""; for (int i = 0; i < 2; ++i) { r += `${plain(o.x)} ${plain(o.x + o.next.x)} ${handed(o.next, o.x, o)}; `; } return r; }
				string answered(shared_ptr<P> o) { string r = ""; var local = over; for (int i = 0; i < 2; ++i) { r += `${@C(o.x)} ${@C(o.x / o.z)}; `; } return r; }
				string run(shared_ptr<P> o, var callee) {
					over = callee; held = callee; string r = "";
					if (o) { o.next = make_shared<P>(); }
					try { r += called(o); } catch (e) { r += `${e}; `; }
					try { r += answered(o); } catch (e) { r += `${e}; `; }
					return r + "\n";
				}
				string all() {
					string r = "";
					for (int k = 0; k < 9; ++k) { shared_ptr<P> o = k % 3 == 0 ? make_shared<P>() : k % 3 == 1 ? make_shared<R>() : null; if (o && k > 5) { o.z = 1; } r += k < 3 ? run(o, null) : run(o, plain); }
					return r + run(null, 5) + run(make_shared<P>(), 5);
				}
				all() + all();
			)";
			for (const char* callee : {"over", "held", "local"}) {
				for (const char* getter : {"", "int _get_x() { over = null; held = null; return 2; }"}) {
					const std::string source = filled(filled(program, "@C", callee), "@G", getter);
					agree(source);
					check_true((words(source, "called", "\tPROBE_CALLEE ") == 0) == !*getter, std::string(callee) + getter + ": a probe where the argument runs code, and only there");
				}
			}
		});

		// `c.add(o.x)` on a variable of the frame: the call reads it and finds its method once the arguments ran, as ahead of a local, and an argument that raises
		// still leaves the receiver's own error (a null, a value without the method) ahead of its
		test("a_method_of_a_local_is_found_at_the_call_where_no_argument_runs_code", [this]() {
			const std::string program = R"(
				string gone = "";
				class P { int x = 1; int z = 0; }
				class R : P { @G }
				class C { int n = 0; int add(int a) { n += a; return n; } int slow(int a, int b) { for (int i = 0; i < 1; ++i) { n += a * b; } return n; } ~C() { gone += `~${n}`; } }
				class D : C { int add(int a) override { n += 100 * a; return n; } }
				class E { int add = 5; int slow = 6; }
				var other = null;
				string via(@T c, shared_ptr<P> o, int k) {
					string r = "";
					for (int i = 0; i < 2; ++i) { r += `${c.add(o.x)} ${c.add(k + i)} ${c.add(k / o.z)} ${c.slow(o.x + k, c.add(1) + o.x)} ${c.slow(o.x, k * i)}; `; }
					return r + `${c.use_count()}`;
				}
				string run(@T c, shared_ptr<P> o) { gone = ""; string r = ""; other = c; if (o) { o.z = 1; } try { r = via(c, o, 3); } catch (e) { r = `${e}`; } if (o) { o.z = 0; } try { r += via(c, o, 3); } catch (e) { r += `; ${e}`; } other = null; return r + gone + "\n"; }
				string all() {
					string r = "";
					for (int k = 0; k < 9; ++k) { shared_ptr<P> o = k % 3 == 0 ? make_shared<P>() : k % 3 == 1 ? make_shared<R>() : null; r += run(k < 3 ? make_shared<C>() : k < 6 ? make_shared<D>() : null, o); }
					return r@M;
				}
				all() + all();
			)";
			for (const auto& [type, more] : {std::pair{"shared_ptr<C>", ""}, {"var", " + run(5, null) + run(make_shared<E>(), null) + run(\"text\", make_shared<P>()) + run([1], null)"}}) {
				for (const char* getter : {"", "int _get_x() { other = null; return 2; }"}) {
					const std::string source = filled(filled(filled(program, "@T", type), "@M", more), "@G", getter);
					agree(source);
					check_eq(size_t{*getter ? 3u : 1u}, words(source, "via", "PROBE_CALLEE "), std::string(type) + getter + ": a probe where an argument runs code, and only there");
				}
			}
			// a receiver with no such method, in the frame that catches it, in one that does not, and one more argument in
			agree(R"(
				string own(var c, int z) { string r = ""; for (int i = 0; i < 2; ++i) { try { c.add(1 / z); } catch (e) { r += `${e}; `; } try { c.add(i, 2 + i % z); } catch (e) { r += `${e}; `; } } return r; }
				int left(var c, int z) { int s = 0; for (int i = 0; i < 2; ++i) { s += c.add(1 / z); } return s; }
				string run(var c) { string r = own(c, 0) + own(c, 1); for (int z = 0; z < 2; ++z) { try { r += `${left(c, z)}`; } catch (e) { r += `${e}; `; } } return r + "\n"; }
				string all() { return run([1, 2]) + run("text") + run(utf8_string("text")) + run({"a": 1}) + run(5) + run(null); }
				all() + all();
			)");
			// a bare name whose field has a getter
			agree(R"(
				string log = "";
				class C { int n = 0; int add(int a) { for (int i = 0; i < 1; ++i) { n += a; } return n; } }
				class H { int own = 4; int got = 1; int _get_got() { log += "g"; return 3; }
					string via(shared_ptr<C> c, var v) { string r = ""; for (int i = 0; i < 2; ++i) { r += `${c.add(got)} ${c.add(own)} ${v.add(got + own)}; `; } return r; } }
				string run(shared_ptr<H> h, shared_ptr<C> c, var v) { log = ""; string r = ""; for (int i = 0; i < 2; ++i) { try { r += h.via(c, v); } catch (e) { r += `${e} `; } } return r + log + "\n"; }
				string all(shared_ptr<H> h) { return run(h, make_shared<C>(), make_shared<C>()) + run(h, null, make_shared<C>()) + run(h, make_shared<C>(), null) + run(h, make_shared<C>(), 5); }
				all(make_shared<H>()) + all(make_shared<H>());
			)");
		});

		// both fail: the receiver has no such method and the argument raises. The method is asked first, also where nothing catches it
		test("a_missing_method_is_told_ahead_of_the_argument_that_raises", [this]() {
			for (const char* argument : {"o.x", "o.x + k", "k % z", "xs[k + 5]", "mp[\"no\"]", "big * k", "o.xs[4]"}) {
				for (const char* call : {"c.add(@A)", "c.add(k, @A)"}) {
					const std::string source = filled(R"(
						class P { int x = 1; array<int> xs = [1]; } class Q { int add(int a, int b = 0) { for (int i = 0; i < 1; ++i) { a += b; } return a; } } int z = 0; int big = 9000000000000000000;
						string caught(var c, shared_ptr<P> o, int k, array<int> xs, map<string, int> mp) { string r = ""; for (int i = 0; i < 2; ++i) { try { r += `${@C} `; } catch (e) { r += `[${e}] `; } } return r; }
						string passed(var c, shared_ptr<P> o, int k, array<int> xs, map<string, int> mp) { return `${@C}`; }
						string each(shared_ptr<P> o) {
							string r = "";
							for (var c : [[1], 5, "s", null, {"a": 1}, make_shared<P>(), make_shared<Q>()]) { r += caught(c, o, 3, [1], {"a": 1}); try { r += passed(c, o, 3, [1], {"a": 1}); } catch (e) { r += `up ${e}\n`; } }
							return r;
						}
					)", "@C", filled(call, "@A", argument));
					agree_over({source + "each(null) + each(make_shared<P>());", "passed([1], null, 3, [1], {});", "passed(make_shared<P>(), null, 3, [1], {});", "each(null);"});
				}
			}
		});

		test("null_and_live_handles_take_turns", [this]() {
			agree(R"(
				class N { int v = 1; }
				int read(const shared_ptr<N>& h) { int s = 0; for (int i = 0; i < 1; ++i) { s += h ? h.v : 100; } return s; }
				int mixed(int& a, float& f, const string& t, int by) { for (int i = 0; i < 1; ++i) { a += by; f += 0.5; } return a + t.size(); }
				int count(const shared_ptr<N>& h) { int s = 0; for (int i = 0; i < 1; ++i) { s = h.use_count(); } return s; }
				string run() {
					int s = 0; shared_ptr<N> live = make_shared<N>(); int a = 0; float f = 0.0; string t = "ab";
					for (int i = 0; i < 700; ++i) {
						shared_ptr<N> h = i % 2 == 0 ? live : null;
						s += read(h) + mixed(a, f, t, 1) + mixed(a, f, "lit", i % 3);
						if (h) { s += count(h) * 1000; }
					}
					return `${s} ${a} ${f} ${live.use_count()}`;
				}
				run();
			)", "1718617 1399 700.0 1");
		});

		test("a_reference_in_a_worker_and_past_a_throw", [this]() {
			agree(R"(
				void add(int& r, int v) { for (int i = 0; i < 1; ++i) { r += v; } }
				void both(int& a, int& b) { add(a, 1); add(b, a); for (int i = 0; i < 1; ++i) { a += b; } }
				int one(int i) { int own = i; int other = 1; for (int k = 0; k < 5; ++k) { add(own, k); both(own, other); add(own, other); } return own * 3 + other; }
				int thrower(int& n, int at) { for (int i = 0; i < 1; ++i) { n += 1; } if (n % at == 0) { throw `at ${n}`; } return n; }
				string caught(int at) { int n = 0; string out = ""; for (int i = 0; i < 6; ++i) { try { out += `${thrower(n, at)} `; } catch (e) { out += `[${e}] `; } } return out + `${n}`; }
				string run() {
					int seq = one(3) + one(4);
					array<int> out; out.resize(200); for (int i = 0; i < 200; ++i) { out[i] = i; }
					parallel_for (auto& x : out) { x = one(x); }
					int sum = 0; for (int x : out) { sum += x % 1000; }
					return `${seq} ${sum} ${one(7) == out[7]} ${caught(3)} ${caught(1)} ${one(7)}`;
				}
				run();
			)");
		});

		test("frames_of_every_kind_take_turns_on_one_record", [this]() {
			agree(R"(
				int G = 5;
				int helper(int a) { int s = a; for (int i = 0; i < 1; ++i) { s += G; } return s; }
				class S {
					int v = 2; int G2 = 1;
					int reads(int a) { int s = G + v + a; for (int i = 0; i < 1; ++i) { s += G + G2; } return s; }
					int calls(int a) { int s = helper(a) + reads(a); for (int i = 0; i < 1; ++i) { s += helper(s); } return s; }
					int caught(int a) { int s = 0; try { for (int x : [1, 2, 3]) { s += x; if (a == 2) { throw "t"; } } } catch (e) { s += 100; } return s; }
				}
				int tries(int a) { int s = 0; try { for (int x : [1, 2, 3]) { s += x; if (a == 2) { throw "t"; } } } catch (e) { s += 100; } return s; }
				int leaves(int a) { for (int x : [4, 5, 6]) { if (x == a + 4) { return x; } } return 0; }
				float widens(int a) { int s = a; for (int i = 0; i < 1; ++i) { s += 1; } return s; }
				int boxes(int a) { int own = a; auto f = [&own]() { own += 1; return own; }; for (int i = 0; i < 2; ++i) { f(); } return own; }
				function<int(int)> adder(int by) { int held = by; return [held](int x) -> int { int s = x; for (int i = 0; i < 1; ++i) { s += held; } return s; }; }
				var any(int a) { for (int i = 0; i < 1; ++i) { if (a == 1) { return "one"; } } if (a == 2) { return 2.5; } return a; }
				string run() {
					string out = ""; S s = S(); auto add = adder(10);
					for (int i = 0; i < 4; ++i) {
						out += `${helper(i)} ${s.reads(i)} ${tries(i)} ${helper(i)} ${s.caught(i)} ${s.calls(i)} ${leaves(i)} ${helper(i)} ${widens(i)} ${boxes(i)} `;
						out += `${helper(i)} ${add(i)} ${s.reads(i)} ${any(i)} ${s.calls(i)} ${boxes(i)} ${s.reads(i)} ${tries(i)} ${add(i)} ${helper(i)};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_callee_returns_to_a_caller_whose_local_was_boxed_under_it", [this]() {
			agree(R"(
				function<int()> kept = null;
				int box(int& r, bool now) { if (now) { kept = [&r]() { r += 1; return r; }; } for (int k = 0; k < 1; ++k) { r += 1; } return r; }
				int through(int& r, bool now) { int got = 0; for (int k = 0; k < 1; ++k) { got = box(r, now); } return got + r; }
				void quietly(int& r, bool now) { for (int k = 0; k < 1; ++k) { box(r, now); } }
				class M {
					int n = 1;
					int deep(int& r, bool now) { int got = 0; for (int k = 0; k < 1; ++k) { got = through(r, now) + n; } return got; }
					int lower(int& r, int depth) { r += 1; if (depth == 0) { quietly(r, n == 2); return r; } int below = lower(r, depth - 1); n = 1; return below + r; }
					string text(string& s, bool now) { for (int k = 0; k < 1; ++k) { s += "x"; } if (now) { kept = [&s]() { return s.size(); }; } return s; }
				}
				shared_ptr<M> handed(shared_ptr<M>& h, bool now) { for (int k = 0; k < 1; ++k) { h.n += 1; } if (now) { kept = [&h]() { return h.n; }; } return h; }
				int own(int a, bool now) { int local = a; int got = 0; for (int k = 0; k < 2; ++k) { got += through(local, now && k == 1); local += 1; } return got * 100 + local; }
				int climb(int& r, int depth, int at) { int mine = depth; for (int k = 0; k < 1; ++k) { r += 1; } if (depth == at) { quietly(r, true); } if (depth == 0) { return r; } int below = climb(mine, depth - 1, at); return below * 3 + mine + r; }
				void any(var& v, int i) { for (int k = 0; k < 1; ++k) { if (i == 0) { v = 7; } else if (i == 1) { v = 1.5; } else if (i == 2) { v = "t"; } else { v = make_shared<M>(); } } }
				int kinds(int from) { int s = 0; var v = from; for (int i = 0; i < 9; ++i) { any(v, (i + from) % 4); if (v == 7) { s += i; } s = s * 2 + 1; } return s; }
				string run() {
					string out = ""; M m = M();
					for (int t = 0; t < 4; ++t) {
						int a = 1; int s = 0;
						for (int i = 0; i < 4; ++i) { s = s * 7 + through(a, i == t); a += 1; }
						out += `${s} ${a} `; out += `${kept()} `; out += `${a} `;
						int b = 1; for (int i = 0; i < 4; ++i) { quietly(b, i == t); s += m.deep(b, i == 3 - t); }
						out += `${s} ${b} `;
						int c = 1; for (int i = 0; i < 3; ++i) { m.n = i == t ? 2 : 1; s += m.lower(c, i + 1); }
						out += `${s} ${c} `;
						string text = ""; for (int i = 0; i < 3; ++i) { out += m.text(text, i == t); text += "y"; }
						out += ` ${text} ${kept()} `;
						shared_ptr<M> h = make_shared<M>(); for (int i = 0; i < 3; ++i) { shared_ptr<M> same = handed(h, i == t); out += `${same.n}${h.use_count()} `; }
						out += `${own(t, t % 2 == 0)} ${own(t, true)} `;
						int d = 0; out += `${climb(d, 4, t)} ${climb(d, 4, 9)} ${d} ${kinds(t)};`;
					}
					return out;
				}
				run();
			)");
		});

		// A local boxed on demand sends its frame out of the registers, and it comes back where only the frame holds the cell. A PLACE_ARG in a loop
		// after the call tells: only a bind made in registers writes one
		test("a_frame_comes_back_to_its_registers_once_a_call_has_boxed_its_local", [this]() {
			const std::string source = k_takers + R"(
				int constructed(int n) { P p = P(); Q q = Q(p); int s = q.v; for (int i = 0; i < n; ++i) { bump(s, i); } return s + p.v; }
				int shared(int n) { P p = P(); auto q = make_shared<Q>(p); int s = q.v; for (int i = 0; i < n; ++i) { bump(s, i); } return s + p.v; }
				int derived(int n) { P p = P(); D d = D(p); int s = d.b; for (int i = 0; i < n; ++i) { bump(s, i); } return s + p.v; }
				int left_out(int n) { P p = P(); int s = some(p); for (int i = 0; i < n; ++i) { bump(s, i); } return s + p.v; }
				int handed_on(int n) { M m = M(); int j = 4; int s = m.outer(j); for (int i = 0; i < n; ++i) { bump(s, i); bump(j, 1); } return s * 100 + j; }
				int inside(int n) { P p = P(); int s = 1; for (int i = 0; i < n; ++i) { p.v = i; s = s * 3 + (two(i) - Q(p).v * two(s % 5)) + s % 7; bump(s, i); s %= 100003; } return s; }
				int every_pass(int n) { P p = P(); int s = 0; for (int i = 0; i < n; ++i) { p.v = i % 5; Q q = Q(p); bump(s, q.v); s = s + some(p) + two(i % 3); } return s + p.v; }
				string many(int n) { P p = P(); string s = "a"; float x = 0.5; bool on = false; var v = 1; array<int> xs = [1]; string o = ""; for (int i = 0; i < n; ++i) { Many m = Many(p, s, x, on, v, xs); o = `${o.size() % 7}${m.all};`; bump(p.v, 1); s = `b${i}`; x = x + 0.25; on = !on; if (i % 2 == 0) { v = s; } else { v = x; } xs.push(i); if (xs.size() > 4) { xs.clear(); } } return `${o}${p.v}${s}${x}${on}${v}${xs.size()}`; }
				int again(int n, int acc, const P& p) { Q q = Q(p); if (n == 0) { return acc + q.v; } int j = acc; bump(j, n); return again(n - 1, j % 1000, p); }
				string run(int n) { P p = P(); return `${constructed(n)} ${shared(n)} ${derived(n)} ${left_out(n)} ${handed_on(n)} ${inside(n)} ${every_pass(n)} ${many(n)} ${again(n % 40, 0, p)}`; }
			)";
			agree(source + "run(3);", "9 9 12 12 1308 39 17 25b11.0false1.03;6b21.25trueb24 9");
			agree(source + "run(1500);", "1124256 1124256 1124259 1124259 112427505 75549 12004 61502b1498375.25trueb14980;1503b1499375.5false375.51 213");
			for (const char* function : {"constructed", "shared", "derived", "left_out", "inside"}) { check_true(placed_words(source + "run(3);", function) >= 1, function); }
			check_true(placed_words(source + "run(3);", "handed_on") >= 2, "handed_on: both calls in its loop");
		});

		// Such a loop, or a constant one keeps in a register, has its body translated twice: what the first translation learned of the locals stands
		test("a_boxed_local_of_a_body_with_a_loop_that_makes_no_call", [this]() {
			const std::string source = k_takers + R"(
				class Low { int v = 0; Low(int& r, int by) { r = r - by; v = r; } }
				class Cut { float v = 0.0; Cut(float& r, float by) { r = r - by; v = r; } }
				function<int()> kept = null;
				void keep(int& j) { kept = [&j]() { j -= 9; return j; }; }
				void lower(int& r, int by) { r = r - by; }
				int once(int n, int by) { int a = 4; Low q = Low(a, by); int s = 0; for (int g = 3; g < 5; ++g) { if (a < g) { s += 2; } } for (int i = 0; i < n; ++i) { bump(s, i); } return s + a; }
				int constants(int by) { float x = 4.5; Cut c = Cut(x, by); int s = 0; for (int g = 0; g < 9; ++g) { if (x * 0.3 + 0.125 < 1.1) { s += 1; } } return x < 0.7 ? s + 100 : s; }
				int holding(int by) { array<int> xs = [1, 2, 3]; int a = 2; Low q = Low(a, by); int s = 0; for (int i = 0; i < 3; ++i) { if (a < 1) { s += xs[i]; } } return a < 0 ? s + 100 : s; }
				int every_pass(int n, int by) { int s = 0; for (int i = 0; i < n; ++i) { int a = i % 7; float x = 0.5; Low q = Low(a, by); Cut c = Cut(x, by * 0.25); if (a < 0) { s += 1; } for (int g = 3; g < 5; ++g) { if (a < g) { s += 2; } if (x * 0.3 < 0.01) { s += 5; } } s %= 100003; } return s; }
				int another(int n) { int j = 1; keep(j); int s = 0; for (int g = 3; g < 5; ++g) { if (j < g) { s += 1; } } s += kept(); for (int g = 3; g < 5; ++g) { if (j < 0) { s += 10; } } for (int i = 0; i < n; ++i) { bump(j, 1); s += j % 3; } return s * 1000 + j; }
				int in_a_worker(int by) { int a = 4; int b = 90; lower(a, by); lower(b, by); int s = a < 0 ? 1000 : 0; for (int g = 3; g < 5; ++g) { if (a < b) { s += g; } } return s; }
				string run(int n) { array<int> bys = [0, 1, 5, 30]; return `${once(n, 1)} ${once(n, 9)} ${constants(0)} ${constants(4)} ${holding(1)} ${holding(9)} ${every_pass(n, 0)} ${every_pass(n, 3)} ${another(n)} ${parallel_transform(bys, in_a_worker)}`; }
			)";
			agree(source + "run(3);", "8 2 0 109 0 106 12 45 10995 [7, 7, 1007, 1007]");
			agree(source + "run(1500);", "1124255 1124249 0 109 0 106 3004 21216 1500492 [7, 7, 1007, 1007]");
			check_true(placed_words(source + "run(3);", "once") >= 1, "once");
		});

		// A later unit makes the function that proved an auto's kind return null. The auto holds the null, and a frame that left its registers
		// over it stays out of them while the auto is in scope
		test("an_auto_that_took_a_null_is_read_as_one_wherever_its_frame_goes_on", [this]() {
			struct kind { std::string type, value, read, answers; };
			const std::vector<kind> k_kinds = {
				{"int", "1", "x + s", "[Invalid operands for + operator]"}, {"float", "1.5", "x + s", "[Invalid operands for + operator]"}, {"bool", "true", "x ? 1 : 2", "2"},
			};
			const std::string loop = "for (int i = 0; i < n; ++i) { s += 1; } ";
			for (const kind& k : k_kinds) {
				const std::string take = "auto x = g(); ", read = "try { o = `${o.size() % 9}${" + k.read + "}`; } catch (e) { o = `${o.size() % 9}[${e.message}]`; } ";
				const std::vector<std::string> k_bodies = {
					take + loop + "try { boom(); } catch (e) { } " + read,
					take + loop + "s += one(1); " + read,
					loop + take + loop + "s += one(1); " + read,
					loop + "try { boom(); } catch (e) { } " + take + "s += one(1); " + loop + "s += one(1); " + read,
					take + "for (int i = 0; i < n; ++i) { s += one(1); " + read + "} ",
					"for (int j = 0; j < 3; ++j) { " + take + loop + "s += one(1); " + read + "} ",
					"if (n > 0) { " + take + read + "} " + loop + "s += one(1); auto y = one(2); " + loop + "o += `${y + s + one(1)}`; ",
				};
				std::string functions, calls;
				for (size_t b = 0; b < k_bodies.size(); ++b) {
					const std::string at = std::to_string(b);
					functions += "string f" + at + "(int n) { int s = 0; string o = \"\"; " + k_bodies[b] + "return `${o}:${s}`; }\n";
					functions += "coroutine string c" + at + "(int n) { int s = 0; string o = \"\"; yield \"\"; " + k_bodies[b] + "yield `${o}:${s}`; return \"\"; }\n";
					calls += "o += f" + at + "(n) + \" \"; if (true) { auto c = c" + at + "(n); c.next(); o += `${c.next()} `; } ";
				}
				const std::string source = "void boom() { throw 1; } int one(int k) { return k; } " + k.type + " g() { for (int i = 0; i < 1; ++i) { } return " + k.value + "; }\n" + functions +
					"string run(int n) { string o = \"\"; " + calls + "return o; }\nrun(5); run(5);";
				std::string expected;
				for (int way = 0; way <= k_ways; ++way) {   // the last: every loop a chunk of its own at once
					auto eng = engine_for(way < k_ways ? way : 3);
					if (way == k_ways) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::at_once); }
					const std::string where = k.type + ", " + (way < k_ways ? way_name(way) : "loops at once");
					eng->execute(source);
					eng->execute("var g() { return null; }");
					const std::string got = answer(*eng, "run(5) + \"/\" + run(1500) + \"/\" + run(5000);");
					if (way == 0) { expected = got; } else { check_eq(expected, got, where); }
					check_eq("0" + k.answers, got.substr(0, k.answers.size() + 1), where);
				}
			}
		});

		test("a_boxed_local_and_what_is_thrown_through_its_frame_or_waits_in_a_coroutine", [this]() {
			const std::string source = k_takers + R"(
				class T { int v = 0; T(const P& p, int limit) { if (p.v > limit) { throw "big"; } v = p.v; } }
				int thrown(int n) { P p = P(); int s = 0; for (int i = 0; i < n; ++i) { p.v = i; try { T t = T(p, 2); s += t.v; } catch (e) { s += 10; bump(s, i); } bump(s, 1); } return s; }
				int caught(int n) { P p = P(); int s = 0; for (int i = 0; i < n; ++i) { try { T t = T(p, 1); s += t.v; } catch (e) { s += 10; } bump(s, i); } return s; }
				int through(int n) { P p = P(); p.v = n; int s = two(n); T t = T(p, 2); bump(s, t.v); return s; }
				int past(int n) { int s = 0; for (int i = 0; i < n; ++i) { try { s += through(i); } catch (e) { s += 100; } bump(s, 1); } return s; }
				int deep(int n) { int s = 0; for (int i = 0; i < n; ++i) { P p = P(); p.v = i % 5; try { s = s + two(i % 3) * (1 + T(p, 2).v); } catch (e) { s = s - p.v; } bump(s, p.v); } return s; }
				coroutine int steps(int n) { P p = P(); int s = 0; for (int i = 0; i < n; ++i) { p.v = i; Q q = Q(p); bump(s, q.v); yield s + p.v; int& r = same(s); r += 1; yield r; s = s + two(i) * Q(p).v; s %= 1009; } return s; }
				int stepped(int n) { int s = 0; for (int v : steps(n)) { s = (s * 7 + v) % 10007; } return s; }
				string run(int n) { return `${thrown(n)} ${caught(n)} ${past(n)} ${deep(n)} ${stepped(n)}`; }
			)";
			agree(source + "run(5);", "35 60 214 19 1607");
			agree(source + "run(1500);", "1140720 1139250 151209 4500 6090");
			for (const char* function : {"thrown", "caught"}) { check_true(placed_words(source + "run(5);", function) >= 1, function); }
		});

		// held: the cell is another's for the frame's whole life; released: until ahead of the loop, so a poll finds it free; in_turn: now and then
		test("a_frame_stays_out_of_its_registers_while_another_holds_its_locals_cell", [this]() {
			const std::string source = k_takers + R"(
				function<int()> kept = null;
				void keep(int& j) { kept = [&j]() { j += 1; return j; }; }
				int held(int n) { int j = 1; keep(j); int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + kept()) % 1009; bump(j, 1); bump(s, j % 5); } return s * 100000 + j; }
				int released(int n) { int j = 1; keep(j); int s = kept(); kept = null; for (int i = 0; i < n; ++i) { bump(j, 1); bump(s, i % 5); } return s * 10000 + j; }
				int named(int n) { int j = 1; int s = 0; for (int i = 0; i < n; ++i) { { int& r = same(j); r += i % 3; s = (s + r) % 1009; } bump(j, 1); bump(s, 1); } return s * 100000 + j; }
				int in_turn(int n) { int j = 1; int s = 0; for (int i = 0; i < n; ++i) { if (i % 100 == 0) { keep(j); } if (i % 100 == 50) { s += kept(); kept = null; } bump(j, 1); bump(s, j % 7); } return s * 100000 + j; }
				string run(int n) { return `${held(n)} ${released(n)} ${named(n)} ${in_turn(n)}`; }
			)";
			agree(source + "run(3);", "6500007 50005 1300007 900004");
			agree(source + "run(1500);", "7303001 30021502 92103001 1588501516");
			check_true(placed_words(source + "run(1500);", "held") <= 1, "held: keep's own call at most");
			check_true(placed_words(source + "run(3);", "released") <= 1, "released, before a poll");
			check_true(placed_words(source + "run(1500);", "released") >= 2, "released, after one");
		});

		// The operand waits below a call compiled on "takes its argument by value"; then the callee takes a reference and writes the local it names
		test("an_operand_ahead_of_a_call_keeps_its_value_once_the_callee_writes_the_local", [this]() {
			const std::string shapes = R"(
				class B { int m(int a) { return a + 1; } }
				var h = [](int a) { return a + 1; };
				int args(int a, int b, int c) { return a * 10000 + b * 100 + c; }
				int into(int& a, int b, const int& c) { int r = a * 10000 + b * 100 + c; a += 1; return r; }
				string sums(B b) { int x = 1; int s = x + CALL(x) + x + CALL(x) + x; int y = 2; return `${s} ${(x + y) * 100 + (y + CALL(y))} ${x * 100 + CALL(x)}`; }
				string given(B b) { int x = 1; int s = args(x, CALL(x), x); int y = 2; int t = args(y, args(y, CALL(y), 3), y); int z = 3; return `${s} ${t} ${into(z, CALL(z), z)} ${z}`; }
				string text(B b) { int x = 1; return `${x} ${CALL(x)} ${x}`; }
				string stored(B b) { int x = 1; x += CALL(x); int y = 2; int z = 3; array<int> xs = [4, 5, 6, 7]; xs[y % 4] = CALL(y); xs[z % 4] += z + CALL(z); return `${x} ${xs} ${xs[1] * 100 + CALL(z) + z}`; }
				string counted(B b, int n) { int s = 0; for (int i = 0; i < n; ++i) { int x = i % 7; s = (s * 3 + (x + CALL(x)) + x) % 10007; } return `${s}`; }
				string all(B b) { return `${sums(b)} | ${given(b)} | ${text(b)} | ${stored(b)} | ${counted(b, 5)} ${counted(b, 1500)}`; }
			)", others = R"(
				class P { int v = 1; int sum(int a) { return v * 100 + a; } }
				int fr(int a) { return a + 1; }
				class B {
					static int st(int a) { return a + 1; }
					int m(int a) { return a + 1; }
					int two(int a, int b) { return a + b; }
					float half(float a) { return a + 0.5; }
					bool flip(bool a) { return !a; }
					string more(string a) { return a + "."; }
					P same(P a) { return a; }
					B own() { return this; }
					int bare(int x) { return x + m(x) * 10 + x * 1000; }
					int past(int x, int y) { return x + fr(x) * 10 + (y + st(y)) * 100 + x; }
				}
				string field(B b) { P p = P(); p.v = 3; P q = P(); int s = p.v + b.m(p.v); q.v = q.v * 10 + b.m(q.v); return `${s} ${p.v} ${q.v}`; }
				string element(B b) { array<int> xs = [4, 5]; int s = xs[0] + b.m(xs[0]); int i = 1; return `${s} ${xs[i] * 100 + b.m(i) + i} ${xs[0]}`; }
				string receiver(B b) { int x = 1; P p = P(); int s = p.sum(b.m(x)) + x; return `${s} ${b.own().m(x) * 100 + x} ${p.sum(b.same(p).v) + p.v}`; }
				string kinds(B b) { float f = 1.5; bool t = true; string w = "ab"; float s = f * 100 + (f + b.half(f)); int x = 1; int y = 2; return `${s} ${t == b.flip(t)} ${w + b.more(w)} ${f} ${t} ${w} ${y * (y + b.two(y, x)) + x}`; }
				string all(B b) { return `${field(b)} | ${element(b)} | ${receiver(b)} | ${kinds(b)} | ${b.bare(1)} ${b.past(1, 2)}`; }
			)", hides = R"(
				class D : B {
					var m = [](int& a) { a = 50; return 1; };
					var fr = [](int& a) { a = 60; return 2; };
					var st = [](int& a) { a = 70; return 3; };
					var two = [](int& a, int& b) { a = 80; b = 90; return 4; };
					var half = [](float& a) { a = 5.5; return 1.0; };
					var flip = [](bool& a) { a = !a; return true; };
					var more = [](string& a) { a = "zz"; return "!"; };
					var same = [](P& a) { a.v = 9; return a; };
				}
			)";
			const auto calling = [&](const std::string& callee) {
				std::string text = shapes;
				for (size_t at = text.find("CALL("); at != std::string::npos; at = text.find("CALL(", at)) { text.replace(at, 4, callee); }
				return text;
			};
			struct replaced { const char* what; std::string source, change; const char* receiver; std::string before, after; };
			const std::string sums = "7 305 102 | 10201 2050302 30403 4 | 1 2 1 | 3 [4, 5, 3, 14] 507 | 295 9152";
			const std::string written = "103 5203 5001 | 10150 2030350 500150 51 | 1 1 50 | 51 [4, 5, 5, 7] 551 | 6229 2365";
			const std::vector<replaced> cases = {
				{ "a method a field hides", calling("b.m"), "class D : B { var m = [](int& a) { a = 50; return 1; }; }", "D()", sums, written },
				{ "a function value", calling("h"), "h = [](int& a) { a = 50; return 1; };", "B()", sums, written },
				{ "every kind of callee and local", others, hides, "D()", "7 3 12 | 9 503 4 | 103 201 102 | 153.5 false abab. 1.5 true ab 11 | 1021 522",
				  "4 50 11 | 5 551 50 | 151 150 918 | 152.5 true ab! 5.5 false zz 102 | 50011 581" },
			};
			for (const replaced& c : cases) {
				for (int way = 0; way < k_ways; ++way) {
					auto eng = engine_for(way);
					const std::string where = std::string(c.what) + ", " + way_name(way), run = std::string("all(") + c.receiver + ")";
					check_eq(c.before + "/" + c.before, answer(*eng, c.source + "all(B()) + \"/\" + all(B());"), where);
					check_eq(c.after + "/" + c.after, answer(*eng, c.change + run + " + \"/\" + " + run + ";"), where + ", the callee takes a reference");
				}
			}
			// the class arrives under a frame that runs: its registers hold no code that rests on the old callee, while the VM's own form (1) goes on in
			// the chunk it entered with, which reads the local behind the call
			const std::string running = R"(
				class B { int m(int a) { return a + 1; } }
				B fresh() { return B(); }
				string changing(int n) { B b = B(); int s = 0; for (int i = 0; i < n; ++i) { if (i == n / 2) { again("class D : B { var m = [](int& a) { a = 50; return 1; }; } B fresh() { return D(); }"); b = fresh(); } int x = i % 7; s = (s * 3 + (x + b.m(x)) + x) % 10007; } return `${s}`; }
			)";
			for (const int way : { 0, 2, 3, 4 }) {
				check_eq(std::string("276"), answer(*engine_for(way), running + "changing(4);"), way_name(way));
				check_eq(std::string("2148"), answer(*engine_for(way), running + "changing(1500);"), way_name(way));
			}
			// and between two callbacks of one builtin: the later ones read the field through the getter the class puts over it, ahead of the argument
			const std::string called_back = R"(
				string LOG = "";
				class B { array<int> xs; int f() { LOG += "f"; return 1; } }
				array<shared_ptr<B>> all = [make_shared<B>(), make_shared<B>(), make_shared<B>()];
				void step(int i) {
					if (i == 0) { again("class D : B { array<int> kept; array<int>& _get_xs() { LOG += \"g\"; return kept; } } all[1] = make_shared<D>(); all[2] = make_shared<D>();"); }
					shared_ptr<B> h = all[i]; h.xs.push(h.f());
				}
				array<int> at = [0, 1, 2];
			)";
			for (int way = 0; way < k_ways; ++way) { check_eq(std::string("fgfgf"), answer(*engine_for(way), called_back + "at.for_each(step); LOG;"), way_name(way)); }
		});

		test("calls_inside_arguments_and_under_a_host_a_destructor_or_a_coroutine_return", [this]() {
			agree(R"(
				int LOG = 0;
				class D { int id = 0; D(int i) : id(i) { } ~D() { LOG = LOG * 3 + step(id); LOG %= 100003; } }
				int step(int a) { int s = a; for (int i = 0; i < 1; ++i) { s += 1; } return s; }
				int sum(int a, int b) { int s = a; for (int i = 0; i < 1; ++i) { s += b; } return s; }
				int early(int a, int b) { for (int i = 0; i < 3; ++i) { if (i == a) { return sum(b, step(i)); } } return sum(step(a), sum(b, step(step(b)))); }
				int wrong(int a) { for (int i = 0; i < 1; ++i) { a += i; } if (a % 3 == 0) { throw "three"; } return a; }
				int nested(int a) { return sum(step(a), sum(step(step(a)), sum(early(a, step(a)), sum(step(a), sum(sum(a, step(a)), sum(step(a), early(step(a), a))))))); }
				int caught(int a) { int s = 0; try { s = sum(step(a), sum(step(a), wrong(step(a)))); } catch (e) { s = sum(100, step(a)); } return sum(s, step(a)); }
				int outer(int a) { int s = 0; for (int i = 0; i < 2; ++i) { s += sum(step(i), caught(sum(a, step(i)))); } return s; }
				int made(int a) { D d = D(a); shared_ptr<D> h = make_shared<D>(a + 1); return sum(d.id, step(h.id)); }
				coroutine int walk(int from) { for (int i = 0; i < 3; ++i) { yield sum(step(from), nested(i)); from = early(i, from); } }
				class S {
					int v = 1; function<int(int)> pick = [](int x) -> int { return step(x) + 1; };
					int twice(int a) { int s = 0; for (int i = 0; i < 2; ++i) { s += pick(sum(a, plus(i))); } return s; }
					int plus(int a) { for (int i = 0; i < 1; ++i) { v += 1; } return sum(v, step(a)); }
				}
				string run() {
					string out = ""; S s = S(); array<int> xs = [5, 3, 9, 1];
					auto by = [](int a, int b) -> bool { int l = sum(step(a), 1); for (int i = 0; i < 1; ++i) { l += i; } return l < sum(step(b), 1); };
					auto each = [](int x) -> int { int t = nested(x); for (int i = 0; i < 1; ++i) { t += early(i, x); } return t; };
					for (int t = 0; t < 3; ++t) {
						out += `${nested(t)} ${early(t, 4)} ${outer(t)} ${made(t)} ${LOG} ${s.twice(t)} `;
						auto ys = array::map(xs, each); for (int y : ys) { out += `${y} `; }
						ys.sort(by); out += `${ys[0]} ${sum(ys[1], each(ys[2]))} `;
						for (int w : walk(t)) { out += `${w} `; }
						out += ";";
					}
					return out;
				}
				run();
			)");
		});

		test("a_callees_first_instruction_names_itself", [this]() {
			for (int which = 0; which < 10; ++which) {
				agree(R"(
				class P { int v = 1; int into(int b) { int r = v / b; for (int i = 0; i < 1; ++i) { r += i; } return r; } int past(int i) { int r = xs[i]; for (int k = 0; k < 1; ++k) { r += k; } return r; } array<int> xs = [1, 2]; }
				int busy(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { s += i; }

					return s / n;
				}
				int divides(int a, int b) { int r = a / b; for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int adds(int a, int b) { int r = a + b; for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int indexes(const array<int>& xs, int i) { int r = xs[i]; for (int k = 0; k < 1; ++k) { r += k; } return r; }
				int reads(const shared_ptr<P>& p) { int r = p.v; for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int converts(var v) { int r = v; for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int throws(int a) { if (a == 0) { throw "zero"; } for (int i = 0; i < 1; ++i) { a += i; } return a; }
				int shifts(int a, int by) { int r = a << by; for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int within(int a) { int r = divides(1, a); for (int i = 0; i < 1; ++i) { r += i; } return r; }
				int run(int which) {
					int s = 0; P p = P(); shared_ptr<P> h = make_shared<P>(); array<int> xs = [1, 2, 3];
					for (int i = 0; i < 4; ++i) {
						bool last = i == 3;
						s += busy(i + 1);
						if (which == 0) { s += divides(4, last ? 0 : 1); }
						if (which == 1) { s += adds(9223372036854775807, last ? 1 : -1) % 5; }
						if (which == 2) { s += indexes(xs, last ? 7 : 1); }
						if (which == 3) { if (last) { h = null; } s += reads(h); }
						if (which == 4) { if (last) { s += converts("text"); } else { s += converts(1); } }
						if (which == 5) { s += throws(last ? 0 : 1); }
						if (which == 6) { s += shifts(1, last ? 70 : 1); }
						if (which == 7) { s += within(last ? 0 : 1); }
						if (which == 8) { s += p.into(last ? 0 : 1); }
						if (which == 9) { s += p.past(last ? 5 : 1); }
					}
					return s;
				}
				run()" + std::to_string(which) + ");");
			}
		});

		test("references_through_a_deep_recursion", [this]() {
			const std::string source = R"(
				class W { int hits = 0; array<int> seen = []; }
				int down(W& w, int& n, const string& tag, int depth) {
					int own = depth; n += 1; w.hits += 1;
					if (depth == 0) { return n; }
					int below = down(w, own, tag, depth - 1);
					n += below % 7; own += 1;
					return own + down_two(w, n, own);
				}
				int down_two(W& w, int& a, int& b) { for (int i = 0; i < 1; ++i) { a += 1; b += a % 3; w.hits += b % 2; } return a + b; }
				string run() { string out = ""; for (int i = 0; i < 3; ++i) { W w = W(); int n = i; out += `${down(w, n, "t", 700 + i * 90)} ${n} ${w.hits};`; } return out; }
				run();
			)";
			for (int way = 1; way < k_ways; ++way) { check_eq(std::string("1415 3 1032;1606 7 1171;1785 9 1301;"), answer(*engine_for(way), source), way_name(way)); }
		});

		test("a_later_argument_of_another_kind_than_predicted_leaves_the_placed_ones_to_the_general_form", [this]() {
			agree_over({
				R"(class K { int n = 2; } K kept = K();
					void put(string& s, int& c, var n) { for (int i = 0; i < 1; ++i) { s += `${n}`; c += 1; } }
					void outer(string& s, int& c, K k) { for (int i = 0; i < 3; ++i) { put(s, c, k.n); } }
					string run() { string s = ""; int c = 0; outer(s, c, kept); outer(s, c, K()); return `${s} ${c}`; }
					run();)",
				R"(class K { string n = "t"; } run();)",
				R"(class K { float n = 0.5; int m = 1; } run();)",
				R"(void put(string s, int c, var n) { for (int i = 0; i < 1; ++i) { s += `${n}`; c += 1; } } run();)",
				R"(class K { int n = 4; } run();)"});
		});

		test("a_name_of_another_kind_than_predicted_leaves_the_placed_one_to_whatever_the_name_calls_now", [this]() {
			for (const auto& [callee, expected] : std::vector<std::pair<std::string, std::string>>{
				{"void f(int& x, var y) { for (int i = 0; i < 1; ++i) { x += int(y * 4); } }", "2 4 6 16 26 36 36;"},
				{"int last = 0; void f(int x, var y) { for (int i = 0; i < 1; ++i) { x += int(y * 4); } last = x; }", "2 4 6 6 6 6 6;"},
				{"void f(int& x, var y, int z = 7) { for (int i = 0; i < 1; ++i) { x += int(y * 4) + z; } }", "2 4 6 23 40 57 57;"},
				{"void f(int& x, var y) { for (int i = 0; i < 1; ++i) { x += int(y * 4); } kept.push([&]() { x += 100; return x; }); }", "2 4 6 16 26 36 336;436 536 636 "},
				{"void f(int& x, float y) { x += 50; } void f(int& x, string y) { x += y.size(); }", "2 4 6 56 106 156 156;"}}) {
				const std::string source = R"(
					array<function> kept = [];
					int k = 1;
					void f(int& x, var y) { for (int i = 0; i < 1; ++i) { x += int(y * 2); } }
					void reload() { rerun("float k = 2.5; )" + callee + R"("); }
					string go(int& r) { string o = ""; for (int i = 0; i < 6; ++i) { if (i == 3) { reload(); } f(r, k); o += `${r} `; } return o; }
					string run() { int q = 0; string s = go(q); for (auto& h : kept) { h(); } return `${s}${q}`; }
					string late() { string o = ""; for (auto& h : kept) { o += `${h()} `; } return o; }
				)";
				for (int way = 0; way < k_ways; ++way) {   // one unit, as only a run of its own unit gives a variable another type
					auto eng = engine_for(way);
					eng->jaibite_cache(false);
					eng->add_function("rerun", [host = eng.get()](const std::string& text) { host->execute_file_source("kinds.jai", text); });
					eng->execute_file_source("kinds.jai", source);
					check_eq(expected, answer(*eng, "run() + \";\" + late();"), way_name(way));
					check_true(way < 4 || jai::detail::engine_access::cells_counters(*eng).kind_exits > 0, "the frame left at the name with the argument before it placed");
				}
			}
		});

		test("a_later_arguments_host_getter_runs_the_same_call_or_grows_the_stack", [this]() {
			// through and named: the site's first bind of all stands inside the getter its own call waits for
			for (const auto& [mode, expected] : std::vector<std::pair<std::string, std::string>>{
				{"through", "11 12 13 "}, {"named", "12 13 14 "}, {"deep", "4501500 4501500 4501501 4501501 4501502 4501502 "}}) {
				for (int way = mode == "deep" ? 1 : 0; way < k_ways; ++way) {   // the interpreter's own stack bounds a recursion
					gauge box;
					auto eng = engine_for(way);
					jai::dynamic_binder<gauge>(*eng, "Gauge").property("level", [host = eng.get()](gauge& a_gauge) -> script_int {
						return std::exchange(a_gauge.armed, false) ? host->execute("inner();").as_int() : script_int{2};
					}, nullptr).build();
					eng->add_global_ref("box", box);
					eng->add_function("arm", [&box]() { box.armed = true; });
					eng->execute(R"(
						var& level = box.level;
						string mode = "";
						bool arming = false;
						void arm_once() { if (arming) { arming = false; arm(); } }
						void f(int& x, int y) { for (int i = 0; i < 1; ++i) { x += y; } }
						void through(int& r, int& s) { arm_once(); f(r, s); }
						void named(int& r) { arm_once(); f(r, level); }
						int deep(int n) { int own = n; if (n > 0) { f(own, deep(n - 1)); } return own; }
						int inner() {
							if (mode == "named") { int z = 10; named(z); return z; }
							if (mode == "through") { int z = 10; int w = 1; through(z, w); return z; }
							return deep(3000);
						}
						string run(string how) {
							string o = "";
							mode = how;
							for (int i = 0; i < 3; ++i) {
								if (how != "named") { arming = true; int q = i; through(q, box.level); o += `${q} `; }
								if (how != "through") { arming = true; int q = i; named(q); o += `${q} `; }
							}
							return o;
						}
					)");
					check_eq(expected, answer(*eng, "run(\"" + mode + "\");"), mode + ", " + way_name(way));
				}
			}
		});

		// code that reads a field past its getter goes stale once a class that has one is declared: a body that runs then ends in it, and its next entry asks
		test("a_getter_declared_while_a_body_runs_is_asked_from_the_bodys_next_entry", [this]() {
			struct form { const char* what; const char* source; const char* expected; };
			const std::string shop = R"(
				class Shop { array<int> xs; int f() { return 1; } int count() { return xs.size(); } }
				array<shared_ptr<Shop>> all = [make_shared<Shop>(), make_shared<Shop>(), make_shared<Shop>()];
				string o = "";
				string late = `class Late : Shop { int asked = 0; array<int> kept = [7]; array<int>& _get_xs() { asked += 1; o += "getter "; return kept; }
					int f() override { o += "f "; return 2; } int count() override { return asked * 100 + kept.size(); } }
					all[1] = make_shared<Late>(); all[2] = make_shared<Late>();`;
			)";
			const std::string step = "if (i == 0) { again(late); } shared_ptr<Shop> h = all[i]; h.xs.push(h.f()); o += `${h.count()} `;";
			for (const form& row : std::vector<form>{
				{ "a function", "void step(int i) { @ } void go() { for (int i = 0; i < 3; ++i) { step(i); } }", "1 getter f 102 getter f 102 " },
				{ "a function as a callback", "void step(int i) { @ } void go() { [0, 1, 2].for_each(step); }", "1 getter f 102 getter f 102 " },
				{ "a function that calls itself", "void step(int i) { @ if (i < 2) { step(i + 1); } } void go() { step(0); }", "1 getter f 102 getter f 102 " },
				{ "a method", "class M { int n = 0; void step(int i) { n += 1; @ } } void go() { M m; for (int i = 0; i < 3; ++i) { m.step(i); } }", "1 getter f 102 getter f 102 " },
				{ "a lambda without captures", "void go() { auto step = [](int i) { @ }; for (int i = 0; i < 3; ++i) { step(i); } }", "1 getter f 102 getter f 102 " },
				{ "a lambda without captures as a callback", "void go() { [0, 1, 2].for_each([](int i) { @ }); }", "1 getter f 102 getter f 102 " },
				{ "a lambda over references", "void go() { int n = 0; auto step = [&](int i) { n += 1; @ }; for (int i = 0; i < 3; ++i) { step(i); } o += `${n}`; }", "1 getter f 102 getter f 102 3" },
				{ "a lambda over references as a callback", "void go() { int n = 0; [0, 1, 2].for_each([&](int i) { n += 1; @ }); o += `${n}`; }", "1 getter f 102 getter f 102 3" },
				{ "a lambda over copies", "void go() { int n = 4; auto step = [=](int i) { @ o += `${n}`; }; for (int i = 0; i < 3; ++i) { step(i); } }", "1 4getter f 102 4getter f 102 4" },
				{ "a lambda over references that calls itself", "void go() { int n = 0; function<void(int)> step; step = [&](int i) { n += 1; @ if (i < 2) { step(i + 1); } }; step(0); o += `${n}`; }", "1 getter f 102 getter f 102 3" },
				{ "a lambda made anew each turn", "void go() { int n = 0; for (int i = 0; i < 3; ++i) { auto step = [&]() { n += 1; @ }; step(); } o += `${n}`; }", "1 getter f 102 getter f 102 3" },
				{ "a lambda made before the class and kept", "array<function<void(int)>> kept; void make(int n) { kept.push([n](int i) { @ o += `${n}`; }); } void go() { make(5); make(6); kept[0](0); kept[1](1); kept[0](2); }", "1 5getter f 102 6getter f 102 5" },
				{ "a lambda over the instance", "class M { private: int n = 0; public: function<void(int)> give() { return [this](int i) { this.n += 1; @ o += `${this.n}`; }; } } void go() { M m; auto step = m.give(); for (int i = 0; i < 3; ++i) { step(i); } }", "1 1getter f 102 2getter f 102 3" },
				{ "a lambda that keeps a static", "void go() { int n = 2; auto step = [&](int i) { static int runs = 0; runs += n; @ o += `${runs}`; }; for (int i = 0; i < 3; ++i) { step(i); } }", "1 2getter f 102 4getter f 102 6" },
				{ "a lambda inside a lambda", "void go() { int n = 0; auto step = [&](int i) { auto inner = [&]() { n += 1; @ }; inner(); }; for (int i = 0; i < 3; ++i) { step(i); } o += `${n}`; }", "1 getter f 102 getter f 102 3" },
			}) {
				std::string source = row.source;
				source.replace(source.find('@'), 1, step);
				agree(shop + source + "\ngo();\no;", row.expected);
			}
		});

		test("a_later_arguments_host_getter_ends_the_element_or_the_object_an_earlier_one_names", [this]() {
			std::string expected;
			for (int way = 0; way < k_ways; ++way) {
				gauge box;
				auto eng = engine_for(way);
				jai::dynamic_binder<gauge>(*eng, "Gauge").property("level", [host = eng.get()](gauge& a_gauge) -> script_int {
					return std::exchange(a_gauge.armed, false) ? host->execute("inner();").as_int() : script_int{2};
				}, nullptr).build();
				eng->add_global_ref("box", box);
				eng->add_function("arm", [&box]() { box.armed = true; });
				const std::string got = answer(*eng, R"(
					var& level = box.level;
					string o = "";
					class U { int v = 0; U(int x) { v = x; } ~U() { o += `~${v} `; } }
					array<shared_ptr<U>> pool;
					int how = 0;
					int inner() { if (how == 0) { pool.clear(); } else if (how == 1) { pool[0] = make_shared<U>(9); } else { pool.insert(0, make_shared<U>(8)); } o += "ran "; return 5; }
					class A {
						int object(const U& u, int y) { o += "in "; return u.v + y; }
						int handle(const shared_ptr<U>& u, int y) { o += "in "; return u.v + y; }
						int object_on(const U& u) { return object(u, level); }
						int handle_on(const shared_ptr<U>& u) { return handle(u, level); }
					}
					void each(A& a, int form) {
						for (auto& u : pool) {
							if (form == 0) { o += `${a.object(u, level)} `; } else if (form == 1) { o += `${a.handle(u, level)} `; } else if (form == 2) { o += `${a.object_on(u)} `; } else { o += `${a.handle_on(u)} `; }
							break;
						}
					}
					string run() {
						A a;
						for (int form = 0; form < 4; ++form) {
							for (int i = 0; i < 12; ++i) {
								pool = [make_shared<U>(i), make_shared<U>(i + 20)];
								how = i % 3;
								if (i > 5) { arm(); }
								try { each(a, form); } catch (e) { o += string(e) + " "; }
							}
						}
						pool.clear();
						return o;
					}
					run();
				)");
				if (way == 0) { expected = got; }
				check_eq(expected, got, way_name(way));
			}
			check_true(expected.find("ran") != std::string::npos, expected);
		});

		test("what_a_later_argument_ends_is_gone_at_the_call_whether_it_is_made_or_its_function_copied", [this]() {
			const std::string source = R"(
				string o = ""; int how = 0;
				class U { int v = 0; U(int x) { v = x; } ~U() { o += `~${v} `; if (v == 6 && how == 3) { how = 0; others.clear(); } } }
				array<shared_ptr<U>> pool; array<shared_ptr<U>> others; array<int> numbers;
				int later() { int was = how; if (was) { o += "later "; } if (was == 1) { pool.clear(); numbers.clear(); how = 0; } else if (was > 1) { pool[0] = make_shared<U>(9); } if (was == 2) { how = 0; } return 5; }
				int object(const U& u, int y) { o += "in "; return u.v + y; }
				int written(U& u, int y) { o += "in "; u.v += y; return u.v; }
				int any(const auto& u, int y) { o += "in "; return u.v + y; }
				int handle(const shared_ptr<U>& u, int y) { o += "in "; return u.v + y; }
				int number(const int& n, int y) { o += "in "; return n + y; }
				int two(const shared_ptr<U>& a, const U& b, int y) { o += "in "; return a.v * 100 + b.v * 10 + y; }
				class A {
					int object(const U& u, int y) { o += "in "; return u.v + y; }
					int object_on(const U& u) { return object(u, later()); }
				}
				A a;
				int object_on(const U& u) { return object(u, later()); }
				int written_on(U& u) { return written(u, later()); }
				int any_on(const U& u) { return any(u, later()); }
				int any_handle_on(const shared_ptr<U>& u) { return any(u, later()); }
				int handle_on(const shared_ptr<U>& u) { return handle(u, later()); }
				int number_on(const int& n) { return number(n, later()); }
				int two_on(const shared_ptr<U>& x, const U& y) { return two(x, y, later()); }
				int call(int form) {
					switch (form) {
						case 0: return object_on(pool[0]); case 1: return written_on(pool[0]); case 2: return any_on(pool[0]); case 3: return handle_on(pool[0]);
						case 4: return number_on(numbers[0]); case 5: return two_on(pool[0], others[0]); case 6: return a.object_on(pool[0]); default: return any_handle_on(pool[0]);
					}
				}
				string run() {
					string all = "";
					for (int form = 0; form < 8; ++form) {
						for (int change = 1; change < 4; ++change) {
							for (int warm : [0, 1, 3]) {
								how = 0; pool = [make_shared<U>(6), make_shared<U>(26)]; others = [make_shared<U>(40)]; numbers = [1, 2];
								for (int i = 0; i < warm; ++i) { call(form); }
								o = ""; how = change;
								try { o += `${call(form)}`; } catch (e) { o += string(e); }
								all += `${form}.${change}.${warm} ${o}\n`; how = 0;
							}
						}
					}
					pool.clear(); others.clear();
					return all;
				}
				run();
			)";
			std::string expected;
			for (int way = 0; way < k_ways; ++way) {
				const std::string got = answer(*engine_for(way), source);
				if (way == 0) { expected = got; }
				check_eq(expected, got, way_name(way));
			}
			check_true(expected.find("5.3.3 later ~6 ~40 Reference to a destroyed object") != std::string::npos && expected.find("in Reference") == std::string::npos, expected);
		});

		// an element given to a function value is read where a named function's is: by value ahead of the later arguments, by reference it follows the element
		test("an_element_given_to_a_function_value_is_taken_as_a_named_functions_is", [this]() {
			const std::string source = R"(
				string o = ""; int how = 0; int swap = 0;
				class P { int hp = 1; P(int h) { hp = h; } P(const P& q) { hp = q.hp; o += "copy "; } ~P() { o += `~${hp} `; } }
				array<int> v; array<shared_ptr<P>> hs; array<P> ps; array<string> ss; map<string, int> m;
				string ti(int a, int b) { o += "in "; return `${a} ${b}`; }
				string th(shared_ptr<P> a, int b) { o += "in "; return `${a.hp} ${b}`; }
				string tp(P a, int b) { o += "in "; return `${a.hp} ${b}`; }
				string ts(string a, int b) { o += "in "; return `${a} ${b}`; }
				string ri(int& a, int b) { o += "in "; a += b; return `${a} ${b}`; }
				string rp(P& a, int b) { o += "in "; a.hp += b; return `${a.hp} ${b}`; }
				string rh(shared_ptr<P>& a, int b) { o += "in "; return `${a.hp} ${b}`; }
				class C {
					function<string(int, int)> f; function<string(shared_ptr<P>, int)> g; function<string(P, int)> h; function<string(string, int)> s;
					function<string(int&, int)> fr; function<string(P&, int)> hr; function<string(shared_ptr<P>&, int)> gr;
					C() { f = ti; g = th; h = tp; s = ts; fr = ri; hr = rp; gr = rh; }
					int later() {
						o += "later ";
						if (how == 1) { v[0] = 90; hs[0] = make_shared<P>(90); ps[0].hp = 90; ss[0] = "ninety"; m["a"] = 90; }
						if (how == 2) { v.clear(); hs.clear(); ps.clear(); ss.clear(); m.clear(); }
						if (how == 3) { v.insert(0, 7); hs.insert(0, make_shared<P>(7)); ps.insert(0, P(7)); ss.insert(0, "seven"); }
						if (how == 4) { f = (int a, int b) => "other"; g = (shared_ptr<P> a, int b) => "other"; h = (P a, int b) => "other"; s = (string a, int b) => "other"; fr = (int& a, int b) => "other"; hr = (P& a, int b) => "other"; gr = (shared_ptr<P>& a, int b) => "other"; }
						how = 0;
						return 1;
					}
					string run(int form) { switch (form) {
						case 0: return f(v[0], later()); case 1: return g(hs[0], later()); case 2: return h(ps[0], later()); case 3: return s(ss[0], later()); case 4: return f(m["a"], later());
						case 5: return fr(v[0], later()); case 6: return hr(ps[0], later()); default: return gr(hs[0], later());
					} }
				}
				C c = C();
				int later() { return c.later(); }
				string named(int form) { switch (form) {
					case 0: return ti(v[0], later()); case 1: return th(hs[0], later()); case 2: return tp(ps[0], later()); case 3: return ts(ss[0], later()); case 4: return ti(m["a"], later());
					case 5: return ri(v[0], later()); case 6: return rp(ps[0], later()); default: return rh(hs[0], later());
				} }
				string local(int form) {
					auto f = c.f; auto g = c.g; auto h = c.h; auto s = c.s; auto fr = c.fr; auto hr = c.hr; auto gr = c.gr;
					switch (form) {
						case 0: return f(v[0], later()); case 1: return g(hs[0], later()); case 2: return h(ps[0], later()); case 3: return s(ss[0], later()); case 4: return f(m["a"], later());
						case 5: return fr(v[0], later()); case 6: return hr(ps[0], later()); default: return gr(hs[0], later());
					}
				}
				string dotted(int form) { switch (form) {
					case 0: return c.f(v[0], later()); case 1: return c.g(hs[0], later()); case 2: return c.h(ps[0], later()); case 3: return c.s(ss[0], later()); case 4: return c.f(m["a"], later());
					case 5: return c.fr(v[0], later()); case 6: return c.hr(ps[0], later()); default: return c.gr(hs[0], later());
				} }
				string replaced(int form) {
					auto f = c.f; auto fr = c.fr;
					auto other = [&f, &fr]() { if (swap) { swap = 0; f = (int a, int b) => "other"; fr = (int& a, int b) => "other"; } return 1; };
					return form ? fr(v[0], other()) : f(v[0], other());
				}
				string call(int who, int form) { switch (who) { case 0: return named(form); case 1: return local(form); case 2: return c.run(form); default: return dotted(form); } }
				string run() {
					string all = "";
					for (int form = 0; form < 8; ++form) { for (int change = 0; change < 5; ++change) { for (int warm : [0, 3]) { for (int who = 0; who < 4; ++who) {
						c = C(); how = 0; v = [1, 2]; hs = [make_shared<P>(1), make_shared<P>(2)]; ps = [P(1), P(2)]; ss = ["one", "two"]; m = {"a": 1};
						for (int i = 0; i < warm; ++i) { call(who, form); }
						o = ""; how = change; string r = ""; try { r = call(who, form); } catch (e) { r = string(e); }
						all += `${form}.${change}.${warm}.${who} ${o}${r}\n`;
					} } } }
					for (int form = 0; form < 2; ++form) { c = C(); v = [1, 2]; for (int i = 0; i < 4; ++i) { swap = i == 3 ? 1 : 0; all += `replaced ${form} ${replaced(form)}\n`; } }
					return all;
				}
				run();
			)";
			std::string expected;
			for (int way = 0; way < k_ways; ++way) {
				const std::string got = answer(*engine_for(way), source);
				if (way == 0) { expected = got; }
				check_eq(expected, got, way_name(way));
			}
			for (const char* const row : { "0.2.3.1 later ~2 ~1 ~2 ~1 in 1 1", "5.2.3.1 later ~2 ~1 ~2 ~1 Reference to a removed array element", "0.4.3.2 later in 1 1", "0.2.3.3 later ~2 ~1 ~2 ~1 in 1 1", "5.2.3.3 later ~2 ~1 ~2 ~1 Reference to a removed array element", "0.4.3.3 later in 1 1", "replaced 0 1 1" }) {
				check_true(expected.find(row) != std::string::npos, row);
			}
			for (const std::string type : { "int", "string", "shared_ptr<P>" }) {   // ... and the call goes by the function's plan, a field's too, by its bare name and through a local or a program variable
				const std::string held = "function<int(" + type + ", " + type + ")> before", body = " { int s = 0; for (int i = 0; i < 7; ++i) { s += before(d[i], d[i + 1]); } return s; }";
				for (const std::string& sorts : { "int sorted(array<" + type + ">& d, " + held + ")" + body, "class S { " + held + "; int sorted(array<" + type + ">& d)" + body + " } S kept;"
				                                  " int sorted(array<" + type + ">& d, " + held + ") { kept.before = before; return kept.sorted(d); }",
				                                  "class S { " + held + "; } S kept; int sorted(array<" + type + ">& d, " + held + ") { S& at = kept; at.before = before;" + filled(body, "before(", "at.before(").substr(2),
				                                  "class S { " + held + "; } S kept; int sorted(array<" + type + ">& d, " + held + ") { kept.before = before;" + filled(body, "before(", "kept.before(").substr(2) }) {
					auto eng = engine_for(1);
					const std::string got = answer(*eng, "class P { int hp = 1; } " + sorts + " int first(" + type + " a, " + type + " b) { int r = 0; for (int i = 0; i < 1; ++i) { r += 1; } return r; } array<" + type + "> d; d.resize(8); int total = 0; for (int k = 0; k < 60; ++k) { total += sorted(d, first); } `${total}`");
					check_eq(std::string("420"), got, sorts);
					const auto general = jai::detail::engine_access::cells_counters(*eng).general_named_calls;
					check_true(general < 100, sorts + ", calls made the general way of 420: " + std::to_string(general));
				}
			}
		});

		// An element a method is called on asks its call's site nothing as an argument does: frames of every depth leave their values where a wrong register would look
		test("an_element_a_method_is_called_on_is_no_argument_of_the_call", [this]() {
			agree(R"(
				class P { int v = 1; int get(int d) { return v + d; } P next(int d) { P r; r.v = v + d; return r; } int slow(int d) { int s = 0; for (int i = 0; i < 1; ++i) { s += v + d; } return s; } }
				class Q : P { int slow(int d) override { return 7; } }
				int three(P a, P b, int c) { return a.v + b.v + c; }
				int leaves(int a, array<P>& xs) {
					int s = 0;
					for (int i = 0; i < 3; ++i) {
						P p = xs[i]; auto q = p.next(i);
						s += three(p, q, i) + three(xs[i].next(1), q.next(2), s) + q.get(i * 7) - p.get(s % 5);
						var w = q; w = i * 80; s += w % 7;
					}
					if (a > 0) { s += leaves(a - 1, xs) % 1000; }
					for (int j = 0; j < 4; ++j) { int k = j * 5; float f = k * 0.5; s += k + int(f); }
					return s;
				}
				int run(array<P>& xs, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += xs[i % 3].slow(1); s += xs[(i + 1) % 3].slow(2); } return s; }
				int at(int depth, array<P>& xs, int n) { if (depth == 0) { return run(xs, n); } int r = at(depth - 1, xs, n); return r + 1; }
				array<P> xs = [P(), Q(), P()]; int t = 0;
				for (int k = 0; k < 150; ++k) { t += leaves(k % 50, xs) % 5; t += at(k % 37, xs, 6); }
				`${t}`;
			)");
		});

		// ... and an argument of a call among a function value's arguments by its own callee, a field's function, a method or a name
		test("an_element_given_inside_a_function_values_argument_is_judged_by_its_own_callee", [this]() {
			agree(R"(
				class H { function<int(int&, int&)> f = [](int& a, int& b) { a += 10; b += 100; return a + b; }; int m(int& a, int& b) { a += 1; b += 2; return a + b; } }
				class K { int m(int& a, int& b) { a += 3; b += 4; return a + b; } }
				int named(int& a, int& b) { a += 5; b += 6; return a + b; }
				function<int(int&, int&)> program = [](int& a, int& b) { a += 7; b += 8; return a + b; };
				string run(array<var>& both) {
					array<int> v = [1, 2, 3, 4]; H h; string out = "";
					auto outer = [](int a, int b) { return a * 1000 + b; };
					function<int(int&, int&)> inner = [](int& a, int& b) { a += 20; b += 30; return a + b; };
					for (int i = 0; i < 6; ++i) {
						int j = (i + 1) % 4;
						out += `${outer(h.f(v[i % 4], v[j]), 7)} ${outer(both[i % 2].m(v[i % 4], v[j]), v[0])} ${outer(7, h.f(v[i % 4], v[j]))} `;
						out += `${outer(named(v[i % 4], v[j]), 1)} ${outer(program(v[i % 4], v[j]), v[j])} ${outer(inner(v[i % 4], v[j]), inner(v[j], v[i % 4]))} | `;
					}
					return `${out} ${v}`;
				}
				array<var> both = [H(), K()];
				run(both) + run(both) + run(both);
			)");
		});

		// ... and a field called by its bare name is what the receiver's field holds then, wherever a reload puts it, and stands until its call returns
		test("a_field_called_by_its_bare_name_is_read_as_the_call_names_it", [this]() {
			agree_over({R"(
				int other(int a) { return a + 500; }
				class A {
					int n = 1; function<int(int)> f = [](int a) { return a + 1; }; var g = [](int a) { return a * 2; };
					int bare(int a) { int r = 0; for (int i = 0; i < 3; ++i) { r += f(a) + g(a); } return r; }
					int nested(int a) { return f(f(g(a)) + f(a) * 1000); }
					int tail(int a) { return f(a); }
				}
				class B : A { string more = "b"; } class C : A { array<int> xs = [1, 2]; C() { f = [this](int a) { return a + xs[1]; }; } }
				A program;
				string one(A& on, int i) { try { return `${on.bare(i)} ${on.nested(i)} ${on.tail(i)} `; } catch (e) { return `[${e.message}] `; } }
				string run() {
					string o = ""; A a; B b; C c; array<shared_ptr<A>> all = [make_shared<B>(), make_shared<A>(), make_shared<C>()];
					for (int i = 0; i < 12; ++i) {
						if (i == 5) { a.f = other; b.g = other; } if (i == 7) { a.g = [&i](int a) { return a + i; }; } if (i == 9) { b.f = [&b](int a) { b.f = other; int s = a; for (int k = 0; k < 3; ++k) { s += k; } return s; }; }
						if (i == 10) { a.f = null; c.g = 5; }
						o += one(a, i) + one(b, i) + one(c, i);
						for (auto& on : all) { o += `${on.bare(i)} `; }
						if (i % 2 == 0) { program.f = other; } else { program.f = [](int a) { return a - 1; }; }
						o += `${program.tail(i)}\n`;
					}
					return o;
				}
				run();
			)", R"(class A {
					string first = "x"; var g = [](int a) { return a * 3; }; function<int(int)> f = [](int a) { return a + 7; }; int n = 1;
					int bare(int a) { int r = 0; for (int i = 0; i < 3; ++i) { r += f(a) + g(a); } return r; }
					int nested(int a) { return f(f(g(a)) + f(a) * 1000); }
					int tail(int a) { return f(a); }
				} run();)",
				"class A { int n = 1; var g = other; int f(int a) { return a + 9000; } int bare(int a) { return f(a) + g(a); } int nested(int a) { return f(f(a)); } int tail(int a) { return f(a); } }"
				" string again() { A a; B b; return `${a.bare(1)} ${b.bare(2)} ${b.nested(3)} ${a.tail(4)}`; } again() + again();"});
		});

		// `c.f(swap())` calls the f that c held before swap ran, wherever the function stands; what an object of a class held by value is assigned, its call operator sees
		test("a_function_is_taken_ahead_of_its_arguments_wherever_it_is_held", [this]() {
			std::string expected;
			for (int k = 0; k < 4; ++k) { expected += "200 101 102 103 104 105 106 107 108 109 110 111 112 113 114 115 216 117 118 119 220 121 122 123 124 125 126 127 \n"; }
			agree(R"(
				class F { int k = 1; F(int n) { k = n; } int operator()(int a) { return k * 100 + a; } }
				class C {
					F f = F(1); var g = F(1); shared_ptr<F> h = make_shared<F>(1); function<int(int)> n = [](int a) { return 100 + a; }; function<int(int)> push = [](int a) { return 100 + a; };
					static function<int(int)> s = [](int a) { return 100 + a; };
					int own(int way) { return way == 14 ? this.n(swap(way)) : n(swap(way)); }
				}
				class O { C inner = C(); shared_ptr<C> held = make_shared<C>(); }
				C c; O o; array<C> cs = [C()]; array<shared_ptr<C>> hs = [make_shared<C>()]; var open = C(); shared_ptr<C> h = make_shared<C>();
				array<F> fs = [F(1)]; array<function<int(int)>> ns = [[](int a) { return 100 + a; }]; map<string, var> ms = {"f": F(1), "n": [](int a) { return 100 + a; }}; F gf = F(1); var gv = F(1); shared_ptr<F> gh = make_shared<F>(1);
				function<int(int)>& pick() { return c.n; }
				void fresh() { c = C(); C::s = [](int a) { return 100 + a; }; o = O(); cs = [C()]; hs = [make_shared<C>()]; open = C(); h = make_shared<C>(); fs = [F(1)]; ns = [[](int a) { return 100 + a; }]; ms = {"f": F(1), "n": [](int a) { return 100 + a; }}; gf = F(1); gv = F(1); gh = make_shared<F>(1); }
				int swap(int way) {
					auto two = [](int a) { return 200 + a; };
					c.f = F(2); c.g = F(2); c.h = make_shared<F>(2); c.n = two; C::s = two; c.push = two; o.inner.n = two; o.held.n = two; cs[0].n = two; hs[0].n = two; open.push = two; open.n = two; h.n = two; h.push = two;
					fs[0] = F(2); ns[0] = two; ms["f"] = F(2); ms["n"] = two; gf = F(2); gv = F(2); gh = make_shared<F>(2);
					return way;
				}
				int call(int way) {
					var local = open;
					switch (way) {
						case 0: return c.f(swap(0)); case 1: return c.g(swap(1)); case 2: return c.h(swap(2)); case 3: return c.n(swap(3)); case 4: return C::s(swap(4)); case 5: return c.push(swap(5));
						case 6: return o.inner.n(swap(6)); case 7: return o.held.n(swap(7)); case 8: return cs[0].n(swap(8)); case 9: return hs[0].n(swap(9)); case 10: return open.push(swap(10)); case 11: return open.n(swap(11));
						case 12: return h.n(swap(12)); case 13: return h.push(swap(13)); case 14: return c.own(14); case 15: return c.own(15); case 16: return fs[0](swap(16)); case 17: return ns[0](swap(17));
						case 18: return ms["f"](swap(18)); case 19: return ms["n"](swap(19)); case 20: return gf(swap(20)); case 21: return gv(swap(21)); case 22: return gh(swap(22)); case 23: return pick()(swap(23));
						case 24: return h?.n(swap(24)); case 25: return (c.n)(swap(25)); case 26: return local.push(swap(26)); default: return c.n(c.n(swap(27)) - 100);
					}
				}
				string run() { string all = ""; for (int k = 0; k < 4; ++k) { string line = ""; for (int way = 0; way < 28; ++way) { fresh(); line += `${call(way)} `; } all += line + "\n"; } return all; }
				run();
			)", expected);
		});

		// ... and where the argument replaces the holder as well: the receiver of a method is still what its place holds by then, or the handle read
		test("a_function_is_taken_where_the_argument_replaces_its_holder_too", [this]() {
			const std::string source = R"(
				function<int(int)> of(int n) { return [n](int a) { return n * 100 + a; }; }
				class C { int id = 1; function<int(int)> f; var g; array<function<int(int)>> fs; map<string, var> ms; C(int n) { id = n; f = of(n); g = of(n); fs = [of(n)]; ms["f"] = of(n); } int m(int a) { return id * 1000 + a; } }
				@D make(int n) { return @M(n); }
				@D G = make(1); class S { static @D g = make(1); @D h = make(1); int own(int way) { switch (way) { case 8: return h.f(@F(way)); case 9: return this.h.fs[0](@F(way)); default: return h.m(@F(way)); } } }
				S s;
				void change(@D& at) { at.f = of(3); at.g = of(3); at.fs[0] = of(3); at.ms["f"] = of(3); at = make(2); }
				int both(int way) { change(G); change(S::g); change(s.h); return way; }
				int plain(int way) { return way; }
				int swaps(int way) { G = make(2); return way; }
				int turns(int way) { if (way % 2 == 1) { G.f = of(3); G = make(2); } return way; }
				int fails(int way) { both(way); throw "raised"; }
				int empties(int way) { @E return way; }
				int call(int way) {
					switch (way) {
						case 0: return G.f(@F(way)); case 1: return G.g(@F(way)); case 2: return G.fs[0](@F(way)); case 3: return G.ms["f"](@F(way)); case 4: return G.m(@F(way)); case 5: return G?.f(@F(way)); case 6: return (G.f)(@F(way));
						case 7: return S::g.f(@F(way)); case 8: case 9: case 10: return s.own(way); case 11: return G.f(G.f(@F(way)) - 100); case 12: return S::g.fs[0](@F(way)); case 13: return S::g.m(@F(way)); default: { @D& to = G; return to.f(@F(way)); }
					}
				}
				string run() { string all = ""; for (int k = 0; k < 4; ++k) { for (int way = 0; way < 15; ++way) { G = make(1); S::g = make(1); s = S(); try { all += `${call(way)} `; } catch (e) { all += `[${e}] `; } } all += "\n"; } return all; }
				run();
			)";
			struct holder { std::string type, made, emptied, method_then; };
			for (const holder& held : std::vector<holder>{ {"shared_ptr<C>", "make_shared<C>", "G = null;", "1004"}, {"var", "make_shared<C>", "G = of(4);", "1004"}, {"var", "C", "G = of(4);", "[function has no member 'm']"}, {"C", "C", "G = C(2);", "2004"} }) {
				const bool by_value = held.made == "C";
				for (const std::string callee : { "both", "plain", "swaps", "turns", "fails", "empties" }) {
					const std::string m4 = callee == "empties" ? held.method_then : by_value && (callee == "both" || callee == "swaps") ? "2004" : "1004", others = by_value && callee == "both" ? "20" : "10";
					std::string row = "100 101 102 103 " + m4 + " 105 106 107 108 109 " + others + "10 111 112 " + others + "13 114 \n";
					if (callee == "fails") { row = filled("aaaaaaaaaaaaaaa\n", "a", "[raised] "); }
					agree(filled(filled(filled(filled(source, "@D", held.type), "@M", held.made), "@E", held.emptied), "@F", callee), row + row + row + row);
				}
			}
			agree(R"(
				int one(int a) { return 100 + a; } var v = null;
				int turned(int way) { if (way == 1) { v = one; } else { v = [7, 8]; } return 1; }
				string row(int way) { try { switch (way) { case 0: v = [1, 2]; v.push(turned(1)); return "pushed"; case 1: v = [1, 2]; return `${v[turned(1)]}`; case 2: v = one; return `${v[turned(2)]}`; default: v = one; return `${v(turned(2))}`; } } catch (e) { return string(e); } }
				string run() { string all = ""; for (int k = 0; k < 3; ++k) { for (int way = 0; way < 4; ++way) { all += row(way) + ";"; } } return all; }
				run();
			)", filled("aaa", "a", "function has no member 'push';Subscript can only be used on arrays, maps, or types with [] operator;8;101;"));
		});

		test("the_function_taken_runs_once_its_arguments_ended_what_held_it", [this]() {
			const std::vector<std::string> k_first = {"100 | lose ~1 ~2 ~3 ~4 run ", "201 | lose ~1 ~2 ~3 ~4 run ", "302 | lose ~1 ~2 ~3 ~4 run ", "503 | lose ~1 ~2 ~3 ~4 run ", "604 | lose ~1 ~2 ~3 ~4 run ",
				"405 | lose ~1 ~2 ~3 ~4 run ", "406 | lose ~1 ~2 ~3 ~4 run ", "707 | lose ~1 ~2 ~3 ~4 run ~7 ", "18 18 | lose ~1 ~2 ~3 ~4 ", "29 29 | lose ~1 ~2 ~3 ~4 ", "410 410 | lose ~1 ~2 ~3 run lose run ~4 ",
				"212 | run lose ~1 ~2 ~3 ~4 run ", "[Cannot call 'f': it is null, not a function] | ", "[Cannot call 'f': it is an int, not a function] | ", "5 105 | lose ~1 ~2 ~3 ~4 run "};
			const std::string source = R"(
				string log = "";
				class N { int v = 0; N(int n) { v = n; } ~N() { log += `~${v} `; } }
				class C { N name = N(1); var f; C(int n) { name.v = n; f = [n](int a) { log += "run "; return n * 100 + a; }; } int own(int way) { return f(lose(way)); } int dotted(int way) { return this.f(lose(way)); } }
				class T { function<int(int&, int)> f = [](int& a, int b) { a += b; return a; }; function<int(int)> w = [](int a) { return a; }; }
				array<C> cs; array<shared_ptr<C>> hs; map<string, shared_ptr<C>> ms; map<string, var> fs; shared_ptr<C> h; array<var> list; T t;
				void fresh() { cs = [C(1)]; hs = [make_shared<C>(2)]; ms = {"k": make_shared<C>(3)}; h = make_shared<C>(4); fs = {"f": C(5).f}; list = [C(6).f]; t = T(); log = ""; }
				int lose(int way) {
					log += "lose ";
					if (way >= 20) { throw `lost ${way}`; }
					cs.clear(); hs.clear(); ms.clear(); fs.clear(); list.clear(); h = null; t.f = [](int& a, int b) { return -1; };
					return way;
				}
				shared_ptr<C> make(int n) { return make_shared<C>(n); }
				int negative(int a) { return -a; }
				coroutine int walk() { int got = t.w((yield 1) == null ? 5 : 6); yield got; got = cs[0].f((yield 2) == null ? 5 : 6); yield got; }
				string one(int way) {
					fresh(); string got = "";
					try {
						switch (way % 20) {
							case 0: got = `${cs[0].f(lose(way))}`; break; case 1: got = `${hs[0].f(lose(way))}`; break; case 2: got = `${ms["k"].f(lose(way))}`; break; case 3: got = `${fs["f"](lose(way))}`; break;
							case 4: got = `${list[0](lose(way))}`; break; case 5: got = `${h.f(lose(way))}`; break; case 6: got = `${h?.f(lose(way))}`; break; case 7: got = `${make(7).f(lose(way))}`; break;
							case 8: { int x = 10; got = `${t.f(x, lose(way))} ${x}`; break; } case 9: { array<int> xs = [10, 20]; got = `${t.f(xs[1], lose(way))} ${xs[1]}`; break; }
							case 10: { shared_ptr<C> p = h; got = `${p.own(way)} ${p.dotted(way)}`; break; } case 11: got = `${cs[0].f(cs[0].f(1) + lose(way))}`; break;
							case 12: { h.f = null; got = `${h.f(lose(way))}`; break; } case 13: { h.f = 5; got = `${h.f(lose(way))}`; break; }
							case 14: { auto it = walk(); it.next(); t.w = negative; string o = `${it.next()} `; it.next(); lose(0); o += `${it.next()}`; got = o; break; }
							default: got = "";
						}
					} catch (e) { got = `[${e}]`; }
					return `${way}: ${got} | ${log}\n`;
				}
				string run() { string all = ""; for (int k = 0; k < 3; ++k) { for (int way = 0; way < 35; ++way) { all += one(way); } } return all; }
				run();
			)";
			agree_over({source});
			const std::string got = answer(*engine_for(0), source);
			std::string first;
			for (size_t way = 0; way < k_first.size(); ++way) { first += std::to_string(way) + ": " + k_first[way] + "\n"; }
			check_eq(first, got.substr(0, first.size()));
		});

		// Only the value in front of `?.` is tested: a null function behind it raises as any other null function does, ahead of the arguments
		test("a_null_function_raises_ahead_of_its_arguments_wherever_it_is_held", [this]() {
			const auto null_named = [](const std::string& name) { return "Cannot call '" + name + "': it is null, not a function;"; };
			std::string row;
			for (const char* const name : { "gf", "gv", "f", "g", "f", "f", "g", "f", "lf", "lv", "f", "f", "g", "f", "f", "g" }) { row += null_named(name); }
			row += filled("aaa", "a", "Cannot call null: it is not a function;") + "null;null;null;" + null_named("z") + null_named("z") + "null;arg 8;";
			agree(R"(
				string log = ""; int run(int a) { return 7 + a; }
				class C { function<int(int)> f; var g; function<int()> z; int later() { log += "arg "; f = run; g = run; return 1; } int bf() { return f(later()); } int bg() { return g(later()); } int tf() { return this?.f(later()); } }
				shared_ptr<C> c = make_shared<C>(); C k = C(); shared_ptr<C> none; function<int(int)> gf; var gv = null; array<var> fs = [null]; map<string, var> ms = {"f": null}; array<function<int(int)>> ts;
				int arg() { log += "arg "; c.f = run; c.g = run; k.f = run; gf = run; gv = run; fs[0] = run; ms["f"] = run; ts[0] = run; return 1; }
				void fresh() { c = make_shared<C>(); k = C(); function<int(int)> empty; gf = empty; gv = null; fs[0] = null; ms["f"] = null; ts.clear(); ts.resize(1); log = ""; }
				var call(int way) {
					switch (way) {
						case 0: return gf(arg()); case 1: return gv(arg()); case 2: return c.f(arg()); case 3: return c.g(arg()); case 4: return k.f(arg()); case 5: return C().bf(); case 6: return C().bg(); case 7: return C().tf();
						case 8: { function<int(int)> lf; auto set = [&lf]() { log += "arg "; lf = run; return 1; }; return lf(set()); } case 9: { var lv = null; auto set = [&lv]() { log += "arg "; lv = run; return 1; }; return lv(set()); }
						case 10: return (c.f)(arg()); case 11: return c?.f(arg()); case 12: return c?.g(arg()); case 13: return k?.f(arg()); case 14: return c?.f(1); case 15: return c?.g(1);
						case 16: return fs[0](arg()); case 17: return ms["f"](arg()); case 18: return ts[0](arg());
						case 19: return none?.f(arg()); case 20: return none?.g(1); case 21: return none?.bf(); case 22: return c.z(); case 23: return c?.z(); case 24: return none?.z(); default: c.f = run; return c?.f(arg());
					}
				}
				string one(int way) { fresh(); string got = ""; try { got = `${call(way)}`; } catch (e) { got = string(e); } return `${log}${got};`; }
				string run_all() { string all = ""; for (int pass = 0; pass < 3; ++pass) { for (int way = 0; way < 26; ++way) { all += one(way); } } return all; }
				run_all();
			)", row + row + row);
		});

		test("a_function_a_field_holds_is_called_where_no_argument_runs_code", [this]() {
			std::string expected;
			for (int k = 0; k < 3; ++k) { expected += "3 30 5 2 60;4 30 5 2 60;5 30 5 2 60;6 30 5 2 60;"; }
			agree(R"(
				class P { int hp = 1; P(int n) { hp = n; } }
				class C {
					function<int(int, int)> ints = [](int a, int b) { int s = a; for (int i = 0; i < 1; ++i) { s += b; } return s; }; function<int(P, P)> copies = [](P a, P b) { return a.hp + b.hp; };
					function<int(P&, P&)> parts = [](P& a, const P& b) { a.hp += b.hp; return a.hp; }; var open = [](var a, var b) { return a - b; };
				}
				C g = C(); array<int> xs = [1, 2, 3]; array<P> ps = [P(10), P(20)]; map<string, int> m = {"a": 5};
				string through(C& c, array<int>& v, int i) { return `${c.ints(v[i], v[i + 1])} ${c.copies(ps[0], ps[1])}`; }
				string named(int i) { return `${g.ints(xs[1], xs[i + 1] - 0)} ${g.open(m["a"], 3)}`; }
				string held(shared_ptr<C> h) { array<P> own = [P(20), P(40)]; return `${h.parts(own[0], own[1])}`; }
				string run() { string all = ""; for (int k = 0; k < 12; ++k) { xs = [1 + k % 4, 2, 3]; all += `${through(g, xs, 0)} ${named(1)} ${held(make_shared<C>())};`; } return all; }
				run();
			)", expected);
			agree(R"(
				class B { var fn = null; int n = 1; float one(const float& y) { return y + n; } }
				class A { var num = 4; string closure(B& o) { return `${o.fn(num)}`; } string meth(B& o) { return `${o.one(num)}`; } }
				A a; B b; b.fn = [](const float& y) { return y + 11.0; };
				string run() { string all = ""; for (int i = 0; i < 4; ++i) { all += `${a.closure(b)} ${a.meth(b)};`; if (i == 1) { a.num = 1.25; } } return all; }
				run();
			)", "15.0 5.0;15.0 5.0;12.25 2.25;12.25 2.25;");
		});

		test("a_function_taken_out_of_a_field_stays_the_callee_while_its_class_is_reloaded", [this]() {
			std::vector<std::string> steps = {R"(
				string change = ""; string original = "class Q { int n = 1; function<int(int)> f = [](int k) { return k + 1000; }; var g = [](int k) { return k + 2000; }; }";
				class Q { int n = 1; function<int(int)> f = [](int k) { return k + 1000; }; var g = [](int k) { return k + 2000; }; }
				int step(int way) { if (way == 9) { again(change); } return way; }
				string one(Q& q, int way) { string o = ""; try { o += `${q.f(step(way))} `; } catch (e) { o += `[${e.message}] `; } try { o += `${q.g(step(way))} `; } catch (e) { o += `[${e.message}] `; } return o; }
				string run() { string o = ""; for (array<int> ways : [[9, 1, 7], [1, 2, 3, 9, 1]]) { again(original); Q q; for (int way : ways) { o += one(q, way); } o += "| "; } return o; }
				change = original; run();
			)"};
			for (const char* now : {"int f(int k) { return k + 3000; } int g(int k) { return k + 4000; }", "int other() { return 1; }", "private: function<int(int)> f; var g;", "function _get_f() { return [](int k) { return k + 5000; }; }",
			                        "string first = \"\"; var g = 5; function<int(int)> f = [](int k) { return k + 6000; };"}) {
				steps.push_back("change = R\"(class Q { int n = 1; " + std::string(now) + " })\"; run();");
			}
			agree_over(steps);
			check_eq(std::string("1009 2009 "), answer(*engine_for(1), steps[0]).substr(0, 10));
		});

		test("a_constructor_takes_its_arguments_as_a_method_does", [this]() {
			agree(R"(
				string log = "";
				class P { int v = 3; P(int n) { v = n; } ~P() { log += `~P${v} `; } int get() { return v * 2; } }
				class D : P { D(int n) : P(n) { } }
				class Q { int a = 0; function<int()> f = nullptr; Q(const P& p) { a = p.v; } Q(P& p, int n) { p.v += n; a = p.get(); f = [&p]() { return p.v; }; } ~Q() { log += `~Q${a} `; } }
				class S { int a = 0; S(int& n) { n += 1; a = n; } S(string& s, const string& t) { s += t; a = s.size(); } S(array<int>& xs, int i, int j) { xs[i] += j; xs.push(j); a = xs.size(); } }
				class C { int v = 1; C() { } C(const C& o) { v = o.v + 100; } C(const P& p) { v = p.v; } }
				class B { int b = 0; B(P& p) { p.v += 10; b = p.v; } }
				class E : B { int e = 0; E(P& p, int k) : B(p) { e = p.v + k; if (k > 5) { throw `E${p.v}`; } } }
				class I { int x = 0; int y = 0; I(const P& p, int& n) : x(p.v), y(n) { n = x + y; } }
				class H { int a = 0; H(shared_ptr<P> h) { a = h.v; h.v += 1; } }
				class HR { int a = 0; HR(shared_ptr<P>& h) { a = h.v; h = make_shared<P>(77); } }
				class V { int a = 0; V(P p) { p.v += 1; a = p.v; } }
				class U { int a = 0; U(var& w, auto& z) { a = w; w = "w"; z = z + 1; } }
				class M { P p = P(1); int k = 5; int go() { Q q = Q(p); S s = S(k); Q r = Q(p, 2); return q.a + s.a * 100 + r.a * 10000; } }
				P outer = P(40); int gi = 7;
				string run(int n) {
					string o = "";
					P p = P(n); D d = D(n + 1); int i = n; string s = "ab"; array<int> xs = [1, 2, 3]; array<P> ps = [P(7), P(8)]; shared_ptr<P> h = make_shared<P>(9); var w = 4; array<int> ys = [5, 6]; C c = C(); M m = M();
					{ Q q = Q(p); o += `${q.a} `; Q q2 = Q(d); o += `${q2.a} `; Q q3 = Q(p, 1); o += `${q3.a} ${q3.f()} ${p.v} `; p.v = 50; o += `${q3.f()} `; }
					{ S a = S(i); S b = S(i); o += `${a.a} ${b.a} ${i} `; S e = S(s, "cd"); o += `${e.a} ${s} `; S f = S(xs, 1, 40); o += `${f.a} ${xs} `; S g = S(ys[1]); o += `${g.a} ${ys} `; S t = S(gi); o += `${t.a} ${gi} `; }
					{ C a = C(c); C b = C(p); C e = c; o += `${a.v} ${b.v} ${e.v} `; }
					{ E a = E(p, 1); o += `${a.b} ${a.e} ${p.v} `; try { E z = E(p, 6); o += "none"; } catch (e) { o += `${e} `; } }
					{ I a = I(p, i); o += `${a.x} ${a.y} ${i} `; }
					{ H a = H(h); o += `${a.a} ${h.v} ${h.use_count()} `; HR b = HR(h); o += `${b.a} ${h.v} `; V z = V(p); o += `${z.a} ${p.v} `; U u = U(w, i); o += `${u.a} ${w} ${i} `; }
					{ Q a = Q(ps[1]); Q b = Q(ps[0], 5); o += `${a.a} ${b.a} ${ps[0].v} `; ps.push(P(1)); ps[0].v = 60; o += `${b.f()} `; Q e = Q(outer); o += `${e.a} `; Q t = Q(P(33)); o += `${t.a} `; }
					{ shared_ptr<Q> a = make_shared<Q>(p); shared_ptr<Q> b = make_shared<Q>(p, 3); o += `${a.a} ${b.a} ${b.f()} ${m.go()} ${m.p.v} ${m.k} `; }
					return o;
				}
				string all = ""; for (int k = 0; k < 6; ++k) { all += run(k % 2) + "\n" + log + "\n"; log = ""; } all;
			)");
			agree_over({
				R"(class P { int n = 1; } class Q { int a = 0; Q(P& p) { p.n += 1; a = p.n; } }
					string run() { P p = P(); array<P> ps = [P(), P()]; string s = ""; for (int i = 0; i < 4; ++i) { Q q = Q(p); Q r = Q(ps[i & 1]); shared_ptr<Q> t = new Q(ps[0]); s += `${q.a} ${r.a} ${t.a} ${p.n},`; } return s; }
					run();)",
				R"(class Q { int a = 0; Q(P p) { p.n += 1; a = p.n; } } run();)",
				R"(class Q { int a = 0; Q(const P& p) { a = p.n * 10; } Q(P& p, int k) { p.n = k; } } run();)",
				R"(class P { float n = 1.5; } class Q { float a = 0.0; Q(P& p) { p.n += 1; a = p.n; } } run();)",
				R"(class Q { int a = 0; Q(var p) { p.n += 1; a = int(p.n); } } run();)",
				R"(class Q { float a = 0.0; Q(P& p) { p.n += 1; a = p.n; } } run();)"});
		});

		test("a_construction_whose_parameters_are_references_or_objects_makes_no_general_call", [this]() {
			const std::vector<std::pair<const char*, const char*>> taken = {
				{"const P& p", "p"}, {"P& p", "p"}, {"const P& p", "ps[i & 1]"}, {"P& p", "ps[i & 1]"}, {"shared_ptr<P> p", "h"}, {"const shared_ptr<P>& p", "h"}, {"shared_ptr<P>& p", "h"},
				{"P& p", "h"}, {"const P& p", "h"}, {"P& p", "hs[i & 1]"}, {"const P& p", "hs[i & 1]"}, {"const P& p", "P()"}, {"const P& p", "make_shared<P>()"},
				{"const int& p", "5"}, {"const int& p", "i + k"}, {"const string& p", "s + s"}, {"const string& p", "\"t\""}, {"const int& p", "k"}, {"int& p", "k"}, {"const string& p", "s"}, {"const array<int>& p", "xs"}};
			for (const auto& [parameter, argument] : taken) {
				for (const char* made : {"Q q = Q(", "shared_ptr<Q> q = new Q("}) {
					const std::string source = "class P { int v = 3; } class Q { int a = 0; Q(" + std::string(parameter) + ") { for (int i = 0; i < 1; ++i) { a += 2; } } }"
						" int run() { P p = P(); array<P> ps = [P(), P()]; shared_ptr<P> h = make_shared<P>(); array<shared_ptr<P>> hs = [h, h]; int k = 1; string s = \"s\"; array<int> xs = [1]; int sum = 0;"
						" for (int i = 0; i < 60; ++i) { " + made + argument + "); sum += q.a; } return sum; } `${run()}`;";
					for (const int way : {1, 3, 4}) {
						auto eng = engine_for(way);
						const std::string where = std::string(way_name(way)) + ": " + parameter + " from " + made + argument + ")";
						check_eq(std::string("120"), answer(*eng, source), where);
						const uint64_t lean = jai::detail::engine_access::cells_counters(*eng).lean_constructions;
						check_true(lean >= 50, where + ": " + std::to_string(lean) + " of 60 lean");
					}
				}
			}
		});

		test("a_reference_to_a_base_class_names_the_object_as_one_to_its_own_class_does", [this]() {
			agree(R"(
				string log = "";
				class B { int v = 1; int w = 2; string who() { return `B${v}`; } void up() { v += 1; } }
				class D : B { int d = 5; D(int n) { v = n; } string who() override { return `D${v}.${d}`; } }
				class E : D { E(int n) : D(n) { d = 9; } string who() override { return `E${v}.${d}`; } }
				class Q : B { int q = 7; Q(int n) { v = n; } ~Q() { log += `~${v} `; } string who() override { return `Q${v}.${q}`; } }
				class O { int v = 50; }
				string shown(B& t) { return t.who(); }
				string looked(const B& t, int k) { string s = ""; for (int i = 0; i < k; ++i) { s += t.who(); } return s; }
				void bump(B& t, int by) { for (int i = 0; i < 1; ++i) { t.v += by; t.up(); } }
				function<string()> held(B& t) { return [&t]() { return t.who(); }; }
				class M { int seen = 0; string m(B& t, D& o) { for (int i = 0; i < 1; ++i) { seen += t.v; o.d += 1; } return `${t.who()}${o.who()}`; } }
				string made(array<D>& r, D fresh) {
					string s = "";
					for (int i = 0; i < 7; ++i) { B& t = r[i % r.size()]; s += t.who(); t.v += 1; t.up(); if (i == 3) { r.push(fresh); } const B& c = r[0]; s += `${c.v},`; }
					for (B& t : r) { t.w = t.v; bump(t, 2); s += shown(t) + looked(t, 2); if (r.size() < 6) { r.push(D(80)); } }
					for (const B& t : r) { s += t.who(); }
					for (B& t : r) { B& u = t; for (B& z : r) { if (z.v > u.v) { z.v -= 1; } } s += u.who(); }
					auto f = held(r[1]); r.insert(0, D(33)); s += f(); r.erase(1); s += f();
					return s;
				}
				string boxed(array<Q>& r) {
					string s = "";
					for (int i = 0; i < 7; ++i) { B& t = r[i % r.size()]; s += t.who(); t.v += 1; t.up(); if (i == 3) { r.push(Q(60)); } }
					for (B& t : r) { bump(t, 2); s += shown(t) + looked(t, 2); if (r.size() < 6) { r.push(Q(70)); } }
					for (const B& t : r) { s += t.who(); }
					auto f = held(r[1]); r.insert(0, Q(33)); s += f(); r.erase(1); s += f();
					return s;
				}
				string stores(array<D>& r, array<Q>& p) {
					string s = "";
					for (int k = 0; k < 2; ++k) {
						B& t = r[k]; t = D(40 + k); s += t.who(); try { t = B(); s += "stored"; } catch (e) { s += e.message; } try { t = E(3); } catch (e) { s += e.message; } s += r[k].who();
						B& u = p[k]; u = Q(20 + k); s += u.who(); try { u = B(); s += "stored"; } catch (e) { s += e.message; } s += p[k].who();
					}
					for (B& t : r) { try { t = B(); s += "stored"; } catch (e) { s += "!"; } t = D(4); s += t.who(); }
					for (B& t : p) { try { t = B(); s += "stored"; } catch (e) { s += "!"; } t = Q(5); s += t.who(); }
					return s;
				}
				D gd = D(90);
				string locals(int k) {
					string s = ""; D d = D(k); E e = E(k + 10); Q q = Q(k + 20); D x = E(k + 30); B b = B(); M m = M();
					for (int i = 0; i < 3; ++i) { bump(d, i); bump(e, i); bump(q, i); bump(x, i); bump(b, i); bump(gd, i); s += shown(d) + shown(e) + shown(q) + shown(x) + shown(b) + shown(gd) + m.m(d, x) + m.m(e, d) + looked(q, 2); }
					auto f = held(d); d.v = 0; s += f(); d = D(77); s += f();
					return s;
				}
				string run() {
					string s = ""; array<D> r = [D(1), D(2), D(3)]; array<Q> p = [Q(4), Q(5), Q(6)];
					s += made(r, D(60)) + "|" + boxed(p) + "|" + stores(r, p) + "|" + locals(3);
					for (auto& t : r) { s += shown(t); } for (Q& t : p) { s += shown(t); }
					return s;
				}
				string all = ""; for (int k = 0; k < 5; ++k) { all += run() + "\n" + log + "\n"; log = ""; } all;
			)");
			const std::string classes = R"(
				class B { int v = 1; } class D : B { int d = 5; } class Q : B { int q = 7; ~Q() {} }
				array<D> r = [D(), D(), D()]; array<Q> p = [Q(), Q(), Q()]; int seen = 0;
				int f(B& b) { int s = 0; for (int i = 0; i < 1; ++i) { s += b.v; } return s; }
			)";
			for (const char* at : {"0", "1", "2", "9"}) {   // D and Q lose their base while a B& to one of them is about
				const std::string change = std::string("if (i == ") + at + ") { again(\"class D { int v = 7; int d = 5; } class Q { int v = 8; int q = 7; ~Q() {} }\"); }";
				agree(classes + filled(R"(
					string each() { string s = ""; int i = 0; try { for (B& t : r) { @C ++i; s += `${t.v} `; } } catch (e) { s += e.message; } return s; }
					string each_boxed() { string s = ""; int i = 0; try { for (B& t : p) { @C ++i; s += `${t.v} `; } } catch (e) { s += e.message; } return s; }
					string declared() { string s = ""; try { for (int i = 0; i < 3; ++i) { B& t = r[i]; B& u = p[i]; @C s += `${t.v}${u.v} `; } } catch (e) { s += e.message; } return s; }
					string passed() { string s = ""; D d = D(); try { for (int i = 0; i < 3; ++i) { @C s += `${f(d)}${f(r[i])}${f(p[i])} `; } } catch (e) { s += e.message; } return s; }
					string all = ""; for (int k = 0; k < 3; ++k) { all += each() + each_boxed() + declared() + passed() + "|"; } all;
				)", "@C", change));
			}
			auto eng = engine_for(4);
			eng->add_function("places", [host = eng.get()]() { return static_cast<int64_t>(jai::detail::engine_access::cells_counters(*host).element_places); });
			check_eq(std::string("45 12"), answer(*eng, classes + R"(
				int each() { int s = 0; for (B& t : r) { t.v += 1; s += t.v; seen += places(); } for (B& t : p) { t.v += 1; s += t.v; seen += places(); } return s; }
				int declared() { int s = 0; for (int i = 0; i < 3; ++i) { B& t = r[i]; t.v += 1; s += f(t); seen += places(); } return s; }
				int declared_boxed() { int s = 0; for (int i = 0; i < 3; ++i) { B& t = p[i]; s += t.v; seen += places(); } return s; }
				int local() { D d = D(); return f(d); }
				each(); declared(); declared_boxed(); local(); seen = 0; int s = each() + declared() + declared_boxed(); `${s} ${seen}`;
			)"), "each element is a place");
			const script_value named = eng->execute("f");
			if (const auto* body = body_of(named); body && body->entry_plan.built) { check_true(body->entry_plan.table.place_word[0] != ~uint64_t{0}, "the row keeps the local it placed"); }
		});

		test("a_class_reference_over_a_handle_names_its_object_wherever_the_handle_stands", [this]() {
			agree(R"(
				string log = "";
				class B { int v = 1; int w = 2; int who() { return 1; } }
				class D : B { int d = 5; override int who() { return 2; } }
				class Q : B { int q = 7; string n = ""; ~Q() { log += `~${n} `; } }
				class Hold { shared_ptr<D> h = make_shared<D>(); int read(D& d) { return d.v + d.d; } int own() { return read(h); } }
				int own(D& t) { int s = 0; for (int i = 0; i < 1; ++i) { t.v += 1; s += t.v + t.d; } return s; }
				int base(B& t) { int s = 0; for (int i = 0; i < 1; ++i) { t.v += 1; s += t.v + t.who(); } return s; }
				int read(const B& t) { int s = 0; for (int i = 0; i < 1; ++i) { s += t.v + t.w; } return s; }
				int two(D& a, B& b) { a.v += 1; b.v += 1; return a.v * 100 + b.v; }
				int reseat(D& a, shared_ptr<D>& p) { p = make_shared<D>(); p.v = 50; a.v += 1; return a.v * 100 + p.v; }
				int passed(shared_ptr<D>& p) { int s = 0; for (int i = 0; i < 2; ++i) { s += own(p) + base(p) + read(p); } return s; }
				int counted(D& a, shared_ptr<D> p) { return p.use_count(); }
				int quiet(Q& q) { int s = 0; for (int i = 0; i < 1; ++i) { s += q.q; } return s; }
				array<shared_ptr<Q>> made(string n) { array<shared_ptr<Q>> r = [make_shared<Q>()]; r[0].n = n; return r; }
				class M {
					int t = 0;
					int own(D& t) { int s = 0; for (int i = 0; i < 1; ++i) { t.v += 1; s += t.v + t.d; } return s; }
					int base(B& t) { int s = 0; for (int i = 0; i < 1; ++i) { t.v += 1; s += t.v + t.who(); } return s; }
					int read(const B& t) { int s = 0; for (int i = 0; i < 1; ++i) { s += t.v + t.w; } return s; }
					int quiet(Q& q) { int s = 0; for (int i = 0; i < 1; ++i) { s += q.q; } return s; }
				}
				class C { int s = 0; C(D& a, const B& b) { a.v += 1; s = a.v * 100 + b.v; } }
				string locals(int n) {
					shared_ptr<D> p = make_shared<D>(); int s = 0; M m = M();
					for (int i = 0; i < n; ++i) { s += own(p) + base(p) + read(p) + m.own(p) + m.base(p) + m.read(p) + two(p, p) + C(p, p).s; }
					return `${s} ${p.v} ${p.use_count()}`;
				}
				string elements(int n) {
					array<shared_ptr<D>> r = [make_shared<D>(), make_shared<D>(), make_shared<D>()]; int s = 0; M m = M();
					for (int i = 0; i < n; ++i) { s += own(r[i % 3]) + base(r[i % 3]) + read(r[(i + 1) % 3]) + m.own(r[i % 3]) + m.base(r[i % 3]) + m.read(r[i % 3]) + two(r[0], r[i % 3]) + C(r[i % 3], r[0]).s; }
					return `${s} ${r[0].v} ${r[1].v} ${r[2].v} ${r[0].use_count()}`;
				}
				string places(int n) {
					Hold h = Hold(); map<string, shared_ptr<D>> k = {"a": make_shared<D>()}; int s = 0; M m = M();
					for (int i = 0; i < n; ++i) { s += own(h.h) + base(h.h) + m.own(h.h) + h.own() + own(k["a"]) + base(k["a"]) + m.base(k["a"]) + read(k["a"]); }
					return `${s} ${h.h.v} ${k["a"].v} ${h.h.use_count()} ${k["a"].use_count()}`;
				}
				string handed(int n) {
					shared_ptr<D> p = make_shared<D>(); int s = 0;
					for (int i = 0; i < n; ++i) { s += passed(p); }
					auto seen = [&p]() { return p.v; };
					for (int i = 0; i < n; ++i) { s += own(p) + base(p) + seen(); }
					return `${s} ${p.v}`;
				}
				string reseated(int n) {
					string all = "";
					for (int i = 0; i < n; ++i) {
						shared_ptr<D> p = make_shared<D>(); shared_ptr<D> keep = p;
						if (i % 2 == 1) { keep = make_shared<D>(); }
						try { all += `${reseat(p, p)}/${keep.v} `; } catch (e) { all += `${e.message} `; }
						all += `${counted(p, p)} `;
					}
					return all;
				}
				string nulls(int n) {
					string all = "";
					for (int i = 0; i < n; ++i) {
						shared_ptr<D> p = make_shared<D>(); array<shared_ptr<D>> r = [make_shared<D>()]; M m = M();
						if (i == n - 1) { p = null; r[0] = null; }
						try { all += `${own(p)} `; } catch (e) { all += e.message + " "; }
						try { all += `${m.base(p)} `; } catch (e) { all += e.message + " "; }
						try { all += `${own(r[0])} `; } catch (e) { all += e.message + " "; }
						try { all += `${m.base(r[0])} `; } catch (e) { all += e.message + " "; }
						try { C c = C(p, p); all += `${c.s} `; } catch (e) { all += e.message + " "; }
					}
					return all;
				}
				shared_ptr<D> g = make_shared<D>(); int gs = 0; M gm = M();
				for (int i = 0; i < 4; ++i) { gs += own(g) + base(g) + read(g) + gm.own(g) + gm.base(g) + C(g, g).s; }
				string all = locals(5) + "\n" + elements(7) + "\n" + places(5) + "\n" + handed(5) + "\n" + reseated(4) + "\n" + nulls(4) + "\n" + `${gs} ${g.v} ${g.use_count()}`;
				all;
			)");
			// a handle made for the call, or in an array or a map made for it, is its parameter's until the call ends
			agree(R"(
				string log = "";
				class Q { int q = 7; string n = ""; ~Q() { log += `~${n} `; if (n == "x'") { throw "boom"; } } }
				class B { int quiet(Q& q) { log += "in "; return q.q; } int two(Q& q, Q& r) { log += "in "; return q.q + r.q; } static int fixed(Q& q) { log += "in "; return q.q; } }
				class C { int s = 0; C(Q& q) { log += "in "; s = q.q; } }
				class E : C { E(Q& q) : super(q) { log += "sub "; } }
				int quiet(Q& q) { log += "in "; return q.q; }
				shared_ptr<Q> one(string n) { shared_ptr<Q> r = make_shared<Q>(); r.n = n; return r; }
				array<shared_ptr<Q>> made(string n) { return [one(n), one(n + "'")]; }
				map<string, shared_ptr<Q>> keyed(string n) { return {"a": one(n), "b": one(n + "'")}; }
				void both(string n) {
					B m = B(); var vm = B(); shared_ptr<Q> kept = one(n + "k");
					log += `${quiet(one(n))} | `; log += `${quiet(made(n)[0])} | `; log += `${quiet(keyed(n)["a"])} | `;
					log += `${m.quiet(one(n))} | `; log += `${m.quiet(made(n)[0])} | `; log += `${m.quiet(keyed(n)["a"])} | `; log += `${vm.quiet(one(n))} | `;
					log += `${m.two(one(n), made(n)[1])} | `; log += `${m.two(kept, one(n))} | `; log += `${B::fixed(one(n))} | `;
					log += `${C(one(n)).s} | `; log += `${C(made(n)[0]).s} | `; log += `${E(one(n)).s} | `; shared_ptr<C> c = new C(one(n)); log += `${c.s} | `;
				}
				for (int i = 0; i < 3; ++i) { both(`f${i}`); log += "; "; }
				void thrown(int way) {
					B m = B();
					try { if (way == 0) { quiet(made("x")[0]); } else if (way == 1) { m.quiet(made("x")[0]); } else if (way == 2) { m.quiet(keyed("x")["a"]); } else { C c = C(made("x")[0]); } } catch (e) { log += `caught ${e} | `; }
				}
				for (int i = 0; i < 8; ++i) { thrown(i % 4); }
				log;
			)");
		});

		// what a member is called is its class's own business: the code of a body is the same, and rests on the same, whatever another class declares
		test("an_unrelated_class_changes_nothing_a_body_compiles_to", [this]() {
			struct piece { const char* what; const char* program; };
			static const piece pieces[] = {
				{ "a value's method over a handle", "class S { int n = 0; void after(int d) { n += d; } } class Shop { S sched; int below(int n) { return n; } } int go(int n) { shared_ptr<Shop> shop = make_shared<Shop>(); for (int i = 0; i < n; ++i) { shop.sched.after(shop.below(3)); } return shop.sched.n; }" },
				{ "an array's over a handle", "class Shop { array<int> items = [1]; int below(int n) { return n; } } int go(int n) { shared_ptr<Shop> shop = make_shared<Shop>(); for (int i = 0; i < n; ++i) { shop.items.push(shop.below(3)); } return shop.items.size(); }" },
				{ "a T&'s method", "class Shop { int n = 0; void take(int d) { n += d; } int below(int n) { return n; } } int run(Shop& s, int n) { for (int i = 0; i < n; ++i) { s.take(s.below(3)); } return s.n; } Shop held; int go(int n) { return run(held, n); }" },
				{ "fields of fields, and this", "class S { int n = 0; void after(int d) { n += d; } } class Mid { S sched; } class Shop { Mid part; int below(int n) { return n; } int run(int n) { for (int i = 0; i < n; ++i) { part.sched.after(below(3)); this.part.sched.after(this.below(i)); } return part.sched.n; } } int go(int n) { Shop s; return s.run(n); }" },
				{ "a static and its method", "class S { static array<int> base = [1]; static int make(int a) { return a + 1; } int next(int k) { return k; } int run(int n) { for (int i = 0; i < n; ++i) { base.push(next(i)); } return base.size(); } } int go(int n) { S s; array<int> a = [1, 2]; for (int i = 0; i < n; ++i) { S::base.push(S::make(a[i & 1])); } return s.run(n); }" },
				{ "elements of every kind to a method", "class S { int n = 0; void add(int a) { n += a; } void see(string a) { n += a.size(); } void take(float a) { n += int(a); } } int go(int n) { S s; array<int> a = [1, 2]; array<string> t = [\"a\", \"b\"]; map<int, float> m = {0: 1.5, 1: 2.5}; for (int i = 0; i < n; ++i) { s.add(a[i & 1]); s.see(t[i & 1]); s.take(m[i & 1]); } return s.n; }" },
				{ "over a handle", "class S { int n = 0; void add(int a) { n += a; } } int go(int n) { shared_ptr<S> s = make_shared<S>(); array<int> a = [1, 2]; for (int i = 0; i < n; ++i) { s.add(a[i & 1]); } return s.n; }" },
				{ "to a function, a constructor and this's own method", "int add(int a) { return a + 1; } class V { int x; V(int a) { x = a; } } class S { int n = 0; array<int> xs = [1, 2]; void take(int a) { n += a; } int run(int c) { for (int i = 0; i < c; ++i) { take(xs[i & 1]); this.take(xs[i & 1]); n += add(xs[i & 1]); } return n; } } int go(int n) { S s; int t = 0; for (int i = 0; i < n; ++i) { V v = V(s.xs[i & 1]); t += add(s.xs[i & 1]) + v.x; } return s.run(n) + t; }" },
				{ "a method a derived class overrides", "class B { int n = 0; void add(int a) { n += a; } } class D : B { void add(int a) override { n += 2 * a; } } int run(B& b, int n) { array<int> a = [1, 2]; for (int i = 0; i < n; ++i) { b.add(a[i & 1]); } return b.n; } int go(int n) { B b; D d; return run(b, n) + run(d, n); }" },
				{ "locals beside an argument that runs code", "class V { float x = 1.0; } class S { float n = 0.0; void add(V v, int b) { n += v.x; } void see(string a, int b) { n += 1.0; } int next(int k) { return k + 1; } } int go(int n) { S s; V v; string k = \"abc\"; int t = 0; for (int i = 0; i < n; ++i) { s.add(v, s.next(t)); s.see(k, s.next(i)); t += k.size() + i; } return int(s.n) + t; }" },
				{ "containers of fields and of the program", "array<int> total = []; class Q { array<int> xs = []; map<string, int> pos = {}; } int go(int n) { Q q; for (int i = 0; i < n; ++i) { int k = i; q.xs.push(k); total.push(k); k += q.xs.back(); q.pos[\"a\"] = k; } return q.xs.size() + total.size(); }" },
				{ "a temporary's method", "class S { string len() { return \"ab\"; } array<string> items() { return [\"x\"]; } } class V { S part; } V make() { return V(); } int go(int n) { S s; int t = 0; for (int i = 0; i < n; ++i) { t += make().part.len().size() + s.items().join(\",\").size(); } return t; }" },
				{ "a program name in a class's code", "array<int> total = [1]; int add(int a) { return a + 1; } class S { int next(int k) { total.push(add(total[0])); return total.size() + k; } } int go(int n) { S s; int t = 0; for (int i = 0; i < n; ++i) { t += s.next(i); } return t; }" },
			};
			std::string fields = "class Fields { ", methods = "class Methods { ";
			for (const char* name : { "n", "x", "xs", "pos", "part", "sched", "items", "base", "total", "after", "below", "take", "add", "see", "next", "run", "len", "make", "go" }) {
				fields += std::string("string ") + name + " = \"\"; ";
				methods += std::string("void ") + name + "(string& a, string& b) { a = b; } ";
			}
			const std::string unrelated = " " + fields + "} " + methods + "}";
			const auto bodies = [](int way, const std::string& ahead, const std::string& program) {
				auto eng = engine_for(way);
				std::string result;
				if (!ahead.empty()) { eng->execute(ahead); }
				eng->disassembly_sink([&result](const std::string& listing, const std::string&) { if (listing.find("== <script> ") != 0) { result += listing; } });
				result += eng->execute(program).to_string();
				return result;
			};
			for (int way = 1; way < k_ways; ++way) {
				for (const piece& p : pieces) {
					const std::string program = p.program, alone = bodies(way, "", program + " go(20);");
					check_true(alone.find("== go ") != std::string::npos, p.what);
					check_eq(alone, bodies(way, "", program + unrelated + " go(20);"), std::string(p.what) + ", in the same text, " + way_name(way));
					check_eq(alone, bodies(way, unrelated, program + " go(20);"), std::string(p.what) + ", ahead of it, " + way_name(way));
				}
			}
		});

		test("a_methods_first_call_at_a_site_takes_what_its_arguments_made_as_every_later_one_does", [this]() {
			agree(R"(
				string log = "";
				class T { string n = ""; T(string s) { n = s; } T(const T& o) { n = o.n + "'"; log += `copy ${n} `; } ~T() { log += `~${n} `; } }
				class M {
					int f(var t, int& k) { log += `in ${t.n} `; k += 1; t.n += "!"; return k; }
					int g(var t, const T& u) { log += `in ${t.n}${u.n} `; return 1; }
					int v(T t, int& k) { log += `in ${t.n} `; k += 1; t.n += "!"; return k; }
					int o(T& t) { log += `in ${t.n} `; return 1; }
					int p(map<string, T> t, int& k) { log += `in ${t["a"].n} `; k += 1; return k; }
					static int s(var t, int& k) { log += `in ${t.n} `; k += 1; return k; }
					int bare(string n) { int k = 0; return f(T(n), k) + g(T(n + "x"), make_shared<T>(n + "y")); }
				}
				string run() {
					M m = M(); int k = 0; auto h = reflect::bind(m, "f"); array<T> kept = [T("k0"), T("k1")];
					for (int i = 0; i < 3; ++i) {
						m.f(T(`a${i}`), k); log += "| "; m.g(T(`b${i}`), T(`c${i}`)); log += "| "; m.g(T(`d${i}`), make_shared<T>(`e${i}`)); log += "| ";
						M::s(T(`f${i}`), k); log += "| "; m.bare(`g${i}`); log += "| "; h(T(`h${i}`), k); log += "| "; m.f(kept[1], k); log += "| "; m.g(kept[0], kept[1]); log += "| ";
						m.v(T(`i${i}`), k); log += "| "; m.v(kept[0], k); log += "| "; m.o(make_shared<T>(`j${i}`)); log += "| "; m.p({"a": T(`l${i}`)}, k); log += "; ";
					}
					return `${k} ${kept[1].n}`;
				}
				string s = run(); `${s} ${log}`;
			)");
		});

		test("an_object_given_by_value_is_its_parameters_own", [this]() {
			agree(R"(
				string log = "";
				class P { int v = 3; int w = 4; int sum() { return v + w; } void grow() { v += 10; } }
				class D : P { int d = 5; }
				class T { string n = ""; T(string s) { n = s; } T(const T& o) { n = o.n + "'"; log += `copy ${n} `; } ~T() { log += `~${n} `; } }
				class Box { array<int> xs = [1, 2]; map<string, int> m = {"a": 1}; P p = P(); shared_ptr<P> h = make_shared<P>(); }
				class E { string n = ""; E(string s) { n = s; } ~E() { log += `~${n} `; } }
				class N { int a = 1; }
				int read(P p) { int s = 0; for (int i = 0; i < 2; ++i) { s += p.v * p.w; } return s; }
				int wrote(P p) { for (int i = 0; i < 2; ++i) { p.w += p.v; } p.grow(); return p.sum(); }
				int readv(var p) { int s = 0; for (int i = 0; i < 2; ++i) { s += p.v; } return s; }
				int wrotev(var p, int k) { for (int i = 0; i < 2; ++i) { p.v += k; } return p.v; }
				int plain(p, k) { int s = 0; for (int i = 0; i < 2; ++i) { s += p.v * k; } return s; }
				int box(Box b) { for (int i = 0; i < 2; ++i) { b.xs.push(i); b.m["b"] = i; b.p.v += 1; b.h.v += 1; } return b.xs.size() * 100 + b.m.size() * 10 + b.p.v; }
				int total(array<int> xs) { int s = 0; for (int x : xs) { s += x; } return s; }
				int push(array<int> xs) { for (int i = 0; i < 2; ++i) { xs.push(i); } return xs.size(); }
				int keys(map<string, int> m) { int s = 0; for (auto [k, x] : m) { s += x; } return s; }
				int putm(map<string, int> m) { for (int i = 0; i < 2; ++i) { m[`k${i}`] = i; } return m.size(); }
				string named(T t) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += t.n; } return s; }
				string ended(E e) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += e.n; } return s; }
				int mixed(P a, P& b, var c, int k) { for (int i = 0; i < 2; ++i) { a.v += k; b.v += 1; } return a.v * 1000 + b.v * 10 + c.v; }
				int same(P a, P& b) { for (int i = 0; i < 2; ++i) { b.v += 1; } return a.v * 100 + b.v; }
				P back(P p) { for (int i = 0; i < 1; ++i) { p.v += 1; } return p; }
				P self(P p) { return p; }
				int deep(P p, int n) { if (n == 0) { return p.v; } p.v += n; return deep(p, n - 1); }
				int deepr(P p, int n) { if (n == 0) { return p.v; } return deepr(p, n - 1); }
				function<int()> kept(P p) { return [p]() { return p.v; }; }
				class M {
					int k = 2;
					int read(P p) { int s = 0; for (int i = 0; i < 2; ++i) { s += p.v * k; } return s; }
					int wrote(P p) { for (int i = 0; i < 2; ++i) { p.w += p.v; } p.grow(); return p.sum(); }
					int readv(var p) { int s = 0; for (int i = 0; i < 2; ++i) { s += p.v; } return s; }
					int wrotev(p, int n) { for (int i = 0; i < 2; ++i) { p.v += n; } return p.v; }
					int push(array<int> xs) { for (int i = 0; i < 2; ++i) { xs.push(i); } return xs.size(); }
					int putm(map<string, int> m) { for (int i = 0; i < 2; ++i) { m[`k${i}`] = i; } return m.size(); }
					int any(var x) { x.push(7); return x.size(); }
					int box(Box b) { for (int i = 0; i < 2; ++i) { b.xs.push(i); b.m["b"] = i; b.p.v += 1; } return b.xs.size() * 100 + b.m.size() * 10 + b.p.v; }
					string named(T t) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += t.n; } return s; }
					string ended(E e) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += e.n; } return s; }
					int mixed(P a, P& b, var c, int n) { for (int i = 0; i < 2; ++i) { a.v += n; b.v += 1; } return a.v * 1000 + b.v * 10 + c.v; }
					P back(P p) { for (int i = 0; i < 1; ++i) { p.v += 1; } return p; }
				}
				class C { P p; int s = 0; C(P a, var b, int k) { p = a; for (int i = 0; i < 2; ++i) { a.v += k; b.v += k; } s = a.v + b.v; } }
				P made(int v) { P p = P(); p.v = v; return p; }
				string all = "";
				void run(int n) {
					M m = M(); P p = P(); P o = P(); D d = D(); Box b = Box(); array<P> ps = [P(), made(8)]; array<int> xs = [1, 2, 3]; map<string, int> mp = {"x": 4}; var any = made(6); shared_ptr<P> h = make_shared<P>();
					map<string, P> named_ps = {"q": made(9)}; T t = T("t"); E e = E("e"); array<var> mix = [made(2), D()];
					for (int i = 0; i < n; ++i) {
						all += `${read(p)} ${wrote(p)} ${readv(p)} ${wrotev(p, i)} ${plain(p, i)} ${plain(d, 1)} ${readv(d)} ${read(d)} ${wrote(d)} `;
						all += `${read(ps[i & 1])} ${wrote(ps[i & 1])} ${readv(ps[1])} ${wrotev(ps[1], 1)} ${read(made(i))} ${wrote(made(i))} ${read(named_ps["q"])} ${wrote(named_ps["q"])} ${read(any)} ${wrotev(any, 1)} ${readv(mix[i & 1])} ${wrotev(mix[i & 1], 2)} `;
						all += `${readv(h)} ${wrotev(h, 1)} ${h.v} ${box(b)} ${b.xs.size()} ${b.p.v} ${b.h.v} ${total(xs)} ${push(xs)} ${xs.size()} ${push([1])} ${keys(mp)} ${putm(mp)} ${mp.size()} `;
						all += `${mixed(p, o, p, 2)} ${mixed(o, o, o, 1)} ${same(o, o)} ${back(p).v} ${self(p).v} ${deep(p, 3)} ${deepr(p, 3)} ${kept(p)()} ${p.v} ${p.w} ${o.v} | `;
						all += `${m.read(p)} ${m.wrote(p)} ${m.readv(p)} ${m.wrotev(p, i)} ${m.read(d)} ${m.wrote(d)} ${m.readv(d)} ${m.read(ps[i & 1])} ${m.wrote(ps[1])} ${m.wrotev(ps[1], 1)} ${m.read(made(i))} ${m.wrote(made(i))} ${m.wrotev(any, 1)} ${m.wrotev(mix[i & 1], 2)} `;
						all += `${m.push(xs)} ${m.putm(mp)} ${m.any(xs)} ${m.any([4])} ${xs.size()} ${m.box(b)} ${m.mixed(p, o, p, 2)} ${m.mixed(o, o, o, 1)} ${m.back(p).v} ${m.wrotev(h, 1)} ${h.v} ${C(p, o, 3).s} ${C(made(1), p, 4).p.v} ${p.v} ${o.v} | `;
						log += "| "; all += named(t); log += "- "; all += m.named(t); log += "- "; all += named(T("u")); log += "- "; all += m.named(T("w")); log += "- "; all += ended(e); log += "- "; all += m.ended(e); log += "- "; all += ended(E("x")); log += "- "; all += m.ended(E("y"));
						p.v += 1; o.w += 1; ps[0].v += 1;
					}
				}
				run(4);
				string raised = "";
				for (int i = 0; i < 3; ++i) { try { var q = N(); read(q); } catch (e) { raised += e.message + ";"; } try { var q = N(); M().read(q); } catch (e) { raised += e.message + ";"; } try { var q = 5; M().wrote(q); } catch (e) { raised += e.message + ";"; } }
				`${all} / ${log} / ${raised}`;
			)");
		});

		test("the_objects_of_a_class_are_listed_alike_whichever_way_a_call_bound_them", [this]() {
			agree(R"(
				class P { int v = 0; }
				class H { P p; H(int n) { p.v = n; } }
				P made(int n) { P r = P(); r.v = n; return r; }
				H box(int n) { return H(n); }
				string seen() { string s = ""; for (var x : reflect::instances("P")) { s += `${x.v} `; } return s; }
				string two(P a, P b) { a.v += 100; b.v += 200; return seen(); }
				string rd(P a, P b) { string s = seen(); return s + `(${a.v} ${b.v})`; }
				string lone(P a) { a.v += 100; return seen(); }
				class M { string two(P a, P b) { a.v += 100; b.v += 200; return seen(); } string var2(var a, var b) { a.v += 100; b.v += 200; return seen(); } string first(P p, int n) { for (int i = 0; i < n; ++i) { if (i == 1) { return seen(); } } return ""; } }
				string firstf(P p, array<int> xs) { for (int x : xs) { if (x > 1) { return `${p.v}`; } } return ""; }
				P early(P p, array<int> xs) { for (int x : xs) { if (x > 1) { return p; } } return p; }
				string all = "";
				void go() {
					M m = M(); P p = made(1); P q = made(2); array<P> ps = [made(3), made(4)];
					for (int i = 0; i < 4; ++i) {
						all += (`${two(p, q)}| ${two(q, p)}| ${two(box(5).p, made(6))}| ${two(made(7), box(8).p)}| ${two(ps[0], q)}| ${rd(p, q)}| ${rd(box(5).p, made(6))}| ${lone(box(9).p)}`);
						all += (`${m.two(p, q)}| ${m.two(q, p)}| ${m.two(box(5).p, made(6))}| ${m.two(made(7), box(8).p)}| ${m.var2(ps[0], q)}| ${m.var2(box(5).p, made(6))}| ${m.first(p, 3)}`);
						all += (`${firstf(p, [1, 2, 3])} ${seen()}| ${early(p, [1, 2, 3]).v} ${seen()}`);
					}
				}
				go(); all + seen();
			)");
		});

		test("a_proof_a_call_rests_on_ends_with_the_definition_it_read", [this]() {
			for (const int way : {0, 1, 2, 3, 4}) {
				auto eng = engine_for(way);
				check_eq(std::string("1 1 1 1 1 1 1 1 1 1 1 1 "), answer(*eng, R"(
					class P { int v = 1; }
					void look(P& p) { int seen = p.v; }
					int f(P p) { for (int i = 0; i < 1; ++i) { look(p); } return p.v; }
					int g(var p) { for (int i = 0; i < 1; ++i) { look(p); } return p.v; }
					string run() { P p = P(); string s = ""; for (int i = 0; i < 4; ++i) { s += `${f(p)} ${g(p)} ${p.v} `; } return s; }
					run();
				)"), way_name(way));
				check_eq(std::string("6 6 1 6 6 1 6 6 1 6 6 1 "), answer(*eng, "void look(P& p) { p.v += 5; } run();"), way_name(way));
			}
		});

		test("a_constructors_temporaries_end_last_made_first_and_none_is_copied", [this]() {
			const std::string once = "[1,2] ~2 ~1 ; | [2,1] ~2 ~1 ; | [2,1] ~2 ~1 ; | [2,1] ~2 ~1 ; | c109 [109,2] ~2 ~109 ; | c109 [109,9] ~109 ; | c108 [108] ~108 ; | [4] ~4 ; | [4,5] ~5 ~4 ; | [1,2] D ~2 ~1 ; | [1,2] E ~2 ~1 ; | ";
			agree(R"(
				string log = "";
				class T { int id = 0; T(int i) { id = i; } T(const T& o) { id = o.id + 100; log += `c${id} `; } ~T() { log += `~${id} `; } }
				class M { M(T t, const T& u) { log += `[${t.id},${u.id}] `; } }
				class M2 { M2(const T& u, T t) { log += `[${t.id},${u.id}] `; } }
				class M3 { M3(const T& u, const T& t) { log += `[${t.id},${u.id}] `; } }
				class M4 { M4(T u, T t) { log += `[${t.id},${u.id}] `; } }
				class M5 { M5(map<string, T> t, int& k) { log += `[${t["a"].id}] `; k += 1; } }
				class M6 { M6(map<string, T> t, const T& u) { log += `[${t["a"].id},${u.id}] `; } }
				class D : M3 { D(const T& u, const T& t) : M3(t, u) { log += "D "; } }
				class E { M3 m; E(const T& u, const T& t) : m(t, u) { log += "E "; } }
				void run() {
					T p = T(9); map<string, T> m = {"a": T(8)}; int k = 0;
					for (int i = 0; i < 3; ++i) {
						{ M a = M(T(1), T(2)); log += "; | "; } { M2 a = M2(T(1), T(2)); log += "; | "; } { M3 a = M3(T(1), T(2)); log += "; | "; } { M4 a = M4(T(1), T(2)); log += "; | "; }
						{ M a = M(p, T(2)); log += "; | "; } { M a = M(p, p); log += "; | "; } { M5 a = M5(m, k); log += "; | "; } { M5 a = M5({"a": T(4)}, k); log += "; | "; }
						{ M6 a = M6({"a": T(4)}, T(5)); log += "; | "; } { D a = D(T(1), T(2)); log += "; | "; } { E a = E(T(1), T(2)); log += "; | "; }
					}
				}
				run(); log;
			)", once + once + once + "~8 ~9 ");
		});

		test("an_argument_staged_for_its_overload_or_ahead_of_a_conversion_stays_its_parameter", [this]() {
			agree(R"(
				string log = "";
				class T { int id = 0; T(int i) { id = i; } T(const T& o) { id = o.id + 100; log += `c${id} `; } ~T() { log += `~${id} `; } }
				class W { int v = 0; W(int t) { v = t; } }
				class A { A(T w, W z, int& k, T u) { w.id += 5; u.id += 5; log += `[${w.id},${u.id}] `; } }
				class M { M(map<string, T> t, int& k) { log += `[${t["a"].id}] `; } M(map<string, T> t, const T& u, T w) { log += `[${t["a"].id},${u.id},${w.id}] `; } }
				class O { O(string& s, T u) { } O(map<string, int> m, T u) { u.id += 5; log += `[${u.id}] `; } void f(string& s, T u) { } void f(map<string, int> m, T u) { u.id += 5; log += `[${u.id}] `; } }
				void f(string& s, W z, T u) { }
				void f(map<string, int> m, W z, T u) { u.id += 5; log += `[${u.id}] `; }
				void run() {
					int k = 0; map<string, int> kept = {"a": 1}; string word = "w"; O o = O(kept, T(1)); T own = T(7); log += "| ";
					for (int i = 0; i < 2; ++i) {
						{ A a = A(T(1), 3, k, T(2)); log += "; "; } { shared_ptr<A> a = new A(T(1), 3, k, T(2)); log += "; "; } { auto a = make_shared<A>(T(1), 3, k, T(2)); log += "; "; }
						{ M m = M({"a": T(3)}, k); log += "; "; } { M m = M({"a": T(3)}, T(4), T(5)); log += "; "; } { O p = O(kept, T(6)); log += "; "; } { O p = O(kept, own); log += "; "; }
						o.f(kept, T(6)); log += "; "; f(kept, 3, T(6)); log += "; "; f(kept, 3, own); log += `${own.id} | `;
					}
				}
				run(); log;
			)", "[6] ~6 | [6,7] ~7 ~6 ; [6,7] ~7 ~6 ; [6,7] ~7 ~6 ; [3] ~3 ; [3,4,5] ~5 ~4 ~3 ; [11] ~11 ; c107 [112] ~112 ; [11] ~11 ; [11] ~11 ; c107 [112] ~112 7 | [6,7] ~7 ~6 ; [6,7] ~7 ~6 ; [6,7] ~7 ~6 ; [3] ~3 ; [3,4,5] ~5 ~4 ~3 ; [11] ~11 ; c107 [112] ~112 ; [11] ~11 ; [11] ~11 ; c107 [112] ~112 7 | ~7 ");
		});

		test("an_element_or_a_maps_entry_given_by_value_is_its_parameters_own", [this]() {
			agree(R"(
				string log = "";
				class I { int v = 0; I(int n) { v = n; } }
				class S { int v = 0; string n = ""; S(int k) { v = k; n = `s${k}`; } int twice() { return v * 2; } }
				class D : S { D(int k) : super(k) { n = `d${k}`; } override int twice() { return v * 3; } }
				class T { int id = 0; T(int i) { id = i; } ~T() { log += `~${id} `; } }
				class C { int id = 0; C(int i) { id = i; } C(const C& o) { id = o.id + 100; log += `c${id} `; } }
				array<I> is = [I(1), I(2)]; array<S> ss = [S(3), D(4)]; array<T> ts = [T(5), T(6)]; array<C> cs = [C(7), C(8)]; array<array<int>> ls = [[1], [2, 3]]; map<string, S> ms = {"a": S(9)}; array<var> vs = [I(10), S(11), 12, [13]];
				array<S> made() { return [S(20), S(21)]; } array<T> held() { return [T(22), T(23)]; } map<string, T> kept() { return {"a": T(24)}; }
				int fi(I p) { for (int i = 0; i < 1; ++i) { p.v += 50; } return p.v; }
				int ri(I p) { int r = 0; for (int i = 0; i < 1; ++i) { is[0].v += 1; r += p.v; } return r; }
				string fs(S p, S q) { for (int i = 0; i < 1; ++i) { p.v += 50; p.n += "+"; } return `${p.v}${p.n}${q.v}${q.n}${p.twice()}`; }
				string rs(S p) { string r = ""; for (int i = 0; i < 1; ++i) { ss[0].n = "w"; r += p.n; } return r; }
				string ft(T p, int k) { for (int i = 0; i < 1; ++i) { p.id += k; } log += "in "; return `${p.id}`; }
				int fc(C p) { for (int i = 0; i < 1; ++i) { p.id += 1; } return p.id; }
				int fl(array<int> p) { for (int i = 0; i < 1; ++i) { p.push(4); } return p.size() * 10 + p[0]; }
				string fv(var p, var q) { string r = ""; for (int i = 0; i < 1; ++i) { r += `${to_json(p)}${to_json(q)}`; } return r; }
				string fm(var p) { for (int i = 0; i < 1; ++i) { p.v += 1; } return `${p.v}`; }
				int down(I p, int n) { p.v += n; if (n == 0) { return p.v; } return down(is[n & 1], n - 1); }
				int grown() { for (int i = 0; i < 40; ++i) { is.push(I(i)); } return 1; }
				int fg(I p, int k) { for (int i = 0; i < 1; ++i) { p.v += k; } return p.v; }
				class Q { int s = 0; Q(I p, S q) { for (int i = 0; i < 1; ++i) { p.v += 1; q.v += 1; s = p.v * 100 + q.v; } } int f(I p) { for (int i = 0; i < 1; ++i) { p.v += s; } return p.v; } }
				string gone(int k) {
					array<I> xs = [I(1), I(2)]; array<S> ys = [S(1), S(2)]; map<string, S> zs = {"a": S(1)}; string r = "";
					try { r += `${fg(xs[1], xs.size() - 1)}`; if (k == 0) { r += `${fg(xs[1], xs.pop().v)}`; } } catch (e) { r += e.message; }
					try { if (k == 1) { r += fs(ys[1], ys.pop()); } } catch (e) { r += e.message; }
					try { if (k == 2) { r += ft(ts[0], zs.erase("a") ? 1 : 0); r += fm(zs["b"]); } } catch (e) { r += e.message; }
					return r;
				}
				string run(int k) {
					string r = ""; int i = k & 1; string key = "a";
					r += `${fi(is[i])} ${ri(is[0])} ${fs(ss[i], ss[0])} ${fs(ss[1], ms[key])} ${rs(ss[0])} ${ft(ts[i], 1)} ${fc(cs[i])} ${fl(ls[i])} `;
					r += `${fv(is[i], ss[i])} ${fv(vs[i], vs[k % 4])} ${fv(ls[i], ts[0])} ${fm(is[i])} ${fm(ms["a"])} ${down(is[i], 3)} ${fs(made()[i], made()[0])} ${ft(held()[i], 2)} ${ft(kept()["a"], 3)} `;
					Q q = Q(is[i], ss[i]); r += `${q.s} ${q.f(is[i])} ${fg(is[i], grown())} `;
					for (I& x : is) { if (x.v > 2) { break; } r += `${fi(x)},`; } for (S& x : ss) { r += `${rs(x)}${fs(x, x)},`; }
					return r + gone(k % 3) + ` ${is[i].v} ${ss[i].v}${ss[i].n} ${ts[i].id} ${ls[i].size()} ${ms["a"].v}\n`;
				}
				string all = ""; for (int k = 0; k < 6; ++k) { all += run(k) + log + "\n"; log = ""; }
				all;
			)");
		});

		test("a_base_or_a_delegated_constructor_given_a_reference_to_a_temporary_handle_leaves_it_alive", [this]() {
			agree(R"(
				string log = "";
				class Q { int q = 7; string n = ""; ~Q() { log += `~${n} `; } }
				class C { int s = 0; C(Q& a, const Q& b) { log += `in ${a.n}${b.n} `; s = a.q + b.q; } }
				class E : C { E(Q& q, Q& r) : super(r, q) { log += `${q.n}${r.n} `; } }
				class F : E { C c; F(Q& q, Q& r) : super(q, r), c(q, r) { log += `f${q.n}${r.n} `; } }
				class G { int s = 0; G(Q& q, int n) { log += `g${q.n} `; s = n; } G(Q& q) : this(q, 1) { log += `d${q.n} `; } }
				class H : G { H(const Q& q) : super(q) { log += `h${q.n} `; } }
				shared_ptr<Q> one(string n) { shared_ptr<Q> r = make_shared<Q>(); r.n = n; return r; }
				void run() {
					shared_ptr<Q> k = one("k");
					for (int i = 0; i < 2; ++i) {
						{ E e = E(one("a"), one("b")); log += "; "; } { F e = F(one("a"), one("b")); log += "; "; } { F e = F(k, one("b")); log += "; "; } { E e = E(k, k); log += "; "; }
						{ G e = G(one("a")); log += "; "; } { H e = H(one("a")); log += "; "; } { shared_ptr<H> e = new H(one("a")); log += "; "; } { auto e = make_shared<F>(one("a"), one("b")); log += "; "; }
						log += `${k.use_count()} | `;
					}
				}
				run(); log;
			)", "in ba ab ~b ~a ; in ba ab in ab fab ~b ~a ; in bk kb in kb fkb ~b ; in kk kk ; ga da ~a ; ga da ha ~a ; ga da ha ~a ; in ba ab in ab fab ~b ~a ; 1 | in ba ab ~b ~a ; in ba ab in ab fab ~b ~a ; in bk kb in kb fkb ~b ; in kk kk ; ga da ~a ; ga da ha ~a ; ga da ha ~a ; in ba ab in ab fab ~b ~a ; 1 | ~k ");
		});

		test("a_function_and_a_constructor_given_an_object_by_value_make_no_general_call", [this]() {
			struct kind { const char* parameter; const char* argument; const char* use; };
			const std::vector<kind> taken = {
				{"P p", "p", "p.v += 1; a += p.v - 2;"}, {"P p", "p", "a += p.v - 1;"}, {"P p", "P()", "a += p.v - 1;"}, {"P p", "ps[i & 1]", "p.v += 1; a += p.v - 2;"}, {"var p", "p", "p.v += 1; a += p.v - 2;"},
				{"var p", "p", "a += p.v - 1;"}, {"p", "ps[i & 1]", "a += p.v - 1;"}, {"array<int> p", "xs", "p.push(4); a += p.size();"}, {"array<int> p", "xs", "a += p.size() + 1;"}, {"var p", "xs", "p.push(4); a += p.size();"},
				{"map<string, int> p", "mp", "p[\"b\"] = 4; a += p.size();"}, {"P p, int& k", "p, k", "p.v += 1; a += p.v - 2;"}, {"P p", "ps[i & 1]", "a += p.v - 1;"}, {"var p", "ps[i & 1]", "p.v += 1; a += p.v - 2;"},
				{"S p", "ss[i & 1]", "p.v += 1; a += p.v - 2;"}, {"S p, var q", "ss[i & 1], ps[i & 1]", "q.v += p.v; a += q.v - 4;"}, {"array<int> p", "ls[i & 1]", "p.push(4); a += p.size();"}, {"P p", "ms[\"a\"]", "p.v += 1; a += p.v - 2;"}};
			for (const kind& k : taken) {
				const std::string body = std::string("(") + k.parameter + ") { for (int i = 0; i < 1; ++i) { " + k.use + " }";
				for (const bool constructs : {false, true}) {
					const std::string source = "class P { int v = 3; } class S { int v = 3; string n = \"s\"; } class Q { int a = 0; Q" + body + " } } int f" + body.substr(0, body.find('{') + 1) + " int a = 0;" + body.substr(body.find('{') + 1) + " return a; }"
						" int run() { P p = P(); array<P> ps = [P(), P()]; int k = 1; array<int> xs = [1]; map<string, int> mp = {\"a\": 1}; array<S> ss = [S(), S()]; array<array<int>> ls = [[1], [1]]; map<string, P> ms = {\"a\": P()}; int sum = 0;"
						" for (int i = 0; i < 60; ++i) { " + (constructs ? std::string("Q q = Q(") + k.argument + "); sum += q.a;" : std::string("sum += f(") + k.argument + ");") + " } return sum; } `${run()}`;";
					for (const int way : {1, 3, 4}) {
						if (!constructs && way == 1) { continue; }   // only a register body counts the calls it makes the general way, a P() of a class that declares no constructor among them
						auto eng = engine_for(way);
						const std::string where = std::string(way_name(way)) + ": " + k.parameter + " { " + k.use + " } from " + (constructs ? "Q(" : "f(") + k.argument + ")";
						check_eq(std::string("120"), answer(*eng, source), where);
						const auto& counted = jai::detail::engine_access::cells_counters(*eng);
						if (constructs) { check_true(counted.lean_constructions >= 50, where + ": " + std::to_string(counted.lean_constructions) + " of 60 lean"); }
						// run makes six objects of classes that declare no constructor before its loop, and three calls may go by before the site is warm
						else { check_true(counted.general_named_calls <= (std::string(k.argument) == "P()" ? 69 : 9), where + ": " + std::to_string(counted.general_named_calls) + " of 60 general"); }
					}
				}
			}
		});

		test("an_arrays_change_looks_for_the_places_of_its_own_elements", [this]() {
			auto eng = engine_for(4);
			eng->add_function("places", [host = eng.get()]() { return static_cast<int64_t>(jai::detail::engine_access::cells_counters(*host).element_places); });
			const auto searched = [&eng, this](const char* called, int64_t expected) {
				const auto before = jai::detail::engine_access::cells_counters(*eng).place_slots_searched;
				check_eq(expected, eng->execute(called).as_int(), called);
				return static_cast<int64_t>(jai::detail::engine_access::cells_counters(*eng).place_slots_searched - before);
			};
			eng->execute(R"(
				class Q { int a = 1; } class E { int v = 0; E(int n) { v = n; } }
				array<Q> qs = [Q(), Q(), Q()];
				array<E> made() { array<E> es; for (int i = 0; i < 300; ++i) { es.push(E(i)); } return es; }
				int drain(int depth, array<E>& es) { if (depth > 0) { return drain(depth - 1, es) + 0; } int s = places() > 0 ? 0 : 1; for (int i = 0; i < 100; ++i) { E e = es.pop(); s += e.v; } return s; }
				int beside() { array<E> es = made(); int s = 0; for (const auto& q : qs) { s += drain(40, es) + q.a - 1; } return s; }
				int over() { array<E> es = made(); E& low = es[0]; low.v = 7; int s = drain(40, es); return s + low.v; })");
			check_eq((int64_t)0, searched("beside()", 44850), "slots searched by 300 pops below a loop over another array");
			const int64_t once = searched("over()", 24957);   // the first pop turns the place to a holder, which the array lists
			check_true(once > 0 && once < 2000, "slots searched by 100 pops over an element 40 calls up: " + std::to_string(once));
		});

		test("a_const_reference_takes_what_its_argument_made", [this]() {
			agree(R"(
				string log = "";
				class V { int x = 0; int y = 0; V(int a, int b) { x = a; y = b; } V operator+(const V& o) { return V(x + o.x, y + o.y); } }
				class T { string n = ""; T(string s) { n = s; } ~T() { log += `~${n} `; } }
				class S { int v = 0; S(int n) { v = n; } }
				int num(const int& a, const float& b) { int s = 0; for (int i = 0; i < 2; ++i) { s += a; } return s + int(b * 10.0); }
				int len(const string& s) { int n = 0; for (int i = 0; i < 2; ++i) { n += s.size(); } return n; }
				int sum(const array<int>& a) { int n = 0; for (int v : a) { n += v; } return n; }
				int dot(const V& a, const V& b) { int s = 0; for (int i = 0; i < 1; ++i) { s += a.x * b.x + a.y * b.y; } return s; }
				int made(const S& s) { int r = 0; for (int i = 0; i < 1; ++i) { r += s.v; } return r; }
				string named(const T& t, const T& u) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += t.n + u.n; } return s; }
				function<int()> kept(const int& a) { return [&a]() { return a; }; }
				int over(const int& a) { return 1; }
				int over(const string& a) { return 2; }
				class M {
					int k = 3;
					int num(const int& a, const float& b) { int s = 0; for (int i = 0; i < 2; ++i) { s += a; } return s + int(b * 10.0); }
					int len(const string& s) { int n = 0; for (int i = 0; i < 2; ++i) { n += s.size(); } return n; }
					int dot(const V& a, const V& b) { int s = 0; for (int i = 0; i < 1; ++i) { s += a.x * b.x + a.y * b.y; } return s; }
					string named(const T& t, const T& u) { log += "in "; string s = ""; for (int i = 0; i < 1; ++i) { s += t.n + u.n; } return s; }
				}
				class C { int s = 0; C(const V& v, const int& n, const string& t) { for (int i = 0; i < 1; ++i) { s += v.x + n + t.size(); } } }
				shared_ptr<T> held(string s) { return make_shared<T>(s); }
				string all = "";
				void run(int n) {
					M m = M(); V v = V(1, 2); int k = 4; string word = "word"; var any = 6;
					for (int i = 0; i < n; ++i) {
						int s = num(5, 1.5) + num(i + 1, 2) + num(k, k) + num(any, k + 0.25) + m.num(7, 0.5) + m.num(i * 2, 3) + num(m.k, m.k);
						s += len("abc") + len(word + "x") + len(`${i}!`) + len(word) + m.len("abcd") + m.len(word + word) + sum([1, 2, i]) + sum([]);
						s += dot(V(i, 1), v) + dot(v, V(2, i) + v) + m.dot(V(i, 2), V(3, 4)) + made(S(i)) + made(i + 5) + over(3) + over("s") * 10 + kept(i + 2)() + C(V(i, i), 3, "four").s;
						all += `${s} `;
						all += named(T(`a${i}`), T(`b${i}`)); log += "| "; all += m.named(T(`c${i}`), T(`d${i}`)); log += "| "; all += named(held(`e${i}`), T(`f${i}`)); log += "| "; all += m.named(held(`g${i}`), held(`h${i}`)); log += "| ";
					}
				}
				run(3);
				string raised = "";
				for (int i = 0; i < 3; ++i) { try { var q = "text"; num(q, 1.0); } catch (e) { raised += e.message + ";"; } try { var q = 5; len(q); } catch (e) { raised += e.message + ";"; } }
				`${all} / ${log} / ${raised}`;
			)");
		});

		test("a_callee_or_a_class_that_changes_is_bound_afresh", [this]() {
			agree_over({
				R"(class P { int n = 1; } P kept = P();
					void add(P& p, int& k) { for (int i = 0; i < 1; ++i) { p.n += k; k += 1; } }
					void on(P& p, int& k) { for (int i = 0; i < 2; ++i) { add(p, k); } }
					string run() { P p = P(); int k = 1; for (int i = 0; i < 3; ++i) { add(p, k); on(p, k); on(kept, k); } return `${p.n} ${k} ${kept.n}`; }
					run();)",
				R"(void add(P p, int& k) { for (int i = 0; i < 1; ++i) { p.n += k; k += 1; } } run();)",
				R"(void add(P& p, int k) { for (int i = 0; i < 1; ++i) { p.n += k; k += 1; } } run();)",
				R"(class P { int m = 9; int n = 1; } run();)",
				R"(void add(const P& p, var& k) { for (int i = 0; i < 1; ++i) { k += p.n + p.m; } } run();)",
				R"(void add(P& p, int& k) { for (int i = 0; i < 1; ++i) { p.n += k; k += 1; } } run();)"});
		});

		test("names_declared_again_and_again_are_called_as_they_stand", [this]() {
			// eight sites and a middle form that binds another way: a freed callee's address is soon the next one's
			const char* const k_loop = "for (int i = 0; i < 1; ++i) ";
			const std::vector<std::vector<std::string>> k_forms = {
				{"void add#(P& p, int& k) { @{ p.n += k; k += 1; } }", "void add#(P p, int& k) { @{ p.n += k; k += 2; } }", "void add#(P& p, int k) { @{ p.n += k; k += 3; } }"},
				{"class M# { int n = 1; int go(int k) { return add(k) + n; } int add(int& k) { @{ n += k; k += 1; } return k; } }",
				 "class M# { int n = 1; int go(int k) { return add(k) + n; } int add(int k) { @{ n += k; k += 2; } return k; } }",
				 "class M# { int m = 5; int n = 1; int go(int k) { return add(k) + n; } int add(const int& k) { @{ n += k + m; } return k; } }"},
				{"class C# { int n = 1; C#(int k) { @{ n = k; } } }", "class C# { int m = 3; int n = 1; C#(int k) { @{ n = k + m; } } }", "class C# { int n = 1; C#(float k) { @{ n = cast<int>(k) * 5; } } }"},
				{"class S# { static int add(int& k) { @{ k += 1; } return k; } }", "class S# { static int add(int k) { @{ k += 2; } return k; } }",
				 "class S# { static int add(const int& k) { int r = 0; @{ r = k * 3; } return r; } }"},
				{"g# = [](int& k) { @{ k += 1; } return k; };", "g# = [](int k) { @{ k += 2; } return k; };", "g# = [](const int& k) { int r = 0; @{ r = k * 3; } return r; };"}};
			const std::vector<std::pair<std::string, std::string>> k_calls = {
				{"class P { int n = 1; }", "P p = P(); int k = 1; for (int i = 0; i < 3; ++i) { add#(p, k); } o += `${p.n} ${k},`;"},
				{"", "M# m; for (int i = 0; i < 3; ++i) { o += `${m.go(i)} ${m.add(i)},`; }"},
				{"", "for (int i = 0; i < 3; ++i) { C# a = C#(i); C# b(i + 1); o += `${a.n} ${b.n} ${C#(7).n},`; }"},
				{"", "int k = 1; for (int i = 0; i < 3; ++i) { o += `${S#::add(k)} ${k},`; }"},
				{"var g# = 0;", "int k = 1; for (int i = 0; i < 3; ++i) { o += `${g#(k)} ${k},`; }"}};
			auto each_site = [&](const std::string& text) {
				std::string result;
				for (char site = '0'; site < '8'; ++site) {
					for (const char c : text) { c == '#' ? result += site : c == '@' ? result += k_loop : result += c; }
					result += "\n";
				}
				return result;
			};
			for (size_t kind = 0; kind < k_forms.size(); ++kind) {
				const std::string& before = k_calls[kind].first;
				const std::string first = (before.find('#') == std::string::npos ? before + "\n" : each_site(before)) + each_site(k_forms[kind][0]);
				std::vector<std::string> steps = {first + "string run() { string o = \"\";\n" + each_site("{ " + k_calls[kind].second + " }") + "return o; }\nrun();"};
				for (int i = 1; i < (kind == 0 ? 43 : 13); ++i) { steps.push_back(each_site(k_forms[kind][i % 3]) + "run();"); }
				agree_over(steps);
			}
		});

		test("a_callee_declared_again_while_its_own_argument_runs", [this]() {
			// the site runs again inside the argument, so it lets go of the callee the outer call's probe fixed; the lambdas take freed memory
			const std::string source = R"(
				int f(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + 1000; }
				class C { int n = 1; C(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } n = s + 1000; } }
				class Q { int n = 1; int h(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + 1000; } }
				class D : Q { int m(int way) { return h(step(way, 2)); } }
				D d = D();
				void declare(int kind, string by) {
					if (kind == 0) { again("int f(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + " + by + "; }"); }
					if (kind == 1) { again("class C { int n = 1; C(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } n = s + " + by + "; } }"); }
					if (kind == 2) { again("class Q { int n = 1; int h(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + " + by + "; } }"); }
				}
				int call(int way, int kind) {
					if (kind == 0) { return f(step(way, kind)); }
					if (kind == 1) { C c = C(step(way, kind)); return c.n; }
					return d.m(way);
				}
				int step(int way, int kind) {
					if (way == 0) { return 1; }
					if (way == 12) { declare(kind, "2000"); }
					if (way == 14) { declare(kind, "3000"); }
					if (way == 16) { declare(kind, "4000"); }
					int got = call(way - 1, kind);
					array<var> fill = [];
					for (int i = 0; i < 50; ++i) { int z = i; fill.push([z](int k) { return k + z; }); }
					return got % 1000;
				}
				string run(int kind) { string o = ""; for (int way : [0, 1, 1, 12, 14, 16, 1]) { o += `${call(way, kind)} `; } return o; }
			)";
			for (int kind = 0; kind < 3; ++kind) { agree_over({source + "run(" + std::to_string(kind) + ");", "run(" + std::to_string(kind) + ");"}); }
		});

		test("a_method_or_a_static_is_looked_up_when_its_call_is_made", [this]() {
			// an argument changes the class: what the name gives then is called, or the name's own error raised. Each row's answers for the call that
			// waited and for the next one, per change (k_changes)
			static constexpr const char* k_original = "class Q { int n = 1; int h(int k) { return k + 1000; } static int s(int k) { return k + 1000; } }";
			struct change { std::string base, own; };
			const std::vector<change> k_changes = {
				{"", "int h(int k) override { return k + 2000; } static int s(int k) { return k + 2000; }"},
				{"class Q { int n = 1; int h(int k) { return k + 3000; } static int s(int k) { return k + 3000; } }", ""},
				{"class Q { int n = 1; int other() { return 1; } }", ""},
				{"class Q { int n = 1; static int h(int k) { return k + 6000; } int s(int k) { return k + 6000; } }", ""},
				{"class Q { int n = 1; function h = [](int k) { return k + 7000; }; static function s = [](int k) { return k + 7000; }; }", ""},
			};
			const std::string no_h = "[D has no member 'h'] ", no_super = "[parent class Q has no member 'h'] ", no_qs = "[class Q has no static member 's'] ", no_ds = "[class D has no static member 's'] ";
			struct row { std::string call; std::vector<std::string> answers; };
			const std::vector<row> k_rows = {
				{"h(step(way))", {"2009 2001 ", "3009 3001 ", no_h + "[Undefined variable 'h'] ", "6009 6001 ", "7009 7001 "}},
				{"[&]() -> int { return h(step(way)); }()", {"2009 2001 ", "3009 3001 ", no_h + "[Undefined variable 'h'] ", "6009 6001 ", "7009 7001 "}},
				{"h(step(way) - 1) + 1", {"2009 2001 ", "3009 3001 ", no_h + "[Undefined variable 'h'] ", "6009 6001 ", "7009 7001 "}},
				{"this.h(step(way))", {"2009 2001 ", "3009 3001 ", no_h + no_h, no_h + no_h, "7009 7001 "}},
				{"super::h(step(way))", {"1009 1001 ", "3009 3001 ", no_super + no_super, no_super + no_super, no_super + no_super}},
				{"s(step(way))", {"2009 2001 ", "3009 3001 ", no_qs + "[Undefined variable 's'] ", "6009 6001 ", "7009 7001 "}},
				{"Q::s(step(way))", {"1009 1001 ", "3009 3001 ", no_qs + no_qs, no_qs + no_qs, "7009 7001 "}},
				{"D::s(step(way))", {"2009 2001 ", "3009 3001 ", no_ds + no_ds, no_ds + no_ds, "7009 7001 "}},
			};
			std::string methods, calls;
			for (size_t i = 0; i < k_rows.size(); ++i) {
				methods += "int m" + std::to_string(i) + "(int way) { return " + k_rows[i].call + "; } ";
				calls += "if (row == " + std::to_string(i) + ") { return d.m" + std::to_string(i) + "(way); } ";
			}
			const std::string program = "D d = D(); string change = \"\"; bool resumes = false;\n"
				"coroutine int changer() { again(change); yield 1; return 0; }\n"
				"int step(int way) { if (way == 9) { if (resumes) { auto c = changer(); c.next(); } else { again(change); } } return way; }\n"
				"int call(int row, int way) { " + calls + "return 0; }\n"
				"string run(int row, array<int> ways) { string o = \"\"; for (int way : ways) { try { o += `${call(row, way)} `; } catch (e) { o += `[${e.message}] `; } } return o; }";
			for (const char* own : {"class D : Q { ", "class D : Q { private: int hidden = 0; public: "}) {   // a class with a private member asks who reads it
				const std::string original = std::string(k_original) + " " + own + methods + "}";
				for (int way = 0; way < k_ways; ++way) {
					auto eng = engine_for(way);
					eng->execute(original + "\n" + program + "\n0;");
					for (size_t c = 0; c < k_changes.size(); ++c) {
						const std::string change = k_changes[c].base.empty() ? own + methods + k_changes[c].own + " }" : k_changes[c].base;
						for (size_t r = 0; r < k_rows.size(); ++r) {
							for (int pass = 0; pass < 3; ++pass) {   // a first call, a warm site, and a warm site whose argument resumes a coroutine that makes the change
								eng->execute(original + " 0;");
								const std::string got = answer(*eng, "change = \"" + change + "\"; resumes = " + (pass == 2 ? "true" : "false") + "; run(" + std::to_string(r) + (pass == 0 ? ", [9, 1]);" : ", [1, 2, 3, 9, 1]);"));
								const std::string where = k_rows[r].call + ", change " + std::to_string(c) + ", pass " + std::to_string(pass) + ", " + way_name(way);
								check_eq((pass == 0 ? "" : "1001 1002 1003 ") + k_rows[r].answers[c], got, where);
							}
						}
					}
				}
			}
		});

		test("a_call_written_on_this_finds_what_the_class_has_as_it_is_made", [this]() {
			// the member the name gives after each change, or its error as `this.` words it, ahead of the one an argument raises where the read is
			std::vector<std::string> steps = {R"(
				class Q { int n = 1; int h(int k) { return k + 1000; } }
				string original = "class Q { int n = 1; int h(int k) { return k + 1000; } }"; string change = "";
				int step(int way) { if (way == 9) { again(change); } return way; }
				int raise(int way) { if (way == 9) { again(change); } if (way > 6) { throw `argument ${way}`; } return way; }
				class D : Q {
					int m0(int way) { return this.h(step(way)); } int m1(int way) { return h(step(way)); } int m2(int way) { return this.h(raise(way)); } int m3(int way) { return this.h(raise(step(way)) - 1) + 1; }
					int m4(int way) { return [&]() -> int { return this.h(step(way)); }(); } int m5(int way) { return [this, way]() -> int { return this.h(raise(way)); }(); }
				}
				D d = D();
				int call(int row, int way) {
					if (row == 0) { return d.m0(way); } if (row == 1) { return d.m1(way); } if (row == 2) { return d.m2(way); }
					if (row == 3) { return d.m3(way); } if (row == 4) { return d.m4(way); } return d.m5(way);
				}
				string run() {
					string o = "";
					for (int row = 0; row < 6; ++row) {
						for (array<int> ways : [[9, 1, 7, 1], [1, 2, 3, 9, 1, 7, 1], [1, 7, 1, 9, 7, 1]]) {
							again(original); o += `|${row}: `;
							for (int way : ways) { try { o += `${call(row, way)} `; } catch (e) { o += `[${e.message}] `; } }
						}
					}
					return o;
				}
				run();
			)"};
			for (const char* now : {"int other() { return 1; }", "int h(int k) { return k + 3000; }", "function h = [](int k) { return k + 7000; };", "int h = 5;", "function h = null;", "static int h(int k) { return k + 6000; }",
			                        "static function h = [](int k) { return k + 6500; };", "static int h = 4;", "private: int h(int k) { return k + 4000; }", "private: function h = [](int k) { return k + 4700; };",
			                        "private: static int h(int k) { return k + 4800; }", "function _get_h() { return [](int k) { return k + 5000; }; }", "function _get_h() { throw 'g'; }", "int h(int k, int j) { return k + j; }",
			                        "int h(int k) { return k + 8000; } int h(string s) { return 1; }", "int h(string k) { return 9; }"}) {
				steps.push_back("change = R\"(class Q { int n = 1; " + std::string(now) + " })\"; run();");
			}
			agree_over(steps);
		});

		test("a_reference_argument_behind_the_one_that_changed_the_class_binds_as_the_new_method_takes_it", [this]() {
			agree(R"(
				class Q { int n = 1; int h(int k, int a) { return k + a; } static int s(int k, int a) { return k + a; } }
				class D : Q {
					int bare(int way) { int x = 5; int r = h(step(way), x); return r * 100 + x; }
					int fixed(int way) { int x = 5; int r = s(step(way), x); return r * 100 + x; }
					int named(int way) { int x = 5; int r = Q::s(step(way), x); return r * 100 + x; }
				}
				D d = D();
				string original = "class Q { int n = 1; int h(int k, int a) { return k + a; } static int s(int k, int a) { return k + a; } }";
				int step(int way) { if (way == 9) { again("class Q { int n = 1; int h(int k, int& a) { a = 50; return k; } static int s(int k, int& a) { a = 60; return k; } }"); } return way; }
				string run() {
					string o = "";
					for (int kind = 0; kind < 3; ++kind) {
						again(original);
						for (int way : [1, 2, 9, 1]) { o += `${kind == 0 ? d.bare(way) : kind == 1 ? d.fixed(way) : d.named(way)} `; }
					}
					return o;
				}
				run();
			)", "605 705 950 150 605 705 960 160 605 705 960 160 ");
		});

		test("a_call_suspended_in_its_argument_looks_its_method_up_when_it_is_made", [this]() {
			struct row { std::string call, overridden, lost; };
			const std::vector<row> k_rows = {
				{"h", "2009", "[D has no member 'h']"}, {"s", "2009", "[class Q has no static member 's']"},
				{"super::h", "1009", "[parent class Q has no member 'h']"}, {"Q::s", "1009", "[class Q has no static member 's']"}, {"this.h", "2009", "[D has no member 'h']"},
			};
			const std::string base = "class Q { int n = 1; int h(int k) { return k + 1000; } static int s(int k) { return k + 1000; } }";
			for (const row& r : k_rows) {
				const std::string own = "class D : Q { coroutine int walk() { int got = " + r.call + "((yield 1) == null ? 9 : 0); yield got; return 0; } int asleep(int k) { return " + r.call + "(waited(k)); } ";
				const std::string program = base + " " + own + "} D d = D(); bool pausing = false; int waited(int k) { if (pausing) { pausing = false; sleep(1.0); } return k; }\n"
					"string run(string change) { auto w = d.walk(); string o = `${w.next()} `; again(change); try { o += `${w.next()}`; } catch (e) { o += `[${e.message}]`; } return o; }\n"
					"string through() { try { return `${d.asleep(9)}`; } catch (e) { return `[${e.message}]`; } }";
				for (const bool lost : {false, true}) {
					const std::string change = lost ? "class Q { int n = 1; int other() { return 1; } }" : own + "int h(int k) override { return k + 2000; } static int s(int k) { return k + 2000; } }";
					const std::string& expected = lost ? r.lost : r.overridden;
					for (int way = 0; way < k_ways; ++way) {
						const std::string where = r.call + (lost ? ", lost, " : ", overridden, ") + way_name(way);
						check_eq("1 " + expected, answer(*engine_for(way), program + "\nrun(\"" + change + "\");"), where);
						std::chrono::nanoseconds now = std::chrono::seconds(10);
						auto eng = engine_for(way);
						eng->time().source([&now] { return now; }, [&now] { return now; }, [&now](std::chrono::nanoseconds a_wait) { now += a_wait; });
						eng->execute(program + "\nthrough(); through(); through();");
						script_run waiting = eng->start("pausing = true; through();");
						check_true(waiting.state() == script_run::status::suspended, where);
						eng->execute(change + " 0;");
						now += std::chrono::seconds(2);
						waiting.resume();
						check_true(waiting.done(), where);
						check_eq(expected, waiting.result().value().as_string(), where + ", asleep");
					}
				}
			}
		});

		test("a_method_of_a_host_base_is_looked_up_when_its_call_is_made", [this]() {
			for (int way = 0; way < k_ways; ++way) {
				auto eng = engine_for(way);
				dynamic_binder<gauge>(*eng, "Gauge").constructor<>().method("read", &gauge::read).build();
				check_eq(std::string("1001 1002 1003 2009 2001 "), answer(*eng, R"(
					class M : Gauge { int m(int way) { return read(step(way)); } }
					M d = M();
					int step(int way) { if (way == 9) { again("class M : Gauge { int m(int way) { return read(step(way)); } int read(int k) override { return k + 2000; } }"); } return way; }
					string run() { string o = ""; for (int way : [1, 2, 3, 9, 1]) { o += `${d.m(way)} `; } return o; }
					run();
				)"), way_name(way));
			}
		});

		test("a_closure_made_at_each_pass_goes_with_its_pass", [this]() {
			agree(R"(
				string log = "";
				class P { int id = 0; P(int i) { id = i; } ~P() { log += `~${id} `; } }
				int apply(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						shared_ptr<P> p = make_shared<P>(i);
						auto c = [p](int k) { int t = 0; for (int j = 0; j < 2; ++j) { t += p.id + k; } return t; };
						s += c(1);
						log += `made${i} `;
					}
					log += "end ";
					return s;
				}
				var g = null;
				int through_a_global(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { shared_ptr<P> p = make_shared<P>(i + 10); g = [p](int k) { return p.id + k; }; s += g(1); log += `set${i} `; }
					g = null;
					log += "end ";
					return s;
				}
				string run() { int a = apply(3); int b = through_a_global(3); return `${a} ${b} ${log}`; }
				run();
			)", "12 36 made0 ~0 made1 ~1 made2 ~2 end set0 ~10 set1 ~11 set2 ~12 end ");
		});

		test("a_run_asleep_in_an_argument_calls_the_callee_it_began_with", [this]() {
			const std::string fill = "array<var> fill = []; for (int i = 0; i < 200; ++i) { int z = i; fill.push([z](int k) { return k + z; }); } ";
			for (int way = 0; way < k_ways; ++way) {
				std::chrono::nanoseconds now = std::chrono::seconds(10);
				auto eng = engine_for(way);
				eng->time().source([&now] { return now; }, [&now] { return now; }, [&now](std::chrono::nanoseconds a_wait) { now += a_wait; });
				eng->execute(R"(
					bool pausing = false;
					int waited(int k) { if (pausing) { pausing = false; sleep(1.0); } return k; }
					int f(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + 1000; }
					var g = to_string;
					string call(int k) { return `${f(waited(k))}`; }
					string through(int k) { return g(waited(k)); }
					call(1); call(2); call(3); through(1); through(2); through(3);
				)");
				script_run function = eng->start("pausing = true; call(4);");
				script_run host = eng->start("pausing = true; through(5);");
				check_true(function.state() == script_run::status::suspended && host.state() == script_run::status::suspended, way_name(way));
				for (int i = 0; i < 3; ++i) {
					const std::string by = std::to_string(2000 + i);
					eng->execute("int f(int k) { int s = 0; for (int i = 0; i < 2; ++i) { s += k; } return s + " + by + "; } g = [](int k) { return `g${k}`; }; " + fill + "0;");
					check_eq(std::to_string(2002 + i) + " g1", eng->execute("`${call(1)} ${through(1)}`;").as_string(), way_name(way));
				}
				now += std::chrono::seconds(2);
				function.resume();
				host.resume();
				check_true(function.done() && host.done(), way_name(way));
				check_eq(std::string("1008"), function.result().value().as_string(), way_name(way));
				check_eq(std::string("5"), host.result().value().as_string(), way_name(way));
			}
		});
	}

private:
	struct gauge {
		bool armed = false;
		int read(int k) const { return k + 1000; }
	};

	inline static const std::string k_takers = R"(
		class P { int v = 3; }
		class Q { int v = 0; Q(const P& p) { v = p.v; } }
		class B { int b = 0; B(const P& p) { b = p.v * 2; } }
		class D : B { D(const P& p) : B(p) {} }
		class M { int n = 1; int inner(int& j) { j += n; return j; } int outer(int& j) { int r = inner(j); for (int k = 0; k < 1; ++k) { r += j; } return r; } }
		class Many { string all = ""; Many(const P& p, const string& s, const float& x, const bool& on, const var& v, const array<int>& xs) { all = `${p.v}${s}${x}${on}${v}${xs.size()}`; } }
		void bump(int& n, int by) { for (int i = 0; i < 1; ++i) { n += by; } }
		int some(const P& p, int k = 2) { int r = 0; for (int i = 0; i < 1; ++i) { r += p.v * k; } return r; }
		int two(int k) { int r = 0; for (int i = 0; i < 2; ++i) { r += k; } return r; }
		int& same(int& j) { return j; }
	)";

	static constexpr int k_ways = 5;
	static const char* way_name(int way) {
		static constexpr const char* k_names[k_ways] = {"interpreter", "vm", "vm-reference in registers", "registers", "loops in registers"};
		return k_names[way];
	}
	static std::shared_ptr<engine> engine_for(int way) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way == 2) { eng->vm_reference_mode(true); }
		if (way >= 2) { jai::detail::engine_access::register_vm(*eng, true); }
		if (way == 4) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		eng->add_function("again", [host = eng.get()](const std::string& text) { host->execute(text); });   // a declaration reloaded while the script runs
		return eng;
	}
	static std::string answer(engine& eng, const std::string& source) {
		try {
			return eng.execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng.format_stack_trace();
		}
	}

	// the program's answer (a value, or its error and trace) is the interpreter's on every way the VM runs it
	void agree(const std::string& source, const std::string& expected = "") {
		if (!expected.empty()) { check_eq(expected, answer(*engine_for(0), source)); }
		agree_over({source});
	}

	// each step run in the engine the ones before it left, answering as the interpreter does (first 0) or as the shipped VM (1)
	void agree_over(const std::vector<std::string>& steps, int first = 0) {
		std::vector<std::string> oracle;
		auto interpreted = engine_for(first);
		for (const std::string& step : steps) {
			oracle.push_back(answer(*interpreted, step));
			check_true(oracle.back().find("parse failed") == std::string::npos && oracle.back().find("static check failed") == std::string::npos, oracle.back());
		}
		for (int way = first + 1; way < k_ways; ++way) {
			auto eng = engine_for(way);
			for (size_t i = 0; i < steps.size(); ++i) { check_eq(oracle[i], answer(*eng, steps[i]), std::string(way_name(way)) + ", step " + std::to_string(i)); }
		}
	}

	static std::string filled(std::string text, const std::string& mark, const std::string& with) {
		for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + with.size())) { text.replace(at, mark.size(), with); }
		return text;
	}

	// `body` over every kind of element an array holds: @T the element's type, @S a read of t, @O each change of the array and each statement of the kind,
	// @N its number, @X the array's values; its functions end in run@N, whose answers are compared
	void over_every_element(const std::string& body, bool counts = true) {
		struct kind { const char *type, *values, *others, *stored, *shown; std::vector<const char*> statements; };
		const std::vector<kind> kinds = {
			{"int", "[1, 2, 3]", "[4, 5, 6]", "9", "${t}", {"t = 9;", "t += 4;", "++t;", "t = t * 2 + 1;"}},
			{"float", "[1.5, 2.5, 3.5]", "[4.5, 5.5, 6.5]", "9.25", "${t}", {"t = 9;", "t -= 0.25;"}},
			{"bool", "[true, false, true]", "[false, false, true]", "true", "${t}", {"t = !t;"}},
			{"char", "['a', 'b', 'c']", "['x', 'y', 'z']", "'q'", "${t}", {"t = 'k';"}},
			{"string", "[\"one\", \"two\", \"six\"]", "[\"red\", \"tan\", \"sky\"]", "\"new\"", "${t}/${t.size()}", {"t = \"lit\";", "t += \"++\";"}},
			{"array<int>", "[[1, 2], [3, 4], [5, 6]]", "[[7, 8], [9, 1], [2, 3]]", "[40, 41]", "${t.size()}:${t[0]}", {"t[0] = 77;", "t.push(5);", "t = [6, 6, 6];", "t[1] += 3;", "array<int> c = t; c[0] = 99;"}},
			{"map<string, int>", "[{\"a\": 1}, {\"a\": 2}, {\"a\": 3}]", "[{\"a\": 4}, {\"a\": 5}, {\"a\": 6}]", "{\"a\": 60}", "${t.size()}:${t[\"a\"]}", {"t[\"b\"] = 3;", "t[\"a\"] += 5;", "t = {\"a\": 70, \"c\": 1};"}},
			{"var", "[1, \"two\", 3.5]", "[[1, 2], 'c', true]", "\"new\"", "${t}", {"t = 9;", "t = \"text\";", "t = [1, 2, 3];", "t += 1;", "t += \"!\";"}},
			{"P", "[P(1), P(2), P(3)]", "[P(4), P(5), P(6)]", "P(9)", "${t.v}:${t.get()}", {"t.v = 7;", "t.up();", "t = P(12);", "P c = t; c.v = 99;"}},
			{"N", "[N(1), N(2), N(3)]", "[N(4), N(5), N(6)]", "N(9)", "${t.v}:${t.get()}", {"t.v += 3;", "t.up();", "t = N(12);", "N c = t; c.v = 99;"}},
			{"shared_ptr<N>", "[make_shared<N>(1), make_shared<N>(2), make_shared<N>(3)]", "[make_shared<N>(4), make_shared<N>(5), make_shared<N>(6)]", "make_shared<N>(9)", "${t.v}:${t.get()}:${t.use_count()}", {"t.v = 7;", "t = make_shared<N>(12);", "shared_ptr<N> c = t; c.v = 99;"}},
			{"math::vec2", "[math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)]", "[math::vec2(7, 8), math::vec2(9, 1), math::vec2(2, 3)]", "math::vec2(4, 4)", "${t.x}:${t}", {"t.x = 7;", "t = math::vec2(8, 8);"}},
			{"Kind", "[Kind::a, Kind::b, Kind::c]", "[Kind::c, Kind::b, Kind::a]", "Kind::b", "${int(t)}", {"t = Kind::c;"}},
		};
		const std::vector<const char*> changes = {
			"", "xs[w] = @V;", "for (int g = 0; g < 9; ++g) { xs.push(@V); }", "xs.insert(0, @V);", "xs.erase(0);", "xs.pop();", "xs.clear();", "xs = ys;", "xs[w] = xs[0];", "other(xs, w);", "s += deeper(w);"};
		const std::string head = R"(
			string gone = "";
			class P { int v = 0; P(int n) { v = n; } int get() { return v * 2; } void up() { v = v + 1; } }
			class N { int v = 0; N(int n) { v = n; } ~N() { gone += `~${v}`; } int get() { return v * 2; } void up() { v = v + 1; } }
			enum Kind { a, b, c }
			array<@T> xs = @X; array<@T> ys = @Y;
			void other(array<@T>& a, int w) { a[w] = @V; }
			string shown(@T& t) { return `@S`; }
			string taken(@T t) { return `@S`; }
			string deeper(int w) { auto& t = xs[w]; xs.push(@V); return `@S`; }
		)";
		for (const kind& k : kinds) {
			std::string source = head, calls = "string all = \"\";";
			std::vector<const char*> statements = changes;
			statements.insert(statements.end(), k.statements.begin(), k.statements.end());
			for (size_t n = 0; n < statements.size(); ++n) {
				source += filled(filled(body, "@N", std::to_string(n)), "@O", statements[n]);
				calls += " all += run" + std::to_string(n) + "();";
			}
			source += calls + " all;";
			for (const auto& [mark, text] : {std::pair{"@T", k.type}, {"@X", k.values}, {"@Y", k.others}, {"@V", k.stored}, {"@S", k.shown}}) { source = filled(source, mark, text); }
			agree(counts ? source : filled(source, ":${t.use_count()}", ""));
		}
	}

	static const jai::vm::chunk* body_of(const script_value& named) {
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		return thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
	}

	// the fewest and the most arguments the function's plan binds where they stand (0xFF: none; -1: no call has asked for the plan)
	static std::pair<int, int> arguments_bound_by_table(engine& eng, const std::string& function) {
		const script_value named = eng.execute(function);
		const auto* body = body_of(named);
		if (!body || !body->entry_plan.built) { return {-1, -1}; }
		return {body->entry_plan.table.min_argc, body->entry_plan.table.argc};
	}

	// how many of the function's words place an argument once the program has run, every call a call: a copied function's words place none
	static size_t placed_words(const std::string& source, const std::string& function) { return words(source, function, "\tPLACE_ARG "); }

	static size_t words(const std::string& source, const std::string& function, const std::string& word) {
		auto eng = engine_for(4);
		jai::detail::engine_access::inline_forms(*eng, 1);
		(void)answer(*eng, source);
		const script_value named = eng->execute(function);
		const auto* body = body_of(named);
		if (!body || !body->reg_body) { return SIZE_MAX; }
		const std::string text = jai::vm::disassemble(*body->reg_body, jai::detail::engine_access::get_symbolizer(*eng));
		size_t found = 0;
		for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) { ++found; }
		return found;
	}
};

} // namespace jai::foundry::tests

using register_call_cost_tests = jai::foundry::tests::register_call_cost_tests;
FOUNDRY_REGISTER(register_call_cost_tests)
