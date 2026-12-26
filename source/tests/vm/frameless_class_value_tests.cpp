#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

// A constructor that gives its fields its parameters, class values among them, takes no frame where no code sees the copies: every program
// leaves what the interpreter's prologue and body leave, and the order its objects are made in
class frameless_class_value_tests : public suite {
public:
	frameless_class_value_tests() : suite("Frameless Class Values") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::vector<std::string>& steps, cell_counters* counters = nullptr, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (miss_every && engine::miss_injection_available()) { e->cells_miss_every(miss_every); }
		stdlib::register_all(*e);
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
		check_eq(expected, run(which::vm, steps, nullptr, 2), label + ": vm, every second construction in a frame");
		check_eq(expected, run(which::vm_reference, steps), label + ": vm-reference");
		return counted.frameless_constructions;
	}

	void forge_tests() override {
		test("a_list_a_body_and_both_spellings_of_the_field", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class L { V p; V q; int n = 1; L(const V& a, V b, int k) : p(a), q(b), n(k) {} }
				class B { V p; V q; int n = 1; B(const V& a, V b) { p = a; this.q = b; n = 4; } }
				class M { V p; V q; M(V& a) : p(a), q(a) {} }
				string run() { V a(1.0, 2.0); V b(3.0, 4.0); string r = ""; for (int i = 0; i < 5; ++i) { a.x = i; L l(a, b, i); B k(a, b); M m(b); l.p.y = 9.0; k.q.x += 1.0; m.p.x = 7.0;
				r = `${l.p.x} ${l.p.y} ${l.q.x} ${l.n} | ${k.p.x} ${k.p.y} ${k.q.x} ${k.n} | ${m.p.x} ${m.q.x} | ${a.x} ${a.y} ${b.x} ${b.y}`; } return r; }
				run();
			)JAI" },
			       "4.0 9.0 3.0 4 | 4.0 2.0 4.0 4 | 7.0 3.0 | 4.0 2.0 3.0 4.0", "a list, a body and both spellings of the field");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("an_element_a_map_entry_a_field_a_call_result_and_a_temporary_as_argument", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class L { V p; V q; L(const V& a, const V& b) : p(a), q(b) {} }
				class H { V v; }
				V make(float k) { return V(k, k); }
				string run() { array<V> xs; map<string, V> m; H h; h.v.x = 5.0; string r = ""; for (int i = 0; i < 4; ++i) { xs.push(V(i, 1.0)); m["k"] = V(i, 2.0);
				L a(xs[i], m["k"]); L b(h.v, make(i + 10.0)); L c(V(8.0, i), xs[0]); a.p.x += 100.0; a.q.x += 200.0; b.p.x += 300.0; c.q.x = -1.0;
				r = `${a.p.x} ${a.q.x} ${b.p.x} ${b.q.x} ${c.p.x} ${c.p.y} ${c.q.x} | ${xs[i].x} ${m["k"].x} ${h.v.x} ${xs[0].x}`; } return r; }
				run();
			)JAI" },
			       "103.0 203.0 305.0 13.0 8.0 3.0 -1.0 | 3.0 3.0 5.0 0.0", "an element, a map entry, a field, a call result and a temporary as argument");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("the_later_of_two_stores_into_one_field", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class A { V p; A(V a, V b) : p(a) { p = b; } } class C { V p; C(V a, V b) { p = a; p = b; p = a; } }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { V a(i, 0.0); V b(i + 10.0, 0.0); A s(a, b); C t(a, b); r = `${s.p.x} ${t.p.x} ${a.x} ${b.x}`; } return r; }
				run();
			)JAI" },
			       "13.0 3.0 3.0 13.0", "the later of two stores into one field");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("a_list_written_in_another_order_than_the_fields", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class A { V p; int n = 3; array<int> xs; V q; A(V a, V b) : q(a), p(b) {} }
				[[warn_mode]]; string run() { string r = ""; for (int i = 0; i < 4; ++i) { V a(i, 0.0); V b(i + 10.0, 0.0); A s(a, b); s.xs.push(i); r = `${s.p.x} ${s.q.x} ${s.n} ${s.xs}`; } return r; }
				run();
			)JAI" },
			       "13.0 3.0 3 [3]", "a list written in another order than the fields");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("a_subclass_keeps_its_class", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class W : V { int z = 7; W() {} } class A { V p; V q; A(const V& a, V b) : p(a) { q = b; } }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { W w; w.x = i; V v; A a(w, w); A b(v, w); A c(w, v); r = `${reflect::type_name(a.p)} ${reflect::type_name(a.q)} ${reflect::type_name(b.p)} ${reflect::type_name(b.q)} ${reflect::type_name(c.p)} ${reflect::type_name(c.q)} ${a.p.x}`; } return r; }
				run();
			)JAI" },
			       "W W V W W V 3.0", "a subclass keeps its class");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("a_copy_constructor_an_operator_a_destructor_and_a_member_with_one_run_as_written", [this]() {
			agrees({ R"JAI(
				string log = "";
				class C { int x = 1; C() {} C(const C& o) { x = o.x + 1; log += "c"; } }
				class E { int x = 1; E& operator=(const E& o) { x = o.x + 10; log += "="; return this; } }
				class D { int x = 1; ~D() { log += "~"; } }
				class ME { E e; int n = 2; }
				class A1 { C p; C q; A1(const C& a) : p(a) { q = a; } } class A2 { E p; E q; A2(const E& a) : p(a) { q = a; } } class A3 { D p; D q; A3(const D& a) : p(a) { q = a; } } class A4 { ME p; ME q; A4(const ME& a) : p(a) { q = a; } }
				string run() { string r = ""; for (int i = 0; i < 3; ++i) { log = ""; C c; A1 a(c); log += "|"; E e; A2 b(e); log += "|"; { D d; A3 f(d); } log += "|"; ME m; A4 g(m); r = `${log} ${a.p.x} ${a.q.x} ${b.p.x} ${b.q.x} ${g.p.e.x} ${g.q.e.x} ${g.q.n}`; } return r; }
				run();
			)JAI" },
			       "c|=|~~~|= 2 1 1 11 1 11 2", "a copy constructor, an operator=, a destructor and a member with one run as written");
		});

		test("a_class_that_refuses_a_copy_raises_its_text", [this]() {
			agrees({ R"JAI(
				nocopy class P { int x = 3; } class H { P p; int n = 1; } class A { H h; A() {} void put(H& o) {} } class B { H h; int k = 0; B(H& o) : h(o) {} }
				string run() { [[warn_mode]]; string r = ""; for (int i = 0; i < 3; ++i) { H h; try { B b(h); r = "made"; } catch (e) { r = to_string(e); } } return r; }
				run();
			)JAI" },
			       "Cannot copy an instance of nocopy class 'P': hold it by reference (auto&/var&) or share it (shared_ptr)", "a class that refuses a copy raises its text");
		});

		test("a_field_of_the_object_itself_given_to_its_own_constructor", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class A { V p; V q; A(const V& a, const V& b) : p(a), q(b) {} }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { A a(V(1.0, i), V(2.0, i)); a = A(a.q, a.p); A b(a.p, a.p); b.p.x = 50.0; r = `${a.p.x} ${a.q.x} ${b.p.x} ${b.q.x} ${a.p.y}`; } return r; }
				run();
			)JAI" },
			       "2.0 1.0 50.0 2.0 3.0", "a field of the object itself given to its own constructor");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("the_objects_are_made_in_the_order_the_fields_are_declared", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { int x = 0; V() {} V(int a) { x = a; } } class A { V p; V d; V q; A(const V& a, V b) : p(a), q(b) {} } class B { V d; V p; B(V a) { p = a; } } class C { V p; V q; C(V a, V b) : p(b), q(a) {} }
				string live() { string r = ""; for (auto& v : reflect::instances("V")) { if (v.x > 2) { r += `${v.x} `; } } return r; }
				string run() { string r = ""; for (int i = 0; i < 3; ++i) { r = ""; V a(1); V b(2); { A s(a, b); s.p.x = 11; s.d.x = 12; s.q.x = 13; r += live() + "| "; } { B t(V(3)); t.d.x = 21; r += live() + "| "; } { C u(V(4), V(5)); r += live() + "| "; } { A w(V(6), V(7)); w.d.x = 31; r += live() + "| "; } { A w(a, V(8)); w.d.x = 41; r += live() + "| "; } { A w(V(9), a); w.d.x = 51; r += live(); } } return r; }
				run();
			)JAI" },
			       "11 12 13 | 21 3 | 5 4 | 6 31 7 | 41 8 | 9 51 ", "the objects are made in the order the fields are declared");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("classes_of_a_namespace_beside_the_program_s", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { int x = 9; } namespace N { class V { int x = 1; V() {} V(int k) { x = k; } } class A { V p; N::V o; A(const V& a, N::V b) : p(a) { o = b; } } } class S { V p; S(V a) : p(a) {} }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { N::V v(i); V g; g.x = i + 20; N::A a(v, v); S s(g); a.o.x += 5; r = `${a.p.x} ${a.o.x} ${s.p.x} ${reflect::type_name(a.p)} ${reflect::type_name(s.p)}`; } return r; }
				run();
			)JAI" },
			       "3 8 23 N::V V", "classes of a namespace beside the program's");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("fields_with_containers_texts_and_handles_in_the_class_value", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class T { int id = 0; } class V { string s = "s"; array<int> xs; map<string, int> m; shared_ptr<T> h; var any; } class A { V p; V q; string t = "t"; A(const V& a, V b) : p(a) { q = b; } }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { V v; v.xs.push(i); v.m["k"] = i; v.h = make_shared<T>(); v.any = [1, 2]; A a(v, v); a.p.xs.push(9); a.q.m["z"] = 1; a.p.h.id = 5; a.p.any.push(3); a.q.s += "!";
				r = `${v.xs} ${a.p.xs} ${a.q.xs} ${v.m} ${a.q.m} ${v.h.id} ${a.q.h.id} ${v.any} ${a.p.any} ${v.s} ${a.q.s} ${a.t}`; } return r; }
				run();
			)JAI" },
			       "[3] [3, 9] [3] {\"k\": 3} {\"k\": 3, \"z\": 1} 5 5 [1, 2] [1, 2, 3] s s! t", "fields with containers, texts and handles in the class value");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("a_default_with_a_var_or_an_empty_array_takes_a_destructors_object_later", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				string log = "";
				class Loud { int n = 0; Loud() {} Loud(int k) { n = k; } ~Loud() { log += `~${n};`; } }
				class V { float x = 1.0; var any = 1; }
				class U { float x = 1.0; array<Loud> ls; Loud own; }
				class H { V v; U u; int last = 3; }
				class A { V p; V q; A(const V& a, V b) : p(a) { q = b; } }
				string run() { log = ""; for (int i = 1; i < 4; ++i) { H h; h.v.any = Loud(i); h.u.ls.push(Loud(i * 10)); log += `${h.last}.`; } return log; }
				string held() { V v; float t = 0.0; for (int i = 1; i < 4; ++i) { v.any = i; A a(v, v); a.q.any = `s${i}`; t += a.p.x; log = `${a.p.any} ${a.q.any} ${v.any} ${t}`; } return log; }
				run() + " " + held();
			)JAI" },
			       "~10;3.~0;~10;~1;~20;3.~0;~20;~2;~30;3.~0;~30;~3; 3 s3 3 3.0", "a var and an empty array in a default");
		});

		test("a_default_that_runs_code_beside_a_listed_field", [this]() {
			agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				string log = ""; V note(float k) { log += "n"; return V(k, k); } class A { V p = note(1.0); V q = note(2.0); A(const V& a) : p(a) {} } class B { V p = note(3.0); B(const V& a) : p(a) {} } class C { V p = note(4.0); C(const V& a) { p = a; } }
				string run() { string r = ""; for (int i = 0; i < 3; ++i) { log = ""; V v(i, 0.0); A a(v); log += "|"; B b(v); log += "|"; C c(v); r = `${log} ${a.p.x} ${a.q.x} ${b.p.x} ${c.p.x}`; } return r; }
				run();
			)JAI" },
			       "n||n 2.0 2.0 2.0 2.0", "a default that runs code beside a listed field");
		});

		test("handles_and_vars_given_to_a_class_parameter", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class A { V p; V q; A(const V& a, V b) : p(a), q(b) {} }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { shared_ptr<V> h = make_shared<V>(i, 1.0); var u = V(i + 10.0, 2.0); A a(h, u); A b(u, h); a.p.x += 100.0; b.p.x += 200.0; r = `${h.x} ${u.x} ${a.p.x} ${a.q.x} ${b.p.x} ${b.q.x}`; } return r; }
				run();
			)JAI" },
			       "3.0 13.0 103.0 13.0 213.0 3.0", "handles and vars given to a class parameter");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("a_parallel_body", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } }
				class A { V p; V q; int n = 0; A(const V& a, V b, int k) : p(a), n(k) { q = b; } }
				string run() { V seen(1.0, 2.0); array<float> out; out.resize(100); parallel_for (int i = 0; i < 100; ++i) { V own(i, 0.0); A a(seen, own, i); a.p.x += i; A b(own, seen, 1); out[i] = a.p.x + a.q.x + b.p.x + b.q.y + a.n; } float s = 0.0; for (float f : out) { s += f; } return `${s} ${seen.x} ${seen.y}`; }
				run();
			)JAI" },
			       "20100.0 1.0 2.0", "a parallel body");
			check_true(frameless > 0, "a construction without a frame");
		});

		test("an_object_a_container_gave_up_counts_as_made_where_its_field_is", [this]() {
			const unsigned long long frameless = agrees({ R"JAI(
				class V { int x = 0; V() {} V(int a) { x = a; } } class W { V v; W() {} W(int a) { v.x = a; } }
				class A { V p; V q; A(const V& a, V b) : p(a), q(b) {} } class B { V p; B(const V& a) : p(a) {} } class C { V p; C(V a) : p(a) {} } class D { V p; D(V a) { p = a; } } class E { W p; E(W a) : p(a) {} }
				string live() { string r = ""; for (auto& v : reflect::instances("V")) { r += `${v.x} `; } return r; }
				string run() { string r = ""; for (int i = 0; i < 3; ++i) { array<var> xs = [V(20), V(21), V(22), V(23), V(24), V(25)]; shared_ptr<V> late = make_shared<V>(3); r = "";
					{ C c(xs.pop()); r += live(); } { B c(xs.pop()); r += "| " + live(); } { D c(xs.pop()); r += "| " + live(); } { A c(V(7), xs.pop()); r += "| " + live(); } { A c(xs.pop(), V(8)); r += "| " + live(); }
					array<var> ws = [W(30), W(31)]; shared_ptr<V> later = make_shared<V>(4); { E e(ws.pop()); r += "| " + live(); } } return r; }
				run();
			)JAI" },
			       "20 21 22 23 24 3 25 | 20 21 22 23 3 24 | 20 21 22 3 23 | 20 21 3 7 22 | 20 3 21 8 | 20 3 30 4 31 ", "popped objects");
			check_true(frameless > 0, "constructions without a frame");
		});

		test("a_class_that_gains_an_operator_a_constructor_or_a_field_between_two_constructions", [this]() {
			const std::string use = "string show() { string r = \"\"; for (int i = 0; i < 3; ++i) { V v; v.x = i; A a(v, v); r = `${a.p.x} ${a.q.x}`; } return r + log; } show();";
			agrees({ "string log = \"\"; class V { int x = 1; } class A { V p; V q; A(const V& a, V b) : p(a) { q = b; } } " + use,
			         "class V { int x = 1; V& operator=(const V& o) { x = o.x + 10; return this; } } show();",
			         "class V { int x = 1; V() {} V(const V& o) { x = o.x + 100; } } show();",
			         "class V { int x = 1; int y = 5; } show();",
			         "class A { V p; V q; int n = 3; A(const V& a, V b) : q(b), n(8) { p = a; q.y = n; } } A z(V(), V()); show() + `${z.q.y}`;" },
			       "2 2|2 12|102 102|2 2|2 28", "a reload");
		});

		test("a_memory_cap_met_in_the_middle_leaves_the_error_and_a_working_engine", [this]() {
			for (which w : { which::interp, which::vm }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
				stdlib::register_all(*e);
				e->execute("class V { array<int> xs; } class A { V p; V q; A(const V& a, V b) : p(a), q(b) {} } int run(int n) { V v; for (int i = 0; i < n; ++i) { v.xs.push(i); } array<A> kept; for (int i = 0; i < 100; ++i) { kept.push(A(v, v)); } return kept.size(); } run(3);");
				e->memory_cap(8 * 1024 * 1024);
				std::string raised;
				try { e->execute("run(100000);"); } catch (const std::exception& ex) { raised = ex.what(); }
				check_true(!raised.empty(), "the cap raises");
				e->memory_cap(0);
				check_eq(std::string("100"), e->execute("run(3);").to_string(), "and the engine goes on");
			}
		});
	}
};
}

using frameless_class_value_tests = jai::foundry::tests::frameless_class_value_tests;
FOUNDRY_REGISTER(frameless_class_value_tests)
