// An enum declared in a function or a block is a type of its own, named for its function (docs/site/guide/11-kitchen-sink.html
// "Enums"): it shares nothing with a program-scope enum, or another function's, of the same name
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include "../case_table.hpp"
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class local_enum_tests : public suite {
public:
	local_enum_tests() : suite("Local Enums") {}

	static std::string run(const std::string& script, bool proofs = true, uint32_t miss_every = 0) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->type_proofs(proofs);
		if (miss_every != 0) { e->cells_miss_every(miss_every); }
		try { return e->execute(script).to_string(); }
		catch (const static_check_error& err) { return std::string(err.what()); }
		catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
	}

	// The script's value, with the checker's proofs and without, and under the lever where the build has it
	void gives(const std::string& expected, const std::string& script) {
		check_eq(expected, run(script), script);
		check_eq(expected, run(script, false), "no proofs: " + script);
		if (engine::miss_injection_available()) { check_eq(expected, run(script, true, 1), "miss 1: " + script); }
	}

	void refuses(const std::string& text, const std::string& script) {
		for (const bool proofs : {true, false}) {
			const std::string message = run(script, proofs);
			check_true(message.find(text) != std::string::npos, script + " -> " + message);
		}
	}

	void forge_tests() override {
		test("a_local_enum_is_named_for_its_function", [this]() {
			gives("f().Kind", R"JAI(function f() -> string { enum Kind { p, q } return reflect::type_of(Kind.q); } f();)JAI");
			gives("f().Kind f().Kind Kind", R"JAI(enum Kind { a, b, c }
function f() -> string { enum Kind { p, q } Kind held = Kind.q; return reflect::type_of(held) + " " + reflect::type_of(cast<Kind>(1)); }
f() + " " + reflect::type_of(Kind.b);)JAI");
			gives("C::m().Kind", R"JAI(class C { function m() -> string { enum Kind { p, q } return reflect::type_of(Kind.q); } } C c; c.m();)JAI");
			gives("ns::f().Kind ns::D::m().Kind", R"JAI(namespace ns {
	function f() -> string { enum Kind { p, q } return reflect::type_of(Kind.q); }
	class D { function m() -> string { enum Kind { p, q } return reflect::type_of(Kind.q); } }
}
ns::D d;
ns::f() + " " + d.m();)JAI");
			gives("f().K f().K#2", R"JAI(function f() -> string { string o = ""; { enum K { a } o += reflect::type_of(K.a); } { enum K { b, c } o += " " + reflect::type_of(K.c); } return o; } f();)JAI");
			gives("f().K 1", R"JAI(function f() -> string { function inner() -> string { enum K { a, b } return reflect::type_of(K.b) + " " + to_string(K.b + 0); } return inner(); } f();)JAI");
			gives("f().K1", R"JAI(function f() -> string { enum K { a, b } auto g = [&]() { return reflect::type_of(K.b) + to_string(K.b + 0); }; return g(); } f();)JAI");
			gives("{}.Color {}.Color#2 {}.Mode", R"JAI(string out = "";
{ enum Color { one, two } out += reflect::type_of(Color.two); }
{ enum Color { red } out += " " + reflect::type_of(Color.red); }
auto g = []() { enum Mode { off, on } return reflect::type_of(Mode.on); };
out + " " + g();)JAI");
		});

		test("a_lambda_reads_a_local_enum_whatever_it_captures_by", [this]() {
			// a capture of the enum's name is the enum: a copying capture keeps its value table an enum's, as a reference does
			gives("cb a f().Kind b", R"JAI(function f() -> string {
	enum Kind { a, b, c }
	auto by_copy = [=]() { return to_string(Kind.c) + to_string(Kind::b); };
	auto named = [Kind]() { return to_string(Kind.a); };
	auto typed = [=]() { Kind k = Kind.c; return reflect::type_of(k); };
	auto by_ref = [&]() { return to_string(Kind.b); };
	return by_copy() + " " + named() + " " + typed() + " " + by_ref();
}
f();)JAI");
		});

		test("a_generic_functions_instances_each_declare_their_own", [this]() {
			gives("pick<int>().Kind pick<string>().Kind", R"JAI(function pick<T>(T x) -> string { enum Kind { p, q } return reflect::type_of(Kind.q); }
pick<int>(1) + " " + pick<string>("s");)JAI");
			// a value of one instance's enum is no value of the other's: the second instance's slot refuses it
			refuses("made<int>().Kind", R"JAI(function made<T>(T x, var other) -> var { enum Kind { p, q } if (other != null) { Kind mine = other; } return Kind.q; }
var first = made<int>(1, null);
made<string>("s", first);)JAI");
		});

		test("a_program_enum_keeps_its_values_beside_a_local_one_of_its_name", [this]() {
			// on a shared type the program's cast<Kind>(2) raised once local_y() had run, and inside() admitted nothing past 1
			gives("1 2 2 | Cannot cast 2 to 'inside().Kind': not one of its values", R"JAI(enum Kind { a, b, c }
function local_y() -> int { enum Kind { x, y } return Kind::y + 0; }
function inside() -> string { enum Kind { x, y } try { return to_string(cast<Kind>(2) + 0); } catch (e) { return to_string(e); } }
Kind held = Kind.c;
string out = to_string(local_y());
out += " " + to_string(cast<Kind>(2) + 0);
Kind again = held;
out += " " + to_string(again + 0) + " | " + inside();
out;)JAI");
			gives("5 2 3", R"JAI(enum Kind { a, b, c }
function before() -> int { int n = Kind::c + 0; enum Kind { x, y, z, w } return n + Kind::w; }
function after_block() -> int { { enum Kind { x, y } } return Kind::c + 0; }
function both() -> int { enum Kind { x, y } return ::Kind.c + Kind.y; }
to_string(before()) + " " + to_string(after_block()) + " " + to_string(both());)JAI");
		});

		test("two_functions_local_enums_of_one_name_are_two_types", [this]() {
			gives("2 raised first().State true", R"JAI(function first() -> var { enum State { idle, run } return State.run; }
function second(var v) -> string { enum State { off, on, standby } string o = to_string(cast<State>(2) + 0); try { State s = v; o += " admitted"; } catch (e) { o += " raised"; } return o; }
var kept = first();
second(kept) + " " + reflect::type_of(kept) + " " + to_string(first() == kept);)JAI");
			refuses("second().State", R"JAI(function first() -> var { enum State { idle, run } return State.run; }
function second(var v) -> int { enum State { off, on, standby } State s = v; return s + 0; }
second(first());)JAI");
		});

		test("a_local_enums_value_does_not_enter_a_slot_of_another_enum_of_its_name", [this]() {
			refuses("cannot pass 'f().Kind' to 'k' declared 'Kind'", R"JAI(enum Kind { a, b, c }
function take(Kind k) -> int { return k + 0; }
function f() -> int { enum Kind { x, y } return take(Kind.y); }
f();)JAI");
			refuses("f().Kind", R"JAI(enum Kind { a, b, c }
function f() -> var { enum Kind { x, y } return Kind.y; }
var v = f();
Kind k = v;
k + 0;)JAI");
			// == between two enums compares their numbers, a local one's too
			gives("true false", R"JAI(enum Kind { a, b, c }
function f() -> var { enum Kind { x, y } return Kind.y; }
to_string(f() == Kind.b) + " " + to_string(f() == Kind.c);)JAI");
		});

		test("the_checker_reads_each_spelling_as_the_enum_in_scope", [this]() {
			refuses("no value 'c' in enum 'f().Kind'", R"JAI(enum Kind { a, b, c } function f() -> int { enum Kind { x, y } return Kind::c + 0; } f();)JAI");
			refuses("no value 'y' in enum 'Kind'", R"JAI(enum Kind { a, b, c } function f() -> int { enum Kind { x, y } return Kind::y + 0; } f() + Kind::y;)JAI");
			gives("y 8 2 1", R"JAI(enum Kind { a, b, c }
class Box { int Kind = 7; }
function name_of() -> string { enum Kind { x, y } Kind k = Kind.y; switch (k) { case Kind.x: return "x"; case Kind.y: return "y"; } return "?"; }
function member() -> int { enum Kind { x, y } Box b; return b.Kind + Kind.y; }
function held() -> int { enum Kind { x, y } array<Kind> ks = [Kind.x, Kind.y]; map<Kind, int> cost; cost[Kind.y] = 2; return cost[ks[1]]; }
function keyed() -> int { enum Kind { x, y } var m = {Kind: 1}; return m["Kind"]; }
name_of() + " " + to_string(member()) + " " + to_string(held()) + " " + to_string(keyed());)JAI");
			gives("f().Kind f().Kind", R"JAI(enum Kind { a, b, c }
function f() -> string { enum Kind { x, y } auto v = Kind.y; var w = Kind.x; return reflect::type_of(v) + " " + reflect::type_of(w); }
f();)JAI");
		});

		test("one_type_across_activations_a_coroutine_and_a_call_in_a_loop", [this]() {
			gives("rec().Kind 1", R"JAI(function rec(int n) -> var { enum Kind { a, b } if (n == 0) { return Kind.b; } var v = rec(n - 1); Kind same = v; return same; }
reflect::type_of(rec(3)) + " " + to_string(rec(3) + 0);)JAI");
			gives("steps().Step0steps().Step1", R"JAI(coroutine var steps() { enum Step { one, two } yield Step.one; yield Step.two; return null; }
string out = "";
for (auto s : steps()) { out += reflect::type_of(s) + to_string(s + 0); }
out;)JAI");
			// a small function that declares one, called in a loop: the call stays a call (a body that declares an enum is not grafted:
			// in the loop's region leaf() is `call; land` beside a grafted twin), so every call runs its declaration and gives its own
			// enum's value. A graft that took such a body would have to keep the clone's names on the function's type
			gives("50 kind().Bit", R"JAI(function leaf(int i) -> int { enum Bit { off, on } return i % 2 == 0 ? Bit.on + 0 : Bit.off + 0; }
function kind() -> var { enum Bit { off, on } return Bit.on; }
function drive() -> int { int t = 0; for (int i = 0; i < 100; i++) { t += leaf(i); } return t; }
function last() -> var { var v = null; for (int i = 0; i < 3; i++) { v = kind(); } return v; }
to_string(drive()) + " " + reflect::type_of(last());)JAI");
		});

		// the name is the enum's where the enum is the nearest that has it, in a type and before :: whatever else has it
		test("a_body_and_a_block_read_the_name_as_the_scope_they_stand_in_does", [this]() {
			struct row { std::string what, expected, program, code; };
			const std::vector<row> rows = {
				{ "two enums' initializers", "2 3", "", "enum K { a = 1, b = K::a + 1, c = b + 1 } print(`${K::b:d} ${K::c:d}`);" },
				{ "a variable in an inner block", "5\n1\n5", "", "enum K { a = 1 } { int K = 5; print(K); print(`${K::a:d}`); K += 0; print(`${K}`); }" },
				{ "a variable in the same block, after", "ERROR redeclaration of 'K' in the same scope", "", "enum K { a = 1 } int K = 5; print(K);" },
				{ "a variable in the same block, before", "ERROR redeclaration of 'K' in the same scope", "", "int K = 5; enum K { a = 1 } print(K);" },
				{ "a variable of the block around", "1\n5", "", "int K = 5; { enum K { a = 1 } print(`${K::a:d}`); } print(K);" },
				{ "a function in an inner block", "4\n1", "", "enum K { a = 1 } { int K() { return 4; } print(K()); print(`${K::a:d}`); }" },
				{ "a function in the same block", "ERROR 'K' is an enum", "", "enum K { a = 1 } int K() { return 4; } print(K());" },
				{ "a function in the same block, before", "ERROR redeclaration of 'K' in the same scope", "", "int K() { return 4; } enum K { a = 1 } print(`${K::a:d}`);" },
				{ "two of the name in one block", "ERROR redeclaration of 'K' in the same scope", "", "enum K { a = 1 } enum K { b = 2 } print(`${K::b:d}`);" },
				{ "two of the name in two blocks", "1\n2", "", "{ enum K { a = 1 } print(`${K::a:d}`); } { enum K { b = 2 } print(`${K::b:d}`); }" },
				{ "read before it is declared", "1\n99", "enum K { a = 1 }", "print(`${K::a:d}`); enum K { a = 99 } print(`${K::a:d}`);" },
				{ "a class's field of the program's", "1\n99", "enum K { a = 1 } class C { K k = K::a; }", "enum K { a = 99 } C c; c.k = ::K::a; print(`${c.k:d}`); print(`${K::a:d}`);" },
				{ "a parameter of the name", "1 9", "", "enum K { a = 1 } auto f = (int K) => K; print(`${K::a:d} ${f(9)}`);" },
				{ "a parameter of its type and name", "1", "", "enum K { a = 1 } int f(K K) { return K + 0; } print(f(K::a));" },
				{ "its table by the dot, captured", "1 1", "", "enum K { a = 1 } auto f = [K]() { return K.a + 0; }; auto g = [&]() { return K.a + 0; }; print(`${f()} ${g()}`);" },
				{ "a lambda that names it with ::", "1", "", "enum K { a = 1 } auto f = []() { return K::a + 0; }; print(f());" },
				{ "a range-for over it", "a b ", "", "enum K { a, b } string o = \"\"; for (K k : K) { o += `${k} `; } print(o);" },
				{ "a generic's argument", "a 1", "", "enum K { a = 1 } array<K> xs = [K::a]; print(`${cast<K>(1)} ${xs.size()}`);" },
				{ "a generic's own beside its argument of the name", "19", "enum K { a = 1 } function g<T>() -> int { enum K { a = 9 } return (T::a + 0) * 10 + K::a; }", "print(g<K>());" },
				{ "a generic's own beside this block's as its argument", "59", "function g<T>() -> int { enum K { a = 9 } return (T::a + 0) * 10 + K::a; }", "enum K { a = 5 } print(g<K>());" },
				{ "this block's as a function's argument, written and deduced", "5 a true", "function g<T>() -> int { T x = T::a; return x + 0; } function h<T>(T x) -> string { return `${x} ${x == T::a}`; }", "enum K { a = 5 } print(`${g<K>()} ${h(K::a)}`);" },
				{ "this block's as a class's argument", "a b 1", "class Box<T> { T v; array<T> all = [T::b]; }", "enum K { a = 5, b } Box<K> b; string o = `${b.v} `; b.v = K::b; print(`${o}${b.v} ${b.all.size()}`);" },
				{ "an int in such a class's field", "ERROR cannot assign 'int' to field 'v' declared", "class Box<T> { T v; }", "enum K { a = 5 } Box<K> b; b.v = 7;" },
				{ "a value this block's has not", "ERROR no value 'z' in enum", "function g<T>() -> int { return T::z + 0; }", "enum K { a = 5 } print(g<K>());" },
				{ "a generic's own beside its parameter of that type", "1 9", "enum K { a = 1 } function g<T>(T x) -> string { enum K { a = 9 } T y = x; return `${y:d} ${K::a:d}`; }", "print(g(K::a));" },
				{ "a map literal's bare key", "1", "", "enum K { a = 1 } var m = {K: 1}; print(m[\"K\"]);" },
				{ "a map literal's enum key", "4", "", "enum K { a = 1 } var m = {K::a: 4, K.a: 4}; print(m[K::a]);" },
				{ "a field and a method of the name", "3 4", "class C { int K = 3; int k2() { return K; } }", "enum K { a = 1 } C c; c.K += 0; print(`${c.K} ${c.k2() + 1}`);" },
				{ "the program's by ::K", "1 99", "enum K { a = 1 }", "enum K { a = 99 } print(`${::K::a:d} ${K::a:d}`);" },
				{ "a catch", "c 1", "", "enum K { a = 1 } try { throw K::a; } catch (K e) { print(`c ${e:d}`); }" },
				{ "a switch", "one", "", "enum K { a = 1, b } K k = K::a; switch (k) { case K::a: { print(\"one\"); } case K::b: { print(\"two\"); } }" },
				{ "shown by debug::locals", "{\"K\": 5}", "", "enum K { a = 1 } { int K = 5; print(debug::locals()); }" },
				{ "captured, shown by debug::locals", "{\"z\": 2}\n{\"z\": 2}", "", "enum K { a = 1 } auto f = [K]() { int z = 2; K.a; print(debug::locals()); }; f(); auto g = [&]() { int z = 2; K.a; print(debug::locals()); }; g();" },
			};
			for (const auto& [what, expected, program, code] : rows) {
				check_outputs(std::vector<std::pair<std::string, std::string>>{ { program + " void run() { " + code + " } run();", expected }, { program + " { " + code + " }", expected } }, "", true);
			}
		});

		// the instance stands at program scope, and its argument is the type of the body the call stands in
		test("a_generic_takes_the_enum_of_any_body", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{ "class C { int m() { enum K { a = 5 } return g<K>(); } static int s() { enum K { a = 6 } return g<K>(); } } C c; print(c.m()); print(C::s());", "5\n6" },
				{ "namespace N { int run() { enum K { a = 5 } return g<K>(); } class C { int m() { enum K { a = 6 } return g<K>(); } } } print(N::run()); print(N::C().m());", "5\n6" },
				{ "auto f = []() { enum K { a = 5 } return g<K>(); }; print(f());", "5" },
				{ "function h<T>() -> int { enum K { a = 5 } return g<K>(); } print(h<int>());", "5" },
				{ "class C { int m<T>() { enum K { a = 5 } return g<K>(); } } C c; print(c.m<int>());", "5" },
				{ "void one() { enum K { a = 5 } print(g<K>()); } void two() { enum K { a = 6 } print(g<K>()); } one(); two();", "5\n6" },
				{ "enum K { a = 1 } void run() { enum K { a = 5 } print(g<K>()); } run(); print(g<K>());", "5\n1" },
				{ "class Box<T> { T v; } function h<T>(T x) -> string { return `${x.v}`; } class C { void m() { enum K { a = 5 } Box<K> b; print(h<Box<K>>(b)); print(h(b)); } } C().m();", "a\na" },
			}, "function g<T>() -> int { return T::a + 0; } ", true);
		});

		test("a_generic_classs_static_reads_the_enum_it_is_given", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{ "enum K { a = 5 } print(Box<K>::v, Box<K>::n);", "a6" },   // declared below the generic, above its use
				{ "namespace N { enum K { a = 5 } } print(Box<N::K>::v, Box<N::K>::n);", "a6" },
				{ "namespace N { enum K { a = 5 } class B { static int v = Box<K>::n; } } print(N::B::v);", "6" },
				{ "class C { enum K { a = 5 } static int s = Box<K>::n; } print(Box<C::K>::v, C::s);", "a6" },
				{ "void run() { enum K { a = 5 } print(Box<K>::v, Box<K>::n); } run(); run();", "a6\na6" },
				{ "class C { int m() { enum K { a = 5 } return Box<K>::n; } } print(C().m());", "6" },
				{ "{ enum K { a = 5 } print(Box<K>::v, Box<K>::n); }", "a6" },
				{ "auto f = []() { enum K { a = 5 } return Box<K>::n; }; print(f());", "6" },
				{ "class D { static int a = 5; } print(Box<D>::v, Box<D>::n);", "56" },
				{ "enum K { a = 5 } class S : Box<K> { } print(S::v, S::n);", "a6" },
				{ "enum K { a = 5 } class G { T m<T>() { return Box<T>::v; } } print(G().m<K>());", "a" },
				{ "void f() { print(Box<K>::n); } try { f(); } catch (e) { print(e); } enum K { a = 5 } f();", "'Box<K>' is not declared yet: it waits for 'K'\n6" },
				{ "void f() { Box<K>::n = 3; print(Box<K>::n); } try { f(); } catch (e) { print(e); } enum K { a = 5 } f();", "'Box<K>' is not declared yet: it waits for 'K'\n3" },
				{ "void f() { Box<K>::n += 1; print(Box<K>::n); } try { f(); } catch (e) { print(e); } class K { static int a = 5; } f();", "'Box<K>' is not declared yet: it waits for 'K'\n7" },
				{ "void f() { int& r = Box<K>::n; print(r, Box<K>::g()); } try { f(); } catch (e) { print(e); } class K { static int a = 5; } f();", "'Box<K>' is not declared yet: it waits for 'K'\n67" },
			}, "class Box<T> { static auto v = T::a; static int n = T::a + 1; static int g() { return 7; } } ", true);
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{ "class Box<T> { static T v; } enum K { a, b } print(Box<K>::v);", "a" },
				{ "class Box<T> { static array<T> all = [T::a, T::b]; } enum K { a, b } print(Box<K>::all);", "[a, b]" },
				{ "class Box<T> { static const int n = T::b; } enum K { a, b = 4 } print(Box<K>::n);", "4" },
				{ "class Box<T> { static function<int(T)> n = [](T k) -> int { return k + T::b; }; } enum K { a, b = 4 } print(Box<K>::n(K::b));", "8" },
				{ "class Two<A, B> { static int n = A::a + B::a; } enum K { a = 1 } class C { static int a = 2; } enum J { a = 4 } print(Two<K, C>::n, Two<C, J>::n, Two<K, J>::n);", "365" },
			}, "", true);
			auto e = make_engine();   // an earlier unit's enum
			e->execute("enum K { a = 5 } class Box<T> { static int n = T::a + 1; }");
			check_eq((int64_t)6, e->execute("Box<K>::n;").as_int());
		});

		test("a_units_variable_and_its_enum_have_two_names", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{ "int K = 5; enum K { a = 1 } print(K);", "ERROR <script>:1:17: error: redeclaration of 'K' in the same scope (declared at 1:5)" },
				{ "enum K { a = 1 } int K = 5; print(K);", "ERROR <script>:1:22: error: redeclaration of 'K' in the same scope (declared at 1:6)" },
				{ "inline int K = 5; enum K { a = 1 } print(K::a);", "ERROR redeclaration of 'K' in the same scope" },
				{ "auto [K, z] = [1, 2]; enum K { a = 1 } print(K);", "ERROR redeclaration of 'K' in the same scope" },
				{ "enum K { a = 1 } { int K = 5; print(K); } print(K::a); void f(int K) { print(K); } f(6);", "5\na\n6" },
			}, "", true);
			auto e = make_engine();   // a later unit declares the name again
			e->execute("int K = 5;");
			check_eq(std::string("a"), e->execute("enum K { a = 1 } `${K::a}`;").as_string());
			check_eq((int64_t)6, e->execute("int K = 6; K;").as_int());
		});

		test("a_reload_of_the_function_keeps_its_enums_type", [this]() {
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("function f() -> var { enum Kind { a, b } return Kind.b; } var kept = f();");
				const type_info* before = e->execute("kept").get_type_info().get();
				e->execute("function f() -> var { enum Kind { b, a, c } return Kind.b; } var again = f();");
				check_true(before == e->execute("again").get_type_info().get(), "the value a reloaded f makes carries the type the old value has");
				check_eq(std::string("f().Kind f().Kind 1 0 false"), e->execute("reflect::type_of(kept) + \" \" + reflect::type_of(f()) + \" \" + to_string(kept + 0) + \" \" + to_string(f() + 0) + \" \" + to_string(kept == f());").to_string());
			}
		});
	}
};

}

using local_enum_tests = jai::foundry::tests::local_enum_tests;
FOUNDRY_REGISTER(local_enum_tests)
