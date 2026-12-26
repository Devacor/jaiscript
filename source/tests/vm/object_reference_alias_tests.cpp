// `Node& x = handles[i];` names the object the handle held when the line ran (C++'s Node& x = *handles[i]), never the element: a callee
// that points the element at another object changes nothing x reads, and one that ends the object leaves x a reference to a destroyed
// object. One text on the interpreter, the vm and the vm's reference mode, proofs on and off, and under injected misses where the build
// has them.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class object_reference_alias_tests : public suite {
public:
	object_reference_alias_tests() : suite("Object Reference Alias") {}

	static std::string run_on(int mode, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
		if (mode == 2) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, run_on(0, script, proofs), tag + ": the interpreter");
			check_eq(expected, run_on(1, script, proofs), tag + ": the vm");
			check_eq(expected, run_on(2, script, proofs), tag + ": the vm's reference mode");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(expected, run_on(1, script, proofs, every), tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	// EACH(T&, name, array) { as a range-for, or as an index loop that declares the name
	static std::string spelled(const std::string& a_source, bool a_range_for) {
		std::string result;
		size_t from = 0;
		int count = 0;
		for (size_t at = a_source.find("EACH("); at != std::string::npos; at = a_source.find("EACH(", from)) {
			const size_t name = a_source.find(", ", at), range = a_source.find(", ", name + 2), end = a_source.find(") {", range);
			const std::string declared = a_source.substr(at + 5, name - at - 5) + " " + a_source.substr(name + 2, range - name - 2);
			const std::string over = a_source.substr(range + 2, end - range - 2);
			const std::string i = "i" + std::to_string(++count);
			result += a_source.substr(from, at - from);
			result += a_range_for ? "for (" + declared + " : " + over + ") {" : "for (int " + i + " = 0; " + i + " < " + over + ".size(); ++" + i + ") { " + declared + " = " + over + "[" + i + "];";
			from = end + 3;
		}
		return result + a_source.substr(from);
	}

	static constexpr const char* k_handles = R"JAI(
class Node { int v = 5; }
array<shared_ptr<Node>> hs = [];
array<shared_ptr<Node>> keep = [];
function fill() { hs = []; keep = []; for (int i = 0; i < 8; ++i) { hs.push(new Node()); hs[i].v = i; keep.push(hs[i]); } }
function reseat(int k) { hs[k] = new Node(); hs[k].v = 100 + k; }
)JAI";

	void forge_tests() override {
		test("a_callee_that_reseats_the_element_does_not_show_through_the_object", [this]() {
			everywhere(std::string(k_handles) + R"JAI(
function via_object(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { Node& x = hs[i & 7]; reseat(i & 7); s += x.v; } return s; }
function via_const_object(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { const Node& x = hs[i & 7]; reseat(i & 7); s += x.v; } return s; }
function write_object(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { Node& x = hs[i & 7]; reseat(i & 7); x.v += 1000; s += hs[i & 7].v + keep[i & 7].v; } return s; }
fill();
string a = to_string(via_object(8));
fill();
string b = to_string(via_const_object(8));
fill();
a + " " + b + " " + to_string(write_object(8))
)JAI", "28 28 8856", "the object the reference names");
		});

		test("a_handle_reference_names_the_element_and_a_class_range_variable_its_object", [this]() {
			everywhere(std::string(k_handles) + R"JAI(
function via_handle(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { auto& x = hs[i & 7]; reseat(i & 7); s += x.v; } return s; }
function range_handle() -> int { int s = 0; int k = 0; for (auto& x : hs) { reseat(k); s += x.v; k += 1; } return s; }
function range_object() -> int { int s = 0; int k = 0; for (Node& x : hs) { reseat(k); s += x.v; k += 1; } return s; }
fill();
string a = to_string(via_handle(8));
fill();
a += " " + to_string(range_handle());
fill();
a + " " + to_string(range_object())
)JAI", "828 828 28", "the element, the object");
		});

		// one program in two spellings: `for (T& x : xs) {` and `for (int i = 0; i < xs.size(); ++i) { T& x = xs[i];`
		test("a_class_range_variable_over_handles_is_the_declaration_of_each_element", [this]() {
			const std::string source = R"JAI(
class V { int x = 1; V(int a) { x = a; } bool operator<(const V& o) { return x <= o.x; } int next() { x += 1; return x; } ~V() { log += `~${x} `; } }
class D : V { D(int a) : super(a) {} int next() override { x += 10; return x; } }
class W { int w = 0; W(shared_ptr<V> h) { w = h.x * 100; h.x += 1; } }
string log = "";
int copied(const V& a) { var q = a; q.x = 50; return a.x; }
string text(function<string()> f) { try { return f(); } catch (e) { return `${e}`; } }
string run() {
	string s = ""; log = "";
	array<shared_ptr<V>> hs = [make_shared<V>(1), make_shared<D>(2), make_shared<V>(3), make_shared<D>(4)]; array<shared_ptr<V>> kept = []; for (auto h : hs) { kept.push(h); }
	EACH(V&, a, hs) { var q = a; q.x = 5; auto r = a; r.x = 6; V v = a; v.x = 7; s += `${a.x} ${a < a} ${copied(a)} ${a.next()} `; }
	EACH(const V&, a, hs) { s += `${a.x} ${a < a} ${copied(a)}; `; }
	EACH(const W&, a, hs) { s += `${a.w} `; }
	int k = 0; EACH(V&, a, hs) { hs[k] = make_shared<V>(100 + k); s += `${a.x} ${hs[k].x} `; a.x += 1; k += 1; }
	s += `${kept[0].x} ${kept[1].x} ${hs[0].x} | `;
	EACH(V&, a, hs) { a = V(9); } s += `${hs[0].x} ${hs[3].x} ${kept[0].x} | `;
	array<function<int()>> later; EACH(V&, a, hs) { later.push([&]() { return a.x; }); later.push([a]() { return a.x; }); }
	hs[1].x = 77; hs[2] = null; for (auto f : later) { s += text([&]() { return `${f()}`; }) + " "; }
	s += text([&]() { string t = ""; EACH(V&, a, hs) { t += `${a.x} `; s += t; } return t; }) + "| ";
	hs = [make_shared<V>(21), make_shared<V>(22), make_shared<V>(23)];
	s += text([&]() { string t = ""; EACH(V&, a, hs) { t += `${a.x} `; hs.erase(0); t += `${hs.size()} `; s += t; s += `${a.x} `; } return t; }) + "| ";
	array<var> vars = [V(30), make_shared<V>(31), V(32), make_shared<D>(33), make_shared<D>(34)];
	EACH(V&, a, vars) { var q = a; q.x = 5; s += `${a.x} ${a.next()} ${vars[1].x} `; }
	EACH(V&, a, kept) { EACH(V&, b, kept) { if (a < b) { k += 1; } } } s += `| ${k} `;
	hs = [make_shared<V>(41), make_shared<V>(42)]; EACH(V&, a, hs) { s += `${a.x} `; hs.clear(); }
	return s + "/ " + log;
}
string first = run(); string second = run();
`${first}${first == second}`
)JAI";
			const std::string expected = "1 true 1 2 2 true 2 12 3 true 3 4 4 true 4 14 2 true 2; 12 true 12; 4 true 4; 14 true 14; 200 1200 400 1400 3 100 13 101 5 102 15 103 4 14 100 | 9 9 4 | 9 9 77 9 Reference to a destroyed object 9 9 9 9 9 77 Reference target is null| 21 2 Reference to a destroyed object| 30 31 31 31 32 32 32 33 32 33 43 32 34 44 32 | 14 41 / ~50 ~7 ~6 ~5 ~50 ~7 ~6 ~5 ~50 ~7 ~6 ~5 ~50 ~7 ~6 ~5 ~50 ~50 ~50 ~50 ~9 ~9 ~9 ~9 ~9 ~9 ~77 ~9 ~21 ~5 ~5 ~5 ~5 ~5 ~23 ~22 ~42 ~41 true";
			everywhere(spelled(source, true), expected, "a loop");
			everywhere(spelled(source, false), expected, "the declarations");
		});

		test("an_object_its_last_handle_let_go_is_a_destroyed_object", [this]() {
			everywhere(std::string(k_handles) + R"JAI(
function gone() -> string { hs[0] = new Node(); try { for (int i = 0; i < 4; ++i) { Node& x = hs[0]; reseat(0); x.v += 1; } } catch (e) { return e; } return "ran"; }
fill();
gone()
)JAI", "Reference to a destroyed object", "a destroyed object");
		});

		test("a_loop_with_no_call_reads_and_writes_the_object_in_place", [this]() {
			// with nothing between the binding and its uses the element stands for the object; a miss hands the general form the object's view
			everywhere(std::string(k_handles) + R"JAI(
function no_call(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { Node& x = hs[i & 7]; x.v += 1; s += x.v; } return s; }
function leaves(int n) -> int { int s = 0; for (int i = 0; i < n; ++i) { Node& x = hs[i & 7]; if (i == 5) { hs[5] = new Node(); x.v += 50; return s + x.v + hs[5].v + keep[5].v; } s += x.v; } return s; }
fill();
string a = to_string(no_call(40));
fill();
a + " " + to_string(leaves(40))
)JAI", "260 125", "no call");
		});
	}
};

} // namespace jai::foundry::tests

using object_reference_alias_tests = jai::foundry::tests::object_reference_alias_tests;
FOUNDRY_REGISTER(object_reference_alias_tests)
