#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <string>

namespace jai::foundry::tests {

// A class or an enum declared in a class is named Q::Z, as one in a namespace is ns::Z
class nested_class_tests : public suite {
public:
	nested_class_tests() : suite("Nested Classes") {}

	using cases = std::vector<std::pair<std::string, std::string>>;

	void forge_tests() override {
		const std::string one = "class Q { class Z { int n = 3; static int count = 4; Z() {} Z(int a) { n = a; } int twice() { return n * 2; } static int next() { return ++count; } } }\n";

		test("the_qualified_name_stands_wherever_a_type_or_a_construction_does", [one]() {
			check_outputs(cases{
				{"Q::Z z; print(z.n);", "3"},
				{"Q::Z z = Q::Z(5); print(z.twice());", "10"},
				{"Q::Z z{6}; print(z.n);", "6"},
				{"Q::Z z(7); print(z.n);", "7"},
				{"auto z = Q::Z(5); var v = Q::Z(8); print(z.n + v.n);", "13"},
				{"int read(Q::Z z) { return z.n; } print(read(Q::Z(9)));", "9"},
				{"void raise(Q::Z& z) { z.n += 1; } Q::Z z; raise(z); print(z.n);", "4"},
				{"Q::Z make(int a) { return Q::Z(a); } print(make(2).n);", "2"},
				{"function make(int a) -> Q::Z { return Q::Z(a); } print(make(2).n);", "2"},
				{"class W { Q::Z z; Q::Z other = Q::Z(5); } W w; print(w.z.n + w.other.n);", "8"},
				{"array<Q::Z> zs = [Q::Z(1), Q::Z(2)]; zs.push(Q::Z(4)); int s = 0; for (auto& z : zs) { s += z.n; } print(s);", "7"},
				{"map<string, Q::Z> m = {\"a\": Q::Z(5)}; print(m[\"a\"].n);", "5"},
				{"shared_ptr<Q::Z> h = make_shared<Q::Z>(5); weak_ptr<Q::Z> w = h; h.n = 6; print(w.lock().n);", "6"},
				{"shared_ptr<Q::Z> h = new Q::Z(5); print(h.n);", "5"},
				{"var v = Q::Z(5); print(cast<Q::Z>(v).n);", "5"},
				{"class W : Q::Z { } shared_ptr<Q::Z> h = make_shared<W>(); print(dynamic_cast<W>(h) != null);", "true"},
				{"class W : Q::Z { int m() { return n + twice(); } } W w; print(w.m());", "9"},
				{"class W : Q::Z { W() : Q::Z(5) {} } print(W().n);", "5"},
				{"print(Q::Z::count); Q::Z::count = 9; Q::Z::count += 1; print(Q::Z::count); print(Q::Z::next());", "4\n10\n11"},
				{"function<int(Q::Z)> f = [](Q::Z z) { return z.n; }; print(f(Q::Z(5)));", "5"},
				{"try { throw Q::Z(5); } catch (Q::Z z) { print(z.n); }", "5"},
				{"T first<T>(array<T> xs) { return xs[0]; } print(first<Q::Z>([Q::Z(5)]).n);", "5"},
				{"for (int i = 0; i < 3; ++i) { Q::Z z(i); print(z.twice()); }", "0\n2\n4"},
				{"print(`${Q::Z(5).n} ${Q::Z::count}`);", "5 4"},
			}, one, true);
		});

		test("deeper_nesting_and_a_class_in_a_namespace", []() {
			check_outputs(cases{
				{"class A { class B { class C { int n = 3; static int s = 4; } C c; } B b; } A a; A::B::C c; print(a.b.c.n + c.n + A::B::C::s);", "10"},
				{"namespace ns { class Q { class Z { int n = 3; } Z z; } Q::Z make() { return Q::Z(); } } ns::Q::Z z; ns::Q q; print(z.n + q.z.n + ns::make().n);", "9"},
				{"namespace a::b { class Q { class Z { static int s = 3; } } int read() { return Q::Z::s; } } print(a::b::Q::Z::s + a::b::read());", "6"},
				{"namespace ns { class Q { class Z { int n = 3; } } } using ns::Q; Q::Z z; print(z.n);", "3"},
			}, {}, true);
		});

		test("a_bare_name_is_the_nearest_declaration", []() {
			check_outputs(cases{
				// Z, a class beside it and Q itself, in either class, above and below the declaration
				{"class Q { Z first() { return Z(); } class Z { int n = 3; } class Y { Z z; int m() { return z.n + Z().n; } } Y y; } Q q; print(q.first().n + q.y.m());", "9"},
				{"class Q { int v = 5; class Z { int read(Q& q) { return q.v; } } } Q q; Q::Z z; print(z.read(q));", "5"},
				{"class Z { int n = 1; } class Q { class Z { int n = 2; } Z z; int m() { return ::Z().n; } } Q q; Z z; print(q.z.n * 10 + z.n + q.m());", "22"},
				{"namespace ns { class Z { int n = 1; } class Q { class Z { int n = 2; } Z z; } class W { Z z; } } ns::Q q; ns::W w; print(q.z.n * 10 + w.z.n);", "21"},
				{"class A { class Z { int n = 1; } class B { class Z { int n = 2; } Z z; } class C { Z z; } } A::B b; A::C c; print(b.z.n * 10 + c.z.n);", "21"},
				// Q's statics, then the namespace's names, then the program's
				{"int k = 1; class Q { static int k = 2; class Z { int m() { return k; } } } print(Q::Z().m());", "2"},
				{"int k = 1; class Q { static int k = 2; class Z { int m() { return ::k; } } } print(Q::Z().m());", "1"},
				{"int k = 1; namespace ns { int k = 5; class Q { class Z { int m() { return k; } } } } print(ns::Q::Z().m());", "5"},
				{"int k = 1; class Q { class Z { int m() { return k; } } } print(Q::Z().m());", "1"},
				{"class Q { static int k = 2; class Z { void m() { k = 5; k += 1; ++k; } } } Q::Z().m(); print(Q::k);", "7"},
				{"class Q { static int twice(int a) { return a * 2; } class Z { int m() { return twice(4); } } } print(Q::Z().m());", "8"},
				{"class Q { static int k = 2; class Z { static int s() { return k; } int f = k; } } print(Q::Z::s() + Q::Z().f);", "4"},
				{"class P { static int k = 2; } class Q : P { class Z { int m() { return k; } } } print(Q::Z().m());", "2"},
				{"class A { static int k = 2; class B { class C { int m() { return k; } } } } print(A::B::C().m());", "2"},
				{"class Q { static int k = 2; class Z { function<int()> m() { return []() { return k; }; } } } print(Q::Z().m()());", "2"},
				{"class Q { static int k = 2; class Z { coroutine int m() { yield k; k = 9; yield k; } } } Q::Z z; auto c = z.m(); print(c.next()); print(c.next());", "2\n9"},
				{"class Q { static array<int> xs = [1, 2]; class Z { void m() { xs.push(3); xs[0] = 7; } } } Q::Z().m(); print(Q::xs);", "[7, 2, 3]"},
				{"class Q { static int k = 2; class Z { string m() { return `${k}`; } } } print(Q::Z().m());", "2"},
				// what stands nearer than Q's static hides it
				{"class Q { static int k = 2; class Z { int k = 3; int m() { return k; } } } print(Q::Z().m());", "3"},
				{"class Q { static int k = 2; class Z { int m() { return k; } int k = 3; } } print(Q::Z().m());", "3"},
				{"class Q { static int k = 2; class Z { static int k = 3; int m() { return k; } } } print(Q::Z().m());", "3"},
				{"class B { int k = 3; } class Q { static int k = 2; class Z : B { int m() { return k; } } } print(Q::Z().m());", "3"},
				{"class Q { static int k = 2; class Z { int m(int k) { return k; } } } print(Q::Z().m(3));", "3"},
				{"class Q { static int k = 2; class Z { int m() { int k = 3; return [k]() { return k; }(); } } } print(Q::Z().m());", "3"},
				{"class Q { static int k = 2; class Z { int m() { int s = 0; for (int k = 0; k < 4; ++k) { s += k; } return s + k; } } } print(Q::Z().m());", "8"},
				{"class Q { static int f() { return 2; } class Z { int f() { return 3; } int m() { return f(); } } } print(Q::Z().m());", "3"},
				// a base named by a bare name is the nested class too, a namespace's of the name or not
				{"namespace ns { class Z { static int k = 1; } class Q { static int k = 2; class Z { static int k = 3; } class Y : Z { int m() { return k; } } } } print(ns::Q::Y().m());", "3"},
				{"class Q { class Z { int n = 3; Z(int a) { n = a; } } class Y : Z { Y() : Z(5) {} } } print(Q::Y().n);", "5"},
				// D's bases are searched depth first, as for any member: X's before B's
				{"class X { class Z { int n = 1; } static int k = 1; } class A : X { } class B { class Z { int n = 2; } int k = 2; } class D : A, B { class Y { int m() { return k * 10 + Z().n; } } int g() { return Z().n; } } D::Z z; print(D().g()); print(D::Z().n + z.n); print(D::Y().m());", "1\n2\n11"},
				// a named function's own functions and a '<' that compares
				{"class Q { static int k() { return 2; } class Z { int m() { int k() { return 4; } return k(); } } } print(Q::Z().m());", "4"},
				{"class Q { static int k = 2; class Z { bool m(int a) { return a < k; } } } print(Q::Z().m(1));", "true"},
				{"class W { int k = 6; } class Q { static int k = 2; class Z { int m() { W w; return w.k * 10 + k; } } } print(Q::Z().m());", "62"},
			}, {}, true);
		});

		// Z holds no Q: C++'s "invalid use of non-static data member"
		test("a_non_static_member_of_the_outer_class_is_refused_by_name", []() {
			const auto text = [](const char* a_name, const char* a_kind, const char* a_owner = "Q", const char* a_in = "Q::Z") {
				return std::string("ERROR '") + a_name + "' is a " + a_kind + " of class '" + a_owner + "': class '" + a_in +
				       "' is declared in it but holds no " + a_owner + ", so name the object it belongs to";
			};
			check_outputs(cases{
				{"class Q { int hp = 3; class Z { int m() { return hp; } } }", text("hp", "field")},
				{"class Q { class Z { int m() { return hp; } } int hp = 3; }", text("hp", "field")},
				{"int hp = 1; class Q { int hp = 3; class Z { int m() { return hp; } } }", text("hp", "field")},
				{"class Q { int hp = 3; class Z { void m() { hp = 4; } } }", text("hp", "field")},
				{"class Q { int hp = 3; class Z { int n = hp; } }", text("hp", "field")},
				{"class Q { int heal() { return 1; } class Z { int m() { return heal(); } } }", text("heal", "method")},
				{"class A { int hp = 3; class B { class C { int m() { return hp; } } } }", text("hp", "field", "A", "A::B::C")},
				{"class Q { int hp = 3; class Z { int m(Q& q) { return q.hp; } } } Q q; print(Q::Z().m(q));", "3"},
				{"class Q { int hp = 3; class Z { int m(int hp) { return hp; } } } print(Q::Z().m(5));", "5"},
			}, {}, true);
		});

		test("a_derived_class_names_its_bases_nested_classes", []() {
			check_outputs(cases{
				{"class Q { class Z { int n = 3; static int s = 4; } } class D : Q { } D::Z z; print(z.n + D::Z::s); print(reflect::type_of(z));", "7\nQ::Z"},
				{"class Q { class Z { int n = 3; } } class D : Q { Z z; Z make() { return Z(); } } D d; print(d.z.n + d.make().n);", "6"},
				{"class Q { class Z { int n = 3; } } class D : Q { } class E : D { Z z; } E e; E::Z z; print(e.z.n + z.n);", "6"},
				{"class Q { class Z { int n = 3; } } class D : Q { class Z { int n = 5; } Z z; Q::Z outer; } D d; print(d.z.n * 10 + d.outer.n); print(reflect::type_of(D::Z()));", "53\nD::Z"},
				{"class Z { int n = 1; } class Q { class Z { int n = 3; } } class D : Q { Z z; } D d; print(d.z.n);", "3"},
				{"class Q { class Z { int n = 3; } } class D : Q { } Q::Z a = D::Z(); D::Z b = Q::Z(); print(a.n + b.n);", "6"},
			}, {}, true);
		});

		test("a_private_nested_class_is_named_only_where_its_class_is_reached", []() {
			const std::string denied = "ERROR Cannot access private member 'Z' of class 'Q'";
			const std::string q = "class Q { private: class Z { int n = 3; } Z held; public: Z make() { return Z(); } int read(Z z) { return z.n + held.n; } }\n";
			check_outputs(cases{
				{"Q::Z z;", denied}, {"var v = Q::Z();", denied}, {"int f(Q::Z z) { return 1; }", denied}, {"array<Q::Z> zs;", denied},
				{"class W : Q::Z {}", denied}, {"class W { Q::Z z; }", denied}, {"[[warn_mode]] { var v = Q::Z(); }", denied},
				{"Q q; auto z = q.make(); var v = z; print(z.n + v.n + q.read(z));", "12"},
				{"class D : Q { Z z; int m() { return z.n + Q::Z().n; } } print(D().m());", "6"},
			}, q, true);
			check_outputs(cases{
				{"class Q { private: class Z { int n = 3; } class Y { Z z; } public: static int m() { return Y().z.n; } } print(Q::m());", "3"},
				{"class Q { protected: class Z { int n = 3; } } Q::Z z;", denied},
				{"class Q { private: class Z { class Y { int n = 3; } } } Q::Z::Y y;", denied},
				{"class Q { class Z { int n = 3; } private: int hp = 1; } Q::Z z; print(z.n);", "3"},
			}, {}, true);
		});

		test("the_nested_class_reaches_its_outer_classs_private_members_and_not_the_reverse", []() {
			check_outputs(cases{
				{"class Q { private: int hp = 3; static int k = 4; int dbl() { return hp * 2; } public: class Z { int m(Q& q) { q.hp += 1; return q.hp + q.dbl() + Q::k + k; } } } Q q; print(Q::Z().m(q));", "20"},
				{"class Q { private: Q() {} int hp = 3; public: class Z { Q make() { return Q(); } int m() { return make().hp; } } } print(Q::Z().m());", "3"},
				{"class P { private: int hp = 3; } class Q : P { class Z { int m(Q& q) { return q.hp; } } } Q q; print(Q::Z().m(q));", "3"},
				{"class A { private: int hp = 3; public: class B { class C { int m(A& a) { return a.hp; } } } } A a; print(A::B::C().m(a));", "3"},
				{"class Q { private: int hp = 3; public: class Z { function<int(Q&)> m() { return [](Q& q) { return q.hp; }; } } } Q q; print(Q::Z().m()(q));", "3"},
				{"class Q { private: int hp = 3; public: class Z { int m(var q) { return q.hp; } } } Q q; print(Q::Z().m(q));", "3"},
				{"class Q { class Z { private: int n = 3; } int m() { return Z().n; } } print(Q().m());", "ERROR Cannot access private member 'n' of class 'Q::Z'"},
				{"class Q { class Z { private: int n = 3; } int m(var z) { return z.n; } } print(Q().m(Q::Z()));", "ERROR Cannot access private member 'n' of class 'Q::Z'"},
				{"class Q { private: int hp = 3; } class QZ { int m(Q& q) { return q.hp; } }", "ERROR Cannot access private member 'hp' of class 'Q'"},
			}, {}, true);
		});

		test("two_members_of_one_name_clash", []() {
			check_outputs(cases{
				{"class Q { class Z {} int Z = 1; }", "ERROR redeclaration of member 'Z' in class 'Q' (declared at 1:17)"},
				{"class Q { int Z = 1; class Z {} }", "ERROR redeclaration of member 'Z' in class 'Q' (declared at 1:15)"},
				{"class Q { class Z {} static int Z = 1; }", "ERROR redeclaration of member 'Z' in class 'Q'"},
				{"class Q { class Z {} int Z() { return 1; } }", "ERROR redeclaration of member 'Z' in class 'Q' (declared at 1:17)"},
				{"class Q { int Z() { return 1; } class Z {} }", "ERROR redeclaration of member 'Z' in class 'Q' (declared at 1:15)"},
				{"class Q { class Z {} class Z {} }", "ERROR redeclaration of member 'Z' in class 'Q'"},
				{"class P { int Z = 1; } class Q : P { class Z { int n = 3; } Z z; } Q q; print(q.z.n);", "3"},
				{"class Q { class Z { int n = 1; } } @@ class Q { class Z { int n = 2; } } print(Q::Z().n);", "2"},   // a later unit declares the class again whole
				{"class Q { class Q {} }", "ERROR redeclaration of member 'Q' in class 'Q'"},
				// a parameter's or a local's name hides the class, as in C++
				{"class Q { class Z {} int m(int Z) { return Z; } } print(Q().m(3));", "3"},
				{"class Q { class Z {} int m() { int Z = 1; return Z; } } print(Q().m());", "1"},
				{"namespace ns { class Z {} int m(int Z) { return Z; } }", "ERROR 'Z' names ns::Z here; a parameter cannot be declared with that name"},
				{"namespace ns { class Z {} int Z = 3; }", "ERROR 'Z' names ns::Z here; a member cannot be declared with that name"},
			}, {}, true);
		});

		test("a_nested_class_is_declared_ahead_of_its_class", []() {
			check_outputs(cases{
				{"class Q { static Z first = Z(); class Z { int n = 3; } } print(Q::first.n);", "3"},
				{"class Q { static int k = 2; class Z { static int s = 1; int m() { return s + k; } } static Z z = Z(); } print(Q::z.m());", "3"},
				{"class Q { static int k = 2; class Z { static int s = k; } }", "ERROR Class 'Q' not found"},
				{"int read() { return Q::Z().n; } class Q { class Z { int n = 3; } } print(read());", "3"},
			}, {}, true);
		});

		test("an_enum_in_a_class_is_named_as_a_nested_class_is", []() {
			const std::string one = "class Q { enum Mode { idle, busy = 5 } Mode m = Mode::busy; static Mode last = Mode::idle; Mode other() { return m == Mode::busy ? Mode::idle : Mode::busy; } }\n";
			check_outputs(cases{
				{"Q::Mode m = Q::Mode::busy; print(m); print(cast<int>(m)); print(Q().m); print(Q().other()); print(Q::last);", "busy\n5\nbusy\nidle\nidle"},
				{"for (auto m : Q::Mode) { print(m); } for (auto [n, v] : Q::Mode) { print(`${n}${cast<int>(v)}`); } print(Q::Mode);", "idle\nbusy\nidle0\nbusy5\n{\"busy\": busy, \"idle\": idle}"},
				{"switch (Q().m) { case Q::Mode::idle: print(1); break; case Q::Mode::busy: print(2); break; }", "2"},
				{"array<Q::Mode> ms = [Q::Mode::busy]; map<string, Q::Mode> by = {\"a\": Q::Mode::busy}; Q::Mode same(Q::Mode m) { return m; } print(ms[0]); print(by[\"a\"]); print(same(cast<Q::Mode>(0)));", "busy\nbusy\nidle"},
				{"print(reflect::type_of(Q().m)); print(to_json(Q().m)); print(from_json<Q::Mode>(to_json(Q::Mode::busy)));", "Q::Mode\n{\"$type\":\"Q::Mode\",\"$val\":5}\nbusy"},
				{"class D : Q { Mode n = Mode::idle; } print(D().n); print(D::Mode::busy); D::Mode m = Q::Mode::idle; print(m);", "idle\nbusy\nidle"},
				{"Q::Mode m = 5;", "ERROR cannot initialize 'm' declared 'Q::Mode' with 'int': cast<Q::Mode>(n) converts an int that is one of its values"},
				{"Q::Mode::nope;", "ERROR no value 'nope' in enum 'Q::Mode'"},
			}, one, true);
			check_outputs(cases{
				// Q's nested classes read it, a static of theirs too; below its use; and it is nearer than the namespace's and the program's
				{"class Q { class Z { Mode m = Mode::b; static Mode s = Mode::a; int on(Mode x) { return x == Mode::b ? 1 : 0; } } enum Mode { a, b } } print(Q::Z().m); print(Q::Z::s); print(Q::Z().on(Q::Mode::b));", "b\na\n1"},
				{"enum Mode { x } class Q { Mode m() { return Mode::y; } Mode n = Mode::y; enum Mode { y } } print(Q().m()); print(Q().n); print(Mode::x);", "y\ny\nx"},
				{"namespace ns { enum Mode { x } class Q { Mode m() { return Mode::z; } enum Mode { y, z } } Mode k = Mode::x; } print(ns::Q().m()); print(ns::k); ns::Q::Mode m = ns::Q::Mode::y; print(m); print(reflect::type_of(m));", "z\nx\ny\nns::Q::Mode"},
				{"class A { class B { enum Mode { a, b } } B::Mode m = B::Mode::b; } print(A().m); print(A::B::Mode::a);", "b\na"},
				{"class Q { enum_flags Bits { a, b, c } Bits both = Bits::a | Bits::c; } print(Q().both); print(Q().both & Q::Bits::c);", "a|c\nc"},
				{"class Q { enum Mode { a } string m() { enum Mode { b } return `${Mode::b}`; } } print(Q().m());", "b"},
				{"class Q { void m() { enum K { a, b } for (auto [n, v] : K) { K k = v; print(`${n}${k}`); } } } Q().m();", "aa\nbb"},   // a method's own enum is walked by its name too
				{"class Q { enum Mode { a, b } int n(int Mode) { return Mode; } } print(Q().n(3));", "3"},
				{"class Q { private: enum Mode { a, b } public: Mode m = Mode::b; } var m = Q().m; print(m);", "b"},
				{"class Q { private: enum Mode { a, b } } print(Q::Mode::a);", "ERROR Cannot access private member 'Mode' of class 'Q'"},
				{"class Q { private: enum Mode { a, b } } Q::Mode m;", "ERROR Cannot access private member 'Mode' of class 'Q'"},
				{"class Q { enum Z { a } int Z = 1; }", "ERROR redeclaration of member 'Z' in class 'Q'"},
				{"class Q { enum Z { a } class Z {} }", "ERROR redeclaration of member 'Z' in class 'Q'"},
				{"class Q { enum Q { a } }", "ERROR redeclaration of member 'Q' in class 'Q'"},
				{"class Box<T> { enum Mode { a } }", "ERROR enum 'Mode' cannot be declared in generic class 'Box': declare it beside 'Box'"},
			}, {}, true);
		});

		test("a_namespaces_class_declares_an_explicit_constructor", []() {
			check_outputs(cases{{"namespace ns { class Box { int n = 0; explicit Box(int a) { n = a; } } } print(ns::Box(4).n);", "4"}});
		});

		test("objects_keep_c_plus_plus_lifetimes_and_copies", []() {
			check_outputs(cases{
				{"class Q { class Z { int n = 0; Z(int a) { n = a; } ~Z() { print(`~Z${n}`); } } Z z = Z(1); ~Q() { print(\"~Q\"); } } { Q q; Q::Z z(2); } print(\"end\");", "~Z2\n~Q\n~Z1\nend"},
				{"class Q { class Z { int n = 1; } Z z; } Q a; Q b = a; b.z.n = 5; print(a.z.n * 10 + b.z.n);", "15"},
				{"class Q { class Z { int n = 1; bool operator==(Z o) { return n == o.n; } Z operator+(Z o) { Z r; r.n = n + o.n; return r; } } } Q::Z a; Q::Z b; print(a == b); print((a + b).n);", "true\n2"},
			}, {}, true);
		});

		test("the_name_is_the_type_everywhere_a_type_is_shown", []() {
			check_outputs(cases{
				{"class Q { class Z { int n = 3; } Z z; } Q q; print(reflect::type_of(q.z)); print(to_json(q));", "Q::Z\n{\"$type\":\"Q\",\"$val\":{\"z\":{\"$type\":\"Q::Z\",\"$val\":{\"n\":3}}}}"},
				{"class Q { class Z { int n = 3; } } Q::Z z; z.n = 8; Q::Z back = from_json(to_json(z)); print(back.n); print(reflect::type_of(back));", "8\nQ::Z"},
				{"class Q { class Z { int n = 3; } } Q::Z z; z.n = 8; var back = from_binary(to_binary(z)); print(back.n); print(reflect::type_of(back));", "8\nQ::Z"},
				{"class Q { class Z { int n = 3; } } Q::Z z = \"s\";", "ERROR cannot initialize 'z' declared 'Q::Z' with 'string'"},
			}, {}, true);
		});

		test("generics_in_and_beside_a_nested_class", []() {
			check_outputs(cases{
				{"class Q { static int k = 2; class Z { int n = 3; T plus<T>(T a) { return a + n + k; } } T first<T>(T a) { Z z; return a + z.n; } } print(Q().first<int>(4)); print(Q::Z().plus<int>(4));", "7\n9"},
				{"namespace ns { class Q { static int k = 2; class Z { T plus<T>(T a) { return a + k; } } } } print(ns::Q::Z().plus<int>(4));", "6"},
				{"class Q { class Z { int n = 3; } int read<T : Z>(T a) { return a.n; } } print(Q().read(Q::Z()));", "3"},
				{"class Box<T> { T v; } class Q { class Z { int n = 3; } Box<Z> b; } Q q; print(q.b.v.n); print(reflect::type_of(q.b));", "3\nBox<Q::Z>"},
				{"class Node { int n = 1; } class Q { class Node { int n = 2; } T same<T>(T a) { T b = a; return b; } } print(Q().same(Node()).n);", "1"},   // the argument is the class it was where the call stands
				{"class Box<T> { T v = T(); } class Q { private: class Z { int n = 3; } public: int m() { Box<Z> b; return b.v.n; } } print(Q().m());", "3"},
				{"class B { class Z { int n = 3; } } class Q : B { int read<T : Z>(T a) { return a.n; } } print(Q().read(B::Z()));", "3"},
				{"class Q { class Z { int n = 3; } class W { int read<T : Z>(T a) { return a.n; } } } print(Q::W().read(Q::Z()));", "3"},
				{"class Q { private: class Z { int n = 3; } public: int read<T : Z>(T a) { return a.n; } int m() { return read(Z()); } } print(Q().m());", "3"},
				{"class Q { class Z {} int read<T : Z>(T a) { return 1; } } class Z {} print(Q().read(Z()));", "ERROR 'Z' does not derive from 'Q::Z', which T requires"},
				{"T made<T>() { T a = T(); return a; } class Q { class Z { int n = 3; } } print(made<Q::Z>().n);", "3"},
				{"T made<T>() { T a = T(); return a; } namespace ns { class Q { class Z { int n = 3; } } } print(made<ns::Q::Z>().n);", "3"},
				{"T made<T>() { T a = T(); return a; } class B { class Z { int n = 3; } } class Q : B {} print(made<Q::Z>().n);", "3"},
				{"int s<T>() { return T::s; } class Q { class Z { static int s = 4; } } print(s<Q::Z>());", "4"},
				{"int s<T>() { return T::W::s; } class Q { class W { static int s = 4; } } print(s<Q>());", "4"},
				{"int s<T>() { return T::W::s; } class Q { private: class W { static int s = 4; } } print(s<Q>());", "ERROR Cannot access private member 'W' of class 'Q'"},
				{"int last<T>() { T k = T::b; return k + 0; } class Q { private: enum Mode { a, b = 4 } public: int m() { return last<Mode>(); } } print(Q().m());", "4"},
				{"class Q { class Box<T> { T v; } }", "ERROR generic class 'Box' cannot be declared in class 'Q': declare it beside 'Q'"},
				{"class Box<T> { class Node { int n = 1; } }", "ERROR class 'Node' cannot be declared in generic class 'Box': declare it beside 'Box'"},
			}, {}, true);
		});

		test("classes_of_other_files", []() {
			const script_folder f("nested_classes");
			f.write("outer.jai", "class Q { static int k = 2; int hp = 3; class Z { int n = 5; static int s = 6; } private: class Y {} }\n");
			f.write("deep.jai", "class X { class Z { int n = 1; } enum Mode { a, b } static int k = 1; } class A : X { } class B { class Z { int n = 2; } enum Mode { c } int k = 2; } class D : A, B { private: enum Own { a } }\n");
			f.write("space.jai", "namespace ns { class Node { int n = 2; } T same<T>(T a) { T b = a; return b; } }\n");
			f.write("derived.jai", "import \"outer.jai\";\nclass D : Q { Z z; class W { int m() { return k + Z().n; } } }\n");
			check_each(cases{
				{"import \"outer.jai\"; Q::Z z; print(z.n + Q::Z::s);", "11"},
				{"include \"outer.jai\"; Q::Z z; print(z.n + Q::Z::s);", "11"},
				{"string p = \"outer.jai\"; import(p); Q::Z z; print(z.n + Q::Z::s + Q::Z().n);", "16"},
				{"string p = \"outer.jai\"; void f() { import(p); } f(); print(Q::Z().n);", "5"},
				{"string p = \"deep.jai\"; import(p); print(D::Z().n); print(D::k); print(D::Mode::b); print(X::Mode::a); print(B::Mode);", "1\n1\nb\na\n{\"c\": c}"},
				{"string p = \"deep.jai\"; import(p); print(D::Own::a);", "ERROR Cannot access private member 'Own' of class 'D'"},
				{"string p = \"deep.jai\"; import(p); print(B::Mode::b);", "ERROR No value 'b' in enum 'B::Mode'"},
				{"import \"deep.jai\"; D::Mode m = D::Mode::b; print(m); print(reflect::type_of(m)); for (auto v : X::Mode) { print(v); }", "b\nX::Mode\na\nb"},
				{"import \"deep.jai\"; print(D::Own::a);", "ERROR Cannot access private member 'Own' of class 'D'"},
				{"import \"derived.jai\"; D d; D::Z z; print(d.z.n + z.n); print(D::W().m());", "10\n7"},
				{"import \"outer.jai\"; class E : Q { Z z; class V { int m() { return k; } } } E e; print(e.z.n + E::Z::s + E::V().m());", "13"},
				{"import \"outer.jai\"; class E : Q { class V { int m() { return hp; } } }", "ERROR 'hp' is a field of class 'E': class 'E::V' is declared in it but holds no E"},
				{"import \"space.jai\"; class Node { int n = 1; } print(ns::same(Node()).n);", "1"},
				{"import \"outer.jai\"; Q::Y y;", "ERROR Cannot access private member 'Y' of class 'Q'"},
			}, [&f](const auto& c) {
				const std::string got = f.run(c.first);
				const bool raises = c.second.starts_with("ERROR ");
				check_true(raises ? got.starts_with("ERROR ") && got.find(c.second.substr(6)) != std::string::npos : got == c.second, "got: " + got);
			});
		});

		test("a_reload_changes_adds_and_drops_a_nested_class", []() {
			const script_folder f("nested_classes");
			auto e = make_engine();
			stdlib::register_all(*e);
			e->add_include_path(f.at.string());
			f.write("live.jai", "class Q { enum Mode { a, b } class Z { int n = 3; int m() { return n; } } Z z; }\n");
			check_eq(std::string("7 1"), printed_output(*e, "import \"live.jai\"; Q q; q.z.n = 7; Q::Z z; z.n = 8; print(`${q.z.m()} ${cast<int>(Q::Mode::b)}`);"));
			f.write("live.jai", "class Q { enum Mode { a, b = 7 } class Y { int k = 4; } class Z { int n = 3; int more = 1; int m() { return n * 10 + more; } } Z z; Y y; }\n");
			check_eq(std::string("71 81 4 7"), printed_output(*e, "import \"live.jai\"; print(`${q.z.m()} ${z.m()} ${q.y.k} ${cast<int>(Q::Mode::b)}`);"));
			// the program's first text reads q.z, so the file that drops it is refused and the class stays as it was
			f.write("live.jai", "class Q { class Y { int k = 5; int fresh = 6; } Y y; }\n");
			check_true(printed_output(*e, "import \"live.jai\"; print(q.y.fresh);").find("no member 'z' in class 'Q'") != std::string::npos, "a member still read is not dropped");
			check_eq(std::string("71 4"), printed_output(*e, "print(`${q.z.m()} ${Q::Y().k}`);"));
			auto unread = make_engine();
			stdlib::register_all(*unread);
			unread->add_include_path(f.at.string());
			f.write("live.jai", "class Q { class Y { int k = 4; } class Z { int n = 3; } Z z; Y y; }\n");
			check_eq(std::string("4"), printed_output(*unread, "import \"live.jai\"; Q q; print(q.y.k);"));
			f.write("live.jai", "class Q { class Y { int k = 5; int fresh = 6; } Y y; }\n");
			check_eq(std::string("4 5 6"), printed_output(*unread, "import \"live.jai\"; print(`${q.y.k} ${Q::Y().k} ${q.y.fresh}`);"));
		});

		test("a_clone_and_a_bite_hold_the_nested_class", []() {
			const std::string text = "class Q { static int k = 2; class Z { int n = 3; int m() { return n + k; } } private: class Y {} enum Mode { a } } Q::Z z; z.n = 5; `${z.m()} ${Q::Z().m()} ${reflect::type_of(z)}`;";
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("7 5 Q::Z"), e->execute(text).as_string());
			auto twin = e->clone([](engine& target) { stdlib::register_all(target); });
			check_eq(std::string("7 5 Q::Z"), printed_output(*twin, "print(`${z.m()} ${Q::Z().m()} ${reflect::type_of(z)}`);"));
			check_true(printed_output(*twin, "Q::Y y;").find("Cannot access private member 'Y' of class 'Q'") != std::string::npos, "the clone knows what is private");
			check_true(printed_output(*twin, "Q::Mode::a;").find("Cannot access private member 'Mode' of class 'Q'") != std::string::npos, "an enum too");
			auto other = make_engine();
			stdlib::register_all(*other);
			auto bite = other->jaibite_load_bytes(e->jaibite(text).save_bytes());
			check_eq(std::string("7 5 Q::Z"), other->execute(bite).as_string());
			check_true(printed_output(*other, "Q::Y y;").find("Cannot access private member 'Y' of class 'Q'") != std::string::npos, "the bite knows what is private");
			check_true(printed_output(*other, "Q::Mode::a;").find("Cannot access private member 'Mode' of class 'Q'") != std::string::npos, "an enum too");
		});

		test("a_bite_rests_on_the_nested_classes_it_was_parsed_beside", []() {
			auto author = make_engine();
			author->execute("class Q { class Z { int n = 3; } }");
			const auto bytes = author->jaibite("class D : Q { Z z; } D().z.n;").save_bytes();
			auto same = make_engine();
			same->execute("class Q { class Y {} class Z { int n = 4; } }");
			auto bite = same->jaibite_load_bytes(bytes);
			check_eq((int64_t)4, same->execute(bite).as_int());
			auto other = make_engine();
			other->execute("class Q { class Y {} }");
			std::string refused;
			try { (void)other->jaibite_load_bytes(bytes); } catch (const std::exception& e) { refused = e.what(); }
			check_true(refused.find("the bite was parsed where class 'Q' had another 'Z' or none: save it again from source") != std::string::npos, refused);
		});
	}
};

}
using nested_class_tests = jai::foundry::tests::nested_class_tests;
FOUNDRY_REGISTER(nested_class_tests)
