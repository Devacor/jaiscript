#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

// A function whose lambda takes a local by reference: only that local lives in a cell, the rest of the body runs as it would without the
// lambda, and a captured local dies at its turn as any local does, unless a closure that can still run holds it
namespace jai::foundry::tests {
class register_shared_cell_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_shared_cell_tests() : suite("Register Shared Cells") {}

	void forge_tests() override {
		test("a_lambda_that_takes_a_local_by_reference_leaves_the_rest_of_its_function_as_it_was", [this]() {
			const std::string source = R"(
				int mix(int a, int b) { return (a * 31 + b) & 65535; }
				int before(int n) { int k = 0; auto f = [&k](int d) { k += d; }; int s = 0; for (int i = 0; i < n; ++i) { s = mix(i, s); } f(1); return s + k; }
				int after(int n) { int k = 0; int s = 0; for (int i = 0; i < n; ++i) { s = mix(i, s); } auto f = [&k](int d) { k += d; }; f(1); return s + k; }
				int whole(int n) { int k = 0; auto f = [&](int d) { k += d; }; int s = 0; for (int i = 0; i < n; ++i) { s = mix(i, s); } f(1); return s + k; }
				int element(int n) { int k = 0; for (int x : [1, 2, 3]) { auto f = [&x](int d) { x += d; }; f(k); k += x; } int s = 0; for (int i = 0; i < n; ++i) { s = mix(i, s); } return s + k; }
				int counted(int n) { int k = 0; for (int j = 0; j < 3; ++j) { auto f = [&j]() -> int { return j * 2; }; k += f(); } int s = 0; for (int i = 0; i < n; ++i) { s = mix(i, s); } return s + k; }
				`${before(500)} ${after(500)} ${whole(500)} ${element(500)} ${counted(500)}`;
			)";
			for (const char* function : { "before", "after", "whole", "element", "counted" }) {
				const std::string listing = agree(source, function);
				const size_t exits = listing.find("kind exits:"), call = listing.find("mix(");
				check_true(exits != std::string::npos && call > exits, std::string(function) + " calls mix only where its inlined body leaves: " + listing);
			}
		});

		test("the_captured_local_is_read_and_written_through_its_cell_everywhere", [this]() {
			agree(R"(
				int both(int n) {
					int k = 0; int s = 0;
					auto add = [&k](int d) -> int { k += d; return k; };
					for (int i = 0; i < n; ++i) { k = k + 1; s = s * 3 % 1009 + k + add(i) + k; if (k > 500) { k -= 400; } }
					return s * 1000 + k;
				}
				string text(int n) { string t = "a"; auto f = [&t](string more) { t += more; }; for (int i = 0; i < n; ++i) { f(`${i}`); t = t + "."; } return t; }
				int items(int n) {
					array<int> a = [1, 2, 3];
					auto grow = [&a](int v) { a.push(v); };
					auto replace = [&]() { a = [n, n + 1, n + 2, n + 3]; };
					int s = 0;
					for (int i = 0; i < n; ++i) { grow(i); if (i == 4) { replace(); } for (int j = 0; j < a.size(); ++j) { s = (s * 7 + a[j]) % 100003; } }
					return s;
				}
				string untyped() { var v = 1; auto f = [&v](var to) { v = to; }; string r = `${v}`; f("two"); r += v; f(3.5); r += `${v + 1}`; f([4]); r += `${v[0]}`; return r; }
				int out_first(int n) { int k = 0; if (n < 0) { return -1; } auto f = [&k]() { k += 1; }; if (n == 0) { return -2; } f(); return k + n; }
				`${both(50)} ${text(5)} ${items(9)} ${untyped()} ${out_first(-1)} ${out_first(0)} ${out_first(1)}`;
			)", "both");
		});

		test("a_cell_outlives_its_frame_with_its_value", [this]() {
			agree(R"(
				function<int(int)> counter(int from) { int total = from; return [&total](int d) -> int { total += d; return total; }; }
				function<int(int)> parameter(int from) { return [&from](int d) -> int { from += d; return from; }; }
				function<int(int)> named(int& from) { return [&from](int d) -> int { from += d; return from; }; }
				array<function<int()>> each_pass(int n) {
					array<function<int()>> made = [];
					for (int i = 0; i < n; ++i) { int fresh = i * 10; made.push([&fresh, &i]() -> int { fresh += 1; return fresh * 100 + i; }); }
					for (int x : [5, 6]) { made.push([&x]() -> int { x += 1; return x; }); }
					return made;
				}
				int beside(int n) { int k = n; auto f = named(k); int s = 0; for (int i = 0; i < 40; ++i) { s = s * 3 % 1009 + k; } f(2); k = k * 2; f(1); return s * 1000 + k; }
				auto a = counter(5); auto b = counter(100); auto c = parameter(7);
				int mine = 1; auto d = named(mine);
				string r = `${a(1)} ${a(1)} ${b(1)} ${a(1)} ${c(1)} ${c(2)} ${d(4)} ${mine} `;
				mine = 50; r += `${d(1)} `;
				auto made = each_pass(3);
				for (auto f : made) { r += `${f()} ${f()} `; }
				r + `${beside(3)}`;
			)", "each_pass");
		});

		// the orders a C++ compiler gives the same functions
		test("a_captured_local_dies_at_its_turn", [this]() {
			in_order(R"(
				class button { string name; function<void()> closed; button(string n) : name(n) {} ~button() { if (closed) { closed(); } log += `~${name} `; } };
				class panel { string name; array<function<void()>> hooks = []; panel(string n) : name(n) {} ~panel() { for (auto h : hooks) { h(); } log += `~${name} `; } };
				class window { string name; button ok; window(string n) : name(n), ok("ok") {} ~window() { log += `~${name} `; } };
				class form { string name; button ok; form(string n) : name(n), ok("ok") {} };
				class holder { function<int()> f; };
				class owner {
					int made = 0;
					owner() { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); made = f(); }
					~owner() { noisy a("x"); noisy b("y"); auto f = [&b]() -> int { return b.size(); }; noisy c("z"); made = f(); }
				};
				int one() { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); return f(); }
				int all() { noisy a("a"); noisy b("b"); auto f = [&]() -> int { return a.size() + b.size(); }; noisy c("c"); return f(); }
				int nothing() { noisy a("a"); auto f = [&](int k) -> int { return k + 1; }; noisy c("c"); return f(1); }
				int blocks() { noisy a("a"); int s = 0; { noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); s = f(); } noisy d("d"); return s; }
				int passes() {
					int s = 0;
					for (int i = 0; i < 4; ++i) {
						noisy a(`a${i}`); noisy b(`b${i}`); auto f = [&b]() -> int { return b.size(); }; noisy c(`c${i}`);
						if (i == 1) { continue; }
						s += f();
						if (i == 2) { break; }
					}
					return s;
				}
				int returned() { noisy a("a"); { noisy b("b"); auto f = [&]() -> int { return a.size() + b.size(); }; noisy c("c"); if (f() > 1) { return f(); } } return 0; }
				int early(int n) { noisy a("a"); if (n == 0) { return 0; } function<int()> f; f = [&]() -> int { return f ? a.size() : 0; }; noisy c("c"); if (n == 1) { return 1; } return f(); }
				int thrown() { noisy a("a"); { noisy b("b"); auto f = [&]() -> int { throw b.size(); }; noisy c("c"); return f(); } }
				int caught() { int s = 0; noisy z("z"); try { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { throw b.size(); }; noisy c("c"); f(); } catch (e) { log += "caught "; s = e; } return s; }
				int parameter(noisy p) { noisy a("a"); auto f = [&p]() -> int { return p.size(); }; noisy c("c"); return f(); }
				int by_name(noisy& p) { noisy a("a"); auto f = [&p]() -> int { return p.size(); }; noisy c("c"); return f(); }
				int named() { noisy p("p"); int r = by_name(p); log += "| "; return r; }
				int built() { owner o; return o.made; }
				int in_switch(int n) { int r = 0; switch (n) { case 2: { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); r = f(); break; } default: r = 5; } log += "| "; return r; }
				array<noisy> xs = [noisy("x0"), noisy("x1")];
				int each_element() { int s = 0; for (noisy x : xs) { auto f = [&x]() -> int { return x.size(); }; noisy c("c"); s += f(); } log += "| "; return s; }
				int down(int n) { if (n == 0) { return 0; } noisy k(`k${n}`); auto f = [&k]() -> int { return k.size(); }; noisy c(`c${n}`); f(); return down(n - 1); }
				int recursive() { noisy a("a"); noisy b("b"); function<int(int)> walk; walk = [&](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; }; noisy c("c"); return walk(3); }
				int recursive_between() { noisy a("a"); function<int(int)> walk; noisy m("m"); noisy b("b"); walk = [&](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; }; noisy c("c"); return walk(3); }
				int recursive_copy() { noisy a("a"); noisy b("b"); function<int(int)> walk; noisy d("d"); walk = [&walk, b](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; }; noisy c("c"); return walk(3); }
				int recursive_thrown() { noisy a("a"); function<int(int)> walk; noisy m("m"); noisy b("b"); walk = [&](int k) -> int { if (k == 0) { throw b.size(); } return walk(k - 1); }; noisy c("c"); return walk(2); }
				int recursive_passes() {
					int r = 0;
					for (int i = 0; i < 3; ++i) {
						noisy a(`a${i}`); function<int(int)> walk; noisy b(`b${i}`);
						walk = [&](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; };
						if (i == 1) { walk(1); continue; }
						r += walk(2);
					}
					log += "| ";
					return r;
				}
				int mutual() {
					noisy a("a"); noisy b("b"); function<int(int)> even; noisy m("m"); function<int(int)> odd;
					even = [&](int k) -> int { return k == 0 ? a.size() : odd(k - 1); };
					odd = [&](int k) -> int { return k == 0 ? b.size() : even(k - 1); };
					noisy c("c");
					return even(3);
				}
				int mutual_self() {
					noisy a("a"); function<int(int)> even; noisy m("m"); function<int(int)> odd; noisy b("b");
					even = [&](int k) -> int { return k == 0 ? a.size() : k > 5 ? even(k - 2) : odd(k - 1); };
					odd = [&](int k) -> int { return k == 0 ? b.size() : k > 5 ? odd(k - 2) : even(k - 1); };
					noisy c("c");
					return even(7);
				}
				void tie(noisy& o, function<int(int)>& f) { f = [&](int k) -> int { return k == 0 ? o.size() : f(k - 1); }; }
				int tied() { noisy a("a"); noisy b("b"); function<int(int)> f; tie(b, f); noisy c("c"); return f(2); }
				int array_between() { noisy a("a"); array<function<int()>> fs = []; noisy m("m"); noisy b("b"); fs.push([&b]() -> int { return b.size(); }); noisy c("c"); return fs[0](); }
				int map_between() { noisy a("a"); map<string, function<int()>> fs = {}; noisy m("m"); noisy b("b"); fs["b"] = [&b]() -> int { return b.size(); }; noisy c("c"); return fs["b"](); }
				int plain_object() { noisy a("a"); holder h; noisy m("m"); noisy b("b"); h.f = [&b]() -> int { return b.size(); }; noisy c("c"); return h.f(); }
				int own_closure() { noisy a("a"); button b("b"); b.closed = [&b]() { log += `bye ${b.name} `; }; noisy c("c"); return 1; }
				int own_handle() { noisy a("a"); shared_ptr<button> b = make_shared<button>("b"); b.closed = [&b]() { log += "bye "; }; noisy c("c"); return 1; }
				int own_hooks() { noisy a("a"); panel p("p"); p.hooks.push([&p]() { log += `bye ${p.name} `; }); noisy c("c"); return 1; }
				int own_member() { noisy a("a"); window w("w"); w.ok.closed = [&w]() { log += `bye ${w.name} `; }; noisy c("c"); return 1; }
				int own_member_plain() { noisy a("a"); form w("w"); w.ok.closed = [&w]() { log += `bye ${w.name} `; }; noisy c("c"); return 1; }
				int other_closure() { button z("z"); noisy a("a"); button b("b"); b.closed = [&a]() { log += `bye ${a.name} `; }; noisy c("c"); return 1; }
			)", {
				{ "one()", "~c ~b ~a " }, { "all()", "~c ~b ~a " }, { "nothing()", "~c ~a " }, { "blocks()", "~c ~b ~d ~a " },
				{ "passes()", "~c0 ~b0 ~a0 ~c1 ~b1 ~a1 ~c2 ~b2 ~a2 " }, { "returned()", "~c ~b ~a " },
				{ "early(0)", "~a " }, { "early(1)", "~c ~a " }, { "early(2)", "~c ~a " },
				{ "thrown()", "~c ~b ~a " }, { "caught()", "~c ~b ~a caught ~z " }, { "parameter(noisy(\"p\"))", "~c ~a ~p " }, { "named()", "~c ~a | ~p " },
				{ "built()", "~c ~b ~a ~z ~y ~x " }, { "in_switch(2)", "~c ~b ~a | " }, { "each_element()", "~c ~x0 ~c ~x1 | " }, { "down(2)", "~c1 ~k1 ~c2 ~k2 " },
				{ "recursive()", "~c ~b ~a " }, { "recursive_between()", "~c ~b ~m ~a " }, { "recursive_copy()", "~c ~d ~b ~b ~a " },
				{ "recursive_thrown()", "~c ~b ~m ~a " }, { "recursive_passes()", "~b0 ~a0 ~b1 ~a1 ~b2 ~a2 | " },
				{ "mutual()", "~c ~m ~b ~a " }, { "mutual_self()", "~c ~b ~m ~a " }, { "tied()", "~c ~b ~a " },
				{ "array_between()", "~c ~b ~m ~a " }, { "map_between()", "~c ~b ~m ~a " }, { "plain_object()", "~c ~b ~m ~a " },
				{ "own_closure()", "~c bye b ~b ~a " }, { "own_handle()", "~c bye ~b ~a " }, { "own_hooks()", "~c bye p ~p ~a " },
				{ "own_member()", "~c ~w bye w ~ok ~a " }, { "own_member_plain()", "~c bye w ~ok ~a " }, { "other_closure()", "~c bye a ~b ~a ~z " },
			});
		});

		// C++ leaves the closure a dangling reference here: the local lives until the last closure that can run has gone
		test("a_captured_local_lives_on_with_a_closure_that_can_still_run", [this]() {
			in_order(R"(
				class button { string name; function<void()> closed; button(string n) : name(n) {} ~button() { if (closed) { closed(); } log += `~${name} `; } };
				function<int()> make() { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); return f; }
				int escaped() { function<int()> f = make(); log += "| "; return f(); }
				int outer_variable() { function<int()> keep; { noisy a("a"); noisy b("b"); keep = [&b]() -> int { return b.size(); }; noisy c("c"); } log += "| "; return keep(); }
				int left_from_inside() { function<int()> keep; noisy m("m"); { noisy b("b"); keep = [&b]() -> int { return b.size(); }; noisy c("c"); return keep(); } }
				int its_holder_calls_it() { button h("h"); noisy m("m"); noisy b("b"); h.closed = [&b]() { log += `bye ${b.name} `; }; noisy c("c"); return 1; }
				int through_another() {
					button h("h"); function<int(int)> walk; noisy m("m"); noisy b("b");
					walk = [&](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; };
					h.closed = [&walk]() { log += `${walk(2)} `; };
					noisy c("c");
					return 1;
				}
				coroutine int steps() { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); yield f(); }
				coroutine int walks() { noisy a("a"); function<int(int)> walk; noisy m("m"); noisy b("b"); walk = [&](int k) -> int { return k <= 0 ? b.size() : walk(k - 1) + 1; }; noisy c("c"); yield walk(2); }
				int drained() { int s = 0; for (int v : steps()) { s += v; } for (int v : walks()) { s += v; } return s; }
				int dropped() { { auto co = steps(); co.next(); log += "| "; } auto co = walks(); co.next(); log += "| "; return 1; }
				int callback() { [1].for_each([](int x) { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.size(); }; noisy c("c"); f(); }); return 1; }
			)", {
				{ "escaped()", "~c ~a | ~b " }, { "outer_variable()", "~c ~a | ~b " }, { "left_from_inside()", "~c ~m ~b " },
				{ "its_holder_calls_it()", "~c ~m bye b ~h ~b " }, { "through_another()", "~c ~m 3 ~h ~b " },
				{ "drained()", "~c ~b ~a ~c ~b ~m ~a " }, { "dropped()", "| ~c ~b ~a | ~c ~b ~m ~a " }, { "callback()", "~c ~b ~a " },
			});
		});

		test("the_receiver_and_the_function_outlive_the_cells_of_their_call", [this]() {
			agree(std::string(noisy()) + R"(
				class owner {
					string name; int made = 0;
					owner(string n) : name(n) {
						noisy a("ca"); noisy b("cb");
						function<int(int)> f;
						f = [&](int k) -> int { return k == 0 ? b.name.size() : f(k - 1); };
						made = f(2);
					}
					~owner() { noisy d("dd"); auto f = [&d]() -> int { return d.name.size(); }; log += `~${name}${f()} `; }
					int run(int n) { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.name.size(); }; noisy c("c"); return n + f() + made; }
					int around(int n) { noisy b("b"); function<int(int)> f; f = [&](int k) -> int { return k == 0 ? b.name.size() + made : f(k - 1); }; return f(n); }
					static int still(int n) { noisy b("b"); auto f = [&b]() -> int { return b.name.size(); }; return n + f(); }
				};
				owner make(string n) { return owner(n); }
				function<int(int)> closure(string n) {
					noisy kept(n);
					return [kept](int k) -> int { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.name.size(); }; return f() + k + kept.name.size(); };
				}
				function<int(int)> held = closure("held");
				int swapped(int n) { noisy a("a"); noisy b("b"); auto f = [&b]() -> int { return b.name.size(); }; held = closure("next"); return f() + n; }
				string r = "";
				r += `${make("t").run(3)}${take()} ${make("u").around(3)}${take()} ${owner::still(2)}${take()} `;
				r += `${closure("c")(3)}${take()} ${held(1)}${take()} ${swapped(1)}${take()} ${held(1)}${take()} `;
				owner kept("k"); r += `${kept.run(1)}${take()} ${kept.around(1)}${take()}`;
				r;
			)", "swapped");
		});

		// a destructor that calls a function takes a call record of its own while the frame it dies with is still being left
		test("a_call_whose_exit_runs_destructors_that_call_lands_its_result", [this]() {
			const std::string declarations = R"(
				string log = "";
				string take() { string r = `[${log}]`; log = ""; return r; }
				int note(int n) { int s = 0; for (int i = 0; i < n; ++i) { try { s += 1; } catch (e) { return note(n - 1); } } log += `~${s} `; return s; }
				class owner {
					int made; owner(int n) : made(n) {} ~owner() { note(made); }
					int run(int n) { int b = n; auto f = [&b]() -> int { return b; }; return n + f() + made; }
				};
				owner make(int n) { return owner(n); }
				string text(int n) { owner b(n); auto f = [&b]() -> int { return b.made; }; return `t${f()}`; }
				owner value(int n) { owner b(n); auto f = [&b]() -> int { return b.made; }; owner r(f() + 1); return r; }
				shared_ptr<owner> none(int n) { owner b(n); auto f = [&b]() -> int { return b.made; }; f(); return null; }
				var untyped(int n) { owner b(n); auto f = [&b]() -> int { return b.made; }; if (f() > 2) { return null; } return f(); }
				owner& same(owner& o) { owner b(5); auto f = [&b]() -> int { return b.made; }; o.made += f(); return o; }
				void nothing(int n) { owner b(n); auto f = [&b]() -> int { return b.made; }; f(); }
				void tie(owner& o, function<int(int)>& f) { f = [&](int k) -> int { return k == 0 ? o.made : f(k - 1); }; }
				int tied(int n) { owner a(n); owner b(n + 1); function<int(int)> f; tie(b, f); return f(2) + n; }
				int inside() {
					string r = text(1); owner v = value(2); auto z = none(3); var u = untyped(4); owner s(1); owner& t = same(s); nothing(2);
					text(3); value(4); none(5); untyped(1); same(s);
					return t.made + v.made + tied(3) + make(3).run(2) + r.size() + (z == null ? 1 : 0) + (u == null ? 1 : 0);
				}
				owner kept(1);
			)";
			agree(declarations + R"(
				string r = `${text(1)}${take()} ${value(2).made}${take()} ${none(3) == null}${take()} ${untyped(4) == null}${untyped(1)}${take()} `;
				r += `${same(kept).made}${take()} ${tied(1)}${take()} ${make(3).run(3)}${take()} ${inside()}${take()}`;
				text(1); value(2); none(3); untyped(4); same(kept); nothing(1); tied(2); make(1).run(1);
				`${r} ${take()} ${kept.made}`;
			)", "inside");
			for (const char* last : { "text(1);", "value(2).made;", "none(3);", "untyped(4);", "untyped(1);", "same(kept).made;", "nothing(1);", "tied(2);", "make(3).run(3);", "inside();" }) {
				agree(declarations + last, "none");
			}
		});

		test("a_raise_past_the_lambda_lets_its_cells_go", [this]() {
			agree(std::string(noisy()) + R"(
				int thrown(int n) { noisy a("a"); noisy b("b"); function<int(int)> f; f = [&](int k) -> int { if (k == 0) { throw `at ${b.name}`; } return f(k - 1); }; return f(n); }
				int divided(int n) { noisy a("a"); noisy b("b"); auto f = [&b](int k) -> int { return b.name.size() / k; }; return f(n); }
				int inside(int n) {
					noisy a("a"); int k = 0;
					try { auto f = [&](int d) { k += d; if (k > 3) { throw k; } }; for (int i = 0; i < n; ++i) { f(i); } } catch (e) { auto g = [&e, &k]() { k = k * 100 + e; e = 0; }; g(); g(); }
					return k;
				}
				class half { noisy field; half(int n) : field("field") { noisy a("a"); noisy b("b"); auto f = [&b](int k) -> int { return 10 / k; }; f(n); } ~half() { log += "~half "; } };
				int built(int n) { half h(n); return 1; }
				string tried(int way) { try { return `${way == 0 ? thrown(2) : way == 1 ? divided(0) : way == 2 ? inside(5) : built(way - 3)}`; } catch (error) { return `${error}`; } }
				`${tried(0)}${take()} ${tried(1)}${take()} ${tried(2)}${take()} ${tried(3)}${take()} ${tried(4)}${take()}`;
			)", "thrown");
		});

		test("a_coroutine_a_callback_and_a_tail_call_keep_their_cells", [this]() {
			agree(std::string(noisy()) + R"(
				coroutine int steps(int n) { noisy a("a"); int k = 0; auto f = [&](int d) -> int { k += d; return k + a.name.size(); }; for (int i = 0; i < n; ++i) { yield f(i); } yield k; }
				coroutine int around(int n) { noisy a("a"); function<int(int)> f; f = [&](int k) -> int { return k == 0 ? a.name.size() : f(k - 1); }; yield f(n); yield f(n + 1); }
				int total(int n) { int s = 0; for (int v : steps(n)) { s = s * 10 + v; } return s; }
				int dropped() { auto c = around(2); int v = c.next(); return v; }
				int each(array<int> xs) { int s = 0; xs.for_each([&s](int x) { noisy a("e"); auto f = [&a]() -> int { return a.name.size(); }; s = s * 3 + x + f(); }); return s; }
				int down(int n, int s) { if (n == 0) { return s; } int k = n; auto f = [&k]() -> int { k += 1; return k; }; int v = f(); return down(n - 1, s * 3 % 1009 + v); }
				int part(int n, int s) { if (n == 0) { return s; } if (n % 7 == 0) { function<int(int)> f; f = [&](int d) -> int { return d == 0 ? s : f(d - 1); }; s += f(2); } return part(n - 1, s % 1009 + 1); }
				`${total(4)}${take()} ${dropped()}${take()} ${each([1, 2])}${take()} ${down(100, 1)} ${part(100, 1)}${take()}`;
			)", "down");
		});

		test("a_lambda_inside_a_lambda_takes_either_ones_locals", [this]() {
			agree(std::string(noisy()) + R"(
				int nested(int n) {
					noisy a("a"); int k = 1;
					auto outer = [&](int d) -> int { int own = d; auto inner = [&]() { own += k; k += own; }; inner(); inner(); return own * 100 + k + a.name.size(); };
					int s = 0;
					for (int i = 0; i < n; ++i) { s = (s * 7 + outer(i)) % 100003; }
					return s * 1000 + k % 1000;
				}
				int unpacked(int n) { var [p, q] = [n, 2]; auto f = [&p](int d) { p += d; }; int s = 0; for (int i = 0; i < 5; ++i) { f(i); s += p * q; } return s; }
				int shadowed(int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i; { int k = 100; auto f = [&k]() { k += 1; }; f(); s += k; } s = s * 3 + k; } return s; }
				int map_of(map<string, int> m) { int s = 0; for (auto [key, value] : m) { auto f = [&]() { s = s * 10 + value + key.size(); }; f(); } return s; }
				`${nested(6)}${take()} ${unpacked(3)} ${shadowed(4)} ${map_of({"a": 1, "bb": 2})}`;
			)", "nested");
		});
	}

private:
	static const char* noisy() {
		return R"(
			string log = "";
			class noisy { string name; noisy(string n) : name(n) {} ~noisy() { log += `~${name} `; } int size() { return name.size(); } };
			string take() { string r = `[${log}]`; log = ""; return r; }
		)";
	}

	static std::string run(const std::string& a_source, int a_way, std::string* a_listing, const std::string& a_function) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		if (a_listing) {
			e->disassembly_sink([&](const std::string& a_text, const std::string&) { if (a_text.find("== reg " + a_function + " (") == 0) { *a_listing = a_text; } });
		}
		try { return e->execute(a_source).to_string(); }
		catch (const std::exception& error) { return std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
	}

	// what each call logs, on every backend
	void in_order(const std::string& a_declarations, const std::vector<std::pair<std::string, std::string>>& a_rows) {
		std::string source = std::string(noisy()) + a_declarations + "\ntake();\nstring r = \"\";\n", expected;
		for (const auto& [call, order] : a_rows) {
			const std::string name = call.substr(0, call.find('('));
			source += "try { " + call + "; } catch (e) { } r += `" + name + " ${take()}\\n`;\n";
			expected += name + " [" + order + "]\n";
		}
		for (int way = -2; way < 3; ++way) { check_eq(expected, run(source + "r;", way, nullptr, ""), "way " + std::to_string(way)); }
	}

	// the same answer on the interpreter, the shipped VM and each way a register body's loops run; a_function's listing with its loops in registers
	std::string agree(const std::string& a_source, const std::string& a_function) {
		const std::string expected = run(a_source, -2, nullptr, a_function);
		check_true(expected.rfind("raised: ", 0) != 0, "the program runs: " + expected);
		std::string listing;
		for (int way = -1; way < 3; ++way) { check_eq(expected, run(a_source, way, way == static_cast<int>(loops::never) ? &listing : nullptr, a_function), "way " + std::to_string(way) + ": " + a_source); }
		return listing;
	}
};
}
using register_shared_cell_tests = jai::foundry::tests::register_shared_cell_tests;
FOUNDRY_REGISTER(register_shared_cell_tests)
