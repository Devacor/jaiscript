#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// A statement's store into a field reached through objects and elements (reg_op::r_field_path_set): `a[i].f = v`, `o.items[i].pos.x op= v`,
// `++this.parts[i].hp`. Every program's answer is the interpreter's on the VM and in register form
class register_elem_field_tests : public suite {
public:
	register_elem_field_tests() : suite("Register Element Field Stores") {}

	void forge_tests() override {
		// every compound kind, both steps and a plain store, over an int, a float, a bool, a char and an enum field, under a parameter, a local,
		// a receiver's field, the receiver and a program's variable, with a slot, a literal and a computed subscript
		test("a_field_store_through_a_path_lands_where_the_field_lives", [this]() {
			check_stores({"ints", "floats", "others", "steps", "own", "program", "deep"}, R"(
				enum Tone { low, mid, high }
				class V { float x = 0.5; float y = 1.5; int n = 3; }
				class P { int n = 7; float x = 1.5; bool on = false; char c = 'a'; Tone tone = Tone::low; V pos = V(); int hp = 100; }
				class O { array<P> items; P one = P(); int pad = 0; }
				array<P> world; world.push(P()); world.push(P());
				P single = P();
				void ints(array<P>& ps, int i, int v) {
					ps[i].n = v; ps[i].n += v; ps[i].n -= 2; ps[i].n *= 3; ps[i].n /= 2; ps[i].n %= 100; ps[i].n &= 63; ps[i].n |= 9; ps[i].n ^= v; ps[i].n <<= 2; ps[i].n >>= 1;
				}
				void floats(array<P>& ps, int i, float v) {
					ps[i].x = v; ps[i].x += v; ps[i].x -= 0.25; ps[i].x *= 3; ps[i].x /= 2.0; ps[i].x += ps[0].n; ps[i].x = 4; ps[i].x -= 1;
				}
				void others(array<P>& ps, int i, bool b, char c, Tone t) { ps[i].on = b; ps[i].c = c; ps[i].tone = t; ps[0].on = !b; ps[0].c = 'q'; ps[0].tone = Tone::mid; }
				void steps(O& o, int i) { ++o.items[i].n; o.items[i].n++; --o.items[i].hp; o.items[i].hp--; o.one.n++; ++o.items[1].x; o.items[i + 0].n++; }
				class Fleet {
					array<P> parts; P lead = P(); array<shared_ptr<P>> crew; shared_ptr<P> chief = make_shared<P>();
					Fleet() { parts.push(P()); parts.push(P()); crew.push(make_shared<P>()); crew.push(chief); }
					void own(int i, int d) {
						parts[i].hp -= d; this.parts[i].hp -= d; crew[i].hp -= d; this.crew[1].n = d; lead.pos.x = 2.5; this.lead.pos.y += 1.0; chief.pos.n = d; this.lead.n = d;
					}
				}
				void program(int i, int d) { world[i].hp -= d; world[1].pos.x = 9.5; single.hp -= d; single.pos.n += d; }
				void deep(O& o, int i, float v) { o.items[i].pos.x = v; o.items[i].pos.y += v; o.one.pos.x -= v; o.items[1].pos.n = 11; o.one.pos.n *= 2; }
				string show(const P& p) { return `${p.n},${p.x},${p.on},${p.c},${p.tone},${p.hp},${p.pos.x},${p.pos.y},${p.pos.n}`; }
				string all() {
					array<P> ps; ps.push(P()); ps.push(P());
					O o = O(); o.items.push(P()); o.items.push(P());
					Fleet fleet = Fleet();
					string out = "";
					for (int r = 0; r < 5; r++) {
						for (int i = 0; i < 2; i++) {
							ints(ps, i, r + 5); floats(ps, i, 0.5 * r); others(ps, i, r % 2 == 0, 'b', Tone::high);
							steps(o, i); deep(o, i, 1.25); fleet.own(i, r); program(i, r + 1);
						}
						out += `${show(ps[0])} ${show(ps[1])} ${show(o.items[0])} ${show(o.items[1])} ${show(o.one)} `;
						out += `${show(fleet.parts[0])} ${show(fleet.parts[1])} ${show(fleet.lead)} ${show(fleet.crew[0])} ${show(fleet.crew[1])} ${show(world[0])} ${show(world[1])} ${show(single)}|`;
					}
					return out;
				}
				all();
			)");
		});

		// C++17's order: the right side first, then the path as it stands by then: the right side grows, shrinks, replaces and reorders the array,
		// moves the index and swaps the object the path goes through
		test("the_path_is_walked_after_the_right_side_ran", [this]() {
			check_stores({"grow", "swap", "moved", "handles", "whole"}, R"(
				class P { int n = 0; float x = 0.0; P() {} P(int a) { n = a; } }
				class Box { array<P> items; shared_ptr<P> held = make_shared<P>(1); P lone = P(5); }
				int grown(array<P>& ps, int k) { for (int j = 0; j < k; j++) { ps.push(P(j)); } return k; }
				int swapped(array<P>& ps) { ps.reverse(); return 50; }
				int bumped(int& i) { i++; return 7; }
				int rehung(Box& b) { b.held = make_shared<P>(30); return 4; }
				int emptied(Box& b) { array<P> fresh; fresh.push(P(8)); fresh.push(P(9)); b.items = fresh; b.lone = P(60); return 3; }
				void grow(array<P>& ps, int i) { ps[i].n = grown(ps, 20); ps[i].n += grown(ps, 3); ps[ps.size() - 1].n = grown(ps, 1); }
				void swap(array<P>& ps, int i) { ps[i].n = swapped(ps); ps[i].n += swapped(ps); }
				void moved(array<P>& ps) { int i = 0; ps[i].n = bumped(i); ps[i].n += bumped(i); }
				void handles(Box& b) { b.held.n = rehung(b); b.held.n += rehung(b); }
				void whole(Box& b, int i) { b.items[i].n += emptied(b); b.items[i].n = emptied(b); b.lone.n += emptied(b); }
				string show(const array<P>& ps) { string out = ""; for (const auto& p : ps) { out += `${p.n} `; } return out; }
				string all() {
					string out = "";
					for (int r = 0; r < 4; r++) {
						array<P> ps; ps.push(P(1)); ps.push(P(2)); ps.push(P(3));
						grow(ps, 1); out += show(ps); swap(ps, 1); swap(ps, 0); moved(ps); out += "/ " + show(ps);
						Box b = Box(); b.items.push(P(1)); b.items.push(P(2)); auto kept = b.held;
						handles(b); whole(b, 1); out += `${b.held.n} ${kept.n} ${show(b.items)} ${b.lone.n}|`;
					}
					return out;
				}
				all();
			)");
		});

		// the texts of an index out of range, a null on the way and a number on the way, at the round they appear under a path that ran before
		test("a_store_path_that_ends_early_raises_the_general_stores_text", [this]() {
			check_stores({"broken"}, R"(
				class V { int n = 3; float x = 0.5; }
				class M { shared_ptr<V> sp = make_shared<V>(); var any = V(); array<V> vs; V v = V(); }
				string broken(array<M>& ms, int i, int k) {
					string out = "";
					try { ms[i].v.n = 5; } catch (e) { out += `[${e}]`; }
					try { ms[i].v.n += 5; } catch (e) { out += `[${e}]`; }
					try { ms[i].sp.n = 6; } catch (e) { out += `[${e}]`; }
					try { ms[i].sp.n -= 1; } catch (e) { out += `[${e}]`; }
					try { ms[i].any.n = 7; } catch (e) { out += `[${e}]`; }
					try { ms[i].any.n++; } catch (e) { out += `[${e}]`; }
					try { ms[i].vs[k].x = 7.5; } catch (e) { out += `[${e}]`; }
					try { ms[i].vs[k].x *= 2.0; } catch (e) { out += `[${e}]`; }
					try { ms[k].vs[i].n = 1; } catch (e) { out += `[${e}]`; }
					return out;
				}
				string all() {
					array<M> ms; ms.push(M()); ms.push(M()); ms[0].vs.push(V()); ms[1].vs.push(V());
					string out = "";
					for (int r = 0; r < 6; r++) {
						if (r == 2) { ms[0].sp = null; ms[0].any = 5; }
						if (r == 3) { ms[0].any = "text"; ms[0].vs.clear(); }
						if (r == 4) { ms[0].any = V(); ms[0].sp = make_shared<V>(); }
						out += broken(ms, r % 2, 0) + broken(ms, r, -1) + broken(ms, 0, 9) + "|";
					}
					return out + `${ms[0].v.n} ${ms[0].sp.n} ${ms[1].vs[0].x}`;
				}
				all();
			)");
			for (const char* store : {"ps[i].n = 4;", "ps[i].n += 4;", "o.in.n = 4;", "++o.in.n;", "o.in.n -= g;"}) {   // uncaught: the error's own line and trace
				check_stores({"store"}, std::string(R"(
					class P { int n = 1; }
					class O { shared_ptr<P> in = make_shared<P>(); }
					void store(array<P>& ps, O& o, int i, int g) {
						)") + store + R"(
					}
					array<P> ps; ps.push(P()); O o = O();
					store(ps, o, 0, 2); store(ps, o, 0, 2);
					o.in = null;
					store(ps, o, 1, 2);
				)", true);
			}
		});

		// overflow, a zero divisor, a shift count and a compound whose result is another kind than the field's
		test("a_compound_that_does_not_fit_its_field_is_the_general_compound", [this]() {
			check_stores({"odd"}, R"(
				const int BIG = 9223372036854775807;
				class P { int n = 1; float x = 1.5; var v = 1; char c = 'a'; bool b = true; string s = "s"; }
				string odd(array<P>& ps, int i, int zero, float f) {
					string out = "";
					ps[i].n = BIG;
					try { ps[i].n += 1; } catch (e) { out += `[${e}]`; }
					try { ++ps[i].n; } catch (e) { out += `[${e}]`; }
					try { ps[i].n *= 2; } catch (e) { out += `[${e}]`; }
					try { ps[i].n /= zero; } catch (e) { out += `[${e}]`; }
					try { ps[i].n %= zero; } catch (e) { out += `[${e}]`; }
					try { ps[i].n <<= 70 + zero; } catch (e) { out += `[${e}]`; }
					out += `${ps[i].n} `;
					ps[i].n = 9;
					ps[i].v = 1; ps[i].v += f; out += `${ps[i].v} `; ps[i].v = 2; ps[i].v += 3; out += `${ps[i].v} `; ps[i].v = "t"; ps[i].v += "u"; out += `${ps[i].v} `;
					ps[i].v = true; ps[i].v = 'c'; out += `${ps[i].v} `; ps[i].v = f; ps[i].v *= 2; out += `${ps[i].v} `; ps[i].v = null; out += `${ps[i].v} `;
					ps[i].s = "abc"; ps[i].s += "d"; ps[i].s += 'e'; out += ps[i].s;
					ps[i].x = 9007199254740993; ps[i].x += zero; out += ` ${ps[i].x}`; ps[i].x /= zero; out += ` ${ps[i].x}|`;
					return out;
				}
				array<P> ps; ps.push(P()); ps.push(P());
				string all = "";
				for (int r = 0; r < 5; r++) { all += odd(ps, r % 2, 0, 0.5); }
				all;
			)");
			for (const char* store : {"ps[i].n = v;", "ps[i].x = v;", "ps[i].b = v;", "ps[i].n += v;", "ps[i].x -= v;", "ps[i].e = v;", "ps[i].s = v;", "ps[i].c = v;"}) {   // each kind into each field
				check_stores({"store"}, std::string(R"(
					enum E { a, b, c }
					class P { int n = 5; float x = 1.5; bool b = true; E e = E::a; string s = "s"; char c = 'x'; }
					var any(int k) { if (k == 0) { return 3; } if (k == 1) { return 2.5; } if (k == 2) { return true; } if (k == 3) { return 'q'; } if (k == 4) { return "text"; } if (k == 5) { return E::c; } if (k == 6) { return null; } return 2.0; }
					void store(array<P>& ps, int i, var v) { )") + store + R"( }
					array<P> ps; ps.push(P());
					string out = "";
					for (int r = 0; r < 3; r++) {
						for (int k = 0; k < 8; k++) {
							try { store(ps, 0, any(k)); } catch (e) { out += `[${e}]`; }
							out += `${ps[0].n} ${ps[0].x} ${ps[0].b} ${ps[0].e} ${ps[0].s} ${ps[0].c};`;
						}
					}
					out;
				)");
			}
		});

		// a setter, a getter, a field that is not public, a method's name and a static on the path are the general store's
		test("an_accessor_on_the_path_runs", [this]() {
			check_stores({"through"}, R"(
				string log = "";
				class G {
					int raw = 1;
					int _get_level() { log += "g"; return raw; }
					void _set_level(int v) { log += `s${v}`; raw = v * 2; }
					int plain = 0;
				}
				class H { private: int secret = 4; public: int open = 5; int peek() { return secret; } }
				class K { G g = G(); H h = H(); array<G> gs; }
				string through(K& k, int i, int v) {
					k.g.level = v; k.g.level += v; k.gs[i].level = v; ++k.gs[i].level; k.gs[i].plain = v; k.g.plain += v;
					k.h.open = v; k.h.open += v;
					return `${k.g.raw} ${k.gs[i].raw} ${k.gs[i].plain} ${k.g.plain} ${k.h.open} ${k.h.peek()}`;
				}
				K k = K(); k.gs.push(G()); k.gs.push(G());
				string out = "";
				for (int r = 0; r < 5; r++) { out += through(k, r % 2, r) + "|"; }
				out + log;
			)");
		});

		// one place, objects of several classes: a derived one, one that keeps the field elsewhere, one with a setter for it and one without it
		test("a_store_place_takes_objects_of_any_class", [this]() {
			check_stores({"hurt", "each"}, R"(
				string log = "";
				class A { int hp = 10; int tag = 0; }
				class B : A { int more = 1; }
				class C { string name = "c"; int hp = 20; int tag = 0; }
				class D { int raw = 0; int tag = 0; int _get_hp() { return raw; } void _set_hp(int v) { log += `${v},`; raw = v; } }
				class N { int tag = 0; }
				void hurt(var o, int d) { o.hp -= d; o.tag = d; }
				void each(array<var>& os, int i, int d) { os[i].hp -= d; os[i].tag += d; }
				array<var> os; os.push(A()); os.push(B()); os.push(C()); os.push(D()); os.push(N());
				string out = "";
				for (int r = 0; r < 6; r++) {
					for (int i = 0; i < 5; i++) {
						try { hurt(os[i], r); } catch (e) { out += `[${e}]`; }
						try { each(os, i, r); } catch (e) { out += `[${e}]`; }
						out += `${os[i].tag} `;
					}
				}
				out + `${os[0].hp} ${os[1].hp} ${os[2].hp} ${os[3].hp} ` + log;
			)");
		});

		// a reference to the element, one to its field, a handle to the object and a loop's reference see the store, and a copy does not
		test("a_held_reference_sees_the_store", [this]() {
			check_stores({"seen", "loops"}, R"(
				class V { float x = 0.0; int n = 1; }
				class P { int n = 0; V pos = V(); }
				string seen(array<P>& ps, array<shared_ptr<P>>& hs, int i) {
					P& element = ps[i]; int& field = ps[i].n; V& inner = ps[i].pos; P copy = ps[i]; auto handle = hs[i]; auto same = hs[1 - i];
					ps[i].n = 5; ps[i].n += 2; ps[i].pos.x = 1.5; ps[i].pos.n += 4;
					string out = `${element.n} ${field} ${inner.x} ${inner.n} ${copy.n} ${copy.pos.n} `;
					element.n = 9; element.pos.n += 1; inner.x += 1.0; field += 3;
					out += `${ps[i].n} ${ps[i].pos.n} ${ps[i].pos.x} ${field} `;
					hs[i].n += 3; hs[i].pos.x = 2.5; handle.n += 1; same.pos.n = 8;
					return out + `${handle.n} ${handle.pos.x} ${hs[i].n} ${hs[1 - i].pos.n} ${same.n}|`;
				}
				void loops(array<P>& ps, map<string, P>& named) {
					for (auto& p : ps) { p.n += 1; p.pos.x = 3.5; }
					for (auto& [k, p] : named) { p.n -= 1; p.pos.n += 2; }
					named["a"].pos.x = 6.5; named["a"].n += 4;
				}
				string all() {
					array<P> ps; ps.push(P()); ps.push(P());
					array<shared_ptr<P>> hs; hs.push(make_shared<P>()); hs.push(hs[0]);
					map<string, P> named; named["a"] = P(); named["b"] = P();
					string out = "";
					for (int r = 0; r < 4; r++) { out += seen(ps, hs, r % 2); loops(ps, named); }
					return out + `${ps[0].n} ${ps[1].pos.x} ${named["a"].n} ${named["a"].pos.x} ${named["b"].pos.n}`;
				}
				all();
			)");
		});

		// a class value's operator= and operator+=, its copy constructor and destructor run as the general store runs them; a handle, a text, an
		// array, a map and a function field take their values, the old one released when its last holder goes
		test("a_field_that_holds_more_than_a_number_is_stored_as_the_general_store_does", [this]() {
			check_stores({"values", "holders"}, R"(
				string log = "";
				class V {
					int n = 0;
					V() {} V(int a) { n = a; } V(const V& o) { n = o.n; log += "c"; } ~V() { log += `~${n}`; }
					V& operator=(const V& o) { n = o.n; log += "="; return this; }
					V& operator+=(const V& o) { n += o.n; log += "+"; return this; }
				}
				class W { int n = 0; W(int a) { n = a; } ~W() { log += `w${n}`; } W operator+(const W& o) { return W(n + o.n); } }
				class SubW : W { SubW(int a) : W(a) {} }
				class P { V v = V(1); shared_ptr<W> w = null; string s = "a"; array<int> xs = [1]; map<string, int> m; var any = null; weak_ptr<W> eye; }
				void values(array<P>& ps, int i, const V& v) { ps[i].v = v; ps[i].v += v; ps[i].v = V(7); }
				string holders(array<P>& ps, int i, string s) {
					auto kept = make_shared<W>(i + 10);
					ps[i].w = kept; ps[i].any = kept; ps[i].eye = kept; ps[i].w = make_shared<W>(i + 20); ps[i].w = make_shared<SubW>(i + 30); ps[i].w = null; ps[i].w = kept; ps[i].w = kept;
					ps[i].s = s; ps[i].s = s + "b"; ps[i].s = "lit"; ps[i].xs = [i, i + 1]; ps[i].xs = ps[0].xs; map<string, int> m; m["k"] = i; ps[i].m = m;
					ps[i].any = 5; ps[i].any = "t"; ps[i].any = [1, 2]; ps[i].any = W(i + 40); ps[i].any = null; ps[i].any = s;
					return `${kept.use_count()} ${ps[i].w.n} ${ps[i].s} ${ps[i].xs.size()} ${ps[i].m["k"]} ${ps[i].any} ${s}|`;
				}
				string all() {
					array<P> ps; ps.push(P()); ps.push(P());
					string out = "";
					for (int r = 0; r < 4; r++) { V v = V(r); values(ps, r % 2, v); out += holders(ps, r % 2, `s${r}`); log += "/"; }
					return out;
				}
				string out = all();
				out + log;
			)");
		});

		// a call's result has no storage to store into, and a container that is no array is subscripted by its own rule
		test("a_store_into_a_temporary_or_through_another_container_is_the_general_store", [this]() {
			check_stores({"run"}, R"(
				class V { int n = 1; float x = 0.5; }
				class Grid { array<V> cells; int asked = 0; V& operator[](int i) { asked++; return cells[i]; } }
				shared_ptr<V> shared = make_shared<V>();
				shared_ptr<V> give() { return shared; }
				string run(Grid& g, map<int, V>& m, array<array<V>>& rows, int i) {
					g[i].n = 4; g[i].n += 3; ++g[i].n; m[i].n = 5; m[i].x += 1.0; rows[i][1 - i].n = 6; rows[i][1 - i].x -= 2.0; rows[1][i].n++;
					give().n += 2; math::vec3 v = math::vec3(1.0, 2.0, 3.0); v.x = 5.0; v.y += 1.0;
					return `${g.cells[i].n} ${g.asked} ${m[i].n} ${m[i].x} ${rows[i][1 - i].n} ${rows[i][1 - i].x} ${rows[1][i].n} ${shared.n} ${v}|`;
				}
				Grid g = Grid(); g.cells.push(V()); g.cells.push(V());
				map<int, V> m; m[0] = V(); m[1] = V();
				array<array<V>> rows; for (int r = 0; r < 2; r++) { array<V> row; row.push(V()); row.push(V()); rows.push(row); }
				string out = "";
				for (int r = 0; r < 5; r++) { out += run(g, m, rows, r % 2); }
				out;
			)");
		});

		// what a reload changes under places that ran: the field at another slot, of another type, gone and back, and one with a setter
		test("a_reload_moves_the_field_under_a_store", [this]() {
			check_steps({
				R"(class V { int n = 1; float x = 0.5; }
					class P { int n = 1; V pos = V(); array<V> vs; }
					array<P> ps; ps.push(P()); ps.push(P()); ps[0].vs.push(V()); ps[1].vs.push(V());
					void hit(int i) { ps[i].n += 2; ps[i].pos.n = 5; ps[i].pos.x += 1.0; ps[i].vs[0].n++; ps[i].vs[0].x = 2.5; }
					string show() { return `${ps[0].n} ${ps[0].pos.n} ${ps[0].pos.x} ${ps[0].vs[0].n} ${ps[0].vs[0].x} ${ps[1].n}`; }
					hit(0); hit(0); hit(1); show();)",
				R"(class V { string pad = "p"; float x = 0.5; int n = 1; } hit(0); hit(1); show();)",
				R"(class V { string pad = "p"; float x = 0.5; float n = 1.5; } hit(0); hit(1); show();)",
				R"(class P { float more = 0.5; float n = 1.0; V pos = V(); array<V> vs; } hit(0); hit(0); show();)",
				R"(class V { float x = 0.5; int raw = 0; int _get_n() { return raw; } void _set_n(int v) { raw = v + 100; } } hit(0); hit(1); show();)",
				R"(class V { int n = 1; float x = 0.5; } hit(0); hit(0); hit(1); show();)",
				R"(void hit(int i) { ps[i].n += 3; ps[i].pos.n = 6; } hit(0); hit(1); show();)",
			});
		});

		// a worker stores into its own objects, and into an element its loop hands it, as the general store does
		test("a_worker_stores_through_a_path", [this]() {
			const std::string source = R"(
				class V { float x = 0.5; int n = 1; }
				class P { int n = 0; V pos = V(); array<V> vs; }
				void work(P& p, int k) { p.n += k; p.pos.x = k; p.pos.n -= k; p.vs[0].n = k; p.vs[0].x += 1.0; }
				array<P> ps; for (int i = 0; i < 64; i++) { P p = P(); p.vs.push(V()); ps.push(p); }
				work(ps[0], 1); work(ps[1], 1);
				for (int r = 0; r < 3; r++) { parallel_for (auto& p : ps) { for (int k = 0; k < 40; k++) { work(p, k); } P own = P(); own.vs.push(V()); work(own, 3); p.n += own.vs[0].n; } }
				string out = "";
				for (const auto& p : ps) { out += `${p.n} ${p.pos.x} ${p.pos.n} ${p.vs[0].n} ${p.vs[0].x};`; }
				out;
			)";
			check_stores({"work"}, source);
			check_stores({"work"}, R"(
				class V { int n = 1; }
				class P { int n = 0; shared_ptr<V> v = make_shared<V>(); }
				P shared = P();
				void work(P& p, int k) { p.n += k; p.v.n = k; }
				work(shared, 1); work(shared, 2);
				string out = "";
				try { parallel_for (int i = 0; i < 8; i++) { shared.n += i; } } catch (e) { out += `[${e}]`; }
				try { parallel_for (int i = 0; i < 8; i++) { shared.v.n = i; } } catch (e) { out += `[${e}]`; }
				out + `${shared.n} ${shared.v.n}`;
			)");
		});

		// a coroutine's body, a closure's captured objects and a recursive body store through the names they hold
		test("a_store_through_a_path_in_any_body", [this]() {
			check_stores({"climb"}, R"(
				class V { int n = 1; float x = 0.5; }
				class P { V pos = V(); array<V> vs; }
				void climb(P& p, int k) { p.pos.n += k; p.vs[0].n = k; if (k > 0) { climb(p, k - 1); } p.vs[0].n += k; p.pos.x -= 0.5; }
				string all() {
					P p = P(); p.vs.push(V()); auto shared = make_shared<P>(); shared.vs.push(V());
					auto add = [&p, shared](int k) { p.pos.n += k; p.vs[0].n -= k; shared.pos.n = k; shared.vs[0].x += 1.0; };
					string out = "";
					for (int r = 0; r < 4; r++) { climb(p, 5); add(r); out += `${p.pos.n} ${p.pos.x} ${p.vs[0].n} ${shared.pos.n} ${shared.vs[0].x}|`; }
					return out;
				}
				all();
			)");
		});

		// the listing: one instruction for each statement, its fallback the words the statement had
		test("a_field_store_through_a_path_is_one_instruction", [this]() {
			const std::string listing = listings(R"(
				class V { int n = 1; float x = 0.5; }
				class P { int n = 1; V pos = V(); array<V> vs; }
				void run(array<P>& ps, P& o, int i, int v) { ps[i].n = v; ps[i].pos.n += v; o.vs[i].x -= 1.5; ++o.pos.n; o.n = v; ps[2].vs[i].n *= v; }
				array<P> ps; for (int i = 0; i < 3; i++) { P p = P(); p.vs.push(V()); ps.push(p); }
				run(ps, ps[0], 0, 3); "";
			)", {"run"});
			for (const char* text : {"FIELD_PATH_SET s0[s2].n = ", "FIELD_PATH_SET s0[s2].pos.n += ", "FIELD_PATH_SET s1.vs[s2].x -= ", "FIELD_PATH_SET s1.pos.n += ", "FIELD_PATH_SET s1.n = ", "FIELD_PATH_SET s0[2].vs[s2].n *= "}) {
				check_true(listing.find(text) != std::string::npos, std::string(text) + " in " + listing);
			}
		});

		// a breakpoint on each store stops there once a pass, and the store runs once
		test("a_debugger_stops_at_each_store", [this]() {
			auto eng = on(backend_type::vm, true, true);
			eng->execute("class V {\n int n = 1;\n}\nclass P {\n V pos = V();\n array<V> vs;\n}\nint walk(P& p, int i) {\n p.pos.n = i;\n p.vs[0].n += i;\n ++p.vs[0].n;\n return p.pos.n * 100 + p.vs[0].n;\n}\nP p = P();\np.vs.push(V());\n");
			check_eq(int64_t{304}, eng->execute("walk(p, 1); walk(p, 3) - 3;").as_int());
			auto& dbg = eng->debugger();
			std::mutex m;
			std::condition_variable cv;
			std::vector<int> lines;
			dbg.set_on_stopped([&](const jai::debug::stop_info& stop) {
				const std::lock_guard<std::mutex> held(m);
				lines.push_back(stop.line);
				cv.notify_all();
			});
			dbg.set_breakpoints("<script>", {9, 10, 11});
			dbg.set_enabled(true);
			int64_t result = 0;
			std::thread run([&] { result = eng->execute("walk(p, 5);").as_int(); });
			for (size_t stop = 1; stop <= 3; ++stop) {
				std::unique_lock<std::mutex> held(m);
				check_true(cv.wait_for(held, std::chrono::seconds(5), [&] { return lines.size() >= stop; }), "the breakpoint on a store stops");
				held.unlock();
				dbg.resume();
			}
			run.join();
			dbg.set_enabled(false);
			check_true(lines == std::vector<int>{9, 10, 11}, "one stop at each store");
			check_eq(int64_t{513}, result);
		});
	}

private:
	static std::string answer(engine& eng, const std::string& source) {
		try {
			return eng.execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string("raised: ") + error.what() + "\n" + eng.format_stack_trace();
		}
	}

	std::shared_ptr<engine> on(backend_type backend, bool registers, bool loops) {
		auto eng = make_default_engine();
		eng->set_backend(backend);
		if (registers) { jai::detail::engine_access::register_vm(*eng, true); }
		if (loops) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		return eng;
	}

	// source's answer is the interpreter's on the VM, in register form, and in register form with every loop kept there; each of functions holds
	// the instruction. raises: the program ends in an error
	void check_stores(const std::vector<std::string>& functions, const std::string& source, bool raises = false) {
		const std::string expected = answer(*on(backend_type::interpreter, false, false), source);
		check_eq(raises, expected.find("raised: ") == 0, "the oracle's answer: " + expected);
		check_eq(expected, answer(*on(backend_type::vm, false, false), source), "the vm");
		check_eq(expected, answer(*on(backend_type::vm, true, false), source), "register form");
		check_eq(expected, answer(*on(backend_type::vm, true, true), source), "loops in registers");
		for (const std::string& function : functions) {
			const std::string listing = listings(source, {function});
			check_true(listing.find("FIELD_PATH_SET") != std::string::npos, function + " stores through a path in one instruction: " + listing);
		}
	}

	// the steps in turn in one engine, on the interpreter and on each form of the VM
	void check_steps(const std::vector<std::string>& steps) {
		auto answers = [&](const std::shared_ptr<engine>& eng) {
			std::vector<std::string> out;
			for (const std::string& step : steps) { out.push_back(answer(*eng, step)); }
			return out;
		};
		const std::vector<std::string> expected = answers(on(backend_type::interpreter, false, false));
		for (const auto& [registers, loops] : std::vector<std::pair<bool, bool>>{{false, false}, {true, false}, {true, true}}) {
			const std::vector<std::string> got = answers(on(backend_type::vm, registers, loops));
			for (size_t i = 0; i < steps.size(); ++i) { check_eq(expected[i], got[i], "step " + std::to_string(i) + (registers ? loops ? " loops in registers" : " register form" : " the vm")); }
		}
	}

	// the register listings of functions once source ran, its error left aside
	std::string listings(const std::string& source, const std::vector<std::string>& functions) {
		auto eng = on(backend_type::vm, true, true);
		std::string found;
		eng->disassembly_sink([&](const std::string& listing, const std::string&) {
			for (const std::string& function : functions) {
				const size_t at = listing.find("== reg " + function + " (");
				if (at == std::string::npos) { continue; }
				const size_t end = listing.find("\n== ", at + 1);
				found += listing.substr(at, end == std::string::npos ? end : end - at);
			}
		});
		answer(*eng, source);
		return found;
	}
};

} // namespace jai::foundry::tests

using register_elem_field_tests = jai::foundry::tests::register_elem_field_tests;
FOUNDRY_REGISTER(register_elem_field_tests)
