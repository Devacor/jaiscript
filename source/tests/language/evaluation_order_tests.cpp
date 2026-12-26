// "Evaluation order is a contract" (docs/site/guide/04-operators.html) for a local something outside its function still writes: a callee
// kept the reference it was passed, and a later operand calls the closure that holds it. The expected values are the site's: the left
// operand is the value the local had when it was evaluated.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>
#include "../case_table.hpp"

namespace jai::foundry::tests {

struct evaluation_order_counter {
	explicit evaluation_order_counter(int start = 10) : v(start) {}
	int hit(int d) { return v -= d; }
	int v;
	std::string text = "ab";
};

struct evaluation_order_box { bool armed = false; };

class evaluation_order_tests : public suite {
public:
	evaluation_order_tests() : suite("Language Evaluation Order") {}

	static std::string run(const std::string& backend, const std::vector<std::string>& units, const std::function<void(engine&)>& prepared = {}) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend == "interpreter" ? backend_type::interpreter : backend_type::vm);
		if (backend == "vm-reference") { e->vm_reference_mode(true); }
		if (backend.starts_with("register form")) { detail::engine_access::register_vm(*e, true); }
		if (backend == "register form, loops in it") { detail::engine_access::register_loops(*e, detail::engine_access::loops::never); }
		if (backend == "register form, blocks at once") { detail::engine_access::register_loops(*e, detail::engine_access::loops::at_once); }
		stdlib::register_all(*e);
		dynamic_binder<evaluation_order_counter>(*e, "Counter").constructor<>().constructor<int>().method("hit", &evaluation_order_counter::hit).property("v", &evaluation_order_counter::v)
			.property("text", &evaluation_order_counter::text).property("given", [](const evaluation_order_counter& c) { return c.text; }, nullptr).build();
		e->add_function("host_sets_held", [raw = e.get()](script_value value) { raw->add_global("held", value); });
		if (prepared) { prepared(*e); }
		std::string values;
		for (const std::string& unit : units) {
			try { values += (values.empty() ? "" : " | ") + e->execute(unit).to_string(); }
			catch (const std::exception& ex) { return values + " throw: " + ex.what(); }
		}
		return values;
	}
	void all(const std::vector<std::string>& units, const std::string& expected, const std::string& what = "") {
		for (const char* backend : { "interpreter", "vm", "vm-reference", "register form" }) { check_eq(expected, run(backend, units), what + " " + backend); }
	}

	static std::string filled(std::string text, const std::string& name, const std::string& with) {
		for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + with.size())) { text.replace(at, name.size(), with); }
		return text;
	}

	static std::string keeper() {
		return "function<int()> kept = []() { return 5; };\n"
		       "void grab(int& r) { kept = [&r]() { r = r + 1; return r; }; }\n";
	}

	void forge_tests() override {
		test("every_operand_position_reads_the_local_before_a_later_operand_writes_it", [this]() {
			all({keeper() + R"(
				int plus() { int b = 1; grab(b); return b + kept(); }
				bool less() { int b = 1; grab(b); return b < kept(); }
				bool same() { int b = 1; grab(b); return b == kept(); }
				string text() { int b = 1; grab(b); return `${b} ${kept()} ${b}`; }
				string appended() { int b = 1; grab(b); string s = ""; s += `${b} ${kept()} ${b}`; return s; }
				int listed() { int b = 1; grab(b); array<int> l = [b, kept(), b]; return l[0] * 100 + l[1] * 10 + l[2]; }
				int most() { int b = 3; grab(b); return math::max(b, kept()) * 10 + math::min(b, kept()); }
				int indexed() { int b = 1; grab(b); array<int> xs = [10, 11, 12, 13, 14, 15]; return xs[b + kept()]; }
				string stored() { int b = 1; grab(b); array<int> xs = [0, 0, 0, 0, 0, 0]; xs[b + kept()] = 7; xs[b + kept()] += 5; return `${xs}`; }
				int compound() { int b = 1; grab(b); int s = 100; s += b + kept(); return s; }
				int own_compound() { int b = 1; grab(b); b += kept(); return b; }
				`${plus()} ${less()} ${same()} ${text()} ${appended()} ${listed()} ${most()} ${indexed()} ${stored()} ${compound()} ${own_compound()}`;
			)"}, "3 true false 1 2 2 1 2 2 122 44 13 [0, 0, 0, 7, 0, 5] 103 4");
		});

		// a cast<T&>, or a conditional with a T& among its arms, is read where it stands: a literal's element and a store's value ahead
		// of what a later element or the target writes
		test("a_reference_cast_is_read_ahead_of_a_later_write", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"print([cast<int&>(s), s = 8, cast<int&>(s)], [cast<int&>(s), set(9)], [cast<int&>(xs[0]), xs[0] = 5]);", "[7, 8, 8][8, 9][1, 5]"},
				{"print({\"a\": cast<int&>(s), \"b\": s = 3}, {\"a\": cast<string&>(a), \"b\": a = \"z\"});", "{\"a\": 7, \"b\": 3}{\"a\": \"a\", \"b\": \"z\"}"},
				{"array<float> t = [cast<int&>(s), s = 8]; array<var> w = [cast<array<int>&>(xs), xs = [9]]; print(t, w);", "[7.0, 8.0][[1, 2], [9]]"},
				{"print([(s > 0 ? ref(s) : 1), s = 9], [(s > 0 ? cast<int&>(s) : cast<int&>(xs[0])), s = 10]);", "[7, 9][9, 10]"},
				{"print([cast<Q&>(q), q = q2]); var l = [cast<Q&>(q), set(8)]; l[0].n = 50; print(q, l);", "[Q1, Q5]\nQ5[Q50, 8]"},
				{"shared_ptr<Q> hq = make_shared<Q>(3); print([cast<shared_ptr<Q>&>(hq), hq = make_shared<Q>(4)]);", "[Q3, Q4]"},
				{"xs[zero(8)] = cast<int&>(s); xs[zero(9) + 1] = (s > 0 ? cast<int&>(s) : 1); print(xs); xs[zero(1)] += cast<int&>(s); print(xs, s);", "[7, 8]\n[16, 8]1"},
				{"xs[zero(8)] = (s > 0 ? ref(s) : 1); map<int, int> m = {0: 1}; m[zero(9)] = cast<int&>(s); print(xs, m); at(4).n = cast<int&>(s); print(h.n, s);", "[7, 2]{0: 8}\n94"},
				{"print(two(cast<int&>(s), s = 8), cast<int&>(s) + set(9), (s > 0 ? cast<int&>(s) : 1) + set(1), `${cast<int&>(s)} ${s = 2}`);", "70817101 2"},
			}, "class Q { int n = 1; Q() { } Q(int k) { n = k; } string to_string() { return `Q${n}`; } } class H { int n = 1; } "
			   "int s = 7; string a = \"a\"; array<int> xs = [1, 2]; Q q; Q q2 = Q(5); H h; int& ref(int& x) { return x; } int two(int x, int y) { return x * 100 + y; } "
			   "int set(int v) { s = v; return v; } int zero(int v) { s = v; return 0; } H& at(int v) { s = v; return h; } ");
		});

		test("a_member_initializers_arguments_are_taken_in_order", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"class A { int n; A() : n(add(xs[0], bump())) {} } A a; print(a.n);", "1011"},
				{"class A { int n = add(xs[0], bump()); A() {} } A a; print(a.n);", "1011"},
				{"class A { W w; A() : w(xs[0], bump()) {} } A a; print(a.w.k);", "1011"},
				{"class A { int n; A(array<int>& p) : n(add(p[0], bump())) {} } A a(xs); print(a.n);", "1011"},
				{"class A { array<int> n; A() : n{xs[0], bump(), xs[0]} {} } A a; print(a.n);", "[1, 11, 11]"},
			}, "array<int> xs = [1, 2, 3]; int bump() { xs[0] += 10; return xs[0]; } int add(int a, int b) { return a * 1000 + b; } "
			   "class W { int k; W(int a, int b) { k = a * 1000 + b; } } ");
		});

		// f and m take their parameter by value, so only the argument itself writes the local
		test("a_local_read_ahead_of_a_call_whose_argument_writes_it_holds_its_value", [this]() {
			all({R"(
				int f(int a) { return a + 1; }
				int g(int a, int b) { return a * 10 + b; }
				float h(float a) { return a + 0.25; }
				string t(string a) { return a + "."; }
				class B { int k = 0; int m(int a) { return a + 1; } }
				string sums() { B b; int x = 1; string s = `${x + f(++x)} ${x + b.m(x += 1)} ${x - b.m(x++)} ${g(x, f(x = 9))} ${x * 100 + (x + f(x = 2))} ${f(x + f(--x))}`; return s + ` ${x}`; }
				string kinds() { float y = 1.5; string a = "a"; var v = 1; auto n = 6; return `${y + h(y = 7.5)} ${a + t(a += "b")} ${v + f(v = 4)} ${n + f(n <<= 1)}`; }
				string places() {
					array<int> held = [0, 0, 0, 0, 0, 0]; int x = 1; B b;
					held[f(++x)] = x;
					held[f(x = 4)] += x;
					b.k = x + f(x = 1);
					int low = 0;
					if (x < f(x++)) { low = x; }
					return `${held} ${b.k} ${low} ${x}`;
				}
				int loop(int n) { int s = 0; int i = 0; while (i < n) { s = (s + i * f(++i)) % 1000; } return s; }
				int own(int a) { return a + f(++a); }
				`${sums()} | ${kinds()} | ${places()} | ${loop(300)} ${own(1)}`;
			)"}, "4 6 -1 50 912 5 1 | 9.25 aab. 6 19 | [0, 0, 0, 1, 0, 2] 6 2 2 | 750 4");
		});
		test("a_running_frame_reads_its_local_ahead_of_a_callee_an_import_lets_write_it", [this]() {
			const auto file = jai::foundry::test_temp_directory() / "running_frame_module.jai";
			const std::string path = file.generic_string(), by_value = "int m(int a) { return a + 1; }", by_reference = "int m(int& a) { a = 50; return 1; }";
			const auto write = [&file](const std::string& text) { std::ofstream(file, std::ios::binary | std::ios::trunc) << text; };
			struct program { const char* change; std::string module, changed, text; const char* expected; };
			const std::vector<program> programs = {
				{ "a class whose field hides the method", "", "class D : B { var m = [](int& a) { a = 50; return 1; }; } B fresh() { return D(); }",
				    "class B { int m(int a) { return a + 1; } } B fresh() { return B(); } void again() { change(); string p = \"" + path + "\"; import(p); } "
				    "string go(int n) { B b = B(); int s = 0; for (int i = 0; i < n; ++i) { if (i == n / 2) { again(); b = fresh(); } int x = i % 7; s = (s * 3 + (x + b.m(x)) + x) % 10007; } return `${s}`; } go(4)", "276" },
				{ "a function declared again", by_value, by_reference,
				    "import \"" + path + "\"; string go() { int x = 1; change(); import(\"" + path + "\"); return `${x + m(x) + x * 1000}`; } go()", "50002" },
				{ "a function declared again while coroutines wait", by_value, by_reference,
				    "import \"" + path + "\"; coroutine int whole() { int x = 1; yield 0; yield x + m(x) + x * 1000; } coroutine int stored() { int x = 1; yield 0; int y = x + m(x) + x * 1000; yield y; } "
				    "var a = whole(); var b = stored(); a.next(); b.next(); change(); import(\"" + path + "\"); `${a.next()} ${b.next()}`", "50002 50002" },
			};
			for (const program& p : programs) {
				for (const char* backend : { "interpreter", "vm-reference", "register form", "register form, loops in it", "register form, blocks at once" }) {
					write(p.module);
					check_eq(std::string(p.expected), run(backend, { p.text }, [&](engine& e) {
						e.import_recheck_interval(0);
						e.add_function("change", [&]() -> script_int {
							const auto stamp = std::filesystem::last_write_time(file);
							write(p.changed);
							std::filesystem::last_write_time(file, stamp + std::chrono::seconds(4));
							return 0;
						});
					}), std::string(p.change) + ", " + backend);
				}
			}
			std::filesystem::remove(file);
		});
		test("a_last_holder_read_for_its_member_dies_ahead_of_the_push_and_after_the_store_whatever_its_destructor_does", [this]() {
			const auto runner = [](const std::string& fields, const std::string& more) {
				return "class Runner { " + fields + " int more() { return " + more + "; }" + R"(
					string go(int n) {
						string out = "";
						for (int i = 0; i < n; ++i) {
							int r = 2; float f = 0.5; bool b = false; g = make_shared<Hold>();
							try { g.st.push(Item(drop(i))); out += "pushed "; } catch (e) { out += e; }
							try { r = make_shared<Hold>().v; } catch (e) { out += e; }
							out += `${r} `; r = 2;
							try { r = make_shared<Hold>().st[0].x; } catch (e) { out += e; }
							out += `${r} `; r = 2;
							try { r = many()[0].v; } catch (e) { out += e; }
							out += `${r} `;
							try { f = Hold().w; } catch (e) { out += e; }
							try { b = kept(make_shared<Hold>())[0].on; } catch (e) { out += e; }
							out += `${f} ${b} ${more()}|`;
						}
						return out;
					}
				})";
			};
			const auto repeated = [](const std::string& text, int times) { std::string out; for (int i = 0; i < times; ++i) { out += text; } return out; };
			std::string locals;
			for (int i = 0; i < 60; ++i) { locals += "int q" + std::to_string(i) + " = n + " + std::to_string(i) + "; "; }
			const auto file = jai::foundry::test_temp_directory() / "last_holder_runner.jai";
			std::ofstream(file, std::ios::binary | std::ios::trunc) << runner("string pad = \"p\"; int a = 1; int c = 2;", "a * 10 + c");
			const std::string made = "pushed 5 1 5 1.5 true ", thrown = "x x 5 x 1 x 5 x x 1.5 true 1|";
			struct act { const char* what; std::string body, expected; };
			for (const act& a : { act{ "nothing", "", repeated(made + "1|", 6) }, act{ "throws", "throw \"x \";", repeated(thrown, 6) }, act{ "grows the stack", "deep(60);", repeated(made + "1|", 6) },
			                      act{ "reloads the running method's class", "if (runs == 7) { import(\"" + file.generic_string() + "\"); }", made + "1|" + repeated(made + "12|", 5) } }) {
				const std::string program = "class Item { int x = 0; Item(int a) { x = a; } } int deep(int n) { if (n <= 0) { return 0; } " + locals + "return deep(n - 1) + q0 + q59; } string seen = \"\"; int runs = 0;"
				    "class Hold { int v = 5; float w = 1.5; bool on = true; array<Item> st = [Item(1)]; ~Hold() { seen += `${st.size()}`; ++runs; " + a.body + " } }" + R"(
					shared_ptr<Hold> g = null; int drop(int i) { g = null; return i; }
					array<shared_ptr<Hold>> kept(shared_ptr<Hold> h) { return [h]; } array<Hold> many() { return [Hold()]; }
				)" + runner("int a = 1;", "a") + " Runner runner = Runner(); string out = runner.go(6); `${out} ${seen}`";
				for (const char* backend : { "interpreter", "vm", "vm-reference", "register form", "register form, loops in it", "register form, blocks at once" }) {
					check_eq(a.expected + " " + repeated("1", 36), run(backend, { program }), std::string("the destructor ") + a.what + ", " + backend);
				}
			}
			std::filesystem::remove(file);
		});
		test("an_operand_whose_destructor_throws_leaves_the_target_its_value", [this]() {
			const std::string program = "class H { ~H() { throw \"x\"; } } shared_ptr<H> mk() { return make_shared<H>(); } bool g = false; string out = \"\";\n"
				"class T { bool f = false; void go() { bool b = false; for (int i = 0; i < 3; ++i) { try { b = mk() != null; } catch (e) { out += e; } try { f = mk() != null; } catch (e) { out += e; }\n"
				"try { g = mk() != null; } catch (e) { out += e; } try { bool d = mk() != null; out += `${d}`; } catch (e) { out += e; } out += `${b} ${f} ${g}|`; } } }\nT t; t.go(); out";
			all({ program }, "xxxxfalse false false|xxxxfalse false false|xxxxfalse false false|");
		});
		test("each_way_a_callee_keeps_its_reference_counts", [this]() {
			all({keeper() + R"(
				void hand_on(int& r) { grab(r); }
				void hand_on_twice(int& r) { hand_on(r); }
				void alias(int& r) { int& q = r; kept = [&q]() { q = q + 1; return q; }; }
				void pick(int& r, bool t) { int other = 0; grab(t ? r : other); }
				int& same(int& r) { return r; }
				void any_grab(var& r) { kept = [&r]() { r = r + 1; return r; }; }
				void grab_of<T>(T& r) { kept = [&r]() { r = r + 1; return r; }; }
				namespace space { void grab_it(int& r) { grab(r); } }
				int a() { int b = 1; hand_on_twice(b); return b + kept(); }
				int c() { int b = 1; alias(b); return b + kept(); }
				int d() { int b = 1; pick(b, true); return b + kept(); }
				int e() { int b = 1; int& q = same(b); kept = [&q]() { q = q + 1; return q; }; return b + kept(); }
				int f() { int b = 1; any_grab(b); return b + kept(); }
				int g() { int b = 1; grab_of(b); return b + kept(); }
				int h() { int b = 1; space::grab_it(b); return b + kept(); }
				int i() { int b = 1; grab((b)); return b + kept(); }
				int j() { int b = 1; int other = 0; grab(other < 1 ? b : other); return b + kept(); }
				int k() { int b = 1; grab(cast<int&>(b)); return b + kept(); }
				int l() { int b = 1; auto keep = [](int& r) { kept = [&r]() { r = r + 1; return r; }; }; keep(b); return b + kept(); }
				int m() { int b = 1; var keep = grab; keep(b); return b + kept(); }
				void take_last(int& p, int v, int& r) { grab(r); }
				int n() { int b = 1; take_last(b, b, b); return b + kept(); }
				int preset(int& r, int extra = 3) { grab(r); return extra; }
				int o() { int b = 1; preset(b); return b + kept(); }
				`${a()} ${c()} ${d()} ${e()} ${f()} ${g()} ${h()} ${i()} ${j()} ${k()} ${l()} ${m()} ${n()} ${o()}`;
			)"}, "3 3 3 3 3 3 3 3 3 3 3 3 3 3");
		});

		test("every_later_operand_that_runs_code_counts", [this]() {
			all({keeper() + R"(
				class Vary {
					int operator*(const Vary& o) { return kept(); }
					int operator[](int i) { return kept(); }
					int operator-() { return kept(); }
					operator int() { return kept(); }
					int get() { return kept(); }
					int _get_seen() { return kept(); }
				}
				class Slot { int v = 0; }
				Vary u;
				int product() { int b = 1; grab(b); return b + u * u; }
				int element() { int b = 1; grab(b); return b + u[0]; }
				int scaled() { int b = 1; grab(b); return b + u[0] * 2; }
				int negated() { int b = 1; grab(b); return b + -u; }
				int converted() { int b = 1; grab(b); return b + cast<int>(u); }
				int method() { int b = 1; grab(b); return b + u.get(); }
				int accessor() { int b = 1; grab(b); return b + u.seen; }
				int made() { int b = 1; grab(b); return b + [kept()].size() + kept(); }
				int stored() { array<int> xs = [0, 0, 0, 0]; int b = 1; grab(b); xs[kept() + 0] = b; return xs[2]; }
				int field_stored() { array<Slot> xs = [Slot(), Slot(), Slot(), Slot()]; int b = 1; grab(b); for (int i = 0; i < 1; ++i) { xs[kept() + 0].v = b; } return xs[2].v; }
				`${product()} ${element()} ${scaled()} ${negated()} ${converted()} ${method()} ${accessor()} ${made()} ${stored()} ${field_stored()}`;
			)"}, "3 3 5 3 3 3 3 5 1 1");
		});

		// the vm compiles such a callee into its caller, whose local then stands for the parameter
		test("a_by_value_parameter_keeps_its_value_while_the_callee_runs_code", [this]() {
			all({keeper() + R"(
				class Vary { int operator*(const Vary& o) { return kept(); } int operator-() { return kept(); } operator int() { return kept(); } operator bool() { return kept() > 0; } int _get_seen() { return kept(); } }
				Vary u;
				int touch() { return kept(); }
				int two(int x, int y) { return x * 10 + y; }
				int calling(int v) { int a = kept(); return a * 10 + v; }
				int multiplying(int v) { return u * u * 10 + v; }
				int negating(int v) { return -u * 10 + v; }
				int reading(int v) { return u.seen * 10 + v; }
				int testing(int v) { if (u) { return v; } return 0; }
				int converting(int v) { int a = u; return a * 10 + v; }
				int a() { int b = 1; grab(b); return calling(b); }
				int c() { int b = 1; grab(b); return multiplying(b); }
				int d() { int b = 1; grab(b); return negating(b); }
				int e() { int b = 1; grab(b); return reading(b); }
				int f() { int b = 1; grab(b); return testing(b); }
				int g() { int b = 1; grab(b); return converting(b); }
				int h() { int b = 1; grab(b); return two(b, touch()); }
				int i() { int b = 1; grab(b); int s = 0; for (int i = 0; i < 2; ++i) { s = s * 100 + two(b, touch()); } return s; }
				`${a()} ${c()} ${d()} ${e()} ${f()} ${g()} ${h()} ${i()}`;
			)"}, "21 21 21 21 1 21 12 1223");
			all({R"(
				class P { int x = 1; }
				function<int()> kept = []() { return 5; };
				void grab(P& r) { kept = [&r]() { r.x = r.x + 1; return r.x; }; }
				void replace(P& r) { kept = [&r]() { P n; n.x = 7; r = n; return 7; }; }
				int calling(P v) { int a = kept(); return a * 10 + v.x; }
				int a() { P p; grab(p); return calling(p); }
				int c() { P p; replace(p); return calling(p); }
				`${a()} ${c()}`;
			)"}, "21 71");
		});

		test("methods_and_constructors_that_keep_their_reference_count", [this]() {
			all({keeper() + R"(
				class Holder {
					void take(int& r) {}
					static void take_static(int& r) { grab(r); }
					int sibling() { int b = 1; take(b); return b + kept(); }
					int own() { int b = 1; this.take(b); return b + kept(); }
				}
				class Keeper : Holder {
					override void take(int& r) { grab(r); }
					void operator()(int& r) { grab(r); }
				}
				class Made {
					int sum = 0;
					Made(int& r) { grab(r); }
				}
				class Base { Base(int& r) { grab(r); } }
				class Child : Base {
					int sum = 0;
					Child(int p) : Base(p) { sum = p + kept(); }
				}
				class Listed : Base {
					int sum = 0;
					Listed(int p) : Base(p), sum(p + kept()) {}
				}
				int through(shared_ptr<Holder> h) { int b = 1; h->take(b); return b + kept(); }
				int value() { Keeper k; int b = 1; k.take(b); return b + kept(); }
				int called() { Keeper k; int b = 1; k(b); return b + kept(); }
				int at_class() { int b = 1; Holder::take_static(b); return b + kept(); }
				int made() { int b = 1; Made m(b); return b + kept(); }
				int shared() { int b = 1; auto m = make_shared<Made>(b); return b + kept(); }
				auto k = make_shared<Keeper>();
				`${through(k)} ${value()} ${called()} ${at_class()} ${k->sibling()} ${k->own()} ${made()} ${shared()} ${Child(1).sum} ${Listed(1).sum}`;
			)"}, "3 3 3 3 3 3 3 3 3 3");
		});

		test("every_kind_of_local_a_reference_reaches_reads_in_order", [this]() {
			all({keeper() + R"(
				int parameter(int b) { grab(b); return b + kept(); }
				int looped() { int s = 0; for (int e : [1, 2]) { grab(e); s = s * 10 + (e + kept()); } return s; }
				int captured_loop() { int s = 0; for (int e : [1, 2]) { kept = [&e]() { e = e + 1; return e; }; s = s * 10 + (e + kept()); } return s; }
				int map_loop() { map<int, int> m; m[1] = 1; int s = 0; for (auto [x, y] : m) { grab(y); s = y + kept(); } return s; }
				int destructured() { var [p, q] = [1, 2]; kept = [&p]() { p = p + 1; return p; }; return p + kept(); }
				int caught() { try { throw 1; } catch (e) { kept = [&]() { e = e + 1; return e; }; return e + kept(); } return 0; }
				int later() { int s = 0; int b = 1; for (int i = 0; i < 3; ++i) { s = s * 10 + (b + kept()); grab(b); } return s; }
				int in_lambda() { auto f = [](int b) { grab(b); return b + kept(); }; return f(1); }
				coroutine int yielded() { int b = 1; grab(b); yield b + kept(); }
				int leaf() { int b = 1; grab(b); return b + kept(); }
				int in_loop() { int s = 0; for (int i = 0; i < 3; ++i) { s = s * 10 + leaf(); } return s; }
				string s = "";
				{ int b = 1; grab(b); int c = b + kept(); s = `${c}`; }
				for (int i = 0; i < 2; ++i) { int b = 1; grab(b); int c = b + kept(); s += `${c}`; }
				int before = later();
				`${parameter(1)} ${looped()} ${captured_loop()} ${map_loop()} ${destructured()} ${caught()} ${before} ${in_lambda()} ${yielded().next()} ${in_loop()} ${s}`;
			)"}, "3 35 35 3 3 3 435 3 3 333 333");
		});

		test("a_reference_to_a_component_reaches_the_whole_vector", [this]() {
			all({R"(
				using math::vec3;
				function<float()> kept;
				void grab(float& r) { kept = [&r]() { r = r + 1.0; return r; }; }
				void hand_on(vec3& w) { grab(w.x); }
				void alias(vec3& w) { float& q = w.x; kept = [&q]() { q = q + 1.0; return q; }; }
				float& first(vec3& w) { return w.x; }
				float bump(float& f) { f = f + 1.0; return f; }
				vec3 a() { vec3 v = vec3(1.0, 2.0, 3.0); grab(v.x); return v * kept(); }
				vec3 b() { vec3 v = vec3(1.0, 2.0, 3.0); hand_on(v); return v * kept(); }
				vec3 c() { vec3 v = vec3(1.0, 2.0, 3.0); alias(v); return v * kept(); }
				vec3 d() { vec3 v = vec3(1.0, 2.0, 3.0); float& q = first(v); kept = [&q]() { q = q + 1.0; return q; }; return v * kept(); }
				vec3 e() { vec3 v = vec3(1.0, 2.0, 3.0); float& q = v.x; kept = [&q]() { q = q + 1.0; return q; }; return v * kept(); }
				vec3 f() { vec3 v = vec3(1.0, 2.0, 3.0); grab(cast<float&>(v.x)); return v * kept(); }
				vec3 g() { vec3 v = vec3(1.0, 2.0, 3.0); return v * bump(v.x); }
				vec3 h() { vec3 v = vec3(1.0, 2.0, 3.0); return v * math::abs(v.x = 2.0); }
				vec3 i() { vec3 v = vec3(1.0, 2.0, 3.0); return v * math::abs(++v.x); }
				`${a()} ${b()} ${c()} ${d()} ${e()} ${f()} ${g()} ${h()} ${i()}`;
			)"}, "(2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0) (2.0, 4.0, 6.0)");
		});

		test("containers_and_strings_read_in_order", [this]() {
			all({R"(
				function<int()> refill;
				function<string()> longer;
				void grab(array<int>& r) { refill = [&r]() { r = [9, 9, 9]; return 1; }; }
				void grab_text(string& r) { longer = [&r]() { r = r + "x"; return r; }; }
				int element() { array<int> xs = [1, 2, 3]; grab(xs); return xs[refill()]; }
				int scaled() { array<int> xs = [1, 2, 3]; grab(xs); return xs[0] * 100 + xs[refill() + 1]; }
				string joined() { string s = "a"; grab_text(s); return s + longer(); }
				string built() { string s = "a"; grab_text(s); s = s + longer(); s += longer(); return s; }
				bool same() { string s = "a"; grab_text(s); return s == longer(); }
				int under_a_sum() { array<int> xs = [1, 2, 3]; grab(xs); return xs[0 + refill()]; }
				int pushed() { array<int> xs = []; grab(xs); xs.push(refill()); return xs.size(); }
				int replace(array<int>& r) { r = [7, 7]; return 1; }
				int by_a_callee() { array<int> xs = [1, 2]; return xs[0 + replace(xs)]; }
				int under_an_element() { array<int> xs = [1, 2]; array<int> ys = [1, 0]; return xs[ys[0 + replace(xs)]]; }
				int called() {
					function<int(int)> f = [](int x) { return x; };
					auto hold = [](function<int(int)>& r) -> function<int()> { return [&r]() { r = [](int x) { return 100; }; return 1; }; };
					function<int()> swap = hold(f);
					return f(swap());
				}
				`${element()} ${scaled()} ${joined()} ${built()} ${same()} ${under_a_sum()} ${pushed()} ${by_a_callee()} ${under_an_element()} ${called()}`;
			)"}, "9 109 aax aaxxaaxx false 9 4 7 7 1");
		});

		// the call is made on what the receiver's variable, field or static holds once the arguments ran, as on an element and on a T& argument
		test("a_method_is_called_on_what_its_receiver_holds_after_the_arguments", [this]() {
			struct receiver { const char* place; const char* program; };
			struct call { const char* type; const char* before; const char* after; const char* text; const char* expected; const char* shown = ""; };
			static const receiver receivers[] = {
				{ "xs", "$type xs = $before; int re() { xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${xs$shown}`; } go()" },
				{ "xs", "$type xs = $before; int re() { xs = $after; return 1; } var r = 0; $call; `${r} ${xs$shown}`" },
				{ "xs", "var xs = $before; int re() { xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${xs$shown}`; } go()" },
				{ "xs", "string go() { $type xs = $before; auto re = [&xs]() { xs = $after; return 1; }; var r = 0; $call; return `${r} ${xs$shown}`; } go()" },
				{ "xs", "string go() { var xs = $before; auto re = [&xs]() { xs = $after; return 1; }; var r = 0; $call; return `${r} ${xs$shown}`; } go()" },
				{ "xs", "string go() { $type xs = $before; auto re = [&xs]() { xs = $after; return 1; }; auto f = [&xs, &re]() { var r = 0; $call; return r; }; var q = f(); return `${q} ${xs$shown}`; } go()" },
				{ "xs", "$type ys = $before; int re() { ys = $after; return 1; } string go($type& xs) { var r = 0; $call; return `${r} ${xs$shown}`; } go(ys)" },
				{ "same()", "$type xs = $before; $type& same() { return xs; } int re() { xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${xs$shown}`; } go()" },
				{ "xs", "class G { $type xs = $before; int re() { xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${xs$shown}`; } } G().go()" },
				{ "this.xs", "class G { $type xs = $before; int re() { xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${xs$shown}`; } } G().go()" },
				{ "g.xs", "class G { $type xs = $before; } G g = G(); int re() { g.xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${g.xs$shown}`; } go()" },
				{ "g.xs", "class G { var xs = $before; } var g = G(); int re() { g.xs = $after; return 1; } var r = 0; $call; `${r} ${g.xs$shown}`" },
				{ "g.h.xs", "class H { $type xs = $before; } class G { H h = H(); } G g = G(); int re() { g.h.xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${g.h.xs$shown}`; } go()" },
				{ "G::xs", "class G { static $type xs = $before; } int re() { G::xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${G::xs$shown}`; } go()" },
				{ "ns::xs", "namespace ns { $type xs = $before; } int re() { ns::xs = $after; return 1; } string go() { var r = 0; $call; return `${r} ${ns::xs$shown}`; } go()" },
				{ "g[0]", "array<$type> g = [$before]; int re() { g[0] = $after; return 1; } string go() { var r = 0; $call; return `${r} ${g[0]$shown}`; } go()" },
			};
			static const char* ints = "array<int>";
			static const char* counts = "map<string, int>";
			static const call calls[] = {
				{ ints, "[3, 1, 2]", "[10, 20]", "$place.push(re())", "0 [10, 20, 1]" },
				{ ints, "[3, 1, 2]", "[10, 20]", "$place.insert(re(), 7)", "0 [10, 7, 20]" },
				{ ints, "[3, 1, 2]", "[10, 20]", "$place.erase(re())", "0 [10]" },
				{ ints, "[3, 1, 2]", "[10, 20]", "$place.resize(re())", "0 [10]" },
				{ ints, "[3, 1, 2]", "[10, 20]", "r = $place.contains(re() * 10)", "true [10, 20]" },
				{ ints, "[3, 1, 2]", "[10, 20]", "$place.sort([&](int a, int b) { re(); return a < b; })", "0 [10, 20]" },
				{ counts, "{\"a\": 1}", "{\"b\": 2, \"d\": 4}", "r = $place.get(\"b\", re())", "2 {\"b\": 2, \"d\": 4}" },
				{ counts, "{\"a\": 1}", "{\"b\": 2, \"d\": 4}", "r = $place.contains(re() == 1 ? \"b\" : \"a\")", "true {\"b\": 2, \"d\": 4}" },
				{ counts, "{\"a\": 1}", "{\"b\": 2, \"d\": 4}", "$place.erase(re() == 1 ? \"b\" : \"a\")", "0 {\"d\": 4}" },
				{ "string", "\"ab\"", "\"xyz\"", "r = $place.substr(re())", "yz xyz" },
				{ "string", "\"ab\"", "\"xyz\"", "$place.append(re() == 1 ? \"!\" : \"?\")", "0 xyz!" },
				{ "string", "\"ab\"", "\"xyz\"", "$place.insert(re(), \"-\")", "0 x-yz" },
				{ "Num", "Num(10)", "Num(50)", "r = $place.hit(re())", "49 49", ".v" },
				{ "Num", "Num(10)", "Num(50)", "r = $place.hit(1, re())", "48 48", ".v" },
				{ "Based", "Based(10)", "Based(50)", "r = $place.hit(re())", "49 49", ".v" },
				{ "Counter", "Counter(10)", "Counter(50)", "r = $place.hit(re())", "49 49", ".v" },
				{ "vec3", "vec3(3, 0, 0)", "vec3(7, 0, 0)", "r = $place.dot(vec3(re(), 0, 0))", "7.0 7.0", ".x" },
			};
			const std::string classes = "using math::vec3; class Num { int v; Num(int k) { v = k; } int hit(int d) { v -= d; return v; } int hit(int d, int e) { v -= d + e; return v; } }\n"
			                            "class Based : Counter { Based(int k) : super(k) {} }\n";
			for (const receiver& r : receivers) {
				for (const call& c : calls) {
					const std::string text = filled(c.text, "$place", r.place);
					all({classes + filled(filled(filled(filled(filled(r.program, "$shown", c.shown), "$call", text), "$type", c.type), "$before", c.before), "$after", c.after)}, c.expected, text + " in " + r.program);
				}
			}
		});

		test("a_class_receiver_is_what_its_name_holds_then_and_a_handle_the_one_found_first", [this]() {
			const std::string classes = "class H { int v; H(int k) { v = k; } int hit(int d) { v -= d; return v; } int both(int d, int e) { v -= d + e; return v; } int into(int& d, int e) { v -= d + e; d = 7; return v; } }\n"
			                            "class O { int hit(int d) { return 5; } } class F { var f = [](int d) { return 1; }; }\n"
			                            "string told(function<int()> f) { try { return `${f()}`; } catch (e) { return e; } }\n";
			struct row { const char* what; const char* program; const char* expected; };
			static const row rows[] = {
				{ "a handle", "$H h = make_shared<H>(10); auto old = h; int re() { h = make_shared<H>(50); return 1; } int go() { return h.hit(re()); } `${go()} ${old.v} ${h.v}`", "9 9 50" },
				{ "a handle's var", "class W { var h = H(10); } W w; int re() { w.h = H(50); return 1; } int go(W& p) { return p.h.hit(re()); } `${go(w)} ${w.h.v}`", "49 49" },
				{ "through a handle", "class W { var h = H(10); } $W w = make_shared<W>(); auto old = w; int re() { w.h = H(50); w = make_shared<W>(); return 1; } int go() { return w.h.hit(re()); } `${go()} ${old.h.v} ${w.h.v}`", "49 49 10" },
				{ "another class", "var h = H(10); int re() { h = O(); return 1; } int go() { return h.hit(re()); } told([]() { return go(); })", "5" },
				{ "no object", "var h = H(10); int re() { h = 5; return 1; } int go() { return h.hit(re()); } told([]() { return go(); })", "int has no member 'hit'" },
				{ "no object any more, by a var&", "var h = H(10); int re() { h = 5; return 1; } int go(var& r) { return r.hit(re()); } told([]() { return go(h); })", "int has no member 'hit'" },
				{ "a var another function names", "var h = H(10); int re() { h = H(50); return 1; } int go(H& r) { return r.hit(re()); } `${go(h)} ${h.v}`", "49 49" },
				{ "no such method", "var h = H(10); int ran = 0; int re() { ran = 1; return 1; } int go() { return h.hut(re()); } told([]() { return go(); }) + ` ${ran}`", "H has no member 'hut' 0" },
				{ "null", "var h = null; int ran = 0; int re() { ran = 1; return 1; } int go() { return h.hit(re()); } told([]() { return go(); }) + ` ${ran}`", "Cannot call 'hit' on null ('h' is null) 0" },
				{ "earlier arguments by value", "$V h = H(10); int k = 1; int re() { k = 100; h = H(50); return 1; } int go() { return h.both(k, re()); } `${go()} ${h.v}`", "48 48" },
				{ "earlier arguments by reference", "$V h = H(10); int k = 1; int re() { k = 20; h = H(50); return 1; } int go() { return h.into(k, re()); } `${go()} ${h.v} ${k}`", "29 29 7" },
				{ "by reference through a T&", "$V h = H(10); int k = 1; int re() { k = 20; h = H(50); return 1; } int go(H& r) { return r.into(k, re()); } `${go(h)} ${h.v} ${k}`", "29 29 7" },
				{ "by reference at the end of a path", "class W { $V h = H(10); } W w; int k = 1; int re() { k = 20; w.h = H(50); return 1; } int go() { return w.h.into(k, re()); } `${go()} ${w.h.v} ${k}`", "29 29 7" },
				{ "an element's name whose element is gone", "array<H> a = [H(10)]; int re() { a.clear(); return 1; } int go(H& r) { return r.hit(re()); } told([]() { return go(a[0]); })", "Reference to a removed array element" },
				{ "one gone before the arguments", "array<H> a = [H(10)]; int ran = 0; int re() { ran = 1; return 1; } int go(H& r) { a.clear(); return r.hit(re()); } told([]() { return go(a[0]); }) + ` ${ran}`", "Reference to a removed array element 0" },
				{ "an array's name gone before the arguments", "array<array<int>> a = [[1]]; int ran = 0; int re() { ran = 1; return 1; } int go(array<int>& r) { a.clear(); r.push(re()); return 0; } told([]() { return go(a[0]); }) + ` ${ran}`", "Reference to a removed array element 0" },
				{ "an element's name whose element moved", "array<H> a = [H(10)]; int re() { a.insert(0, H(50)); return 1; } int go(H& r) { return r.hit(re()); } `${go(a[0])} ${a[0].v} ${a[1].v}`", "9 50 9" },
				{ "a call's element moved", "array<H> a = [H(1), H(10)]; H& at(int i) { return a[i]; } int re() { a.insert(0, H(50)); return 1; } int go() { return at(1).hit(re()); } `${go()} ${a[1].v} ${a[2].v}`", "9 1 9" },
				{ "a call's element gone", "array<H> a = [H(1), H(10)]; H& at(int i) { return a[i]; } int re() { a.clear(); return 1; } int go() { return at(1).hit(re()); } told([]() { return go(); })", "Reference to a removed array element" },
				{ "a method's element gone", "class A { array<H> a = [H(10)]; H& at(int i) { return a[i]; } int re() { a.clear(); return 1; } int go() { return at(0).hit(re()) + this.at(0).hit(re()); } } A o; told([]() { return o.go(); })", "Reference to a removed array element" },
				{ "a call's array moved", "array<array<int>> a = [[1]]; array<int>& at(int i) { return a[i]; } int re() { a.insert(0, [2]); return 9; } void go() { at(0).push(re()); } go(); `${a}`", "[[2], [1, 9]]" },
				{ "a call's reference to a handle", "$H h = make_shared<H>(10); auto old = h; $H& at() { return h; } int re() { h = make_shared<H>(50); return 1; } int go() { return at().hit(re()); } `${go()} ${old.v} ${h.v}`", "9 9 50" },
				{ "a function field", "F h; int re() { h.f = [](int d) { return 2; }; return 1; } int go() { return h.f(re()); } `${go()}`", "1" },
				{ "a handle's function field", "$F h = make_shared<F>(); int re() { h.f = [](int d) { return 2; }; return 1; } int go() { return h.f(re()); } `${go()}`", "1" },
				{ "this's function field", "class K { var f = [](int d) { return 1; }; int re() { f = [](int d) { return 2; }; return 1; } int go() { return this.f(re()); } } K h; `${h.go()}`", "1" },
				{ "a call's object's function field", "auto h = make_shared<F>(); shared_ptr<F> get() { return h; } int re() { h.f = [](int d) { return 2; }; return 1; } int go() { return get().f(re()); } `${go()}`", "1" },
				{ "in a loop", "int go(int n) { var h = H(0); auto re = [&h]() { h = H(50); return 1; }; int s = 0; for (int i = 0; i < n; ++i) { h = H(10); s += h.hit(re()); } return s; } `${go(3)} ${go(200)}`", "147 9800" },
				{ "a T& in a loop", "int leaf(array<H>& a) { a.insert(0, H(50)); return 1; } int go(int n) { array<H> a = []; int s = 0; for (int i = 0; i < n; ++i) { a.clear(); a.push(H(10)); H& r = a[0]; s += r.hit(leaf(a)); } return s; } `${go(3)} ${go(200)}`", "27 1800" },
				{ "a T& a leaf leaves without its element", "int leaf(array<H>& a) { a.clear(); return 1; } int go(array<H>& a) { H& r = a[0]; int s = r.hit(leaf(a)); return s; } array<H> a = [H(10)]; told([]() { return go(a); })", "Reference to a removed array element" },
				{ "a handle its T& named, whose element is gone", "array<$H> a = [make_shared<H>(10)]; int re() { a.clear(); return 1; } int go() { $H& r = a[0]; return r.hit(re()); } `${go()}`", "9" },
				{ "such a parameter", "array<$H> a = [make_shared<H>(10)]; int re() { a.clear(); return 1; } int go($H& r) { return r.hit(re()); } `${go(a[0])}`", "9" },
				{ "such a capture", "array<$H> a = [make_shared<H>(10)]; int re() { a.clear(); return 1; } int go() { $H& r = a[0]; auto f = [&r]() { return r.hit(re()); }; return f(); } `${go()}`", "9" },
				{ "such a loop's", "array<$H> a = [make_shared<H>(10), make_shared<H>(20)]; int re() { a.clear(); return 1; } int go() { int s = 0; for ($H& r : a) { s += r.hit(re()); } return s; } `${go()}`", "9" },
				{ "such a program's", "array<$H> a = [make_shared<H>(10)]; int re() { a.clear(); return 1; } $H& r = a[0]; `${r.hit(re())}`", "9" },
				{ "such a map's", "map<string, $H> m = {a: make_shared<H>(10)}; int re() { m.clear(); return 1; } int go() { $H& r = m[\"a\"]; return r.hit(re()); } `${go()}`", "9" },
				{ "such an element replaced", "array<$H> a = [make_shared<H>(10)]; int re() { a[0] = make_shared<H>(50); return 1; } int go() { $H& r = a[0]; return r.hit(re()); } `${go()} ${a[0].v}`", "9 50" },
				{ "a member of the handle its T& named", "class W { var h = H(10); } array<$W> a = [make_shared<W>()]; int re() { a.clear(); return 1; } int go() { $W& r = a[0]; return r.h.hit(re()); } `${go()}`", "9" },
				{ "a number, an element and an operator's object over it", "class V { int n = 3; H operator+(int d) { return H(n + d); } } class W { int n = 3; var l = [7, 8]; var v = V(); } array<$W> a; int re() { a.clear(); return 1; } $W& at() { a = [make_shared<W>()]; return a[0]; } string go() { $W& r = at(); int n = r.n + re(); $W& s = at(); int l = s.l[re()]; $W& t = at(); return `${n} ${l} ${(t.v + re()).v}`; } go()", "4 8 4" },
				{ "a handle in the object its T& named", "class W { $H h = make_shared<H>(10); } array<W> a = [W()]; int re() { a.clear(); return 1; } int go() { W& r = a[0]; return r.h.hit(re()); } `${go()}`", "9" },
				{ "a member of the object its T& named, whose element is gone", "class W { var h = H(10); } array<W> a = [W()]; int re() { a.clear(); return 1; } int go() { W& r = a[0]; return r.h.hit(re()); } told([]() { return go(); })", "Reference to a removed array element" },
				{ "a string its var& named", "array<var> a = [\"ab\"]; int re() { a.insert(0, 1); return 1; } int go() { var& r = a[0]; return r.substr(re()).size(); } `${go()} ${a}`", "1 [1, \"ab\"]" },
				{ "a handle a later argument assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; int r = h.both(1, (h = g).v); return `${r} ${old.v} ${h.v}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 50" },
				{ "one an earlier argument assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; int r = h.both((h = g).v, 1); return `${r} ${old.v} ${h.v}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 50" },
				{ "one a leaf's argument assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; int r = h.both(1, id((h = g).v)); return `${r} ${old.v} ${h.v}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 50" },
				{ "one a leaf assigns by its T&", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; int r = h.both(1, id(set(h))); return `${r} ${old.v} ${h.v}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 50" },
				{ "one its alias assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; $H& q = h; int r = h.both(1, (q = g).v); return `${r} ${old.v} ${h.v}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 50" },
				{ "one an argument clears", "$H g = make_shared<H>(50); int id(int a) { return a; } int set($H& x) { x = g; return 50; } string go($H h) { auto old = h; int r = h.both(1, (h = null) == null ? 50 : 0); return `${r} ${old.v} ${h == null}`; } for (int i = 0; i < 3; ++i) { go(make_shared<H>(10)); } go(make_shared<H>(10))", "-41 -41 true" },
				{ "a field holding a handle an argument assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } class W { $H h = make_shared<H>(10); int re() { h = g; return 50; } string go() { auto old = h; int r = h.both(1, (h = g).v); return `${r} ${old.v} ${h.v}`; } } for (int i = 0; i < 3; ++i) { W().go(); } W().go()", "-41 -41 50" },
				{ "such a field a sibling assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } class W { $H h = make_shared<H>(10); int re() { h = g; return 50; } string go() { auto old = h; int r = h.both(1, re()); return `${r} ${old.v} ${h.v}`; } } for (int i = 0; i < 3; ++i) { W().go(); } W().go()", "-41 -41 50" },
				{ "such a field a leaf's argument assigns", "$H g = make_shared<H>(50); int id(int a) { return a; } class W { $H h = make_shared<H>(10); int re() { h = g; return 50; } string go() { auto old = h; int r = h.both(1, id(re())); return `${r} ${old.v} ${h.v}`; } } for (int i = 0; i < 3; ++i) { W().go(); } W().go()", "-41 -41 50" },
				{ "a coroutine's", "var h = H(10); coroutine int parked() { yield h.hit((yield 1) == null ? 1 : 0); } auto c = parked(); c.next(); h = H(50); `${c.next()} ${h.v}`", "49 49" },
			};
			for (const row& r : rows) {
				const std::string program = classes + r.program;
				for (const bool typed : { true, false }) {
					if (!typed && program.find('$') == std::string::npos) { continue; }
					const auto named = [&](const std::string& text, const char* name, const char* declared) { return filled(text, name, typed ? declared : "var"); };
					all({ named(named(named(named(program, "$H", "shared_ptr<H>"), "$W", "shared_ptr<W>"), "$F", "shared_ptr<F>"), "$V", "H") }, r.expected, std::string(r.what) + (typed ? ", typed" : ", var"));
				}
			}
			for (const char* type : { "D", "var" }) {
				all({ filled("string log = \"\"; class D { ~D() { log += \"~\"; } void take(int n) { log += \"!\"; } } $T h = D(); int re() { log += \"(\"; h = D(); log += \")\"; return 0; } string go() { log = \"\"; h.take(re()); return log; }\n"
				             "string first = go(); log = \"\"; h.take(re()); first + log", "$T", type) }, "(~)!(~)!", std::string("the object replaced dies at the assignment, ") + type);
			}
		});

		test("a_receiver_whose_kind_an_argument_changes_answers_as_the_new_value", [this]() {
			static const char* receivers[][2] = {
				{ "x", "var x = $before; int re() { n = n + 1; x = $after; return 1; } string go() { var r = 0; try { $call; } catch (e) { r = e; } return `${n} ${r} ${show(x)}`; } go()" },
				{ "x", "int go_n = 0; string go() { var x = $before; auto re = [&x]() { n = n + 1; x = $after; return 1; }; var r = 0; try { $call; } catch (e) { r = e; } return `${n} ${r} ${show(x)}`; } go()" },
				{ "this.x", "class G { var x = $before; int re() { n = n + 1; x = $after; return 1; } string go() { var r = 0; try { $call; } catch (e) { r = e; } return `${n} ${r} ${show(x)}`; } } G().go()" },
				{ "g.x", "class G { var x = $before; } G g = G(); int re() { n = n + 1; g.x = $after; return 1; } string go() { var r = 0; try { $call; } catch (e) { r = e; } return `${n} ${r} ${show(g.x)}`; } go()" },
			};
			static const char* calls[][4] = {
				{ "[1]", "P()", "$place.push(re())", "1 0 P:1" },
				{ "[1]", "{\"a\": 1}", "$place.push(re())", "1 map has no member 'push'; read the key as [\"push\"] {\"a\": 1}" },
				{ "[1]", "5", "$place.push(re())", "1 int has no member 'push' 5" },
				{ "[1]", "null", "$place.push(re())", "1 Cannot call 'push' on null ('x' is null) null" },
				{ "[1]", "null", "$place?.push(re())", "1 0 null" },
				{ "[1, 2]", "\"ab\"", "r = $place.contains(re() == 1 ? \"b\" : \"c\")", "1 true ab" },
				{ "\"ab\"", "[1, 2]", "r = $place.contains(re())", "1 true [1, 2]" },
				{ "\"ab\"", "[7, 8]", "$place.insert(re(), 3)", "1 0 [7, 3, 8]" },
				{ "\"ab\"", "P()", "$place.insert(re(), 3)", "1 0 P:ins" },
				{ "\"ab\"", "5", "r = $place.substr(re())", "1 int has no member 'substr' 5" },
				{ "[1]", "[2]", "$place.nope(re())", "0 array has no member 'nope' [1]" },
				{ "null", "[2]", "$place.push(re())", "0 Cannot call 'push' on null ('x' is null) null" },
			};
			const std::string shared = "int n = 0; class P { string got = \"P:\"; void push(int v) { got += `${v}`; } void insert(int a, int b) { got += \"ins\"; } }\n"
			                           "string show(var v) { if (reflect::type_of(v) == \"P\") { return v.got; } return `${v}`; }\n";
			for (const auto& r : receivers) {
				for (const auto& c : calls) {
					const std::string text = filled(c[2], "$place", r[0]);
					all({shared + filled(filled(filled(r[1], "$call", text), "$before", c[0]), "$after", c[1])}, c[3], text + " in " + r[1]);
				}
			}
		});

		// a null is a value: only an object is the receiver of its operator
		test("a_null_left_operand_stays_the_null_it_was", [this]() {
			const std::string places = "class P { var n = null; } var n = null; P p; auto h = make_shared<P>(); array<var> a = [null]; array<P> ps = [P()]; array<shared_ptr<P>> hs = [make_shared<P>()];\n"
			                           "int re() { n = 1; p.n = 1; h.n = 1; a[0] = 1; ps[0].n = 1; hs[0].n = 1; return 1; } int gone() { a.clear(); ps.clear(); hs.clear(); return 1; } ";
			for (const char* read : { "return n", "return p.n", "return h.n", "return a[0]", "return ps[0].n", "return hs[0].n", "var& r = n; return r", "var& r = a[0]; return r", "var& r = p.n; return r", "P& r = p; return r.n",
			                          "P& r = ps[0]; return r.n", "shared_ptr<P>& r = hs[0]; return r.n", "var& r = hs[0]; return r.n" }) {
				all({ places + "bool go() { " + read + " == re(); } `${go()}`" }, "false", read);
				if (std::string(read).find("& r = ") != std::string::npos) { all({ places + "bool go() { " + read + " == gone(); } `${go()}`" }, "false", std::string(read) + ", gone by then"); }
			}
			all({ places + "`${n == re()} ${n}`" }, "false 1", "at the top level");
		});

		test("a_receivers_old_value_is_gone_once_an_argument_replaced_it", [this]() {
			const std::string shared = "string log = \"\"; class D { ~D() { log += \"~\"; } } int re() { log += \"(\"; replace(); log += \")\"; return 0; }\n";
			for (const auto& [declared, place] : std::vector<std::pair<std::string, std::string>>{ { "array<D> xs = [];", "xs" }, { "var xs = [];", "xs" }, { "class G { array<D> xs = []; } G g = G();", "g.xs" }, { "class G { static array<D> xs = []; }", "G::xs" } }) {
				all({shared + declared + " void replace() { " + place + " = []; } string go() { " + place + ".push(D()); log = \"\"; " + place + ".resize(re()); log += \".\"; return log; } go()"}, "(~).", place);
			}
		});

		test("a_field_receiver_names_the_field_of_the_object_evaluation_saw", [this]() {
			const std::string shared = "class G { array<int> xs = [1]; G() {} G(int n) { xs = [n, n]; } }\n";
			all({shared + "G g = G(); int re() { g = G(5); return 9; } g.xs.push(re()); `${g.xs}`"}, "[5, 5, 9]", "an assignment writes the object");
			all({shared + "var g = G(); var old = g; int re() { g = G(5); return 9; } g.xs.push(re()); `${g.xs} ${old.xs}`"}, "[5, 5, 9] [1]", "a var takes another");
			all({shared + "var g = G(); int re() { g = G(5); return 9; } g.xs.push(re()); `${g.xs}`"}, "[5, 5, 9]", "and drops the only one");
			all({shared + "G make() { return G(4); } int re() { return 9; } bool go() { make().xs.push(re()); return make().xs.contains(re() - 5); } go()"}, "true", "a temporary's field");
		});

		// a.b.xs.push(re()): the members after the last handle are read when the call is made, a handle is the one the arguments found
		test("a_receiver_path_is_read_from_its_variable_or_its_last_handle_when_the_call_is_made", [this]() {
			const std::string classes = "class St { array<int> xs = [1]; var vs = [1]; string s = \"ab\"; St() {} St(int n) { xs = [n]; vs = [n]; s = \"xy\"; } }\n"
			                            "class In { St in; shared_ptr<St> h = make_shared<St>(); In() {} In(int n) { in = St(n); h = make_shared<St>(n); } }\n";
			struct row { const char* what; const char* program; const char* expected; };
			const std::vector<row> rows = {
				{ "a local", "string go() { $St p = St(); auto re = [&p]() { p = St(8); return 2; }; p.$m.push(re()); return `${p.$m}`; } go()", "[8, 2]" },
				{ "a T& parameter", "$St g = St(); int re() { g = St(8); return 2; } void go($St& p) { p.$m.push(re()); } go(g); `${g.$m}`", "[8, 2]" },
				{ "a bare field", "class Own { $St p = St(); int re() { p = St(8); return 2; } string go() { p.$m.push(re()); return `${p.$m}`; } } Own().go()", "[8, 2]" },
				{ "this's field", "class Own { $St p = St(); int re() { p = St(8); return 2; } string go() { this.p.$m.push(re()); return `${p.$m}`; } } Own().go()", "[8, 2]" },
				{ "a program variable", "$St p = St(); int re() { p = St(8); return 2; } void go() { p.$m.push(re()); } go(); `${p.$m}`", "[8, 2]" },
				{ "at the top level", "$St p = St(); int re() { p = St(8); return 2; } p.$m.push(re()); `${p.$m}`", "[8, 2]" },
				{ "a static", "class C { static $St p = St(); } int re() { C::p = St(8); return 2; } void go() { C::p.$m.push(re()); } go(); `${C::p.$m}`", "[8, 2]" },
				{ "a namespace's variable", "namespace ns { $St p = St(); int re() { p = St(8); return 2; } void go() { p.$m.push(re()); } } ns::go(); ns::p.$m.push(ns::re()); `${ns::p.$m}`", "[8, 2]" },
				{ "through the outer value", "$In o = In(); int re() { o = In(8); return 2; } void go() { o.in.$m.push(re()); } go(); `${o.in.$m}`", "[8, 2]" },
				{ "the inner value", "$In o = In(); int re() { o.in = St(8); return 2; } void go() { o.in.$m.push(re()); } go(); `${o.in.$m}`", "[8, 2]" },
				{ "the member itself", "$St p = St(); int re() { p.$m = [8]; return 2; } void go() { p.$m.push(re()); } go(); `${p.$m}`", "[8, 2]" },
				{ "a handle", "$H h = make_shared<St>(); $H old = h; int re() { h = make_shared<St>(8); return 2; } void go() { h->$m.push(re()); } go(); `${old->$m} ${h->$m}`", "[1, 2] [8]" },
				{ "the only handle", "$H h = make_shared<St>(); int re() { h = make_shared<St>(8); return 2; } void go() { h->$m.push(re()); } go(); `${h->$m}`", "[8]" },
				{ "a handle's member", "$H h = make_shared<St>(); int re() { h->$m = [8]; return 2; } void go() { h->$m.push(re()); } go(); `${h->$m}`", "[8, 2]" },
				{ "a handle on the path", "$In o = In(); $H old = o.h; int re() { o.h = make_shared<St>(8); return 2; } void go() { o.h->$m.push(re()); } go(); `${old->$m} ${o.h->$m}`", "[1, 2] [8]" },
				{ "the value that held the handle", "$In o = In(); $H old = o.h; int re() { o = In(8); return 2; } void go() { o.h->$m.push(re()); } go(); `${old->$m} ${o.h->$m}`", "[1, 2] [8]" },
				{ "a call's handle", "$H h = make_shared<St>(); shared_ptr<St> get() { return h; } int re() { h->$m = [8]; return 2; } void go() { get()->$m.push(re()); } go(); `${h->$m}`", "[8, 2]" },
				{ "an accessor's handle", "class A { $H h = make_shared<St>(); shared_ptr<St> _get_g() { return h; } } A a; int re() { a.h->$m = [8]; return 2; } void go() { a.g->$m.push(re()); } go(); `${a.h->$m}`", "[8, 2]" },
			};
			for (const char* member : { "xs", "vs" }) {
				for (const bool typed : { true, false }) {
					for (const row& r : rows) {
						const std::string program = filled(filled(filled(filled(r.program, "$m", member), "$St", typed ? "St" : "var"), "$In", typed ? "In" : "var"), "$H", typed ? "shared_ptr<St>" : "var");
						all({ classes + program }, r.expected, std::string(r.what) + ", " + member + (typed ? ", typed" : ", var"));
					}
				}
			}
			all({ classes + "St p; int re() { p = St(8); return 1; } void go() { p.s.insert(re(), \"-\"); } go(); p.s" }, "x-y", "a string");
			all({ classes + "shared_ptr<St> h = make_shared<St>(); auto old = h; int re() { h = make_shared<St>(8); return 1; } h->s.insert(re(), \"-\"); `${old->s} ${h->s}`" }, "a-b xy", "a handle's string");
			all({ classes + "shared_ptr<St> h; int ran = 0; int re() { ran = 1; return 2; } void go() { h->xs.push(re()); } string r = \"\"; try { go(); } catch (e) { r = \"raised\"; } `${r} ${ran}`" }, "raised 0", "a null handle raises ahead of the arguments");
			all({ classes + "var p = St(); int re() { p = 5; return 2; } string r = \"none\"; try { p.xs.push(re()); } catch (e) { r = \"raised\"; } r" }, "raised", "a variable that holds no such member then");
		});

		// h.part.m(re()) where re() lets go of the last handle: the owner ends there, as in C++, and the part once its call is over
		test("a_class_value_called_on_over_a_handle_outlives_its_owner", [this]() {
			const std::string classes = "string log = \"\"; class S { weak_ptr<Shop> back; int n = 1; ~S() { log += \"~S \"; } void hit(int d) { n += d; log += `hit${n} `; } void look(int d) { auto s = back.lock(); log += s == null ? \"gone \" : `lives${s.other} `; } }\n"
			                            "class Mid { S s; } class Shop { $member; int other = 7; ~Shop() { log += \"~Shop \"; } }\n"
			                            "shared_ptr<Shop> make() { auto s = make_shared<Shop>(); s.$part.back = s; return s; } int kept(var s) { log += \"kept \"; return 5; }\n"
			                            "int ends(shared_ptr<Shop>& s) { s = null; log += \"ended \"; return 5; } int raises(shared_ptr<Shop>& s) { s = null; log += \"ended \"; throw \"stop\"; }\n"
			                            "string told(function<void()> f) { log = \"\"; try { f(); } catch (e) { log += `caught ${e} `; } return log + \"end\"; }\n";
			struct row { const char* call; const char* expected; };
			static const row rows[] = {
				{ "h.$part.hit(ends(h))", "~Shop ended hit6 ~S after end" },
				{ "h.$part.look(ends(h))", "~Shop ended gone ~S after end" },
				{ "h.$part.look(kept(h))", "kept lives7 after ~Shop ~S end" },
				{ "h.$part.hit(raises(h))", "~Shop ended ~S caught stop end" },
			};
			static const char* holders[] = {
				"void go() { shared_ptr<Shop> h = make(); $call; log += \"after \"; }",
				"void go() { auto h = make(); $call; log += \"after \"; }",
				"void go() { auto h = make_shared<Shop>(); h.$part.back = h; $call; log += \"after \"; }",
				"void go() { var h = make(); $call; log += \"after \"; }",
				"void take(shared_ptr<Shop> h) { $call; log += \"after \"; } void go() { take(make()); }",
				"void go() { auto h = make(); auto f = [&]() { $call; log += \"after \"; }; f(); }",
				"class Own { shared_ptr<Shop> h = make(); void run() { $call; log += \"after \"; } } void go() { Own().run(); }",
			};
			for (const auto& [member, part] : std::vector<std::pair<const char*, const char*>>{ { "S sched", "sched" }, { "Mid mid", "mid.s" } }) {
				for (const row& r : rows) {
					for (const char* holder : holders) {
						all({ filled(filled(classes + filled(holder, "$call", r.call) + " told(go)", "$part", part), "$member", member) }, r.expected, std::string(r.call) + " on " + part + " in " + holder);
					}
				}
			}
			all({ filled(filled(classes + "int one() { log += \"one \"; return 1; } void go() { make().sched.hit(one()); log += \"after \"; } told(go)", "$part", "sched"), "$member", "S sched") }, "one hit2 ~Shop ~S after end", "a temporary lives to the end of its expression");
		});

		test("a_receiver_path_compiled_before_its_fields_changed_is_read_by_what_they_are", [this]() {
			const std::string first = "class St { array<int> xs = [1]; } class Own { St st; int n = 0; int re() { ++n; return n; } void go() { this.st.xs.push(re()); } }\n"
			                          "Own o; for (int i = 0; i < 3; ++i) { o.go(); } `${o.st.xs}`";
			all({ first, "class St { map<string, int> xs = {}; } string r = \"\"; try { o.go(); } catch (e) { r = \"raised\"; } `${r} ${o.n}`" }, "[1, 1, 2, 3] | raised 3", "a field of another type has no such method");
			all({ first, "class Kept : Own { bool got = false; St s2; St _get_st() { got = true; return s2; } } Kept k; k.go(); `${k.s2.xs} ${k.n} ${k.got}`" }, "[1, 1, 2, 3] | [1] 1 true", "a derived class's getter");
			const std::string held = "class S { static array<int> ss = [1]; static int n = 0; static int re() { ++n; return n; } } void go() { S::ss.push(S::re()); }\n"
			                         "for (int i = 0; i < 3; ++i) { go(); } `${S::ss}`";
			all({ "class H { int v; H(int k) { v = k; } int hit(int d) { v -= d; return v; } } class St { H h = H(10); } class Own { St st; int re() { st.h = H(50); return 1; } int go() { return st.h.hit(re()) + this.st.h.hit(re()); } } Own o; o.go()",
			      "class St { var h = H(10); } o = Own(); `${o.go()} ${o.st.h.v}`" }, "98 | 98 49", "a class value that becomes a var");
			all({ "class H { int v; H(int k) { v = k; } int hit(int d) { v -= d; return v; } } H h = H(10); class Own { int re() { h = H(50); return 1; } int go() { return h.hit(re()); } } Own o; o.go()",
			      "class Own { var h = H(10); int re() { h = H(60); return 1; } int go() { return h.hit(re()); } } o = Own(); `${o.go()} ${o.h.v} ${h.v}`" }, "49 | 59 59 49", "a field that hides a variable");
			all({ held, "class K { int v = 0; void push(int x) { v = x; } } class S { static var ss = 5; static int n = 0; static int re() { ss = make_shared<K>(); return 4; } } S::ss = make_shared<K>(); auto old = S::ss; go(); `${old->v} ${S::ss->v}`" },
			    "[1, 1, 2, 3] | 4 0", "a static of another type: its handle is held");
			all({ "class S { static array<int> ss = [1]; int n = 0; void other() {} int re() { ++n; other(); return n; } void go() { ss.push(re()); } } S s; s.go(); `${S::ss}`",
			      "class K { int v = 0; void push(int x) { v = x; } } class D : S { var ss = make_shared<K>(); void other() override { ss = make_shared<K>(); } } D d; auto old = d.ss; d.go(); `${S::ss} ${old->v} ${d.ss->v}`" },
			    "[1, 1] | [1, 1] 1 0", "a derived class's field hides a base's static: its handle is held");
		});

		test("a_static_and_an_undeclared_field_are_read_when_the_call_is_made", [this]() {
			const std::string statics = "class S { static $T ss = [1]; static int re() { ss = [7]; return 2; } void in() { ss.push(re()); } static void own() { ss.push(re()); } } void out() { S::ss.push(S::re()); }\n";
			const std::string fields = "class St { var vs = [1]; } class Own { St st; int n = 0; int re() { st.vs = [7]; ++n; return n; } void go() { st.vs.push(re()); } void own() { this.st.vs.push(re()); } }\n"
			                           "Own g; void far() { g.st.vs.push(g.re()); } void out(Own& p) { p.st.vs.push(p.re()); }\n";
			for (const char* type : { "array<int>", "var" }) {
				all({ filled(statics, "$T", type) + "S s; s.in(); string r = `${S::ss}`; S::ss = [1]; S::own(); r += `${S::ss}`; S::ss = [1]; out(); r + `${S::ss}`" }, "[7, 2][7, 2][7, 2]", std::string("a static, ") + type);
			}
			all({ fields + "Own o; o.go(); string r = `${o.st.vs}`; o.own(); r += `${o.st.vs}`; out(o); r += `${o.st.vs}`; far(); r + `${g.st.vs}`" }, "[7, 1][7, 2][7, 3][7, 1]", "a var field at the end of a path");
			all({ fields + "class K { int v = 0; void push(int x) { v = x; } } Own o; o.st.vs = make_shared<K>(); auto old = o.st.vs; o.go(); `${old->v} ${o.st.vs}`" }, "1 [7]", "a handle there is held");
			all({ "class St { var vs = 5; } class Own { St st; int n = 0; int re() { ++n; return n; } void go() { st.vs.push(re()); } } Own o; string r = \"\"; try { o.go(); } catch (e) { r = \"raised\"; } `${r} ${o.n}`" }, "raised 0", "no such method: ahead of the arguments");
			all({ "class St { var vs = \"ab\"; } class Own { St st; int re() { st.vs = \"xy\"; return 1; } void go() { st.vs.insert(re(), \"-\"); } } Own o; o.go(); o.st.vs" }, "x-y", "a string there is written where it stands");
		});

		test("a_host_objects_data_member_is_read_when_the_call_is_made", [this]() {
			const std::string added = "class V { int n = 1; V(int a) { n = a; } int operator+(int k) { return n * 100 + k; } } ";
			const std::string pushes = "auto p = pair(1, [1, 2]); int re() { p.second = [7]; return 3; }\n";
			all({ pushes + "p.second.push(re()); `${p.second}`" }, "[7, 3]", "a container");
			all({ pushes + "void go(pair& q) { q.second.push(re()); } go(p); `${p.second}`" }, "[7, 3]", "through a reference");
			all({ "class H { var p = pair(1, [1, 2]); } H h; int re() { h.p = pair(2, [7]); return 3; } h.p.second.push(re()); `${h.p.first} ${h.p.second}`" }, "2 [7, 3]", "the pair another");
			all({ "class V { int n = 1; V(int a) { n = a; } int m(int k) { return n * 100 + k; } } auto p = pair(1, V(1)); int re() { p.second = V(7); return 2; } p.second.m(re())" }, "702", "a class value");
			all({ "class V { int n = 1; V(int a) { n = a; } int m(int k) { return n * 100 + k; } } auto p = pair(1, make_shared<V>(1)); int re() { p.second = make_shared<V>(7); return 2; } p.second.m(re())" }, "102", "a handle is the one found first");
			all({ added + "auto p = pair(1, V(1)); int re() { p.second = V(7); return 2; } p.second + re()" }, "702", "an operator's left operand");
			all({ added + "auto p = pair(1, V(1)); int re() { p = pair(2, V(7)); return 2; } p.second + re()" }, "702", "an operator's, the pair another");
			all({ added + "auto p = pair(1, make_shared<V>(1)); int re() { p.second = make_shared<V>(7); return 2; } p.second + re()" }, "102", "an operator's, a handle");
			all({ "auto p = pair(1, [1]); int re() { p.second = null; return 3; } string r = \"\"; try { p.second.push(re()); } catch (e) { r = `${e}`; } r" }, "Cannot call 'push' on null ('second' is null)", "none left");
			for (const char* spelled : { "second", "this.second" }) {
				for (const char* global : { "", "var second = V(3); " }) {   // a global of the member's name is another variable
					const std::string over = added + "void set(int& n) { n = 9; } " + global + "class D : pair { D() : super(1, V(1)) { } int re() { second = V(7); return 2; } ";
					all({ over + "int go() { return " + spelled + " + re(); } } D().go()" }, "702", std::string(spelled) + ", an operator's left operand" + global);
					all({ over + "int go() { set(" + spelled + ".n); return " + spelled + " + 1; } } D().go()" }, "901", std::string(spelled) + ", an argument's place" + global);
				}
				all({ std::string("class D : pair { D() : super(1, [1, 2]) { } int re() { second = [7]; return 3; } void go() { ") + spelled + ".push(re()); } } D d; d.go(); `${d.second}`" }, "[7, 3]", spelled);
			}
			all({ "auto p = pair(1, [1]); array<var> xs = [[5]]; int zero() { return 0; } p.second.push(xs[zero()]); xs[0].push(6); `${p.second}`" }, "[1, [5]]", "what it pushes is taken as evaluated");
			const std::string counter = "Counter c = Counter(); string re() { c.text = \"xy\"; return \"x\"; }\n";
			all({ counter + "c.text.contains(re())" }, "true", "a string");
			all({ counter + "c.text.append(re()); c.text" }, "xyx", "written");
			all({ counter + "c.given.contains(re())" }, "false", "what a getter gives is evaluated first");
		});

		test("a_static_or_namespace_strings_builtin_writes_it", [this]() {
			all({ "class S { static string t = \"ab\"; } S::t.insert(0, \"-\"); S::t.append(\"!\"); S::t" }, "-ab!", "a static");
			all({ "class S { static string t = \"ab\"; } int re() { S::t = \"xy\"; return 1; } S::t.insert(re(), \"-\"); S::t" }, "x-y", "one an argument assigns");
			all({ "namespace ns { string t = \"ab\"; } ns::t.insert(0, \"-\"); ns::t" }, "-ab", "a namespace's variable");
		});

		test("an_element_pushed_by_a_class_operator_goes_to_what_the_receiver_holds_then", [this]() {
			const std::string grid = "class Q { int n = 5; void push(int v) { n = v; } } class Grid { int operator[](int i) { xs = $after; return 99; } }\n";
			for (const char* type : { "array<int>", "var" }) {
				for (const char* source : { "Grid", "var" }) {
					const std::string program = std::string(type) + " xs = [1]; " + filled(grid, "$after", "[10, 20]") + "void go(" + source + " g) { for (int i = 0; i < 2; ++i) { xs.push(g[i]); } }\n";
					all({program + "go(Grid()); `${xs}`"}, "[10, 20, 99]", program);
				}
			}
			all({"var xs = [1]; " + filled(grid, "$after", "Q()") + "void go(var g) { int i = 0; xs.push(g[i]); } go(Grid()); xs.n"}, "99", "a class with its own push");
		});

		// Whatever runs script in an argument is a call to the order rules: an operator, a conversion, a getter
		test("a_builtins_receiver_is_read_behind_an_operator_a_conversion_or_a_getter_in_its_argument", [this]() {
			const std::string world = R"(string out = ""; $array xs = [1]; $map m = {"a": 1}; $text s = "old"; class F { $array ys = [1]; } F f;
				void reset() { xs = [1]; m = {"a": 1}; s = "old"; f.ys = [1]; }
				int re() { xs = [10, 20]; m = {"b": 2}; s = "new"; f.ys = [10, 20]; return 99; }
				class G {
					int operator[](int i) { return re(); } int operator+(int i) { return re(); } int operator%(int i) { return re(); } int operator&(int i) { return re(); }
					bool operator<(int i) { return re() > 0; } bool operator==(int i) { return re() > 0; } int operator-() { return re(); } int operator~() { return re(); }
					int to_int() { return re(); } float to_float() { return re(); } bool to_bool() { return re() > 0; } string to_string() { return `${re()}`; } int _get_w() { return re(); }
				}
				class H { G g; shared_ptr<G> p = make_shared<G>(); }
				void go(G g, H h, shared_ptr<G> p, array<G> gs, map<string, G> ms) {
					reset(); xs.push($argument); out += `${xs} `; reset(); xs.insert(0, $argument); out += `${xs} `; reset(); xs.fill($argument); out += `${xs} `;
					reset(); f.ys.push($argument); out += `${f.ys} `; reset(); m.remove($argument == 99 ? "b" : "a"); out += `${m} `;
					reset(); s.append($argument == 99 ? "+" : "-"); out += s;
				}
				go(G(), H(), make_shared<G>(), [G()], {"k": G()}); out)";
			const std::string typed = filled(filled(filled(world, "$array", "array<int>"), "$map", "map<string, int>"), "$text", "string");
			const std::string untyped = filled(filled(filled(world, "$array", "var"), "$map", "var"), "$text", "var");
			for (const char* argument : { "g[0]", "h.g[0]", "p[0]", "h.p[0]", "gs[0][0]", "ms[\"k\"][0]", "(g[0] + 0)", "(g + 1)", "(g % 2)", "(g & 1)", "(g < 1 ? 99 : 98)", "(g == 1 ? 99 : 98)",
			                              "(1 == g ? 99 : 98)", "(-g)", "(~g)", "cast<int>(g)", "cast<int>(cast<float>(g))", "(g ? 99 : 98)", "(!g ? 98 : 99)", "(g && true ? 99 : 98)",
			                              "(`${g}`.size() + 97)", "g.w", "h.g.w", "p.w" }) {
				all({filled(typed, "$argument", argument)}, "[10, 20, 99] [99, 10, 20] [99, 99] [10, 20, 99] {} new+", std::string(argument) + ", typed receivers,");
				all({filled(untyped, "$argument", argument)}, "[10, 20, 99] [99, 10, 20] [99, 99] [10, 20, 99] {} new+", std::string(argument) + ", var receivers,");
			}
		});

		// what holds the row, a parameter or a name, and what its index counts are read in every pairing
		test("an_element_of_a_reference_parameter_holds_what_an_index_counting_one_reads", [this]() {
			const std::string world = R"(array<array<int>> G = [[10, 20, 30], [1, 2, 3]]; array<int> X = [2, 0, 1]; array<int> B = [1, 0]; array<array<array<int>>> D = [[[5, 6], [7, 8]], [[1, 2], [3, 4]]];
				map<string, map<string, int>> M = {"u": {"a": 1, "b": 2}}; var V = {"u": {"a": 1, "b": 2}}; array<string> K = ["b", "a"]; int take(int k) { return k; }
				class S { array<array<int>> g = [[10, 20, 30], [1, 2, 3]]; array<int> x = [2, 0, 1]; int own(const array<int>& x) { $loop(this.g[1][x[i % x.size()]]) } int under(const array<array<int>>& g) { $loop(g[1][this.x[i % this.x.size()]]) } }
				S s0; )";
			const auto looped = [](std::string text) {
				for (size_t at = text.find("$loop("); at != std::string::npos; at = text.find("$loop(")) {
					const size_t end = text.find(") }", at);
					text.replace(at, end + 1 - at, "int n = 0; for (int i = 0; i < 5; ++i) { n += " + text.substr(at + 6, end - at - 6) + "; } return n;");
				}
				return text;
			};
			struct pairing { const char *body, *call, *expected; };
			for (const pairing& p : std::vector<pairing>{
				{ "int f(array<array<int>>& g, array<int>& x) { $loop(g[1][x[i % x.size()]]) }", "f(G, X)", "10" },
				{ "int f(const array<array<int>>& g, const array<int>& x) { $loop(g[1][x[i % x.size()]]) }", "f(G, X)", "10" },
				{ "int f(array<array<int>> g, const array<int>& x) { $loop(g[1][x[i % x.size()]]) }", "f(G, X)", "10" },
				{ "int f(const array<array<int>>& g, const array<int>& x) { $loop(g[1][x.size() - 1]) }", "f(G, X)", "15" },
				{ "int f(const array<array<int>>& g) { $loop(g[1][X[i % X.size()]]) }", "f(G)", "10" },
				{ "int f(const array<int>& x) { $loop(G[1][x[i % x.size()]]) }", "f(X)", "10" },
				{ "int f(const array<array<int>>& g, const S& s) { $loop(g[1][s.x[i % s.x.size()]]) }", "f(G, s0)", "10" },
				{ "int f(const S& s, const array<int>& x) { $loop(s.g[1][x[i % x.size()]]) }", "f(s0, X)", "10" },
				{ "int f(const array<array<int>>& g, const array<int>& x) { $loop(g[1][take(x[i % x.size()])]) }", "f(G, X)", "10" },
				{ "", "s0.own(X)", "10" },
				{ "", "s0.under(G)", "10" },
				{ "int f(const array<array<array<int>>>& d, const array<int>& b) { $loop(d[1][0][b[i % b.size()]]) }", "f(D, B)", "8" },
				{ "int f(const array<array<array<int>>>& d, const array<int>& b) { $loop(d[1][b[i % b.size()]][b[i % b.size()]]) }", "f(D, B)", "14" },
				{ "int f(const map<string, map<string, int>>& m, const array<string>& k) { $loop(m[\"u\"][k[i % k.size()]]) }", "f(M, K)", "8" },
				{ "int f(var& m, const array<string>& k) { $loop(m[\"u\"][k[i % k.size()]]) }", "f(V, K)", "8" },
				{ "string f(array<array<int>>& g, const array<int>& x) { for (int i = 0; i < 5; ++i) { g[1][x[i % x.size()]] = i; } return `${g}`; }", "f(G, X)", "[[10, 20, 30], [4, 2, 3]]" },
				{ "string f(array<array<int>>& g, const array<int>& x) { for (int i = 0; i < 5; ++i) { g[1][x[i % x.size()]] += i; } return `${g}`; }", "f(G, X)", "[[10, 20, 30], [6, 4, 6]]" },
				{ "string f(var& m, const array<string>& k) { for (int i = 0; i < 5; ++i) { var& u = m[\"u\"][k[i % k.size()]]; u += i; } return `${m}`; }", "f(V, K)", "{\"u\": {\"a\": 5, \"b\": 8}}" },
			}) {
				const std::string call = std::string("`${") + p.call + "}`";
				all({looped(world + p.body) + " " + call}, p.expected, std::string(p.body) + p.call);
			}
		});

		test("of_a_container_and_its_index_that_both_raise_the_container_is_the_error", [this]() {
			struct row { const char *statement, *expected; };
			const char *const no_element = "Reference to a removed array element", *const no_entry = "Reference to a removed map entry", *const undefined = "'later' is declared extern but never defined (an 'inline' declaration creates it)";
			for (const char* const container : { "array<int>& x", "const array<int>& x", "var& x" }) {
				for (const row& r : std::vector<row>{
					{ "return x[y[k]];", no_element },
					{ "return x[y[k + 9]];", no_element },
					{ "return x[y[k % zero]];", no_element },
					{ "return x[y[y.size() - 1]];", no_element },
					{ "return x[y.size() % zero];", no_element },
					{ "return x[later[k % zero]];", no_element },
					{ "return x[later[y[k]]];", no_element },
					{ "return y[x[k]];", no_entry },
					{ "return later[x[k]];", undefined },
					{ "return later[x[k % zero]];", undefined },
					{ "return x.contains(y[k]) ? 1 : 0;", no_element },
					{ "return x.contains(y.size() % zero) ? 1 : 0;", no_element },
					{ "for (int i = 0; i < 3; ++i) { k += x[y[i]]; } return k;", no_element },
					{ "try { return x[y[k]]; } catch (e) { return e == \"Reference to a removed array element\" ? 7 : 8; }", "7" },
				}) {
					all({filled(filled(R"([[warn_mode]]; extern array<int> later; int zero = 0; array<array<int>> A = [[1, 2, 3]]; map<string, array<int>> M = {"a": [0, 1, 2]};
						int go($container, array<int>& y, int k) { A.clear(); M.clear(); $statement }
						string told() { try { return `${go(A[0], M["a"], 0)}`; } catch (e) { return `${e}`; } } told())", "$container", container), "$statement", r.statement)}, r.expected, std::string(container) + ": " + r.statement);
				}
			}
		});

		test("a_read_asked_ahead_of_an_error_that_throws_is_the_error_and_is_asked_once", [this]() {
			struct row { const char* what; const char* program; std::string expected; };
			const std::string names_a_function = "Reference to an 'int' now names a 'function'", no_element = "Reference to a removed array element";
			const std::string world = R"([[warn_mode]]; var held = 5; void turn() { held = () => 9; } void back() { held = 5; }
				array<array<int>> A = []; map<string, array<int>> M = {}; void fill() { A = [[1, 2, 3]]; M = {"a": [0, 1, 2]}; } void drop() { A.clear(); M.clear(); } fill();)";
			for (const row& r : std::vector<row>{
				{ "the row of the crash", "var go(int& r) { turn(); return r(); } string out = \"\"; try { out = `${go(held)}`; } catch (e) { out = `caught: ${e}`; } out", "caught: " + names_a_function },
				{ "same body", "string go(int& r) { turn(); try { return `${r()}`; } catch (e) { return `in ${e}`; } } go(held)", "in " + names_a_function },
				{ "two frames up", "var go(int& r) { turn(); return r(); } var mid(int& r) { var v = go(r); return v; } var top(int& r) { var v = mid(r); return v; } string out() { try { return `${top(held)}`; } catch (e) { return `out ${e}`; } } out()", "out " + names_a_function },
				{ "coroutine", "coroutine var go() { int& r = held; yield 1; turn(); yield r(); } string out() { auto g = go(); string s = `${g.next()} `; try { s += `${g.next()}`; } catch (e) { s += `${e}`; } return s; } out()", "1 " + names_a_function },
				{ "coroutine, caught in it", "coroutine var go() { int& r = held; yield 1; turn(); try { yield r(); } catch (e) { yield `in ${e}`; } yield 3; } string out() { string s = \"\"; for (var v : go()) { s += `${v} `; } return s; } out()", "1 in " + names_a_function + " 3 " },
				{ "callback", "string go(int& r) { turn(); try { return `${array::map([1, 2], v => r())}`; } catch (e) { return `${e}`; } } go(held)", names_a_function },
				{ "callback, caught in it", "string go(int& r) { turn(); return `${array::map([1, 2], [&r](int v) { try { return `${r()}`; } catch (e) { return `in ${v}`; } })}`; } go(held)", "[\"in 1\", \"in 2\"]" },
				{ "sort's callback", "string go(int& r) { turn(); array<int> xs = [3, 1, 2]; try { xs.sort([&r](int a, int b) { return r() > 0; }); } catch (e) { return `${e}`; } return \"none\"; } go(held)", names_a_function },
				{ "uncaught", "var go(int& r) { turn(); return r(); } go(held)", " throw: " + names_a_function },
				{ "the argument divides by zero", "string go(int& r, int k, int zero) { turn(); try { return `${r(k % zero)}`; } catch (e) { return `${e}`; } } go(held, 1, 0)", names_a_function },
				{ "the argument is past the end", "string go(int& r, const array<int>& xs) { turn(); try { return `${r(xs[9])}`; } catch (e) { return `${e}`; } } go(held, [1, 2])", names_a_function },
				{ "the same, uncaught in the body", "var go(int& r, const array<int>& xs) { turn(); return r(xs[9]); } string out() { try { return `${go(held, [1, 2])}`; } catch (e) { return `out ${e}`; } } out()", "out " + names_a_function },
				{ "the argument throws too", "string go(int& r, array<int>& x) { turn(); drop(); try { return `${r(x[0])}`; } catch (e) { return `${e}`; } } go(held, A[0])", names_a_function },
				{ "a callee and two containers", "string go(int& r, array<int>& x, array<int>& y) { turn(); drop(); try { return `${r(x[y[0]])}`; } catch (e) { return `${e}`; } } go(held, A[0], M[\"a\"])", names_a_function },
				{ "two containers, same body", "string go(array<int>& x, array<int>& y) { drop(); try { return `${x[y[0]]}`; } catch (e) { return `in ${e}`; } } go(A[0], M[\"a\"])", "in " + no_element },
				{ "two containers, two frames up", "int go(array<int>& x, array<int>& y) { drop(); return x[y[0]]; } int mid(array<int>& x, array<int>& y) { int v = go(x, y); return v; } string out() { try { return `${mid(A[0], M[\"a\"])}`; } catch (e) { return `out ${e}`; } } out()", "out " + no_element },
				{ "two containers, callback", "string go(array<int>& x, array<int>& y) { drop(); try { return `${array::map([1, 2], v => x[y[v]])}`; } catch (e) { return `${e}`; } } go(A[0], M[\"a\"])", no_element },
				{ "two containers, coroutine", "coroutine int go() { array<int>& x = A[0]; array<int>& y = M[\"a\"]; yield x[y[0]]; drop(); yield x[y[0]]; } string out() { string s = \"\"; try { for (int v : go()) { s += `${v} `; } } catch (e) { s += `${e}`; } return s; } out()", "1 " + no_element },
				{ "two containers, uncaught", "int go(array<int>& x, array<int>& y) { drop(); return x[y[0]]; } go(A[0], M[\"a\"])", " throw: " + no_element },
				{ "the inner index raises by its status", "string go(array<int>& x, array<int>& y) { A.clear(); try { return `${x[y[9]]}`; } catch (e) { return `${e}`; } } go(A[0], M[\"a\"])", no_element },
				{ "caught, and all goes on", "string go(int& r, array<int>& x, array<int>& y) { string s = \"\"; for (int i = 0; i < 3; ++i) { try { s += `${x[y[i]]} ${r + i}, `; if (i == 1) { turn(); s += `${r()}`; } } catch (e) { s += \"caught, \"; back(); } } return s; } go(held, A[0], M[\"a\"])", "1 5, 2 6, caught, 3 7, " },
			}) {
				all({world + r.program}, r.expected, r.what);
			}
		});

		test("a_hosts_property_that_is_the_container_is_read_ahead_of_its_index", [this]() {
			// its getter changes what the index reads, once, in the body the row calls
			const std::string world = R"(array<int> Q = [0, 1]; int K = 0; string KS = "a"; bool on = false; int calls = 0; array<int> last = [10, 20, 30]; void arm() { on = true; } class KK { int k = 0; } KK O; class CC { int k = 0; int go(array<int>& r) { arm(); return r[k]; } } CC O2; int count(int k) { calls += 1; return k; } void turn() { if (on && K == 0) { K = 1; KS = "b"; Q = [1, 0, 0]; O.k = 1; O2.k = 1; } } )";
			struct row { const char *program, *expected; };
			for (const row& r : std::vector<row>{
				{ "int go(array<int>& r) { arm(); return r[K]; } go(box.list)", "20" },
				{ "int go(const array<int>& r) { arm(); return r[K]; } go(box.list)", "20" },
				{ "int go(array<int>& r) { arm(); return r[K + 0]; } go(box.list)", "20" },
				{ "int go(array<int>& r) { arm(); return r[O.k]; } go(box.list)", "20" },
				{ "int go(array<int>& r, int& q) { arm(); return r[q]; } go(box.list, K)", "20" },
				{ "int go(array<int>& r) { arm(); int n = K; return r[n]; } go(box.list)", "10" },
				{ "int run() { return O2.go(box.list); } run()", "20" },
				{ "int go() { array<int>& r = box.list; arm(); return r[K]; } go()", "20" },
				{ "int go(array<int>& r) { auto f = [&r]() { arm(); return r[K]; }; return f(); } go(box.list)", "20" },
				{ "int go(array<int>& r) { arm(); return r.contains(K * 10 + 10) ? K * 10 + 1 : 7; } go(box.list)", "11" },
				{ "int go(map<string, int>& m) { arm(); return m[KS]; } go(box.table)", "20" },
				{ "int go(array<array<int>>& r) { arm(); return r[K][K]; } go(box.rows)", "21" },
				{ "int go(array<array<int>>& r) { arm(); return r[0][K]; } go(box.rows)", "11" },
				{ "int go(array<array<int>>& r) { arm(); return r[K].size(); } go(box.rows)", "3" },
				{ "int go(array<int>& x, array<int>& r) { arm(); return x[r[K]]; } array<int> big = [5, 6, 7, 8, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4, 5, 6]; go(big, box.list)", "6" },
				{ "int go(array<int>& r, array<int>& s) { arm(); return r[s[K] - 20 * K]; } go(box.list, box.list)", "10" },
				{ "int go(array<int>& r) { arm(); return r[K] + r[K] * 100; } go(box.list)", "2020" },
				{ "int go(array<int>& r) { arm(); return r[count(0)] * 10 + calls; } go(box.list)", "101" },
				{ "int go(array<int>& r) { arm(); return r[count(K)] * 10 + calls; } go(box.list)", "201" },
				{ "int go(array<int>& r) { arm(); return r[K + count(0)] * 10 + calls; } go(box.list)", "201" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); return r[at.size() - 2 + count(0)] * 10 + calls; } go(box.list, Q)", "201" },
				{ "int go(array<int>& r) { arm(); int i = 0; int s = r[i++]; return s * 10 + i; } go(box.list)", "101" },
				{ "int go(array<int>& r) { arm(); int i = 0; int s = r[K + i++]; return s * 10 + i; } go(box.list)", "201" },
				{ "int go(array<int>& r) { arm(); int i = 0; int s = r[(i = K + 1)]; return s * 10 + i; } go(box.list)", "302" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); int i = 0; int s = r[at.size() - 2 + i++]; return s * 10 + i; } go(box.list, Q)", "201" },
				{ "string go(array<int>& r) { arm(); r[K] = 5; return `${last}`; } go(box.kept)", "[10, 5, 30]" },
				{ "string go(array<int>& r, const array<int>& at) { arm(); r[at.size() - 2] = 5; return `${last}`; } go(box.kept, Q)", "[10, 5, 30]" },
				{ "string go(array<int>& r) { arm(); r[K] += 1; return `${last}`; } go(box.kept)", "[10, 21, 30]" },
				{ "string go(array<int>& r) { arm(); r[K]++; return `${last}`; } go(box.kept)", "[10, 21, 30]" },
				{ "string go(array<int>& r, const array<int>& at) { arm(); r[at.size() - 2]++; return `${last}`; } go(box.kept, Q)", "[10, 21, 30]" },
				{ "string go(array<int>& r, const array<int>& at) { arm(); r[at.size() - 2] += K; return `${last}`; } go(box.kept, Q)", "[10, 20, 30]" },
				{ "string go(array<int>& r) { arm(); r.push(K); return `${last}`; } go(box.kept)", "[10, 20, 30, 1]" },
				{ "class U { array<int> xs = [10, 20, 30]; } U u0; int go(U& u) { arm(); return u.xs[K]; } go(box.unit)", "20" },
				{ "class U { int f(int k) { return k + 1; } } U u0; int go(U& u) { arm(); return u.f(K); } go(box.unit)", "2" },
				{ "int f2(array<int>& r, int k) { return r[k]; } int go(array<int>& r) { arm(); return f2(r, K); } go(box.list)", "20" },
				{ "int go(int& n) { arm(); return n + K; } go(box.number)", "8" },
				{ "int go(int& n) { arm(); return K * 100 + n; } go(box.number)", "7" },
				{ "array<int>& GR = box.list; int go() { arm(); return GR[K]; } go()", "20" },
				{ "array<int>& GR = box.list; int go(const array<int>& at) { arm(); return GR[at.size() - 2]; } go(Q)", "20" },
				{ "array<int>& GR = box.kept; string go() { arm(); GR[K] = 5; return `${last}`; } go()", "[10, 5, 30]" },
				{ "array<int>& GR = box.kept; string go() { arm(); GR.push(K); return `${last}`; } go()", "[10, 20, 30, 1]" },
				{ "var& GR = box.list; int go() { arm(); return GR[K]; } go()", "20" },
				{ "array<int>& GR = box.list; arm(); int res = GR[K]; res", "20" },
				{ "int go() { arm(); return box.list[K]; } go()", "20" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); return r.index_of(at[0] * 10 + 10); } go(box.list, Q)", "1" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); return r.index_of(at.size() * 10); } go(box.list, Q)", "2" },
				{ "int go(array<int>& r) { arm(); int s = 0; for (int i = 0; i < 3; ++i) { s = s * 100 + r[K]; } return s; } go(box.list)", "202020" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); int s = 0; for (int i = 0; i < 3; ++i) { s = s * 100 + r[at[i % 2]]; } return s; } go(box.list, Q)", "201020" },
				{ "int go(array<int>& r, const array<int>& at) { arm(); int s = 0; for (int i = 0; i < 3; ++i) { s = s * 100 + r[at[i % at.size()]]; } return s; } go(box.list, Q)", "201010" },
				{ "string go(array<int>& r) { arm(); for (int i = 0; i < 3; ++i) { r[K] = i; K = 0; } return `${last}`; } go(box.kept)", "[10, 2, 30]" },
				{ "int go(array<int>& r, bool a) { if (a) { arm(); } return r[K]; } for (int i = 0; i < 300; ++i) { go(last, false); } go(box.list, true)", "20" },
				{ "int go(array<int>& r, const array<int>& at, bool a) { if (a) { arm(); } return r[at.size() - 2]; } for (int i = 0; i < 300; ++i) { go(last, Q, false); } go(box.list, Q, true)", "20" },
				{ "string go(array<int>& r) { arm(); int i = 1; r[i] += 5; r[i]++; return `${last} ${i}`; } go(box.kept)", "[10, 26, 30] 1" },
				{ "string go(array<int>& r) { arm(); int i = 1; r[i++] += 5; return `${last} ${i}`; } go(box.kept)", "[10, 25, 30] 2" },
				{ "string go(array<int>& r) { arm(); r[count(1)] += 5; return `${last} ${calls}`; } go(box.kept)", "[10, 25, 30] 1" },
				{ "string go(array<int>& r) { arm(); r[count(K)] = 5; return `${last} ${calls}`; } go(box.kept)", "[10, 5, 30] 1" },
				{ "string go(array<int>& x, array<int>& r) { arm(); return `${x[r[count(K)] / 10]} ${calls}`; } go(last, box.list)", "30 1" },
				{ "string go(array<int>& x, array<int>& r) { arm(); int i = 0; int s = x[r[i++] / 10]; return `${s} ${i}`; } go(last, box.list)", "20 1" },
				{ "int go(array<int>& x, array<int>& r) { arm(); return x[r.size() - 1]; } go(last, box.list)", "30" },
				{ "int go(array<int>& x, array<int>& r, const array<int>& at) { arm(); return x[r[at.size() - 2] / 20]; } go(last, box.list, Q)", "20" },
				{ "int go(array<int>& r, array<int>& s) { arm(); return r[s.size() - 2 + K]; } go(box.list, box.list)", "30" },
				{ "int go(array<KK>& us) { arm(); return us[K].k; } go(box.units)", "20" },
				{ "int go(array<KK>& us, const array<int>& at) { arm(); int s = 0; for (int i = 0; i < 2; ++i) { s = s * 100 + us[at[i]].k; } return s; } go(box.units, Q)", "2010" },
				{ "int go(array<int>& r) { arm(); int s = 0; for (int i = 0; i < 3; ++i) { s = s * 100 + r[i]; } return s; } go(box.list)", "102030" },
				{ "int f2(int a, int b) { return a * 1000 + b; } int go(array<int>& r) { arm(); return f2(K, r[K]); } go(box.list)", "20" },
				{ "string go(array<int>& r, const array<int>& at) { arm(); r.push(at[K] + 5); return `${last}`; } go(box.kept, Q)", "[10, 20, 30, 5]" },
				{ "int go(array<int>& r) { arm(); return r[K > 0 ? 2 : 0]; } go(box.list)", "30" },
				{ "int go(array<int>& r, const array<var>& any) { arm(); return r[cast<int>(any[K])]; } go(box.list, [0.0, 2])", "30" },
				{ "int go(string& s) { arm(); return s[K] == 'b' ? 20 : 10; } go(box.text)", "20" },
			}) {
				for (const uint32_t exit_every : { 0u, 1u, 3u }) {
					for (const char* backend : { "interpreter", "vm", "vm-reference", "register form" }) {
						evaluation_order_box box;
						const std::string got = run(backend, {world + r.program}, [&box, exit_every](engine& e) {
							detail::engine_access::leaf_exit_every(e, exit_every);
							const auto gives = [raw = &e](const char* list) { return [raw, list](evaluation_order_box&) -> script_value { return raw->execute(std::string("turn(); ") + list); }; };
							dynamic_binder<evaluation_order_box>(e, "Box")
								.property("units", gives("KK a; KK b; a.k = 10; b.k = 20; [a, b]"), nullptr).property("list", gives("[10, 20, 30]"), nullptr).property("rows", gives("[[10, 11], [20, 21, 22]]"), nullptr)
								.property("kept", gives("last"), nullptr).property("table", gives("map<string, int> m = {\"a\": 10, \"b\": 20}; m"), nullptr).property("unit", gives("u0"), nullptr)
								.property("number", gives("7"), nullptr).property("text", gives("\"abc\""), nullptr).build();
							e.add_global_ref("box", box);
						});
						check_eq(std::string(r.expected), got, std::string(r.program) + " " + backend + " every " + std::to_string(exit_every));
					}
				}
			}
		});

		// box.number's getter assigns the containers: a name that reads it is no call, so a container ahead of it is the one evaluated
		test("a_container_is_read_ahead_of_an_index_whose_name_is_a_hosts_property", [this]() {
			const auto check_all = [this](const std::vector<std::string>& units, const std::string& expected, const std::string& what, uint32_t exit_every = 0) {
				for (const char* backend : { "interpreter", "vm", "vm-reference", "register form" }) {
					evaluation_order_box box;
					const std::string got = run(backend, units, [&box, exit_every](engine& e) {
						detail::engine_access::leaf_exit_every(e, exit_every);
						dynamic_binder<evaluation_order_box>(e, "Box")
							.property("number", [raw = &e](evaluation_order_box& b) -> int64_t { if (b.armed) { raw->execute("replace();"); } return 0; }, nullptr)
							.property("list", [raw = &e](evaluation_order_box& b) -> script_value { if (b.armed) { raw->execute("replace();"); } return raw->execute("[0]"); }, nullptr)
							.property("rows", [raw = &e](evaluation_order_box& b) -> script_value { if (b.armed) { raw->execute("replace();"); } return raw->execute("[[0]]"); }, nullptr)
							.property("unit", [raw = &e](evaluation_order_box& b) -> script_value { if (b.armed) { raw->execute("replace();"); } return raw->execute("u0;"); }, nullptr).build();
						e.add_global_ref("box", box);
						e.add_function("arm", [&box]() { box.armed = true; });
					});
					check_eq(expected, got, what + " " + backend);
				}
			};
			const std::string world = R"(var P = [10, 11]; array<int> T = [10, 11]; array<int> Q = [0, 1];
				class F {
					array<int> ys = [10, 11];
					string bare(int& i) { arm(); int r = ys[i]; return `${r}|${ys[0]}`; }
					string own(int& i) { arm(); int r = this.ys[i]; return `${r}|${this.ys[0]}`; }
					string stored(int& i) { arm(); ys[i] = 7; return `${ys[0]}`; }
				}
				F f; shared_ptr<F> h = make_shared<F>();
				array<array<int>> G = [[10, 11]]; var M = {"a": [10, 11]}; map<string, array<int>> N = {"a": [10, 11]};
				void replace() { P = [90]; T = [90]; f.ys = [90]; G[0] = [90]; M["a"] = [90]; N["a"] = [90]; h = make_shared<F>(); h.ys = [90]; }
			)";
			struct name { const char* before; const char* body; };
			struct row { const char* statement; const char* expected; };
			for (const name& n : std::vector<name>{
				{ "", "string go() { var& i = box.number; $statement } go()" },
				{ "", "string go() { auto& i = box.number; $statement } go()" },
				{ "", "string go() { int& i = box.number; $statement } go()" },
				{ "", "string go() { var& o = box.number; var& i = o; $statement } go()" },
				{ "", "string go() { var& i = box.number; auto in = [&i]() { $statement }; return in(); } go()" },
				{ "", "string go(int& i) { $statement } go(box.number)" },
				{ "", "string go(var& i) { $statement } string given() { var& o = box.number; return go(o); } given()" },
				{ "", "var& i = box.number; string go() { $statement } go()" },
				{ "var& i = box.number;", "string go() { $statement } go()" },
				{ "int& i = box.number;", "string go() { $statement } go()" },
			}) {
				for (const row& r : std::vector<row>{
					{ "arm(); int r = P[i]; return `${r}|${P[0]}`;", "10|90" },
					{ "arm(); int r = P[Q[i]]; return `${r}|${P[0]}`;", "10|90" },
					{ "arm(); int r = T[i + 0]; return `${r}|${T[0]}`;", "10|90" },
					{ "arm(); int r = T[Q[i] + 1]; return `${r}|${T[0]}`;", "11|90" },
					{ "arm(); int r = f.ys[i]; return `${r}|${f.ys[0]}`;", "10|90" },
					{ "arm(); T[i] = 7; return `${T}`;", "[90]" },
					{ "arm(); T[i] += 1; return `${T}`;", "[90]" },
				}) {
					std::vector<std::string> units;
					if (*n.before) { units.push_back(std::string(n.before) + " 0"); }
					units.push_back(world + filled(n.body, "$statement", r.statement));
					check_all(units, (*n.before ? "0 | " : "") + std::string(r.expected), std::string(n.before) + n.body + ": " + r.statement);
				}
			}
			check_all({world + "f.bare(box.number)"}, "10|90", "a bare field");
			check_all({world + "string go(array<array<int>>& r) { arm(); int x = T[r[0][0]]; return `${x}|${T[0]}`; } go(box.rows)"}, "10|90", "an element of a T& row");
			for (const uint32_t exit_every : { 0u, 1u }) {
				check_all({"int asked = 0; void replace() { asked += 1; } array<int> Q = [0, 1]; int go(array<array<int>>& r, const array<int>& at) { arm(); int s = 0; for (int i = 0; i < 5; ++i) { s += r[0][at[i % at.size()] * 0]; } return asked * 10 + s; } go(box.rows, Q)"},
				          "50", "a T& row whose element is the container, its getter once a round", exit_every);
			}
			check_all({world + "class U { int x = 0; } U u0; string go(U& u) { arm(); int x = T[u.x]; return `${x}|${T[0]}`; } go(box.unit)"}, "10|90", "a field of a T& object");
			const std::string units = world + "class V { int y = 0; } class U { int x = 0; var w = 0; V v; array<int> xs = [0]; } U u0; class H { array<int> ys = [10]; string at(U& u) { arm(); int r = ys[u.x]; return `${r}`; } } ";
			for (const char* read : { "u.w", "u.v.y", "u.xs[0]", "u.xs[u.x]", "u.x + u.v.y" }) {
				check_all({units + "string go(U& u) { arm(); int r = T[" + read + "]; return `${r}|${T[0]}`; } go(box.unit)"}, "10|90", read);
				check_all({units + "string go(U& u) { arm(); T[" + read + "] = 7; return `${T}`; } go(box.unit)"}, "[90]", std::string("a store at ") + read);
				for (const uint32_t exit_every : { 0u, 1u, 3u }) {
					check_all({units + "int way(U& u, int n, bool arms) { int r = 0; if (arms) { arm(); } for (int i = 0; i < n; ++i) { r += T[" + read + "]; } return r; } `${way(u0, 200, false)} ${way(box.unit, 5, true)}`"},
						"2000 370", std::string("a loop over ") + read + " every " + std::to_string(exit_every), exit_every);
				}
			}
			check_all({units + " 0", "H held; void replace() { held.ys = [90]; } `${held.at(box.unit)}|${held.ys}`"}, "0 | 10|[90]", "a field of a T& object in a field");
			check_all({world + "f.own(box.number)"}, "10|90", "a field");
			check_all({world + "f.stored(box.number)"}, "90", "a store into a bare field's array");
			check_all({world + "string go(array<int>& a, int& i) { arm(); int r = a[i]; return `${r}|${a[0]}`; } go(T, box.number)"}, "10|90", "a T& container");
			// the read that runs the getter leaves ahead of it: from a loop that held the table's array, from a function copied into its caller, from a coroutine
			const auto summed = [](const std::string& read) { return "int way(array<int>& at, int n, bool arms) { array<int>& xs = T; int r = 0; if (arms) { arm(); } for (int i = 0; i < n; ++i) { r += " + read + "; } return r; }"; };
			const std::string both = " `${way(Q, 200, false)} ${way(box.list, 5, true)}`";
			for (const uint32_t exit_every : { 0u, 1u, 3u, 7u }) {
				for (const char* read : { "T[at[0]]", "xs[at[i - i]]", "P[at[0]]", "f.ys[at[0]]", "T[Q[at[0]]]", "T[at[at[0]]]" }) {
					check_all({world + summed(read) + both}, "2000 370", std::string(read) + " every " + std::to_string(exit_every), exit_every);
				}
				// the getter assigns only once the function itself has asked for it: whether handing `at` on reads the property is not asked here
				check_all({R"(array<int> T = [10, 11]; array<int> Q = [0, 1]; bool on = false; void replace() { if (on) { T = [90]; } }
					int pick(array<int>& at, bool arms) { on = arms; return T[at[0]]; }
					int way(array<int>& at, int n, bool arms) { int r = 0; for (int i = 0; i < n; ++i) { r += pick(at, arms); } return r; }
					arm();)" + both}, "2000 370", "a called function", exit_every);
				// a var& is taken unread, so these words are the ones copied into the loop
				check_all({R"(array<int> T = [10, 11]; bool on = false; int zero = 0; void replace() { if (on) { T = [90]; } }
					int pick(var& i, bool arms) { on = arms; return T[i]; }
					int way(var& i, int n, bool arms) { int r = 0; for (int k = 0; k < n; ++k) { r += pick(i, arms); } return r; }
					int given() { var& o = box.number; return way(o, 5, true); }
					arm(); `${way(zero, 200, false)} ${given()}`)"}, "2000 370", "a copied function", exit_every);
				check_all({world + "int way(array<int>& at, int n, bool arms) { if (arms) { arm(); } for (int i = 0; i < n; ++i) { T[at[0]] = i; } return T[0]; }" + both}, "199 90", "a store in a loop", exit_every);
				check_all({world + "coroutine int steps(int n) { array<int>& at = box.list; arm(); for (int i = 0; i < n; ++i) { yield T[at[0]]; } } string go() { auto h = steps(3); int a = h.next(); int b = h.next(); return `${a} ${b}`; } go()"},
				          "10 90", "a coroutine", exit_every);
			}
			// a call written in the index: the container is followed, whatever the call's receiver reads
			for (const row& r : std::vector<row>{
				{ "int r = T[q.size() - 1]; return `${r}|${T[0]}`;", "90|90" },
				{ "int r = f.ys[q.size() - 1]; return `${r}|${f.ys[0]}`;", "90|90" },
				{ "T[q.size() - 1] = 7; return `${T}`;", "[7]" },
				{ "T.push(q.size()); return `${T}`;", "[90, 1]" },
				{ "P.push(q.size() - 1); return `${P}`;", "[90, 0]" },
				{ "f.ys.push(q.size()); return `${f.ys}`;", "[90, 1]" },
				{ "G[0].push(q.size()); return `${G}`;", "[[90, 1]]" },
				{ "int r = T[q[q.size() - 1]]; return `${r}|${T[0]}`;", "90|90" },
				{ "int r = P[Q[q.size() - 1]]; return `${r}|${P[0]}`;", "90|90" },
				{ "int r = h.ys[Q[q.size() - 1]]; return `${r}|${h.ys[0]}`;", "10|90" },   // the handle's object is the one evaluated
				{ "int r = h.ys[q[0 % q.size()]]; return `${r}|${h.ys[0]}`;", "10|90" },
				{ "T[Q[q.size() - 1]] = 7; return `${T}`;", "[7]" },
				{ "f.ys.push(Q[q.size() - 1]); return `${f.ys}`;", "[90, 0]" },
			}) {
				check_all({world + "string go() { array<int>& q = box.list; arm(); " + r.statement + " } go()"}, r.expected, std::string("a call on a property: ") + r.statement);
				check_all({world + "string go(array<int>& q) { arm(); " + r.statement + " } go(box.list)"}, r.expected, std::string("a call on a parameter: ") + r.statement);
			}
			// the containers and their index all parameters, and only the index a property: in a body and a loop that had none before, and where the getter
			// takes away the element the container's name stands for
			for (const char* const container : { "array<int>& r", "var& r" }) {
				const std::string go = std::string("string go(") + container + ", const array<int>& a, const array<int>& b) { arm(); int x = r[a[b.size() - 1]]; return `${x}|${r[0]}`; } ";
				for (const char* const call : { "go(T, Q, box.list)", "go(P, box.list, box.list)", "go(G[0], Q, box.list)" }) { check_all({world + go + call}, "90|90", std::string(container) + ": " + call); }
				const std::string gone = std::string("array<array<int>> G = [[10, 11]]; void replace() { G.clear(); } string go(") + container + ", const array<int>& b) { arm(); try { $statement } catch (e) { return `${e}`; } } go(G[0], box.list)";
				for (const char* const statement : { "int x = r[b.size() - 1]; return `${x}`;", "r.push(b.size()); return `${r}`;" }) {
					check_all({filled(gone, "$statement", statement)}, "Reference to a removed array element", std::string(container) + ": " + statement);
				}
			}
			for (const uint32_t exit_every : { 0u, 1u, 3u, 7u }) {
				for (const char* read : { "T[at[i % at.size()] * 0]", "xs[at[i % at.size()] * 0]", "P[at.size() * 0]", "f.ys[Q[at.size() * 0]]",
				                          "M[\"a\"][at[i % at.size()] * 0]", "N[\"a\"][at[i % at.size()] * 0]", "G[0][at[i % at.size()] * 0]", "G[at.size() * 0][at[i % at.size()] * 0]" }) {
					check_all({world + summed(read) + both}, "2000 450", std::string(read) + " every " + std::to_string(exit_every), exit_every);
				}
				check_all({world + "int way(array<array<int>>& g, const array<int>& at, int n, bool arms) { int r = 0; if (arms) { arm(); } for (int i = 0; i < n; ++i) { r += g[0][at[i % at.size()] * 0]; } return r; } `${way(G, Q, 200, false)} ${way(G, box.list, 5, true)}`"},
				          "2000 450", "an element of a T& row", exit_every);
				check_all({world + "int way(array<int>& at, int n, bool arms) { if (arms) { arm(); } for (int i = 0; i < n; ++i) { M[\"a\"][at[i % at.size()] * 0] = i; N[\"a\"][at[i % at.size()] * 0] += 1; } return M[\"a\"][0] * 1000 + N[\"a\"][0]; }" + both},
				          "199210 90091", "stores into an element in a loop", exit_every);
				check_all({R"(var M = {"a": [10, 11]}; array<int> Q = [0, 1]; bool on = false; void replace() { if (on) { M["a"] = [90]; } }
					int pick(array<int>& at, bool arms) { on = arms; return M["a"][at[0 % at.size()]]; }
					int way(array<int>& at, int n, bool arms) { int r = 0; for (int i = 0; i < n; ++i) { r += pick(at, arms); } return r; }
					arm();)" + both}, "2000 450", "an element in a called function", exit_every);
				check_all({world + "coroutine int steps(int n) { array<int>& at = box.list; arm(); for (int i = 0; i < n; ++i) { yield N[\"a\"][at[i % at.size()]]; } } string go() { auto h = steps(3); int a = h.next(); int b = h.next(); return `${a} ${b}`; } go()"},
				          "90 90", "an element in a coroutine", exit_every);
			}
			// an element that is the container, by what the getter in its index does to what holds it: followed or gone, and an object's [] runs once
			struct element_row { const char *statement, *set, *whole, *gone; };
			const char *const no_entry = "Reference to a removed map entry 0", *const no_element = "Reference to a removed array element 0", *const no_object = "Reference to a destroyed object 1";
			for (const element_row& r : std::vector<element_row>{
				{ "int r = M[\"a\"][I]; return `${r} ${asked}`;", "90 0", no_entry, no_entry },
				{ "int r = N[\"a\"][I]; return `${r} ${asked}`;", "90 0", no_entry, no_entry },
				{ "int r = R[0][I]; return `${r} ${asked}`;", "90 0", no_element, no_element },
				{ "int r = A[\"a\"][I]; return `${r} ${asked}`;", "90 1", no_object, "10 1" },
				{ "int r = B[\"a\"][I]; return `${r} ${asked}`;", "10 1", "10 1", "10 1" },
				{ "int r = C[\"a\"][I]; return `${r} ${asked}`;", "90 1", "90 1", "10 1" },
				{ "M[\"a\"][I] = 7; return `${M}`;", "{\"a\": [7, 91]}", no_entry, no_entry },
				{ "N[\"a\"][I] = 7; return `${N}`;", "{\"a\": [7, 91]}", no_entry, no_entry },
				{ "R[0][I] = 7; return `${R}`;", "[[7, 91]]", no_element, no_element },
				{ "A[\"a\"][I] = 7; return `${A.xs} ${asked}`;", "[7, 91] 1", no_object, "[7, 11] 1" },
				{ "N[\"a\"][I] += 1; return `${N}`;", "{\"a\": [91, 91]}", no_entry, no_entry },
				{ "R[0][I] /= 2; return `${R}`;", "[[45, 91]]", no_element, no_element },
				{ "int r = M[\"a\"][q.size() + 4]; return `${r}`;", "Array index 5 out of bounds for array of size 2 0", no_entry, no_entry },
				{ "int r = M[\"a\"][q[q.size() + 4]]; return `${r}`;", "Array index 5 out of bounds for array of size 1 0", "Array index 5 out of bounds for array of size 1 0", "Array index 5 out of bounds for array of size 1 0" },
				{ "int r = M[\"a\"][wipe() * q.size()]; return `${r}`;", no_entry, no_entry, no_entry },
			}) {
				for (const auto& [change, expected] : { std::pair{ "set", r.set }, { "whole", r.whole }, { "gone", r.gone } }) {
					check_all({filled(filled(R"(int asked = 0; var M = {"a": [10, 11]}; map<string, array<int>> N = {"a": [10, 11]}; array<array<int>> R = [[10, 11]];
						class O { array<int> xs = [10, 11]; array<int>& operator[](string k) { asked += 1; return xs; } }
						class V { array<int> xs = [10, 11]; array<int> operator[](string k) { asked += 1; return xs; } }
						var A = O(); var B = V(); O C = O(); bool replaced = false;
						int wipe() { M.remove("a"); return 0; }
						void replace() {
							if (replaced) { return; }
							replaced = true;
							if ("$change" == "whole") { M = {"a": [0]}; N = {"a": [0]}; R = [[0]]; A = O(); B = V(); C = O(); }
							if ("$change" == "gone") { M.remove("a"); N.remove("a"); R.clear(); return; }
							M["a"] = [90, 91]; N["a"] = [90, 91]; R[0] = [90, 91]; A.xs = [90, 91]; B.xs = [90, 91]; C.xs = [90, 91];
						}
						string go(const array<int>& q) { arm(); try { $statement } catch (e) { return `${e} ${asked}`; } } go(box.list))",
						"$change", change), "$statement", filled(r.statement, "I", "q[0 % q.size()]"))}, expected, std::string(change) + ": " + r.statement);
				}
			}
		});

		test("a_parked_calls_receiver_is_what_its_variable_or_field_holds_when_it_goes_on", [this]() {
			all({R"(
				var xs = [1]; string s = "ab"; class G { array<int> ys = [1]; } G g = G();
				coroutine int parked() {
					xs.push((yield 1) == null ? 5 : 6); s.append((yield 2) == null ? "!" : "?"); g.ys.push((yield 3) == null ? 7 : 8);
					array<int> own = [1]; auto swap = [&own]() { own = [2]; return 3; }; own.push((yield 4) == null ? swap() : 0);
					yield own.size(); return own[1];
				}
				auto h = parked(); h.next(); xs = [10, 20]; h.next(); s = "xyz"; h.next(); g.ys = [30]; h.next(); int n = h.next();
				`${xs} ${s} ${g.ys} ${n}`
			)"}, "[10, 20, 5] xyz! [30, 7] 2");
		});

		test("a_character_a_later_operand_stores_is_not_in_the_string_read_before_it", [this]() {
			all({R"(
				string text(char c) { return `${c}`; }
				string joined() { string s = "abc"; return s + text(s[0] = 'x'); }
				bool same() { string s = "x"; return s == text(s[0] = 'y'); }
				`${joined()} ${same()}`;
			)"}, "abcx false");
		});

		test("operands_ahead_of_a_character_store_into_another_string_stand", [this]() {
			all({R"(
				string text(char c) { return `${c}`; }
				string joined() { string s = "abc"; string t = "q"; return s + text(t[0] = 'x') + t; }
				int summed() { string t = "q"; int n = 5; return n + cast<int>(t[0] = 'x') + n; }
				float scaled() { string t = "q"; int n = 5; float f = 1.5; return n * f + n * cast<int>(t[0] = 'x'); }
				string compound() { string s = "abc"; var t = "q"; string none = ""; return s + `${t[0] += none}` + t; }
				int looped() { string t = "q"; int n = 0; for (int i = 0; i < 40; ++i) { n = n + i * cast<int>(t[0] = 'x'); } return n; }
				`${joined()} ${summed()} ${scaled()} ${compound()} ${looped()}`;
			)"}, "abcxx 130 607.5 abcqq 93600");
		});

		// what a caller compiled while its callee kept no reference is not what it runs once the callee is replaced by one that does
		test("a_reloaded_callee_that_keeps_its_reference_counts_from_its_callers_next_call", [this]() {
			const std::string program = "string s = \"\"; for (int i = 0; i < 2; ++i) { int b = 1; by_value(b); int c = b + kept(); s += `${c}`; }\ns;";
			all({keeper() + R"(
				int by_value(int v) { return v; }
				int by_reference(int& r) { return r; }
				int use_value() { int b = 1; by_value(b); return b + kept(); }
				int use_reference() { int b = 1; by_reference(b); return b + kept(); }
				auto in_lambda = []() { int b = 1; by_value(b); return b + kept(); };
				`${use_value()} ${use_reference()} ${in_lambda()}`;
			)", program, R"(
				int by_value(int& r) { grab(r); return r; }
				int by_reference(int& r) { grab(r); return r; }
				`${use_value()} ${use_reference()} ${in_lambda()}`;
			)", program}, "6 6 6 | 66 | 3 3 3 | 33");
			all({keeper() + R"(
				class Taker { Taker() {} Taker(int v) {} int take(int v) { return v; } int hold(int v) { return v; } }
				class Child : Taker { int sum = 0; Child(int p) : Taker(p) { sum = p + kept(); } }
				int use_method(shared_ptr<Taker> t) { int b = 1; t->take(b); return b + kept(); }
				int use_field(shared_ptr<Taker> t) { int b = 1; t->hold(b); return b + kept(); }
				int use_constructor() { int b = 1; Taker t(b); return b + kept(); }
				`${use_method(make_shared<Taker>())} ${use_field(make_shared<Taker>())} ${use_constructor()} ${Child(1).sum}`;
			)", R"(
				class Taker { Taker() {} Taker(int& r) { grab(r); } int take(int& r) { grab(r); return r; } function<int(int&)> hold = [](int& r) { grab(r); return r; }; }
				`${use_method(make_shared<Taker>())} ${use_field(make_shared<Taker>())} ${use_constructor()} ${Child(1).sum}`;
			)"}, "6 6 6 6 | 3 3 3 3");
			all({keeper() + R"(
				class Sink { void push(int& r) { grab(r); } }
				class Holder { array<int> held; }
				int use(shared_ptr<Holder> h) { int b = 1; h->held.push(b); return b + kept(); }
				`${use(make_shared<Holder>())}`;
			)", R"(
				class Holder { Sink held; }
				`${use(make_shared<Holder>())}`;
			)"}, "6 | 3");
			all({keeper() + R"(
				class Base { int w = 2; }
				class Child : Base {
					int multiplying(int v) { return w * w * 10 + v; }
					int use() { int b = 1; grab(b); return multiplying(b); }
				}
				auto c = Child();
				`${c.use()}`;
			)", R"(
				class Vary { int operator*(const Vary& o) { return kept(); } }
				class Base { Vary w = Vary(); }
				`${c.use()}`;
			)"}, "41 | 21");
		});

		// a local a callee takes by value stays in place across the calls after it; once a definition makes the call pass a reference, or call
		// what a value holds, its callers are compiled again at their next call
		test("a_local_passed_by_value_is_read_in_order_once_its_callee_may_take_a_reference", [this]() {
			struct replaced { const char* callee; std::vector<std::string> units; const char* expected; };
			const std::vector<replaced> cases = {
				{ "a function", { R"(int f(int a) { return a + 1; } int g() { int x = 1; return x + f(x); } g())",
				    R"(int f(int& a) { a = 50; return 1; } g())" },
				  "3 | 2" },
				{ "a function an overload joins", { R"(int f(int a) { return a + 1; } int g() { int x = 1; return x + f(x); } g())",
				    R"(int f(float& a) { a = 50; return 1; } int f(int& a) { a = 50; return 1; } g())" },
				  "3 | 2" },
				{ "a function a class replaces", { R"(int f(int a) { return a + 1; } var g() { int x = 1; array<var> l = [x, f(x)]; return l[0]; } g())",
				    R"(class f { int k = 1; f(int& a) { a = 50; } } g())" },
				  "1 | 1" },
				{ "a namespace's function", { R"(namespace ns { int f(int a) { return a + 1; } int h() { int x = 1; return x + f(x); } } int g() { int x = 1; return x + ns::f(x); } g() * 100 + ns::h())",
				    R"(namespace ns { int f(int& a) { a = 50; return 1; } } g() * 100 + ns::h())" },
				  "303 | 202" },
				{ "a namespace's function a variable replaces", { R"(namespace ns { int f(int a) { return a + 1; } int h() { int x = 1; return x + f(x); } } int g() { int x = 1; return x + ns::f(x); } g() * 100 + ns::h())",
				    R"(namespace ns { var f = [](int& a) { a = 50; return 1; }; } g() * 100 + ns::h())" },
				  "303 | 202" },
				{ "a method", { R"(class C { int m(int a) { return a + 1; } } int g(C c) { int x = 1; return x + c.m(x); } g(C()))",
				    R"(class C { int m(int& a) { a = 50; return 1; } } g(C()))" },
				  "3 | 2" },
				{ "a method a field replaces", { R"(class C { int m(int a) { return a + 1; } } int g(C c) { int x = 1; return x + c.m(x); } g(C()))",
				    R"(class C { var m = [](int& a) { a = 50; return 1; }; } g(C()))" },
				  "3 | 2" },
				{ "a method a new class's field hides", { R"(class B { int m(int a) { return a + 1; } } int g(B b) { int x = 1; return x + b.m(x); } g(B()))",
				    R"(class D : B { var m = [](int& a) { a = 50; return 1; }; } g(D()))" },
				  "3 | 2" },
				{ "a method an earlier class's field hides", { R"(class B { } class D : B { var m = [](int& a) { a = 50; return 1; }; } 1)",
				    R"(class B { int m(int a) { return a + 1; } } int g(B b) { int x = 1; return x + b.m(x); } g(B()) * 100 + g(D()))" },
				  "1 | 302" },
				{ "a static method", { R"(class C { static int m(int a) { return a + 1; } } int g() { int x = 1; return x + C::m(x); } g())",
				    R"(class C { static int m(int& a) { a = 50; return 1; } } g())" },
				  "3 | 2" },
				{ "a static method that uncovers its base's", { R"(class B { static int m(int& a) { a = 50; return 1; } } class D : B { static int m(int a) { return a + 1; } } int g() { int x = 1; return x + D::m(x); } g())",
				    R"(class D : B { } g())" },
				  "3 | 2" },
				{ "a static method a namespace overrides", { R"(class C { static int m(int a) { return a + 1; } } int g() { int x = 1; return x + C::m(x); } g())",
				    R"(namespace C { int m(int& a) override { a = 50; return 1; } } g())" },
				  "3 | 2" },
				{ "a method of another base", { R"(class B { int m(int a) { return a + 1; } } class D : B { } int g(D d) { int x = 1; return x + d.m(x); } g(D()))",
				    R"(class E { int m(int& a) { a = 50; return 1; } } class D : E { } g(D()))" },
				  "3 | 2" },
				{ "a function a base's new method hides", { R"(class B { int q = 1; } int f(int a) { return a + 1; } class D : B { int n() { int x = 1; return x + f(x); } } D().n())",
				    R"(class B { int q = 1; int f(int& a) { a = 50; return 1; } } D().n())" },
				  "3 | 2" },
				{ "a constructor", { R"(class C { int k = 1; C(int a) { k = a + 1; } } int g() { int x = 1; return x + C(x).k; } g())",
				    R"(class C { int k = 1; C(int& a) { a = 50; } } g())" },
				  "3 | 2" },
				{ "a host's function", { R"(int g() { int x = 1; return x + to_string(x).size(); } g())",
				    R"(string to_string(int& a) { a = 50; return "abc"; } g())" },
				  "2 | 4" },
				{ "a host's function a base's new method hides", { R"(class B { int q = 1; } class D : B { int n() { int x = 1; return x + to_string(x).size(); } } D().n())",
				    R"(class B { int q = 1; string to_string(int& a) { a = 50; return "abc"; } } D().n())" },
				  "2 | 4" },
				{ "a callee whose body begins to run code", { R"(function<int()> kept = []() { return 5; }; void grab(int& r) { kept = [&r]() { r = r * 10; return r; }; } class C { int m(int a) { return a + 1; } } int g(C c) { int x = 1; grab(x); return x + c.m(5); } g(C()))",
				    R"(class C { int m(int a) { kept(); return a + 1; } } g(C()))" },
				  "7 | 7" },
				{ "a copied object's function", { R"(int f(int a) { return a + 1; } class K { var h; void make() { int inner() { int x = 1; return x + f(x); } h = inner; } } K a = K(); a.make(); K b = a; a.h() * 100 + b.h())",
				    R"(int f(int& a) { a = 50; return 1; } K c = b; (a.h() * 100 + b.h()) * 100 + c.h())" },
				  "303 | 20202" },
				{ "a loop", { R"(int f(int a) { return a + 1; } int g() { int s = 0; for (int i = 0; i < 300; ++i) { int x = i; s += x + f(x); } return s; } int warm() { int r = 0; for (int i = 0; i < 50; ++i) { r = g(); } return r; } warm())",
				    R"(int f(int& a) { a = 50; return 1; } warm())" },
				  "90000 | 45150" },
				{ "a loop over a method", { R"(class C { int m(int a) { return a + 1; } } int g(C c) { int s = 0; for (int i = 0; i < 300; ++i) { int x = i; s += x + c.m(x); } return s; } int warm() { int r = 0; for (int i = 0; i < 50; ++i) { r = g(C()); } return r; } warm())",
				    R"(class C { int m(int& a) { a = 50; return 1; } } warm())" },
				  "90000 | 45150" },
				{ "a parallel loop", { R"(int f(int a) { return a + 1; } int g(int x) { return x + f(x); } array<int> run() { array<int> o = [0, 0, 0, 0]; parallel_for (int i = 0; i < 4; ++i) { int x = i; o[i] = x + g(x); } return o; } `${run()}`)",
				    R"(int f(int& a) { a = 50; return 1; } `${run()}`)" },
				  "[1, 4, 7, 10] | [1, 3, 5, 7]" },
				{ "a function value the callee passes its parameter to", { R"(var held = [](int a) { return a; }; int f(int a) { held(a); return a; } int g() { int x = 1; int y = f(x); return x * 100 + y; } g())",
				    R"(held = [](int& a) { a = 9; return a; }; g())" },
				  "101 | 109" },
				{ "a method called with what a T& took, a new class's field hides", { R"(array<int> ga = [1]; int bump() { ga[0] = 5; return 3; } class B { int m(array<int>& a, int b) { return a[0] * 10 + b; } } int g(B& r) { ga = [1]; return r.m(ga, bump()); } B b; g(b))",
				    R"(class D : B { var m = [](array<int> a, int b) { return a[0] * 10 + b; }; } D d; g(d))" },
				  "53 | 13" },
				{ "a vector whose method is called, a new class's handle hides", { R"(using math::vec2; class H { float v = 1.0; H(float a) { v = a; } float dot(vec2 o) { return v + o.x; } } vec2 g = vec2(1.0, 2.0); var cur = null;
				    vec2 set() { if (cur != null) { cur.g = make_shared<H>(99.0); } return vec2(3.0, 4.0); } class B { float go() { return g.dot(set()); } } `${B().go()}`)",
				    R"(class D : B { shared_ptr<H> g = make_shared<H>(10.0); } auto d = make_shared<D>(); cur = d; `${d.go()}`)" },
				  "11.0 | 13.0" },
				{ "a method of what a function gives, which gives another class", { R"(class B { int m(int a) { return a + 1; } } class C { int m(int& a) { a = 50; return 1; } } B mk() { return B(); } int g() { auto b = mk(); int x = 1; return x + b.m(x); } g())",
				    R"(C mk() { return C(); } g())" },
				  "3 | 2" },
				{ "a method the same text's derived class hides", { R"(class B { int m(int a) { return a + 1; } } class D : B { var m = [](int& a) { a = 50; return 1; }; } int g(B b) { int x = 1; return x + b.m(x); } g(B()) * 100 + g(D()))" }, "302" },
				{ "a function the same text's variable replaces", { R"(int m(int a) { return a + 1; } int g() { int x = 1; return x + m(x); } int r = g(); var m = [](int& a) { a = 50; return 1; }; r * 100 + g())" }, "302" },
				{ "a function a field of the same text hides", { R"(int m(int a) { return a + 1; } class B { int go() { int x = 1; return x + m(x); } } class D : B { var m = [](int& a) { a = 50; return 1; }; } B().go() * 100 + D().go())" }, "302" },
				{ "a top level's own later class", { R"(class B { int m(int a) { return a + 1; } } int r = 0; { B b = B(); int x = 1; r = x + b.m(x); } class D : B { var m = [](int& a) { a = 50; return 1; }; } { B b = D(); int x = 1; r = r * 100 + x + b.m(x); } r)" },
				  "302" },
			};
			for (const replaced& c : cases) { all(c.units, c.expected, c.callee); }
		});

		// a result that can hold no object is not kept: the call on it compiles as one on a name
		test("a_temporary_that_can_hold_no_object_is_not_kept", [this]() {
			const auto file = jai::foundry::test_temp_directory() / "temporaries_library.jai";
			std::ofstream(file, std::ios::binary | std::ios::trunc) << "string far() { return \"x\"; } array<string> far_list() { return [\"x\"]; }";
			const std::string library = "import \"" + file.generic_string() + "\"; class H { int n = 1; array<string> page() { return [\"x\"]; } string own() { return page().join(\",\"); } } ";
			struct row { const char* function; size_t kept; };
			for (const row& r : std::vector<row>{
				{ "string text() { return \"x\"; } int go() { return text().size(); }", 0 },
				{ "array<string> list() { return [\"x\"]; } string go() { return list().join(\",\"); }", 0 },
				{ "map<string, array<int>> table() { map<string, array<int>> m; return m; } int go() { return table().size(); }", 0 },
				{ "string go() { H h; return h.page().join(\",\") + h.own(); }", 0 },
				{ "int go() { return H().n + H().own().size(); }", 2 },
				{ "int go() { return far().size() + far_list().size(); }", 0 },
				{ "array<H> many() { return [H()]; } int go() { return many().size(); }", 1 },
				{ "array<var> any() { return [1]; } int go() { return any().size(); }", 1 },
				{ "coroutine string steps() { yield \"x\"; } string go() { return steps().next(); }", 1 },
				{ "int go() { return cast<string>(12).size(); }", 0 },
				{ "int go() { H h; return cast<H>(h).n; }", 1 },
				{ "int go() { H a; H b; return (a.n > 0 ? a : b).n; }", 0 },
				{ "int go() { H a; bool c = true; return (c ? cast<H>(a) : a).n; }", 1 },
			         }) {
				size_t kept = 0;
				run("vm", {}, [&](engine& e) {
					e.disassembly_sink([&kept](const std::string& text, const std::string&) {
						for (size_t at = text.find("\tCALL_TEMP "); at != std::string::npos; at = text.find("\tCALL_TEMP ", at + 1)) { ++kept; }
					});
					e.execute(library + r.function + " go();");
				});
				check_eq(r.kept, kept, r.function);
			}
			std::filesystem::remove(file);
		});

		// an imported file the host runs again declares its own names again: its callers are compiled for what each text declares, as if it
		// had been the first. A name two units declare, or one text twice, is no one's: what is called by it is asked at each call for good
		test("a_reload_is_no_second_declaration_of_its_files_names", [this]() {
			const auto file = jai::foundry::test_temp_directory() / "declared_names_library.jai";
			const std::string start = "function<int()> kept = []() { return 5; }; void grab(int& r) { kept = [&r]() { r = r + 1; return r; }; } class Sink { void push(int& r) { grab(r); } }\n";
			const std::string by_value = start + "int f(int a) { return a + 1; } class C { int m(int a) { return a + 1; } } array<int> held;";
			const std::string by_reference = start + "int f(int& a) { a = 50; return 1; } class C { int m(int& a) { a = 50; return 1; } } Sink held;";
			const std::string callers = "import \"" + file.generic_string() + "\"; int call() { int x = 1; return x + f(x); } int method(C c) { int x = 1; return x + c.m(x); } int pushed() { int b = 1; held.push(b); return b + kept(); }";
			const std::string run_all = "`${call()} ${method(C())} ${pushed()}`";
			for (const char* backend : { "interpreter", "vm", "vm-reference", "register form", "register form, blocks at once" }) {
				std::string listing, seen;
				const auto rests = [&listing](const std::string& name) { return listing.find("-- rests on " + name + "\n") != std::string::npos ? "+" : "-"; };
				const auto body = [&](engine& e) {
					if (backend != std::string("interpreter")) { e.disassembly_sink([&listing](const std::string& text, const std::string&) { listing += text; }); }
					const auto ran = [&](const std::string& text) {
						if (!text.empty()) { std::ofstream(file, std::ios::binary | std::ios::trunc) << text; }
						e.execute_file(file.string());
						listing.clear();
						seen += e.execute(run_all).to_string() + " ";   // what it compiles is listed as it runs
						for (const char* name : { "f", "__class_C", "held" }) { seen += rests(name); }
						seen += " | ";
					};
					std::ofstream(file, std::ios::binary | std::ios::trunc) << by_value;
					e.execute(callers);
					ran(by_value + " ");
					ran(by_reference);
					ran(by_value + "  ");
					ran("");
					e.execute("class D : C { var m = [](int& a) { a = 50; return 1; }; }");
					ran(by_value);
				};
				run(backend, {}, body);
				const bool trusts = !std::string(backend).starts_with("interpreter") && backend != std::string("vm-reference");
				// pushed() trusts `held` over the Sink too, whose push takes a T&
				const std::string all = trusts ? "+++" : "---", without_class = trusts ? "+-+" : "---";
				check_eq("3 3 6 " + all + " | 2 2 3 " + all + " | 3 3 6 " + all + " | 3 3 6 --- | 3 3 6 " + without_class + " | ", seen, backend);
			}
			std::filesystem::remove(file);
		});

		// a built-in method takes values: a local it is passed stays in place across the calls after it until the name can hold something else
		test("a_local_pushed_to_a_container_is_read_in_order_once_its_name_may_hold_a_class", [this]() {
			struct replaced { const char* container; std::vector<std::string> units; const char* expected; };
			const std::string use = " int use() { int b = 1; held.push(b); return b + kept(); } ", also = " int also() { int b = 1; held.push(b); return b + kept(); } ";
			const std::vector<replaced> cases = {
				{ "a program variable the host defines anew", { "array<int> held;" + use + "use()", "host_sets_held(Sink()); use()" }, "6 | 3" },
				{ "a program variable a grafted function pushes to", { "array<int> held; int put(int a) { held.push(a); return a; } int use() { int s = 0; for (int i = 0; i < 40; ++i) { int b = i; s += put(b); s += b + kept(); } return s; } use()", "host_sets_held(Sink()); use()" }, "1760 | 2380" },
				{ "a program variable a class's new field hides", { "array<int> held; class B {" + use + "} class D : B {" + also + "} D().use() * 100 + D().also()", "class B { Sink held;" + use + "} D().use() * 100 + D().also()" }, "606 | 303" },
				{ "a program variable a derived class's field hides", { "array<int> held; class B {" + use + "} B().use()", "class D : B { Sink held; } D().use()" }, "6 | 3" },
				{ "a field a derived class's hides", { "class B { array<int> held;" + use + "} B().use()", "class D : B { Sink held; } D().use()" }, "6 | 3" },
				{ "a field declared again", { "class C { array<int> held;" + use + "} class D : C {" + also + "} D().use() * 100 + D().also()", "class C { Sink held;" + use + "} D().use() * 100 + D().also()" }, "606 | 303" },
			};
			for (const replaced& c : cases) {
				std::vector<std::string> units = c.units;
				units.front() = keeper() + "class Sink { void push(int& r) { grab(r); } }\n" + units.front();
				all(units, c.expected, c.container);
			}
		});

		// code compiled before a reload reads what the static holds after it: its value converted to the new type, or the new initializer's
		test("a_static_a_reload_retypes_is_read_as_its_new_type", [this]() {
			struct retyped { const char* before; const char* after; const char* read; const char* expected; };
			for (const retyped& r : { retyped{"int k = 6", "string k = \"new\"", "6", "6 string"}, retyped{"string k = \"6\"", "int k = 9", "6", "9 int"}, retyped{"array<int> k = [6]", "string k = \"new\"", "[6]", "[6] string"},
			                          retyped{"int k = 6", "array<int> k = [1, 2]", "6", "[1, 2] array"}, retyped{"int k = 6", "float k = 2.5", "6", "6.0 float"}, retyped{"float k = 6.9", "int k = 2", "6.9", "6 int"},
			                          retyped{"var k = \"s\"", "int k = 2", "s", "2 int"}, retyped{"int k = 2", "var k = \"s\"", "2", "2 int"}, retyped{"var k = null", "int k = 4", "null", "4 int"},
			                          retyped{"auto k = 6", "auto k = \"new\"", "6", "6 string"}, retyped{"A k = A()", "B k = B()", "A{n: 1}", "B{n: 2} B"} }) {
				const std::string read = r.read, held = std::string(r.expected).substr(0, std::string(r.expected).rfind(' '));
				all({ std::string("class A { int n = 1; } class B { int n = 2; } class C { static ") + r.before + "; } class D : C { static var bare() { return k; } } var named() { return C::k; } "
				      "var f = []() { return C::k; }; string read() { return `${named()} ${D::bare()} ${f()}`; } read()",
				      std::string("class C { static ") + r.after + "; } read() + \" \" + reflect::type_of(C::k)" },
				    read + " " + read + " " + read + " | " + held + " " + held + " " + r.expected, std::string(r.before) + " to " + r.after);
			}
		});

		test("a_static_retyped_from_int_to_float_divides_as_a_float", [this]() {
			all({ R"(class C { static int k = 7; } class D : C { static var bare() { return k / 2; } } var named() { return C::k / 2; } var f = []() { return C::k / 2; };
				float typed() { return C::k / 2; } void up() { C::k += 1; } string read() { return `${named()} ${D::bare()} ${f()} ${typed()}`; } read())",
			      "class C { static float k = 1; } string s = read(); up(); s + \", \" + read()" }, "3 3 3 3.0 | 3.5 3.5 3.5 3.5, 4.0 4.0 4.0 4.0", "k / 2");
		});

		// a method the receiver no longer has is refused ahead of the arguments, whatever kind the checker found when the caller compiled
		test("a_receiver_a_reload_retyped_is_judged_ahead_of_its_arguments", [this]() {
			struct retyped { const char* what; const char* before; const char* after; const char* expected; };
			for (const retyped& r : { retyped{"a static", "class S { static array<int> k = [1]; } void go() { S::k.push(re()); }", "class S { static string k = \"q\"; }", "string has no member 'push'"},
			                          retyped{"a static in a loop", "class S { static array<int> k = [1]; } void go() { for (int i = 0; i < 3; ++i) { S::k.push(re()); } }", "class S { static int k = 5; }", "int has no member 'push'"},
			                          retyped{"a static in a lambda", "class S { static array<int> k = [1]; } var go = []() { S::k.push(re()); };", "class S { static string k = \"q\"; }", "string has no member 'push'"},
			                          retyped{"a static's string", "class S { static string k = \"ab\"; } void go() { var x = S::k.substr(re() - 3); }", "class S { static array<int> k = [7]; }", "array has no member 'substr'"},
			                          retyped{"a base's static named bare", "class S { static array<int> k = [1]; } class D : S { static void run() { k.push(re()); } } void go() { D::run(); }", "class S { static string k = \"q\"; }", "string has no member 'push'"},
			                          retyped{"a base's field named bare", "class S { array<int> k = [1]; } class D : S { void run() { k.push(re()); } } D d; void go() { d.run(); }", "class S { string k = \"q\"; }", "string has no member 'push'"},
			                          retyped{"a base's field in a lambda", "class S { array<int> k = [1]; } class D : S { void run() { auto f = [&]() { k.push(re()); }; f(); } } D d; void go() { d.run(); }", "class S { string k = \"q\"; }", "string has no member 'push'"},
			                          retyped{"a call's result", "array<int> f() { return [1]; } void go() { var x = f().contains(re()); }", "int f() { return 4; }", "int has no member 'contains'"},
			                          retyped{"an element", "class S { static array<array<int>> k = [[1]]; } void go() { S::k[0].push(re()); }", "class S { static array<string> k = [\"q\"]; }", "string has no member 'push'"},
			                          retyped{"a method dropped", "class S { int m(int a) { return a; } } S s; int use(S& r) { return r.m(re()); } void go() { use(s); }", "class S { }", "S has no member 'm'"},
			                          retyped{"a method dropped below a path", "class S { int m(int a) { return a; } } class H { S s; } H h; int use(H& r) { return r.s.m(re()); } void go() { use(h); }", "class S { }", "S has no member 'm'"},
			                          retyped{"a field dropped", "class S { array<int> k = [1]; } S s; void use(S& r) { r.k.push(re()); } void go() { use(s); }", "class S { }", "S has no member 'k'"},
			                          retyped{"a variable's field dropped", "class S { array<int> k = [1]; } S s; void go() { s.k.push(re()); }", "class S { }", "S has no member 'k'"},
			                          retyped{"a static dropped", "class S { static array<int> k = [1]; } void go() { S::k.push(re()); }", "class S { }", "class S has no static member 'k'"},
			                          retyped{"a base's static dropped", "class S { static array<int> k = [1]; } class D : S { } void go() { D::k.push(re()); }", "class S { }", "class D has no static member 'k'"},
			                          retyped{"a base's bare field dropped", "class S { array<int> k = [1]; } class D : S { void run() { k.push(re()); } } D d; void go() { d.run(); }", "class S { }", "Undefined variable 'k'"},
			                          retyped{"a base's bare static dropped", "class S { static array<int> k = [1]; } class D : S { static void run() { k.push(re()); } } void go() { D::run(); }", "class S { }", "Undefined variable 'k'"},
			                          retyped{"a base taken away", "class B { int m(int a) { return a; } } class S : B { } S s; int use(S& r) { return r.m(re()); } void go() { use(s); }", "class S { }", "S has no member 'm'"},
			                          retyped{"a base's field taken away", "class B { array<int> k = [1]; } class S : B { } S s; void use(S& r) { r.k.push(re()); } void go() { use(s); }", "class S { }", "S has no member 'k'"},
			                          retyped{"another base", "class A { } class B { int m(int a) { return a; } } class S : B { } S s; int use(S& r) { return r.m(re()); } void go() { use(s); }", "class S : A { }", "S has no member 'm'"},
			                          retyped{"a base that loses its base", "class B { int m(int a) { return a; } } class S : B { } class D : S { } D d; int use(D& r) { return r.m(re()); } void go() { use(d); }", "class S { }", "D has no member 'm'"} }) {
				all({ std::string("string log = \"\"; int re() { log += \"arg \"; return 3; } ") + r.before + " go(); go(); log", r.after + std::string(" log = \"\"; try { go(); } catch (e) { log += e; } log") },
				    std::string(std::string(r.what) == "a static in a loop" ? "arg arg arg arg arg arg " : "arg arg ") + " | " + r.expected, r.what);
			}
		});

		// an assignment writes the object of a script class's variable, and gives the variable another where the class is on a host's
		test("a_receiver_is_what_its_variable_holds_then_once_a_reload_puts_its_class_on_a_hosts", [this]() {
			struct receiver { const char* what; const char* program; const char* start; };
			const std::string text = " { int v = 1; B(int a = 1) { v = a; } int m(int k) { return v * 100 + k; } }";
			for (const receiver& r : { receiver{"a local", "int go() { B b(1); auto set = [&b]() { b = B(7); return 2; }; return b.m(set()); }", ""},
			                           receiver{"a local in a loop", "int go() { int s = 0; for (int i = 0; i < 3; ++i) { B b(1); auto set = [&b]() { b = B(7); return 2; }; s = b.m(set()); } return s; }", ""},
			                           receiver{"a local in a lambda", "auto go = []() { B b(1); auto set = [&b]() { b = B(7); return 2; }; return b.m(set()); };", ""},
			                           receiver{"a variable", "B b(1); int set() { b = B(7); return 2; } int go() { b = B(1); return b.m(set()); }", "b = B(1); "},
			                           receiver{"a path", "class K { B b; } K h; int set() { h.b = B(7); return 2; } int go() { h.b = B(1); return h.b.m(set()); }", "h = K(); "},
			                           receiver{"a bare field", "class K { B b; int set() { b = B(7); return 2; } int run() { b = B(1); return b.m(set()); } } K h; int go() { return h.run(); }", "h = K(); "} }) {
				all({ "class A { } class B : A" + text + r.program + " go(); go()", "class B : random" + text + r.start + "go()" }, "702 | 702", r.what);
				all({ "class A { } class B : A" + text + r.program + " go(); go()", std::string("class A : random { } ") + r.start + "go()" }, "702 | 702", std::string(r.what) + ", through the class's base");
			}
		});

		// what a getter gives, or a field's object with an operator(), is known once the arguments ran: it takes each as its parameter would have
		test("a_member_a_getter_or_an_object_answers_binds_its_arguments_where_they_are_evaluated", [this]() {
			const std::string start = "array<int> ga = [1]; int bump() { ga[0] = 5; return 3; }\n"
			                          "class Base { int hit(array<int>& x, int y) { return x[0] * 100 + y; } }\n";
			struct taken { const char* parameter; const char* expected; };
			for (const taken& t : { taken{"array<int> x", "103"}, taken{"var x", "103"}, taken{"array<int>& x", "503"}, taken{"const array<int>& x", "503"} }) {
				const std::string takes = std::string("(") + t.parameter + ", int y)", body = " { return x[0] * 100 + y; }";
				const std::vector<std::pair<const char*, std::string>> classes = {
					{ "a getter over a method", "class Derived : Base { var _get_hit() { return []" + takes + body + "; } }" },
					{ "a getter over a field", "class Derived : Base { var hit = 1; var _get_hit() { return []" + takes + body + "; } }" },
					{ "a getter's object", "class Fn { int operator()" + takes + body + " } class Derived : Base { Fn _get_hit() { return Fn(); } }" },
					{ "a field's object", "class Fn { int operator()" + takes + body + " } class Derived : Base { Fn hit = Fn(); }" },
				};
				for (const auto& [what, declared] : classes) {
					all({ start + declared + " int go(Base& r) { return r.hit(ga, bump()); } Derived d; go(d)" }, t.expected, std::string(what) + ", " + t.parameter);
					all({ start + declared + " int go() { auto d = make_shared<Derived>(); return d.hit(ga, bump()); } go()" }, t.expected, std::string(what) + " through a handle, " + t.parameter);
					all({ start + declared + " int go() { var d = Derived(); return d.hit(ga, bump()); } go()" }, t.expected, std::string(what) + " in a var, " + t.parameter);
				}
			}
			all({ start + R"(array<array<int>> grid = [[1]]; int wipe() { grid.clear(); return 3; }
				class G { bool entered = false; var _get_hit() { return [this](array<int>& a, int b) { entered = true; return 1; }; } }
				string go(G& r) { try { r.hit(grid[0], wipe()); } catch (e) { return `${e} ${r.entered}`; } return "none"; }
				G g; go(g))" }, "Reference to a removed array element false", "a getter's T& parameter whose element the later argument removed");
			for (const auto& [what, declared] : std::vector<std::pair<const char*, const char*>>{ { "a getter's", "var _get_hit() { return raise; }" },
			         { "an object's", "Fn hit = Fn();" }, { "a var's", "var hit = raise;" }, { "a method's", "int hit(int& r, int y) { r += 100; return r + y; }" } }) {
				all({ std::string("array<int> row; int shift() { row.insert(0, 9); return 7; } int raise(int& r, int y) { r += 100; return r + y; }\n") +
				      "class Fn { int operator()(int& r, int y) { r += 100; return r + y; } } class G { " + declared + " }\n" + R"(
					string on(G& r) { row = [1, 2, 3]; return `${r.hit(row[1], shift())} ${row}`; }
					string held() { auto h = make_shared<G>(); row = [1, 2, 3]; return `${h.hit(row[1], shift())} ${row}`; } G g; `${on(g)} ${held()}`)" },
					"109 [9, 1, 102, 3] 109 [9, 1, 102, 3]", std::string(what) + " T& parameter follows the element a later argument moves");
			}
			all({ start + R"(class O { int k = 1; } auto o = make_shared<O>(); int swap() { o.k = 5; return 3; }
				class G { var _get_hit() { return [](shared_ptr<O> x, int y) { return x.k * 100 + y; }; } } int go(G& r) { return r.hit(o, swap()); } G g; go(g))" }, "503", "a getter's handle parameter");
		});

		test("a_callee_that_keeps_no_reference_writes_only_while_it_runs", [this]() {
			all({keeper() + R"(
				int by_value(int v) { v + 1; return v; }
				void raise(int& r) { r = r + 10; }
				int shown(const int& r) { return by_value(r); }
				int a() { int b = 1; by_value(b); return b + kept(); }
				int c() { int b = 1; raise(b); return b + kept(); }
				int d() { int b = 1; shown(b); return b * 10 + kept(); }
				int e() { int b = 1; int s = 0; for (int i = 0; i < 4; ++i) { raise(b); s += b + kept(); } return s; }
				`${a()} ${c()} ${d()} ${e()}`;
			)"}, "6 16 15 124");
		});

		// C++ [class.temporary]: a call's or a constructor's result a call is made on lives to the end of its full expression (docs/site/guide/07-classes.html,
		// "When an object dies"), whatever the call on it returns; the last made dies first
		test("a_debuggers_evaluation_in_a_returning_callees_destructor_leaves_the_caller_its_registers", [this]() {
			const auto evaluates = [](engine& e) {
				e.add_function("evaluate", [&e]() {
					execution_backend* const backend = detail::engine_access::get_execution_backend(e);
					backend->begin_debug_evaluation(std::chrono::seconds(1));
					backend->end_debug_evaluation();
				});
			};
			for (const char* backend : { "interpreter", "vm", "vm-reference", "register form", "register form, loops in it" }) {
				check_eq(std::string("1405"), run(backend, { "class V { ~V() { evaluate(); } } int g(int& n) { V v; n += 1; return n; }\n"
				                                             "int f() { int n = 1; int r = 0; for (int i = 0; i < 4; ++i) { r += g(n); } return r * 100 + n; } f()" }, evaluates), backend);
			}
		});

		test("a_temporary_a_call_is_made_on_lives_to_the_end_of_its_full_expression", [this]() {
			const std::string classes = R"(string log = "";
				int note(string s) { log += s; return 0; }
				class Hold { int n = 1; array<int> xs = [1]; string s = "ab"; Hold(int a) { n = a; } Hold& me() { return this; } array<int>& xr() { return this.xs; } string& sr() { return this.s; }
					Hold next() { return Hold(n + 1); } int sum(int a) { return a + xs[0]; } int fail() { throw "f"; } ~Hold() { log += `~${n}`; xs.clear(); s = "gone"; } }
				class Outer { Hold h = Hold(5); Hold& hr() { return this.h; } ~Outer() { log += "~O"; } }
				Hold mk(int a) { return Hold(a); }
				shared_ptr<Hold> mh(int a) { return make_shared<Hold>(a); }
				class F { int a = mk(1).me().sum(0); int b = mk(2).me().sum(note("f")); }
				class B { int v = 0; B(int a) { v = a; note("B"); } }
				class D : B { int w = 0; D() : B(mk(1).me().sum(0)), w(mk(2).me().sum(0)) { note("D"); } }
				class G { int v = 0; G(int a) { v = a; note("T"); } G() : this(mk(1).me().sum(0)) { note("D"); } }
				int by_default(int a = mk(1).me().sum(0)) { note("g"); return a; }
				int down(int n) { if (n == 0) { return 0; } return down(mk(n).me().sum(n - 2)); }
				coroutine int co_chain() { int n = mk(1).me().sum((yield 1) == null ? 1 : 0); note("n"); yield n; }
				coroutine int co_yield() { yield mk(1).me().sum(0); note("n"); yield 0; }
				coroutine int co_if() { if (mk(1).me().sum((yield 1) == null ? 1 : 0) == 2) { note("b"); } yield 0; }
				coroutine int co_while() { int i = 0; while (mk(i).me().sum((yield 1) == null ? i : 9) < 2) { note("b"); i += 1; } note("n"); yield 0; }
				coroutine int co_dropped() { Hold l = mk(9); int n = mk(1).me().sum(mk(2).me().sum((yield 1) == null ? 1 : 0)); yield n; }
				int three(Hold a, Hold b, int c) { return a.n + b.n + c; }
				coroutine int co_dropped_arguments() { Hold l = mk(9); int n = three(mk(1), mk(2), three(mk(3), mk(4), (yield 1) == null ? 1 : 0)); yield n; }
				coroutine int co_dropped_place() { Hold l = mk(9); mk(1).xr().push((yield 1) == null ? 1 : 0); yield 0; }
				coroutine array<int> co_lists() { Hold l = mk(4); yield [1]; yield [2]; }
				array<Hold> one_held() { return [mk(1)]; } int clear(shared_ptr<Hold>& h) { h = null; return 0; })";
			struct row { const char* what; const char* body; const char* expected; };
			for (const row& r : std::vector<row>{
				{ "a statement", R"(mk(1).xr().push(2); note(".");)", "~1." },
				{ "a store through it", R"(mk(1).xr()[0] = 5; note(".");)", "~1." },
				{ "a handle", R"(mh(1).xr().push(2); note(".");)", "~1." },
				{ "a constructor's", R"(Hold(1).xr().push(2); (new Hold(2)).xr().push(2); note(".");)", "~1~2." },
				{ "a declaration", R"(int n = mk(1).xr()[0]; note(`.${n}`);)", "~1.1" },
				{ "a method over T&", R"(int n = mk(1).me().sum(note("a")); note(`.${n}`);)", "a~1.1" },
				{ "a member of its member", R"(int n = Outer().hr().sum(note("a")); note(`.${n}`);)", "a~O~5.1" },
				{ "a method on a field", R"(int n = mk(1).me().xs.size(); mk(2).me().xs.push(note("a")); note(`.${n}`);)", "~1a~2.1" },
				{ "three in a chain", R"(int n = mk(1).next().next().sum(0); note(`.${n}`);)", "~3~2~1.1" },
				{ "two operands", R"(int n = mk(1).me().sum(0) + mk(2).me().sum(note("a")); note(`.${n}`);)", "a~2~1.2" },
				{ "an argument", R"(int n = math::max(mk(1).xr()[0], note("a")); note(`.${n}`);)", "a~1.1" },
				{ "a text", R"(string v = string::to_upper(mk(1).sr()) + mk(2).sr(); note(`.${v}`);)", "~2~1.ABab" },
				{ "a return", R"(auto f = []() { Hold l = mk(9); return mk(1).next().sum(0); }; int n = f(); note(`.${n}`);)", "~2~1~9.1" },
				{ "an argument that runs code", R"(int n = mk(1).sum(note("b")) + note("a"); note(`.${n}`);)", "ba~1.1" },
				{ "a conditional's", R"(int i = 1; int n = (i == 1 ? mk(1) : mk(2)).sum(0) + note("a"); int k = (i == 0 ? mh(3) : i == 1 ? mh(4) : mh(5)).sum(note("b")) + note("c"); note(`.${n}${k}`);)", "a~1bc~4.11" },
				{ "a conditional's over a variable", R"(shared_ptr<Hold> p = mh(1); int n = (p == null ? mh(2) : p).sum(0) + clear(p) + note("a"); note(`.${n}`);)", "a~1.1" },
				{ "its member, and a ??'s", R"(shared_ptr<Hold> p = mh(1); int n = (p == null ? mh(2) : p).n + clear(p) + note("a"); p = mh(3); int k = (p ?? mh(4)).n + clear(p) + note("b"); note(`.${n}${k}`);)", "a~1b~3.13" },
				{ "a conditional's of two variables is none", R"(shared_ptr<Hold> p = mh(1); shared_ptr<Hold> q = mh(2); int n = (p != null ? p : q).sum(0) + clear(p) + note("a"); note(`.${n}`);)", "~1a.1" },
				{ "a ??'s", R"(shared_ptr<Hold> p; int n = (p ?? mh(1)).sum(0) + note("a"); int k = (p ?? mh(2)).sum(note("b")) + note("c"); note(`.${n}${k}`);)", "a~1bc~2.11" },
				{ "a conditional's in an if", R"(int i = 1; if ((i == 1 ? mk(1) : mk(2)).sum(0) == 1) { note("b"); } note(".");)", "~1b." },
				{ "an if", R"(if (mk(1).me().sum(0) == 1) { note("b"); } note(".");)", "~1b." },
				{ "an else", R"(if (mk(1).me().sum(0) == 5) { note("b"); } else { note("e"); } note(".");)", "~1e." },
				{ "both sides of &&", R"(if (mk(1).me().sum(0) == 1 && mk(2).me().sum(0) == 1) { note("b"); } note(".");)", "~2~1b." },
				{ "&& stopped short", R"(if (mk(1).me().sum(0) == 5 && mk(2).me().sum(0) == 1) { note("b"); } note(".");)", "~1." },
				{ "|| stopped short", R"(if (mk(1).me().sum(0) == 1 || mk(2).me().sum(0) == 1) { note("b"); } note(".");)", "~1b." },
				{ "a branch of ?:", R"(for (int i = 0; i < 2; ++i) { int n = i == 0 ? mk(1).me().sum(0) : mk(2).me().sum(1); note(`.${n}`); })", "~1.1~2.2" },
				{ "a while", R"(int i = 0; while (mk(i).me().sum(i) < 3) { note("b"); i += 1; } note(".");)", "~0b~1b~2." },
				{ "a for", R"(for (int i = 0; mk(i).me().sum(i) < 3; i += mk(7).me().sum(0)) { note("b"); } note(".");)", "~0b~7~1b~7~2." },
				{ "a loop's body", R"(for (int i = 0; i < 3; ++i) { if (i == 1) { continue; } int n = mk(i).me().sum(i); note(`.${n}`); })", "~0.1~2.3" },
				{ "a loop left", R"(for (int i = 0; i < 3; ++i) { Hold l = mk(9); if (mk(i).me().sum(0) == 1) { break; } } note(".");)", "~0~9." },
				{ "a switch", R"(switch (mk(1).me().sum(0)) { case 1: note("c"); break; default: note("d"); } note(".");)", "~1c." },
				{ "a case's value", R"(for (int i = 0; i < 2; ++i) { switch (i) { case mk(1).me().sum(0): note("c"); continue; default: note("d"); } note("x"); })", "~1dx~1c" },
				{ "a value a case falls through", R"(int one = 1; switch (one) { case mk(1).me().sum(0): note("c"); fallthrough; case mk(2).me().sum(4): note("f"); break; } note(".");)", "~1cf." },
				{ "such a value in a loop", R"(for (int i = 0; i < 2; ++i) { switch (1) { case mk(1).me().sum(0): note("c"); fallthrough; case mk(2).me().sum(4): note("f"); continue; } } note(".");)", "~1cf~1cf." },
				{ "the last of the labels that share a body", R"(switch (8) { case mk(1).me().sum(0): case mk(2).me().sum(2): case mk(3).me().sum(7): note("f"); } note(".");)", "~1~2~3f." },
				{ "a label stacked behind the one that matched", R"(switch (3) { case mk(1).me().sum(0): case mk(2).me().sum(2): case mk(3).me().sum(7): note("f"); } note(".");)", "~1~2f." },
				{ "a throw in the chain", R"(try { Hold l = mk(9); mk(1).me().fail(); note("x"); } catch (e) { note("c"); } note(".");)", "~1~9c." },
				{ "a throw in an argument", R"(try { mk(1).me().sum(mk(2).me().fail()); } catch (e) { note("c"); } note(".");)", "~2~1c." },
				{ "a throw out of a function", R"(auto f = []() { Hold l = mk(9); return mk(1).me().fail(); }; try { f(); } catch (e) { note("c"); } note(".");)", "~1~9c." },
				{ "a throw in a loop", R"(for (int i = 0; i < 2; ++i) { try { mk(i).me().fail(); } catch (e) { note("c"); } })", "~0c~1c" },
				{ "a try inside a statement's loop", R"(for (int x : mk(3).xr()) { try { mk(1).me().fail(); } catch (e) { note("c"); } })", "~1c~3" },
				{ "a field's initializer", R"(F f = F(); note(`.${f.a}${f.b}`);)", "~1f~2.11" },
				{ "a base's and a field's argument", R"(D d = D(); note(`.${d.v}${d.w}`);)", "B~1~2D.11" },
				{ "a delegation's argument", R"(G g = G(); note(`.${g.v}`);)", "T~1D.1" },
				{ "a default argument", R"(int n = by_default(); note(`.${n}`);)", "~1g.1" },
				{ "a self tail call", R"(down(2); note(".");)", "~1~2." },
				{ "a coroutine's statement", R"(auto c = co_chain(); c.next(); note("y"); c.next(); note(".");)", "y~1n." },
				{ "a coroutine's yield", R"(auto c = co_yield(); c.next(); note("y"); c.next(); note(".");)", "y~1n." },
				{ "a coroutine's condition", R"(auto c = co_if(); c.next(); note("y"); c.next(); note(".");)", "y~1b." },
				{ "a coroutine's loop", R"(auto c = co_while(); c.next(); note("y"); c.next(); note("z"); c.next(); note(".");)", "y~0bz~1n." },
				{ "a coroutine dropped while it waits", R"(auto c = co_dropped(); c.next(); note("y"); c = null; note(".");)", "y~9~2~1." },
				{ "a coroutine dropped among its calls' arguments", R"(auto c = co_dropped_arguments(); c.next(); note("y"); c = null; note(".");)", "y~9~4~3~2~1." },
				{ "a coroutine dropped, only the chain's", R"(auto c = co_dropped_place(); c.next(); note("y"); c = null; note(".");)", "y~1~9." },
				{ "a coroutine the chain makes", R"(int n = co_lists().next().size() + note("a"); note(".");)", "a~4." },
				{ "an array that holds one", R"(int n = one_held().size() + note("a"); note(".");)", "a~1." },
				{ "a throw's operand", R"(try { throw mk(1).me().sum(0); } catch (e) { note(`c${e}`); } note(".");)", "~1c1." },
			         }) {
				all({ classes + " string go() { " + r.body + " return log; } go()" }, r.expected, r.what);
			}
			for (const row& r : std::vector<row>{
				{ "the program's level", R"(mk(1).xr().push(2); note("."); log)", "~1." },
				{ "the program's declaration", R"(int n = mk(1).xr()[0]; note(`.${n}`); log)", "~1.1" },
				{ "a program's caught throw", R"(try { mk(1).me().fail(); } catch (e) { note("c"); } log)", "~1c" },
				{ "a static field", R"(class S { static int a = mk(1).me().sum(0); static int b = mk(2).me().sum(note("s")); } note(`.${S::a}`); log)", "~1s~2.1" },
				{ "a namespace's variable", R"(namespace N { int a = mk(1).me().sum(0); int b = mk(2).me().sum(note("s")); } note(`.${N::a}`); log)", "~1s~2.1" },
				{ "a nested namespace's", R"(namespace N { namespace M { int a = mk(1).me().sum(0); void f() {} int b = mk(2).me().sum(note("s")); } int c = mk(3).me().sum(note("t")); } note("."); log)", "~1s~2t~3." },
			         }) {
				all({ classes + " " + r.body }, r.expected, r.what);
			}
		});
	}
};

} // namespace jai::foundry::tests

using evaluation_order_tests = jai::foundry::tests::evaluation_order_tests;
FOUNDRY_REGISTER(evaluation_order_tests)
