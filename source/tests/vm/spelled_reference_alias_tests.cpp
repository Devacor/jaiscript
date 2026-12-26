// `array<int>& x = rows[i];`, `const array<int>& x = rows[i];`, `shared_ptr<T>& x = nodes[i];`: a reference spelled with its type over an
// array element is the alias `auto&` is, in a block and on the general form, and what the binding admits is one text on the interpreter,
// the vm and the vm's reference mode, proofs on and off, and under injected misses where the build has them.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class spelled_reference_alias_tests : public suite {
public:
	spelled_reference_alias_tests() : suite("Spelled Reference Alias") {}

	enum class mode { interpreter, vm, vm_reference };
	struct outcome { std::string text; };

	static outcome run_on(mode m, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
		if (m == mode::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		outcome result;
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(mode::interpreter, script, proofs);
			const outcome vm = run_on(mode::vm, script, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(interp.text, vm.text, tag + ": the vm");
			check_eq(interp.text, run_on(mode::vm_reference, script, proofs).text, tag + ": the vm's reference mode");
			check_answer(expected, interp.text, tag + ": the value");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(mode::vm, script, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	static constexpr const char* k_tables = R"JAI(
class Node { int v = 5; }
array<array<int>> T_A = [];
var U_A = [];
array<shared_ptr<Node>> T_H = [];
var U_H = [];
class Holder {
public:
	array<array<int>> rows = [];
	array<shared_ptr<Node>> nodes = [];
	int own_ref(int n) { int s = 0; for (int i = 0; i < n; ++i) { array<int>& x = rows[i & 7]; s += x[1]; } return s; }
	int own_cref(int n) { int s = 0; for (int i = 0; i < n; ++i) { const array<int>& x = rows[i & 7]; s += x[1] + x[2]; } return s; }
	int own_handle(int n) { int s = 0; for (int i = 0; i < n; ++i) { const shared_ptr<Node>& x = nodes[i & 7]; s += x.v; } return s; }
}
Holder HOLD;
function fill() {
	T_A = []; U_A = []; T_H = []; U_H = []; HOLD.rows = []; HOLD.nodes = [];
	for (int i = 0; i < 8; ++i) {
		array<int> row = [i, i * 3 + 1, i * 5 + 2, 7];
		T_A.push(row); U_A.push(row); HOLD.rows.push(row);
		shared_ptr<Node> p = new Node(); p.v = i * 11 + 1;
		T_H.push(p); U_H.push(p); HOLD.nodes.push(p);
	}
}
)JAI";

	static constexpr const char* k_admission = R"JAI(
class Node { int v = 5; }
class Base { int v = 5; }
class Derived : Base { int w = 7; }
var U = [];
var U2 = [];
array<float> F = [1.5, 2.5];
array<array<int>> TI = [];
array<array<int>> T = [];
array<shared_ptr<Node>> T_H = [];
array<shared_ptr<Base>> HB = [];
function fill() {
	U = []; U2 = []; TI = []; T = []; T_H = []; HB = [];
	for (int i = 0; i < 6; ++i) { array<int> row = [i, i + 10]; U.push(row); TI.push(row); T.push(row); shared_ptr<Node> p = new Node(); p.v = i; T_H.push(p); }
	U[4] = F;
	U2.push([1, 2]); U2.push([1.5, 2.5]); U2.push(["a", "b"]);
	HB.push(new Base()); HB.push(new Derived()); HB.push(new Base());
}
)JAI";

	void forge_tests() override {
		test("a_spelled_array_reference_is_the_alias_auto_is", [this]() {
			everywhere(std::string(k_tables) + R"JAI(
function g_ref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { array<int>& x = T_A[i & 7]; s += x[1]; } return s; }
function g_cref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const array<int>& x = T_A[i & 7]; s += x[1] + x[2]; } return s; }
function u_ref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { array<int>& x = U_A[i & 7]; s += x[1]; } return s; }
function u_cref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const array<int>& x = U_A[i & 7]; s += x[1] + x[2]; } return s; }
function f_ref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { array<int>& x = HOLD.rows[i & 7]; s += x[1]; } return s; }
function l_cref(int n) -> int { array<array<int>> tab = T_A; int s = 0; for (int i = 0; i < n; ++i) { const array<int>& x = tab[i & 7]; s += x[1]; } return s; }
function g_write(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { array<int>& x = T_A[i & 7]; x[1] += 1; s += 1; } return s + T_A[3][1] + T_A[7][1]; }
fill();
to_string(g_ref(40)) + " " + to_string(g_cref(40)) + " " + to_string(u_ref(40)) + " " + to_string(u_cref(40)) + " " + to_string(f_ref(40)) + " " + to_string(l_cref(40))
	+ " " + to_string(HOLD.own_ref(40)) + " " + to_string(HOLD.own_cref(40)) + " " + to_string(g_write(40))
)JAI", "460 1240 460 1240 460 460 460 1240 82", "array references");
		});

		test("a_spelled_handle_reference_is_the_alias_auto_is", [this]() {
			everywhere(std::string(k_tables) + R"JAI(
function g_ref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node>& x = T_H[i & 7]; s += x.v; } return s; }
function g_cref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const shared_ptr<Node>& x = T_H[i & 7]; s += x.v; } return s; }
function u_ref(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node>& x = U_H[i & 7]; s += x.v; } return s; }
function g_write(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Node>& x = T_H[i & 7]; x.v += 1; s += 1; } return s + T_H[3].v + U_H[7].v; }
fill();
to_string(g_ref(40)) + " " + to_string(g_cref(40)) + " " + to_string(u_ref(40)) + " " + to_string(HOLD.own_handle(40)) + " " + to_string(g_write(40))
)JAI", "1580 1580 1580 1580 162", "handle references");
		});

		// a function<void(int&)> ahead of the first int& made the engine's int& a type without a name: "declared unknown"
		test("a_refused_reference_is_named_as_it_is_declared", [this]() {
			everywhere(R"JAI(function<void(int&)> HOLD = [](int& x) { x = 1; };
const var U = {"a": [1, 2]}; var TEXT = "t";
string said(function<void()> f) { try { f(); return "bound\n"; } catch (e) { return `${e}\n`; } }
array<int>& whole() { return U["a"]; }
var& any() { return U["a"]; }
said([]() { int& r = U["a"][1]; }) + said([]() { int& r = TEXT; }) + said([]() { var& r = U["a"]; }) + said([]() { array<int>& r = U["a"]; }) +
	said([]() { for (var& x : U["a"]) { x = 1; } }) + said([]() { whole(); }) + said([]() { any(); })
)JAI", R"(Cannot bind 'r' (declared int&) to 'U[...][1]' of const 'U'; declare it const int& or auto&
Cannot initialize 'r' (declared int&) with string
Cannot bind 'r' (declared var&) to 'U[...]' of const 'U'; declare it const var& or auto&
Cannot bind 'r' (declared array<int>&) to 'U[...]' of const 'U'; declare it const array<int>& or auto&
Cannot bind 'x' (declared var&) to an element of const 'U'; declare it const var& or auto&
Cannot return 'U[...]' of const 'U' from 'whole' by reference (declared -> array<int>&); return it by value
Cannot return 'U[...]' of const 'U' from 'any' by reference (declared -> var&); return it by value
)", "declared types in texts");
		});

		test("an_element_of_another_type_raises_where_its_binding_runs", [this]() {
			everywhere(std::string(k_admission) + R"JAI(
function refusal() -> string { int s = 0; try { for (int i = 0; i < 6; ++i) { array<int>& x = U[i]; s += x[1]; } } catch (e) { return to_string(s) + " " + e; } return to_string(s); }
function const_refusal() -> string { int s = 0; try { for (int i = 0; i < 6; ++i) { const array<int>& x = U[i]; s += x[1]; } } catch (e) { return to_string(s) + " " + e; } return to_string(s); }
fill();
refusal() + " | " + const_refusal()
)JAI", "46 Cannot initialize 'x' (declared array<int>&) with array | 46 Cannot initialize 'x' (declared array<int>&) with array", "a refused element");
		});

		test("a_const_reference_of_another_type_holds_a_converted_copy", [this]() {
			// the copy is the declaration's own, so the element's later value does not show through it
			everywhere(std::string(k_admission) + R"JAI(
function const_converts() -> string { string out = ""; for (int i = 0; i < 6; ++i) { const array<float>& x = TI[i & 3]; TI[i & 3][1] = TI[i & 3][1] + 100; out += to_string(x[1]) + ","; } return out; }
fill();
const_converts()
)JAI", "10.0,11.0,12.0,13.0,110.0,111.0,", "a converted copy");
		});

		// the binding admits an untyped literal whatever it holds, and each element read through the reference is held to int
		test("an_untyped_literal_binds_and_its_elements_are_held_to_the_declared_type", [this]() {
			everywhere(std::string(k_admission) + R"JAI(
function lenient() -> string { string out = ""; for (int i = 0; i < 3; ++i) { array<int>& x = U2[i]; try { out += to_string(x[0]) + ","; } catch (e) { out += e + ","; } } return out; }
fill();
lenient()
)JAI", "1,Reference to an 'array<int>' now names an array holding a 'float',Reference to an 'array<int>' now names an array holding a 'string',", "an untyped literal's element");
		});

		test("a_base_handle_reference_binds_an_element_that_holds_a_subclass", [this]() {
			// the table declares its elements shared_ptr<Base>: the reference binds each whatever handle it holds, in a block with no miss,
			// and the const form names the element (it sees the handle a later store puts there)
			everywhere(std::string(k_admission) + R"JAI(
function base_handle(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<Base>& x = HB[i & 1]; s += x.v; } return s; }
fill();
HB[0].v = 3;
to_string(base_handle(40))
)JAI", "160", "a subclass handle in a block");
			everywhere(std::string(k_admission) + R"JAI(
function const_base_handle() -> string { string out = ""; for (int i = 0; i < 3; ++i) { const shared_ptr<Base>& x = HB[i]; HB[i] = new Base(); HB[i].v = 50 + i; out += to_string(x.v) + ","; } return out; }
fill();
const_base_handle()
)JAI", "50,51,52,", "a const reference names the element");
		});

		// a reference keeps its type: a callee that stores an array<float> where the reference's array<int> element was makes its next use
		// raise; an untyped element (one the binding admits whatever it holds) and a same-typed replacement read through
		test("a_retyped_element_under_a_local_declared_reference_raises_at_its_next_use", [this]() {
			everywhere(std::string(k_admission) + R"JAI(
function retype(int k) { U[k] = F; }
function retyped() -> string { string out = ""; try { for (int i = 0; i < 6; ++i) { array<int>& x = U[i & 1]; retype(i & 1); out += to_string(x[1]) + ","; } } catch (e) { return out + e; } return out; }
fill();
retyped()
)JAI", "Reference to an 'array<int>' now names an 'array<float>'", "a retyped element");
			everywhere(std::string(k_admission) + R"JAI(
var M = [];
map<string, float> MF = {"a": 1.5};
function swap_map() { M[0] = MF; }
function retyped_map() -> string { map<string, int> m = {"a": 1}; M.push(m); map<string, int>& r = M[0]; swap_map(); try { return to_string(r["a"]); } catch (e) { return e; } }
retyped_map()
)JAI", "Reference to a 'map<string,int>' now names a 'map<string,float>'", "a retyped map");
			everywhere(std::string(k_admission) + R"JAI(
function same_type(int k) { array<int> r = [7, 8]; U[k] = r; }
function same() -> string { fill(); array<int>& x = U[0]; same_type(0); return to_string(x[1]); }
same()
)JAI", "8", "a same-typed replacement");
		});

		// an untyped container under a declared typed reference: each element read or write through the reference is checked against the
		// declared element type (a typed container is its own guard and pays nothing)
		test("an_untyped_container_under_a_typed_reference_checks_each_element", [this]() {
			const std::string reads = "Reference to an 'array<int>' now names an array holding a 'float'";
			everywhere(R"JAI(
var U = [[1, 2], [3, 4]];
function swap_in() { U[0] = [1.5, 2.5]; }
function use() -> string { array<int>& x = U[0]; string before = to_string(x[1]); swap_in(); try { return before + " " + to_string(x[1]); } catch (e) { return before + " " + e; } }
use()
)JAI", "2 " + reads, "a callee replaces the element with an untyped array of floats");
			everywhere(R"JAI(
var V = [[1.5, 2.5]];
function bound() -> string { array<int>& r = V[0]; try { return to_string(r[0]); } catch (e) { return e; } }
bound()
)JAI", reads, "bound to an untyped array of floats");
			everywhere(R"JAI(
var X = [[1, 2]];
function in_place() -> string { array<int>& r = X[0]; X[0][1] = 2.5; string out = to_string(r[0]) + " "; try { return out + to_string(r[1]); } catch (e) { return out + e; } }
in_place()
)JAI", "1 " + reads, "a store through the var, read through the reference");
			everywhere(R"JAI(
var X = [[1, 2]];
function writes() -> string {
	array<int>& r = X[0];
	var f = 2.5;
	string out = "";
	try { r[0] = f; } catch (e) { out += e + "|"; }
	try { r.push(f); } catch (e) { out += e + "|"; }
	r[1] = 9; r.push(4);
	return out + to_string(X[0]);
}
writes()
)JAI", "Cannot assign 'float' to element of type 'int'|Cannot push 'float' to array<int>|[1, 9, 4]", "writes through the reference");
			everywhere(R"JAI(
var X = [[1, 2], [3]];
function walked() -> string { array<int>& r = X[0]; X[0].push(0.5); int s = 0; try { for (auto v : r) { s += 1; } return to_string(s); } catch (e) { return to_string(s) + " " + e; } }
walked()
)JAI", "2 " + reads, "a range-for over the reference");
			everywhere(R"JAI(
var M = [{"a": 1}];
function mapped() -> string { map<string, int>& m = M[0]; M[0]["b"] = 0.5; string out = to_string(m["a"]) + " "; try { return out + to_string(m["b"]); } catch (e) { return out + e; } }
mapped()
)JAI", "1 Reference to a 'map<string,int>' now names a map holding a 'float'", "a map's value");
			everywhere(R"JAI(
var V = [[1, 2], [3, 4]];
function sum() -> int { int s = 0; for (int i = 0; i < 4; ++i) { array<int>& r = V[i & 1]; s += r[0] + r[1]; } return s; }
sum()
)JAI", "20", "ints in an untyped array read through");
		});

		// every other door to an element of an untyped container under a declared typed reference: a parameter, a program-scope reference,
		// a computed index, a compound, an insert, the loop forms, a map's store and its loop
		test("every_element_door_of_an_untyped_container_under_a_typed_reference_checks", [this]() {
			const std::string reads = "Reference to an 'array<int>' now names an array holding a 'float'";
			everywhere(R"JAI(
var U = [[1, 2.5, 3]];
function door(function f) -> string { try { return to_string(f()); } catch (e) { return e; } }
function param(array<int>& p) -> string { return to_string(p[0]) + " " + to_string(p[1]); }
function computed() -> string { array<int>& r = U[0]; int k = 0; return to_string(r[k + 1]); }
function compound() -> string { array<int>& r = U[0]; r[1] += 1; return to_string(U[0]); }
function stepped() -> string { array<int>& r = U[0]; r[1]++; return to_string(U[0]); }
function inserted() -> string { var W = [[1, 2]]; array<int>& r = W[0]; var f = 0.5; try { r.insert(0, f); } catch (e) { return e; } return to_string(W[0]); }
function by_value() -> string { array<int>& r = U[0]; string s = ""; try { for (auto v : r) { s += to_string(v) + ","; } } catch (e) { return s + e; } return s; }
function by_ref() -> string { array<int>& r = U[0]; string s = ""; try { for (auto& v : r) { s += to_string(v) + ","; } } catch (e) { return s + e; } return s; }
function typed_ref() -> string { var W = [[1, 2, 3]]; array<int>& r = W[0]; for (int& v : r) { v = v * 10; } return to_string(W[0]); }
function stored() -> string { var W = [[1, 2]]; array<int>& r = W[0]; for (auto& v : r) { var f = 0.5; try { v = f; } catch (e) { return e; } } return "stored"; }
array<int>& G = U[0];
string top = "";
try { top = to_string(G[0]) + " " + to_string(G[1]); } catch (e) { top = e; }
door([]() { return param(U[0]); }) + "|" + door(computed) + "|" + door(compound) + "|" + door(stepped) + "|" + door(inserted) + "|" +
	door(by_value) + "|" + door(by_ref) + "|" + door(typed_ref) + "|" + door(stored) + "|" + top
)JAI", reads + "|" + reads + "|" + reads + "|" + reads + "|Cannot insert 'float' into array<int>|1," + reads + "|1," + reads + "|[10, 20, 30]|Cannot assign 'float' to element of type 'int'|" + reads, "each door");
			everywhere(R"JAI(
var M = [{"a": 1, "b": 0.5}];
function door(function f) -> string { try { return to_string(f()); } catch (e) { return e; } }
function store() -> string { map<string, int>& m = M[0]; var f = 1.5; try { m["c"] = f; } catch (e) { return e; } return "stored"; }
function walk() -> string { map<string, int>& m = M[0]; string s = ""; try { for (auto& [k, v] : m) { s += k + "=" + to_string(v) + ","; } } catch (e) { return s + e; } return s; }
function fine() -> string { var N = [{"a": 1, "b": 2}]; map<string, int>& m = N[0]; m["c"] = 3; int s = 0; for (auto& [k, v] : m) { s += v; } return to_string(s); }
door(store) + "|" + door(walk) + "|" + door(fine)
)JAI", "Cannot assign 'float' to element of type 'int'|a=1,Reference to a 'map<string,int>' now names a map holding a 'float'|6", "a map's doors");
		});

		// a typed lane or a block over a name the checker proves array<int>& never lands an element of an untyped container without the
		// reference's check (it landed 2.5 under the int proof); the typed shapes in a function, with proofs on and off
		// an element operation through a declared container reference over an untyped container holds the element it touches; a
		// whole-container operation holds every element (a map's every key and value) first; size() and empty() hold nothing
		test("an_element_operation_holds_the_element_it_touches_and_a_whole_container_operation_every_element", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var f25 = 2.5;
var W = [1, 2.5, 3];
var L = [1, 2, 2.5];
var F = [2.5, 1, 2];
var G = [1, 2, 3];
array<int>& w = W; array<int>& l = L; array<int>& f = F; array<int>& g = G;
string out = "";
out += door([]() { return w.back(); }) + "|";
out += door([]() { return l.back(); }) + "|";
out += door([]() { return l.last(); }) + "|";
out += door([]() { return w.front(); }) + "|";
out += door([]() { return f.first(); }) + "|";
out += door([]() { var P = [1, 2.5]; array<int>& p = P; return p.pop(); }) + "|";
out += door([]() { return w.size(); }) + "|";
out += door([]() { return w.empty(); }) + "|";
out += door([]() { return w.contains(1); }) + "|";
out += door([]() { return w.index_of(3); }) + "|";
out += door([]() { w.filter([](var x) { return true; }); return W; }) + "|";
out += door([]() { int n = 0; w.for_each([&](var x) { n += 1; }); return n; }) + "|";
out += door([]() { w.sort(); return W; }) + "|";
out += door([]() { return g.contains(2); }) + "|";
out += door([]() { g.filter([](var x) { return x > 1; }); return G; }) + "|";
out += door([]() { g.append([4, f25]); return 0; }) + "|";
out;
)JAI", "3|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|1|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|3|false|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|true|[2, 3]|Cannot push 'float' to array<int>|", "the methods through an array reference");
		});

		test("a_map_reference_holds_its_keys_and_values_to_the_declared_types", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }

var M = {"a": 1, "b": 2.5};
var K = {"a": 1, 7: 2};
var k5 = 5;
map<string, int>& m = M; map<string, int>& k = K;
string out = "";
out += door([]() { return m[k5]; }) + "|";
out += door([]() { m[k5] = 3; return 0; }) + "|";
out += door([]() { return m["a"]; }) + "|";
out += door([]() { return m.keys().size(); }) + "|";
out += door([]() { return k["a"]; }) + "|";
out += door([]() { return k.keys().size(); }) + "|";
out += door([]() { int n = 0; for (auto [kk, v] : k) { n += 1; } return n; }) + "|";
out += door([]() { return k.size(); }) + "|";
out += door([]() { var o = {"z": 2.5}; m.merge(o); return 0; }) + "|";
out;
)JAI", "Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|1|Reference to a 'map<string,int>' now names a map holding a 'float'|1|Reference to a 'map<string,int>' now names a map keyed by an 'int'|Reference to a 'map<string,int>' now names a map keyed by an 'int'|2|Cannot store 'float' in map value of type 'int'|", "the map reference");
		});

		test("a_map_method_that_finds_one_entry_holds_that_entry_and_answers_a_key_as_a_typed_map", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }

var M = {"a": 1, "b": 2.5};
M[5] = 3;
var k5 = 5; var k6 = 6;
map<string, int>& m = M;
map<string, int> T = {"a": 1};
string out = "";
out += door([]() { return m.get("a"); }) + "|";
out += door([]() { return m.contains("a"); }) + "|";
out += door([]() { return m.has("zz"); }) + "|";
out += door([]() { return m.get("zz", 9); }) + "|";
out += door([]() { return m.get("b"); }) + "|";
out += door([]() { return m.contains(k5); }) + "|";
out += door([]() { return to_string(m.contains(k6)) + "/" + to_string(T.contains(k6)); }) + "|";
out += door([]() { return to_string(m.get(k6, 7)) + "/" + to_string(T.get(k6, 7)); }) + "|";
out += door([]() { return m.erase("b"); }) + "|";
out += door([]() { return M.size(); }) + "|";
out += door([]() { return m.erase("a"); }) + "|";
out += door([]() { return m.remove(k6); }) + "|";
out += door([]() { int n = 0; for (int i = 0; i < 3; ++i) { if (m.contains("zz")) { n += 1; } } return n; }) + "|";
out;
)JAI", "1|true|false|9|Reference to a 'map<string,int>' now names a map holding a 'float'|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|Cannot use 'int' as a key of type 'string'|Reference to a 'map<string,int>' now names a map holding a 'float'|3|true|Cannot use 'int' as a key of type 'string'|0|", "the map methods through a map reference");
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
enum Color { red, green }

var U = {};
U[Color.red] = 1;
map<Color, int>& r = U;
map<Color, int> T = {};
T[Color.red] = 1;
var s = "x";
string typed_get = door([]() { return T.get(s); });
string typed_has = door([]() { return T.contains(s); });
string out = "";
out += door([]() { return r.get(Color.red); }) + "|";
out += (door([]() { return r.get(s); }) == typed_get ? "get as typed" : "get differs") + "|";
out += (door([]() { return r.contains(s); }) == typed_has ? "contains as typed" : "contains differs") + "|";
out;
)JAI", "1|get as typed|contains as typed|", "an enum-keyed map reference's method keys");
		});

		test("a_module_transform_over_the_reference_takes_its_methods_rule", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var f25 = 2.5;

var W = [1, 2.5, 3];
var G = [1, 2, 3];
array<int>& w = W; array<int>& g = G;
var M = {"a": 1, "b": 2.5};
var N = {"a": 1};
map<string, int>& m = M; map<string, int>& n = N;
string out = "";
out += door([]() { return array::slice(w, 0, 1); }) + "|";
out += door([]() { return array::reverse(w); }) + "|";
out += door([]() { return array::filter(w, [](var x) { return true; }); }) + "|";
out += door([]() { return array::sort(w); }) + "|";
out += door([]() { return array::map(w, [](var x) { return x; }); }) + "|";
out += door([]() { return array::filter(g, [](var x) { return x > 1; }); }) + "|";
out += door([]() { return array::fill(g, f25); }) + "|";
out += door([]() { return array::concat(g, [f25]); }) + "|";
out += door([]() { var c = array::resize(g, 4); c.push(f25); return c; }) + "|";
out += door([]() { return map::filter(m, [](var k, var v) { return true; }); }) + "|";
out += door([]() { var o = {"z": 2.5}; return map::merge(n, o); }) + "|";
out += door([]() { var o = {"z": 2}; var c = map::merge(n, o); c["y"] = 2.5; return c.size(); }) + "|";
out;
)JAI", "[1]|[3, 2.5, 1]|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|[2, 3]|Cannot push 'float' to array<int>|Cannot push 'float' to array<int>|[1, 2, 3, 0, 2.5]|Reference to a 'map<string,int>' now names a map holding a 'float'|Cannot store 'float' in map value of type 'int'|3|", "the array and map transforms over a reference");
		});

		test("a_level_below_the_reference_holds_its_declared_type", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var f25 = 2.5;

var N = [[1, 2], [3, 4.5]];
array<array<int>>& n = N;
string out = "";
out += door([]() { return n[0][1]; }) + "|";
out += door([]() { return n[1][1]; }) + "|";
out += door([]() { return n[1][0]; }) + "|";
out += door([]() { n[0][1] = f25; return 0; }) + "|";
out += door([]() { for (auto& row : n) { row[0] = f25; } return 0; }) + "|";
out += door([]() { int& e = n[0][0]; return e; }) + "|";
out += door([]() { auto c = n[1]; return c; }) + "|";
out + " " + to_string(N);
)JAI", "2|Reference to an 'array<array<int>>' now names an array holding a 'float'|Reference to an 'array<array<int>>' now names an array holding a 'float'|Cannot assign 'float' to element of type 'int'|Cannot assign 'float' to element of type 'int'|1|Reference to an 'array<array<int>>' now names an array holding a 'float'| [[1, 2], [3, 4.5]]", "the nested levels");
		});

		test("an_element_reference_minted_through_the_reference_holds_each_read", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var U2 = [1, 2];
array<int>& r2 = U2;
function fv(var& x) -> string { U2[0] = 2.5; return to_string(x); }
var V3 = [1, 2];
array<int>& r3 = V3;
string out = "";
out += door([]() { return fv(r2[0]); }) + "|";
out += door([]() { string s = ""; for (auto& x : r3) { V3[0] = 2.5; s += to_string(x); } return s; }) + "|";
out += door([]() { var V4 = [1, 2]; array<int>& r4 = V4; int& e = r4[1]; V4[1] = "s"; return e; }) + "|";
out;
)JAI", "Reference to an 'int' now names a 'float'|Reference to an 'int' now names a 'float'|Reference to an 'int' now names a 'string'|", "the live reads");
		});

		test("a_reference_an_element_method_returns_holds_each_read_as_a_subscripts_does", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var G = {"a": [1, 2]};
map<string, array<int>>& g = G;
function rd(var& x) -> string { G["a"].push(4.5); return to_string(x[2]); }
string out = "";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; var& x = m["a"]; M["a"].push(2.5); return x[2]; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; var& x = m.get("a"); M["a"].push(2.5); return x[2]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r[1]; U[1].push(2.5); return x[1]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r.back(); U[1].push(2.5); return x[1]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r.last(); U[1].push(2.5); return x[1]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r.front(); U[0].push(2.5); return x[2]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r.first(); U[0].push(2.5); return x[2]; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r[1]; var f = 2.5; x.push(f); return U; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; auto& x = r.back(); var f = 2.5; x.push(f); return U; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; var& x = m.get("a"); var f = 2.5; x.push(f); return M; }) + "|";
out += door([]() { return rd(g.get("a")); }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; var d = [1, 2.5]; var& x = m.get("b", d); return x[1]; }) + "|";
out += door([]() { map<string, array<int>> T = {"a": [1, 2]}; var d = [1, 2.5]; var& x = T.get("b", d); return x[1]; }) + "|";
out += door([]() { var M = {"a": 1}; map<string, int>& m = M; return m.get("a"); }) + "|";
out;
)JAI", "Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Cannot push 'float' to array<int>|Cannot push 'float' to array<int>|Cannot push 'float' to array<int>|Reference to an 'array<int>' now names an array holding a 'float'|2.5|2.5|1|", "the references the element methods return");
		});

		test("a_callbacks_element_reference_holds_each_read_as_a_range_fors_does", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
string out = "";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; for (auto& x : r) { U[0].push(2.5); s = to_string(x[x.size() - 1]); break; } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.for_each([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; r.for_each([&](auto& x, int i) { if (i == 0) { U[0].push(2.5); s = to_string(x[x.size() - 1]); } }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.map([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return 0; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.filter([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return true; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.reduce([&](var a, auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return a; }, 0); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.find([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return false; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.find_index([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return false; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.some([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return false; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.every([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return true; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.remove_if([&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return false; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; r.sort([&](auto& a, auto& b) { if (f) { f = false; U[0].push(2.5); U[1].push(2.5); s = to_string(a[a.size() - 1]); } return a.size() < b.size(); }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; var kept = array::filter(r, [&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return true; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; bool f = true; var mapped = array::map(r, [&](auto& x) { if (f) { f = false; U[0].push(2.5); s = to_string(x[x.size() - 1]); } return 0; }); return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; m.remove_if([&](string k, auto& v) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); return false; }); return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; m.filter([&](string k, auto& v) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); return true; }); return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; var kept = map::filter(m, [&](string k, auto& v) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); return true; }); return s; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; string s = ""; r.for_each([&](auto& x) { var f = 2.5; x.push(f); }); return U; }) + "|";
out += door([]() { var U = [[1, 2], [3]]; array<array<int>>& r = U; int n = 0; r.for_each([&](auto& x) { n += x.size(); }); var M = {"a": [1, 2]}; map<string, array<int>>& m = M; m.filter([&](string k, auto& v) { n += v.size(); return true; }); return n; }) + "|";
out;
)JAI", "Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Cannot push 'float' to array<int>|5|", "a callback's reference through the reference");
		});

		test("a_structured_bindings_names_hold_each_read_as_the_loop_variables_members_do", [this]() {
			everywhere(R"JAI(
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
string out = "";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; for (auto& e : m) { M["a"].push(2.5); s = to_string(e.second[e.second.size() - 1]); } return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; for (auto& [k, v] : m) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); } return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; for (const auto& [k, v] : m) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); } return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; string s = ""; for (auto [k, v] : m) { M["a"].push(2.5); s = to_string(v[v.size() - 1]); } return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; for (auto& [k, v] : m) { var f = 2.5; v.push(f); } return M; }) + "|";
out += door([]() { var M = {"a": [1, 2], "b": [3]}; map<string, array<int>>& m = M; string s = ""; for (auto& [k, v] : m) { s += k + to_string(v.size()); } return s; }) + "|";
out += door([]() { var M = {"a": [1, 2]}; map<string, array<int>>& m = M; for (auto& [k, v] : m) { [[warn_mode]]; k = "z"; } return M; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; string s = ""; for (auto& x : r) { auto& b = x[1]; U[0][1] = 2.5; s = to_string(b); break; } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; string s = ""; for (auto& [a, b] : r) { U[0][1] = 2.5; s = to_string(b); break; } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; string s = ""; for (const auto& [a, b] : r) { U[0][1] = 2.5; s = to_string(b); break; } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; string s = ""; for (auto [a, b] : r) { U[0][1] = 2.5; s = to_string(b); break; } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; for (auto& [a, b] : r) { var f = 2.5; a = f; break; } return U; }) + "|";
out += door([]() { var U = [[1]]; array<array<int>>& r = U; string s = ""; for (auto& [a, b] : r) { s = to_string(a); } return s; }) + "|";
out += door([]() { var U = [[1]]; array<array<int>>& r = U; string s = ""; for (auto [a, b] : r) { s = to_string(a) + to_string(b); } return s; }) + "|";
out += door([]() { var M = {"a": [[1, 2]]}; map<string, array<array<int>>>& m = M; string s = ""; for (auto& [k, v] : m) { for (auto& [a, b] : v) { M["a"][0][1] = 2.5; s = to_string(b); } } return s; }) + "|";
out += door([]() { var U = [[1, 2], [3, 4]]; array<array<int>>& r = U; int n = 0; for (auto& [a, b] : r) { n += a + b; } return n; }) + "|";
out;
)JAI", "Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|Reference to an 'array<int>' now names an array holding a 'float'|2|Cannot push 'float' to array<int>|a2b1|Cannot mutate 'k': map keys are read-only|Reference to an 'int' now names a 'float'|Reference to an 'int' now names a 'float'|Reference to an 'int' now names a 'float'|2|Cannot assign 'float' to element of type 'int'|Array index 1 out of bounds for array of size 1|1null|Reference to an 'int' now names a 'float'|10|", "a structured binding's names through the reference");
		});

		test("a_name_the_container_has_no_method_for_raises_its_own_text", [this]() {
			// the run time's texts, which strict loading refuses for these names: warn_mode keeps the script loading
			everywhere(R"JAI([[warn_mode]];
function door(function fn) -> string { try { return to_string(fn()); } catch (e) { return e; } }
var U = [1, 2.5];
array<int>& r = U;
var M = {"a": 2.5};
map<string, int>& m = M;
string out = "";
out += door([]() { return r.nosuch(); }) + "|";
out += door([]() { return r.get(0, 0); }) + "|";
out += door([]() { return m.nosuch(); }) + "|";
out += door([]() { return m.push(1); }) + "|";
out += door([]() { return r.contains(1); }) + "|";
out += door([]() { return m.keys(); }) + "|";
out;
)JAI", "array has no member 'nosuch'|array has no member 'get'|map has no member 'nosuch'; read the key as [\"nosuch\"]|map has no member 'push'; read the key as [\"push\"]|Reference to an 'array<int>' now names an array holding a 'float'|Reference to a 'map<string,int>' now names a map holding a 'float'|", "an unknown name through the reference");
			const std::string head = "var U = [1, 2.5];\narray<int>& r = U;\nvar M = {\"a\": 2.5};\nmap<string, int>& m = M;\n";
			const std::pair<std::string, std::string> refused[] = {
				{ "r.nosuch();", "no member 'nosuch' on 'array<int>'" }, { "r.get(0, 0);", "no member 'get' on 'array<int>'" },
				{ "m.nosuch();", "map has no member 'nosuch'; read the key as [\"nosuch\"]" }, { "m.push(1);", "map has no member 'push'; read the key as [\"push\"]" } };
			for (const auto& [call, text] : refused) {
				for (mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
					const std::string got = run_on(m, head + call, true).text;
					check(got.rfind("throw:static check failed", 0) == 0 && got.find(text) != std::string::npos, call + " is refused at load: " + got);
				}
			}
		});

		test("a_typed_lane_never_lands_an_untyped_referents_element", [this]() {
			const std::string reads = "Reference to an 'array<int>' now names an array holding a 'float'";
			everywhere(R"JAI(
var U = [[1, 2.5, 3]];
function door(function f) -> string { try { return to_string(f()); } catch (e) { return e; } }
function lane_var() -> string { array<int>& r = U[0]; var z = r[1]; return to_string(z); }
function lane_auto() -> string { array<int>& r = U[0]; auto z = r[1]; return to_string(z); }
function lane_int() -> string { array<int>& r = U[0]; int z = r[1]; return to_string(z); }
function lane_sum() -> string { array<int>& r = U[0]; return to_string(r[0] + r[1]); }
function block_sum() -> string { array<int>& r = U[0]; int s = 0; for (int i = 0; i < 3; ++i) { s += r[i]; } return to_string(s); }
function block_var() -> string { array<int>& r = U[0]; var s = 0; for (int i = 0; i < 3; ++i) { s += r[i]; } return to_string(s); }
function block_text() -> string { array<int>& r = U[0]; string s = ""; for (int i = 0; i < 3; ++i) { s += to_string(r[i]) + ","; } return s; }
function block_bind() -> string { int s = 0; for (int i = 0; i < 6; ++i) { array<int>& r = U[0]; s += r[i % 3]; } return to_string(s); }
function param_block(array<int>& r) -> string { int s = 0; for (int i = 0; i < r.size(); ++i) { s += r[i]; } return to_string(s); }
function param_lane(array<int>& r) -> string { var z = r[1]; return to_string(z); }
door(lane_var) + "|" + door(lane_auto) + "|" + door(lane_int) + "|" + door(lane_sum) + "|" + door(block_sum) + "|" + door(block_var) + "|" + door(block_text) + "|" + door(block_bind) + "|" +
	door([]() { return param_block(U[0]); }) + "|" + door([]() { return param_lane(U[0]); })
)JAI", reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads + "|" + reads, "the typed shapes");
			everywhere(R"JAI(
var U = [[1, 2, 3]];
function lane_var() -> string { array<int>& r = U[0]; var z = r[1]; return to_string(z); }
function block_sum() -> string { array<int>& r = U[0]; int s = 0; for (int i = 0; i < 3; ++i) { s += r[i]; } return to_string(s); }
function block_bind() -> string { int s = 0; for (int i = 0; i < 6; ++i) { array<int>& r = U[0]; s += r[i % 3]; } return to_string(s); }
lane_var() + " " + block_sum() + " " + block_bind()
)JAI", "2 6 12", "ints read through");
		});

		test("a_callee_that_replaces_or_removes_the_element_shows_through", [this]() {
			everywhere(std::string(k_admission) + R"JAI(
function swap_row(int k) { T[k] = [100 + k, 200 + k]; }
function replaced() -> string { int s = 0; for (int i = 0; i < 12; ++i) { array<int>& x = T[i & 3]; swap_row(i & 3); s += x[1]; } return to_string(s); }
function drop() { T.pop(); }
function removed() -> string { int s = 0; try { for (int i = 5; i >= 0; --i) { array<int>& x = T[i]; s += x[1]; drop(); s += x[0]; } } catch (e) { return to_string(s) + " " + e; } return to_string(s); }
function reseat(int k) { T_H[k] = new Node(); T_H[k].v = 100 + k; }
function reseated() -> string { int s = 0; for (int i = 0; i < 12; ++i) { shared_ptr<Node>& x = T_H[i & 3]; reseat(i & 3); s += x.v; } return to_string(s); }
fill();
string a = replaced();
fill();
string c = removed();
fill();
a + " | " + c + " | " + reseated()
)JAI", "2418 | 15 Reference to a removed array element | 1218", "a callee's effects");
		});

		test("a_callee_that_moves_removes_or_replaces_under_a_live_reference", [this]() {
			// the reference names its element in the table it was bound in: a callee that erases or inserts below it moves the element, one
			// that erases it, clears the table or replaces the table removes it, and a table still alive under another owner (a range over
			// it) keeps the element; a store to the element, a reverse and a change above it show through. In a block the alias is its
			// declaration's reference whenever a call can run under it, so each outcome is the general form's
			everywhere(R"JAI(
class Node { float v = 0.0; }
var T = []; var H = [];
function fresh() -> shared_ptr<Node> { shared_ptr<Node> p = new Node(); p.v = 9.0; return p; }
function fill() { T = [[1.0, 1.5], [2.0, 2.5], [3.0, 3.5], [4.0, 4.5]]; H = []; for (int i = 0; i < 4; ++i) { shared_ptr<Node> p = new Node(); p.v = i + 1.0; H.push(p); } }
function shift(int i, int what) -> int {
	switch (i * 16 + what) {
		case 48: T.erase(0); H.erase(0); break;
		case 49: T.insert(0, [9.0, 9.5]); H.insert(0, fresh()); break;
		case 50: T.erase(1); H.erase(1); break;
		case 51: T.clear(); T.push([8.0]); T.push([8.5]); H.clear(); H.push(fresh()); H.push(fresh()); break;
		case 52: T = [[10.0], [20.0]]; H = [fresh(), fresh()]; break;
		case 53: T[1] = [7.0, 7.5]; H[1] = fresh(); break;
		case 54: T.reverse(); H.reverse(); break;
		case 55: T.push([5.0, 5.5]); H.push(fresh()); break;
		case 56: T.erase(3); H.erase(3); break;
		default: break;
	}
	return i;
}
function by_ref(int what) -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { array<float>& row = T[1]; int a = shift(i, what); s += row[0]; s += a; } return s; }
function by_cref(int what) -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { const array<float>& row = T[1]; int a = shift(i, what); s += row[0]; s += a; } return s; }
function by_handle(int what) -> float { float s = 0.0; for (int i = 0; i < 8; ++i) { shared_ptr<Node>& n = H[1]; int a = shift(i, what); s += n.v; s += a; } return s; }
function kept_ref(int what) -> float { float s = 0.0; int i = 2; for (auto& unused : T) { array<float>& row = T[1]; int a = shift(i, what); s += row[0]; s += a; i += 1; } return s; }
function kept_handle(int what) -> float { float s = 0.0; int i = 2; for (auto& unused : H) { const shared_ptr<Node>& n = H[1]; int a = shift(i, what); s += n.v; s += a; i += 1; } return s; }
function attempt(function f, int what) -> string { fill(); try { return to_string(f(what)); } catch (e) { return e; } }
string out = "";
for (int what = 0; what < 9; ++what) { out += to_string(what) + ": " + attempt(by_ref, what) + ", " + attempt(by_cref, what) + ", " + attempt(by_handle, what) + "\n"; }
out + "kept: " + attempt(kept_ref, 4) + ", " + attempt(kept_handle, 4)
)JAI", "0: 48.0, 48.0, 48.0\n"
       "1: 40.0, 40.0, 40.0\n"
       "2: Reference to a removed array element, Reference to a removed array element, Reference to a removed array element\n"
       "3: Reference to a removed array element, Reference to a removed array element, Reference to a removed array element\n"
       "4: Reference to a removed array element, Reference to a removed array element, Reference to a removed array element\n"
       "5: 69.0, 69.0, 79.0\n6: 49.0, 49.0, 49.0\n7: 44.0, 44.0, 44.0\n8: 44.0, 44.0, 44.0\nkept: 58.0, 36.0", "a callee under a live reference");
		});

		test("the_general_form_admits_what_the_block_admits", [this]() {
			// straight-line bindings, no loop: an element, a map's value, a field's table and a local, each of its own type and of another
			everywhere(std::string(k_admission) + R"JAI(
class Shelf { public: array<array<int>> rows = [[1, 2], [3, 4]]; var loose = [1.5]; }
map<int, array<int>> M_A = {2: [7, 8]};
array<map<string, int>> T_M = [{"a": 3}];
var UM = [];
Shelf SHELF;
function straight() -> string {
	string out = "";
	array<int>& a = T[2]; out += to_string(a[1]) + ";";
	const array<int>& ca = T[3]; out += to_string(ca[1]) + ";";
	shared_ptr<Node>& h = T_H[2]; out += to_string(h.v) + ";";
	const shared_ptr<Node>& ch = T_H[3]; out += to_string(ch.v) + ";";
	map<string, int>& m = T_M[0]; out += to_string(m["a"]) + ";";
	array<int>& entry = M_A[2]; out += to_string(entry[0]) + ";";
	array<int>& row = SHELF.rows[1]; out += to_string(row[0]) + ";";
	a[1] = 77; out += to_string(T[2][1]) + ";";
	try { array<int>& bad = U[4]; out += "bound;"; } catch (e) { out += e + ";"; }
	try { map<string, int>& bad = UM[0]; out += "bound;"; } catch (e) { out += e + ";"; }
	try { shared_ptr<Node>& bad = UM[1]; out += "bound;"; } catch (e) { out += e + ";"; }
	try { array<float>& bad = SHELF.loose; out += "bound;"; } catch (e) { out += e + ";"; }
	return out;
}
fill();
map<string, float> floats = {"a": 1.5};
UM.push(floats); UM.push(new Base());
straight()
)JAI", "12;13;2;3;3;7;3;77;Cannot initialize 'bad' (declared array<int>&) with array;Cannot initialize 'bad' (declared map<string,int>&) with map;Cannot initialize 'bad' (declared shared_ptr<Node>&) with Base;bound;", "straight-line bindings");
		});

		test("a_temporary_that_names_no_element_type_becomes_the_parameters", [this]() {
			everywhere(R"JAI(
class C { float s = 0.0; C(const map<int, float>& m) { for (auto [k, v] : m) { s += v * k; } } float take(const array<float>& a) { return a[0] / 2; } }
float walk(const map<int, float>& m) { float s = 0.0; for (auto [k, v] : m) { s += v * k; } return s; }
float unwritten(map<int, float>& m) { float s = 0.0; for (auto [k, v] : m) { s += v * k; } return s; }
float deep(const map<string, array<float>>& m) { float s = 0.0; for (auto [k, a] : m) { for (auto x : a) { s += x / 2; } } return s; }
float half(const array<float>& a) { return a[0] / 2; }
float standing(const array<float>& a = [1, 2]) { return a[0] / 2; }
float standing_map(const map<int, float>& m = {3: 3}) { float s = 0.0; for (auto [k, v] : m) { s += v * k; } return s; }
string kind(const map<string, string>& m) { return `${reflect::type_of(m["k"])}${m}`; }
map<var, var> made(int i) { return {3: i}; }
string go(int i, char c) {
	auto fn = [](const array<float>& a) { return a[0] / 2; }; C o({3: i});
	return `${walk({3: i})} ${walk({3: 4})} ${unwritten({3: i})} ${walk(made(i))} ${half([i])} ${half([3])} ${deep({"a": [i, 4], "b": [1.5]})} ${fn([i])} ${o.s} ${o.take([i])} ${standing()} ${standing_map()} ${standing([i])} ${kind({"k": c})}`;
}
go(3, 'q')
)JAI", "9.0 12.0 9.0 9.0 1.5 1.5 4.25 1.5 9.0 1.5 0.5 9.0 1.5 string{\"k\": \"q\"}", "a literal's and a call's result");
		});

		test("a_reference_over_a_container_of_vars_is_held_to_its_element_type", [this]() {
			everywhere(R"JAI(
class H { map<var, var> m = {3: 3}; array<var> a = [3]; }
float walk(const map<int, float>& m) { float s = 0.0; for (auto [k, v] : m) { s += v * k; } return s; }
float half(const array<float>& a) { return a[0] / 2; }
float sum(array<float>& a) { float s = 0.0; for (auto& x : a) { s += x / 2; } return s; }
map<var, var>& same(map<var, var>& m) { return m; }
string go(int i) {
	map<var, var> m = {3: i}; array<var> a = [i]; array<var> f = [2.5, 0.5]; map<var, var> g = {2: 1.5}; H h; string s = "";
	try { s += `${walk(m)}|`; } catch (e) { s += e + "|"; } try { s += `${walk(same(m))}|`; } catch (e) { s += e + "|"; } try { s += `${walk(h.m)}|`; } catch (e) { s += e + "|"; }
	try { s += `${half(a)}|`; } catch (e) { s += e + "|"; } try { s += `${sum(a)}|`; } catch (e) { s += e + "|"; } try { s += `${half(h.a)}|`; } catch (e) { s += e + "|"; }
	return s + `${half(f)}|${sum(f)}|${walk(g)}`;
}
go(3)
)JAI", "Reference to a 'map<int,float>' now names a map holding an 'int'|Reference to a 'map<int,float>' now names a map holding an 'int'|Reference to a 'map<int,float>' now names a map holding an 'int'|"
			       "Reference to an 'array<float>' now names an array holding an 'int'|Reference to an 'array<float>' now names an array holding an 'int'|Reference to an 'array<float>' now names an array holding an 'int'|"
			       "1.25|1.5|3.0", "a variable's, a field's and a returned reference's");
		});

		test("a_reference_over_a_container_of_vars_judges_the_element_a_path_goes_through", [this]() {
			everywhere(R"JAI(
class B { int k = 0; B(int i) { k = i; } int m() { return k; } }
class D : B { D(int i) : B(i) {} }
class C { int k = 0; C(int i) { k = i; } int m() { return k * 10; } }
class O { array<var> held = [C(3)]; }
int field(const array<B>& a, int i) { return a[i].k; }
int method(const array<B>& a, int i) { return a[i].m(); }
int stored(array<B>& a, int i) { a[i].k = 7; return a[i].k; }
int compound(array<B>& a) { a[0].k += 5; return a[0].k; }
int walked(const array<B>& a) { int s = 0; for (const auto& x : a) { s += x.k; } return s; }
int named(const array<B>& a, int i) { const auto& x = a[i]; return x.k; }
int last(const array<B>& a) { return a.back().k; }
int entry(const map<string, B>& a) { return a["x"].k; }
int nested(const array<array<B>>& a) { return a[0][0].k; }
int handle(const array<shared_ptr<B>>& a, int i) { return a[i].k; }
int copied(const array<B>& a, int i) { B b = a[i]; return b.k; }
float component(const array<math::vec2>& a, int i) { return a[i].x; }
string t(function<string()> f) { try { return f(); } catch (e) { string s = e; return s.substr(s.find("holding")); } }
string go() {
	array<var> c = [C(3)]; array<var> n = [4]; array<var> d = [D(5)]; array<var> b = [B(6)]; map<string, var> m = {"x": C(3)}; array<var> h = [make_shared<C>(8)]; array<var> v = [[C(3)]]; array<var> w = [math::vec3(1.0, 2.0, 3.0)]; O o;
	string s = `${t([&]() { return `${field(c, 0)}`; })}|${t([&]() { return `${field(n, 0)}`; })}|${field(d, 0)}|${field(b, 0)}|${t([&]() { return `${field(o.held, 0)}`; })}|`;
	s += `${t([&]() { return `${method(c, 0)}`; })}|${method(d, 0)}|${t([&]() { return `${stored(c, 0)}`; })}|${t([&]() { return `${compound(c)}`; })}|${t([&]() { return `${walked(c)}`; })}|`;
	s += `${t([&]() { return `${named(c, 0)}`; })}|${t([&]() { return `${last(c)}`; })}|${t([&]() { return `${entry(m)}`; })}|${t([&]() { return `${nested(v)}`; })}|${t([&]() { return `${handle(h, 0)}`; })}|`;
	return s + `${t([&]() { return `${copied(c, 0)}`; })}|${t([&]() { return `${component(w, 0)}`; })}|${t([&]() { return `${component(n, 0)}`; })}`;
}
go()
)JAI", "holding a 'C'|holding an 'int'|5|6|holding a 'C'|holding a 'C'|5|holding a 'C'|holding a 'C'|holding a 'C'|holding a 'C'|holding a 'C'|holding a 'C'|holding a 'C'|holding a 'shared_ptr<C>'|"
			       "holding a 'C'|holding a 'math::vec3'|holding an 'int'", "fields, methods, stores and walks");
		});
	}
};

} // namespace jai::foundry::tests

using spelled_reference_alias_tests = jai::foundry::tests::spelled_reference_alias_tests;
FOUNDRY_REGISTER(spelled_reference_alias_tests)
