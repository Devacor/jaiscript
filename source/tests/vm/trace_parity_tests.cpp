// The backends print identical error traces. A frame stands at the statement it runs; one whose parameters are still binding stands at its
// first statement as written (a constructor at its declaration), whatever the vm's normal form keeps first; the head of a range-for (a
// coroutine's next(), an element's bind) and the update of a for statement stand at the loop's header, where they are written. Each case
// holds the vm (proofs on and off), the vm's reference mode and injected misses to the interpreter's message, formatted trace and caught
// line, column and stack.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class trace_parity_tests : public suite {
public:
	trace_parity_tests() : suite("Trace Parity") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };

	// the uncaught error's message and the formatted trace, then what a catch around the same call sees
	static std::string trace_of(form a_form, const std::string& a_program, const std::string& a_call, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		std::string result;
		try { e->execute(a_program + "\n" + a_call + ";\n"); result = "no error"; }
		catch (const std::exception& ex) { result = std::string(ex.what()) + "\n" + e->format_stack_trace(); }
		try { result += " | " + e->execute("string out = \"\"; try { " + a_call + "; } catch (err) { out = `${err.line}:${err.column} ${err.stack}`; } out;").to_string(); }
		catch (const std::exception& ex) { result += std::string(" | throw: ") + ex.what(); }
		return result;
	}

	void agrees(const std::string& a_program, const std::string& a_call, const std::string& a_what, const std::string& a_expected) {
		const std::string interp = trace_of(form::interpreter, a_program, a_call);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, trace_of(form::vm, a_program, a_call), a_what + ": the vm");
		check_eq(interp, trace_of(form::vm_unproven, a_program, a_call), a_what + ": the vm without proofs");
		check_eq(interp, trace_of(form::vm_reference, a_program, a_call), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, trace_of(form::vm, a_program, a_call, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("an_aggregate_a_constructors_prologue_makes_is_a_frame_of_its_own", [this]() {
			const std::string program = R"JAI(
function bad(int i) -> int { array<int> q; return q[i]; }
class A {
	int x = 1;
	int y = bad(3);
}
class B : A {
	B(int n)
		: super(n) {}
}
class C { A a = A(5); }
void f() { B b(4); }
void g() { C c; }
)JAI";
			agrees(program, "f()", "a base its derived constructor gives arguments", "Array index 3 out of bounds for array of size 0\n  at bad (<script>:2)\n  at A (<script>:5)\n  at B (<script>:9)\n  at f (<script>:12)\n  at <script> (<script>:15)\n | 2:44 [\"<script>:2\", \"<script>:5\", \"<script>:9\", \"<script>:12\", \"<script>:1\"]");
			agrees(program, "g()", "a field's initializer", "Array index 3 out of bounds for array of size 0\n  at bad (<script>:2)\n  at A (<script>:5)\n  at C (<script>:11)\n  at g (<script>:13)\n  at <script> (<script>:15)\n | 2:44 [\"<script>:2\", \"<script>:5\", \"<script>:11\", \"<script>:13\", \"<script>:1\"]");
		});
		test("a_refused_by_value_bind_keeps_the_callees_frame_at_its_first_statement", [this]() {
			// an inlined callee's string parameter given an array, a class parameter given an unrelated class (no converting constructor),
			// the same bind inside a loop's block, and a kept (recursive) callee whose frame the call pushes
			agrees(R"JAI(
function f(string s) -> void {
	print(s);
}
function g() -> void { var a = [1]; f(a); }
)JAI", "g()", "a string parameter given an array", "Cannot pass array to parameter 's' of 'f' (declared string)\n  at f (<script>:3)\n  at g (<script>:5)\n  at <script> (<script>:7)\n | 3:9 [\"<script>:3\", \"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class C0 { public: int v = 0; }
class C6 { public: int w = 1; }
function rd(C0 c) -> int {
	return c.v;
}
function g() -> int { var x = C6(); return rd(x); }
)JAI", "g()", "a class parameter given an unrelated class", "Cannot convert C6 to C0 (no suitable single-argument constructor)\n  at rd (<script>:5)\n  at g (<script>:7)\n  at <script> (<script>:9)\n | 5:2 [\"<script>:5\", \"<script>:7\", \"<script>:1\"]");
			agrees(R"JAI(
function f(string s) -> int {
	return s.size();
}
function g() -> int { array<var> items = ["a", "bb", [3]]; int t = 0; for (int i = 0; i < 3; ++i) { t = t + f(items[i]); } return t; }
)JAI", "g()", "an element argument in a loop", "Cannot pass array to parameter 's' of 'f' (declared string)\n  at f (<script>:3)\n  at g (<script>:5)\n  at <script> (<script>:7)\n | 3:2 [\"<script>:3\", \"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
function f(string s, int n) -> int {
	if (n > 0) { return f(s, n - 1); }
	return s.size();
}
function g() -> int { var a = [1]; return f(a, 2); }
)JAI", "g()", "a kept callee", "Cannot pass array to parameter 's' of 'f' (declared string)\n  at f (<script>:3)\n  at g (<script>:6)\n  at <script> (<script>:8)\n | 3:2 [\"<script>:3\", \"<script>:6\", \"<script>:1\"]");
		});

		test("a_binding_frame_stands_at_its_first_statement_as_written", [this]() {
			// the normal form drops each callee's leading if (true): a refused bind, a default's raise and a conversion's or a copy's throw
			// still place the frame at the if, through every kind of call; a constructor's stands at its declaration
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
function f(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
}
var b = B();
var fp = f;
)JAI", "f(1, b)", "a refused bind", "Cannot convert B to A (no suitable single-argument constructor)\n  at f (<script>:5)\n  at <script> (<script>:13)\n | 5:2 [\"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
function f(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
}
var b = B();
var fp = f;
)JAI", "fp(1, b)", "a refused bind through a function value", "Cannot convert B to A (no suitable single-argument constructor)\n  at f (<script>:5)\n  at <script> (<script>:13)\n | 5:2 [\"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
class K {
public:
	int m(int x, A p) {
		if (true) {
			x = x + 1;
		}
		return x;
	}
}
var b = B();
K k = K();
)JAI", "k.m(1, b)", "a method's refused bind", "Cannot convert B to A (no suitable single-argument constructor)\n  at m (<script>:7)\n  at <script> (<script>:16)\n | 7:3 [\"<script>:7\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
var h = function(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
};
var b = B();
)JAI", "h(1, b)", "a lambda's refused bind", "Cannot convert B to A (no suitable single-argument constructor)\n  at <lambda> (<script>:5)\n  at <script> (<script>:12)\n | 5:2 [\"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
coroutine int gen(int x, A p) {
	if (true) {
		x = x + 1;
	}
	yield x;
}
var b = B();
)JAI", "gen(1, b).next()", "a coroutine's refused bind", "Cannot convert B to A (no suitable single-argument constructor)\n  at gen (<script>:5)\n  at <script> (<script>:12)\n | 5:2 [\"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
function less(A x, A y) -> bool {
	if (true) {
		x.a = x.a + 1;
	}
	return x.a < y.a;
}
array<var> v = [1, 2, 3];
)JAI", "v.sort(less)", "a comparator's refused bind", "Cannot convert int to A (no suitable single-argument constructor)\n  at less (<script>:4)\n  at <script> (<script>:11)\n | 4:2 [\"<script>:4\", \"<script>:1\"]");
			agrees(R"JAI(
int boom() { int z = 0; return 10 / z; }
function f(int x, int y = boom()) -> int {
	if (true) {
		x = x + 1;
	}
	return x + y;
}
function g() -> int { return f(1); }
)JAI", "g()", "a default's callee raises", "Division by zero\n  at boom (<script>:2)\n  at f (<script>:4)\n  at g (<script>:9)\n  at <script> (<script>:11)\n | 2:25 [\"<script>:2\", \"<script>:4\", \"<script>:9\", \"<script>:1\"]");
			agrees(R"JAI(
array<int> ys = [1];
function f(int x, int y = ys[5]) -> int {
	if (true) {
		x = x + 1;
	}
	return x + y;
}
function g() -> int { return f(1); }
)JAI", "g()", "a default raises", "Array index 5 out of bounds for array of size 1\n  at f (<script>:4)\n  at g (<script>:9)\n  at <script> (<script>:11)\n | 4:2 [\"<script>:4\", \"<script>:9\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; A(int v) { if (v > 0) { throw "conv"; } a = v; } }
function f(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
}
function g() -> int { return f(1, 5); }
)JAI", "g()", "a converting constructor throws", "conv\n  at A (<script>:2)\n  at f (<script>:4)\n  at g (<script>:9)\n  at <script> (<script>:11)\n | 2:54 [\"<script>:2\", \"<script>:4\", \"<script>:9\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; float to_float() { if (a > 0) { throw "tf"; } return 1.0; } }
function f(int k, float x) -> float {
	if (true) {
		k = k + 1;
	}
	return x + k;
}
function g() -> float { var a = A(); return f(1, a); }
)JAI", "g()", "a scalar parameter's to_float() throws", "tf\n  at to_float (<script>:2)\n  at f (<script>:4)\n  at g (<script>:9)\n  at <script> (<script>:11)\n | 2:62 [\"<script>:2\", \"<script>:4\", \"<script>:9\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; A() {} A(const A& o) { if (o.a > 0) { throw "copy"; } a = o.a; } }
function f(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
}
A q = A();
)JAI", "f(1, q)", "a copy constructor throws", "copy\n  at A (<script>:2)\n  at f (<script>:4)\n  at <script> (<script>:11)\n | 2:68 [\"<script>:2\", \"<script>:4\", \"<script>:1\"]");
			agrees(R"JAI(
[[warn_mode]];
class A { public: int a = 1; A() {} A(const A& o) { if (o.a > 0) { throw "copy"; } a = o.a; } }
function f(int x, A p) -> int {
	if (true) {
		x = x + 1;
	}
	return x;
}
A q = A();
)JAI", "print(f(1, q))", "an exact class's copy constructor throws", "copy\n  at A (<script>:3)\n  at f (<script>:5)\n  at <script> (<script>:12)\n | 3:68 [\"<script>:3\", \"<script>:5\", \"<script>:1\"]");
			agrees(R"JAI(
class A { public: int a = 1; }
class B { public: int b = 2; }
class C {
public:
	int c = 0;
	C(int x, A p) {
		if (true) {
			c = x;
		}
	}
}
var b = B();
)JAI", "C(1, b)", "a constructor's refused bind", "Cannot convert B to A (no suitable single-argument constructor)\n  at C (<script>:7)\n  at <script> (<script>:15)\n | 7:2 [\"<script>:7\", \"<script>:1\"]");
			agrees(R"JAI(
int boom() { int z = 0; return 10 / z; }
class C {
public:
	int c = 0;
	C(int x, int y = boom()) {
		if (true) {
			c = x;
		}
	}
}
)JAI", "C(1)", "a constructor's default raises", "Division by zero\n  at boom (<script>:2)\n  at C (<script>:6)\n  at <script> (<script>:13)\n | 2:25 [\"<script>:2\", \"<script>:6\", \"<script>:1\"]");
		});

		test("a_range_fors_head_stands_at_its_header", [this]() {
			// a coroutine the range-for drives raises in its next(), and an element of a var array refuses the loop variable's type
			agrees(R"JAI(
coroutine int co() {
	yield 1;
	int x = 9223372036854775807;
	x = x + 1;
	yield x;
}
function g() -> int {
	int s = 0;
	for (auto y : co()) {
		s = s + y;
	}
	return s;
}
)JAI", "g()", "a coroutine's next()", "Integer overflow in '+'\n  at co (<script>:5)\n  at g (<script>:10)\n  at <script> (<script>:16)\n | 5:4 [\"<script>:5\", \"<script>:10\", \"<script>:1\"]");
			agrees(R"JAI(
function g() -> int {
	var a = [1, 2, "three"];
	int s = 0;
	for (int x : a) {
		s = s + x;
	}
	return s;
}
)JAI", "g()", "an element's bind", "Cannot initialize 'x' (declared int) with string\n  at g (<script>:5)\n  at <script> (<script>:11)\n | 5:2 [\"<script>:5\", \"<script>:1\"]");
		});

		test("a_for_statements_update_stands_at_its_header", [this]() {
			// a counted loop's ++ overflowing, an update whose kept callee raises, one whose grafted callee raises, a grafted callee's own update
			// called from an update, and an update after nested loops in the body
			agrees(R"JAI(
function f() -> int {
	int s = 0;
	for (int i = 0; i < 4; ++i) {
		i = 9223372036854775807;
		s = s + 1;
	}
	return s;
}
)JAI", "f()", "a counted update", "Integer overflow in '++'\n  at f (<script>:4)\n  at <script> (<script>:11)\n | 4:2 [\"<script>:4\", \"<script>:1\"]");
			agrees(R"JAI(
function step(int i) -> int {
	if (i == 2) { throw "step refused"; }
	return i + 1;
}
function f() -> int {
	int s = 0;
	for (int i = 0; i < 9; i = step(i)) {
		s = s + i;
	}
	return s;
}
)JAI", "f()", "an update that calls", "step refused\n  at step (<script>:3)\n  at f (<script>:8)\n  at <script> (<script>:14)\n | 3:16 [\"<script>:3\", \"<script>:8\", \"<script>:1\"]");
			agrees(R"JAI(
function nx(int i) -> int {
	return i == 3 ? i * 4611686018427387904 : i + 1;
}
function f() -> int {
	int s = 0;
	for (int i = 0; i < 9; i = nx(i)) {
		s = s + i;
	}
	return s;
}
)JAI", "f()", "an update whose callee is grafted", "Integer overflow in '*'\n  at nx (<script>:3)\n  at f (<script>:7)\n  at <script> (<script>:13)\n | 3:2 [\"<script>:3\", \"<script>:7\", \"<script>:1\"]");
			agrees(R"JAI(
function walk(int n) -> int {
	int s = 0;
	for (int k = n; s < 3; ++k) {
		s = s + 1;
	}
	return s;
}
function f() -> int {
	int s = 0;
	for (int i = 0; i < 9; i = i + walk(9223372036854775806)) {
		s = s + i;
	}
	return s;
}
)JAI", "f()", "a grafted callee's own update", "Integer overflow in '++'\n  at walk (<script>:4)\n  at f (<script>:11)\n  at <script> (<script>:17)\n | 4:2 [\"<script>:4\", \"<script>:11\", \"<script>:1\"]");
			agrees(R"JAI(
function f() -> int {
	int s = 0;
	for (int i = 0; i < 4; ++i) {
		int k = 0;
		while (k < 2) {
			k = k + 1;
		}
		for (int j = 0; j < 2; ++j) {
			s = s + j;
		}
		if (i == 1) { i = 9223372036854775807; }
	}
	return s;
}
)JAI", "f()", "an update after nested loops", "Integer overflow in '++'\n  at f (<script>:4)\n  at <script> (<script>:17)\n | 4:2 [\"<script>:4\", \"<script>:1\"]");
		});
	}
};

}
using trace_parity_tests = jai::foundry::tests::trace_parity_tests;
FOUNDRY_REGISTER(trace_parity_tests)
