#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// A field's default that runs no code (a literal, an empty container, a math value, a program const, a class value whose own construction runs none)
// is made by a native step, ahead of a constructor's body or without one: what a program can see of it is what the interpreter's evaluation leaves.
class native_default_tests : public suite {
public:
	native_default_tests() : suite("Native Defaults") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		return e;
	}

	static std::string run(which w, const std::vector<std::string>& steps, cell_counters* counters = nullptr) {
		auto e = make_for(w);
		std::string result;
		for (const std::string& step : steps) {
			if (!result.empty()) { result += "|"; }
			try { result += e->execute(step).to_string(); } catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
		}
		if (counters) { *counters = detail::engine_access::cells_counters(*e); }
		return result;
	}

	unsigned long long agrees(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, steps), label + ": interpreter");
		cell_counters counted;
		check_eq(expected, run(which::vm, steps, &counted), label + ": vm");
		check_eq(expected, run(which::vm_reference, steps), label + ": vm-reference");
		return counted.frameless_constructions;
	}

	void forge_tests() override {
		test("every_kind_of_default_leaves_its_initializers_value", [this]() {
			const std::string value = "class V { float x = 1.5; int n; string s = \"v\"; } const int LIMIT = 3; ";
			const std::string fields = "array<int> a; array<string> b = []; array<V> c; array<shared_ptr<V>> d; array<var> e; map<string, int> f; map<int, V> g = {}; map<var, var> h; "
			                           "array<array<int>> i; array<bool> j; array<function<int()>> k; var m; string n = \"t\"; shared_ptr<V> o; int p = LIMIT; float q = 3; V r; bool s = true; "
			                           "char t = 'c'; function<int()> u; math::vec2 v; math::color w; math::ivec3 x; map<string, array<int>> y;";
			const std::string names = "a b c d e f g h i j k m n o p q r s t u v w x y";
			std::string shown = " string show(T& t) { string r = \"\"; ";
			for (size_t at = 0; at < names.size();) {
				const size_t end = std::min(names.find(' ', at), names.size());
				const std::string name = names.substr(at, end - at);
				shown += "r += reflect::type_name(t." + name + ") + \" \"; ";
				at = end + 1;
			}
			shown += "return r; } string run() { T t; string r = show(t); t.a.push(1); t.b.push(\"x\"); t.c.push(V()); t.d.push(make_shared<V>()); t.e.push(\"any\"); t.e.push(1); t.f[\"a\"] = 1; "
			         "t.g[1] = V(); t.h[\"k\"] = 1; t.i.push([1, 2]); t.j.push(true); t.y[\"q\"] = [1]; t.v.x = 2.5; T z; T y = t; y.a.push(2); y.n += \"!\"; y.r.x = 9.0; "
			         "return `${r}| ${t.a} ${t.b} ${t.c.size()} ${t.e} ${t.f} ${t.h} ${t.i} ${t.j} ${t.y} ${t.v.x} ${t.w.a} ${t.p} ${y.a} ${y.n} ${t.n} ${t.r.x} ${t.r.s} | ${z.a} ${z.n} ${z.r.x} ${z.q} "
			         "${z.m} ${z.f} ${z.v.x} ${z.x.z} ${z.p}`; } run();";
			std::string oracle;
			for (const char* constructor : { "", " T() {}", " T() { p += 0; }", " T() : q(3.0) {}" }) {
				const std::vector<std::string> program{ value + "class T { " + fields + constructor + " }" + shown };
				const std::string interp = run(which::interp, program);
				if (oracle.empty()) { oracle = interp; }
				check_true(interp.find("throw:") == std::string::npos, interp);
				agrees(program, oracle, std::string("a class with [") + constructor + "]");
			}
		});

		test("each_object_has_its_own_containers_and_class_values", [this]() {
			const unsigned long long frameless = agrees({ R"(
				class P { int x = 1; array<int> seen; }
				class Q { P p; map<string, P> named; array<P> all; int n = 0; Q(int k) { n = k; } }
				string run() {
					array<Q> qs;
					for (int i = 0; i < 20; ++i) { Q q(i); q.p.seen.push(i); q.named["k"] = q.p; q.all.push(q.p); q.all[0].x = i; qs.push(q); }
					Q last(7);
					return `${qs[0].p.seen} ${qs[19].p.seen} ${qs[3].all[0].x} ${qs[3].p.x} ${qs[5].named["k"].seen} ${last.p.seen} ${last.all.size()} ${last.named.size()} ${last.n}`;
				}
				run();
			)" }, "[0] [19] 3 1 [5] [] 0 0 7", "twenty objects");
			check_true(frameless >= 20, "their constructor took no frame: " + std::to_string(frameless));
		});

		test("defaults_run_in_declaration_order_the_bases_first", [this]() {
			agrees({ R"(
				string log = "";
				int note(string s, int v) { log += s + ";"; return v; }
				class N { int n = note("N", 1); }
				class A { array<int> a; int b = note("A.b", 2); N n; int c = 5; int d = note("A.d", c + a.size()); }
				class B : A { map<string, int> m; int e = note("B.e", c + d); array<int> f; string s = "s"; int g = note("B.g", s.size() + f.size()); B(int k) { note(`B(${k},${b},${g})`, 0); } }
				class C : B { array<string> t; C() : super(4) { note(`C(${t.size()},${e})`, 0); } }
				string run() { C c; return `${log} ${c.b} ${c.d} ${c.e} ${c.g} ${c.n.n}`; }
				run();
			)" }, "A.b;N;A.d;B.e;B.g;B(4,2,1);C(0,10); 2 5 10 1 1", "calls between plain defaults");
			agrees({ R"(
				class V { int x = 1; }
				class A { V a; int k = reflect::instances("V").size(); V b; int l = reflect::instances("V").size(); array<V> c; V d; int m = reflect::instances("V").size(); A(int z) {} A() {} }
				class B : A { V e; int n = reflect::instances("V").size(); B() : super(1) { n = n * 10 + reflect::instances("V").size(); } }
				string run() { B b; int all = reflect::instances("V").size(); A a; return `${b.k} ${b.l} ${b.m} ${b.n} ${all} ${a.k} ${a.m} ${reflect::instances("V").size()}`; }
				run();
			)" }, "1 2 3 44 4 5 7 7", "the live instances of a value class at each default");
		});

		test("a_default_that_throws_destroys_the_fields_before_it_and_no_object", [this]() {
			for (const char* constructor : { "", " A() { log += \"A();\"; }", " A() : k(2) {}" }) {
				agrees({ std::string(R"(
					string log = "";
					class D { string n = ""; D(string a) { n = a; } ~D() { log += "~" + n + ";"; } }
					int boom(int k) { if (k > 0) { throw "boom"; } return k; }
					class V { array<int> a; }
					class A { V v; D a = D("a"); array<int> xs; D b = D("b"); int k = 1; int t = boom(xs.size() + 1); D c = D("c"); V w; ~A() { log += "~A;"; })") + constructor + R"( }
					class B : A { array<int> ys; D e = D("e"); }
					string run() { try { A x; } catch (e) { log += `${e};`; } try { B y; } catch (e) { log += `${e};`; } return log; }
					run();
				)" }, "~b;~a;boom;~b;~a;boom;", std::string("a throw in the middle [") + constructor + "]");
			}
		});

		test("a_value_class_whose_construction_can_be_seen_runs_it", [this]() {
			agrees({ R"(
				string log = "";
				class Ctor { int x = 0; Ctor() { x = 4; log += "ctor;"; } }
				class Dtor { int x = 5; ~Dtor() { log += "dtor;"; } }
				class Copy { int x = 6; Copy() {} Copy(const Copy& o) { x = o.x + 1; log += "copy;"; } }
				class Holds { Dtor d; array<int> a; }
				class H { int a = 1; Ctor c; array<int> b; Dtor d; Copy e; Holds h; int z = 2; H(int k) { log += `H${k};`; } }
				string run() { { H h(3); H g = h; log += `${h.a}${h.c.x}${h.d.x}${h.e.x}${g.e.x}${h.h.a.size()}${h.z};`; } return log; }
				run();
			)" }, "ctor;H3;copy;1456702;dtor;dtor;dtor;dtor;", "a constructor, a destructor, a copy constructor");
			agrees({ "[[warn_mode]]; class P { int x = 1; private: P() {} } class H { P p; int n = 1; H() {} } string run() { try { H h; return `${h.n}`; } catch (e) { return to_string(e); } } run();" },
			       "Cannot access private constructor of class 'P'", "a private constructor");
			agrees({ "nocopy class P { int x = 3; array<int> a; } class H { P p; int n = 1; H() { p.a.push(4); } } string run() { H h; return `${h.p.x} ${h.p.a}`; } run();" }, "3 [4]", "a class that never copies");
		});

		test("a_subclass_stored_later_and_a_field_of_a_base_keep_their_classes", [this]() {
			agrees({ R"(
				class V { int x = 1; array<int> a; string who() { return "V"; } }
				class W : V { int y = 2; override string who() { return "W"; } }
				class A { V v; int n = 3; void put(V o) { v = o; } }
				class B : A { V w; array<V> all; B() { put(W()); w = v; all.push(w); } }
				string run() { B b; A a; W w; return `${b.v.who()} ${b.w.who()} ${b.all[0].who()} ${a.v.who()} ${reflect::type_of(b.v)} ${reflect::type_of(a.v)} ${w.x} ${w.y} ${w.a}`; }
				run();
			)" }, "W W W V W V 1 2 []", "a slot of the base class");
		});

		test("listed_and_delegating_constructors_take_the_defaults_that_are_left", [this]() {
			agrees({ R"(
				string log = "";
				int note(string s, int v) { log += s + ";"; return v; }
				class V { int x = 1; array<int> a; }
				class T {
					array<int> a; int b = 2; V c; int d = note("d", 4); V e; string f = "f";
					T(array<int> xs, V v) : a(xs), e(v) { log += `${b}${c.x}${d}${e.x}${f};`; }
					T(int n) : d(n) { log += `${a.size()}${b}${c.x}${d}${e.x};`; }
					T() : this(8) { a.push(d); }
				}
				string run() { V v; v.x = 6; T t([1, 2], v); T u(7); T w; v.x = 0; return `${log} ${t.a} ${u.a} ${w.a} ${t.e.x}`; }
				run();
			)" }, "d;2146f;02171;02181; [1, 2] [] [8] 6", "a list, a list of one, a delegation");
		});

		test("names_resolve_where_the_class_stands", [this]() {
			agrees({ R"(
				const int LIMIT = 3;
				class V { int x = 9; }
				namespace N {
					const int LIMIT = 4;
					class V { int x = 1; array<int> l; }
					class R { V v; N::V w; array<V> vs; map<string, V> m; int n = LIMIT; int k = ::LIMIT; R() {} }
					class Q { V v; int n = LIMIT; }
				}
				class S { V v; int n = LIMIT; int LIMIT2 = 5; int k = LIMIT2; }
				string run() { N::R r; r.v.l.push(4); r.vs.push(r.v); r.m["a"] = r.w; N::Q q; S s; return `${r.v.x} ${r.w.x} ${r.v.l} ${r.vs.size()} ${r.m.size()} ${r.n} ${r.k} ${q.v.x} ${q.n} ${s.v.x} ${s.n} ${s.k} ${reflect::type_of(r.v)} ${reflect::type_of(s.v)}`; }
				run();
			)" }, "1 1 [4] 1 1 4 3 1 4 9 3 5 N::V V", "a namespace's class and const beside the program's");
		});

		test("a_class_holds_its_own_kind_through_containers_and_handles", [this]() {
			agrees({ R"(
				class T { int v = 1; array<T> kids; map<string, T> named; shared_ptr<T> up; T(int k) { v = k; } T() {} }
				string run() { T t(5); t.kids.push(T(6)); t.kids[0].kids.push(T()); t.named["a"] = T(7); T u; return `${t.kids[0].v} ${t.kids[0].kids[0].v} ${t.named["a"].v} ${u.kids.size()} ${u.up == null}`; }
				run();
			)" }, "6 1 7 0 true", "through a container and a handle");
		});

		test("a_reload_between_two_constructions_changes_what_a_default_makes", [this]() {
			agrees({ "class V { int x = 1; } class H { int a = 1; V v; array<int> l; H() {} } class K { V v; array<int> l; } string show() { H h; K k; return `${h.a} ${h.v.x} ${h.l.size()} ${k.v.x}`; } show();",
			         "class V { int x = 2; int y = 3; } show();",
			         "string log = \"\"; class V { int x = 4; V() { log += \"V;\"; } } show() + log;",
			         "class V { int x = 5; array<int> a; } class H { int a = 7; V v; V w; array<int> l; H() { l.push(w.x); } } show();" },
			       "1 1 0 1|1 2 0 2|1 4 0 4V;V;|7 5 1 5", "the value class, then the class");
		});

		test("a_class_declared_again_inside_a_construction_is_what_its_later_defaults_make", [this]() {
			const auto redefined = [](which w) {
				using ns = std::chrono::nanoseconds;
				ns now = std::chrono::seconds(10);
				auto e = make_for(w);
				e->execution_budget(0);
				e->time().source([&now] { return now; }, [&now] { return ns(1700000000000000000LL) + now; }, [&now](ns d) { now += d; });
				e->execute("string log = \"\"; int slow(int v) { sleep(1); return v; } class V { int x = 1; } class H { V a; int k = slow(3); V b; array<int> l; int n = 6; H() { l.push(n); } }");
				script_run pending = e->start("H h; `${h.a.x} ${h.k} ${h.b.x} ${h.l} ${log}`;");
				pending.resume();
				e->execute("class V { int x = 1; V() { x = 2; log += \"V;\"; } }");
				while (!pending.done()) {
					if (pending.wake_at() > now) { now = pending.wake_at(); }
					pending.resume();
				}
				return pending.state() == script_run::status::completed ? pending.result().value().to_string() : std::string("not completed");
			};
			const std::string interp = redefined(which::interp);
			check_eq(std::string("1 3 2 [6] V;"), interp, "interpreter");
			check_eq(interp, redefined(which::vm), "vm");
			check_eq(interp, redefined(which::vm_reference), "vm-reference");
		});

		test("both_classes_declared_again_while_a_later_default_pauses_leave_the_construction_its_own_list", [this]() {
			const auto redefined = [](which w) {
				using ns = std::chrono::nanoseconds;
				ns now = std::chrono::seconds(10);
				auto e = make_for(w);
				e->execution_budget(0);
				e->time().source([&now] { return now; }, [&now] { return ns(1700000000000000000LL) + now; }, [&now](ns d) { now += d; });
				e->execute("int slow(int v) { sleep(1); return v; } class V { int x = 1; } class H { V a; int k = slow(3); V b; V c; V d; H() { k += 1; } }");
				script_run pending = e->start("H h; `${h.a.x} ${h.k} ${h.b.x} ${h.c.x} ${h.d.x}`;");
				pending.resume();
				e->execute("class V { int x = 1; V() { sleep(1); x = 2; } }");
				for (int pause = 0; !pending.done(); ++pause) {
					if (pending.wake_at() > now) { now = pending.wake_at(); }
					pending.resume();
					if (pause == 0) { e->execute("class H { V a; int k = 3; V b; V c; V d; H() { k += 2; } }"); }
				}
				return pending.state() == script_run::status::completed ? pending.result().value().to_string() : std::string("not completed");
			};
			const std::string interp = redefined(which::interp);
			check_eq(std::string("1 4 2 2 2"), interp, "interpreter");
			check_eq(interp, redefined(which::vm), "vm");
			check_eq(interp, redefined(which::vm_reference), "vm-reference");
		});

		test("a_class_declared_again_by_an_initializer_of_its_own_ends_the_construction_as_it_began", [this]() {
			const auto built = [](which w, const char* held) {
				auto e = make_for(w);
				bool armed = true;
				e->add_function("again", [&]() -> script_int {
					if (std::exchange(armed, false)) { e->execute("class K { int z = 4; V v; int b = 9; array<int> l; string s = \"t\"; int a = 8; }"); }
					return 10;
				});
				e->execute("class V { int x = 1; } class K { string s = \"s\"; int a = again(); int b = 7; array<int> l; V v; } class D : K { } class E : K { E() { l.push(b); } }");
				const std::string show = std::string("(function() -> string { ") + held + " k; k.v.x += 1; return `${k.s} ${k.a} ${k.b} ${k.l} ${k.v.x}`; })()";
				const std::string first = e->execute(show).to_string();
				return first + "|" + e->execute(show).to_string();
			};
			for (const auto& [held, expected] : {std::pair{"K", "s 10 7 [] 2|t 8 9 [] 2"}, std::pair{"D", "s 10 7 [] 2|t 8 9 [] 2"}, std::pair{"E", "s 10 7 [7] 2|t 8 9 [9] 2"}}) {
				check_eq(std::string(expected), built(which::interp, held), std::string(held) + ": interpreter");
				check_eq(std::string(expected), built(which::vm, held), std::string(held) + ": vm");
				check_eq(std::string(expected), built(which::vm_reference, held), std::string(held) + ": vm-reference");
			}
		});

		test("the_bodies_of_a_parallel_loop_make_defaults_of_their_own", [this]() {
			agrees({ R"(
				const float FAR = 1000.0;
				class V { float x = 1.0; string s = "v"; array<int> l; }
				class H { float d = FAR; V v; array<V> all; map<string, int> m; math::vec3 at; int n = 0; H(int k) { n = k; } H() {} }
				class K : H { V w; int z = n + 1; }
				string run() {
					array<int> out; out.resize(200);
					H kept(1);
					parallel_for (int i = 0; i < 200; ++i) {
						H h(i); H g; K k; V v;
						h.v.l.push(i); h.all.push(h.v); h.m["a"] = i; h.at.x = i; g.v.s += "!"; k.w.l.push(1);
						out[i] = h.all[0].l[0] + h.m["a"] + int(h.at.x) + g.v.l.size() + g.v.s.size() + k.w.l.size() + k.z + v.l.size() + int(h.d - 1000.0);
					}
					int sum = 0;
					for (int v : out) { sum += v; }
					return `${sum} ${kept.v.l.size()} ${kept.n}`;
				}
				run() + "|" + run();
			)" }, "60500 0 1|60500 0 1", "objects of a worker");
		});
	}
};
}

using native_default_tests = jai::foundry::tests::native_default_tests;
FOUNDRY_REGISTER(native_default_tests)
