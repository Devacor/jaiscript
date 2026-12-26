// An element alias over a typed array (`for (auto& p : ps)`, `P& p = ps[i]` over array<T>, inline or boxed) reads and writes each element's
// fields at the slots its class lays them out, whatever code runs between two elements of one walk: a reload of the element's class or of a
// field's class (after the alias's last use or before its first), a call that pushes to, removes from or replaces an element of the walked
// array (a subclass whose field read is an accessor among them), a destructor that does the same, and parallel workers walking one array.
// Each case holds the vm (proofs on and off, the reference mode, injected misses where the build has them) to the interpreter's text, and the
// walk runs as a block that rebinds the alias.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_alias_fact_tests : public suite {
public:
	element_alias_fact_tests() : suite("Element Alias Facts") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	struct outcome { std::string text; };

	// poke(k): the first time k equals a_at, the unit a_redefine runs (a reload from inside the walk); returns k + 1
	static outcome run_on(form a_form, const std::string& a_script, int a_at, const std::string& a_redefine, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		engine* raw = e.get();
		bool done = false;
		e->add_function("poke", [raw, a_at, a_redefine, &done](int k) -> int {
			if (k == a_at && !done && !a_redefine.empty()) { done = true; raw->execute(a_redefine); }
			return k + 1;
		});
		outcome result;
		try { result.text = e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	// every form gives a_expected; the vm runs a_walk's loop as a block that rebinds an element alias
	void agrees(const std::string& a_script, const std::string& a_expected, const std::string& a_what, int a_at = -1, const std::string& a_redefine = "") {
		const outcome interp = run_on(form::interpreter, a_script, a_at, a_redefine);
		check_eq(a_expected, interp.text, a_what + ": the interpreter");
		const outcome vm = run_on(form::vm, a_script, a_at, a_redefine);
		check_eq(interp.text, vm.text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script, a_at, a_redefine).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script, a_at, a_redefine).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 5u}) { check_eq(interp.text, run_on(form::vm, a_script, a_at, a_redefine, every).text, a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	// P with a string field is boxed in an array<P>; with scalar fields alone it is inline
	static std::string boxed_p() { return "class P { int x = 0; int y = 0; string tag = \"t\"; P(int a, int b) { x = a; y = b; } }\n"; }
	static std::string inline_p() { return "class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } }\n"; }
	static std::string boxed_p_moved() { return "class P { int pad = 500; int y = 0; int x = 0; string tag = \"t\"; P(int a, int b) { x = a; y = b; } }\n"; }
	static std::string inline_p_moved() { return "class P { int pad = 500; int y = 0; int x = 0; P(int a, int b) { x = a; y = b; } }\n"; }
	static std::string fill(int a_count) {
		return "array<P> ps = [];\nfor (int i = 0; i < " + std::to_string(a_count) + "; ++i) { ps.push(P(i, 10 * i)); }\n";
	}

	void forge_tests() override {
		test("a_reload_between_two_elements_moves_the_fields_the_next_element_is_read_at", [this]() {
			// the call runs after the alias's last use or before its first; the reload puts a new field ahead of x and swaps x and y, so a slot kept
			// from the first layout reads pad or y
			const std::string dead = "int step(int k) { return poke(k); }\n"
				"int walk(array<P>& a) { int s = 0; int k = 0; for (auto& p : a) { s = s * 3 + p.x * 2 + p.y; p.y = p.y + 1; k = step(k); } return s; }\n";
			const std::string live = "int step(int k) { return poke(k); }\n"
				"int walk(array<P>& a) { int s = 0; int k = 0; for (auto& p : a) { k = step(k); s = s * 3 + p.x * 2 + p.y; p.y = p.y + 1; } return s; }\n";
			const std::string tail = "to_string(walk(ps)) + \" \" + to_string(walk(ps)) + \" \" + to_string(ps[5].x) + \" \" + to_string(ps[5].y);";
			agrees(boxed_p() + fill(8) + dead + tail, "19632 22912 5 52", "boxed, the call after the last use", 3, boxed_p_moved());
			agrees(inline_p() + fill(8) + dead + tail, "19632 22912 5 52", "inline, the call after the last use", 3, inline_p_moved());
			agrees(boxed_p() + fill(8) + live + tail, "19632 22912 5 52", "boxed, the call before the first use", 3, boxed_p_moved());
			agrees(inline_p() + fill(8) + live + tail, "19632 22912 5 52", "inline, the call before the first use", 3, inline_p_moved());
			// the same class keeps its fields where they were and gains an accessor for x: the reads after the reload go through it
			const std::string accessor = "class P { int x = 0; int y = 0; string tag = \"t\"; P(int a, int b) { x = a; y = b; } int _get_x() { return 1000; } }\n";
			const std::string inline_accessor = "class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } int _get_x() { return 1000; } }\n";
			agrees(boxed_p() + fill(8) + dead + tail, "99276 6579640 1000 52", "boxed, an accessor after the last use", 3, accessor);
			agrees(inline_p() + fill(8) + dead + tail, "99276 6579640 1000 52", "inline, an accessor after the last use", 3, inline_accessor);
		});

		test("a_reload_between_two_walks_moves_the_fields_the_next_walk_reads", [this]() {
			// the reload runs outside the block, between two calls of one function whose record (and the alias's memo in it) the second call reuses
			const std::string walk = "int walk(array<P>& a) { int s = 0; for (auto& p : a) { s = s * 3 + p.x * 2 + p.y; p.y = p.y + 1; } return s; }\n";
			const std::string tail = "int first = walk(ps); poke(3); to_string(first) + \" \" + to_string(walk(ps)) + \" \" + to_string(ps[5].x) + \" \" + to_string(ps[5].y);";
			const std::string accessor = "class P { int x = 0; int y = 0; string tag = \"t\"; P(int a, int b) { x = a; y = b; } int _get_x() { return 1000; } }\n";
			const std::string inline_accessor = "class P { int x = 0; int y = 0; P(int a, int b) { x = a; y = b; } int _get_x() { return 1000; } }\n";
			agrees(boxed_p() + fill(8) + walk + tail, "19632 22912 5 52", "boxed, the fields moved", 3, boxed_p_moved());
			agrees(inline_p() + fill(8) + walk + tail, "19632 22912 5 52", "inline, the fields moved", 3, inline_p_moved());
			agrees(boxed_p() + fill(8) + walk + tail, "19632 6579640 1000 52", "boxed, an accessor", 3, accessor);
			agrees(inline_p() + fill(8) + walk + tail, "19632 6579640 1000 52", "inline, an accessor", 3, inline_accessor);
			const std::string nested = "class V { int a = 0; int b = 0; V(int pa, int pb) { a = pa; b = pb; } }\n"
				"class P { V pos = V(0, 0); V vel = V(0, 0); P(V p, V q) { pos = p; vel = q; } }\n"
				"array<P> ps = [];\nfor (int i = 0; i < 8; ++i) { ps.push(P(V(i, 2 * i), V(3 * i, 4 * i))); }\n"
				"int walk(array<P>& a) { int s = 0; for (auto& p : a) { s = s * 3 + p.pos.a + p.vel.b; p.pos.b = p.pos.b + p.vel.a; } return s; }\n"
				"int first = walk(ps); poke(3); to_string(first) + \" \" + to_string(walk(ps)) + \" \" + to_string(ps[6].pos.a) + \" \" + to_string(ps[6].pos.b);";
			agrees(nested, "8180 8180 6 48", "a field's class, the fields moved", 3, "class V { int pad = 700; int b = 0; int a = 0; V(int pa, int pb) { a = pa; b = pb; } }\n");
		});

		test("a_reload_of_a_fields_class_moves_the_fields_the_next_holder_is_read_at", [this]() {
			const std::string v = "class V { int a = 0; int b = 0; V(int pa, int pb) { a = pa; b = pb; } }\n";
			const std::string v_moved = "class V { int pad = 700; int b = 0; int a = 0; V(int pa, int pb) { a = pa; b = pb; } }\n";
			const std::string script = v +
				"class P { V pos = V(0, 0); V vel = V(0, 0); P(V p, V q) { pos = p; vel = q; } }\n"
				"array<P> ps = [];\nfor (int i = 0; i < 8; ++i) { ps.push(P(V(i, 2 * i), V(3 * i, 4 * i))); }\n"
				"int step(int k) { return poke(k); }\n"
				"int walk(array<P>& a) { int s = 0; int k = 0; for (auto& p : a) { s = s * 3 + p.pos.a + p.vel.b; p.pos.b = p.pos.b + p.vel.a; k = step(k); } return s; }\n"
				"to_string(walk(ps)) + \" \" + to_string(walk(ps)) + \" \" + to_string(ps[6].pos.a) + \" \" + to_string(ps[6].pos.b);";
			agrees(script, "8180 8180 6 48", "the holders' class reloaded after the last use", 3, v_moved);
		});

		test("a_call_inside_the_walk_pushes_removes_and_replaces_elements", [this]() {
			// the walked table grows past its capacity, loses its first element and has an element replaced, by a P and by a subclass whose x
			// is an accessor: each later element is read at its own class's slots
			const std::string classes = "class D : P { D(int a, int b) : P(a, b) { } int _get_x() { return 1000; } }\n";
			const std::string mutate =
				"int mutate(array<P>& a, int k) {\n"
				"\tif (k == 1) { for (int i = 0; i < 40; ++i) { a.push(P(100 + i, 0)); } }\n"
				"\tif (k == 2) { a.remove(0); }\n"
				"\tif (k == 3) { a[5] = P(-7, -70); }\n"
				"\tif (k == 4) { a[6] = D(9, 90); a[8] = D(8, 80); }\n"
				"\treturn k + 1;\n"
				"}\n"
				"int walk(array<P>& a) { int s = 0; int k = 0; for (auto& p : a) { s = (s * 3 + p.x * 2 + p.y) & 0xFFFFFF; k = mutate(a, k); } return s; }\n"
				"string all(array<P>& a) { string r = \"\"; for (int i = 0; i < 10; ++i) { r += to_string(a[i].x) + \",\"; } return r; }\n";
			const std::string tail = "to_string(walk(ps)) + \" \" + to_string(ps.size()) + \" \" + all(ps);";
			agrees(boxed_p() + classes + fill(10) + mutate + tail, "15724142 49 1,2,3,4,5,-7,1000,8,1000,100,", "boxed, with a subclass");
			agrees(inline_p() + fill(10) + replaced_d(mutate) + tail, "6832960 49 1,2,3,4,5,-7,9,8,8,100,", "inline");
		});

		test("a_field_holding_a_subclass_with_an_accessor_is_read_through_it", [this]() {
			const std::string script =
				"class V { int a = 0; int b = 0; V(int pa, int pb) { a = pa; b = pb; } }\n"
				"class W : V { W(int pa, int pb) : V(pa, pb) { } int _get_a() { return 77; } }\n"
				"class P { V pos = V(0, 0); string tag = \"t\"; P(V p) { pos = p; } }\n"
				"array<P> ps = [];\nfor (int i = 0; i < 9; ++i) { if (i % 3 == 2) { ps.push(P(W(i, i))); } else { ps.push(P(V(i, i))); } }\n"
				"int walk(array<P>& a) { int s = 0; for (auto& p : a) { s = s * 3 + p.pos.a; p.pos.b = p.pos.b + 1; } return s; }\n"
				"to_string(walk(ps)) + \" \" + to_string(ps[2].pos.b) + \" \" + to_string(ps[3].pos.b);";
			agrees(script, "61604 3 4", "a field's class alternates");
		});

		test("a_destructor_that_runs_inside_the_walk_reloads_and_mutates", [this]() {
			const std::string script = boxed_p() + fill(8) +
				"array<int> log = [];\n"
				"class Token { int k = 0; Token(int a) { k = a; } ~Token() { log.push(poke(k)); if (k == 4) { ps.remove(7); ps[6] = P(66, 660); } } }\n"
				"Token held = Token(-1);\n"
				"int step(int k) { held = Token(k); return k + 1; }\n"
				"int walk(array<P>& a) { int s = 0; int k = 0; for (auto& p : a) { s = s * 3 + p.x * 2 + p.y; k = step(k); } return s; }\n"
				"to_string(walk(ps)) + \" \" + to_string(ps.size()) + \" \" + to_string(ps[6].x) + \" \" + to_string(log.size());";
			agrees(script, "7236 7 66 7", "a destructor reloads P and replaces an element", 3, boxed_p_moved());
		});

		test("fields_of_every_scalar_kind_are_read_and_stored_through_an_alias", [this]() {
			// int and float fields take the block's own field rows; a bool, an enum, an int stored into a float field and a var field take the member
			// executors' rows, and a char field the general form, each as before
			const std::string walks =
				"int w_bool(array<Q>& a) { int s = 0; for (auto& q : a) { if (q.b) { s += 1; } bool t = q.i > 3; q.b = t; } return s; }\n"
				"int w_enum(array<Q>& a) { int s = 0; for (auto& q : a) { if (q.e == Color.green) { s += 10; } Color g = Color.green; q.e = g; } return s; }\n"
				"int w_mix(array<Q>& a) { int s = 0; for (auto& q : a) { q.f = q.i; s += q.i; q.i = q.i + 1; q.f = q.f + 0.25; s += q.i; } return s; }\n"
				"int w_char(array<Q>& a) { int s = 0; for (auto& q : a) { q.c = 'b'; s += q.i; } return s; }\n"
				"array<Q> qs = [];\nfor (int k = 0; k < 9; ++k) { qs.push(Q(k)); }\n"
				"string r = \"\";\nfor (int n = 0; n < 2; ++n) { r += to_string(w_bool(qs)) + \",\" + to_string(w_enum(qs)) + \",\" + to_string(w_mix(qs)) + \",\" + to_string(w_char(qs))VAR + \" \"; }\n"
				"r + to_string(qs[4].f) + \" \" + to_string(qs[6].e == Color.green) + \" \" + to_string(qs[4].b) + \" \" + to_string(qs[4].c);";
			const std::string inline_q = "enum Color { red, green, blue }\nclass Q { int i = 0; float f = 0.0; bool b = false; char c = 'a'; Color e = Color.red; Q(int a) { i = a; f = a * 0.5; b = a % 2 == 0; } }\n";
			const std::string boxed_q = "enum Color { red, green, blue }\nclass Q { int i = 0; float f = 0.0; bool b = false; char c = 'a'; Color e = Color.red; var v = 0; string tag = \"t\"; Q(int a) { i = a; f = a * 0.5; b = a % 2 == 0; v = a; } }\n"
				"int w_var(array<Q>& a) { int s = 0; for (auto& q : a) { q.v = q.v + 2; s += q.v; } return s; }\n";
			for (const bool boxed : {false, true}) {
				const std::string script = (boxed ? boxed_q : inline_q) + replaced(walks, "VAR", boxed ? " + \",\" + to_string(w_var(qs))" : "");
				const std::string what = boxed ? "boxed" : "inline";
				agrees(script, boxed ? "5,0,81,45,54 5,90,99,54,72 5.25 true true b" : "5,0,81,45 5,90,99,54 5.25 true true b", what);
				run_on(form::vm, script, -1, "");
			}
		});

		test("a_field_whose_initializer_has_not_run_is_read_through_the_alias_as_the_general_read_reads_it", [this]() {
			// a field initializer pushes a copy of the instance under construction into the walked array after two whole elements: the walk's
			// alias binds the third element by the memo the first one filled, its later field is still absent, and the read takes the
			// general form's text
			for (const bool boxed : {true, false}) {
				const std::string script = std::string("class P { int x = reg(this); int y = 5; ") + (boxed ? "string tag = \"t\"; " : "") + "}\n"
					"array<P> ps = [];\nbool armed = false;\n"
					"int reg(P& p) { if (!armed) { return 0; } ps.push(p); int s = 0; for (auto& q : ps) { s += q.y; } return s; }\n"
					"P first;\nps.push(first); ps.push(first);\narmed = true;\nP second;\nto_string(second.x);";
				agrees(script, "throw:Cannot apply '+=' to int and null", boxed ? "boxed" : "inline");
			}
		});

		test("parallel_workers_walking_one_typed_array_read_each_element_at_its_class", [this]() {
			for (const std::string& p : {boxed_p(), inline_p()}) {
				const std::string script = p + fill(64) +
					"int walk(const array<P>& a, int from) { int s = 0; for (auto& e : a) { s = (s * 7 + e.x * from + e.y) & 0xFFFFF; } return s; }\n"
					"array<int> out = [];\nfor (int i = 0; i < 32; ++i) { out.push(0); }\n"
					"parallel_for (int i = 0; i < out.size(); ++i) { out[i] = walk(ps, i); }\n"
					"int t = 0; for (int i = 0; i < out.size(); ++i) { t = (t * 31 + out[i]) & 0xFFFFFF; } to_string(t);";
				auto run_with = [&](backend_type a_backend, size_t a_workers) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(a_backend);
					e->execution_budget(0);
					e->parallel_thread_count(a_workers);
					stdlib::register_all(*e);
					try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
				};
				const std::string reference = run_with(backend_type::interpreter, 1);
				check(reference.rfind("throw:", 0) != 0, "the parallel walk runs on the interpreter: " + reference);
				for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) { check_eq(reference, run_with(backend_type::vm, workers), "the vm under " + std::to_string(workers) + " workers"); }
			}
		});
	}

	static std::string replaced(std::string a_text, const std::string& a_from, const std::string& a_to) {
		const size_t at = a_text.find(a_from);
		if (at != std::string::npos) { a_text.replace(at, a_from.size(), a_to); }
		return a_text;
	}

	static std::string replaced_d(std::string a_text) {
		const std::string from = "a[6] = D(9, 90); a[8] = D(8, 80);", to = "a[6] = P(9, 90); a[8] = P(8, 80);";
		const size_t at = a_text.find(from);
		if (at != std::string::npos) { a_text.replace(at, from.size(), to); }
		return a_text;
	}
};

}

using element_alias_fact_tests = jai::foundry::tests::element_alias_fact_tests;
FOUNDRY_REGISTER(element_alias_fact_tests)
