// A class's one static method of a name whose body names nothing its class's static scope answers (no bare static field of the chain, no
// lambda or nested declaration) is called by its name as a namespace's function is: a probe of the cell the name reaches, which hands the
// call a plain function of the same declaration and its class's access, so the body forms the free function's program and its own calls
// enter it raw. Anything else keeps the static call. Every case holds the interpreter, the vm, the vm without
// proofs and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries the
// lever, and reads the vm's listing for the path the call took.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class static_call_tests : public suite {
public:
	static_call_tests() : suite("Static Calls") {}

	enum class which { interp, vm, vm_no_proofs, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (w == which::vm_no_proofs) { e->type_proofs(false); }
		stdlib::register_all(*e);
		e->add_include_path(jai::foundry::test_temp_directory().string());
		e->add_function("run_file", [raw = e.get()](const std::string& path) { raw->execute("include \"" + path + "\";"); });   // at program scope, whatever runs
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	// several executes on one engine: what each returns, joined
	static std::string run(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0, std::string* listing = nullptr) {
		auto e = make_for(w, miss_every);
		if (listing) { e->disassembly_sink([listing](const std::string& text, const std::string&) { *listing += text; *listing += "\n"; }); }
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	std::string all(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm_no_proofs, steps), label + ": vm, no proofs");
		check_eq(oracle, run(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
		std::string l;
		check_eq(oracle, run(which::vm, steps), label + ": vm");
		check_eq(oracle, run(which::vm, steps, 0, &l), label + ": the listed run");
		return l;
	}

	static std::string section(const std::string& l, const std::string& fn) {
		const size_t at = l.find(fn);
		return at == std::string::npos ? std::string("<missing ") + fn + ">" : l.substr(at, l.find("\n== ", at + 1) - at);
	}

	void forge_tests() override {
		test("a_static_whose_body_needs_no_class_scope_forms_the_free_functions_program", [this]() {
			const std::string l = all({R"JAI(
class M {
	static int fib(int n) { if (n < 2) { return n; } return M::fib(n - 2) + M::fib(n - 1); }
	static int clip(var v) { return v; }
	static int boom(int n) { if (n < 1) { return 1 / n; } return M::boom(n - 1); }
}
string a = ""; try { a = to_string(M::clip(2.5)); } catch (err) { a = err; }
string b = ""; try { b = to_string(M::boom(2)); } catch (err) { b = err; }
var f = M::fib;
to_string(M::fib(15)) + " " + a + " " + b + " " + reflect::type_of(M::fib) + " " + to_string(f(10));
)JAI"}, "610 Cannot return float from 'clip' (declared -> int) Division by zero function 55|", "a static over its parameters");
			const std::string fib = section(l, "== fib ");
			check_true(fib.find("GET_STATIC") == std::string::npos, "its calls probe the qualified name's cell: " + fib);
			// the calls run the plain function: a frame program entered raw (no general entry of the program at each call)
			auto e = make_for(which::vm);
			check_eq(std::string("610"), e->execute("class M { static int fib(int n) { if (n < 2) { return n; } return M::fib(n - 2) + M::fib(n - 1); } }\n"
			                                         "int go() { return M::fib(15); }\nto_string(go());").to_string(), "fib on the vm");
		});

		test("a_static_its_class_scope_answers_keeps_the_static_call", [this]() {
			// a bare static field: the static scope stays the call's. A bare sibling static and a class with a private member need none
			all({R"JAI(
class C {
	static int base = 5;
	static int add(int n) { return n + base; }
	static int twice(int n) { return n * 2; }
	static int both(int n) { return twice(n) + 1; }
}
class P {
private:
	static int helper(int n) { return n * 3; }
public:
	static int run(int n) { return P::helper(n) + 1; }
}
string out = to_string(C::add(1)) + " " + to_string(C::both(4)) + " " + to_string(P::run(5));
C::base = 50;
out + " " + to_string(C::add(1));
)JAI"}, "6 9 16 51|", "statics their class scope answers");
		});

		test("a_static_that_constructs_its_chains_private_constructor_keeps_its_access", [this]() {
			// a private constructor is its class's and its derived classes' to call: the plain function answers for its class
			const std::string l = all({R"JAI(
class Hidden {
	int a = 0;
private:
	Hidden() { a = 1; }
public:
	static shared_ptr<Hidden> make() { return new Hidden(); }
	static int three() { return Hidden().a + 2; }
}
class Kid : Hidden { static int five() { return Hidden().a + 4; } }
int go() { int s = 0; for (int i = 0; i < 3; ++i) { s = s + Hidden::make().a + Hidden::three(); } return s + Kid::five(); }
go();
)JAI", R"JAI(
class Open { int a = 1; }
class Heir : Open { static int six() { return Open().a + 5; } }
int run() { int s = 0; for (int i = 0; i < 3; ++i) { s = s + Heir::six(); } return s; }
run();
)JAI", R"JAI(
class Open { int a = 0; private: Open() { a = 2; } }
run();
)JAI"}, "17|18|21|", "statics that construct a private constructor's class");
			check_true(section(l, "== go ").find("GET_STATIC") == std::string::npos, "the static calls probe the cell: " + section(l, "== go "));
		});

		test("a_class_redefined_at_reload_is_the_one_its_qualified_call_reaches", [this]() {
			all({R"JAI(
class R { static int f(int n) { return n + 1; } }
int g(int n) { int s = 0; for (int k = 0; k < 3; ++k) { s = s + R::f(n + k); } return s; }
g(1);
)JAI", R"JAI(
class R { static int f(int n) { return n + 100; } }
0;
)JAI", "g(1);"}, "9|0|306|", "a static redefined between calls");
		});

		test("a_static_a_base_gains_takes_the_name_from_the_program_in_a_derived_static", [this]() {
			all({R"JAI(
int K = 3; const int C = 4; int f(int a) { return a + 5; }
class B {}
class D : B { static int k() { return K; } static int c() { return C; } static int g() { return f(1); } }
string go() { return `${D::k()} ${D::c()} ${D::g()}`; }
go();
)JAI", "class B { static int K = 30; static const int C = 40; static int f(int a) { return a + 50; } } 0;", "go();", "class B {} 0;", "go();"},
				"3 4 6|0|30 40 51|0|3 4 6|", "the next call of a derived static");
			all({R"JAI(
enum E { A = 3, C = 5 }
class Held { int A = 0; Held(int a) { A = a; } }
class B {}
class D : B { static int read(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s * 10 + cast<int>(E.A); } return s; } }
int go() { return D::read(3); }
go();
)JAI", "go();", "class B { static Held E = Held(7); } 0;", "go();", "class B {} 0;", "go();"}, "333|333|0|777|0|333|", "a value of the program's enum");
		});

		// the class changes under the static's own frame, its loop a cell block by then, or in an argument of the call that named it
		test("a_static_a_base_gains_is_read_by_the_derived_static_that_runs", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "static_late.jai") << "class B { static int K = 7; static int f(int a) { return a + 7; } static array<int> xs = [40, 50]; static Held E = Held(7); }";
			all({R"JAI(
int K = 3; array<int> xs = [4, 5]; int f(int a) { return a + 3; } void bring(string p) { run_file(p + ".jai"); } int late() { bring("static_late"); return 1; }
enum E { A = 3, C = 5 }
class Held { int A = 0; Held(int a) { A = a; } }
class B {}
class D : B {
	static int run(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) {
			if (i == 2000) { bring("static_late"); }
			s = (s * 3 + K + f(i) + xs[i % 2]) % 100003;
		}
		return s;
	}
	static int pick(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { if (i == n - 2) { bring("static_late"); } switch (i % 4) { case 1: s = s * 10 + K; break; default: s = (s + f(i)) % 1009; } }
		return s;
	}
	static int put(int n) { for (int i = 0; i < n; ++i) { if (i == 2000) { bring("static_late"); } K = K + 1; } return K; }
	static int z(int a) { return a * 100 + K; }
	static int value(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 2) { bring("static_late"); } s = s * 10 + cast<int>(E.A); } return s; }
}
int go(int w) { return w == 0 ? D::run(3000) : w == 1 ? D::pick(9) : w == 2 ? D::put(3000) : w == 3 ? D::value(4) : D::z(late()); }
go(0);
)JAI", "class B {} 0;", "go(1);", "class B {} 0;", "go(2);", "K;", "class B {} 0;", "go(3);", "class B {} 0;", "K = 3;", "go(4);", "go(4);"},
				"25357|0|551|0|1007|2003|0|3377|0|3|107|107|", "a static running while its base changes");
		});
	}
};

}

using static_call_tests = jai::foundry::tests::static_call_tests;
FOUNDRY_REGISTER(static_call_tests)
