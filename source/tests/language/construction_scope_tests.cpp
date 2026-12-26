// A construction runs one activation per constructor, as C++ does: its parameters bound, each base in declaration order, then the
// level's field initializers and body, all in that activation. A level's initializer-list arguments see its constructor's parameters
// by name as bound, then `this`, then the definition environment; its field initializers resolve as C++ default member initializers
// do, in the class (`this` and the members), then the definition environment, never the parameters. Every case holds both backends
// to one result, and to the stated value where it is fixed.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/script_class.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class construction_scope_tests : public suite {
public:
	construction_scope_tests() : suite("Construction Scope") {}

	static std::string run(bool vm, const std::string& program, bool warn_region = false) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		try { return e->execute(warn_region ? "[[warn_mode]]; " + program : program).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void both(const std::string& program, const std::string& expected, const std::string& what, bool warn_region = false) {
		const std::string interp = run(false, program, warn_region);
		const std::string vm = run(true, program, warn_region);
		check_eq(interp, vm, what + ": both backends");
		check_answer(expected, vm, what);
		const std::string again = run(true, program + "\n", warn_region);   // a second engine compiles the chunks afresh
		check_eq(vm, again, what + ": repeatable");
	}

	// the program fails its load with the checker's text, and in a [[warn_mode]] region raises `raised` on both backends
	void refused(const std::string& program, const std::string& diagnostic, const std::string& raised, const std::string& what) {
		for (bool vm : {false, true}) {
			const std::string checked = run(vm, program);
			check(checked.rfind("throw:", 0) == 0 && checked.find(diagnostic) != std::string::npos, what + ": the checker reports " + diagnostic + ", got " + checked);
		}
		both(program, "throw:" + raised, what + " (a warn region)", true);
	}

	void forge_tests() override {
		test("a_field_initializer_never_sees_a_constructor_parameter", [this]() {
			// C++ [class.mem]: a default member initializer resolves in the class, then the enclosing scope
			both("int n = 40; class C { int x = n; C(int n = 5) {} } to_string(C(7).x) + \" \" + to_string(C().x);", "40 40", "a global a parameter shadows");
			both("class B { int v = 1; int w = v; B(int v) {} } B(7).w;", "1", "a member a parameter shadows");
			both("int v = 100; class B { int v = 1; int w = v; B(int v) {} } B(7).w;", "1", "a member over a global and a parameter");
			both("int n = 40; class P { int p = n; P(int n) {} } class D : P { D(int n) : super(n + 1) {} } D(5).p;", "40", "a base's field initializer");
			both("class Q { int k = 3; Q() {} } class R : Q { int d = k * 2; R(int k) {} } R(9).d;", "6", "an inherited member a parameter shadows");
			both("class T { int x = 2; int y = this.x + 1; T(int x) {} } T(50).y;", "3", "this.x");
			both("int k = 1; class E { int b = k; E(int k) {} E() : this(10) {} } E().b;", "1", "a delegated-to constructor's parameter");
			both("class C { int x = n; C(int n) {} } int n = 40; C(5).x;", "40", "a global declared after the class");
			both("int n = 40; class H { int x = n; var f = null; H(int n) { f = [&]() { return n; }; } } auto h = H(5); [h.x, h.f()];", "[40, 5]",
			     "a body that captures the parameter by reference");
		});

		test("a_field_initializer_reads_a_member_over_a_global_in_every_construction", [this]() {
			const std::string global = "int v = 100; ";
			both(global + "class B { int v = 1; int w = v; } B().w;", "1", "the implicit default constructor");
			both(global + "class B { int v = 1; int w = v; } B{5}.w;", "5", "aggregate initialization");
			both(global + "class B { int v = 1; int w = v; B() {} } B().w;", "1", "a constructor without parameters");
			both(global + "class P { int v = 1; } class D : P { int w = v; D() : super() {} } D().w;", "1", "an inherited member");
			both(global + "class B { int v = 1; int w = ::v; B(int v) {} } B(7).w;", "100", "::v names the global");
		});

		test("a_name_only_a_parameter_has_is_undeclared_in_a_field_initializer", [this]() {
			refused("class A { int x = count_in + 1; A(int count_in) {} } A(5).x;", "use of undeclared identifier 'count_in'", "Undefined variable 'count_in'",
			        "a bare read");
			refused("class P { int p = 0; P(int v) { p = v; } } class D : P { int d = arg; D(int arg) : super(arg) {} } D(5).d;", "use of undeclared identifier 'arg'",
			        "Undefined variable 'arg'", "the parameter the initializer list passes on");
			refused("class F { var g = [count_in](int q) { return q + count_in; }; F(int count_in) {} } F(5).g(1);", "use of undeclared identifier 'count_in'",
			        "Cannot capture undefined variable 'count_in'", "a lambda's capture");
			refused("class K { var h = [=]() { return count_in; }; K(int count_in) {} } K(1).h();", "use of undeclared identifier 'count_in'",
			        "Undefined variable 'count_in'", "a lambda's body");
		});

		test("a_field_initializer_reads_only_the_fields_declared_above_it", [this]() {
			// C++ [class.base.init]: fields initialize in declaration order, so a read of the field itself or a later one is a load error
			const std::string later = "field initializer of 'spd' reads 'slices' before its initialization: fields initialize in declaration order; declare 'slices' above 'spd'";
			refused("class Gator { int spd = slices; int slices = 0; } Gator().spd;", later, "Cannot assign null to field 'spd' of Gator (declared int)", "a bare read");
			refused("class Gator { int spd = this.slices + 1; int slices = 0; } Gator().spd;", later, "Invalid operands for + operator", "a read through this");
			refused("class G { int x = x; G() {} } G().x;", "field initializer of 'x' reads 'x' before its initialization: fields initialize in declaration order",
			        "Cannot assign null to field 'x' of G (declared int)", "its own field");
			both("class B { int s = 4; } class G : B { int spd = s; int t = 0; var f = [this]() { return t; }; static int k = 2; int u = k; } auto g = G(); [g.spd, g.f(), g.u];",
			     "[4, 0, 2]", "a base's field, a lambda that runs later, a static");
		});

		test("a_field_initializer_hands_its_field_only_a_value_of_its_type", [this]() {
			// null lands in a typed field as `T f = e;` would: an int or a class value refuses it, a bool reads it false, a handle holds it
			both("var n = null; class G { int x = 1; int y = n; } G().y;", "throw:Cannot assign null to field 'y' of G (declared int)", "an int field", true);
			both("class G { int spd = get(); int slices = 4; var get() { return slices; } } G().spd;", "throw:Cannot assign null to field 'spd' of G (declared int)",
			     "a method that reads a later field");
			both("class G { string s = null; } G().s;", "throw:Cannot assign null to field 's' of G (declared string)", "a null literal", true);
			both("var n = null; class F {} class G { F f = n; } G g; 1;", "throw:Cannot assign null to field 'f' of G (declared F)", "a class value field");
			both("var n = null; class F {} class G { bool b = n; bool c = null; shared_ptr<F> p = n; var v = n; } G g; [g.b, g.c, g.p == null, g.v];",
			     "[false, false, true, null]", "the slots that take null");
		});

		test("a_lambda_in_a_field_initializer_captures_in_the_class", [this]() {
			both("int n = 40; class F { var g = [n](int q) { return q + n; }; F(int n) {} } F(5).g(1);", "41", "a global a parameter shadows");
			both("class G { int m = 3; var g = [this](int q) { return q + m; }; G(int m) {} } G(10).g(1);", "4", "a member a parameter shadows");
			both("class L { var g = [](int count_in) { return count_in * 2; }; L(int count_in) {} } L(1).g(4);", "8", "the lambda's own parameter");
		});

		test("a_default_construction_reads_program_consts_and_default_constructs_value_fields_as_its_initializers_would", [this]() {
			const std::string classes = "const float FAR = 1000.0; const int LIMIT = 3; class V { float x = 0.0; float y = 0.0; V() {} V(float a, float b) { x = a; y = b; } } "
			                            "class H { float d = FAR; V p; int n = LIMIT; V q; float r = 0.5; } ";
			both(classes + "H h; to_string(h.d + h.p.x + h.q.y + h.r) + \" \" + to_string(h.n);", "1000.5 3", "the fields");
			both(classes + "H a; H b; a.p.x = 3.0; a.q.y = 4.0; to_string(b.p.x + b.q.y) + \" \" + to_string(a.p.x + a.q.y);", "0.0 7.0", "each value field its own");
			both(classes + "array<H> hs; for (int i = 0; i < 3; ++i) { H h; h.p.x = i; hs.push(h); } to_string(hs[0].p.x + hs[2].p.x) + \" \" + to_string(hs[1].d);", "2.0 1000.0",
			     "in a loop");
			both("float far = 5.0; class H { float d = far; } H h; far = 6.0; H g; to_string(h.d) + \" \" + to_string(g.d);", "5.0 6.0", "a global that is no const");
			both("const float FAR = 1.0; class H { float FAR = 2.0; float d = FAR; } H h; h.d;", "2.0", "a member of the name");
			both("int made = 0; class V { float x = 0.0; V() { made = made + 1; } } class H { V p; V q; } H h; H g; made;", "4", "a value class's constructor that runs");
		});

		test("a_value_fields_class_reload_or_another_units_const_leaves_each_default_construction_what_its_initializers_give", [this]() {
			for (bool vm : {false, true}) {
				auto out = std::make_shared<std::ostringstream>();
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->set_output_stream(out);
				e->execute("const float FAR = 1.0; class V { float x = 0.0; V() {} } class H { float d = FAR; V p; } H a; print(a.d);");
				e->execute("const float FAR = 2.0; class K { float d = FAR; } K k; print(k.d);");   // another unit's FAR: H's initializer still reads its own
				e->execute("H b; print(b.d);");
				e->execute("class V { float x = 0.0; V() { print(\"V()\"); } }");
				e->execute("H c; print(c.d + c.p.x);");
				check_eq(std::string("1.0\n2.0\n1.0\nV()\n1.0\n"), out->str(), vm ? "vm" : "interpreter");
			}
		});

		// the engine builds its step debugger only when a host asks for it: a default construction's plan and a later load build none
		test("default_constructions_and_a_second_load_construct_no_debugger", [this]() {
			for (bool vm : {true, false}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				check_eq(std::string("7.0"), e->execute("class V { float x = 1.0; } class H { float d = 2.0; V p; } H a; float f() { H h; return h.d + h.p.x; } to_string(a.d + a.p.x + f() + 1.0);").to_string(), vm ? "vm" : "interpreter");
				check_eq(std::string("3"), e->execute_file_source("D:/virtual/construction_scope/second.jai", "class K { int n = 3; } K k; k.n;").to_string(), vm ? "vm: the second load" : "interpreter: the second load");
				check(detail::engine_access::constructed_debugger(*e) == nullptr, vm ? "vm: no debugger constructed" : "interpreter: no debugger constructed");
			}
		});

		test("the_initializer_list_and_the_body_still_see_the_parameters", [this]() {
			both("int n = 40; class L { int l = 0; L(int v) { l = v; } } class M : L { int x = n; int y = 0; M(int n) : super(n) { y = n; } } auto m = M(5); [m.l, m.x, m.y];",
			     "[5, 40, 5]", "a field initializer beside the list and the body");
			both("class C { int x = 0; C(int n) { x = n; } } class D : C { int y = 0; D(int n) : super(n + 1) { y = n * 2; } } auto d = D(4); to_string(d.x) + \" \" + to_string(d.y);",
			     "5 8", "the class's parameters at its own level, the argument at the base");
		});

		test("an_omitted_parameter_is_bound_to_its_default", [this]() {
			both("class C { int x = 0; C(int n = 5) { x = n; } } to_string(C().x) + \" \" + to_string(C(9).x);", "5 9", "a defaulted parameter");
			both("int calls = 0; int next() { return ++calls; } class B0 { int b = 0; B0(int v) { b = v; } } "
			     "class C : B0 { int x = 0; C(int n = next()) : super(n) { x = b * 10 + n; } } C().x * 100 + calls;", "1101",
			     "a default evaluates once, for the whole activation");
		});

		test("a_base_level_sees_its_parameter_as_bound", [this]() {
			both("class Base { var f = 0; Base(float x) { f = x * 2; } } class D : Base { D() : super(3) {} } to_string(D().f);", "6.0", "an int argument to a float parameter");
			both("class P { int a = 0; P(int x) { a = x; } } class Q : P { int b = 0; Q(int k) : super(k * 10) { b = k; } } auto q = Q(2); to_string(q.a) + \" \" + to_string(q.b);",
			     "20 2", "each level's own parameters");
		});

		test("delegation_and_further_bases_take_their_arguments_in_the_level", [this]() {
			both("class E { int a = 1; int b = 0; E(int k) { b = a + k; } E() : this(10) {} } E().b;", "11", "a delegated-to constructor's parameter");
			both("class L { int l = 0; L(int v) { l = v; } } class R { int r = 0; R(int v) { r = v; } } "
			     "class M : L, R { int m = 0; M(int p, int q) : L(p), R(q * 2) { m = p + q; } } auto x = M(3, 4); to_string(x.l) + \" \" + to_string(x.r) + \" \" + to_string(x.m);",
			     "3 8 7", "two bases named in the list");
		});

		test("a_parameter_the_initializer_list_stores_is_the_bodys", [this]() {
			// C++: one activation per constructor, so a store to a parameter in the initializer list is what the level's field
			// initializers and body read, at every level of a chain
			both("string log = \"\"; class A { int a = 0; A(int x) { a = x; log = `${log}A${x};`; } } "
			     "class B : A { int b = 0; B(int x) : super(x = x + 10) { b = x; log = `${log}B${x};`; } } "
			     "class C : B { int c = 0; C(int x) : super(x = x + 100) { c = x; log = `${log}C${x};`; } } "
			     "C c = C(1); `${log} | ${c.a} ${c.b} ${c.c}`;", "A111;B111;C101; | 111 111 101", "a three-level chain");
			both("class P { int p = 0; P(int v) { p = v; } } class Q : P { int q = 0; Q(int v) : super(v = v * 3) { q = v; } } auto x = Q(2); [x.p, x.q];",
			     "[6, 6]", "a two-level chain");
			both("class E { int a = 0; E(int k) { a = k; } E(int k, int j) : this(k = k + j) { a = a * 100 + k; } } E(1, 2).a;", "303", "a delegating constructor");
			both("class L { int l = 0; L(int v) { l = v; } } class R { int r = 0; R(int v) { r = v; } } "
			     "class M : L, R { int m = 0; M(int p) : L(p = p + 1), R(p = p * 10) { m = p; } } auto x = M(1); [x.l, x.r, x.m];", "[2, 20, 20]",
			     "bases in declaration order, each store seen by the next and by the body");
			both("class B0 { B0(int v) {} } class C : B0 { int f = 0; C(int n) : super(n = n + 1) { f = n; } } C(1).f;", "2", "the body after the list");
		});

		test("a_base_without_a_constructor_is_default_constructed_under_every_level", [this]() {
			const std::string note = "string log = \"\"; int note(string s, int v) { log = log + s + \";\"; return v; } ";
			both(note + "class P { int p = note(\"P.p\", 7); } class B : P { int b = note(\"B.b\", 2); B(int x) { b = b + x; note(\"B()\", 0); } } "
			     "class C : B { int c = note(\"C.c\", 3); C() : super(1) { note(\"C()\", 0); } } C c = C(); `${log} | ${c.p} ${c.b} ${c.c}`;",
			     "P.p;B.b;B();C.c;C(); | 7 3 3", "a plain base under a base level");
			both(note + "class L { int l = note(\"L.l\", 1); } class R { int r = note(\"R.r\", 2); R() { note(\"R()\", 0); } } "
			     "class M : L, R { int m = note(\"M.m\", 3); M(int k) { note(\"M()\", 0); } } class D : M { D() : super(1) { note(\"D()\", 0); } } D(); log;",
			     "L.l;R.r;R();M.m;M();D();", "both bases of a base level, in declaration order");
			both(note + "class X { X(int v) { note(`X${v}`, 0); } } class Y : X { Y() : super(1) { note(\"Y()\", 0); } } class Z : Y { Z() { note(\"Z()\", 0); } } Z(); log;",
			     "X1;Y();Z();", "an implicit super() over a base level");
			both("int n = 40; class P { int p = n; } class C : P { C(int n) {} } C(5).p;", "40", "a base's initializers do not see the derived constructor's parameters");
		});

		// C++ [class.base.init], [dcl.init.aggr]: `: super(args)` makes a base without a constructor as T(args) alone does
		test("a_base_without_a_constructor_takes_the_arguments_its_class_alone_takes", [this]() {
			both("class A { int x = 1; string s = \"d\"; int y = x + 1; } class B : A { int k = y * 2; B(int n) : super(n) {} B(int n, string t) : super(n, t) { k += 1; } } "
			     "B b(5); B c(6, \"q\"); `${b.x} ${b.s} ${b.y} ${b.k} ${c.x} ${c.s} ${c.y} ${c.k}`;", "5 d 6 12 6 q 7 15", "the first fields, the rest by their initializers");
			both("class Z { int q = 3; } class A : Z { float x = 1.0; } class B : A { B(int n) : super(n, n + 1) {} } class D : B { D() : super(5) {} } D d; `${d.q} ${d.x + 0.5}`;",
			     "5 6.5", "its own base's fields first, each converted, under a base level");
			both("class M { int m = 2; } class A { int x = 1; } class B : M, A { B(int n) : A(n + 1), M(n) {} B() : A(9) {} } B b(5); B c; `${b.m} ${b.x} ${c.m} ${c.x}`;",
			     "5 6 2 9", "each base by its name");
			both("class A { array<int> xs; } class B : A { B(array<int>& v) : super(v) { xs.push(3); } } array<int> v = [1, 2]; B b(v); `${v.size()} ${b.xs.size()}`;", "2 3", "a container's copy");
			both("class A { private: int x = 3; public: int y = 2; int get() { return x; } void put(int v) { x = v; } } class B : A { B(const A& a) : super(a) {} B(shared_ptr<A> a) : super(a) {} } class E : A { int e = 1; } "
			     "A a; a.put(4); a.y = 7; B b(a); a.y = 8; E e; e.y = 6; B c(e); auto h = make_shared<A>(a); B d(h); h.y = 9; `${b.get()} ${b.y} ${c.y} ${d.y}`;", "4 7 6 8",
			     "a copy of an object of the class, a derived one's or a handle's");
			const std::string traced = "string log = \"\"; int note(string s, int v) { log = log + s + \";\"; return v; } "
			                           "class T { int t = 0; T(int n) { t = n; } T(const T& o) { t = o.t + 100; note(\"copy\", 0); } ~T() { note(`~T${t}`, 0); } } ";
			both(traced + "class A { T a; int x = note(\"A.x\", 1); } class B : A { int b = note(\"B.b\", 1); B(int n) : super(T(n)) { note(\"B()\", 0); } } void f() { B b(1); note(`${b.a.t}`, 0); } f(); log;",
			     "A.x;B.b;B();1;~T1;", "a temporary is the field");
			both(traced + "class A { T a; } class B : A { B(const A& a) : super(a) {} } void f() { A a(T(1)); log = \"\"; B b(a); note(`${b.a.t}`, 0); } f(); log;",
			     "copy;101;~T101;~T1;", "the copy runs its fields' copy constructors once");
		});

		test("an_initializer_list_a_level_cannot_honor_raises_at_every_level", [this]() {
			both("class P { int p = 1; } class B : P { B(var v) : super(v) {} } class C : B { C() : super(\"s\") {} } string r = \"made\"; try { C(); } catch (e) { r = to_string(e); } r;",
			     "Cannot assign string to field 'p' of P (declared int)", "an argument the field of a base without a constructor does not take");
			both("class P { private: int p = 1; } class B : P { B(var v) : super(v) {} } string r = \"made\"; try { B(1); } catch (e) { r = to_string(e); } r;",
			     "No constructor of 'P' takes (int)", "arguments to a base that is no aggregate");
			refused("class P { int p = 1; } class B : P { B() : super(1, 2) {} } B();", "too many initializers for 'P': it has 1 field, got 2",
			        "Too many initializers for 'P': it has 1 field, got 2", "more arguments than a base without a constructor has fields");
			refused("class P { int p = 1; } class M { int m = 1; } class B : M, P { B() : P(\"s\") {} } B();", "cannot assign 'string' to field 'p' declared 'int'",
			        "Cannot assign string to field 'p' of P (declared int)", "a second base named with an argument its field does not take");
			both("class B { B() : super() {} } class C : B { C() : super() {} } string r = \"made\"; try { C(); } catch (e) { r = to_string(e); } r;",
			     "Cannot call super() - class has no base class", "super() in a base-less base");
		});

		test("a_throw_at_any_level_destroys_what_it_constructed_in_reverse", [this]() {
			const std::string prelude = "string log = \"\"; int note(string s, int v) { log = log + s + \";\"; return v; } int at = 0; "
			                            "int boom(string where, int v) { if (at == v) { throw where; } return v; } string out = \"\"; ";
			both(prelude + "class A { int a = boom(\"A.a\", 1); A() { note(\"A()\", 0); boom(\"A()\", 2); } ~A() { note(\"~A\", 0); } } "
			     "class B : A { int b = boom(\"B.b\", 3); B(int x) : super() { note(\"B()\", 0); boom(\"B()\", 4); } ~B() { note(\"~B\", 0); } } "
			     "class C : B { int c = boom(\"C.c\", 5); C() : super(boom(\"C.super\", 6)) { note(\"C()\", 0); boom(\"C()\", 7); } ~C() { note(\"~C\", 0); } } "
			     "for (int i = 1; i <= 8; ++i) { at = i; log = \"\"; try { C c = C(); note(\"made\", 0); } catch (e) { log = `${log}!${e}`; } out = `${out}${i}:${log} `; } out;",
			     "1:!A.a 2:A();!A() 3:A();~A;!B.b 4:A();B();~A;!B() 5:A();B();~B;~A;!C.c 6:!C.super 7:A();B();C();~B;~A;!C() 8:A();B();C();made;~C;~B;~A; ",
			     "a three-level chain");
			both(prelude + "class P { int p = boom(\"P.p\", 1); ~P() { note(\"~P\", 0); } } class Q { int q = 0; Q() { boom(\"Q()\", 2); note(\"Q()\", 0); } ~Q() { note(\"~Q\", 0); } } "
			     "class M : P, Q { int m = boom(\"M.m\", 3); M() { note(\"M()\", 0); boom(\"M()\", 4); } ~M() { note(\"~M\", 0); } } "
			     "class D : M { D() : super() { note(\"D()\", 0); boom(\"D()\", 5); } ~D() { note(\"~D\", 0); } } "
			     "for (int i = 1; i <= 6; ++i) { at = i; log = \"\"; try { D d = D(); note(\"made\", 0); } catch (e) { log = `${log}!${e}`; } out = `${out}${i}:${log} `; } out;",
			     "1:!P.p 2:~P;!Q() 3:Q();~Q;~P;!M.m 4:Q();M();~Q;~P;!M() 5:Q();M();D();~M;~Q;~P;!D() 6:Q();M();D();made;~D;~M;~Q;~P; ",
			     "two bases under a base level");
		});

		test("a_reference_parameter_binds_the_callers_place_at_every_level", [this]() {
			both("int h = 1; class D { int d = 0; D(int& r) { r = r + 1; d = r; } } D x = D(h); [h, x.d];", "[2, 2]", "the class's own constructor");
			both("int g = 1; class A { int a = 0; A(int x) { a = x; } } class B : A { B(int& r) : super(r = r + 5) { r = r * 2; } } B b = B(g); [g, b.a];",
			     "[12, 6]", "the initializer list writes through the parameter");
			both("int k = 1; class P { int a = 0; P(int& x) { x = x + 10; a = x; } } class Q : P { int b = 0; Q(int& r) : super(r) { r = r + 1; b = r; } } "
			     "Q q = Q(k); [k, q.a, q.b];", "[12, 11, 12]", "a base level's parameter through super(r) from the class's own");
			both("int m = 5; class S { S(int& x) { x = x * 2; } } class T : S { T(int v) : super(m) {} } T(0); m;", "10", "a base level's parameter bound to a global");
			both("int n = 4; class G { int g = 0; G(int v) { g = v; } } class F : G { F(int& r) : super(r * 3) { r = 0; } } F x = F(n); [n, x.g];", "[0, 12]",
			     "an initializer-list argument reads the parameter");
			both("array<int> arr = [1, 2]; class D { int d = 0; D(int& r) { r = r + 1; d = r; } } D x = D(arr[1]); `${to_string(arr)} ${x.d}`;", "[1, 3] 3",
			     "an element place");
			both("int h = 1; class D { int d = 0; D(int& r) { r = r + 1; d = r; } } shared_ptr<D> p = new D(h); [h, p.d];", "[2, 2]", "a new expression");
			both("int f() { return 3; } class W { int w = 0; W(const int& c) { w = c; } } W(f()).w;", "3", "a const reference takes a temporary");
		});

		test("a_reference_parameter_without_a_place_raises", [this]() {
			// the checker sees this call and refuses it at load; a [[warn_mode]] region leaves it to the bind
			both("[[warn_mode]]; int f() { return 3; } class D { int d = 0; D(int& r) { r = r + 1; d = r; } } string s = \"made\"; try { D(f()); } catch (e) { s = to_string(e); } s;",
			     "Cannot pass non-lvalue to reference parameter 'r' of 'D'", "the class's own constructor");
			both("int f() { return 3; } class S { S(int& x) { x = x * 2; } } class U : S { U() : super(f()) {} } string s = \"made\"; try { U(); } catch (e) { s = to_string(e); } s;",
			     "Cannot pass non-lvalue to reference parameter 'x' of 'S'", "a base level's constructor");
		});

		test("every_construction_shape_agrees_across_the_backends", [this]() {
			const std::string note = "string log = \"\"; int note(string s, int v) { log = log + s + \";\"; return v; } ";
			const char* shapes[] = {
				"class P { int p = note(\"P\", 1); } class Q : P { int q = note(\"Q\", 2); } class R : Q { int r = note(\"R\", 3); } R x = R(); `${log}${x.p}${x.q}${x.r}`;",
				"class A { int a = 0; A(int v) { a = v; note(`A${v}`, 0); } A() : this(7) { note(\"A()\", 0); } } class B : A { B() : super() { note(\"B\", 0); } } B x = B(); `${log}${x.a}`;",
				"class L { int l = note(\"L\", 1); } class R { int r = 0; R(int v) { r = v; note(\"R\", 0); } } class M : L, R { int m = note(\"M\", 3); M() : R(5) {} } M x = M(); `${log}${x.l}${x.r}${x.m}`;",
				"class V { int v = id(); int id() { return 1; } V() {} } class W : V { int w = id(); int id() override { return 2; } W() {} } W x = W(); `${x.v}${x.w}`;",
				"class A { int a = 1; A() {} } class B : A { int b = a + 1; B() : super() {} } class C : B { int c = a + b; C() {} } C x = C(); `${x.a}${x.b}${x.c}`;",
				"class Inner { int i = note(\"I\", 4); Inner() {} } class Outer { Inner held = Inner(); int o = note(\"O\", 5); Outer() { note(\"O()\", 0); } } Outer x = Outer(); `${log}${x.held.i}${x.o}`;",
				"class Base { int seen = 0; Base() { Base other = Base(1); seen = other.seen + 1; } Base(int v) { seen = v * 10; } } Base x = Base(); x.seen;",
				"class T { int t = 0; T(int a, int b = 4) { t = a * 10 + b; } } class U : T { U(int k) : super(k) {} } U(4).t;",
				"class S { array<int> items = [1]; S(array<int> more) { more.push(2); items.push(more.size()); } } class D : S { D(array<int> a) : super(a) { a.push(7); items.push(a.size() * 10); } } array<int> keep = [5]; D x = D(keep); to_string(x.items) + to_string(keep);",
				"class K { var f = [this](int q) { return q + base; }; int base = 3; K() {} } K().f(4);",
				"class N { int n = 0; N(int v) { n = v; } } class O : N { O() : super(note(\"arg\", 6)) { note(\"O\", 0); } } O x = O(); `${log}${x.n}`;",
			};
			for (const char* shape : shapes) { both(note + shape, "", shape); }
		});

		test("an_initializer_runs_against_the_class_under_construction", [this]() {
			both("class G { int v = who(); int who() { return 1; } } class H : G { int who() override { return 2; } H() : super() {} } H().v;", "1",
			     "a virtual call in a base's field initializer");
			both("class I { int a = 3; int b = a * 2; I(int z) {} } I(0).b;", "6", "a field read in a later initializer");
		});

		test("an_initializer_that_raises_raises_as_before", [this]() {
			both("class T { int i = 7; int x = [1, 2][i]; T(int n) {} } string r = \"made\"; try { T(7); } catch (err) { r = to_string(err); } r;", "", "an index past the end in a field initializer");
			both("function fail(int n) -> int { throw \"no \" + to_string(n); } class U { int x = 0; U(int v) { x = v; } } class V : U { V(int n) : super(fail(n)) {} } "
			     "string r = \"made\"; try { V(4); } catch (err) { r = to_string(err); } r;", "no 4", "a throw in an initializer-list argument");
			refused("class W { int x = q; W(int n) {} } W(1).x;", "use of undeclared identifier 'q'", "Undefined variable 'q'", "an unknown name in a field initializer");
		});

		test("a_closure_in_an_initializer_list_keeps_the_level_environment", [this]() {
			both("class P { var g = null; P(var f) { g = f; } } class F : P { F(int n) : super([n](int q) { return q + n; }) {} } F(5).g(1);", "6",
			     "a lambda capturing a parameter");
		});

		test("an_argument_is_captured_where_the_level_takes_it", [this]() {
			both("class P { array<int> a = []; P(array<int> x) { x.push(1); a = x; } } class Q : P { array<int> keep = []; Q(array<int> y) : super(y) { keep = y; } } "
			     "auto q = Q([0]); to_string(q.a.size()) + \" \" + to_string(q.keep.size());", "", "a by-value argument to the base");
		});

		test("constructions_repeat_with_their_own_parameters", [this]() {
			both("class B0 { int s = 0; B0(int v) { s = v; } } class S : B0 { S(int k) : super(k * k) {} } int t = 0; for (int i = 0; i < 200; ++i) { t += S(i).s; } t;", "2646700", "two hundred constructions");
		});

		// C++ [class.base.init]: the bases construct first, then every field in declaration order whatever the list's order; a field
		// the list names takes that initializer, which reads the constructor's parameters, and skips its own
		test("a_member_initializer_list_initializes_fields_in_declaration_order", [this]() {
			const std::string note = "string log = \"\"; int note(string s, int v) { log = log + s; return v; } ";
			both(note + "class B { int b = note(\"b\", 1); B(int k) { note(\"B\", 0); } } "
			     "class C : B { int x = note(\"x\", 1); int y = note(\"y\", 2); int z = note(\"z\", 3); "
			     "C(int k) : z(note(\"Z\", k)), x(note(\"X\", k + 1)), super(note(\"S\", k)) { note(\"C\", 0); } } "
			     "C c = C(5); log + \" \" + to_string(c.x) + to_string(c.y) + to_string(c.z);", "SbBXyZC 625", "out of order, over a base");
			both("class N { string name; int n = 3; N(string s) : name(s + \"!\") {} N() : N(\"d\") {} } N().name + N(\"q\").name + to_string(N().n);", "d!q!3",
			     "a delegation names its target by the class's name");
			both("namespace ns { class N { int v; N(int k) : v(k) {} N() : N(3) {} } } ns::N().v;", "3", "a namespace's class delegates by its bare name");
			both("class P { int v = 1; int w = v * 10; P(int v) : w(v) {} } P(7).w;", "7", "a member initializer reads the parameter its own initializer cannot");
			both("class Q { int a = 2; int b; Q() : b(a + 1) {} } Q().b;", "3", "a member initializer reads a field declared above it");
			both("class R { int x; R(int v) : x{v} {} } R(4).x;", "4", "braces");
			both("class F { float f; string s; F(int k) : f(k), s('c') {} } to_string(F(2).f) + F(2).s;", "2.0c", "each value converts as a store to its field does");
		});

		test("each_level_reads_names_in_its_own_namespace", [this]() {
			const std::string space = "int go() { return 0; } namespace ns { int go() { return 7; } ";
			both(space + "class C { int z = go(); } } class H : ns::C { int y = go(); } `${H().z} ${H().y} ${ns::C().z} ${make_shared<H>().z}`;", "7 0 7 7",
			     "a base in a namespace under a class outside it");
			both("int go() { return 0; } class B { int g = go(); } namespace ns { int go() { return 7; } class C : B { int h = go(); } } class H : ns::C {} `${ns::C().g} ${ns::C().h} ${H().g} ${H().h}`;",
			     "0 7 0 7", "a base outside it under a class in the namespace");
			both(space + "class C { int z = go(); C(int k) { z += k + go(); } } } class H : ns::C { H() : super(go() + 1) {} } H().z;", "15", "a constructor's body, its arguments the derived class's");
			both(space + "class C { int z; C(int k) : z(go() + k) {} C() : this(go()) {} } } class H : ns::C {} H().z;", "14", "a delegation and an initializer list");
			both(space + "class C { int a = 1; int z = go(); } } class H : ns::C { int y = go(); } `${H{4}.a} ${H{4}.z} ${H{4}.y}`;", "4 7 0", "an aggregate");
			both(space + "class C { int z = go(); } } class H : ns::C { int y = go(); } `${from_json<ns::C>(\"{}\").z} ${from_json<H>(\"{}\").z} ${from_json<H>(\"{}\").y}`;", "7 7 0", "a load");
		});

		test("a_member_initializer_constructs_every_kind_of_field", [this]() {
			both("class V { int x; V(int a) { x = a; } } "
			     "class H { V v; array<int> xs; array<int> sized; math::vec2 p; map<string, int> m; shared_ptr<V> h; "
			     "H(int k) : v(k), xs{k, k + 1}, sized(2, k), p(1.0, 2.0), m({\"a\": k}), h(new V(k * 2)) {} } "
			     "H h = H(4); `${h.v.x} ${h.xs} ${h.sized} ${h.p} ${h.m[\"a\"]} ${h.h.x}`;", "4 [4, 5] [4, 4] (1.0, 2.0) 4 8",
			     "a class value with no default constructor, arrays, a math value, a map and a handle");
			both("class V { int x; V(int a) { x = a; } } class D { V v; D(int k) : v(k) {} D() : D(9) {} } D().v.x;", "9",
			     "a class value field every constructor initializes, one through its delegation");
			both("enum E { A, B } class P { int n = 3; } class H { shared_ptr<P> h; weak_ptr<P> w; function<int(int)> f; E e; math::ivec2 v; "
			     "H(shared_ptr<P> p) : h(p), w(p), f([](int x) { return x + 1; }), e(E::B), v(1, 2) {} } "
			     "auto p = make_shared<P>(); H o(p); `${o.h.n} ${o.w.lock().n} ${o.f(4)} ${o.e} ${o.v}`;", "3 3 5 B (1, 2)", "handles, a function, an enum and an int vector");
		});

		test("a_coroutines_handle_takes_the_one_it_is_given_as_an_assignment_would", [this]() {
			const std::string gen = "coroutine int gen(int n) { yield n; yield n + 1; } ";
			both(gen + "class H { coroutine<int> c; coroutine<int> d; H(coroutine<int> g) : c(g), d{gen(7)} {} } H h(gen(1)); `${h.c.next()} ${h.d.next()} ${h.c.next()}`;", "1 7 2",
			     "a field, from a parameter and from a call");
			both(gen + "class H { coroutine<int> c; coroutine<int> d; H() : c(), d(null) {} } H h; `${h.c} ${h.d}`;", "null null", "a field given nothing, and null");
			both(gen + "class Box<T> { T v; Box(T a) : v(a) {} } Box<coroutine<int>> b(gen(4)); b.v.next();", "4", "a generic's field");
			both(gen + "coroutine<int> a(gen(1)); coroutine<int> b{gen(5)}; coroutine<int> n{}; int go() { coroutine<int> c(gen(8)); return c.next(); } "
			           "`${a.next()} ${b.next()} ${n} ${go()}`;", "1 5 null 8", "a declaration");
			for (bool vm : {false, true}) {
				const std::string wrong = run(vm, gen + "class H { coroutine<int> c; H() : c(3) {} } H();");
				check(wrong.find("cannot assign 'int' to field 'c' declared 'coroutine<int>'") != std::string::npos, "a value that is no handle: " + wrong);
				const std::string two = run(vm, gen + "class H { coroutine<int> c; H() : c(gen(1), 2) {} } H();");
				check(two.find("field 'c' declared 'coroutine<int>' is initialized by one value, not 2") != std::string::npos, "two values: " + two);
			}
		});

		test("a_member_initializer_that_throws_destroys_what_was_initialized", [this]() {
			both("string log = \"\"; class M { string n; M(string s) { n = s; log = log + \"+\" + n; } ~M() { log = log + \"-\" + n; } } "
			     "class B { M bm = M(\"bm\"); B() {} ~B() { log = log + \"~B\"; } } int boom() { throw \"boom\"; } "
			     "class D : B { M a; M b; int c; D(bool fail) : b(M(\"b\")), a(M(\"a\")), c(fail ? boom() : 1) {} ~D() { log = log + \"~D\"; } } "
			     "{ D ok = D(false); } log = log + \"|\"; try { D bad = D(true); } catch (e) { log = log + \"!\" + e; } log;",
			     "+bm+a+b~D-b-a~B-bm|+bm+a+b-b-a~B-bm!boom", "the members and the base, in reverse, and a prvalue argument is the member itself");
		});

		test("an_initializer_list_names_each_field_or_base_once", [this]() {
			refused("class E { int x; int y; E() : x(1), x(2) {} } E();", "Class 'E' initializes field 'x' twice", "Class 'E' initializes field 'x' twice", "a field twice");
			refused("class E { int x; E() : nope(1) {} } E();", "Class 'E' has no base or field 'nope' to initialize", "Class 'E' has no base or field 'nope' to initialize",
			        "a name that is neither");
			refused("class E { int x; static int s = 0; E() : s(1) {} } E();", "Class 'E' cannot initialize static member 's' in a constructor's initializer list",
			        "Class 'E' cannot initialize static member 's' in a constructor's initializer list", "a static");
			refused("class E { int x; E(int k) : x(k) {} E() : this(1), x(2) {} } E();", "A constructor of 'E' that delegates names nothing else in its initializer list: remove 'x'",
			        "A constructor of 'E' that delegates names nothing else in its initializer list: remove 'x'", "a delegation beside a field");
			refused("class E { int x; E() : x(\"s\") {} } E();", "cannot assign 'string' to field 'x' declared 'int'", "Cannot assign string to field 'x' of E (declared int)",
			        "a value the field refuses");
		});

		// class_definition's own answer beside what a construction from one object of the class does: neither backend is the other's oracle here,
		// the rule is one they share
		test("a_class_says_whether_one_object_of_it_takes_the_implicit_copy", [this]() {
			const std::string classes = R"(
				string log = "";
				class Base { int b = 1; }
				class None { int x = 1; array<int> a; }
				class Many : Base { int x = 1; Many() {} Many(var v) { log += "var;"; } Many(const Base& b, int k = 0) { log += "base;"; } Many(float f) { log += "float;"; } }
				class Derived : Many { int y = 2; }
				class Own { int x = 1; Own() {} Own(const Own& o) { log += "own;"; x = o.x; } }
				class OwnValue { int x = 1; OwnValue() {} OwnValue(OwnValue& o, int k = 5) { log += "own;"; x = o.x; } }
				class OfOwn : Own { int z = 3; }
				class HoldsOwn { Own o; int x = 1; HoldsOwn() {} }
				nocopy class Fixed { int x = 3; }
				class OfFixed : Fixed { int y = 1; }
				class HoldsFixed { Fixed p; int n = 1; HoldsFixed() {} HoldsFixed(int k) { n = k; } }
				class HoldsFixedDeep { HoldsFixed h; int m = 2; }
				class HandleToFixed { shared_ptr<Fixed> p; int n = 1; HandleToFixed() {} }
				class Node { int x = 1; array<Node> kids; Node() {} }
			)";
			const std::string refusal = "Cannot copy an instance of nocopy class 'Fixed': hold it by reference (auto&/var&) or share it (shared_ptr)";
			struct row { const char* name; bool picks; std::string made; };
			const std::vector<row> rows{
				{"Base", true, ""}, {"None", true, ""}, {"Many", true, ""}, {"Derived", true, ""}, {"Own", false, "own;"}, {"OwnValue", false, "own;"}, {"OfOwn", true, "own;"},
				{"HoldsOwn", true, "own;"}, {"HoldsFixed", false, refusal}, {"HoldsFixedDeep", false, refusal}, {"HandleToFixed", true, ""}, {"Node", true, ""},
			};
			for (const row& r : rows) {
				const std::string name = r.name;
				both(classes + "string made() { " + name + " a; try { " + name + " b(a); return log; } catch (e) { return to_string(e); } } made();", r.made, name + " from one object of it");
			}
			for (bool vm : {false, true}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->execute(classes);
				const auto picks = [&](const std::string& name) {
					const auto cls = detail::engine_access::get_class_definition(*e, name);
					return cls && cls->is_script_class() && static_cast<const script_class_definition&>(*cls).picks_implicit_copy();
				};
				for (const row& r : rows) { check_eq(r.picks, picks(r.name), std::string(r.name) + " picks the implicit copy"); }
				check_eq(false, picks("Fixed"), "a nocopy class");
				check_eq(false, picks("OfFixed"), "a class over a nocopy class");
				e->execute("class None { int x = 1; None() {} None(const None& o) { x = o.x + 1; } }");
				check_eq(false, picks("None"), "a copy constructor gained by a reload");
				e->execute("class None { int x = 1; }");
				check_eq(true, picks("None"), "and lost again");
			}
		});

		test("a_copy_constructor_with_further_defaulted_parameters_builds_every_copy", [this]() {
			const auto places = [](const std::string& constructor) {
				return R"JAI(
					string log = ""; string text = "";
					class D { int x = 0; D() {} D(int a) : x(a) {} )JAI" + constructor + R"JAI( }
					class S : D { int z = 3; }
					class H { D d; int n = 1; void put(const D& a) { d = a; } }
					class M { D d; M(const D& a) : d(a) {} }
					D top(1);
					D global_one() { return top; } D member_of(H& h) { return h.d; } D parameter(D p) { return p; } D local() { D l(2); return l; }
					void by_value(D p) { log += "|"; } void step(string n, int x) { text += `${n} ${log} ${x}; `; log = ""; }
					void run() {
						D a(1); D b = a; step("declaration", b.x); D c(a); step("construction", c.x); D c2{a}; step("braces", c2.x); by_value(a); step("parameter", 0); by_value(D(1)); step("temporary", 0);
						S s; S t = s; step("derived", t.x); H h; H g = h; step("a field's object", g.d.x); h.d = a; h.put(a); step("assignment", h.d.x);
						D r = global_one(); step("returned global", r.x); r = member_of(h); step("returned member", r.x); D q = parameter(a); step("returned parameter", q.x); D l = local(); step("returned local", l.x);
						array<D> xs = [a, a]; step("literal", xs[1].x); xs.push(a); step("push", xs[2].x); auto ys = xs; step("array", ys[0].x); for (D e : xs) { } step("range-for", 0);
						map<string, D> m = {"k": a}; m["j"] = a; step("map", m["j"].x); auto f = [a]() { return a.x; }; step("capture", f());
						auto p = make_shared<D>(a); step("make_shared", p.x); auto w = new D(a); step("new", w.x); M mm(a); step("list", mm.d.x); var v = a; step("var", v.x); D z = p; step("handle", z.x);
					}
					run(); run(); text;
				)JAI";
			};
			const std::string pass = "declaration c 6; construction c 6; braces c 6; parameter c| 0; temporary | 0; derived c 5; a field's object c 5; assignment  1; returned global c 6; "
			                         "returned member c 6; returned parameter cc 11; returned local  2; literal cc 6; push c 6; array ccc 11; range-for ccc 0; map cc 6; capture c 6; make_shared c 6; "
			                         "new c 6; list c 6; var c 6; handle c 11; ";
			both(places("D(const D& o) : x(o.x + 5) { log += \"c\"; }"), pass + pass, "one parameter");
			both(places("D(const D& o, int k = 5, string s = \"c\") : x(o.x + k) { log += s; }"), pass + pass, "two more with defaults");
			both(R"JAI(
				class W { int x = 0; int seen = 0; W() {} W(W& o, int k = 5) { x = o.x + k; o.seen += 1; } }
				class Two { int x = 1; Two() {} Two(const Two& o, float k) { x = 100; } }
				class Pick { int x = 0; Pick() {} Pick(const Pick& o, int k = 5) { x = o.x + 100; } Pick(const Pick& o) { x = o.x + 1; } }
				int calls = 0; int step() { calls += 1; return calls * 10; }
				class Late { int x = 0; Late() {} Late(const Late& o, int k = step()) { x = o.x + k; } }
				class Auto { auto n; Auto() : n(1) {} Auto(const Auto& o, int k = 5) : n(o.n) {} }
				class Base { int b = 0; Base() {} Base(const Base& o, int k = 7) { b = o.b + k; } } class Mid : Base { int m = 1; } class Own : Base { Own() {} Own(const Own& o) : Base(o) {} }
				string run() { W w; W w2 = w; array<W> ws = [w]; Two t; Two t2 = t; Pick p; Pick p2 = p; Pick p3(p); Late l; Late l2 = l; Late l3 = l2; Auto a; Auto a2 = a; Mid m; Mid m2 = m; Own o; Own o2 = o;
					return `${w2.x} ${w.seen} ${ws[0].x} | ${t2.x} | ${p2.x} ${p3.x} | ${l2.x} ${l3.x} ${calls} | ${a2.n} | ${m2.b} ${m2.m} ${o2.b}`; }
				run();
			)JAI", "5 2 5 | 1 | 1 1 | 10 30 2 | 1 | 7 1 7", "T&, one that needs a second argument, two of them, a default that runs, an auto member and a base's");
		});
	}
};

}

using construction_scope_tests = jai::foundry::tests::construction_scope_tests;
FOUNDRY_REGISTER(construction_scope_tests)
