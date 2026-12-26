#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>

namespace jai::foundry::tests {

// `return f(args);` in a function whose locals end in a script destructor is an ordinary call: they die after the deeper call returns, as in
// C++ (docs/site/guide/06-functions.html). Every other self tail call reuses its frame
class tail_destructor_tests : public suite {
public:
	tail_destructor_tests() : suite("Tail Call Destructors") {}

	void forge_tests() override {
		test("a_levels_locals_die_after_the_deeper_call", [this]() {
			on_every_way(prelude() + R"(
				class H { D d = D(0); }
				class P { shared_ptr<D> d; }
				class G { shared_ptr<P> p; }
				class V { var x; function<int()> g; array<shared_ptr<D>> xs; }
				class S : D { S(int a) : super(a) {} }
				class B { int k = 0; }
				class T : B { int n = 0; T(int a) { n = a; } ~T() { log += " ~T" + to_string(n); } }
				int value(int n) { if (n == 0) { return last(); } D y = D(n); return value(n - 1); }
				int handle(int n) { if (n == 0) { return last(); } auto y = make_shared<D>(n); return handle(n - 1); }
				int two(int n) { if (n == 0) { return last(); } D y = D(n); D z = D(n + 10); return two(n - 1); }
				int field(int n) { if (n == 0) { return last(); } H h; h.d.n = n; return field(n - 1); }
				int deep(int n) { if (n == 0) { return last(); } auto g = make_shared<G>(); g.p = make_shared<P>(); g.p.d = make_shared<D>(n); return deep(n - 1); }
				int inherited(int n) { if (n == 0) { return last(); } S y = S(n); return inherited(n - 1); }
				int sub_handle(int n) { if (n == 0) { return last(); } shared_ptr<B> y = make_shared<T>(n); return sub_handle(n - 1); }
				int sub_value(int n) { if (n == 0) { return last(); } B y = T(n); return sub_value(n - 1); }
				int var_field(int n) { if (n == 0) { return last(); } V v; v.x = make_shared<D>(n); return var_field(n - 1); }
				int array_field(int n) { if (n == 0) { return last(); } V v; v.xs.push(make_shared<D>(n)); return array_field(n - 1); }
				int block(int n) { if (n == 0) { return last(); } if (n > 0) { D y = D(n); return block(n - 1); } return 1; }
				int gone(int n) { if (n == 0) { return last(); } { D y = D(n); } return gone(n - 1); }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						value(3); s += told("value");
						handle(3); s += told("handle");
						two(2); s += told("two");
						field(3); s += told("field");
						deep(3); s += told("deep");
						inherited(3); s += told("inherited");
						sub_handle(3); s += told("subclass handle");
						sub_value(3); s += told("subclass value");
						var_field(3); s += told("var field");
						array_field(3); s += told("array field");
						block(3); s += told("block");
						gone(3); s += told("gone");
						s += "/";
					}
					return s;
				}
				run();
			)");
		});

		test("containers_and_untyped_locals_die_after_the_deeper_call", [this]() {
			on_every_way(prelude() + R"(
				int values(int n) { if (n == 0) { return last(); } array<D> y = [D(n), D(n + 10)]; return values(n - 1); }
				int handles(int n) { if (n == 0) { return last(); } array<shared_ptr<D>> y; y.push(make_shared<D>(n)); return handles(n - 1); }
				int nested(int n) { if (n == 0) { return last(); } array<array<shared_ptr<D>>> y = [[make_shared<D>(n)]]; return nested(n - 1); }
				int mapped(int n) { if (n == 0) { return last(); } map<string, D> y; y["a"] = D(n); return mapped(n - 1); }
				int mapped_handles(int n) { if (n == 0) { return last(); } map<string, shared_ptr<D>> y; y["a"] = make_shared<D>(n); return mapped_handles(n - 1); }
				int untyped(int n) { if (n == 0) { return last(); } var y = D(n); return untyped(n - 1); }
				int untyped_array(int n) { if (n == 0) { return last(); } var y = [make_shared<D>(n)]; return untyped_array(n - 1); }
				int untyped_map(int n) { if (n == 0) { return last(); } var y = {"a": D(n)}; return untyped_map(n - 1); }
				int mixed(int n) { if (n == 0) { return last(); } array<var> y; y.push(1); y.push(D(n)); return mixed(n - 1); }
				int bound(int n) { if (n == 0) { return last(); } auto [a, b] = [make_shared<D>(n), make_shared<D>(n + 10)]; return bound(n - 1); }
				coroutine int gen(int n) { D d = D(n); yield 1; yield 2; }
				int suspended(int n) { if (n == 0) { return last(); } auto g = gen(n); g.next(); return suspended(n - 1); }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						values(2); s += told("values");
						handles(3); s += told("handles");
						nested(3); s += told("nested");
						mapped(3); s += told("mapped");
						mapped_handles(3); s += told("mapped handles");
						untyped(3); s += told("untyped");
						untyped_array(3); s += told("untyped array");
						untyped_map(3); s += told("untyped map");
						mixed(3); s += told("mixed");
						bound(2); s += told("bound");
						suspended(3); s += told("suspended");
						s += "/";
					}
					return s;
				}
				run();
			)");
		});

		test("a_closures_captures_die_after_the_deeper_call", [this]() {
			on_every_way(prelude() + R"(
				class M { shared_ptr<D> d; int get() { return 1; } }
				int copies(int n) { if (n == 0) { return last(); } auto g = [d = D(n)]() { return d.n; }; return copies(n - 1); }
				int shares(int n) { if (n == 0) { return last(); } auto h = make_shared<D>(n); function<int()> g = [h]() { return h.n; }; h = null; return shares(n - 1); }
				int refers(int n) { if (n == 0) { return last(); } D d = D(n); auto g = [&d]() { return d.n; }; return refers(n - 1); }
				int inner(int n) { if (n == 0) { return last(); } auto h = make_shared<D>(n); auto g = [h]() { return [h]() { return h.n; }; }; auto k = g(); h = null; g = null; return inner(n - 1); }
				int receiver(int n) { if (n == 0) { return last(); } var g; { auto m = make_shared<M>(); m.d = make_shared<D>(n); g = reflect::bind(m, "get"); } return receiver(n - 1); }
				function<int(int)> hop;
				function<int(int)> made(int k) { auto h = make_shared<D>(k); return [h](int n) -> int { if (n == 0) { return last(); } hop = made(n); return hop(n - 1); }; }
				var self = null;
				string run() {
					string s = "";
					self = [](var n) { if (n == 0) { return last(); } D y = D(n); return self(n - 1); };
					for (int i = 0; i < 2; ++i) {
						copies(3); s += told("copies");
						shares(3); s += told("shares");
						refers(3); s += told("refers");
						inner(3); s += told("inner");
						receiver(3); s += told("receiver");
						hop = made(9); hop(3); hop = null; s += told("replaced while it runs");
						self(3); s += told("itself");
						s += "/";
					}
					return s;
				}
				run();
			)");
		});

		test("parameters_and_references_die_after_the_deeper_call", [this]() {
			on_every_way(prelude() + R"(
				class H { D d = D(0); }
				array<D> make(int n) { array<D> r; r.push(D(n)); return r; }
				H holder(int n) { H h; h.d.n = n; return h; }
				int by_value(int n, D y) { if (n == 0) { return last(); } return by_value(n - 1, D(n)); }
				int by_handle(int n, shared_ptr<D> y) { if (n == 0) { return last(); } return by_handle(n - 1, make_shared<D>(n)); }
				function untyped(n, y) { if (n == 0) { return last(); } return untyped(n - 1, D(n)); }
				int temporary(int n, const D& y) { if (n == 0) { return last(); } return temporary(n - 1, D(n)); }
				int aliased(int n, const D& y) { if (n == 0) { return last(); } const D& z = y; return aliased(n - 1, D(n)); }
				int given_a_local(int n, const D& y) { if (n == 0) { return last(); } D z = D(n); return given_a_local(n - 1, z); }
				int passed(int n, D& y) { if (n == 0) { return last(); } y.n += 1; return passed(n - 1, y); }
				int names_a_temporary(int n) { if (n == 0) { return last(); } const D& y = D(n); const D& z = y; return names_a_temporary(n - 1); }
				int names_a_local(int n) { if (n == 0) { return last(); } D y = D(n); D& z = y; return names_a_local(n - 1); }
				int names_an_element(int n) { if (n == 0) { return last(); } array<D> xs = [D(n)]; D& d = xs[0]; return names_an_element(n - 1); }
				int temporary_element(int n) { if (n == 0) { return last(); } const D& d = make(n)[0]; return temporary_element(n - 1); }
				int temporary_field(int n) { if (n == 0) { return last(); } const D& d = holder(n).d; return temporary_field(n - 1); }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						by_value(3, D(9)); s += told("by value");
						by_handle(3, null); s += told("by handle");
						untyped(3, D(9)); s += told("untyped");
						temporary(3, D(9)); s += told("temporary");
						aliased(3, D(9)); s += told("aliased");
						given_a_local(3, D(9)); s += told("given a local");
						{ D d = D(5); passed(3, d); s += told("passed"); } s += told("");
						names_a_temporary(3); s += told("names a temporary");
						names_a_local(3); s += told("names a local");
						names_an_element(3); s += told("names an element");
						temporary_element(3); s += told("temporary's element");
						temporary_field(3); s += told("temporary's field");
						s += "/";
					}
					return s;
				}
				run();
			)");
		});

		test("what_a_loop_or_a_switch_holds_dies_after_the_deeper_call", [this]() {
			on_every_way(prelude() + R"(
				array<D> make(int n) { array<D> r; r.push(D(n)); return r; }
				array<shared_ptr<D>> handles(int n) { array<shared_ptr<D>> r; r.push(make_shared<D>(n)); r.push(make_shared<D>(n + 10)); return r; }
				map<string, D> table(int n) { map<string, D> r; r["a"] = D(n); return r; }
				coroutine int gen(int n) { D d = D(n); yield 1; yield 2; }
				int counted(int n) { if (n == 0) { return last(); } for (int i = 0; i < 2; ++i) { D y = D(n * 10 + i); if (i == 1) { return counted(n - 1); } } return 1; }
				int variable(int n) { if (n == 0) { return last(); } array<D> ds = [D(n)]; for (D d : ds) { d.n += 10; return variable(n - 1); } return 1; }
				int range(int n) { if (n == 0) { return last(); } for (auto& d : handles(n)) { return range(n - 1); } return 1; }
				int entries(int n) { if (n == 0) { return last(); } for (auto& e : table(n)) { return entries(n - 1); } return 1; }
				int resumed(int n) { if (n == 0) { return last(); } for (int d : gen(n)) { return resumed(n - 1); } return 1; }
				int both(int n) { if (n == 0) { return last(); } for (auto& a : make(n)) { for (auto& b : make(n + 10)) { return both(n - 1); } } return 1; }
				int callers(int n, array<D>& xs) { if (n == 0) { return last(); } for (auto& d : xs) { return callers(n - 1, xs); } return 1; }
				int subject(int n) { if (n == 0) { return last(); } switch (make_shared<D>(n)) { default: return subject(n - 1); } return 1; }
				int cases(int n) { if (n == 0) { return last(); } switch (n) { case 3: { D d = D(n); return cases(n - 1); } default: { D d = D(n + 10); return cases(n - 1); } } return 1; }
				int raises(int n) { if (n == 0) { throw "e"; } D y = D(n); return raises(n - 1); }
				string run() {
					string s = "";
					for (int i = 0; i < 2; ++i) {
						counted(3); s += told("counted");
						variable(3); s += told("variable");
						range(3); s += told("range");
						entries(3); s += told("entries");
						resumed(3); s += told("resumed");
						both(2); s += told("both");
						{ array<D> xs = [D(1), D(2)]; callers(3, xs); s += told("caller's"); } s += told("");
						subject(3); s += told("subject");
						cases(3); s += told("cases");
						try { raises(3); } catch (e) { log += " caught"; } s += told("raises");
						s += "/";
					}
					return s;
				}
				run();
			)");
		});

		// a class's destructor is read as the call runs: a body compiled before a reload gave one follows it
		test("a_reload_that_adds_a_destructor_is_followed", [this]() {
			on_every_way(prelude() + R"(
				class L { int n = 0; L(int a) { n = a; } }
				int f(int n) { if (n == 0) { return last(); } L y = L(n); return f(n - 1); }
				f(3); reload("class L { int n = 0; L(int a) { n = a; } ~L() { log += \" ~L\" + to_string(n); } }"); f(3); log;
			)", " last last ~L1 ~L2 ~L3");
			// the only object with a destructor is one a reload gave it while it lived
			on_every_way(R"(
				string log = "";
				class L { int n = 0; L(int a) { n = a; } }
				shared_ptr<L> box = make_shared<L>(7);
				shared_ptr<L> taken() { auto h = box; box = null; return h; }
				int f(int n, shared_ptr<L> y) { if (n == 0) { log += " last"; return 0; } return f(n - 1, null); }
				f(3, null); reload("class L { int n = 0; L(int a) { n = a; } ~L() { log += \" ~L\" + to_string(n); } }"); f(3, taken()); log;
			)", " last last ~L7");
			on_every_way(prelude() + R"(
				class B { int k = 0; }
				shared_ptr<B> made(int n) { return make_shared<B>(); }
				int f(int n) { if (n == 0) { return last(); } auto y = made(n); return f(n - 1); }
				f(3); reload("class S : B { int n = 0; S(int a) { n = a; } ~S() { log += \" ~S\" + to_string(n); } }\nshared_ptr<B> made(int n) { return make_shared<S>(n); }"); f(3); log;
			)", " last last ~S1 ~S2 ~S3");
		});

		// no destructor to run, but a weak_ptr sees an object only the running level's variables keep: it expires after the deeper call returns
		test("an_object_a_weak_ptr_names_lives_through_the_deeper_call", [this]() {
			on_every_way(R"(
				class N { int v = 0; N(int a) { v = a; } }
				weak_ptr<N> w;
				int seen() { auto p = w.lock(); return p == null ? -1 : p.v; }
				int held(int n) { if (n == 0) { return seen(); } auto y = make_shared<N>(n); w = y; return held(n - 1); }
				int twice(int n) { if (n == 0) { return seen(); } auto y = make_shared<N>(n + 10); auto z = y; w = z; return twice(n - 1); }
				int given(int n, shared_ptr<N> y) { if (n == 0) { return seen(); } w = y; return given(n - 1, null); }
				int passed(int n, shared_ptr<N> y) { if (n == 0) { return seen(); } w = y; return passed(n - 1, y); }
				int untyped(int n) { if (n == 0) { return seen(); } var y = make_shared<N>(n + 20); w = y; return untyped(n - 1); }
				function<int(int)> closed = [](int n) -> int { if (n == 0) { return seen(); } auto y = make_shared<N>(n + 30); w = y; return closed(n - 1); };
				int gone(int n) { if (n == 0) { return seen(); } { auto y = make_shared<N>(5); w = y; } return gone(n - 1); }
				string run() { return `${held(2)} ${twice(2)} ${given(1, make_shared<N>(6))} ${passed(2, make_shared<N>(7))} ${untyped(2)} ${closed(2)} ${gone(2)} ${seen()} `; }
				run() + run();
			)", "1 11 6 7 21 31 -1 -1 1 11 6 7 21 31 -1 -1 ");
		});

		// what the ordinary call costs: a level of depth each
		test("such_a_recursion_reaches_the_depth_limit", [this]() {
			for (const char* source : {"int f(int n) { if (n == 0) { return last(); } D y = D(n); return f(n - 1); } f(200); log;",
			                           "int f(int n, const D& y) { if (n == 0) { return last(); } return f(n - 1, D(n)); } f(200, D(0)); log;"}) {
				for (int way = 0; way < k_ways; ++way) { check_true(answer(way, prelude() + source, 100).find("depth") != std::string::npos, std::string(k_names[way]) + ": " + source); }
			}
		});

		// a level that lets no script destructor run keeps its frame, though objects with one live: 1000 levels under a limit of 100
		test("every_other_self_tail_call_stays_in_constant_space", [this]() {
			const std::string source = prelude() + R"(
				class N { int v = 0; shared_ptr<N> next; }
				class P { int v = 0; array<int> xs; }
				enum E { A, B }
				D kept = D(5);
				shared_ptr<N> chain(int n) { shared_ptr<N> head; for (int i = 0; i < n; ++i) { auto m = make_shared<N>(); m.v = i; m.next = head; head = m; } return head; }
				int sum(int n, int acc) { if (n == 0) { return acc; } return sum(n - 1, acc + n); }
				string text(int n, string s) { string mine = s; if (n == 0) { return mine; } return text(n - 1, n % 500 == 0 ? mine + "x" : mine); }
				int numbers(int n, array<int> xs) { array<float> own = [0.5]; map<string, int> m; m["a"] = n; if (n == 0) { return xs.size() + m["a"] + own.size(); } return numbers(n - 1, xs); }
				int walk(shared_ptr<N> at, int acc) { if (at == null) { return acc; } auto next = at.next; return walk(next, acc + at.v); }
				int objects(int n) { P p; p.v = n; array<P> ps = [p]; if (n == 0) { return ps.size(); } return objects(n - 1); }
				int named(int n, const D& d, D& e, array<D>& ds) { if (n == 0) { return d.n + e.n + ds.size(); } return named(n - 1, d, e, ds); }
				int looped(int n, array<D>& ds) { if (n == 0) { return ds.size(); } for (auto& d : ds) { return looped(n - 1, ds); } return -1; }
				int element(int n) { D& d = all[n % 2]; if (n == 0) { return d.n; } return element(n - 1); }
				int gone(int n) { if (n == 0) { return 1; } { D y = D(1); } return gone(n - 1); }
				function dynamic(n, acc) { var x = n; if (n == 0) { return acc; } return dynamic(n - 1, acc + 1); }
				int chosen(int n, E e) { if (n == 0) { return cast<int>(e); } return chosen(n - 1, e == E::A ? E::B : E::A); }
				int closures(int n, function<int(int)> g) { if (n == 0) { return g(1); } return closures(n - 1, [n](int x) -> int { return x + n; }); }
				int empty(int n) { shared_ptr<D> none; array<D> no; if (n == 0) { return no.size(); } return empty(n - 1); }
				class W { int v = 0; shared_ptr<W> next; weak_ptr<W> prev; }
				shared_ptr<W> linked(int n) { shared_ptr<W> head; for (int i = 0; i < n; ++i) { auto m = make_shared<W>(); m.v = i; m.next = head; if (head != null) { head.prev = m; } head = m; } return head; }
				int back(shared_ptr<W> at, int acc) { if (at == null) { return acc; } auto next = at.next; return back(next, acc + at.v); }
				int watched(int n, shared_ptr<W> y) { weak_ptr<W> w = y; if (n == 0) { return w.expired() ? 0 : 1; } return watched(n - 1, y); }
				array<D> all = [D(1), D(2)];
				string run() {
					string s = "";
					s += to_string(sum(1000, 0)) + " " + text(1000, "") + " " + to_string(numbers(1000, [1, 2])) + " ";
					s += to_string(walk(chain(1000), 0)) + " " + to_string(objects(1000)) + " " + to_string(named(1000, kept, kept, all)) + " ";
					s += to_string(looped(1000, all)) + " " + to_string(element(1000)) + " " + to_string(gone(1000)) + " " + to_string(dynamic(1000, 0)) + " ";
					s += to_string(chosen(1001, E::A)) + " " + to_string(closures(1000, null)) + " " + to_string(empty(1000)) + " ";
					auto list = linked(1000);
					s += to_string(back(list, 0)) + " " + to_string(watched(1000, make_shared<W>()));
					return s;
				}
				run();
			)";
			for (int way = 0; way < k_ways; ++way) {
				if (way == k_interpreter || way == k_reference) { continue; }   // every call of theirs is an ordinary one
				check_eq(std::string("500500 xx 3 499500 1 12 2 1 1 1000 1 2 0 499500 1"), answer(way, source, 100), k_names[way]);
			}
		});
	}

private:
	static constexpr int k_ways = 6, k_interpreter = 0, k_reference = 2;
	static constexpr const char* k_names[k_ways] = {"interpreter", "vm", "vm-reference", "registers", "loops in registers", "loops handed over"};

	static std::string prelude() {
		return R"(
			string log = "";
			class D { int n = 0; D() {} D(int a) { n = a; } ~D() { log += " ~" + to_string(n); } }
			int last() { log += " last"; return 0; }
			string told(string name) { string s = name + log + "; "; log = ""; return s; }
		)";
	}
	static std::string answer(int way, const std::string& source, size_t depth = 0) {
		const backend_type backend = way == k_interpreter ? backend_type::interpreter : backend_type::vm;
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(backend);
		if (way == k_reference) { eng->vm_reference_mode(true); }
		if (way > k_reference) { jai::detail::engine_access::register_vm(*eng, true); }
		if (way == 4) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		if (way == 5) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::at_once); }
		if (depth) { eng->max_call_depth(backend, depth); }
		engine* const self = eng.get();
		eng->add_function("reload", [self](const std::string& text) { self->execute(text); });
		try {
			return eng->execute(source).as_string();
		} catch (const std::exception& error) {
			return error.what();
		}
	}
	// expected (none: the interpreter's own answer) on the interpreter, the VM, its reference mode and register form, its loops handed over when hot, never or at once
	void on_every_way(const std::string& source, std::string expected = "") {
		if (expected.empty()) {
			expected = answer(k_interpreter, source);
			check_true(expected.find("~") != std::string::npos && expected.find("static check failed") == std::string::npos, expected);
		}
		for (int way = 0; way < k_ways; ++way) { check_eq(expected, answer(way, source), k_names[way]); }
	}
};

} // namespace jai::foundry::tests

using tail_destructor_tests = jai::foundry::tests::tail_destructor_tests;
FOUNDRY_REGISTER(tail_destructor_tests)
