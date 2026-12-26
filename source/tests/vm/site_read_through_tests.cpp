// A block's entry and its landings read a site's container where it lives: an array behind a reference parameter (the caller's slot, a
// program array's cell), behind a captured name, a scalar field of the instance a slot or an element reference names now. A callee that
// replaces the array, the instance or the element leaves the block nothing of the old one. Every case holds the VM (proofs on and off, the
// reference mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class site_read_through_tests : public suite {
public:
	site_read_through_tests() : suite("Site Read Through") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	static std::string run_on(form a_form, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void agrees(const std::string& a_script, const std::string& a_what) {
		const std::string interp = run_on(form::interpreter, a_script);
		check(interp.rfind("throw:", 0) != 0, a_what + ": the script runs (" + interp + ")");
		check_eq(interp, run_on(form::vm, a_script), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_script), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_script), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_on(form::vm, a_script, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	// what the callee does to the table at its sixth call: another array, a longer one, one built after the old one and a spare were let
	// go, the same array emptied and filled again, a shorter one (the read past its end raises where the general form raises)
	static constexpr const char* k_swaps[] = {
		"@ = [100, 200, 300, 400, 500, 600, 700, 800];",
		"@ = [100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200];",
		"@ = [9]; JUNK = [1, 1, 1, 1, 1, 1, 1, 1]; @ = [7, 7, 7, 7, 7, 7, 7, 7];",
		"@.clear(); for (int j = 0; j < 40; ++j) { @.push(j * 11); }",
		"@ = [100, 200];",
	};
	static std::string swap_of(const char* a_swap, const std::string& a_name) {
		std::string result = a_swap;
		for (size_t at = result.find('@'); at != std::string::npos; at = result.find('@', at + a_name.size())) { result.replace(at, 1, a_name); }
		return result;
	}

	void forge_tests() override {
		test("a_program_array_behind_a_reference_parameter_is_read_where_it_lives", [this]() {
			for (const char* swap : k_swaps) {
				agrees(std::string(R"JAI(
array<int> G = [1, 2, 3, 4, 5, 6, 7, 8];
array<int> JUNK = [0];
int swap_in(int k) { array<int> s = [k, 1]; if (k == 5) { )JAI") + swap_of(swap, "G") + R"JAI( } return s[0] + s[1]; }
int work(array<int>& a, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += swap_in(i); acc += a[i & 7]; a[(i + 1) & 7] = i; acc += a.size(); } return acc; }
function run() -> string { string text = ""; try { text = to_string(work(G, 14)); } catch (e) { text = "raised: " + to_string(e); } for (int k = 0; k < G.size(); ++k) { text = text + " " + to_string(G[k]); } return text; }
run();
)JAI", std::string("a program array by reference: ") + swap);
			}
		});

		test("the_callers_array_behind_a_reference_parameter_is_read_through_its_place", [this]() {
			for (const char* swap : k_swaps) {
				agrees(std::string(R"JAI(
array<int> JUNK = [0];
int swap_in(int k, array<int>& a) { array<int> s = [k, 1]; if (k == 5) { )JAI") + swap_of(swap, "a") + R"JAI( } return s[0] + s[1]; }
int work(array<int>& a, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += swap_in(i, a); acc += a[i & 7]; a[(i + 1) & 7] = i; acc += a.size(); } return acc; }
int outer(array<int>& a, int n) { return work(a, n) + 1; }
function run() -> string { array<int> local = [1, 2, 3, 4, 5, 6, 7, 8]; string text = ""; try { text = to_string(outer(local, 14)); } catch (e) { text = "raised: " + to_string(e); } for (int k = 0; k < local.size(); ++k) { text = text + " " + to_string(local[k]); } return text; }
run();
)JAI", std::string("the caller's array by reference: ") + swap);
			}
		});

		test("a_captured_array_is_read_through_its_cell", [this]() {
			for (const char* swap : k_swaps) {
				agrees(std::string(R"JAI(
array<int> JUNK = [0];
function run() -> string {
	array<int> t = [1, 2, 3, 4, 5, 6, 7, 8];
	auto poke = [&](int k) { if (k == 5) { )JAI") + swap_of(swap, "t") + R"JAI( } return k + 1; };
	auto work = [&](int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += poke(i); acc += t[i & 7]; t[(i + 1) & 7] = i; acc += t.size(); } return acc; };
	string text = "";
	try { text = to_string(work(14)); } catch (e) { text = "raised: " + to_string(e); }
	for (int k = 0; k < t.size(); ++k) { text = text + " " + to_string(t[k]); }
	return text;
}
run();
)JAI", std::string("a captured array: ") + swap);
			}
		});

		test("a_reference_declared_narrower_than_its_referent_raises_as_its_read_does", [this]() {
			agrees(R"JAI(
var t = [1, 2, 3, 4];
int poke(int i) { if (i == 3) { t = "gone"; } return i; }
int work(array<int>& a, int n) { int acc = 0; for (int r = 0; r < n; ++r) { acc += poke(r); for (int i = 0; i < 4; ++i) { acc += a[i]; } } return acc; }
int land(array<int>& a, int n) { int acc = 0; for (int r = 0; r < n; ++r) { acc += poke(r); acc += a[r & 3]; } return acc; }
function run() -> string {
	string text = "";
	try { text = to_string(work(t, 6)); } catch (e) { text = "raised: " + to_string(e); }
	t = [1, 2, 3, 4];
	try { text = text + " | " + to_string(land(t, 6)); } catch (e) { text = text + " | raised: " + to_string(e); }
	return text;
}
run();
)JAI", "a narrower reference whose referent changes kind");
		});

		test("scalar_fields_of_a_slots_instance_follow_what_the_slot_holds", [this]() {
			agrees(R"JAI(
class Box { int a = 1; int b = 2; int n = 0; }
int shake(int k, Box& b) { if (k == 5) { Box other; other.a = 100; other.b = 200; b = other; } if (k == 9) { b.a = 7; } return k; }
int work(int n) { Box o; int acc = 0; for (int i = 0; i < n; ++i) { acc += shake(i, o); acc += o.a + i; acc += o.b * 2; o.n = o.n + i; } return acc + o.n; }
function run() -> string { return to_string(work(14)); }
run();
)JAI", "three fields of one local instance");
			agrees(R"JAI(
class Box { int a = 1; int b = 2; }
class Vec { int x = 3; int y = 4; }
class P { Vec pos; int hp = 9; }
int shake(int k, Box& p, Box& q, P& w) { if (k == 5) { Box t; t.a = 40; t.b = 50; q = t; p.b = 60; } if (k == 8) { Vec v; v.x = 70; v.y = 80; w.pos = v; } return k; }
int work(int n) { Box p; Box q; P w; int acc = 0; for (int i = 0; i < n; ++i) { acc += shake(i, p, q, w); acc += p.a + q.a; acc += p.b + q.b; acc += w.pos.x + w.pos.y; acc += w.hp; } return acc; }
function run() -> string { return to_string(work(14)); }
run();
)JAI", "two instances' fields in turn and a nested instance's");
		});

		test("scalar_fields_through_an_element_reference_follow_the_element", [this]() {
			// the table's element replaced, the table grown, replaced whole, or cut short under the reference (its read raises)
			for (const char* change : { "BOXES.push(Box(9));", "BOXES = [Box(7), Box(8), Box(9), Box(10)];", "BOXES.pop(); BOXES.pop(); BOXES.pop();", "BOXES.clear();" }) {
				const std::string head = std::string(R"JAI(
class Box { int a = 1; int b = 2; int n = 0; Box(int x) { a = x; b = x * 2; } }
array<Box> BOXES = [Box(1), Box(2), Box(3), Box(4)];
int shake(int k) { if (k == 5) { BOXES[1] = Box(50); } if (k == 9) { )JAI") + change + R"JAI( } return k; }
function tail(string text) -> string { for (int k = 0; k < BOXES.size(); ++k) { text = text + " " + to_string(BOXES[k].n); } return text; }
)JAI";
				agrees(head + R"JAI(
int work(int rounds) { int acc = 0; for (int r = 0; r < rounds; ++r) { Box& e = BOXES[r & 3]; acc += shake(r); for (int i = 0; i < 4; ++i) { acc += e.a + i; acc += e.b * i; e.n = e.n + 1; } } return acc; }
function run() -> string { string text = ""; try { text = to_string(work(14)); } catch (e) { text = "raised: " + to_string(e); } return tail(text); }
run();
)JAI", std::string("an element reference bound each outer pass: ") + change);
				agrees(head + R"JAI(
int work(int n) { Box& e = BOXES[1]; int acc = 0; for (int i = 0; i < n; ++i) { acc += shake(i); acc += e.a + i; acc += e.b * i; e.n = e.n + 1; } return acc; }
function run() -> string { string text = ""; try { text = to_string(work(14)); } catch (e) { text = "raised: " + to_string(e); } return tail(text); }
run();
)JAI", std::string("an element reference across a callee: ") + change);
			}
		});

		test("scalar_fields_behind_a_reference_parameter_follow_the_object", [this]() {
			agrees(R"JAI(
class Box { int a = 1; int b = 2; int n = 0; }
Box G;
int shake(int k) { if (k == 5) { Box other; other.a = 100; other.b = 200; G = other; } return k; }
int shake_through(int k, Box& o) { if (k == 5) { Box other; other.a = 100; other.b = 200; o = other; } return k; }
int work(Box& o, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += shake(i); acc += o.a + i; acc += o.b * 2; o.n = o.n + i; } return acc + o.n; }
int work_through(Box& o, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += shake_through(i, o); acc += o.a + i; acc += o.b * 2; o.n = o.n + i; } return acc + o.n; }
function run() -> string { Box local; return to_string(work(G, 14)) + " " + to_string(work_through(local, 14)) + " " + to_string(local.n); }
run();
)JAI", "an object behind a reference parameter");
		});

		test("a_program_instances_arrays_are_reached_by_its_name", [this]() {
			agrees(R"JAI(
class Box { array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8]; array<int> ys = [8, 7, 6, 5, 4, 3, 2, 1]; }
Box o;
Box spare;
int shake(int k) { if (k == 5) { o.xs = [100, 200, 300, 400, 500, 600, 700, 800]; } if (k == 9) { spare.ys = [9, 9, 9, 9, 9, 9, 9, 9]; o = spare; } return k; }
int work(int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += shake(i); acc += o.xs[i & 7]; acc += o.ys[i & 7]; o.xs[(i + 1) & 7] = i; } return acc; }
class W { int o = 5; int run_it(int n) { int acc = o; for (int i = 0; i < n; ++i) { acc += shake(i); acc += spare.xs[i & 7]; acc += spare.ys[i & 7]; } return acc; } }
function run() -> string { W w; return to_string(work(14)) + " " + to_string(w.run_it(14)); }
run();
)JAI", "a program instance's arrays");
		});
	}
};

}
using site_read_through_tests = jai::foundry::tests::site_read_through_tests;
FOUNDRY_REGISTER(site_read_through_tests)
