#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <functional>
#include <string>
#include <vector>

using namespace jai::foundry;

namespace jai::foundry::tests {

// An operator on a handle is the held object's (docs/site/reference/rules.html "Operators on script classes",
// docs/site/guide/03-value-semantics.html "Operators on a handle"): a op= b through the class's binary operator assigns the
// result into the held object in every position, a handle result re-points the handle, and every expected text is the site's
// rule, never a backend's output.
class handle_operator_tests : public suite {
public:
	handle_operator_tests() : suite("Handle Operators") {}

	struct run_config {
		bool vm = false;
		bool proofs = true;
		uint32_t miss = 0;
		const char* label = "";
		bool reference = false;
	};

	static std::vector<run_config> configs() {
		std::vector<run_config> out = {
			{false, true, 0, "interp"},
			{false, false, 0, "interp proofs off"},
			{true, true, 0, "vm"},
			{true, false, 0, "vm proofs off"},
			{true, true, 0, "vm-reference", true},
		};
		if (engine::miss_injection_available()) {
			out.push_back({true, true, 1, "vm miss 1"});
			out.push_back({true, true, 3, "vm miss 3"});
		}
		return out;
	}

	static constexpr const char* k_prelude = R"jai(
		string LOG = "";
		class C {
			int n = 0;
			C(int a) { n = a; }
			C operator+(int o) { LOG += "+;"; return C(n + o); }
			C operator-(int o) { LOG += "-;"; return C(n - o); }
			C operator*(int o) { LOG += "*;"; return C(n * o); }
			C operator/(int o) { LOG += "/;"; return C(n / o); }
			C operator%(int o) { LOG += "%;"; return C(n % o); }
			C operator&(int o) { LOG += "&;"; return C(n & o); }
			C operator|(int o) { LOG += "|;"; return C(n | o); }
			C operator^(int o) { LOG += "^;"; return C(n ^ o); }
			C operator<<(int o) { LOG += "<<;"; return C(n << o); }
			C operator>>(int o) { LOG += ">>;"; return C(n >> o); }
		}
		class D : C { int extra = 7; D(int a) : C(a) {} int twice() { return extra * 2; } }
		class E : C { int other = 3; E(int a) : C(a) {} }
		class F : D { int more = 1; F(int a) : D(a) {} }
		var LAST = null;
		class R { int n = 0; R(int a) { n = a; } shared_ptr<R> operator+(int o) { LOG += "+h;"; LAST = new R(n + o); return LAST; } }
		class P { int n = 0; P(int a) { n = a; } P operator+(int o) { LOG += "+;"; return P(n + o); } void operator+=(int o) { LOG += "+=;"; n += o; } }
		class A { int n = 0; A(int a) { n = a; } A operator+(int o) { LOG += "+;"; return A(n + o); } void operator=(const A& o) { LOG += "=;"; n = o.n; } }
		class I { int n = 0; I(int a) { n = a; } int operator+(int o) { return n + o; } }
		class J { int n = 0; J(int a) { n = a; } int operator+(int o) { return n + o; } void operator=(int v) { n = v * 10; } }
		class T { int n = 0; T(int a) { n = a; } T operator+(int o) { LOG += "+;"; throw "boom"; } }
		class U { int n = 0; U(int a) { n = a; } U operator+(int o) { LOG += "+;"; return U(n + o); } void operator=(const U& o) { LOG += "=;"; throw "assign"; } }
		class H { shared_ptr<C> c = new C(5); var vc = new C(5); static shared_ptr<C> sc = new C(5); shared_ptr<P> p = new P(5); }
		namespace ns { shared_ptr<C> c = new C(5); }
	)jai";

	static constexpr const char* k_ordering = R"jai(
		class Q { int n = 0; Q(int a) { n = a; } int operator<=>(Q o) { LOG += "<=>;"; return n - o.n; } }
		class DQ : Q { DQ(int a) : Q(a) {} }
		class L { int n = 0; L(int a) { n = a; } bool operator<(L o) { LOG += "<;"; return n < o.n; } }
		class QH { int n = 0; QH(int a) { n = a; } int operator<=>(const shared_ptr<QH>& o) { LOG += "<=>h;"; return n - o.n; } }
		class N { int n = 0; N(int a) { n = a; } }
		class TQ { int n = 0; TQ(int a) { n = a; } int operator<=>(TQ o) { LOG += "<=>;"; throw "cmp"; } }
	)jai";

	static constexpr const char* k_equality = R"jai(
		class V { int n = 0; V(int a) { n = a; } bool operator==(V o) { LOG += "==;"; return n == o.n; } }
		class DV : V { DV(int a) : V(a) {} }
		class VH { int n = 0; VH(int a) { n = a; } bool operator==(const shared_ptr<VH>& o) { LOG += "==h;"; return n == o.n; } }
		class W { int n = 0; W(int a) { n = a; } bool operator!=(W o) { LOG += "!=;"; return n != o.n; } }
		class TV { int n = 0; TV(int a) { n = a; } bool operator==(TV o) { LOG += "==;"; throw "eq"; } }
	)jai";

	static std::string render(const script_value& v) {
		if (v.is_string()) { return v.as_string(); }
		if (v.is_null()) { return "<null>"; }
		return "<" + v.to_string() + ">";
	}

	void expect(const std::string& label, const std::string& src, const std::string& expected) {
		for (const auto& c : configs()) {
			auto e = make_default_engine();
			e->set_backend(c.vm ? backend_type::vm : backend_type::interpreter);
			stdlib::register_all(*e);
			if (!c.proofs) { e->type_proofs(false); }
			if (c.miss) { e->cells_miss_every(c.miss); }
			if (c.reference) { e->vm_reference_mode(true); }
			std::string got;
			try { got = render(e->execute(std::string(k_prelude) + src)); }
			catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
			check_eq(expected, got, label + " [" + c.label + "]");
		}
	}

	// `target += 3` in a function after `setup`, with a second handle to the object taken first: the target's n, the kept
	// handle's n, whether the two still name one object, and the operators that ran
	static std::string compound_in(const std::string& setup, const std::string& target, const std::string& statement = "") {
		return "function f() -> string { " + setup + " var keep = " + target + "; " + (statement.empty() ? target + " += 3;" : statement) +
			" return `${" + target + ".n} ${keep.n} ${same_object(" + target + ", keep)} [${LOG}]`; } f();";
	}

	void forge_tests() override {
		test("a_compound_through_the_class_operator_assigns_into_the_held_object", [this]() {
			const std::string held = "8 8 true [+;]";
			expect("a typed local", compound_in("shared_ptr<C> p = new C(5);", "p"), held);
			expect("a var local", compound_in("var p = new C(5);", "p"), held);
			expect("an auto local", compound_in("auto p = new C(5);", "p"), held);
			expect("a field", compound_in("H h;", "h.c"), held);
			expect("a var field", compound_in("H h;", "h.vc"), held);
			expect("a static", compound_in("", "H::sc"), held);
			expect("a namespace variable", compound_in("", "ns::c"), held);
			expect("a typed element", compound_in("array<shared_ptr<C>> a = [new C(5)];", "a[0]"), held);
			expect("a var element", compound_in("var a = [new C(5)];", "a[0]"), held);
			expect("a typed map value", compound_in(R"(map<string, shared_ptr<C>> m = {"k": new C(5)};)", R"(m["k"])"), held);
			expect("a var map value", compound_in(R"(var m = {"k": new C(5)};)", R"(m["k"])"), held);
			expect("a nested element", compound_in("array<array<shared_ptr<C>>> aa = [[new C(5)]];", "aa[0][0]"), held);
			expect("a field of an element", compound_in("array<H> hs = [H()];", "hs[0].c"), held);
			expect("a field through a handle", compound_in("shared_ptr<H> hp = new H();", "hp.c"), held);
			expect("a typed reference", compound_in("shared_ptr<C> p = new C(5); shared_ptr<C>& r = p;", "r"), held);
			expect("auto& to a local", compound_in("shared_ptr<C> p = new C(5); auto& r = p;", "r"), held);
			expect("auto& to a typed element", compound_in("array<shared_ptr<C>> a = [new C(5)]; auto& e = a[0];", "e"), held);
			expect("auto& to a var element", compound_in("var a = [new C(5)]; auto& e = a[0];", "e"), held);
			expect("var& to a typed element", compound_in("array<shared_ptr<C>> a = [new C(5)]; var& e = a[0];", "e"), held);
			expect("auto& to a field", compound_in("H h; auto& e = h.c;", "e"), held);
			expect("auto& to a var field", compound_in("H h; auto& e = h.vc;", "e"), held);
			expect("auto& to a map value", compound_in(R"(map<string, shared_ptr<C>> m = {"k": new C(5)}; auto& e = m["k"];)", "e"), held);
		});

		test("a_compound_assigns_into_the_held_object_through_every_way_to_name_it", [this]() {
			const std::string held = "8 8 true [+;]";
			expect("a parameter", R"(
				function g(shared_ptr<C> p) -> string { var keep = p; p += 3; return `${p.n} ${keep.n} ${same_object(p, keep)} [${LOG}]`; }
				g(new C(5));
			)", held);
			expect("a typed reference parameter", R"(
				function g(shared_ptr<C>& p) { p += 3; }
				function f() -> string { shared_ptr<C> p = new C(5); var keep = p; g(p); return `${p.n} ${keep.n} ${same_object(p, keep)} [${LOG}]`; }
				f();
			)", held);
			expect("an auto& parameter over an element", R"(
				function g(auto& p) { p += 3; }
				function f() -> string { array<shared_ptr<C>> a = [new C(5)]; var keep = a[0]; g(a[0]); return `${a[0].n} ${keep.n} ${same_object(a[0], keep)} [${LOG}]`; }
				f();
			)", held);
			expect("a program-scope variable", R"(
				shared_ptr<C> gp = new C(5); var gkeep = gp;
				gp += 3;
				`${gp.n} ${gkeep.n} ${same_object(gp, gkeep)} [${LOG}]`;
			)", held);
			expect("a program-scope variable from a function", R"(
				shared_ptr<C> gp = new C(5); var gkeep = gp;
				function f() { gp += 1; ::gp += 2; }
				f();
				`${gp.n} ${gkeep.n} ${same_object(gp, gkeep)} [${LOG}]`;
			)", "8 8 true [+;+;]");
			expect("a bare field and this.field in a method", R"(
				class M { shared_ptr<C> c = new C(5); string go() { var keep = c; c += 1; this.c += 2; return `${c.n} ${keep.n} ${same_object(c, keep)} [${LOG}]`; } }
				M m; m.go();
			)", "8 8 true [+;+;]");
			expect("a bare static in a method", R"(
				class M { static shared_ptr<C> sc = new C(5); static string go() { var keep = sc; sc += 3; return `${sc.n} ${keep.n} ${same_object(sc, keep)} [${LOG}]`; } }
				M::go();
			)", held);
			expect("a bare namespace variable in its namespace", R"(
				namespace n2 { shared_ptr<C> c = new C(5); function go() -> string { var keep = c; c += 3; return `${c.n} ${keep.n} ${same_object(c, keep)} [${LOG}]`; } }
				n2::go();
			)", held);
			expect("a range-for reference", compound_in("array<shared_ptr<C>> a = [new C(5)];", "a[0]", "for (auto& e : a) { e += 3; }"), held);
			expect("a typed range-for reference", compound_in("array<shared_ptr<C>> a = [new C(5)];", "a[0]", "for (shared_ptr<C>& e : a) { e += 3; }"), held);
			expect("a range-for copy of the handle", compound_in("array<shared_ptr<C>> a = [new C(5)];", "a[0]", "for (auto e : a) { e += 3; }"), held);
			expect("a range-for reference over a var array", compound_in("var a = [new C(5)];", "a[0]", "for (auto& e : a) { e += 3; }"), held);
			expect("a lambda's reference capture", compound_in("shared_ptr<C> p = new C(5);", "p", "var g = [&p]() { p += 3; }; g();"), held);
			expect("a lambda's copied handle", compound_in("shared_ptr<C> p = new C(5);", "p", "var g = [p]() { p += 3; }; g();"), held);
			expect("in a loop", compound_in("shared_ptr<C> p = new C(5);", "p", "for (int i = 0; i < 3; ++i) { p += 1; }"), "8 8 true [+;+;+;]");
			expect("a loop over elements", R"(
				function f() -> string {
					array<shared_ptr<C>> a = [new C(5), new C(6)]; var k0 = a[0]; var k1 = a[1];
					for (int i = 0; i < 2; ++i) { a[i] += 1; }
					return `${k0.n} ${k1.n} ${same_object(a[0], k0)} ${same_object(a[1], k1)}`;
				}
				f();
			)", "6 7 true true");
			expect("a coroutine's local", R"(
				coroutine co() { shared_ptr<C> p = new C(5); var keep = p; p += 3; yield keep.n; p += 1; yield keep.n; }
				string seen = "";
				for (auto v : co()) { seen += to_string(v) + " "; }
				seen;
			)", "8 9 ");
		});

		test("every_binary_operator_forwards_its_compound", [this]() {
			expect("a typed local", compound_in("shared_ptr<C> p = new C(5);", "p", "p -= 3; p *= 4; p /= 2; p %= 3; p &= 7; p |= 8; p ^= 1; p <<= 2; p >>= 1;"),
				"16 16 true [-;*;/;%;&;|;^;<<;>>;]");
			expect("a typed element", compound_in("array<shared_ptr<C>> a = [new C(5)];", "a[0]", "a[0] -= 3; a[0] *= 4; a[0] /= 2; a[0] %= 3; a[0] &= 7; a[0] |= 8; a[0] ^= 1; a[0] <<= 2; a[0] >>= 1;"),
				"16 16 true [-;*;/;%;&;|;^;<<;>>;]");
			expect("a field", compound_in("H h;", "h.c", "h.c -= 3; h.c *= 4; h.c /= 2; h.c %= 3; h.c &= 7; h.c |= 8; h.c ^= 1; h.c <<= 2; h.c >>= 1;"),
				"16 16 true [-;*;/;%;&;|;^;<<;>>;]");
		});

		test("the_held_object_takes_the_result_by_its_class_assignment", [this]() {
			expect("a declared operator=", R"(
				function f() -> string {
					shared_ptr<A> p = new A(5); var keep = p; p += 3;
					array<shared_ptr<A>> a = [new A(1)]; a[0] += 3;
					var v = [new A(1)]; v[0] += 3;
					return `${p.n} ${keep.n} ${same_object(p, keep)} ${a[0].n} ${v[0].n} [${LOG}]`;
				}
				f();
			)", "8 8 true 4 4 [+;=;+;=;+;=;]");
		});

		// A shared object keeps its class: a value of a base (or a sibling) class that the object would take by the copy assignment
		// raises the reference's text, the object stays what it is and every handle still reaches its members; a subclass value and a
		// class operator= that takes the value assign as through a reference, and a by-value slot keeps becoming the base class
		test("a_base_class_value_stored_into_a_shared_subclass_object_raises", [this]() {
			const auto after = [](const std::string& setup, const std::string& store) {
				return "function f() -> string { shared_ptr<D> q = new D(5); shared_ptr<C> p = q; " + setup + " string seen = \"stored\";"
					" try { " + store + " } catch (e) { seen = e; }"
					" return `${seen} | ${same_object(p, q)} ${q.n} ${reflect::type_of(q)} ${q.extra} ${q.twice()} [${LOG}]`; } f();";
			};
			const std::string refused = "Cannot assign 'C' to element of type 'D' | true 5 D 7 14";
			const std::string compound = refused + " [+;]";
			expect("the compound on a typed local", after("", "p += 3;"), compound);
			expect("the compound on a var local", after("var v = p;", "v += 3;"), compound);
			expect("the compound on a field", after("H h; h.c = p;", "h.c += 3;"), compound);
			expect("the compound on a var field", after("H h; h.vc = p;", "h.vc += 3;"), compound);
			expect("the compound on a static", after("H::sc = p;", "H::sc += 3;"), compound);
			expect("the compound on a typed element", after("array<shared_ptr<C>> a = [p];", "a[0] += 3;"), compound);
			expect("the compound on a var element", after("var a = [p];", "a[0] += 3;"), compound);
			expect("the compound on a typed map value", after(R"(map<string, shared_ptr<C>> m = {"k": p};)", R"(m["k"] += 3;)"), compound);
			expect("the compound on a var map value", after(R"(var m = {"k": p};)", R"(m["k"] += 3;)"), compound);
			expect("the compound through a typed reference", after("shared_ptr<C>& r = p;", "r += 3;"), compound);
			expect("the compound through auto& to an element", after("array<shared_ptr<C>> a = [p]; auto& e = a[0];", "e += 3;"), compound);
			expect("the compound through a reference to the object", after("C& r = q;", "r += 3;"), compound);
			expect("the store into a var holding the handle", after("var v = p;", "v = C(9);"), refused + " []");
			expect("the store into a var element", after("var a = [p];", "a[0] = C(9);"), refused + " []");
			expect("the store into a var map value", after(R"(var m = {"k": p};)", R"(m["k"] = C(9);)"), refused + " []");
			expect("the store into a var field", after("H h; h.vc = p;", "h.vc = C(9);"), refused + " []");
			expect("the store through a reference to a var element", after("var a = [p]; auto& e = a[0];", "e = C(9);"), refused + " []");
			expect("the store through a reference to the object", after("C& r = q;", "r = C(9);"), refused + " []");
			expect("a sibling class", after("var v = p;", "v = E(9);"), "Cannot assign 'E' to element of type 'D' | true 5 D 7 14 []");
			expect("a sibling class through a reference", after("C& r = q;", "r = E(9);"), "Cannot assign 'E' to element of type 'D' | true 5 D 7 14 []");
			expect("a subclass of the object's class", R"(
				function f() -> string {
					shared_ptr<D> q = new D(5); shared_ptr<C> p = q; var v = p; v = F(9);
					shared_ptr<D> s = new D(5); D& r = s; r = F(4);
					return `${q.n} ${reflect::type_of(q)} ${q.extra} | ${s.n} ${reflect::type_of(s)}`;
				}
				f();
			)", "9 F 7 | 4 F");
			expect("a class operator= that takes the value", R"(
				class CA { int n = 0; CA(int a) { n = a; } CA operator+(int o) { LOG += "+;"; return CA(n + o); } void operator=(const CA& o) { LOG += "=;"; n = o.n * 10; } }
				class DA : CA { int extra = 7; DA(int a) : CA(a) {} }
				function f() -> string {
					shared_ptr<DA> q = new DA(5); shared_ptr<CA> p = q; p += 3; var v = p; string first = `${q.n}`; v = CA(9);
					return `${first} ${q.n} ${reflect::type_of(q)} ${q.extra} [${LOG}]`;
				}
				f();
			)", "80 90 DA 7 [+;=;=;]");
			expect("a by-value slot of the base class", R"(
				function f() -> string { C byValue = D(5); byValue += 3; C other = D(5); other = C(9); return `${byValue.n} ${reflect::type_of(byValue)} ${other.n} ${reflect::type_of(other)}`; }
				f();
			)", "8 C 9 C");
		});

		// An operator that re-points the slot while it runs: the slot is read again for the store, so the object it holds then takes
		// the result, as C++17 orders *a = *a + 3 (the right operand first)
		test("an_operator_that_re_points_the_slot_leaves_its_new_object_the_result", [this]() {
			expect("a var element", R"(
				class M2 { int n = 0; M2(int a) { n = a; } M2 operator+(int o) { LOG += "+;"; A2[0] = new M2(100); return M2(n + o); } }
				var A2 = [new M2(5)];
				function f() -> string { var keep = A2[0]; A2[0] += 3; return `${A2[0].n} ${keep.n} ${same_object(A2[0], keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("a typed element", R"(
				class M3 { int n = 0; M3(int a) { n = a; } M3 operator+(int o) { LOG += "+;"; T3[0] = new M3(100); return M3(n + o); } }
				array<shared_ptr<M3>> T3 = [new M3(5)];
				function f() -> string { var keep = T3[0]; T3[0] += 3; return `${T3[0].n} ${keep.n} ${same_object(T3[0], keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("a named handle", R"(
				class M4 { int n = 0; M4(int a) { n = a; } M4 operator+(int o) { LOG += "+;"; G4 = new M4(100); return M4(n + o); } }
				shared_ptr<M4> G4 = new M4(5);
				function f() -> string { var keep = G4; G4 += 3; return `${G4.n} ${keep.n} ${same_object(G4, keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("a field in a method", R"(
				var HOLDER = null;
				class M5 { int n = 0; M5(int a) { n = a; } M5 operator+(int o) { LOG += "+;"; HOLDER.c = new M5(100); return M5(n + o); } }
				class HM { shared_ptr<M5> c = new M5(5); string bump() { var keep = c; c += 3; return `${c.n} ${keep.n} ${same_object(c, keep)} [${LOG}]`; } }
				function f() -> string { HOLDER = new HM(); return HOLDER.bump(); }
				f();
			)", "8 5 false [+;]");
			expect("a field through its object", R"(
				var HOLDER = null;
				class M6 { int n = 0; M6(int a) { n = a; } M6 operator+(int o) { LOG += "+;"; HOLDER.c = new M6(100); return M6(n + o); } }
				class HN { shared_ptr<M6> c = new M6(5); var vc = null; }
				function f() -> string { HOLDER = new HN(); var keep = HOLDER.c; HOLDER.c += 3; return `${HOLDER.c.n} ${keep.n} ${same_object(HOLDER.c, keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("a static", R"(
				class M7 { int n = 0; M7(int a) { n = a; } M7 operator+(int o) { LOG += "+;"; HS::c = new M7(100); return M7(n + o); } }
				class HS { static shared_ptr<M7> c = new M7(5); }
				function f() -> string { var keep = HS::c; HS::c += 3; return `${HS::c.n} ${keep.n} ${same_object(HS::c, keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("a namespace variable", R"(
				class M8 { int n = 0; M8(int a) { n = a; } M8 operator+(int o) { LOG += "+;"; hn::c = new M8(100); return M8(n + o); } }
				namespace hn { shared_ptr<M8> c = new M8(5); }
				function f() -> string { var keep = hn::c; hn::c += 3; return `${hn::c.n} ${keep.n} ${same_object(hn::c, keep)} [${LOG}]`; }
				f();
			)", "8 5 false [+;]");
			expect("an accessor keeps the object it read", R"(
				var HOLDER = null;
				class M9 { int n = 0; M9(int a) { n = a; } M9 operator+(int o) { LOG += "+;"; HOLDER.raw = new M9(100); return M9(n + o); } }
				class HA { shared_ptr<M9> raw = new M9(5); shared_ptr<M9> _get_c() { LOG += "get;"; return raw; } void _set_c(shared_ptr<M9> v) { LOG += "set;"; raw = v; } }
				function f() -> string { HOLDER = new HA(); var keep = HOLDER.c; HOLDER.c += 3; return `${HOLDER.raw.n} ${keep.n} ${same_object(HOLDER.raw, keep)} [${LOG}]`; }
				f();
			)", "8 8 true [get;get;+;set;]");
		});

		test("a_compound_whose_operator_returns_a_handle_rebinds_the_handle", [this]() {
			const std::string rebound = "8 5 false [+h;]";
			expect("a typed local", compound_in("shared_ptr<R> p = new R(5);", "p"), rebound);
			expect("a var local", compound_in("var p = new R(5);", "p"), rebound);
			expect("a typed element", compound_in("array<shared_ptr<R>> a = [new R(5)];", "a[0]"), rebound);
			expect("a var element", compound_in("var a = [new R(5)];", "a[0]"), rebound);
			expect("a reference to an element", compound_in("array<shared_ptr<R>> a = [new R(5)]; auto& e = a[0];", "e"), rebound);
			expect("the slot holds the operator's own handle", R"(
				class HR { shared_ptr<R> r = new R(5); }
				function f() -> string {
					shared_ptr<R> p = new R(1); p += 1; bool local = same_object(p, LAST);
					var v = new R(1); v += 1; bool var_local = same_object(v, LAST);
					array<shared_ptr<R>> a = [new R(1)]; a[0] += 1; bool element = same_object(a[0], LAST);
					var va = [new R(1)]; va[0] += 1; bool var_element = same_object(va[0], LAST);
					HR h; h.r += 1; bool field = same_object(h.r, LAST);
					v = 7;
					return `${local} ${var_local} ${element} ${var_element} ${field} ${v}`;
				}
				f();
			)", "true true true true true 7");
		});

		test("a_declared_compound_operator_runs_in_place_on_the_held_object", [this]() {
			expect("a local, an element and a field", R"(
				function f() -> string {
					shared_ptr<P> p = new P(5); var keep = p; var r = (p += 3);
					array<shared_ptr<P>> a = [new P(5)]; a[0] += 3;
					H h; h.p += 3;
					return `${p.n} ${keep.n} ${same_object(p, keep)} ${r} ${a[0].n} ${h.p.n} [${LOG}]`;
				}
				f();
			)", "8 8 true null 8 8 [+=;+=;+=;]");
		});

		test("the_value_of_a_forwarded_compound_is_the_handle", [this]() {
			expect("each position", R"(
				function f() -> string {
					shared_ptr<C> p = new C(5); var r1 = (p += 3);
					array<shared_ptr<C>> a = [new C(5)]; var r2 = (a[0] += 3);
					var va = [new C(5)]; var r3 = (va[0] += 3);
					H h; var r4 = (h.c += 3);
					var r5 = (H::sc += 3);
					C copy = (p += 1); copy.n = 100;
					return `${same_object(r1, p)} ${same_object(r2, a[0])} ${same_object(r3, va[0])} ${same_object(r4, h.c)} ${same_object(r5, H::sc)} ${p.n}`;
				}
				f();
			)", "true true true true true 9");
		});

		test("a_null_handle_keeps_the_operand_texts", [this]() {
			expect("each position", R"(
				function f() -> string {
					string seen = "";
					shared_ptr<C> p; try { p += 3; } catch (e) { seen += e + "|"; }
					array<shared_ptr<C>> a = [null]; try { a[0] += 3; } catch (e) { seen += e + "|"; }
					H h; h.c = null; try { h.c += 3; } catch (e) { seen += e + "|"; }
					var v = [null]; try { v[0] += 3; } catch (e) { seen += e + "|"; }
					return seen + LOG;
				}
				f();
			)", "Cannot apply '+=' to null and int|Cannot apply '+=' to null and int|Cannot apply '+=' to null and int|Cannot apply '+=' to null and int|");
			expect("a weak_ptr forwards nothing", R"(
				function f() -> string { shared_ptr<C> p = new C(5); weak_ptr<C> w = p; string seen = ""; try { w += 3; } catch (e) { seen = e; } return `${seen} ${p.n}`; }
				f();
			)", "Cannot apply '+=' to weak_ptr and int 5");
		});

		test("a_throw_under_a_forwarded_compound_leaves_the_handle_and_the_object", [this]() {
			expect("the operator throws", R"(
				class HT { shared_ptr<T> t = new T(5); }
				function f() -> string {
					string seen = "";
					shared_ptr<T> p = new T(5); var keep = p; try { p += 3; } catch (e) { seen += e + ";"; }
					array<shared_ptr<T>> a = [new T(1)]; var k2 = a[0]; try { a[0] += 3; } catch (e) { seen += e + ";"; }
					HT h; var k3 = h.t; try { h.t += 3; } catch (e) { seen += e + ";"; }
					return `${p.n} ${same_object(p, keep)} ${a[0].n} ${same_object(a[0], k2)} ${h.t.n} ${same_object(h.t, k3)} ${seen} [${LOG}]`;
				}
				f();
			)", "5 true 1 true 5 true boom;boom;boom; [+;+;+;]");
			expect("the held class's operator= throws", R"(
				function f() -> string {
					string seen = "";
					shared_ptr<U> p = new U(5); var keep = p; try { p += 3; } catch (e) { seen += e + ";"; }
					array<shared_ptr<U>> a = [new U(1)]; var k2 = a[0]; try { a[0] += 3; } catch (e) { seen += e + ";"; }
					return `${p.n} ${same_object(p, keep)} ${a[0].n} ${same_object(a[0], k2)} ${seen} [${LOG}]`;
				}
				f();
			)", "5 true 1 true assign;assign; [+;=;+;=;]");
		});

		// What the held object does not take meets the slot as the plain store of that value does: `x op= v` and `x = r` (r the
		// operator's result) end alike, text included
		test("a_result_the_held_object_does_not_take_meets_the_slots_plain_store", [this]() {
			const auto both = [](const std::string& setup, const std::string& target, const std::string& read) {
				return "function run(bool compound) -> string { " + setup + " var eight = 8; string seen = \"\"; try { if (compound) { " + target + " += 3; } else { " +
					target + " = eight; } seen = to_string(" + read + "); } catch (e) { seen = e; } return seen; } `${run(true)} | ${run(false)}`;";
			};
			expect("an int result into a typed local", both("shared_ptr<I> p = new I(5);", "p", "p.n"),
				"Cannot assign int to 'p' (declared shared_ptr<I>) | Cannot assign int to 'p' (declared shared_ptr<I>)");
			expect("an int result into a typed local whose class assigns an int", both("shared_ptr<J> p = new J(5);", "p", "p.n"), "80 | 80");
			expect("an int result into a typed element", both("array<shared_ptr<I>> a = [new I(5)];", "a[0]", "a[0].n"),
				"Cannot assign 'int' to element of type 'shared_ptr<I>' | Cannot assign 'int' to element of type 'shared_ptr<I>'");
			expect("an int result into a var local", both("var p = new I(5);", "p", "p"), "8 | 8");
			expect("an int result into a var element", both("var a = [new I(5)];", "a[0]", "a[0]"), "8 | 8");
			expect("a base-class result into a handle to the subclass", R"(
				function f() -> string {
					string seen = "";
					shared_ptr<D> p = new D(5); var keep = p; try { p += 3; } catch (e) { seen += e + "|"; }
					array<shared_ptr<D>> a = [new D(5)]; try { a[0] += 3; } catch (e) { seen += e + "|"; }
					return `${seen}${p.n} ${same_object(p, keep)} ${reflect::type_of(keep)} ${a[0].n}`;
				}
				f();
			)", "A C value does not become a handle: make_shared<C>(value) copies it into a new one|Cannot assign 'C' to element of type 'shared_ptr<D>'|5 true D 5");
		});

		test("the_plain_store_of_a_class_value_into_a_handle_stays_refused", [this]() {
			const std::string refused = "A C value does not become a handle: make_shared<C>(value) copies it into a new one";
			for (const auto& c : configs()) {
				auto e = make_default_engine();
				e->set_backend(c.vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				std::string got;
				try { e->execute(std::string(k_prelude) + "function f() { shared_ptr<C> p = new C(5); p = p + 3; } f();"); }
				catch (const std::exception& ex) { got = ex.what(); }
				check_true(got.find("a C value does not become a handle: make_shared<C>(value) copies it into a new one") != std::string::npos, std::string(c.label) + ": " + got);
			}
			expect("through a reference and into a namespace variable", R"(
				function f() -> string {
					string seen = "";
					shared_ptr<C> p = new C(5); shared_ptr<C>& r = p;
					try { r = r + 3; } catch (e) { seen += e + "|"; }
					try { ns::c = ns::c + 3; } catch (e) { seen += e + "|"; }
					return `${seen}${p.n} ${ns::c.n}`;
				}
				f();
			)", refused + "|" + refused + "|5 5");
		});

		// A reference to an element is the element (docs/site/guide/03-value-semantics.html): a store through a reference to a var
		// element, map value or field is the direct store, whose held object decides
		test("a_store_through_a_reference_to_a_var_slot_is_the_direct_store", [this]() {
			const auto pair = [](const std::string& setup, const std::string& slot, const std::string& through) {
				return "function run(bool direct) -> string { " + setup + " var keep = " + slot + "; if (direct) { " + slot + " = " + slot + " + 3; } else { " + through +
					" } keep.n = 100; return to_string(" + slot + ".n); } `${run(true)} ${run(false)} [${LOG}]`;";
			};
			expect("a var element", pair("var a = [new C(5)];", "a[0]", "auto& e = a[0]; e = e + 3;"), "100 100 [+;+;]");
			expect("a var element through var&", pair("var a = [new C(5)];", "a[0]", "var& e = a[0]; e = e + 3;"), "100 100 [+;+;]");
			expect("a var map value", pair(R"(var m = {"k": new C(5)};)", R"(m["k"])", R"(auto& e = m["k"]; e = e + 3;)"), "100 100 [+;+;]");
			expect("a var field", pair("H h;", "h.vc", "auto& e = h.vc; e = e + 3;"), "100 100 [+;+;]");
			expect("a range-for reference", pair("var a = [new C(5)];", "a[0]", "for (auto& e : a) { e = e + 3; }"), "100 100 [+;+;]");
			expect("a reference parameter", "function put(auto& e) { e = e + 3; } " + pair("var a = [new C(5)];", "a[0]", "put(a[0]);"), "100 100 [+;+;]");
			expect("a var element holding an object whose class assigns the value", R"(
				class S { int n = 0; S(int a) { n = a; } void operator=(int v) { n = v * 10; LOG += "=;"; } }
				function f() -> string {
					var a = [S(1)]; a[0] = 5;
					var b = [S(1)]; auto& e = b[0]; e = 5;
					return `${a[0].n} ${b[0].n} [${LOG}]`;
				}
				f();
			)", "50 50 [=;=;]");
			expect("any other value replaces what the slot holds", R"(
				function f() -> string {
					var a = [new C(5)]; var keep = a[0]; auto& e = a[0]; e = 7;
					var b = [new C(5)]; var kept = b[0]; auto& g = b[0]; g = new C(9);
					return `${a[0]} ${keep.n} ${b[0].n} ${kept.n}`;
				}
				f();
			)", "7 5 9 5");
		});
		// Two handles under < <= > >= <=> are the held objects under the class's operator (docs/site/reference/rules.html
		// "Operators on script classes"): the class's < or <=> answers as it does for two values, and a class that declares
		// neither raises the operator's own text
		test("two_handles_order_by_the_held_classs_comparison", [this]() {
			const std::string ordering = k_ordering;
			expect("operator<=>", ordering + R"(
				function f() -> string {
					shared_ptr<Q> p = new Q(5); shared_ptr<Q> q = new Q(7);
					return `${p < q} ${p <= q} ${p > q} ${p >= q} ${p <=> q} ${q <=> p} ${p <=> p} [${LOG}]`;
				}
				f();
			)", "true true false false -2 2 0 [<=>;<=>;<=>;<=>;<=>;<=>;]");
			expect("as two values answer", ordering + R"(
				function f() -> string {
					Q a = Q(5); Q b = Q(7); shared_ptr<Q> p = new Q(5); shared_ptr<Q> q = new Q(7);
					string values = `${a < b} ${a <= b} ${a > b} ${a >= b} ${a <=> b} ${b <=> a}`;
					string handles = `${p < q} ${p <= q} ${p > q} ${p >= q} ${p <=> q} ${q <=> p}`;
					string mixed = `${p < b} ${p <= b} ${p > b} ${p >= b} ${p <=> b} ${q <=> a}`;
					return `${values == handles} ${values == mixed} ${values}`;
				}
				f();
			)", "true true true true false false -2 2");
			expect("operator< alone", ordering + R"(
				function f() -> string {
					shared_ptr<L> p = new L(5); shared_ptr<L> q = new L(7); string seen = `${p < q} ${q < p} `;
					try { seen += `${p > q}`; } catch (e) { seen += e + ";"; }
					try { seen += `${p <= q}`; } catch (e) { seen += e + ";"; }
					try { seen += `${p >= q}`; } catch (e) { seen += e + ";"; }
					try { seen += `${p <=> q}`; } catch (e) { seen += e + ";"; }
					return `${seen} [${LOG}]`;
				}
				f();
			)", "true false Invalid operands for > operator;Invalid operands for <= operator;Invalid operands for >= operator;Invalid operands for <=> operator; [<;<;]");
			expect("an operator that takes the handle", ordering + R"(
				function f() -> string { shared_ptr<QH> p = new QH(5); shared_ptr<QH> q = new QH(7); return `${p < q} ${p <=> q} ${p >= q} [${LOG}]`; }
				f();
			)", "true -2 false [<=>h;<=>h;<=>h;]");
			expect("elements and var holders", ordering + R"(
				function f() -> string {
					array<shared_ptr<Q>> a = [new Q(5), new Q(7)]; var v = [new Q(5), new Q(7)]; var x = a[0]; var y = a[1];
					return `${a[0] < a[1]} ${a[0] <=> a[1]} ${v[0] < v[1]} ${v[1] <=> v[0]} ${x < y} ${a[0] >= y} [${LOG}]`;
				}
				f();
			)", "true -2 true 2 true false [<=>;<=>;<=>;<=>;<=>;<=>;]");
			expect("a derived handle against a base handle", ordering + R"(
				function f() -> string { shared_ptr<Q> p = new DQ(5); shared_ptr<DQ> q = new DQ(7); return `${p < q} ${q < p} ${p <=> q} [${LOG}]`; }
				f();
			)", "true false -2 [<=>;<=>;<=>;]");
			expect("typed parameters in a loop", ordering + R"(
				function less(shared_ptr<Q> a, shared_ptr<Q> b) -> bool { return a < b; }
				function f() -> string {
					shared_ptr<Q> p = new Q(5); shared_ptr<Q> q = new Q(7); int count = 0;
					for (int i = 0; i < 4; ++i) { if (p < q) { count += 1; } if (less(q, p)) { count += 10; } }
					return `${count} ${LOG.size()}`;
				}
				f();
			)", "4 32");
			expect("arrays of handles compare member by member", ordering + R"(
				function f() -> string {
					array<shared_ptr<Q>> a = [new Q(3), new Q(1)]; array<shared_ptr<Q>> b = [a[0], new Q(0)];
					return `${a < b} ${a <=> b} [${LOG}]`;
				}
				f();
			)", "false 1 [<=>;<=>;]");
		});

		test("two_handles_of_a_class_without_a_comparison_raise_the_operators_text", [this]() {
			expect("each operator", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<N> a = new N(1); shared_ptr<N> b = new N(2); string seen = "";
					try { var r = a < b; seen += "ordered;"; } catch (e) { seen += e + ";"; }
					try { var r = a <= b; seen += "ordered;"; } catch (e) { seen += e + ";"; }
					try { var r = a > b; seen += "ordered;"; } catch (e) { seen += e + ";"; }
					try { var r = a >= b; seen += "ordered;"; } catch (e) { seen += e + ";"; }
					try { var r = a <=> b; seen += "ordered;"; } catch (e) { seen += e + ";"; }
					return seen;
				}
				f();
			)", "Invalid operands for < operator;Invalid operands for <= operator;Invalid operands for > operator;Invalid operands for >= operator;"
			    "Invalid operands for <=> operator;");
			expect("a null handle beside a handle, and two nulls", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<Q> p = new Q(5); shared_ptr<Q> z; string seen = "";
					try { seen += `${p < z}`; } catch (e) { seen += e + ";"; }
					try { seen += `${z < p}`; } catch (e) { seen += e + ";"; }
					return `${seen}${z <=> z} ${z < z} [${LOG}]`;
				}
				f();
			)", "Invalid operands for < operator;Invalid operands for < operator;0 false []");
		});

		test("a_throw_under_a_comparison_of_two_handles_reaches_the_catch", [this]() {
			expect("operator<=> throws", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<TQ> p = new TQ(5); shared_ptr<TQ> q = new TQ(7); string seen = "";
					try { seen += `${p < q}`; } catch (e) { seen += e + ";"; }
					try { seen += `${p <=> q}`; } catch (e) { seen += e + ";"; }
					return `${seen} [${LOG}]`;
				}
				f();
			)", "cmp;cmp; [<=>;<=>;]");
		});

		// Two handles under == and != (docs/site/guide/04-operators.html "Equality and ordering"): one object is equal without asking the
		// class; two objects are the class's operator==, else its <=> as (a <=> b) == 0, as two values of the class are; with neither,
		// identity
		test("two_handles_to_different_objects_answer_equality_by_the_classs_operator", [this]() {
			const std::string classes = std::string(k_ordering) + k_equality;
			expect("operator==", classes + R"(
				function f() -> string {
					shared_ptr<V> p = new V(5); shared_ptr<V> q = new V(5); shared_ptr<V> r = new V(6); shared_ptr<V> s = p;
					return `${p == q} ${p != q} ${p == r} ${p != r} ${p == s} ${p != s} [${LOG}]`;
				}
				f();
			)", "true false false true true false [==;==;==;==;]");
			expect("operator== that takes the handle", classes + R"(
				function f() -> string { shared_ptr<VH> p = new VH(5); shared_ptr<VH> q = new VH(5); shared_ptr<VH> s = p; return `${p == q} ${p != q} ${p == s} ${p != s} [${LOG}]`; }
				f();
			)", "true false true false [==h;==h;]");
			expect("operator<=> alone, as two values answer", classes + R"(
				function f() -> string {
					shared_ptr<Q> p = new Q(5); shared_ptr<Q> q = new Q(5); shared_ptr<Q> r = new Q(6); shared_ptr<Q> s = p;
					string handles = `${p == q} ${p != q} ${p == r} ${p != r}`; int asked = LOG.size();
					Q a = Q(5); Q b = Q(5); Q c = Q(6);
					string values = `${a == b} ${a != b} ${a == c} ${a != c}`;
					return `${handles == values} ${handles} ${p == s} ${p != s} ${asked} ${LOG.size()}`;
				}
				f();
			)", "true true false false true true false 16 32");
			expect("operator!= alone", classes + R"(
				function f() -> string { shared_ptr<W> p = new W(5); shared_ptr<W> q = new W(5); shared_ptr<W> s = p; return `${p == q} ${p != q} ${p == s} ${p != s} [${LOG}]`; }
				f();
			)", "false false true false [!=;]");
			expect("no operator: identity", classes + R"(
				function f() -> string { shared_ptr<N> p = new N(5); shared_ptr<N> q = new N(5); shared_ptr<N> s = p; return `${p == q} ${p != q} ${p == s} ${p != s}`; }
				f();
			)", "false true true false");
			expect("a derived object through a base handle", classes + R"(
				function f() -> string { shared_ptr<V> p = new DV(5); shared_ptr<DV> q = new DV(5); return `${p == q} ${q == p} ${q != p} [${LOG}]`; }
				f();
			)", "true true false [==;==;==;]");
			expect("a null handle", classes + R"(
				function f() -> string { shared_ptr<V> p = new V(5); shared_ptr<V> z; return `${p == z} ${z == p} ${z == z} ${p != z} [${LOG}]`; }
				f();
			)", "false false true true []");
			expect("elements, var holders and containers of handles", classes + R"(
				function f() -> string {
					var a = [new V(5), new V(5)]; var x = a[0]; var y = a[1];
					array<shared_ptr<V>> t = [new V(5)]; array<shared_ptr<V>> u = [new V(5)];
					map<string, shared_ptr<V>> m = {"k": new V(5)}; map<string, shared_ptr<V>> n = {"k": new V(5)};
					return `${a[0] == a[1]} ${x == y} ${x != y} ${x == a[0]} ${t == u} ${t != u} ${m == n} [${LOG}]`;
				}
				f();
			)", "true true false true true false true [==;==;==;==;==;==;]");
			expect("contains and index_of use the same ==", classes + R"(
				function f() -> string {
					shared_ptr<V> p = new V(5); array<shared_ptr<V>> a = [new V(4), new V(5)];
					shared_ptr<N> np = new N(5); array<shared_ptr<N>> na = [new N(5)];
					return `${a.contains(p)} ${a.index_of(p)} ${a.contains(a[0])} ${na.contains(np)} ${na.contains(na[0])} [${LOG}]`;
				}
				f();
			)", "true 1 true false true [==;==;==;==;]");
			expect("typed parameters in a loop", classes + R"(
				function tally(shared_ptr<V> a, shared_ptr<V> b) -> int { int c = 0; for (int i = 0; i < 6; ++i) { if (a == b) { c += 1; } if (a != b) { c += 10; } } return c; }
				function plain(shared_ptr<N> a, shared_ptr<N> b) -> int { int c = 0; for (int i = 0; i < 6; ++i) { if (a == b) { c += 1; } if (a != b) { c += 10; } } return c; }
				function f() -> string {
					shared_ptr<V> p = new V(5); shared_ptr<V> q = new V(5); shared_ptr<V> r = new V(7); shared_ptr<N> m = new N(5); shared_ptr<N> k = new N(5);
					string counts = `${tally(p, q)} ${tally(p, r)} ${tally(p, p)} ${plain(m, k)} ${plain(m, m)}`;
					return `${counts} ${LOG.size()}`;
				}
				f();
			)", "6 60 6 60 6 72");
		});

		test("a_throw_under_an_equality_of_two_handles_reaches_the_catch", [this]() {
			expect("operator== throws", std::string(k_ordering) + k_equality + R"(
				function f() -> string {
					shared_ptr<TV> p = new TV(5); shared_ptr<TV> q = new TV(5); string seen = "";
					try { seen += `${p == q}`; } catch (e) { seen += e + ";"; }
					try { seen += `${p != q}`; } catch (e) { seen += e + ";"; }
					return `${seen} ${p == p} ${p != p} [${LOG}]`;
				}
				f();
			)", "eq;eq; true false [==;==;]");
		});

		// A handle is no map key (docs/site/guide/09-containers-strings.html), whatever operators its class declares; two weak_ptrs
		// keep identity
		test("a_handle_is_no_map_key_and_weak_pointers_keep_identity", [this]() {
			expect("map keys", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<Q> k1 = new Q(5); var loose = {}; string seen = "stored";
					try { loose[k1] = 1; } catch (e) { seen = e; }
					return `${seen} ${loose.size()} [${LOG}]`;
				}
				f();
			)", "a map key cannot be a handle ('shared_ptr<Q>'): key by cast<int>(key) or by a value (map<Q, V>) 0 []");
			expect("weak pointers", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<Q> p = new Q(5); weak_ptr<Q> w = p; weak_ptr<Q> w2 = p; string seen = `${w < w2} ${w <=> w2} ${w == w2}`;
					try { seen += ` ${p < w}`; } catch (e) { seen += " " + e; }
					return `${seen} [${LOG}]`;
				}
				f();
			)", "false 0 true Invalid operands for < operator []");
		});

		// Two handles to one object under an ordering are equivalent and the class is not asked, declared comparison or none
		test("one_object_under_an_ordering_of_two_handles_is_equivalent_to_itself", [this]() {
			expect("a class with operator<=> and a class with none", std::string(k_ordering) + R"(
				function f() -> string {
					shared_ptr<Q> p = new Q(5); shared_ptr<Q> same = p; shared_ptr<N> a = new N(1); shared_ptr<N> b = a;
					return `${p <=> same} ${p < same} ${p <= same} ${p > p} ${p >= p} ${a <=> b} ${a < b} ${a >= a} [${LOG}]`;
				}
				f();
			)", "0 false true false true 0 false true []");
		});

		// array.sort() over handles orders them as < does: by the class's operator< or operator<=>, raising when it declares neither
		// (docs/site/guide/09-containers-strings.html)
		test("a_sort_of_handles_orders_by_the_classs_comparison", [this]() {
			const std::string sorting = std::string(k_ordering) + R"(
				function names(var a) -> string { string s = ""; for (auto h : a) { s += to_string(h.n); } return s; }
			)";
			expect("operator<=>, operator< and the values' order", sorting + R"(
				function f() -> string {
					array<shared_ptr<Q>> a = [new Q(3), new Q(1), new Q(2)]; a.sort(); bool asked = LOG.size() > 0;
					array<shared_ptr<L>> l = [new L(3), new L(1), new L(2)]; l.sort();
					var loose = [new Q(3), new Q(1), new Q(2)]; loose.sort();
					array<Q> values = [Q(3), Q(1), Q(2)]; values.sort();
					return `${names(a)} ${asked} ${names(l)} ${names(loose)} ${names(values)}`;
				}
				f();
			)", "123 true 123 123 123");
			expect("the copy and one object twice", sorting + R"(
				function f() -> string {
					array<shared_ptr<Q>> a = [new Q(3), new Q(1), new Q(2)]; var b = array::sort(a);
					shared_ptr<Q> p = new Q(2); array<shared_ptr<Q>> twice = [p, new Q(1), p]; twice.sort();
					return `${names(b)} ${names(a)} ${names(twice)} ${same_object(twice[1], twice[2])}`;
				}
				f();
			)", "123 312 122 true");
			expect("a class with no comparison raises", sorting + R"(
				function f() -> string {
					array<shared_ptr<N>> a = [new N(3), new N(1), new N(2)]; string seen = "sorted";
					try { a.sort(); } catch (e) { seen = e; }
					shared_ptr<N> p = new N(1); array<shared_ptr<N>> one = [new N(4)]; array<shared_ptr<N>> same = [p, p]; one.sort(); same.sort();
					return `${seen} ${names(a)} ${names(one)} ${names(same)}`;
				}
				f();
			)", "Invalid operands for < operator 312 4 11");
			expect("a throw under the class's comparison reaches the catch", sorting + R"(
				function f() -> string {
					array<shared_ptr<TQ>> a = [new TQ(3), new TQ(1)]; string seen = "sorted";
					try { a.sort(); } catch (e) { seen = e; }
					return `${seen} ${names(a)} [${LOG}]`;
				}
				f();
			)", "cmp 31 [<=>;]");
		});
	}
};

} // namespace jai::foundry::tests

using handle_operator_tests = jai::foundry::tests::handle_operator_tests;
FOUNDRY_REGISTER(handle_operator_tests)
