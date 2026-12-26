// A bare name in a function body means what the text around the function says (C++ unqualified lookup): a function written at program
// scope reads the program's names (x = 5) whoever calls it, and no calling context's binding of the name (9) reaches it: not a namespace
// function's variable, not a scoped include's, not a nested function of the caller. A function declared in a body reads that body's
// scope while the body lives. A graft must read what the call it replaces reads, so these rows are also the rule for where a graft may
// name the program's binding directly. Every row runs on the interpreter, the vm and vm-reference.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class lexical_name_tests : public suite {
public:
	lexical_name_tests() : suite("Lexical Names") {}

	enum class mode { interp, vm, vm_reference };

	static std::string run_on(mode m, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// a file that declares `int x = 9;`, for the include rows
	static std::string include_file() {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / "jai_lexical_names_inc_x.jai";
		std::ofstream(p, std::ios::binary | std::ios::trunc) << "int x = 9;\n";
		return p.generic_string();
	}

	void rows(const std::string& script, const std::string& expected, const std::string& what) {
		check_eq(expected, run_on(mode::interp, script), what + ": the interpreter");
		check_eq(expected, run_on(mode::vm, script), what + ": the vm");
		check_eq(expected, run_on(mode::vm_reference, script), what + ": vm-reference");
	}

	static constexpr const char* k_head = R"JAI(
int x = 5;
function callee() -> int { array<int> keep = [x]; return keep[0]; }
function helper() -> int { return callee(); }
string OUT = "";
function row(string label, int v) { OUT += label + " " + to_string(v) + ";"; }
)JAI";

	void forge_tests() override {
		test("the_calling_frame", [this]() {
			// a field, an inherited field, a static, a getter, a namespace function's variable, a local, a captured local and a parameter of
			// the name do not reach the callee
			const std::string script = std::string(k_head) + R"JAI(
class Field { public: int x = 9; int m() { return callee(); } }
class Base { public: int x = 9; }
class Derived : Base { public: int m() { return callee(); } }
class Stat { public: static int x = 9; int m() { return callee(); } }
class Getter { public: int _get_x() { return 9; } int m() { return callee(); } }
namespace shop { int x = 9; function inner() -> int { return callee(); } }
function local() -> int { int x = 9; return callee(); }
function lam_value() -> int { int x = 9; auto l = [x]() { return callee() + x * 0; }; return l(); }
function lam_ref() -> int { int x = 9; auto l = [&x]() { return callee() + x * 0; }; return l(); }
function param(int x) -> int { return callee(); }
function run() {
	Field f = Field(); Derived d = Derived(); Stat s = Stat(); Getter g = Getter();
	row("field", f.m()); row("inherited", d.m()); row("static", s.m()); row("getter", g.m());
	row("namespace", shop::inner());
	row("local", local()); row("lambda by value", lam_value()); row("lambda by reference", lam_ref()); row("parameter", param(9));
}
run();
OUT;
)JAI";
			rows(script, "field 5;inherited 5;static 5;getter 5;namespace 5;local 5;lambda by value 5;lambda by reference 5;parameter 5;", "the calling frame");
		});

		test("two_frames_up", [this]() {
			// a namespace function's variable and a scoped include's reach no callee through a helper, a [] lambda or a method
			const std::string script = std::string(k_head) + "string P = \"" + include_file() + "\";\n" + R"JAI(
class K { public: int m() { return callee(); } }
K OBJ = K();
namespace shop { int x = 9; function via_method() -> int { return OBJ.m(); } function via_helper() -> int { return helper(); } function via_lambda() -> int { auto l = []() { return callee(); }; return l(); } }
function inc_via_helper() -> int { include(P); return helper(); }
function inc_via_method() -> int { include(P); return OBJ.m(); }
class F { public: int x = 9; int via_helper() { return helper(); } int via_lambda() { auto l = []() { return callee(); }; return l(); } }
F FO = F();
row("namespace -> method", shop::via_method()); row("namespace -> helper", shop::via_helper()); row("namespace -> lambda", shop::via_lambda());
row("include -> helper", inc_via_helper()); row("include -> method", inc_via_method());
row("field method -> helper", FO.via_helper()); row("field method -> lambda", FO.via_lambda());
OUT;
)JAI";
			rows(script, "namespace -> method 5;namespace -> helper 5;namespace -> lambda 5;include -> helper 5;include -> method 5;field method -> helper 5;field method -> lambda 5;", "two frames up");
		});

		test("an_include_in_the_calling_frame_a_coroutine_and_a_worker", [this]() {
			// a scoped include's variable is the including body's own, in a function and in a method; an include in a block at program
			// level, a coroutine method and a parallel worker read the program's
			const std::string script = std::string(k_head) + "string P = \"" + include_file() + "\";\n" + R"JAI(
function item(int v) -> int { return callee() * 10 + v; }
array<int> IN = [1, 2, 3];
function included() -> int { include(P); return callee(); }
function included_then() -> int { include(P); return x * 100 + callee(); }
class M {
public:
	int x = 9;
	int inc() { include(P); return callee(); }
	int after() { return callee(); }
	coroutine int steps() { yield callee(); yield callee() + 100; }
	int co() { var c = steps(); return c.next() * 1000 + c.next(); }
	int par() { array<int> out = parallel_transform(IN, item); return out[0] * 10000 + out[1] * 100 + out[2]; }
}
M OBJ = M();
namespace shop { int x = 9; function par() -> int { array<int> out = parallel_transform(IN, item); return out[0] * 100 + out[1]; } }
row("function include", included()); row("function include, then", included_then()); row("after the include", callee());
row("method include", OBJ.inc()); row("method after", OBJ.after()); row("coroutine method", OBJ.co());
row("worker from a method", OBJ.par()); row("worker from a namespace", shop::par());
{
	include(P);
	row("block include", callee());
}
row("top", callee());
OUT;
)JAI";
			rows(script, "function include 5;function include, then 905;after the include 5;method include 5;method after 5;coroutine method 5105;worker from a method 515253;worker from a namespace 5152;block include 5;top 5;", "an include, a coroutine, a worker");
		});

		test("a_library_namespace_calls_a_handler", [this]() {
			// a library namespace's private variable never captures the name of the handler it calls, directly or through a builtin
			rows(R"JAI(
namespace lib {
	array<int> tasks = [1];
	function run(var handler) { return handler(); }
	function each(array<int> xs, var handler) { array<int> out = array::map(xs, handler); return out[0]; }
}
array<int> tasks = [7, 7];
function handler() { return tasks.size(); }
function item(int v) -> int { return tasks.size() * 10 + v; }
to_string(handler()) + " " + to_string(lib::run(handler)) + " " + to_string(lib::each([1], item));
)JAI", "2 2 21", "a library namespace and the program's handler");
		});

		test("a_nested_function_of_the_caller", [this]() {
			// a function the caller's body declares is no name of the callee's, in a plain or a kept frame, through a helper, a lambda or a method
			rows(R"JAI(
function who() -> string { return "program"; }
function callee() -> string { return who(); }
function callee_kept() -> string { try { return who(); } catch (e) { return "caught"; } }
function helper() -> string { return callee_kept(); }
function f() -> string { function who() -> string { return "nested"; } return who() + " " + callee() + " " + callee_kept() + " " + helper(); }
function g() -> string { try { function who() -> string { return "nested"; } return who() + " " + callee() + " " + callee_kept() + " " + helper(); } catch (e) { return "caught"; } }
function h() -> string { function who() -> string { return "nested"; } auto l = []() { return callee_kept(); }; return l(); }
class K { public: string m() { return callee_kept(); } }
function viam() -> string { function who() -> string { return "nested"; } K k = K(); return k.m(); }
f() + "; " + g() + "; " + h() + "; " + viam() + "; " + callee();
)JAI", "nested program program program; nested program program program; program; program; program", "a nested function of the caller");
		});

		test("a_function_declared_in_a_body_reads_that_body", [this]() {
			// its nested functions see each other and themselves wherever they are called from, after the body returned too (a program
			// function of the name declared since changes nothing)
			rows(R"JAI(
class K { public: int run(var f) { return f(); } }
K OBJ = K();
namespace ns { function run(var f) { return f(); } }
function apply(var f) { return f(); }
function attempt(var f) { try { return to_string(f()); } catch (e) { return e; } }
function outer() -> string {
	function fact(int n) -> int { return n <= 1 ? 1 : n * fact(n - 1); }
	function four() -> int { return fact(4); }
	return to_string(four()) + " " + to_string(OBJ.run(four)) + " " + to_string(ns::run(four)) + " " + to_string(apply(four));
}
function blocks() -> string {
	try {
		function inner() -> int { return 3; }
		function twice() -> int { return inner() * 2; }
		return to_string(OBJ.run(twice)) + " " + to_string(apply(twice));
	} catch (e) { return e; }
}
function make() { function fact(int n) -> int { return n <= 1 ? 1 : n * fact(n - 1); } return fact; }
var escaped = make();
string before = attempt(() => escaped(1)) + " " + attempt(() => escaped(4));
function fact(int n) -> int { return -1000; }
outer() + "; " + blocks() + "; " + before + "; " + attempt(() => escaped(4));
)JAI", "24 24 24 24; 6 6; 1 24; 24", "a function declared in a body");
		});

		test("lambdas_made_in_one_context_called_in_another", [this]() {
			// a [] lambda made at program scope and a [k] lambda a program function made under a namespace function read the program's x
			rows(std::string(k_head) + R"JAI(
auto bare = []() { return x; };
function made() { int k = 0; return [k]() { return x + k; }; }
namespace shop { int x = 9; function calls() -> int { return bare(); } function makes() { return made(); } }
var from_shop = shop::makes();
row("[] called from a namespace", shop::calls()); row("[k] made under a namespace", from_shop());
OUT;
)JAI", "[] called from a namespace 5;[k] made under a namespace 5;", "lambdas");
		});

		test("a_function_declared_in_a_method_reads_the_instance", [this]() {
			// a function or a coroutine declared in a method's body holds the method's object, as a [this] lambda does: bare member names
			// and `this` mean what they mean in the method body, a warn region's too, and the class's private members are in reach
			rows(R"JAI(
class K {
private:
	int secret = 7;
public:
	int only_field = 3;
	int fn() { function inner() -> int { return only_field; } return inner(); }
	int co() { coroutine int steps() { yield only_field; } var c = steps(); return c.next(); }
	int fn_this() { function inner() -> int { return this.only_field; } return inner(); }
	int co_this() { coroutine int steps() { yield this.only_field; } var h = steps(); return h.next(); }
	int peek(K o) { function inner(K k) -> int { return k.secret; } return inner(o); }
	int peek_co(K o) { coroutine int steps(K k) { yield k.secret; } var c = steps(o); return c.next(); }
}
K k = K();
to_string(k.fn()) + " " + to_string(k.co()) + " " + to_string(k.fn_this()) + " " + to_string(k.co_this()) + " " + to_string(k.peek(K())) + " " +
	to_string(k.peek_co(K()));
)JAI", "3 3 3 3 7 7", "strict");
			rows(R"JAI(
[[warn_mode]]
class K { public: int only_field = 3;
	int m() { function inner() { return only_field; } return inner(); }
	int c() { coroutine int steps() { yield only_field; } var h = steps(); return h.next(); }
}
function attempt(var f) { try { return f(); } catch (e) { return e; } }
K k = K();
to_string(attempt(() => k.m())) + " " + to_string(attempt(() => k.c()));
)JAI", "3 3", "warn mode");
			// a field of the name over the program's, as in the method body; returned and called after the method, it reads its object live
			rows(R"JAI(
int x = 5;
class K {
public:
	int x = 9;
	int only_field = 3;
	int fn() { function inner() -> int { return x; } return inner(); }
	int co() { coroutine int steps() { yield x; } var c = steps(); return c.next(); }
	function<int()> escape() { function inner() -> int { return only_field + this.x; } return inner; }
}
K k = K();
var e = k.escape();
var held = K().escape();
k.only_field = 4;
to_string(k.fn()) + " " + to_string(k.co()) + " " + to_string(e()) + " " + to_string(held());
)JAI", "9 9 13 12", "the field, and an escaped function");
		});

		// A coroutine declared in a class's code holds that code's object, and its calls run as that code wherever the handle is resumed: after the method
		// has returned too, as a function in its place does
		test("a_coroutine_declared_in_a_method_keeps_its_object", [this]() {
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; }";
			struct kept_row { const char* what; const char* expected; const char* declared; const char* used; };
			const std::vector<kept_row> kept = {
				{ "a field", "1 ", "class K { int v = 1; var mk() { coroutine int g() { yield v; } return g(); } } K k;", "say(k.mk().next());" },
				{ "this", "1 ", "class K { int v = 1; var mk() { coroutine int g() { yield this.v; } return g(); } } K k;", "say(k.mk().next());" },
				{ "a field over the program's", "1 ", "int v = 7; class K { int v = 1; var mk() { coroutine int g() { yield v; } return g(); } } K k;", "say(k.mk().next());" },
				{ "written and read", "2 3 3 11 ", "class K { int v = 1; var mk() { coroutine int g() { while (true) { yield ++v; } } return g(); } } K k;", "var h = k.mk(); say(h.next()); say(h.next()); say(k.v); k.v = 10; say(h.next());" },
				{ "private members", "3 ", "class K { private: int v = 1; int two() { return v * 2; } public: var mk() { coroutine int g() { yield two() + v; } return g(); } } K k;", "say(k.mk().next());" },
				{ "declared in a block of the method", "1 ", "class K { int v = 1; var mk() { if (v == 1) { coroutine int g() { yield v; } return g(); } return null; } } K k;", "say(k.mk().next());" },
				{ "the coroutine kept, not a handle", "1 2 ", "class K { int v = 1; var mk() { coroutine int g() { yield v; } return g; } } K k;", "var g = k.mk(); say(g().next()); k.v = 2; say(g().next());" },
				{ "started in the method", "1 2 ", "class K { int v = 1; var mk() { coroutine int g() { yield v; yield v + 1; } auto h = g(); say(h.next()); return h; } } K k;", "say(k.mk().next());" },
				{ "a function beside it", "2 ", "class K { int v = 1; var mk() { int f() { return v + 1; } coroutine int g() { yield f(); } return g(); } } K k;", "say(k.mk().next());" },
				{ "a function beside it, used in the method", "2 ", "class K { int mk() { int f() { return 2; } coroutine int g() { yield f(); } return g().next(); } } K k;", "say(k.mk());" },
				{ "a function beside it, over the program's", "2 ", "int f() { return 9; } class K { var mk() { int f() { return 2; } coroutine int g() { yield f(); } return g(); } } K k;", "say(k.mk().next());" },
				{ "a method over a function beside it", "9 ", "class K { int f() { return 9; } var mk() { int f() { return 2; } coroutine int g() { yield f(); } return g(); } } K k;", "say(k.mk().next());" },
				{ "a coroutine beside it", "1 3 ", "class K { int v = 1; var mk() { coroutine int f() { yield v; yield v + 2; } coroutine int g() { for (int x : f()) { yield x; } } return g(); } } K k;", "var h = k.mk(); say(h.next()); say(h.next());" },
				{ "the object dies with the handle", ". | 1 ~ end ", "class K { int v = 1; var mk() { coroutine int g() { yield v; } return g(); } ~K() { say(\"~\"); } }", "var h = null; { K k; h = k.mk(); say(\".\"); } say(\"|\"); say(h.next()); h = null; say(\"end\");" },
				{ "the object dies with the coroutine", ". | 1 ~ end ", "class K { int v = 1; var mk() { coroutine int g() { yield v; } return g; } ~K() { say(\"~\"); } }", "var g = null; { K k; g = k.mk(); say(\".\"); } say(\"|\"); say(g().next()); g = null; say(\"end\");" },
				{ "nothing kept", "3 ~ | ", "class K { int v = 1; int mk() { coroutine int g() { yield v; } return 3; } ~K() { say(\"~\"); } }", "{ K k; say(k.mk()); } say(\"|\");" },
				{ "an object's copy, the coroutine", "1 2 ", "class K { int v = 1; var g = null; void mk() { coroutine int q() { yield v; } g = q; } } K a;", "a.mk(); K b = a; b.v = 2; say(a.g().next()); say(b.g().next());" },
				{ "an object's copy, a paused handle", "1 2 1 ", "class K { int v = 1; var h = null; void mk() { coroutine int q() { while (true) { yield v; } } h = q(); } } K a;", "a.mk(); say(a.h.next()); K b = a; b.v = 2; say(b.h.next()); say(a.h.next());" },
				{ "a derived object", "11 ", "class B { int v = 1; int w() { return 1; } var mk() { coroutine int g() { yield v + w(); } return g(); } } class K : B { int w() override { return 10; } } K k;", "say(k.mk().next());" },
				{ "super", "11 ", "class B { int w() { return 1; } } class K : B { int w() override { return 10; } var mk() { coroutine int g() { yield super::w() + w(); } return g(); } } K k;", "say(k.mk().next());" },
				{ "a constructor's", "1 ", "class K { int v = 1; var h = null; K() { coroutine int g() { yield v; } h = g(); } } K k;", "say(k.h.next());" },
				{ "a coroutine method's", "2 ", "class K { int v = 1; coroutine int out() { coroutine int g() { yield v; } for (int x : g()) { yield x + 1; } } } K k;", "say(k.out().next());" },
				{ "a lambda's", "1 ", "class K { int v = 1; var mk() { auto l = [this]() { coroutine int g() { yield v; } return g(); }; return l(); } } K k;", "say(k.mk().next());" },
				{ "a static method's", "4 5 ", "int s = 9; class K { static int s = 4; static var mk() { coroutine int g() { yield s; s += 1; yield s; } return g(); } }", "var h = K::mk(); say(h.next()); say(h.next());" },
				{ "a static method's, a function beside it", "2 ", "class K { static var mk() { int f() { return 2; } coroutine int g() { yield f(); } return g(); } }", "say(K::mk().next());" },
			};
			for (const auto& [what, expected, declared, used] : kept) { rows(head + "\n" + declared + "\n" + used + "\no;", expected, what); }
		});

		test("a_function_declared_in_a_static_method_reads_the_class_statics_first", [this]() {
			// a function declared in a static method's body reads its class's members first, as the method does: the class's static over
			// a global or an enum of the name, for reads and stores
			rows(R"JAI(
int z = 3;
enum Op { a, b, c, d }
class Shadow { int d = 40; }
class S {
	static int z = 5;
	static Shadow Op;
	static int f() { int g() { return z; } return g(); }
	static int w() { int g() { z = 9; return z; } return g(); }
	static int op() { int inner() { return Op.d; } return inner(); }
	static int direct() { return Op.d; }
}
to_string(S::f()) + " " + to_string(S::w()) + " " + to_string(S::z) + " " + to_string(z) + " " + to_string(S::op()) + " " + to_string(S::direct());
)JAI", "5 9 9 3 40 40", "statics");
		});

		test("this_outside_every_class_is_refused_at_load", [this]() {
			// no object exists outside a class: `this` and `super` in a program-scope function, an arrow function or top-level code fail the load
			const char* scripts[] = {
				"class K { public: int f = 3; }\nfunction reads_this() { return this.f; }\nreads_this();",
				"auto l = () => this.f;\nl();",
				"var t = this;",
				"function up() { return super::x(); }\nup();",
			};
			for (const char* script : scripts) {
				for (mode m : {mode::interp, mode::vm, mode::vm_reference}) {
					const std::string got = run_on(m, script);
					check(got.find("static check failed") != std::string::npos && got.find("can only be used inside methods") != std::string::npos, std::string(script) + ": " + got);
				}
			}
		});

		test("an_escaped_function_keeps_its_scope", [this]() {
			// a function declared in a body, returned or stored, calls itself and its siblings after the body returned; the scope dies with
			// the last value outside it, and a body whose functions stay inside ends as it always did
			rows(R"JAI(
function make() { function fact(int n) -> int { return n <= 1 ? 1 : n * fact(n - 1); } return fact; }
function pair() {
	function even(int n) -> bool { return n == 0 ? true : odd(n - 1); }
	function odd(int n) -> bool { return n == 0 ? false : even(n - 1); }
	return [even, odd];
}
function make_reader() { function count(int n) -> int { return n <= 0 ? 0 : 1 + count(n - 1); } function give() { return count; } return give; }
var f = make();
var p = pair();
var g = make_reader()();
to_string(f(4)) + " " + to_string(p[0](10)) + " " + to_string(p[1](7)) + " " + to_string(g(3));
)JAI", "24 true true 3", "escaped functions");
			rows(R"JAI(
string OUT = "";
class K {
public:
	int v = 1;
	~K() { OUT += "destroyed " + to_string(v) + ";"; }
	int run() { function read() -> int { return v; } return read() + read(); }
	function<int()> escape() { function read() -> int { return v; } return read; }
}
function no_escape(int v) { K k = K(); k.v = v; OUT += "run " + to_string(k.run()) + ";"; }
no_escape(1);
OUT += "after;";
no_escape(2);
OUT += "after;";
var e = K().escape();
OUT += "held " + to_string(e()) + ";";
e = null;
OUT += "dropped;";
OUT;
)JAI", "run 2;destroyed 1;after;run 4;destroyed 2;after;held 1;destroyed 1;dropped;", "destruction order");
		});

		test("a_kept_function_outlives_the_variables_beside_it", [this]() {
			// a function, a coroutine or a handle kept past the body or the block it was declared in goes on with the functions beside it; the variables
			// die where the body or the block ends, last declared first, whatever they hold. A block at program level does what a function's body does
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; } class D { int i = 0; D(int a) { i = a; } ~D() { say(`~${i}`); } } class H { var f = null; } int G = 1; var g = null; var kept = [];";
			struct kept_row { std::string what, expected, inside, after; };
			const std::vector<kept_row> kept = {
				{ "a handle kept", "~1 after 1 8 dropped ", "D d = D(1); int h() { return 8; } coroutine int co() { yield G; yield h(); } kept.push(co());", "say(kept[0].next()); say(kept[0].next()); kept.clear(); say(\"dropped\");" },
				{ "a coroutine kept", "~1 after 6 dropped ", "D d = D(1); coroutine int co(int n) { yield G + n; } g = co;", "var h = g(5); g = null; say(h.next()); h = null; say(\"dropped\");" },
				{ "a coroutine that an ended scope's function gives", "~1 after 1 dropped ", "D d = D(1); coroutine int co() { yield G; } var give() { return co; } g = give;", "var made = g(); g = null; say(made().next()); made = null; say(\"dropped\");" },
				{ "handles that stay inside, in each pass", "1 ~0 1 ~1 after ", "for (int i = 0; i < 2; ++i) { D d = D(i); coroutine int co() { yield G; yield 9; } auto h = co(); auto unused = co(); auto also = h; say(h.next()); }", "" },
				{ "a copy of the function inside", "1 ~1 after ", "D d = D(1); int f() { return G; } var c = f; say(c());", "" },
				{ "a function kept", "~1 after 1 dropped ", "D d = D(1); int f() { return G; } g = f;", "say(g()); g = null; say(\"dropped\");" },
				{ "a function and its siblings kept", "~1 after 1 0 dropped ", "D d = D(1); int even(int n) { return n == 0 ? 1 : odd(n - 1); } int odd(int n) { return n == 0 ? 0 : even(n - 1); } g = even;", "say(g(4)); say(g(3)); g = null; say(\"dropped\");" },
				{ "a function of an inner block", "~2 outer ~1 after 5 dropped ", "D d = D(1); int four() { return 4; } { D inner = D(2); int f() { return four() + G; } g = f; } say(\"outer\");", "say(g()); g = null; say(\"dropped\");" },
				{ "an enum beside a kept function", "~1 after 2 ", "enum E { lo, hi } D d = D(1); int f() { return E::hi + G; } g = f;", "say(g());" },
				{ "last declared first", "~3 ~2 ~1 after 1 ", "D a = D(1); D b = D(2); int f() { return G; } D c = D(3); g = f;", "say(g());" },
				{ "in an array of the scope", "1 ~1 after ", "D d = D(1); var own = []; int f() { return G; } own.push(f); say(own[0]());", "" },
				{ "in an array that is kept too", "~1 after 1 dropped ", "D d = D(1); int f() { return G; } var own = [f]; kept = own;", "say(kept[0]()); kept = []; say(\"dropped\");" },
				{ "in a field of an object of the scope", "1 ~1 after ", "D d = D(1); H h; int f() { return G; } h.f = f; say(h.f());", "" },
				{ "in a lambda of the scope", "1 ~1 after ", "D d = D(1); int f() { return G; } auto l = [f]() { return f(); }; say(l());", "" },
				{ "in a [=] lambda of the scope", "1 ~1 after ", "D d = D(1); int f() { return G; } auto l = [=]() { return f(); }; say(l());", "" },
				{ "in a lambda that is kept", "~1 after 1 dropped ", "D d = D(1); int f() { return G; } g = [f]() { return f(); };", "say(g()); g = null; say(\"dropped\");" },
				{ "in a [=] lambda that is kept", "~1 after 1 dropped ", "D d = D(1); int f() { return G; } g = [=]() { return f(); };", "say(g()); g = null; say(\"dropped\");" },
				{ "beside a kept [&] lambda, which holds what it names", "~2 after 2 ~1 dropped ", "D d = D(1); D e = D(2); int f() { return G; } g = [&]() { return d.i + f(); };", "say(g()); g = null; say(\"dropped\");" },
				{ "a function of each pass of a counted for", ". ~0 . ~1 after 1 1 ", "for (int i = 0; i < 2; ++i) { D d = D(i); int f() { return G; } kept.push(f); say(\".\"); }", "for (auto& f : kept) { say(f()); }" },
				{ "a function of each pass of a range-for", ". ~1 . ~2 after 1 1 ", "for (auto i : [1, 2]) { D d = D(i); int f() { return G; } kept.push(f); say(\".\"); }", "for (auto& f : kept) { say(f()); }" },
				{ "a function of each pass of a while", "~0 ~1 after 1 1 ", "int n = 0; while (n < 2) { D d = D(n); int f() { return G; } kept.push(f); n += 1; }", "for (auto& f : kept) { say(f()); }" },
				{ "a continue and a break", ". ~0 ~1 ~2 after 1 1 1 ", "for (int i = 0; i < 4; ++i) { D d = D(i); int f() { return G; } kept.push(f); if (i == 1) { continue; } if (i == 2) { break; } say(\".\"); }", "for (auto& f : kept) { say(f()); }" },
				{ "a case, a branch and a coroutine in a loop", "~1 ~3 ~3 after 5 3 3 ", "switch (G) { case 1: { D d = D(1); int four() { return 4; } int f() { return four() + G; } kept.push(f); } default: { } } for (int i = 0; i < 2; ++i) { int two() { return 2; } if (true) { D d = D(3); coroutine int co() { yield two() + G; } kept.push(co()); } }", "say(kept[0]()); say(kept[1].next()); say(kept[2].next());" },
				{ "a throw", "~1 caught after 1 dropped ~3 ~2 caught ", "try { D d = D(1); int f() { return G; } g = f; throw \"x\"; } catch (e) { say(\"caught\"); }", "say(g()); g = null; say(\"dropped\"); try { D d = D(2); int f() { return G; } { D inner = D(3); throw \"x\"; } } catch (e) { say(\"caught\"); }" },
				{ "a handler", "~5 after 1 dropped ", "try { throw 5; } catch (e) { D d = D(e); int f() { return G; } g = f; }", "say(g()); g = null; say(\"dropped\");" },
				{ "a kept [&] lambda, a sibling", "~1 after 5 dropped ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } g = [&]() { return f(); };", "say(g()); g = null; say(\"dropped\");" },
				{ "a [&] lambda that stays", "5 ~1 after ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } auto l = [&]() { return f(); }; say(l());", "" },
				{ "a kept [&] lambda, a coroutine", "~1 after 4 4 dropped ", "D d = D(1); int h() { return 4; } coroutine int co() { yield h(); } g = [&]() { return co().next(); };", "say(g()); say(g()); g = null; say(\"dropped\");" },
				{ "a [&] lambda that stays, a coroutine", "4 ~1 after ", "D d = D(1); int h() { return 4; } coroutine int co() { yield h(); } auto l = [&]() { return co().next(); }; say(l());", "" },
				{ "a kept arrow function", "~1 after 5 dropped ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } g = () => f();", "say(g()); g = null; say(\"dropped\");" },
				{ "a kept [&] lambda in a [&] lambda", "~1 after 5 dropped ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } auto mk = [&]() { return [&]() { return f(); }; }; g = mk();", "say(g()); g = null; say(\"dropped\");" },
				{ "two kept [&] lambdas", "~1 after 5 9 dropped ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } kept.push([&]() { return f(); }); kept.push([&]() { return h() + f(); });", "say(kept[0]()); kept.erase(0); say(kept[0]()); kept.clear(); say(\"dropped\");" },
				{ "a function returned by a kept [&] lambda", "~1 after 5 dropped ", "D d = D(1); int h() { return 4; } int f() { return h() + G; } g = [&]() { return f; };", "var k = g(); g = null; say(k()); k = null; say(\"dropped\");" },
				{ "overloads", "~1 after 9 8 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } g = f;", "say(g(1)); say(g(\"a\")); g = null; say(\"dropped\");" },
				{ "overloads that stay", "9 ~1 after ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } var c = f; say(c(1));", "" },
				{ "overloads in a kept [&] lambda", "~1 after 17 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } g = [&]() { return f(1) + f(\"a\"); };", "say(g()); g = null; say(\"dropped\");" },
				{ "a sibling given overloads", "~1 after 9 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } int q() { return f(1); } g = q;", "say(g()); g = null; say(\"dropped\");" },
				{ "overloads given by an ended scope's function", "~1 after 9 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } var give() { return f; } g = give;", "var k = g(); g = null; say(k(1)); k = null; say(\"dropped\");" },
				{ "an overload taken before the next", "8 ~1 after 9 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } g = f; int f(string s) { return h(); } say(f(\"a\"));", "say(g(1)); g = null; say(\"dropped\");" },
				{ "overloads taken before the next", "11 ~1 after 9 8 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } g = f; int f(int a, int b) { return a + b + h(); } say(f(1, 2));", "say(g(1)); say(g(\"a\")); g = null; say(\"dropped\");" },
				{ "overloads as an argument", "~1 after 9 dropped ", "D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } int f(string s) { return h(); } void keep(function<int(int)> w) { kept.push(w); } keep(f);", "say(kept[0](1)); kept.clear(); say(\"dropped\");" },
				{ "overloads one of which another scope declared", "~1 ~2 after 9 5 dropped ", "void mk() { D d = D(1); int h() { return 8; } int f(int a) { return a + h(); } g = f; } mk(); D d = D(2); int f(int a) { return a; } f = g; int f(string s) { return 5; } kept.push(f); g = null;", "say(kept[0](1)); say(kept[0](\"a\")); kept.clear(); say(\"dropped\");" },
			};
			for (const auto& [what, expected, inside, after] : kept) {
				const std::string rest = "\nsay(\"after\");\n" + after + "\no;";
				rows(head + "\n{ " + inside + " }" + rest, expected, what + ", in a block");
				rows(head + "\nvoid run() { " + inside + " }\nrun();" + rest, expected, what + ", in a body");
			}
		});

		// A file's functions name its variables at the top level, where they are globals; in a block they are the block's, whichever form the include
		// has. A computed include's stay with a function kept from the block: one written below the include may name them, unknown to its parse
		test("a_function_kept_from_an_included_file", [this]() {
			const std::filesystem::path file = std::filesystem::temp_directory_path() / "jai_lexical_names_kept.jai";
			const std::string path = "\"" + file.generic_string() + "\"";
			const std::string head = "string p = " + path + "; string o = \"\"; void say(var v) { o += `${v} `; } class D { int i = 0; D(int a) { i = a; } ~D() { say(`~${i}`); } } class H { var f = null; } int G = 1; var g = null; var kept = [];";
			for (const std::string& include : { "include " + path + ";", std::string("include(p);") }) {
				const std::string in = "D d = D(1); " + include + " D e = D(2);";
				const bool computed = include == "include(p);";
				const std::string kept = computed ? "~2 ~1 after 9 ~7 dropped " : "~2 ~7 ~1 after 9 dropped ";
				std::ofstream(file, std::ios::binary | std::ios::trunc) << "D held = D(7);\nint one() { return 8; }\nint two() { return one() + 1; }\n";
				for (const auto& [open, close] : { std::pair<std::string, std::string>{ "\n{ ", " }" }, { "\nvoid run() { ", " }\nrun();" } }) {
					rows(head + open + in + " g = two;" + close + "\nsay(\"after\"); say(g()); g = null; say(\"dropped\"); o;", kept, "kept" + open + include);
					rows(head + open + in + " g = [&]() { return two(); };" + close + "\nsay(\"after\"); say(g()); g = null; say(\"dropped\"); o;", kept, "in a kept [&] lambda" + open + include);
					rows(head + open + in + " auto l = [&]() { return two(); }; say(l());" + close + "\nsay(\"after\"); o;", computed && close == " }" ? "9 ~2 ~1 ~7 after " : "9 ~2 ~7 ~1 after ", "in a [&] lambda that stays" + open + include);
					rows(head + open + in + " say(two());" + close + "\nsay(\"after\"); o;", "9 ~2 ~7 ~1 after ", "not kept" + open + include);
				}
				std::ofstream(file, std::ios::binary | std::ios::trunc) << "D held = D(7);\nint one() { return held.i; }\nint two() { return one() + 1; }\n";
				rows(head + "\n" + in + " g = two; say(g());\no;", "8 ", "at the top level " + include);
				for (const std::string& script : { head + "\n{ " + include + " }", head + "\nvoid run() { " + include + " }\nrun();" }) {
					for (mode m : {mode::interp, mode::vm, mode::vm_reference}) {
						const std::string got = run_on(m, script);
						check(got.find("jai_lexical_names_kept.jai:2:20: error: nested function 'one' cannot use enclosing local 'held'") != std::string::npos, script + " -> " + got);
					}
				}
			}
			std::error_code ignored;
			std::filesystem::remove(file, ignored);
		});

		// A run over the host's own variables is a scope the same way: what it declares dies with it, but for a function kept from it and those beside it
		test("a_function_kept_from_a_run_with_the_hosts_variables", [this]() {
			for (mode m : {mode::interp, mode::vm, mode::vm_reference}) {
				const auto run = [m](const std::string& declared) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
					if (m == mode::vm_reference) { e->vm_reference_mode(true); }
					stdlib::register_all(*e);
					e->execute("string o = \"\"; void say(var v) { o += `${v} `; } class D { int i = 0; D(int a) { i = a; } ~D() { say(`~${i}`); } } class H { var f = null; } int G = 1; var g = null; var kept = [];");
					e->execute(declared, {{"n", script_value(script_int(4), e.get())}});
					e->execute("say(\"after\"); if (g != null) { say(g()); } g = null; say(\"dropped\");");
					return e->execute("o;").to_string();
				};
				check_eq(std::string("4 ~1 after 3 dropped "), run("D d = D(1); int two() { return 2; } int f() { return two() + G; } g = f; say(n);"), "kept");
				check_eq(std::string("3 ~1 after dropped "), run("D d = D(1); int two() { return 2; } int f() { return two() + G; } var own = [f]; say(own[0]());"), "in an array of the run");
				check_eq(std::string("~2 ~1 after 3 dropped "), run("D d = D(1); { D e = D(2); int f() { return 3; } g = f; }"), "from a block of the run");
				check_eq(std::string("5 ~1 after dropped "), run("D d = D(1); coroutine int co() { yield 5; } auto h = co(); say(h.next());"), "a coroutine that stays");
			}
		});

		// A named function captures nothing in a block at program level as in a function's body (guide, Functions)
		test("a_named_function_names_no_variable_around_it", [this]() {
			const std::string head = "string o = \"\"; int P = 7; int K0() { return 4; } T twice<T>(T x) { return x + x; } class D { int i = 0; D(int a) { i = a; } } void say(var v) { o += `${v} `; }";
			const auto in_both_places = [&](const std::string& what, const std::string& source, const auto& check_one) {
				for (const std::string& script : { head + "\n" + source + "\no;", head + "\nvoid run() { " + source + " }\nrun();\no;" }) {
					for (mode m : {mode::interp, mode::vm, mode::vm_reference}) { check_one(run_on(m, script), what + ": " + script); }
				}
			};
			struct refused_row { std::string what, function, source; };
			const std::vector<refused_row> refused = {
				{ "a block", "q", "{ int K = 3; int q() { return K; } say(q()); }" },
				{ "a block around it", "q", "{ int K = 3; { int q() { return K; } say(q()); } }" },
				{ "a branch", "q", "if (true) { int K = 3; int q() { return K; } say(q()); }" },
				{ "a branch's own", "q", "if (int K = 3) { int q() { return K; } say(q()); }" },
				{ "a counted for", "q", "for (int K = 0; K < 2; ++K) { int q() { return K; } say(q()); }" },
				{ "a range-for", "q", "for (int K : [1, 2]) { int q() { return K; } say(q()); }" },
				{ "a range-for's names", "q", "for (auto [k, K] : {\"a\": 1}) { int q() { return K; } say(q()); }" },
				{ "a while", "q", "int n = 0; while (n < 1) { n += 1; int K = 3; int q() { return K; } say(q()); }" },
				{ "a case", "q", "switch (1) { case 1: { int K = 3; int q() { return K; } say(q()); } default: { } }" },
				{ "a handler", "q", "try { throw 1; } catch (K) { var q() { return K; } say(q()); }" },
				{ "a typed handler", "q", "try { throw 1; } catch (int K) { int q() { return K; } say(q()); }" },
				{ "a try", "q", "try { int K = 3; int q() { return K; } say(q()); } catch (e) { }" },
				{ "const", "q", "{ const int K = 3; int q() { return K; } say(q()); }" },
				{ "names of an array", "q", "{ auto [J, K] = [1, 2]; int q() { return K; } say(q()); }" },
				{ "a coroutine", "q", "{ int K = 3; coroutine int q() { yield K; } say(q().next()); }" },
				{ "a write", "q", "{ int K = 3; void q() { K = 4; } q(); say(K); }" },
				{ "a lambda in it", "q", "{ int K = 3; int q() { auto l = [=]() { return K; }; return l(); } say(q()); }" },
				{ "in a lambda", "q", "{ int K = 3; auto l = [=]() { int q() { return K; } return q(); }; say(l()); }" },
				{ "a function in it", "p", "{ int K = 3; int p() { int q() { return K; } return q(); } say(p()); }" },
				{ "warn mode", "q", "[[warn_mode]] { int K = 3; int q() { return K; } say(q()); }" },
			};
			for (const auto& [what, function, source] : refused) {
				const std::string text = "error: nested function '" + function + "' cannot use enclosing local 'K': a named function captures nothing; use a lambda with a capture ([&], [=] or [K]) or function(...) / =>";
				in_both_places(what, source, [&](const std::string& got, const std::string& at) { check(got.find("parse failed") != std::string::npos && got.find(text) != std::string::npos, at + " -> " + got); });
			}
			// a static is a function body's alone
			check(run_on(mode::vm, head + "\nvoid run() { static int K = 3; int q() { return K; } say(q()); }\nrun();").find("nested function 'q' cannot use enclosing local 'K'") != std::string::npos, "static");
			check(run_on(mode::vm, head + "\n{ static int K = 3; int q() { return K; } say(q()); }").find("static 'K' is declared at program scope") != std::string::npos, "static, in a block");
			for (const auto& source : { "{ int K = 3; int q(int a = K) { return a; } say(q()); }", "{ int K = 3; auto q = [K](int a = K) { return a; }; say(q()); }" }) {
				in_both_places("a default", source, [&](const std::string& got, const std::string& at) { check(got.find("default value of 'a' names local 'K': a default cannot read a local of the surrounding function") != std::string::npos, at + " -> " + got); });
			}
			const std::vector<std::vector<std::string>> admitted = {
				{ "a function beside it", "2 ", "{ int one() { return 1; } int two() { return one() + 1; } say(two()); }" },
				{ "a function below it", "2 ", "{ int two() { return one() + 1; } int one() { return 1; } say(two()); }" },
				{ "a coroutine beside it", "4 ", "{ coroutine int g() { yield 4; } int q() { return g().next(); } say(q()); }" },
				{ "an enum beside it", "2 ", "{ enum E { lo, hi } int q() { return E::hi + 1; } say(q()); }" },
				{ "the program's variable", "7 ", "{ int q() { return P; } say(q()); }" },
				{ "the program's variable, one of the name in a block that ended", "8 7 ", "{ { int P = 8; say(P); } int q() { return P; } say(q()); }" },
				{ "a parameter and a local of the name", "4 6 3 ", "{ int K = 3; int q(int K) { return K; } int p() { int K = 6; return K; } say(q(4)); say(p()); say(K); }" },
				{ "a member of the name", "4 3 ", "{ int i = 3; int q() { D d = D(4); return d.i; } say(q()); say(i); }" },
				{ "a lambda", "3 ", "{ int K = 3; auto q = [=]() { return K; }; say(q()); }" },
				{ "a generic's instance", "8 3 ", "{ int K = 3; int q() { return twice<int>(K0()); } say(q()); say(K); }" },
				{ "a function over a variable of the block around it", "3 5 ", "{ int K = 3; say(K); { int K() { return 5; } int q() { return K(); } say(q()); } }" },
				{ "a function over a variable, called where it is declared", "5 3 ", "{ int K = 3; { int K() { return 5; } say(K()); } say(K); }" },
				{ "a function over a variable of the block around it, before it and in two blocks", "3 5 6 3 ", "{ int K = 3; { say(K); int K() { return 5; } say(K()); } { int K() { return 6; } say(K()); } say(K); }" },
				{ "a function over a loop's variable", "7 0 7 1 ", "for (int i = 0; i < 2; ++i) { { int i() { return 7; } say(i()); } say(i); }" },
				{ "a function over a variable calls itself", "24 3 ", "{ int K = 3; { int K(int n) { return n < 2 ? 1 : n * K(n - 1); } say(K(4)); } say(K); }" },
				{ "a function over a variable in lambdas and as a value", "5 5 5 3 ", "{ int K = 3; { int K() { return 5; } auto a = [&]() { return K(); }; auto b = [K]() { return K(); }; var c = K; say(a()); say(b()); say(c()); } say(K); }" },
				{ "overloads and a coroutine over a variable", "1 9 6 3 ", "{ int K = 3; { int K(int n) { return n; } int K(string t) { return 9; } say(K(1)); say(K(\"a\")); } { coroutine int K() { yield 6; } say(K().next()); } say(K); }" },
				{ "a variable over a function", "3 5 ", "{ int K() { return 5; } { int K = 3; say(K); } say(K()); }" },
			};
			for (const auto& row : admitted) {
				in_both_places(row[0], row[2], [&](const std::string& got, const std::string& at) { check_eq(row[1], got, at); });
			}
			// over a variable that only a function has
			rows(head + "\nvoid run(int K) { { int K() { return 5; } say(K()); } say(K); }\nrun(3);\no;", "5 3 ", "over a parameter");
			rows(head + "\nvoid run() { static int K = 3; { int K() { return 5; } say(K()); } say(++K); }\nrun(); run();\no;", "5 4 5 5 ", "over a static local");
			rows(head + "\nauto l = []() { int K = 3; { int K() { return 5; } say(K()); } say(K); };\nl();\no;", "5 3 ", "over a lambda's local");
			rows(head + "\ncoroutine int c() { int K = 3; { int K() { return 5; } yield K(); } yield K; }\nauto h = c(); say(h.next()); say(h.next());\no;", "5 3 ", "over a coroutine's local");
		});

		// A variable declared below a named function is not in scope where the function is written: the name there is the program's, in a block at
		// program level (its names in slots, or by name beside a computed include) as in a function's body
		test("a_variable_below_a_named_function_is_not_its_name", [this]() {
			const std::string head = "string o = \"\"; int P = 7; array<int> A = [1, 2]; class D { int i = 6; } D d; int K0() { return 4; } var g = null; void say(var v) { o += `${v} `; }";
			const std::string computed = " if (P == 0) { include(\"no\" + \"where.jai\"); }";
			const std::vector<std::vector<std::string>> table = {
				{ "a read", "7 3 ", "int h() { return P; } int P = 3; say(h()); say(P);" },
				{ "a store", "3 9 ", "void h() { P = 9; } int P = 3; h(); say(P); say(::P);" },
				{ "a compound store and an increment", "3 10 ", "void h() { P += 2; ++P; } int P = 3; h(); say(P); say(::P);" },
				{ "a reference to it", "5 3 5 ", "int h() { auto& r = P; r = 5; return P; } int P = 3; say(h()); say(P); say(::P);" },
				{ "an element and a member", "2 6 8 ", "int e() { return A[1]; } int m() { return d.i; } void w() { d.i = 8; } int A = 3; int d = 4; say(e()); say(m()); w(); say(::d.i);" },
				{ "a call", "4 ", "int h() { return K0(); } int K0 = 3; say(h());" },
				{ "a constructor and a builtin", "6 2 ", "int c() { return D().i; } int t() { return to_string(12).size(); } int D = 3; int to_string = 4; say(c()); say(t());" },
				{ "in a text", "8 ", "string h() { return `${P + 1}`; } int P = 3; say(h());" },
				{ "a parameter's default", "7 ", "int h(int k = P) { return k; } int P = 3; say(h());" },
				{ "a local of the function's made from it", "8 ", "int h() { int P = P + 1; return P; } int P = 3; say(h());" },
				{ "a coroutine", "7 ", "coroutine int h() { yield P; } int P = 3; say(h().next());" },
				{ "a function in it", "7 ", "int h() { int k() { return P; } return k(); } int P = 3; say(h());" },
				{ "lambdas in it", "7 9 9 ", "int c() { auto l = [P]() { return P; }; ::P = 9; return l(); } int r() { return [&P]() { return P; }(); } int a() { return (() => P)(); } int P = 3; say(c()); say(r()); say(a());" },
				{ "a lambda in a lambda", "7 7 8 ", "int r() { return [&P]() { return [&]() { return P; }(); }(); } int s() { return [&P]() { return [&P]() { return P; }(); }(); } int w() { [&P]() { P = 8; }(); return ::P; } int P = 3; say(r()); say(s()); say(w());" },
				{ "names of an array", "7 ", "int h() { return P; } auto [Q, P] = [1, 2]; say(h());" },
				{ "a loop's variable", "7 7 ", "int h() { return P; } for (int P = 3; P < 4; ++P) { say(h()); } for (auto P : [1]) { say(h()); }" },
				{ "a function kept from an inner block", "7 ", "{ int h() { return P; } g = h; } int P = 3; say(g());" },
				{ "a function of the block, a variable of its name in an inner block", "5 ", "int h() { return f(); } int f() { return 5; } { int f = 3; say(h()); }" },
				{ "each pass of a loop", "7 7 ", "for (int i = 0; i < 2; ++i) { int h() { return P; } int P = 3; say(h()); }" },
				{ "code between them", "7 8 3 ", "int h() { return P; } say(h()); P = 8; int P = 3; say(h()); say(P);" },
			};
			for (const auto& row : table) {
				for (const std::string& source : { row[2], row[2] + computed }) {
					rows(head + "\n{ " + source + " }\no;", row[1], row[0] + ", in a block");
					rows(head + "\nvoid run() { " + source + " }\nrun();\no;", row[1], row[0] + ", in a body");
				}
			}
			for (const auto& place : { "{ int h() { return Q; } int Q = 3; say(h()); }", "void run() { int h() { return Q; } int Q = 3; say(h()); }\nrun();" }) {
				for (mode m : {mode::interp, mode::vm}) { check(run_on(m, head + "\n" + place).find("use of undeclared identifier 'Q'") != std::string::npos, place); }
			}
		});

		// A range-for's variable is each pass's own (guide, Functions): a lambda its body makes, kept past the pass, goes on with that pass's. A named
		// function kept from a pass holds none of its variables
		test("a_lambda_kept_from_a_range_for_keeps_its_own_pass", [this]() {
			const std::string head = "var kept = []; string o = \"\"; void say(var v) { o += `${v} `; } void all() { for (auto& f : kept) { say(f()); } } class D { int i = 0; D(int a) { i = a; } D(const D& d) { i = d.i + 10; } ~D() { say(`~${i}`); } }";
			struct pass_row { std::string what, expected; std::vector<std::string> sources; };
			const std::vector<pass_row> passes = {
				{ "an int", "1 2 3 ", { "for (auto i : [1, 2, 3]) { kept.push([=]() { return i; }); }", "all();" } },
				{ "written after the lambda was kept", "11 12 13 ", { "for (auto i : [1, 2, 3]) { kept.push([&]() { return i; }); i += 10; }", "all();" } },
				{ "written by the lambda", "2 3 3 4 4 ", { "for (auto i : [1, 2]) { kept.push([&]() { i += 1; return i; }); }", "say(kept[0]()); say(kept[0]()); say(kept[1]());", "all();" } },
				{ "a reference to the element", "2 3 51 [3, 51] ", { "array<int> xs = [1, 2]; for (auto& i : xs) { kept.push([&]() { i += 1; return i; }); }", "say(kept[0]()); xs[1] = 50;", "all(); say(xs);" } },
				{ "a declared type", "0.25 0.5 ", { "for (float i : [1, 2]) { kept.push([=]() { return i / 4; }); }", "all();" } },
				{ "a string's characters", "a b ", { "for (auto i : \"ab\") { kept.push([=]() { return `${i}`; }); }", "all();" } },
				{ "a utf8_string's characters", "a b ", { "for (auto i : utf8_string(\"ab\")) { kept.push([=]() { return `${i}`; }); }", "all();" } },
				{ "a map's entries", "a1 b2 ", { "for (auto i : {\"a\": 1, \"b\": 2}) { kept.push([=]() { return `${i.first}${i.second}`; }); }", "all();" } },
				{ "a map's entries by their names", "a1 b2 ", { "for (auto [k, v] : {\"a\": 1, \"b\": 2}) { kept.push([=]() { return `${k}${v}`; }); }", "all();" } },
				{ "a coroutine's values", "1 2 ", { "coroutine int g() { yield 1; yield 2; } for (auto i : g()) { kept.push([&]() { return i; }); }", "all();" } },
				{ "a coroutine given the variable", "1 10 2 20 ", { "for (auto i : [1, 2]) { coroutine int g(int n) { yield n; yield n * 10; } kept.push(g(i)); }", "for (auto& h : kept) { say(h.next()); say(h.next()); }" } },
				{ "objects, the second not kept", ". . ~12 . | 11 13 ~11 ~13 end ", { "array<D> xs = [D(1), D(2), D(3)]; for (auto i : xs) { if (i.i != 12) { kept.push([&]() { return i.i; }); } say(\".\"); } say(\"|\");", "all(); kept.erase(0); kept.erase(0); say(\"end\");" } },
				{ "objects, none kept", "11 ~11 12 ~12 | ", { "array<D> xs = [D(1), D(2)]; for (auto i : xs) { auto f = [&]() { return i.i; }; say(f()); } say(\"|\");" } },
				{ "objects beside kept lambdas and functions that name none", ". ~11 . ~12 | ", { "array<D> xs = [D(1), D(2)]; for (D i : xs) { int f() { return 1; } kept.push(f); kept.push([=]() { return 1; }); say(\".\"); } say(\"|\");" } },
				{ "a continue and a break", "6 2 3 ", { "for (auto i : [1, 2, 3, 4]) { kept.push([&]() { return i; }); if (i == 2) { continue; } if (i == 3) { break; } i += 5; }", "all();" } },
				{ "a continue out of a try", "1 2 ", { "for (auto i : [1, 2]) { kept.push([&]() { return i; }); try { if (i == 1) { continue; } } catch (e) { } }", "all();" } },
				{ "a loop in a loop", "111 121 112 122 ", { "for (auto i : [1, 2]) { for (auto j : [10, 20]) { kept.push([&]() { return i + j; }); } i += 100; }", "all();" } },
				{ "a name the program has too", "77 1 2 ", { "int i = 77; for (auto i : [1, 2]) { kept.push([&]() { return i; }); } say(i);", "all();" } },
				{ "two lambdas of one pass", "2 2 3 3 ", { "for (auto i : [1, 2]) { kept.push([&]() { i += 1; return i; }); kept.push([&]() { return i; }); }", "all();" } },
				{ "a lambda in a block of the body", "1 2 ", { "for (auto i : [1, 2]) { if (i > 0) { kept.push([&]() { return i; }); } }", "all();" } },
				{ "a throw out of the loop", "t 1 2 ", { "try { for (auto i : [1, 2, 3]) { kept.push([&]() { return i; }); if (i == 2) { throw \"t\"; } } } catch (e) { say(e); }", "all();" } },
			};
			for (const auto& [what, expected, sources] : passes) {
				std::string script = head;
				for (const std::string& source : sources) { script += "\n" + source; }
				rows(script + "\no;", expected, what);
			}
		});

		test("a_copied_object_rebinds_its_functions", [this]() {
			// a function declared in a method and stored in the object rebinds to the object's copy, as a [this] lambda does
			rows(R"JAI(
class K { public: int v = 1; var f = null; var g = null;
	void arm() { function read() -> int { return v; } f = read; g = [this]() { return v; }; }
	int callf() { return f(); }
	int callg() { return g(); }
}
K a = K();
a.arm();
K b = a;
b.v = 2;
to_string(a.callf()) + " " + to_string(b.callf()) + " " + to_string(a.callg()) + " " + to_string(b.callg());
)JAI", "1 2 1 2", "copy rebinding");

			// what it names beside it is the copy's too, and lives as long as the copy holds a function that names it
			const std::string head = "string o = \"\"; void say(var v) { o += `${v} `; } class K { int v = 1; var g = null; var h = null; ~K() { o += `~${v} `; } ";
			const std::string pair = "void mk() { int f() { return v; } int q() { return f() * 10 + v; } g = q; } }";
			struct row { std::string what, expected, source; };
			const std::vector<row> passes = {
				{ "each object's own fields", "11 55 22 55 ", pair + "K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g()); a.v = 2; say(a.g()); say(b.g());" },
				{ "a field written", "6 1 6 ", "void mk() { void f() { v += 1; } int q() { f(); return v; } g = q; } } K a; a.mk(); K b = a; b.v = 5; say(b.g()); say(a.v); say(b.v);" },
				{ "recursion", "5 5 ", "void mk() { int q(int n) { return n == 0 ? v : q(n - 1); } g = q; } } K a; a.mk(); K b = a; b.v = 5; a.g = null; say(b.g(0)); say(b.g(3));" },
				{ "the source lets go", "55 77 ", pair + "K a; a.mk(); K b = a; K c = b; c.v = 7; b.v = 5; a.g = null; say(b.g()); b.g = null; say(c.g());" },
				{ "return this", "7 ", "K mk() { int f() { return 2; } int q() { return f() + v; } g = q; return this; } } K a; K b = a.mk(); b.v = 5; a.g = null; say(b.g());" },
				{ "copied before the scope ends", "7 ", "K mk() { int f() { return 2; } int q() { return f() + v; } g = q; K c = this; g = null; return c; } } K a; K b = a.mk(); b.v = 5; o = \"\"; say(b.g());" },
				{ "two functions of one scope", "55 5 1 ", "void mk() { int f() { return v; } int q() { return f() * 10 + v; } g = q; h = f; } } K a; a.mk(); K b = a; b.v = 5; say(b.g()); say(b.h()); say(a.h());" },
				{ "a scope in a scope", "2 10 ", "void mk() { int f() { return v; } void in() { int q() { return f() + v; } g = q; } in(); } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g());" },
				{ "a block in the body", "11 55 ", "void mk() { int f() { return v; } if (v) { int q() { return f() * 10 + v; } g = q; } } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g());" },
				{ "in a constructor", "11 55 ", "K() { int f() { return v; } int q() { return f() * 10 + v; } g = q; } } K a; K b = a; b.v = 5; say(a.g()); say(b.g());" },
				{ "in a lambda of the object", "11 55 ", "void mk() { auto l = [this]() { int f() { return v; } int q() { return f() * 10 + v; } g = q; }; l(); } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g());" },
				{ "a name assigned", "100 500 ", "void mk() { int f() { return v; } int q() { return f(); } g = q; f = [this]() { return v * 100; }; } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g());" },
				{ "overloads", "11 51 5 52 ", "void mk() { int f() { return v; } int q(int n) { return f() * 10 + n; } int q(string t) { return f(); } g = q; } } K a; a.mk(); K b = a; b.v = 5; say(a.g(1)); say(b.g(1)); say(b.g(\"t\")); a.g = null; say(b.g(2));" },
				{ "in a [=] lambda", "11 55 55 ", "void mk() { int f() { return v; } int q() { return f(); } g = [=]() { return q() * 10 + v; }; } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); say(b.g()); a.g = null; say(b.g());" },
				{ "an enum beside it", "11 15 ", "void mk() { enum E { lo, hi } int q() { return E::hi * 10 + v; } g = q; } } K a; a.mk(); K b = a; b.v = 5; say(a.g()); a.g = null; say(b.g());" },
				{ "objects of an array", "55 77 11 ", pair + "array<K> xs; xs.push(K()); xs.push(K()); xs[0].mk(); xs[1].mk(); auto ys = xs; ys[0].v = 5; ys[1].v = 7; o = \"\"; say(ys[0].g()); say(ys[1].g()); say(xs[0].g());" },
				{ "a coroutine's sibling", "11 55 55 ", "void mk() { int f() { return v; } coroutine int q() { yield f() * 10 + v; } g = q; } } K a; a.mk(); K b = a; b.v = 5; say(a.g().next()); say(b.g().next()); a.g = null; say(b.g().next());" },
				{ "a paused coroutine's sibling", "11 55 11 ", "void mk() { int f() { return v; } coroutine int q() { while (true) { yield f() * 10 + v; } } h = q(); } } K a; a.mk(); say(a.h.next()); K b = a; b.v = 5; say(b.h.next()); say(a.h.next());" },
				{ "it dies with its last hold", "55 ~5 ~1 end ", pair + "{ K a; a.mk(); K b = a; b.v = 5; say(b.g()); a.g = null; b.g = null; } say(\"end\");" },
				{ "held outside the copy", "~1 55 ~5 end ", pair + "var k = null; { K a; a.mk(); K b = a; b.v = 5; k = b.g; a.g = null; b.g = null; } say(k()); k = null; say(\"end\");" },
			};
			for (const auto& [what, expected, source] : passes) { rows(head + source + "\no;", expected, what); }

			const std::filesystem::path p = std::filesystem::temp_directory_path() / "jai_lexical_names_inc_next.jai";
			std::ofstream(p, std::ios::binary | std::ios::trunc) << "int next() { return 10; }\n";
			rows(head + "void mk(string p) { include(p); int q() { return next() * 10 + v; } g = q; } } K a; a.mk(\"" + p.generic_string() + "\"); say(a.g()); K b = a; b.v = 5; say(b.g()); say(a.g()); a.g = null; say(b.g());\no;",
			     "101 105 101 105 ", "what a computed include declared there");
		});

		test("a_builtin_calls_back_from_a_scope", [this]() {
			// a builtin's callbacks from a body that declares its own tag(): a program function reads the program's, a function the body
			// declared the body's, a [] lambda the program's names; a callback that throws or calls another builtin leaves the body's names as they were
			rows(R"JAI(
function tag() -> int { return 5; }
int LAST = 0;
function by_tag(int a, int b) -> bool { LAST = tag(); return a > b; }
function boom(int a, int b) -> bool { LAST = tag(); throw "boom"; }
function from_scope() -> string {
	function tag() -> int { return 9; }
	auto keep = []() { return 0; };
	array<int> c = [3, 1, 2];
	c.sort(by_tag);
	string out = to_string(c[0]) + to_string(LAST) + " ";
	c.sort([](int a, int b) -> bool { LAST = 7; return a < b; });
	out += to_string(c[0]) + to_string(LAST) + " ";
	function own(int a, int b) -> bool { LAST = tag(); return a > b; }
	c.sort(own);
	out += to_string(c[0]) + to_string(LAST) + " ";
	try { c.sort(boom); } catch (e) { out += "caught " + to_string(LAST) + " "; }
	array<int> m = array::map(c, [](int v) -> int { array<int> inner = [v, 1]; inner.sort(by_tag); return inner[0] * 10 + LAST; });
	return out + to_string(tag() + keep()) + " " + to_string(m[0]);
}
from_scope() + "; " + from_scope();
)JAI", "35 17 39 caught 5 9 35; 35 17 39 caught 5 9 35", "a builtin's callbacks");
		});
	}
};

}
using lexical_name_tests = jai::foundry::tests::lexical_name_tests;
FOUNDRY_REGISTER(lexical_name_tests)
