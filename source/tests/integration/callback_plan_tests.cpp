#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <exception>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// A builtin's callback binds its arguments by the rows of its function's plan, as any call does (vm bind_callback_arguments): a typed
// primitive's storage, a by-value object's copy or its read-only alias, a T& parameter's place; the builtin hands each argument where it
// holds it. Every program prints what the interpreter prints
class callback_plan_tests : public suite {
public:
	callback_plan_tests() : suite("Callback Plans") {}

	struct outcome { std::string text; uint64_t aliases = 0; };

	std::shared_ptr<engine> plan_engine() {
		auto eng = make_engine();
		stdlib::register_all(*eng);
		return eng;
	}

	outcome run(const std::string& source, std::shared_ptr<engine> eng = nullptr) {
		if (!eng) { eng = plan_engine(); }
		outcome o;
		const uint64_t aliases = detail::engine_access::parameter_alias_binds(*eng);
		try { o.text = eng->execute(source).to_string(); } catch (const std::exception& e) { o.text = std::string("throw:") + e.what(); }
		o.aliases = detail::engine_access::parameter_alias_binds(*eng) - aliases;
		return o;
	}

	static const char* entities() {
		return R"(
			class Entity {
				int kind = 0;
				int hp = 0;
				Entity(int k, int h) { kind = k; hp = h; }
			}
			array<Entity> es;
			for (int i = 0; i < 12; ++i) { es.push(Entity(i % 3, i % 4)); }
		)";
	}

	void forge_tests() override {
		test("a_parameter_spelled_the_class_binds_the_element_by_its_alias_through_the_door", [this]() {
			const outcome o = run(std::string(entities()) + R"(
				int dead = es.remove_if((Entity e) => e.hp == 0);
				array<Entity> sorted = array::sort(es, (Entity a, Entity b) => a.kind != b.kind ? a.kind < b.kind : a.hp < b.hp);
				to_string(dead) + ":" + to_string(sorted[0].kind) + to_string(sorted[0].hp) + ":" + to_string(sorted[8].kind) + to_string(sorted[8].hp);
			)");
			check_eq(std::string("3:01:23"), o.text);
		});
		test("a_typed_class_parameter_copies_an_instance_of_another_class_and_a_writing_body", [this]() {
			check_eq(std::string("2:12:1"), run(R"(
				class A { int v = 1; }
				class B : A { int w = 2; }
				array<A> xs = [A(), B(), A()];
				int seen = 0;
				array<A> kept = array::filter(xs, (A a) => { a.v = 5; seen += a.v; return a.v == 5 && seen < 11; });
				to_string(kept.size()) + ":" + to_string(xs[0].v + xs[1].v + seen - 5) + ":" + to_string(kept[0].v);
			)").text);
		});
		test("a_var_parameter_over_two_classes_takes_each_classs_verdict", [this]() {
			const outcome o = run(R"(
				class P { int x = 1; }
				class Q { int x = 2; int y = 3; }
				array<var> xs;
				for (int i = 0; i < 10; ++i) { if (i % 2 == 0) { xs.push(P()); } else { xs.push(Q()); } }
				int total = xs.reduce((s, v) => s + v.x, 0);
				int n = xs.remove_if(v => v.x == 2);
				to_string(total) + ":" + to_string(n) + ":" + to_string(xs.size());
			)");
			check_eq(std::string("15:5:5"), o.text);
		});
		test("a_class_redefined_between_two_builtin_calls_takes_the_new_classs_verdict", [this]() {
			for (const bool counted : { false, true }) {
				auto eng = plan_engine();
				const outcome first = run(R"(
					int dropped = 0;
					class Unit { int hp = 0; Unit(int h) { hp = h; } }
					array<Unit> us;
					for (int i = 0; i < 6; ++i) { us.push(Unit(i % 3)); }
					int n = us.remove_if(u => u.hp == 0);
					to_string(n) + ":" + to_string(dropped);
				)", eng);
				check_eq(std::string("2:0"), first.text);
				const outcome second = run(R"(
					class Unit { int hp = 0; Unit(int h) { hp = h; } ~Unit() { dropped += 1; } }
					int before = dropped;
					int m = us.remove_if(u => u.hp == 1);
					to_string(m) + ":" + to_string(dropped - before) + ":" + to_string(us.size());
				)", eng);
				check_eq(std::string("2:6:2"), second.text);
				check_eq(uint64_t(0), second.aliases, "a class whose copies run a destructor is copied");
			}
		});
		test("a_reference_parameter_binds_the_builtins_reference_through_the_door", [this]() {
			const outcome o = run(R"(
				array<int> xs = [4, 1, 3];
				xs.for_each((int& x) => { x = x * 10; });
				xs.sort((const int& a, const int& b) => a < b);
				array<int> ys = array::map(xs, [](const int& x) -> int { return x + 1; });
				to_string(xs[0]) + "," + to_string(xs[1]) + "," + to_string(xs[2]) + ":" + to_string(ys[2]);
			)");
			check_eq(std::string("10,30,40:41"), o.text);
		});
		test("a_const_reference_predicate_over_class_values", [this]() {
			check_eq(std::string("9:1"), run(std::string(entities()) + R"(
				int dead = es.remove_if((const Entity& e) => e.hp == 0);
				int kind2 = 0;
				es.for_each((const Entity& e) => { if (e.kind == 2 && e.hp > 2) { kind2 += 1; } });
				to_string(es.size()) + ":" + to_string(kind2);
			)").text);
		});
		test("a_reference_the_rows_refuse_raises_the_general_binds_error", [this]() {
			check_eq(std::string("throw:Cannot pass int to parameter 's' of lambda (declared string&)"), run(R"(
				array<int> xs = [1, 2];
				xs.for_each((string& s) => { s = "x"; });
				"done";
			)").text);
		});
		test("a_throw_from_a_reference_callback_leaves_the_array_as_the_calls_before_wrote_it", [this]() {
			check_eq(std::string("boom:20,40,3"), run(R"(
				array<int> xs = [2, 4, 3];
				string caught = "";
				try { xs.for_each((int& x) => { if (x == 3) { throw "boom"; } x *= 10; }); } catch (string e) { caught = e; }
				caught + ":" + to_string(xs[0]) + "," + to_string(xs[1]) + "," + to_string(xs[2]);
			)").text);
		});
		test("each_call_copies_a_class_value_whose_destructor_runs_at_the_calls_end", [this]() {
			check_eq(std::string("6:6:3"), run(R"(
				int made = 0;
				int gone = 0;
				class Token {
					int v = 0;
					Token(int x) { v = x; }
					Token(const Token& o) { v = o.v; made += 1; }
					~Token() { gone += 1; }
				}
				array<Token> ts;
				for (int i = 0; i < 6; ++i) { ts.push(Token(i)); }
				int m0 = made;
				int g0 = gone;
				int n = ts.remove_if((Token t) => t.v % 2 == 1);
				to_string(made - m0) + ":" + to_string(gone - g0 - 3) + ":" + to_string(n);
			)").text);
		});
		test("a_typed_predicate_that_writes_its_array_keeps_the_copy_and_the_builtins_rules", [this]() {
			check_eq(std::string("2:2"), run(std::string(entities()) + R"(
				array<Entity> small = [Entity(1, 1), Entity(2, 0), Entity(0, 0)];
				int n = small.remove_if((Entity e) => { small.push(Entity(9, 9)); return e.hp == 0; });
				to_string(n) + ":" + to_string(small.size() + 1);
			)").text);
		});
		test("nested_sessions_over_typed_and_reference_parameters", [this]() {
			check_eq(std::string("6,15,24"), run(R"(
				array<array<int>> rows = [[3, 2, 1], [6, 5, 4], [9, 8, 7]];
				array<var> sums = array::map(rows, (array<int>& r) => { r.sort((const int& a, const int& b) => a < b); return r.reduce((int s, int x) => s + x, 0); });
				to_string(sums[0]) + "," + to_string(sums[1]) + "," + to_string(sums[2]);
			)").text);
		});
		test("a_handle_arguments_count_inside_a_callback_is_what_every_entry_gives", [this]() {
			check_eq(std::string("2222444233345454|-1"), run(R"(
				class T { int v = 1; }
				array<shared_ptr<T>> xs = [make_shared<T>(), make_shared<T>()];
				string out = "";
				xs.for_each(p => { out += to_string(p.use_count()); });
				array<shared_ptr<T>> ys = array::filter(xs, p => { out += to_string(p.use_count()); return true; });
				xs.sort((a, b) => { out += to_string(a.use_count()); return false; });
				int n = xs.remove_if(p => { out += to_string(p.use_count()); return false; });
				shared_ptr<T> acc = xs.reduce((s, p) => { out += to_string(s.use_count()) + to_string(p.use_count()); return p; }, make_shared<T>());
				map<string, shared_ptr<T>> m;
				m["a"] = xs[0];
				map<string, shared_ptr<T>> mf = map::filter(m, (k, v) => { out += to_string(v.use_count()); return true; });
				array<int> found = array::map(xs, p => { out += to_string(p.use_count()); return 1; });
				out += "|" + to_string(xs.find_index(p => { out += to_string(p.use_count()); return false; }));
				out;
			)").text);
			// a T& counts nowhere: what is seen are the array's, the builtin's own copies (remove_if lists what it keeps besides them) and a reduce's initial argument
			check_eq(std::string("11222223212123"), run(R"(
				class T { int v = 1; }
				array<shared_ptr<T>> xs = [make_shared<T>(), make_shared<T>()];
				string out = "";
				xs.for_each((const shared_ptr<T>& p) => { out += to_string(p.use_count()); });
				xs.sort((const shared_ptr<T>& a, const shared_ptr<T>& b) => { out += to_string(a.use_count()) + to_string(b.use_count()); return false; });
				int n = xs.remove_if((shared_ptr<T>& p) => { out += to_string(p.use_count()); return false; });
				int m = xs.remove_if((const T& p) => { out += to_string(xs[0].use_count()); return false; });
				shared_ptr<T> acc = xs.reduce((shared_ptr<T>& s, const shared_ptr<T>& p) => { out += to_string(s.use_count()) + to_string(p.use_count()); return p; }, make_shared<T>());
				int k = xs.reduce((int& s, shared_ptr<T> p) => { out += to_string(p.use_count()); return s; }, 0);
				out;
			)").text);
		});
		test("a_by_value_parameter_is_the_callbacks_own_whatever_it_writes", [this]() {
			check_eq(std::string(R"(752 truetrue2[8, 6, 4, 2][12, 9, 6, 3]1411|2p2 3p3 4p4 |1n1 3n3 4n4 
563 truetrue0[4, 6, 8][3, 9, 12]1200|2p2 3p3 4p4 |1n1 3n3 4n4 
[101, 102, 103, 4, "five", 106][101, 102, 103, 4, "five", 106]12)"), run(R"(
				class N { int v = 0; string n = ""; N(int x) { v = x; n = "n" + to_string(x); } N(const N& o) { v = o.v; n = o.n; } }
				class P { int v = 0; string n = ""; P(int x) { v = x; n = "p" + to_string(x); } }
				string out = "";
				array<P> ps; for (int i = 0; i < 4; ++i) { ps.push(P(4 - i)); }
				array<N> ns; for (int i = 0; i < 4; ++i) { ns.push(N(4 - i)); }
				string held(const array<P>& a) { string s = ""; for (const P& p : a) { s += to_string(p.v) + p.n + " "; } return s; }
				string held_n(const array<N>& a) { string s = ""; for (const N& p : a) { s += to_string(p.v) + p.n + " "; } return s; }
				for (int k = 0; k < 2; ++k) {
					int sum = 0;
					ps.for_each(p => { p.v = 90; p.n += "w"; sum += p.v; }); ps.for_each((P p, int i) => { p.v += i; sum += p.v; });
					ns.for_each(p => { p.v = 90; p.n += "w"; sum += p.v; }); ns.for_each((N p, int i) => { p.v += i; sum += p.v; });
					out += to_string(sum) + " " + to_string(ps.some(p => { p.v += 10; return p.v == 12; })) + to_string(ns.every((N p) => { p.v += 10; return p.v > 10; })) + to_string(ps.find_index((P p) => { p.v += 10; return p.v == 12; }));
					out += to_string(array::map(ps, p => { p.v *= 2; return p.v; })) + to_string(array::map(ns, (N p) => { p.v *= 3; return p.v; })) + to_string(ps.reduce((int s, P p) => { p.v += 1; return s + p.v; }, 0));
					ps.sort((a, b) => { a.v = -a.v; b.v = -b.v; return a.v > b.v; }); ns.sort((N a, N b) => { a.v = -a.v; b.v = -b.v; return a.v > b.v; });
					out += to_string(ps.remove_if(p => { p.v += 10; return p.v == 11; })) + to_string(ns.remove_if((N p) => { p.v += 10; return p.v == 12; })) + "|" + held(ps) + "|" + held_n(ns) + "\n";
				}
				array<var> mixed = [P(1), N(2), P(3), 4, "five", N(6)];
				for (int k = 0; k < 2; ++k) { out += to_string(array::map(mixed, m => { if (reflect::type_of(m) == "P" || reflect::type_of(m) == "N") { m.v += 100; return m.v; } return m; })); }
				out += to_string(mixed[0].v) + to_string(mixed[1].v);
				out;
			)").text);
		});
		test("an_argument_the_bind_refuses_leaves_the_others_with_the_builtin", [this]() {
			const std::string refused = "Cannot pass N to parameter 'm' of lambda (declared shared_ptr<M>)|";
			const std::string once = refused + refused + "1112|";
			check_eq(once + once, run(R"(
				class N { int v = 0; N(int x) { v = x; } }
				class M : N { M(int x) : super(x) {} }
				string out = "";
				array<shared_ptr<N>> a = [make_shared<N>(1), make_shared<M>(2)];
				for (int k = 0; k < 2; ++k) {
					try { a.reduce((shared_ptr<N> s, shared_ptr<M> m) => { out += "m" + to_string(m.v); return s; }, make_shared<N>(0)); } catch (e) { out += string(e) + "|"; }
					try { a.for_each((shared_ptr<M> m, int i) => { out += "f" + to_string(m.v); }); } catch (e) { out += string(e) + "|"; }
					out += to_string(a[0].use_count()) + to_string(a[1].use_count()) + to_string(a[0].v) + to_string(a[1].v) + "|";
				}
				out;
			)").text);
		});
		// a scalar goes over as its bits (vm bind_callback_arguments), whatever stands before or after it; what its row does not take as it is, the rows take then
		test("scalars_and_other_arguments_go_over_in_any_order", [this]() {
			const std::string turn = R"(["b0", "a1", "cc2"]1112bacc[3, 1, 2.5, 3, 'c', 5, true]74.37512Cannot pass string to parameter 'w' of lambda (declared int)Cannot pass string to parameter 'v' of lambda (declared int);)";
			check_eq(turn + turn, run(R"JAI(
				class P { int n = 0; P(int i) { n = i; } }
				string out = "";
				array<string> ws = ["b", "a", "cc"];
				array<var> mix = [3, "x", 2.5, null, 'c', [1, 2], true];
				for (int turn = 0; turn < 2; ++turn) {
					out += `${array::map(ws, [](string w, int at) { return `${w}${at}`; })}`;                      // the first argument is not a scalar, the second is
					out += `${ws.reduce([](int n, string w) { return n * 10 + w.size(); }, 1)}`;                    // the first is, the second not
					out += `${ws.reduce([](string all, string w) { all += w; return all; }, "")}`;
					out += `${array::map(mix, [](var v, int at) { return at % 2 == 0 ? v : at; })}`;                // each kind before a scalar
					out += `${mix.reduce([](int n, var v) { return n + 1; }, 0)}`;                                  // each kind after one
					out += `${[1, 2, 3].reduce([](float s, int v) { return s / 2 + v; }, 1)}`;                      // a number that widens, then one that stands
					array<P> ps = [P(2), P(1)];
					ps.sort([](const P& a, const P& b) { return a.n < b.n; });
					out += `${ps.reduce([](int n, const P& p) { return n * 10 + p.n; }, 0)}`;                       // a scalar before a reference
					try { ws.reduce([](string all, int w) { return all; }, "kept"); } catch (e) { out += `${e}`; }   // a handle over before the refusal
					try { mix.reduce([](int n, int v) { return n + v; }, 0); } catch (e) { out += `${e}`; }          // a scalar over before it
					out += ";";
				}
				out;
			)JAI").text);
		});
		// a var parameter takes a handle as it is pushed; a handle the bind refuses after it, or a value of another class, a weak_ptr or an array, is the
		// rows' own. Two turns, so that the second finds what the first left
		// a call refused for one argument gives every other back: nothing it looked at outlives its owner
		test("a_refused_reference_keeps_no_object_beside_a_text_or_a_handle", [this]() {
			struct row { const char* call; const char* expected; };
			static const row rows[] = {
				{ "us.for_each([](const Boss& b) {})", "!|~1" }, { "hs.for_each([](const Boss& b) {})", "!|~1" }, { "hs.for_each([](shared_ptr<Boss>& b) {})", "!|~1" },
				{ "hs.some([](const Boss& b, int i) { return true; })", "!|~1" }, { "gap.for_each([](const Unit& u) { LOG += \"u\"; })", "u!|~1" },
				{ "us.reduce([](string s, const Boss& b) { return s; }, \"a text that is longer than a small one\")", "!|~1" }, { "hs.reduce([](string s, shared_ptr<Boss>& b) { return s; }, \"t\")", "!|~1" },
				{ "us.reduce([](shared_ptr<Unit> h, const Boss& b) { return h; }, make_shared<Unit>(7))", "~7!|~1" }, { "hs.reduce([](shared_ptr<Unit> h, const Boss& b) { return h; }, make_shared<Unit>(7))", "~7!|~1" },
				{ "hs.reduce([](Unit& h, const Boss& b) { return h; }, make_shared<Unit>(7))", "~7!|~1" }, { "hs.reduce([](var h, const Boss& b) { return h; }, hs[0])", "!|~1" },
				{ "ms.remove_if([](string k, const Boss& b) { return true; })", "!|~1" },
			};
			for (const row& r : rows) {
				const std::string call = r.call, name = call.substr(0, call.find('.'));
				const std::string made = name == "us" ? "array<Unit> us; us.push(Unit(1));" : name == "hs" ? "array<shared_ptr<Unit>> hs = [make_shared<Unit>(1)];" :
					name == "gap" ? "array<shared_ptr<Unit>> gap = [make_shared<Unit>(1), null];" : "map<string, shared_ptr<Unit>> ms = {\"k\": make_shared<Unit>(1)};";
				check_eq(std::string(r.expected) + ";" + r.expected + ";", run("class Unit { int hp = 1; Unit(int n) { hp = n; } ~Unit() { LOG += \"~\" + string(hp); } } class Boss : Unit { Boss(int n) : super(n) {} } string LOG = \"\";\n"
					"void go() { " + made + " LOG = \"\"; try { " + call + "; } catch (e) { LOG += \"!\"; } LOG += \"|\"; }\ngo(); string all = LOG + \";\"; go(); all + LOG + \";\";").text, call);
			}
		});
		test("a_handle_goes_over_beside_every_other_argument", [this]() {
			const std::string turn = "truefalse12 566.5 ~7 22 81 ~8 111 ~43 ~41 ~42 111 k31 ~3 ~1 111 ~9 ~9 ~9 [\"Unit\", \"int\", \"string\", \"null\", \"Unit\", \"array\", \"Unit\", \"float\", \"function\"] [0, 1, 2, 3, 4, 5, 6, 7, 8] 81 ~9 [5, 2][0, 2] 1 32 ~6 Cannot pass Unit to parameter 'h' of lambda (declared int) Cannot pass Unit to parameter 'h' of lambda (declared string) 22 2 22;~2 ~5 \n";
			check_eq(turn + turn, run(R"JAI(
				class Base { int v = 0; Base(int x) { v = x; } }
				class Unit : Base { Unit(int x) : super(x) {} ~Unit() { LOG += `~${v} `; } }
				string LOG = "";
				string counts(const array<shared_ptr<Unit>>& hs) { string s = ""; for (const shared_ptr<Unit>& h : hs) { s += to_string(h.use_count()); } return s; }
				var pass(var x) { return x; }
				void turn() {
					array<shared_ptr<Unit>> hs = [make_shared<Unit>(3), make_shared<Unit>(1), make_shared<Unit>(2)];
					LOG += `${hs.some(h => h.v == 2)}${hs.every((var h) => h.v > 1)}${hs.find_index((shared_ptr<Unit> h) => h.v == 1)}${hs.find_index((shared_ptr<Base> h) => h.v == 2)} `;
					LOG += `${hs.reduce((s, h, i) => s + h.v * i, 0)}${hs.reduce((int s, var h, int i) => s + h.v * i, 1)}${hs.reduce((var s, shared_ptr<Base> h) => s + h.v, 0.5)} `;
					var last = hs.reduce((s, h) => h, make_shared<Unit>(7));
					LOG += `${last.v}${last.use_count()} `;
					last = hs.reduce((s, h) => s, make_shared<Unit>(8));
					LOG += `${last.v}${last.use_count()} `;
					last = null;
					LOG += counts(hs) + " ";
					hs.for_each(h => { h = make_shared<Unit>(h.v + 40); });
					LOG += counts(hs) + " ";
					hs.for_each((h, i) => { if (i == 0) { hs[0] = make_shared<Unit>(5); LOG += `k${h.v}${h.use_count()} `; } });
					LOG += `${hs.remove_if(h => h.v == 1)}` + counts(hs) + " ";
					array<var> mix = [hs[0], 4, "s", null, hs[1], [1, 2], Unit(9), 2.5, pass];
					LOG += `${array::map(mix, m => reflect::type_of(m))} ${array::map(mix, (var m, int i) => i)} ${mix.reduce((n, m) => n + (m == null ? 1 : 10), 0)} `;
					mix = [];
					array<weak_ptr<Unit>> ws = [hs[0], hs[1]];
					LOG += `${array::map(ws, w => w.lock().v)}${array::map(ws, (var w, int i) => w.lock().v * i)} `;
					map<string, shared_ptr<Unit>> m = {"a": hs[0], "b": hs[1]};
					LOG += `${map::filter(m, (var k, var h) => k == "a" && h.v == 5).size()} ` + counts(hs) + " ";
					try { hs.reduce((s, int h) => s, make_shared<Unit>(6)); } catch (e) { LOG += `${e} `; }
					try { hs.reduce((var s, string h) => s, hs[0]); } catch (e) { LOG += `${e} `; }
					LOG += counts(hs) + " ";
					try { hs.for_each(h => { if (h.v == 2) { throw h; } }); } catch (e) { LOG += `${e.v} `; }
					LOG += counts(hs) + ";";
				}
				for (int k = 0; k < 2; ++k) { turn(); LOG += "\n"; }
				LOG;
			)JAI").text);
		});
		test("a_reference_to_a_handle_goes_over_as_the_handle_it_names", [this]() {
			const std::string turn = "343 1121 1222 1322 1343 131 122 121 323 123 223 Unit2 int2 112 ~13 ~2 ~1 ~3 \n";
			check_eq(turn + turn, run(R"JAI(
				class Unit { int v = 0; Unit(int x) { v = x; } ~Unit() { LOG += `~${v} `; } }
				string LOG = "";
				void turn() {
					array<shared_ptr<Unit>> hs = [make_shared<Unit>(3), make_shared<Unit>(1), make_shared<Unit>(2)];
					shared_ptr<Unit> own = make_shared<Unit>(10);
					var r = hs.reduce([&](var s, var h) -> shared_ptr<Unit>& { LOG += `${s.v}${s.use_count()}${h.v} `; own.v += 1; return own; }, hs[0]);
					LOG += `${r.v}${r.use_count()}${own.use_count()} `;
					r = hs.reduce([&](s, h) -> shared_ptr<Unit>& { LOG += `${s.v}${s.use_count()}${h.v} `; s = h; return hs[1]; }, own);
					LOG += `${r.v}${r.use_count()}${own.use_count()} `;
					r = null;
					shared_ptr<Unit>& e = hs[0];
					auto grab = [&e]() { return e.v; };
					hs.for_each(h => { LOG += `${h.v}${h.use_count()}${grab()} `; h = null; });
					array<var> vs = [hs[2], 1];
					var& ve = vs[0];
					auto take = [&ve]() { return ve.v; };
					vs.for_each(x => { LOG += `${reflect::type_of(x)}${take()} `; x = 5; });
					LOG += `${hs[0].use_count()}${hs[1].use_count()}${hs[2].use_count()} `;
				}
				for (int k = 0; k < 2; ++k) { turn(); LOG += "\n"; }
				LOG;
			)JAI").text);
		});
		test("the_locals_a_callback_leaves_die_last_first_while_their_destructors_grow_the_stack", [this]() {
			check_eq(std::string("c0 b0 a0 c0 b0 a0 c0 b0 a0 [1, 2, 3]"), run(R"(
				string out = ""; int depth = 10;
				int deep(int n) { var a = n; var b = [n]; if (n == 0) { return 0; } return deep(n - 1) + b[0] - a; }
				class D { string t = ""; D(string s) { t = s; } ~D() { out += `${t}${deep(depth)} `; depth += 30; } }
				array<int> xs = [3, 1, 2];
				xs.sort([](int a, int b) { D first("a"); string s = `${depth}`; D second("b"); array<int> k = [a, b]; D third("c"); if (depth > 60) { depth = 5; } return a < b && s.size() + k.size() > 0; });
				out += `${xs}`;
				out;
			)").text);
		});
		// a pooled record keeps what its last frame wrote: a plain call's, a callback's, a frame's out of registers, a constructor's
		test("a_record_takes_every_kind_of_frame_in_turn", [this]() {
			check_eq(std::string(R"([1, 2, 4, 7, 9]-1 0 6[4, 9, 1, 2, 7][7, 9, 4, 2, 1][null, 1.5, 'a', true, "s"][0, 1, 2, 3, 4] 23.0181 2;[1, 2, 4, 7, 9]3 2 6[4, 9, 1, 2, 7][7, 9, 4, 2, 1][null, 1.5, 'a', true, "s"][0, 1, 2, 3, 4] 23.0182 2;[1, 2, 4, 7, 9]5 4 6[2, 7, 4, 9, 1][7, 9, 4, 2, 1][null, 1.5, 'a', true, "s"][0, 1, 2, 3, 4] 23.0183 2;)"), run(R"JAI(
				class P { int n = 0; P(int i) { n = i; } int twice() { return n * 2; } P(string s) { for (int i = 0; i < s.size(); ++i) { n += i; } } }
				int plain(int a) { return a + 1; }
				int tried(int a) { try { if (a % 3 == 0) { throw a; } for (int v : [a, 1]) { a += v; } } catch (e) { a -= 1; } return a; }
				var ends(var a) { if (a == 2) { return; } return a; }
				string f(int i) {
					array<int> xs = [4, 2, 9, 7, 1]; string r = ""; int k = plain(i);
					xs.sort([](int a, int b) { return a < b; }); r += `${xs}`;
					r += `${tried(i)} ${P(i).twice()} ${P("four").n}`;
					xs.sort([k](int a, int b) { return (a + k) % 5 < (b + k) % 5; }); r += `${xs}`;
					xs.sort([](int a, int b) { return tried(a) > plain(b); }); r += `${xs}`;
					array<var> vs = [2, 1.5, 'a', true, "s"]; r += `${array::map(vs, [](var v) { return ends(v); })}`;
					r += `${array::map(vs, [](var v, int at) { return at; })} ${xs.reduce([](float s, int v) { return s + v; }, 0)}`;
					try { xs.sort([](int a, int b) { if (a == 9) { throw P(a); } return a < b; }); } catch (e) { r += `${e.twice()}`; }
					return r + `${plain(i)} ${tried(3)};`;
				}
				string all = ""; for (int i = 0; i < 3; ++i) { all += f(i); } all;
			)JAI").text);
		});
		// A T& parameter names the element, the builtin's own copy of it or the handle's object where that stands (vm bind_callback_reference): each program runs
		// its calls twice, so that the rows a first bind left take the second
		test("a_reference_parameter_names_what_the_builtin_holds", [this]() {
			const std::string prelude = R"jai(
string SAID = ""; void say(string s) { SAID += s + "\n"; }
string LOG = "";
class Unit { int hp = 1; string tag = ""; Unit(int n) { hp = n; tag = "u" + string(n); } ~Unit() { LOG += "~" + string(hp); } int read() { return hp; } }
class Boss : Unit { int rage = 5; Boss(int n) : super(n) {} }
class V { int x = 0; float y = 0.5; V(int n) { x = n; } }
string show(const array<Unit>& us) { string s = ""; for (const Unit& u : us) { s += string(u.hp) + " "; } return s; }
array<Unit> units(int n) { array<Unit> us; for (int i = 0; i < n; ++i) { us.push(Unit(i + 1)); } return us; }
array<shared_ptr<Unit>> handles(int n) { array<shared_ptr<Unit>> us; for (int i = 0; i < n; ++i) { if (i % 3 == 2) { us.push(make_shared<Boss>(i + 1)); } else { us.push(make_shared<Unit>(i + 1)); } } return us; }
string hp_of(const array<shared_ptr<Unit>>& us) { string s = ""; for (const auto& u : us) { s += string(u.hp) + " "; } return s; }
)jai";
			const auto told = [&](const char* call, const std::string& source) {
				return run(prelude + source + "\n" + call + "(); say(LOG); " + call + "(); SAID;").text;
			};
			check_eq(std::string(R"x([6, 4, 9, 2]|[3.0, 1.0]|["b!", "a!", "a much longer text than any small one!"]|[4, 4, 4, 4]|1.5
63
true|true|6|3|a much longer text than any small one!
31|>b!a!a much longer text than any small one!|16|4
[9, 6, 4, 2]|["a much longer text than any small one!", "a!", "b!"]|[4, 4, 4, 4]
1|[6, 4, 2]|2|["a much longer text than any small one!?"]|0|[14, 14, 14, 14]
1|4
[3, 5, 7]
[[1, 2, 2], [3, 1]]|[3, 2]
[106, 104, 102]|[106, 104, 102]
...~3.vvvv
[6, 4, 9, 2]|[3.0, 1.0]|["b!", "a!", "a much longer text than any small one!"]|[4, 4, 4, 4]|1.5
63
true|true|6|3|a much longer text than any small one!
31|>b!a!a much longer text than any small one!|16|4
[9, 6, 4, 2]|["a much longer text than any small one!", "a!", "b!"]|[4, 4, 4, 4]
1|[6, 4, 2]|2|["a much longer text than any small one!?"]|0|[14, 14, 14, 14]
1|4
[3, 5, 7]
[[1, 2, 2], [3, 1]]|[3, 2]
[106, 104, 102]|[106, 104, 102]
)x"), told("values", R"jai(
void values() {
	array<int> a = [5, 3, 8, 1]; array<float> f = [1.5, 0.5]; array<string> t = ["b", "a", "a much longer text than any small one"]; array<var> v = [1, "two", Unit(3), 4.5]; array<V> vs; for (int i = 0; i < 4; ++i) { vs.push(V(4 - i)); }
	a.for_each([](int& x) { x += 1; }); f.for_each([](float& x) { x *= 2.0; }); t.for_each([](string& s) { s += "!"; }); vs.for_each([](V& p, int i) { p.x += i; p.y += 1.0; });
	say(to_string(a) + "|" + to_string(f) + "|" + to_string(t) + "|" + to_string(array::map(vs, (const V& p) => p.x)) + "|" + to_string(vs[0].y));
	int seen = 0; a.for_each([&seen](const int& x) { seen += x; }); t.for_each([&seen](const string& s) { seen += s.size(); }); say(to_string(seen));
	say(to_string(a.some((const int& x) => x == 9)) + "|" + to_string(a.every((const int& x) => x > 1)) + "|" + to_string(a.find((const int& x) => x > 5)) + "|" + to_string(a.find_index((const int& x, int i) => x == 2 && i == 3)) + "|" + to_string(t.find((const string& s) => s.size() > 9)));
	say(to_string(a.reduce([](int& acc, const int& x) { acc += x; return acc; }, 10)) + "|" + to_string(t.reduce([](string& acc, const string& s) { acc += s; return acc; }, ">")) + "|" + to_string(vs.reduce([](V& acc, const V& p) { acc.x += p.x; return acc; }).x) + "|" + to_string(vs[0].x));
	a.sort((const int& l, const int& r) => l > r); t.sort((const string& l, const string& r) => l < r); vs.sort((const V& l, const V& r) => l.x < r.x); say(to_string(a) + "|" + to_string(t) + "|" + to_string(array::map(vs, (const V& p) => p.x)));
	say(to_string(a.remove_if((const int& x) => x > 8)) + "|" + to_string(a) + "|" + to_string(t.remove_if([](string& s) { s += "?"; return s.size() < 4; })) + "|" + to_string(t) + "|" + to_string(vs.remove_if([](V& p) { p.x += 10; return p.x > 14; })) + "|" + to_string(array::map(vs, (const V& p) => p.x)));
	v.for_each([](var& x) { LOG += "."; x = string(1); }); v.for_each([](const var& x) { LOG += "v"; }); say(to_string(v[0]) + "|" + to_string(v.size()));
	var loose = [3, 1, 2]; loose.for_each([](var& x) { x = x * 2; }); loose.for_each([](int& x) { x += 1; }); loose.sort((const var& l, const var& r) => l < r); say(to_string(loose));
	array<array<int>> rows = [[1, 2], [3]]; rows.for_each([](array<int>& r) { r.push(r.size()); }); say(to_string(rows) + "|" + to_string(array::map(rows, (const array<int>& r) => r.size())));
	say(to_string(array::map(a, [](int& x) { x += 100; return x; })) + "|" + to_string(a));
}
)jai"), "numbers, texts, class values, vars and arrays, written and read");
			check_eq(std::string(R"x(2 3 4 5 |50 4 5 6 |false|false|true|3|-1
14|65|4065|[1, 1, 1, 1]|[2, 2, 2, 2]|[50, 4, 5, 6]
5 4 3 2 |50 6 5 4 
4 5 6 50 
6 5 4 3 |6 51 8 52 |false|true|true|1|1
18|117|4117|[1, 1, 1, 1]|[2, 2, 2, 2]|[6, 51, 8, 52]
6 5 4 3 |52 51 8 6 
6 8 51 52 
7 6 5 4 |8 10 52 54 |true|true|true|2|-1
22|124|4124|[1, 1, 1, 1]|[2, 2, 2, 2]|[8, 10, 52, 54]
7 6 5 4 |54 52 10 8 
8 10 52 54 
2|7 5 |2|8 10 
~1~2~3~4~3~7~53|~6~4~52~54|~10~8~5~7
2 3 4 5 |50 4 5 6 |false|false|true|3|-1
14|65|4065|[1, 1, 1, 1]|[2, 2, 2, 2]|[50, 4, 5, 6]
5 4 3 2 |50 6 5 4 
4 5 6 50 
6 5 4 3 |6 51 8 52 |false|true|true|1|1
18|117|4117|[1, 1, 1, 1]|[2, 2, 2, 2]|[6, 51, 8, 52]
6 5 4 3 |52 51 8 6 
6 8 51 52 
7 6 5 4 |8 10 52 54 |true|true|true|2|-1
22|124|4124|[1, 1, 1, 1]|[2, 2, 2, 2]|[8, 10, 52, 54]
7 6 5 4 |54 52 10 8 
8 10 52 54 
2|7 5 |2|8 10 
)x"), told("objects", R"jai(
void objects() {
	array<Unit> us = units(4); array<shared_ptr<Unit>> hs = handles(4);
	for (int k = 0; k < 3; ++k) {
		us.for_each([](Unit& u) { u.hp += 1; }); hs.for_each([](Unit& u) { u.hp += 1; }); hs.for_each([](shared_ptr<Unit>& u) { u.hp += 1; }); hs.for_each([k](shared_ptr<Unit>& u, int i) { if (i == k) { u = make_shared<Unit>(50 + k); } });
		say(to_string(show(us)) + "|" + to_string(hp_of(hs)) + "|" + to_string(us.some((const Unit& u) => u.hp > 6)) + "|" + to_string(hs.some((const Unit& u) => u.read() > 51)) + "|" + to_string(hs.every((const shared_ptr<Unit>& u) => u.hp > 1)) + "|" + to_string(us.find_index((const Unit& u) => u.read() == 5)) + "|" + to_string(hs.find_index((const Unit& u) => u.tag == "u51")));
		say(to_string(us.reduce([](int& acc, const Unit& u) { acc += u.hp; return acc; }, 0)) + "|" + to_string(hs.reduce([](int& acc, const Unit& u) { acc += u.hp; return acc; }, 0)) + "|" + to_string(hs.reduce((int acc, const shared_ptr<Unit>& u) => acc + u.hp + u.use_count() * 1000, 0)) + "|" + to_string(array::map(hs, (const shared_ptr<Unit>& u) => u.use_count())) + "|" + to_string(array::map(hs, (shared_ptr<Unit> u) => u.use_count())) + "|" + to_string(array::map(hs, (const Unit& u) => u.hp)));
		us.sort((const Unit& a, const Unit& b) => a.hp > b.hp); hs.sort((const Unit& a, const Unit& b) => a.hp > b.hp); say(to_string(show(us)) + "|" + to_string(hp_of(hs))); hs.sort((const shared_ptr<Unit>& a, const shared_ptr<Unit>& b) => a.hp < b.hp); say(to_string(hp_of(hs)));
	}
	LOG += "|"; say(to_string(us.remove_if((const Unit& u) => u.hp % 2 == 0)) + "|" + to_string(show(us)) + "|" + to_string(hs.remove_if((const Unit& u) => u.hp > 50)) + "|" + to_string(hp_of(hs))); LOG += "|";
}
)jai"), "class values and handles, read, written and replaced");
			check_eq(std::string(R"x(11,12,13,11 12 13 9 9 9 <Reference to a removed array element>|0
<Reference to a removed array element>s4s3s2s1i1i40i40|7 7 40 2 3 
6,7,<Reference to a removed array element>|[]
<Reference to a destroyed object>|77 2 3 
<Reference to a destroyed object>12<Reference to a removed array element>|0
4 3 2 1 6 4 3 1 
|2 4 5 
11,12,13,11 12 13 9 9 9 <Reference to a removed array element>|0
<Reference to a removed array element>s4s3s2s1i1i40i40|7 7 40 2 3 
6,7,<Reference to a removed array element>|[]
<Reference to a destroyed object>|77 2 3 
<Reference to a destroyed object>12<Reference to a removed array element>|0
4 3 2 1 6 4 3 1 
|2 4 5 
~1~2~3~9~9~9~9~9~9~13~12~11~1~2~3~1~1~2~3~4~3~2~1~2~3~1~2~3~4~7~7~1~3~2~77~3~2~1~8~8~8~3~2~1~1~2~3~4~3~2~40~7~7~1~2~3~4~1~3~4~6~5~5~3~1~2~3~4~5~4~2~1~2~3~9~9~9~9~9~9~13~12~11~1~2~3~1~1~2~3~4~3~2~1~2~3~1~2~3~4~7~7~1~3~2~77~3~2~1~8~8~8~3~2~1~1~2~3~4~3~2~40~7~7~1~2~3~4~1~3~4~6~5~5~3~1~2~3~4~5~4~2
11,12,13,11 12 13 9 9 9 <Reference to a removed array element>|0
<Reference to a removed array element>s4s3s2s1i1i40i40|7 7 40 2 3 
6,7,<Reference to a removed array element>|[]
<Reference to a destroyed object>|77 2 3 
<Reference to a destroyed object>12<Reference to a removed array element>|0
4 3 2 1 6 4 3 1 
|2 4 5 
11,12,13,11 12 13 9 9 9 <Reference to a removed array element>|0
<Reference to a removed array element>s4s3s2s1i1i40i40|7 7 40 2 3 
6,7,<Reference to a removed array element>|[]
<Reference to a destroyed object>|77 2 3 
<Reference to a destroyed object>12<Reference to a removed array element>|0
4 3 2 1 6 4 3 1 
|2 4 5 
)x"), told("changing", R"jai(
string told(var e) { return "<" + string(e) + ">"; }
void changing() {
	for (int k = 0; k < 2; ++k) {
		array<Unit> us = units(3); string s = "";
		us.for_each([&](Unit& u) { if (us.size() < 6) { us.push(Unit(9)); } u.hp += 10; s += string(u.hp) + ","; }); s += show(us);
		try { us.for_each([&](Unit& u) { us.clear(); s += string(u.hp); }); } catch (e) { s += told(e); } say(to_string(s) + "|" + to_string(us.size())); s = "";
		us = units(3); try { us.for_each([&](const Unit& u) { us.remove(0); s += string(u.hp); }); } catch (e) { s += told(e); }
		us = units(4); us.for_each([&](Unit& u) { us.sort((const Unit& a, const Unit& b) => a.hp > b.hp); s += "s" + string(u.hp); }); us = units(3); us.for_each([&](Unit& u) { if (us.size() < 5) { us.insert(0, Unit(7)); } s += "i" + string(u.hp); u.hp = 40; }); say(to_string(s) + "|" + to_string(show(us))); s = "";
		array<int> a = [1, 2, 3]; try { a.for_each([&](int& x) { a.push(4); x += 5; if (a.size() > 5) { a.clear(); } s += string(x) + ","; }); } catch (e) { s += told(e); } say(to_string(s) + "|" + to_string(a)); s = "";
		array<shared_ptr<Unit>> hs = handles(3); try { hs.for_each([&](const Unit& u) { hs[0] = make_shared<Unit>(77); s += string(u.hp) + ","; }); } catch (e) { s += told(e); } say(to_string(s) + "|" + to_string(hp_of(hs))); s = "";
		hs = handles(3); try { hs.for_each([&](const Unit& u) { hs.clear(); s += string(u.hp); }); } catch (e) { s += told(e); } hs = handles(3); try { hs.for_each([&](const shared_ptr<Unit>& u) { hs.push(make_shared<Unit>(8)); if (hs.size() > 5) { hs.clear(); } s += string(u.hp); }); } catch (e) { s += told(e); } say(to_string(s) + "|" + to_string(hs.size())); s = "";
		hs = handles(4); try { hs.sort([&](const Unit& p, const Unit& q) { hs.clear(); return p.hp > q.hp; }); } catch (e) { s += told(e); } s += hp_of(hs); us = units(4); try { us.sort([&](Unit& p, Unit& q) { us.clear(); p.hp += 1; return p.hp > q.hp; }); } catch (e) { s += told(e); } s += show(us); say(to_string(s));
		s = ""; us = units(4); try { us.remove_if([&](Unit& p) { if (us.size() == 4) { us.push(Unit(5)); } p.hp += 1; return p.hp == 3; }); } catch (e) { s += told(e); } say(to_string(s) + "|" + to_string(show(us)));
	}
}
)jai"), "the array changed by its own callback");
			check_eq(std::string(R"x(2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
~1~2~3~4~21~2~4~31~2~1~2~3~5~4~3~4~3~99~3~2~1~24~13~2~1~2~3~4~21~2~4~31~2~1~2~3~5~4~3~4~3~99~3~2~1~24~13~2~1~2~3~4~21~2~4~31~2~1~2~3~5~4~3~4~3~99~3~2~1~24~13~2
2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
2,21,4,2,31,4,2,41,4,3,4,|2 21 4 |2 31 4 |[2, 41, 4]|1 2 3 
!!!!!!!!!4,5,
2 3 4 |99 3 4 
!!!!!!!!!4,5,345
2at 3sort|2 13 24 
)x"), told("keeping", R"jai(
class Keep { function<int()> f; Unit u; Keep() : u(0) {} }
void keeping() {
	for (int k = 0; k < 3; ++k) {
		array<Unit> us = units(3); array<shared_ptr<Unit>> hs = handles(3); array<int> a = [1, 2, 3]; array<function<int()>> kept; string s = ""; array<Unit> copies;
		us.for_each([&](Unit& u) { kept.push([&u]() { u.hp += 1; return u.hp; }); copies.push(u); }); hs.for_each([&](Unit& u) { kept.push([&u]() { u.hp += 1; return u.hp; }); }); a.for_each([&](int& x) { kept.push([&x]() { x += 1; return x; }); }); a.sort([&](int& x, int& y) { if (kept.size() < 11) { kept.push([&x]() { x += 1; return x; }); } return x < y; });
		us[1].hp = 20; hs[1].hp = 30; a[1] = 40; for (auto& f : kept) { s += string(f()) + ","; } say(to_string(s) + "|" + to_string(show(us)) + "|" + to_string(hp_of(hs)) + "|" + to_string(a) + "|" + to_string(show(copies))); s = "";
		us.clear(); hs.clear(); a.clear(); for (auto& f : kept) { try { s += string(f()) + ","; } catch (e) { s += "!"; } } say(to_string(s));
		us = units(3); array<Unit> back = array::map(us, [](Unit& u) -> Unit& { u.hp += 1; return u; }); back[0].hp = 99; say(to_string(show(us)) + "|" + to_string(show(back))); array<Unit> cs = array::map(us, [](const Unit& u) { Unit c = u; c.hp += 1; return c; }); cs.for_each([&](const Unit& u) { s += string(u.hp); }); say(to_string(s)); s = "";
		try { us.for_each([&](const Unit& u) { if (u.hp == 3) { throw "at " + string(u.hp); } s += string(u.hp); }); } catch (string e) { s += e; } try { us.sort([](Unit& x, const Unit& y) { x.hp += 10; if (y.hp > 2) { throw "sort"; } return false; }); } catch (string e) { s += e; } say(to_string(s) + "|" + to_string(show(us)));
	}
}
)jai"), "what a callback keeps, returns and throws");
			check_eq(std::string(R"x([1, 2, 3]|[1, 2, 3]|true|false
truetrue3 4 5 |truetrue5 6 7 
8190|2125 4856 8193 |11 12 13 
2137 4865 8201 |11 12 13 
1|2
1|1
Reference target is null
Cannot pass float to parameter 'x' of lambda (declared int&)
Cannot pass string to parameter 'x' of lambda (declared int&)
Cannot pass Unit to parameter 'b' of lambda (declared Boss&)
~1~2~3~1~2~3~3~21hn~1~1~1~1~2~13~12~11~13~12~11~8201~4865~2137
[1, 2, 3]|[1, 2, 3]|true|false
truetrue3 4 5 |truetrue5 6 7 
8190|2125 4856 8193 |11 12 13 
2137 4865 8201 |11 12 13 
1|2
1|1
Reference target is null
Cannot pass float to parameter 'x' of lambda (declared int&)
Cannot pass string to parameter 'x' of lambda (declared int&)
Cannot pass Unit to parameter 'b' of lambda (declared Boss&)
)x"), told("passing", R"jai(
int over(const Unit& u) { return u.hp; } bool deep(const Unit& u, int n) { return n == 0 ? u.hp > 1 : deep(u, n - 1); }
class Judge { int limit = 2; array<Unit> us; bool above(const Unit& u) { return u.hp > limit; } void raise(Unit& u) { u.hp += limit; } static bool odd(const Unit& u) { return u.hp % 2 == 1; } string run() { string s = string(us.some((const Unit& u) => this.above(u))) + string(us.some(Judge::odd)); us.for_each([this](Unit& u) { raise(u); }); return s + show(us); } }
coroutine int walk(shared_ptr<Judge> j) { for (int i = 0; i < 3; ++i) { int sum = 0; j.us.for_each([&](Unit& u) { u.hp += 1; sum += u.hp; }); yield sum; } }
void passing() {
	array<Unit> us = units(3); array<shared_ptr<Unit>> hs = handles(3); say(to_string(array::map(us, over)) + "|" + to_string(array::map(hs, over)) + "|" + to_string(us.some((const Unit& u) => deep(u, 3))) + "|" + to_string(hs.every((const Unit& u) => deep(u, 2))));
	shared_ptr<Judge> j = make_shared<Judge>(); j.us = units(3); say(to_string(j.run()) + "|" + to_string(j.run())); var w = walk(j); var z = walk(j); int s = 0; us.for_each([&](Unit& u) { s += w.next() * 100 + z.next(); u.hp += s; }); say(to_string(s) + "|" + to_string(show(us)) + "|" + to_string(show(j.us)));
	us.for_each([&](const Unit& u) { us.for_each([&](Unit& v) { v.hp += u.hp % 7; hs.for_each([&](Unit& h) { h.hp += v.hp % 3; }); }); }); say(to_string(show(us)) + "|" + to_string(hp_of(hs)));
	map<string, Unit> m = {"a": Unit(1), "b": Unit(2)}; say(to_string(m.remove_if([](const string& k, Unit& u) { u.hp += 1; return u.hp == 3; })) + "|" + to_string(m["a"].hp)); map<int, shared_ptr<Unit>> mh = {1: make_shared<Unit>(1), 2: make_shared<Unit>(2)}; say(to_string(mh.remove_if((const int& k, const Unit& u) => u.hp == k && k == 2)) + "|" + to_string(mh.size()));
	array<shared_ptr<Unit>> gap = [make_shared<Unit>(1), null]; try { gap.for_each([](const Unit& u) { LOG += string(u.hp); }); } catch (e) { say(to_string(e)); } gap.for_each([](const shared_ptr<Unit>& u) { LOG += u == null ? "n" : "h"; });
	try { array<float> f = [1.5]; f.for_each([](int& x) { x = 2; }); } catch (e) { say(to_string(e)); } try { array<var> q = [1, "x"]; q.for_each([](int& x) { x += 1; }); } catch (e) { say(to_string(e)); } try { array<Unit> q = units(1); q.for_each([](const Boss& b) { say(to_string(b.rage)); }); } catch (e) { say(to_string(e)); }
}
)jai"), "handed on, nested, in coroutines, over maps, refused");
		});
		test("typed_and_reference_callbacks_around_parallel_regions", [this]() {
			check_eq(std::string("10:10:4:16"), run(R"(
				class Cell { int v = 0; Cell(int x) { v = x; } bool operator<(const Cell& o) { return v < o.v; } }
				int doubled(Cell c) { return c.v * 2; }
				array<Cell> cs;
				for (int k = 0; k < 8; ++k) { cs.push(Cell((k * 5) % 8)); }
				var made = parallel_transform(cs, doubled);
				array<array<Cell>> groups = [[Cell(3), Cell(1)], [Cell(2), Cell(0)]];
				parallel_for (auto& g : groups) { g.sort(); }
				int n = cs.remove_if((Cell c) => c.v % 2 == 0);
				int total = 0;
				cs.for_each((const Cell& c) => { total += c.v; });
				to_string(made[1]) + ":" + to_string(groups[0][0].v) + to_string(groups[1][0].v) + ":" + to_string(n) + ":" + to_string(total);
			)").text);
		});
	}
};

}

using callback_plan_tests = jai::foundry::tests::callback_plan_tests;
FOUNDRY_REGISTER(callback_plan_tests)
