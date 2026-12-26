#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/vm/reg_chunk.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace jai::foundry::tests {

// Class values in register form's calls: a body that declares some is called and left as any other, and what reflect::instances lists, a
// destructor sees and a reference names stays the interpreter's
class register_call_objects_tests : public suite {
public:
	register_call_objects_tests() : suite("Register Call Objects") {}

	void forge_tests() override {
		test("a_body_with_a_class_value_local_is_kept_by_every_kind_of_call_site", [this]() {
			auto program = [](const std::string& local, const std::string& read) {
				const std::string body = "(int b) { int r = 0; for (int i = 0; i < 1; ++i) { r += b; } if (b > 90) { " + local + " r += " + read + "; } return r; }";
				return "class P { int id = 0; P(int i) { id = i; } }\n"
				       "class C { int made = 0; C(int b) { for (int i = 0; i < 1; ++i) { made += b; } if (b > 90) { " + local + " made += " + read + "; } }\n"
				       "int m" + body + "\nint sibling(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += m(i + 85); } return s; } }\n"
				       "int plain" + body + R"(
					int calls(int n) {
						C c = C(1);
						function f = []()" + body.substr(1) + R"(;
						int s = 0;
						for (int i = 0; i < n; ++i) { C d = C(i + 85); s += d.made + plain(i + 85) + c.m(i + 85) + f(i + 85); }
						return s + c.sibling(n);
					}
					string run() { return `${calls(9)}`; }
					run();
				)";
			};
			const std::string with = program("P y = P(b);", "y.id"), without = program("int y = b;", "y");
			agree(with, "5385");
			const std::string calls = kept_sites(with, "calls");
			check_eq(kept_sites(without, "calls"), calls);
			for (const char kind : {'1', '3', '4', '5'}) { check_true(calls.find(kind) != std::string::npos, calls); }
		});

		test("objects_that_outlive_their_locals_are_listed_in_the_order_the_interpreter_lists_them", [this]() {
			const std::string source = R"(
				class P { int id = 0; P(int i) { id = i; } }
				string show(array<var> all) { string s = ""; for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "id")); } return s; }
				array<var> kept;
				void hold() { for (int i = 0; i < 1; ++i) { kept = reflect::instances("P"); } }
				string left(string name) { string s = `${name}:${show(reflect::instances("P"))}; `; kept = []; return s; }
				int two(int b, bool early) { P y = P(b); P z = P(b + 1); if (b % 10 == 0) { hold(); } if (early) { return y.id; } P w = P(b + 2); if (b % 10 == 5) { hold(); } return z.id + w.id; }
				P made(int b) { P z = P(b); P y = P(b + 1); if (b % 10 == 0) { hold(); } return y; }
				shared_ptr<P> handed(int b) { P z = P(b); shared_ptr<P> y = make_shared<P>(b + 1); if (b % 10 == 0) { hold(); } return y; }
				void nothing(int b) { P z = P(b); P y = P(b + 1); if (b % 10 == 0) { hold(); } }
				int down(int n) { P a = P(150 + n); int below = 0; if (n > 0) { below = down(n - 1); } else { hold(); } return a.id + below; }
				int thrower(int b) { P y = P(b); P z = P(b + 1); if (b % 10 == 0) { hold(); throw "x"; } return z.id; }
				class C {
					int made = 0;
					C(int b) { P y = P(b); P z = P(b + 1); if (b % 10 == 0) { hold(); } made = b; }
					int m(int b) { P y = P(b); P z = P(b + 1); if (b % 10 == 0) { hold(); } return y.id; }
					int sibling(int b) { int r = 0; for (int i = 0; i < 4; ++i) { r += m(b + i); } return r; }
				}
				string run() {
					string s = "";
					int sum = 0;
					function f = [](int b) { P y = P(b); P z = P(b + 1); if (b % 10 == 0) { hold(); } return y.id; };
					C c = C(1);
					for (int i = 7; i < 11; ++i) { sum += two(i, i % 2 == 0); }
					s += left("early");
					for (int i = 12; i < 16; ++i) { sum += two(i, false); }
					s += left("late");
					for (int i = 17; i < 21; ++i) { P r = made(i); sum += r.id; if (i == 20) { s += left("made"); } }
					for (int i = 27; i < 31; ++i) { shared_ptr<P> r = handed(i); sum += r.id; if (i == 30) { s += left("handed"); } }
					for (int i = 37; i < 41; ++i) { nothing(i); }
					s += left("nothing");
					for (int i = 0; i < 4; ++i) { sum += down(i); }
					s += left("down");
					for (int i = 57; i < 61; ++i) { try { sum += thrower(i); } catch (string e) { s += left("thrown " + e); } }
					for (int i = 67; i < 71; ++i) { C d = C(i); sum += d.made; }
					s += left("constructed");
					for (int i = 77; i < 81; ++i) { sum += c.m(i); }
					s += left("method");
					sum += c.sibling(87);
					s += left("sibling");
					for (int i = 97; i < 101; ++i) { sum += f(i); }
					s += left("closure");
					return s + `${sum}`;
				}
				run();
			)";
			agree(source, "early: 11 10; late: 17 16 15; made: 20 21; handed: 31 30; nothing: 41 40; down: 150 150 151 150 151 152 150 151 152 153; "
			              "thrown x: 61 60; constructed: 71 70; method: 81 80; sibling: 91 90; closure: 101 100; 3395");
			check_eq(size_t(2), words(source, "two", "VALUE_LEAVE"), "one ahead of each return");
			check_eq(size_t(1), words(source, "nothing", "VALUE_LEAVE"));
			check_eq(size_t(0), words(source, "hold", "VALUE_LEAVE"), "a body with no class value pays nothing");
		});

		test("a_by_value_loop_variable_is_a_class_local_only_where_its_elements_may_be_class_values", [this]() {
			const std::string source = R"(
				class P { int id = 0; P(int i) { id = i; } }
				array<P> ps = [P(8), P(9)];
				int numbers(array<int> xs) { int s = 0; for (auto x : xs) { s += x; } for (int x : xs) { s += x; } return s; }
				int text(string t) { int s = 0; for (auto c : t) { s += 1; } return s; }
				int entries(map<string, int> m) { int s = 0; for (auto p : m) { s += p.second; } for (auto [k, v] : m) { s += v; } return s; }
				int handles(array<shared_ptr<P>> ks) { int s = 0; for (auto k : ks) { s += k.id; } return s; }
				int spelled(int n) { int s = 0; for (P q : ps) { s += q.id; } return s; }
				int deduced(int n) { int s = 0; for (auto q : ps) { s += q.id; } return s; }
				string run() { string s = ""; for (int i = 0; i < 3; ++i) { s = `${numbers([1, 2])} ${text("abc")} ${entries({"a": 4})} ${handles([make_shared<P>(5)])} ${spelled(i)} ${deduced(i)}`; } return s; }
				run();
			)";
			agree(source, "6 3 8 5 17 17");
			for (const char* const function : {"numbers", "text", "entries", "handles"}) { check_eq(size_t(0), words(source, function, "VALUE_LEAVE"), function); }
			for (const char* const function : {"spelled", "deduced"}) { check_eq(size_t(1), words(source, function, "VALUE_LEAVE"), function); }
		});

		test("a_coroutines_class_locals_leave_and_die_where_it_ends", [this]() {
			agree(R"(
				string log = "";
				class P { int id = 0; P(int i) { id = i; } ~P() { log += ` ~${id}`; } }
				string show(array<var> all) { string s = ""; for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "id")); } return s; }
				array<var> kept;
				void hold() { for (int i = 0; i < 1; ++i) { kept = reflect::instances("P"); } }
				coroutine int gen(int b) { P y = P(b); P z = P(b + 1); hold(); yield y.id; P w = P(b + 2); if (b > 50) { hold(); } yield z.id; }
				string run() {
					string s = "";
					int sum = 0;
					for (int v : gen(50)) { sum += v; }
					s += show(reflect::instances("P"));
					kept = [];
					for (int v : gen(60)) { sum += v; }
					s += show(reflect::instances("P"));
					kept = [];
					return `${s} ${sum}${log}`;
				}
				run();
			)");
		});

		// Registers are the default, and a register body keeps no local's fields in frame cells and lends no views of them: no body has to stay out
		test("a_body_whose_locals_the_general_form_keeps_in_cells_has_objects_in_its_register_form", [this]() {
			const std::string source = R"(
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } V operator+(const V& o) { return V(x + o.x, y + o.y); } float dot(const V& o) { return x * o.x + y * o.y; } void bump() { x += 1.0; } }
				void push_x(V& v) { for (int i = 0; i < 1; ++i) { v.x += 10.0; } }
				string show(array<var> all) { string s = ""; for (int i = 0; i < all.size(); ++i) { s += " " + to_string(reflect::get(all[i], "x")); } return s; }
				array<var> kept;
				void hold() { for (int i = 0; i < 1; ++i) { kept = reflect::instances("V"); } }
				float body(float k) { V a = V(k, 1.0); V b = a + a; b.bump(); push_x(b); if (k > 38.0) { hold(); } return b.x + a.dot(b); }
				string run() { float s = 0.0; for (int i = 0; i < 40; ++i) { s += body(i * 1.0); } return `${s}${show(kept)} ${reflect::instances("V").size()}`; }
				run();
			)";
			agree(source, "51740.0 39.0 89.0 2");
			for (const int way : {1, 3, 4}) {
				auto eng = engine_for(way);
				(void)answer(*eng, source);
				const auto* body = body_of(*eng, "body");
				check_true(body != nullptr);
			}
			check_eq(size_t(1), words(source, "body", "VALUE_LEAVE"));
		});

		test("a_class_values_destructor_and_a_raise_at_the_exit_run_as_they_do_in_the_general_form", [this]() {
			agree(R"(
				string log = "";
				class D { int id = 0; D(int i) { id = i; } ~D() { log += ` ${id}`; } }
				int leaves(int n) { D a = D(n); D b = D(n + 1); for (int i = 0; i < 1; ++i) { D c = D(n + 2); log += "|"; if (n % 3 == 0) { return c.id; } } log += "."; return a.id + b.id; }
				D moved(int n) { D a = D(n); D b = D(n + 1); if (n % 2 == 0) { return a; } return b; }
				int copied(int n) { D a = D(n); D b = a; b.id += 100; return b.id; }
				int nested(int n) { D a = D(n); if (n == 0) { return 0; } int r = nested(n - 1); return r + a.id; }
				int stored(D& out, int n) { D a = D(n); D b = D(n + 1); out = b; return a.id; }
				int raises(int n) { D a = D(n); array<int> xs = [1, 2]; int r = xs[n]; return r + a.id; }
				string run() {
					int sum = 0;
					for (int i = 0; i < 5; ++i) { sum += leaves(i); }
					for (int i = 0; i < 4; ++i) { D r = moved(i); sum += r.id; }
					for (int i = 0; i < 3; ++i) { sum += copied(i); }
					sum += nested(4);
					D kept = D(900);
					for (int i = 0; i < 3; ++i) { sum += stored(kept, i); }
					for (int i = 0; i < 4; ++i) { try { sum += raises(i); } catch (var e) { log += " raised"; } }
					return `${sum}${log}`;
				}
				run();
			)");
		});

		test("a_class_local_called_through_a_hot_loop_a_tail_call_and_a_builtin_answers_alike", [this]() {
			agree(R"(
				class P { int id = 0; P(int i) { id = i; } int twice() { return id * 2; } }
				int hot(int n) { P p = P(n); int s = 0; for (int i = 0; i < 40; ++i) { s += p.id + i; p.id += 1; } return s + p.twice(); }
				int tail(int n, int sum) { P p = P(n); if (n == 0) { return sum; } return tail(n - 1, sum + p.twice()); }
				int through(var v) { P p = P(3); int r = 0; for (int i = 0; i < 1; ++i) { r += p.id; } return v == null ? r : r + v; }
				string run() {
					int sum = 0;
					for (int i = 0; i < 300; ++i) { sum += hot(i); }
					sum += tail(40, 0);
					array<int> xs = [1, 2, 3];
					xs.map([](int x) { P p = P(x); return p.twice(); });
					for (int i = 0; i < 4; ++i) { sum += through(i) + through(null); }
					return `${sum} ${xs[0]} ${xs[2]}`;
				}
				run();
			)");
		});

		test("a_method_called_on_an_element_finds_the_object_the_read_found", [this]() {
			const std::string source = R"(
				class A { int k = 1; A() {} A(int n) { k = n; } int v(int i) { int r = 0; for (int j = 0; j < 1; ++j) { r += k + i; } return r; } void add(int i) { for (int j = 0; j < 1; ++j) { k += i; } } int twice() { return k * 2; } }
				class B : A { B(int n) { k = n; } int v(int i) override { int r = 0; for (int j = 0; j < 1; ++j) { r += k * 100 + i; } return r; } }
				class C : A { C(int n) { k = n; } int v(int i) override { int r = 0; for (int j = 0; j < 1; ++j) { r += k * 1000 + i; } return r; } int twice() override { return k * 3; } }
				int same(int i) { return i; }
				int handles(array<shared_ptr<A>>& ks, const int& r) {
					int s = 0;
					array<int> xs = [7, 8];
					for (int i = 0; i < 12; ++i) {
						s += ks[i % 3].v(i);
						s += ks[i % 3].v(i + 1) + ks[i % 3].v(-i * 2) + ks[i % 3].v(xs[i % 2]) + ks[i % 3].twice();
						ks[i % 3].add(i % 2);
						s += ks[i % 3].v(same(i)) + ks[i % 3].v(r);
					}
					return s;
				}
				int values(array<A>& ps, float f) {
					int s = 0;
					for (int i = 0; i < 12; ++i) {
						s += ps[i % 3].v(i) + ps[i % 3].twice();
						ps[i % 3].add(i + 1);
						ps[(i + 1) % 3].k += f > 0.5 ? 1 : 0;
					}
					return s;
				}
				class Game {
					array<shared_ptr<A>> ks; array<A> ps; int n = 3;
					Game() { ks = [make_shared<A>(1), make_shared<B>(2), make_shared<C>(3)]; ps = [A(4), A(5), A(6)]; }
					int go() { int s = 0; for (int i = 0; i < 9; ++i) { s += ks[i % 3].v(n) + ps[i % 3].v(n + i); ps[i % 3].add(n); n += 1; } return s; }
				}
				int mixed(var all) { int s = 0; for (int i = 0; i < 9; ++i) { s += all[i % 3].v(i); all[i % 3].add(1); } return s; }
				string run() {
					array<shared_ptr<A>> ks = [make_shared<A>(1), make_shared<B>(2), make_shared<C>(3)];
					array<A> ps = [A(4), A(5), A(6)];
					A lone = A(9);
					array<var> all = [lone, make_shared<B>(2), make_shared<C>(3)];
					Game g = Game();
					return `${handles(ks, 5)} ${ks[0].k} ${ks[2].k} ${values(ps, 1.0)} ${ps[0].k} ${ps[1].k} ${ps[2].k} ${g.go()} ${g.ps[0].k} ${mixed(all)} ${lone.k}`;
				}
				run();
			)";
			agree(source);
			check_eq(size_t(6), receivers(source, "handles"), "an argument that calls, and one behind a reference, keep the element's place");
			check_eq(size_t(3), receivers(source, "values"));
			check_eq(size_t(3), receivers(source, "Game::go"), "a field's array, and fields as arguments");
		});

		test("an_element_receiver_whose_method_moves_it_stays_alive_and_ends_when_the_general_form_ends_it", [this]() {
			agree(R"(
				string log = "";
				class D {
					int id = 0;
					D(int i) { id = i; }
					~D() { log += ` ~${id}`; }
					int leave(array<shared_ptr<D>>& from, int i) { from.remove(i); log += ` left ${id}`; for (int j = 0; j < 1; ++j) { id += 100; } return id; }
					int replace(array<shared_ptr<D>>& from, int i) { from[i] = make_shared<D>(id + 10); log += ` was ${id}`; for (int j = 0; j < 1; ++j) { id += 100; } return id; }
					int drop(array<shared_ptr<D>>& from) { from.clear(); log += ` alone ${id}`; for (int j = 0; j < 1; ++j) { id += 100; } return id; }
				}
				class V {
					int id = 0;
					V(int i) { id = i; }
					int leave(array<V>& from, int i) { from.remove(i); for (int j = 0; j < 1; ++j) { id += 100; } return id; }
					int grow(array<V>& from) { for (int j = 0; j < 20; ++j) { from.push(V(j)); } id += 1000; return id; }
				}
				int handles(array<shared_ptr<D>>& ds) {
					int s = 0;
					for (int i = 0; i < 4; ++i) { s += ds[1].replace(ds, 1); log += "."; }
					for (int i = 0; i < 4; ++i) { s += ds[1].leave(ds, 1); log += "."; }
					for (int i = 0; i < 4; ++i) { ds.push(make_shared<D>(50 + i)); ds.push(make_shared<D>(60 + i)); s += ds[1].drop(ds); log += "."; }
					return s;
				}
				string values(array<V>& vs) {
					string s = "";
					for (int i = 0; i < 4; ++i) { s += ` ${vs[1].leave(vs, 1)}`; }
					for (int i = 0; i < 3; ++i) { s += ` ${vs[i].grow(vs)} ${vs[i].id}`; }
					return s;
				}
				string run() {
					array<shared_ptr<D>> ds = [];
					for (int i = 0; i < 6; ++i) { ds.push(make_shared<D>(i)); }
					array<V> vs = [];
					for (int i = 0; i < 8; ++i) { vs.push(V(i)); }
					int s = handles(ds);
					return `${s}${values(vs)}${log}`;
				}
				run();
			)");
		});

		// Each spelling at a site that already keeps the method for the class of the elements before it
		test("what_an_element_receiver_is_when_it_is_no_object_the_site_keeps", [this]() {
			agree(R"(
				class A { int k = 1; A() {} A(int n) { k = n; } int v(int i) { int r = 0; for (int j = 0; j < 1; ++j) { r += k + i; } return r; } private: int hidden(int i) { return k + i; } }
				class A1 : A { A1() { k = 11; } } class A2 : A { A2() { k = 12; } } class A3 : A { A3() { k = 13; } } class A4 : A { A4() { k = 14; } }
				class A5 : A { A5() { k = 15; } } class A6 : A { A6() { k = 16; } } class A7 : A { A7() { k = 17; } }
				class F { function v = [](int i) { return i * 1000; }; int k = 2; }
				class G { int n = 0; array<shared_ptr<A>> ks; int _get_n() { ks[0] = make_shared<A>(500); return 1; } G() { ks = [make_shared<A>(1)]; } int go() { int s = 0; for (int i = 0; i < 4; ++i) { s = s * 3 + ks[0].v(n); ks[0] = make_shared<A>(1); } return s; } }
				string each(array<var> all) { string s = ""; for (int i = 0; i < all.size(); ++i) { try { s += ` ${all[i].v(i)}`; } catch (var e) { s += ` [${e}]`; } } return s; }
				string nulls(array<shared_ptr<A>>& ks) { string s = ""; for (int i = 0; i < ks.size(); ++i) { try { s += ` ${ks[i].v(i)}`; } catch (var e) { s += ` [${e}]`; } } return s; }
				string handles(array<shared_ptr<A>>& ks) { string s = ""; for (int i = 0; i < 3; ++i) { s += ` ${ks[i].use_count()}${ks[i].v(i)}`; ks[i].reset(); s += ks[i] == null ? "-" : "+"; } return s; }
				string outside(array<shared_ptr<A>>& ks, int i) { try { return `${ks[i].v(i)}`; } catch (var e) { return `${e}`; } }
				array<shared_ptr<A>> made(int n) { return [make_shared<A>(n), make_shared<A>(n + 1)]; }
				int temporary() { int s = 0; for (int i = 0; i < 5; ++i) { s += made(i)[1].v(i); } return s; }
				string run() {
					A lone = A(7);
					array<var> all = [make_shared<A>(1), lone, make_shared<F>(), make_shared<A1>(), make_shared<A2>(), make_shared<A3>(), make_shared<A4>(), make_shared<A5>(), make_shared<A6>(), make_shared<A7>(), make_shared<A>(2), 5, null, "text", make_shared<F>(), make_shared<A7>()];
					string s = each(all) + each(all);
					array<shared_ptr<A>> gaps = [make_shared<A>(1), make_shared<A>(2), null, make_shared<A1>()];
					array<shared_ptr<A>> three = [make_shared<A>(1), make_shared<A>(2), make_shared<A>(3)];
					s += nulls(gaps) + handles(three);
					array<shared_ptr<A>> two = [make_shared<A>(1), make_shared<A>(2)];
					for (int i = 0; i < 4; ++i) { s += " " + outside(two, i); }
					G g = G();
					return s + ` ${temporary()} ${g.go()}`;
				}
				run();
			)");
		});

		test("a_temporary_containers_elements_end_where_the_general_form_ends_them", [this]() {
			agree(R"(
				string log = "";
				class D { int id = 0; D(int i) { id = i; } ~D() { log += ` ~${id}`; } int v(int i) { for (int j = 0; j < 1; ++j) { log += ` in${id}`; } return id + i; } int leaf() { return id; } }
				array<D> values(int n) { array<D> made = []; made.push(D(n)); made.push(D(n + 1)); return made; }
				array<shared_ptr<D>> handles(int n) { return [make_shared<D>(n), make_shared<D>(n + 1)]; }
				string run() {
					int s = 0;
					for (int i = 0; i < 4; ++i) { s += values(i * 10)[0].v(i); log += "."; s += handles(i * 10)[0].v(i); log += "."; s += handles(i * 10)[1].leaf(); log += "."; }
					return `${s}${log}`;
				}
				run();
			)");
		});

		test("an_element_receiver_after_its_class_is_defined_again", [this]() {
			const std::string program = R"(
				class P { int k = 1; P() {} P(int n) { k = n; } int score() { return k * 10; } int v(int i) { int r = 0; for (int j = 0; j < 1; ++j) { r += k + i; } return r; } }
				class Q : P { Q(int n) { k = n; } int score() override { return k * 100; } }
				array<P> ps = [P(1), P(2)];
				array<shared_ptr<P>> ks = [make_shared<P>(3), make_shared<Q>(4)];
				string go(int n) { int a = 0; int b = 0; int c = 0; for (int i = 0; i < n; ++i) { a += ps[i % 2].score(); b += ks[i % 2].score(); c += ks[i % 2].v(i + 1) + ps[i % 2].v(i); } return `${a} ${b} ${c}`; }
				go(9);
			)";
			agree_over({program, "go(9);",
			            "class P { int pad = 5; int k = 1; P() {} P(int n) { k = n; } int score() { return k * 1000 + pad; } int v(int i) { int r = 0; for (int j = 0; j < 1; ++j) { r += k * i + pad; } return r; } }\ngo(9);",
			            "go(9);",
			            "class Q : P { Q(int n) { k = n; } int v(int i) override { return -i; } }\ngo(9);",
			            "ks.push(make_shared<Q>(8)); ks.remove(0);\ngo(9);"});
		});

		test("a_leaf_runs_on_an_element_an_array_keeps_inline_through_a_reference_to_it", [this]() {
			const std::string source = R"(
				class P { int hp = 3; float w = 0.5; P() {} P(int n) { hp = n; } int score() { return hp * 2; } void hurt(int d) { hp -= d; } int near(const P& o) { return hp * o.hp; } }
				class Q : P { int more = 7; Q(int n) { hp = n; } }
				int named(array<P>& ps, int n) { int s = 0; for (int i = 0; i < n; ++i) { P& p = ps[i % 4]; s += p.score(); p.hurt(1); s += p.near(ps[(i + 1) % 4]) + p.score(); } return s; }
				int handed(P& p, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += p.score(); p.hurt(2); } return s; }
				int ranged(array<P>& ps) { int s = 0; for (P& p : ps) { s += p.score(); p.hurt(1); } return s; }
				int two(array<P>& ps, int n) { int s = 0; P& a = ps[0]; for (int i = 0; i < n; ++i) { P& b = ps[1 + i % 3]; s += a.near(b) + b.near(a); a.hurt(1); b.hurt(-1); s = s * 3 % 10007 + a.score() - b.score(); } return s; }
				int moved(array<P>& ps, int n) { int s = 0; P& a = ps[1]; for (int i = 0; i < n; ++i) { s = s * 3 % 10007 + a.score(); ps.insert(0, P(i)); a.hurt(1); if (i % 2 == 1) { ps.remove(0); } } return s; }
				class B { P p = P(3); P q = P(5); }
				int lives(B& o, array<shared_ptr<P>>& hs, map<string, P>& m, int n) { int s = 0; P& a = o.p; P& b = o.q; P& c = hs[1]; P& d = m["k"]; for (int i = 0; i < n; ++i) { s = (s + a.near(b) + b.near(c) + c.near(d) + d.near(a)) % 10007; a.hurt(1); d.hurt(-1); } return s; }
				int gap(const P& a, int k) { return a.hp + k; }
				int unsaid(array<P>& ps, array<shared_ptr<P>>& hs, map<string, P>& m, B& o, int n) {
					int s = 0; auto own = hs[0]; auto& f = o.p; auto& e = m["k"];
					for (auto& p : ps) { for (auto& h : hs) { for (int i = 0; i < n; ++i) { s = (s * 3 + gap(p, i) + gap(h, i) + gap(own, i) + gap(f, i) + gap(e, i)) % 10007; } } }
					return s;
				}
				int derived(array<shared_ptr<P>>& hs, int n) { int s = 0; auto own = hs[1]; P& named = hs[1]; for (int i = 0; i < n; ++i) { s = (s * 3 + gap(own, i) + gap(named, i)) % 10007; } return s; }
				string gone(array<P>& ps) { P& a = ps[1]; string s = ""; for (int i = 0; i < 4; ++i) { try { s += ` ${a.score()}`; } catch (var e) { s += ` [${e}]`; } if (i == 1) { ps.remove(1); } } return s; }
				string run() {
					array<P> ps = [P(10), P(20), P(30), P(40)];
					string s = `${named(ps, 40)} ${handed(ps[2], 9)} ${ranged(ps)} ${ranged(ps)} ${two(ps, 12)} ${moved(ps, 9)}`;
					array<shared_ptr<P>> held = [make_shared<P>(5), make_shared<Q>(6)];
					for (int i = 0; i < 6; ++i) { P& h = held[i % 2]; s += ` ${h.score()}`; h.hurt(1); }
					B o = B(); map<string, P> m = {"k": P(4)}; s += ` ${lives(o, held, m, 40)} ${o.p.hp} ${m["k"].hp}`; array<P> mixed = [P(30), Q(40)]; s += ` ${unsaid(ps, held, m, o, 9)} ${unsaid(mixed, held, m, o, 9)} ${derived(held, 9)}`;
					return s + gone(ps) + ` ${ps.size()} ${ps[0].hp} ${ps[1].hp}`;
				}
				run();
			)";
			agree(source);
			for (const char* const function : {"handed", "ranged", "two", "lives", "unsaid"}) {
				const std::string sites = kept_sites(source, function);
				check_true(!sites.empty() && sites.find_first_not_of("0 ") == std::string::npos, std::string(function) + ": " + sites);   // no leaf was left for its call
			}
		});
	}

private:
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

	// each step run in the engine the ones before it left
	void agree_over(const std::vector<std::string>& steps) {
		std::vector<std::string> oracle;
		auto interpreted = engine_for(0);
		for (const std::string& step : steps) {
			oracle.push_back(answer(*interpreted, step));
			check_true(oracle.back().find("parse failed") == std::string::npos && oracle.back().find("static check failed") == std::string::npos, oracle.back());
		}
		for (int way = 1; way < k_ways; ++way) {
			auto eng = engine_for(way);
			for (size_t i = 0; i < steps.size(); ++i) { check_eq(oracle[i], answer(*eng, steps[i]), std::string(way_name(way)) + ", step " + std::to_string(i)); }
		}
	}

	// a function's body by its name, a method's by Class::name
	static const jai::vm::chunk* body_of(engine& eng, const std::string& function) {
		if (const size_t at = function.find("::"); at != std::string::npos) {
			const auto cls = jai::detail::engine_access::get_class_definition(eng, function.substr(0, at));
			if (!cls) { return nullptr; }
			const script_value method = cls->get_method(jai::detail::engine_access::get_symbolizer(eng)->intern(function.substr(at + 2)), false);
			const auto* dispatch = method.is_function() ? method.as_function().target<script_method_dispatch>() : nullptr;
			return dispatch ? static_cast<const jai::vm::chunk*>(dispatch->body_cache.get()) : nullptr;
		}
		const script_value named = eng.execute(function);
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		return thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
	}

	// how many of the function's words are `word`
	static size_t words(const std::string& source, const std::string& function, const std::string& word) {
		auto eng = engine_for(4);
		(void)answer(*eng, source);
		const auto* body = body_of(*eng, function);
		if (!body || !body->reg_body) { return SIZE_MAX; }
		const std::string text = jai::vm::disassemble(*body->reg_body, jai::detail::engine_access::get_symbolizer(*eng));
		size_t found = 0;
		for (size_t at = text.find("\t" + word); at != std::string::npos; at = text.find("\t" + word, at + 1)) { ++found; }
		return found;
	}

	// how many of the function's element reads are a method call's receiver, which its arguments cannot move
	static size_t receivers(const std::string& source, const std::string& function) {
		auto eng = engine_for(4);
		(void)answer(*eng, source);
		const auto* body = body_of(*eng, function);
		if (!body || !body->reg_body) { return SIZE_MAX; }
		const auto& uses = body->reg_body->element_arguments;
		return static_cast<size_t>(std::count_if(uses.begin(), uses.end(), [](uint32_t use) { return (use & 0xFFu) == jai::vm::k_element_receiver; }));
	}

	// the kinds (reg_call_runtime::kind) of what the function's call sites hold once the program has run
	static std::string kept_sites(const std::string& source, const std::string& function) {
		auto eng = engine_for(4);
		(void)answer(*eng, source);
		const auto* body = body_of(*eng, function);
		std::string result;
		if (body && body->reg_body) { for (const auto& site : body->reg_body->call_runtime) { result += std::to_string(site.kind) + " "; } }
		return result;
	}
};

} // namespace jai::foundry::tests

using register_call_objects_tests = jai::foundry::tests::register_call_objects_tests;
FOUNDRY_REGISTER(register_call_objects_tests)
