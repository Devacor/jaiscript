// A member site whose base is a reference to a field of an instance (`auto& c = page; draw(c)`, `draw(page)`, `draw(this.page)`, a
// reference declared over a program instance's field) and a guarded load over a field place (`sum(this.heat)`, `sum(local.heat)`): the
// loop reads the field where the reference names it, whatever a call does to it. Each case holds the VM (proofs on and off, the reference
// mode, injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class field_reference_base_tests : public suite {
public:
	field_reference_base_tests() : suite("Field Reference Bases") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	using host_setup = std::function<void(engine&)>;

	static std::string run_on(form a_form, const std::string& a_script, const host_setup& a_setup, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		if (a_setup) { a_setup(*e); }
		try { return e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void agrees(const std::string& a_script, const std::string& a_what, const std::string& a_expected, const host_setup& a_setup = {}) {
		const std::string interp = run_on(form::interpreter, a_script, a_setup);
		check_eq(a_expected, interp, a_what + ": the interpreter");
		check_eq(interp, run_on(form::vm, a_script, a_setup), a_what + ": the vm");
		check_eq(interp, run_on(form::vm_unproven, a_script, a_setup), a_what + ": the vm without proofs");
		check_eq(interp, run_on(form::vm_reference, a_script, a_setup), a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp, run_on(form::vm, a_script, a_setup, every), a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	static std::string defs() {
		return R"JAI(
class Canvas { public: array<int> px = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]; int w = 4; }
class Screen {
public:
	Canvas page;
	array<int> heat = [3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3];
	array<int> ix = [3, 1, 2, 0];
	array<int> colors = [10, 11, 12, 13, 14, 15, 16, 17];
	int draw(Canvas& c, int rows) {
		int w = c.w;
		int acc = 0;
		for (int y = 0; y < rows; ++y) {
			for (int x = 0; x < w; ++x) {
				int h = heat[y * w + x] & 7;
				if (h > 2) { c.px[(y + 1) * w + x] = colors[h]; }
				acc = acc + c.px[w + x];
			}
		}
		return acc;
	}
	int by_name(int rows) { return draw(page, rows); }
	int by_this(int rows) { return draw(this.page, rows); }
	int by_alias(int rows) { auto& c = page; return draw(c, rows); }
	int in_place(int rows) { auto& c = page; int acc = 0; for (int i = 0; i < rows * 4; ++i) { c.px[i & 15] = c.px[i & 15] + i; acc = acc + c.px[(i + 15) & 15]; } return acc; }
	int widths(Canvas& c, int n) { int acc = 0; for (int i = 0; i < n; ++i) { c.w = c.w + 1; acc = acc + c.w; } return acc; }
	int scalar_place(int n) { return widths(page, n); }
	int scalar_alias(int n) { auto& c = page; return widths(c, n); }
	int sum(array<int>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { int v = a[ix[i & 3]]; s = s + v + a[(i * 3 + 1) & 15]; a[(i + 1) & 15] = s & 255; } return s; }
	int sum_this(int n) { return sum(heat, n); }
	void swap_page() { page = Canvas(); page.px[0] = 100; }
	void swap_heat() { heat = [2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2]; }
	int draw_swapped(Canvas& c, int n) { int acc = 0; for (int i = 0; i < n; ++i) { if (i == 7) { swap_page(); } c.px[i & 15] = c.px[i & 15] + i; acc = acc + c.px[(i + 1) & 15]; } return acc; }
	int swapped_place(int n) { return draw_swapped(page, n); }
	int swapped_alias(int n) { auto& c = page; return draw_swapped(c, n); }
	int sum_swapped(array<int>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 7) { swap_heat(); } int v = a[ix[i & 3]]; s = s + v + a[(i * 3 + 1) & 15]; a[(i + 3) & 15] = i; } return s; }
	int sum_swapped_this(int n) { return sum_swapped(heat, n); }
}
Screen G;
int fsum(array<int>& a, int n) { array<int> ix = [3, 1, 2, 0]; int s = 0; for (int i = 0; i < n; ++i) { int v = a[ix[i & 3]]; s = s + v + a[(i * 3 + 1) & 15]; a[(i + 1) & 15] = s & 255; } return s; }
int sum_local(int n) { Screen t; int r = fsum(t.heat, n); return r * 7 + t.heat[3]; }
int global_holder(int n) { auto& c = G.page; int acc = 0; for (int i = 0; i < n; ++i) { c.px[i & 15] = c.px[i & 15] + i; acc = acc + c.px[(i + 5) & 15]; } return acc; }
)JAI";
	}

	void forge_tests() override {
		test("a_member_site_through_a_field_reference", [this]() {
			// a field place by its bare name and as this.name, the holder `auto& c = page` passed on (GLOOM's title page), the holder read in its
			// own function, a holder over a program instance's field, and a scalar member site through a place and through a holder
			struct shape { const char* call; const char* expected; };
			const shape shapes[] = {
				{"Screen s; to_string(s.by_name(3)) + \" \" + s.page.px.join(\",\");", "81 0,0,0,0,13,0,14,0,15,0,0,16,15,13,15,0"},
				{"Screen s; to_string(s.by_this(3)) + \" \" + s.page.px.join(\",\");", "81 0,0,0,0,13,0,14,0,15,0,0,16,15,13,15,0"},
				{"Screen s; to_string(s.by_alias(3)) + \" \" + s.page.px.join(\",\");", "81 0,0,0,0,13,0,14,0,15,0,0,16,15,13,15,0"},
				{"Screen s; to_string(s.in_place(3)) + \" \" + s.page.px.join(\",\");", "55 0,1,2,3,4,5,6,7,8,9,10,11,0,0,0,0"},
				{"to_string(global_holder(20)) + \" \" + G.page.px.join(\",\");", "36 16,18,20,22,4,5,6,7,8,9,10,11,12,13,14,15"},
				{"Screen s; to_string(s.scalar_place(9)) + \" \" + to_string(s.page.w);", "81 13"},
				{"Screen s; to_string(s.scalar_alias(9)) + \" \" + to_string(s.page.w);", "81 13"},
			};
			for (const shape& sh : shapes) { agrees(defs() + sh.call, sh.call, sh.expected); }
		});

		test("a_guarded_load_over_a_field_place_runs_in_the_block", [this]() {
			// `sum(heat)` in a method (the receiver's field) and `fsum(t.heat)` over a local instance's field
			agrees(defs() + "Screen s; to_string(s.sum_this(20)) + \" \" + s.heat.join(\",\");", "sum(this.heat)", "1991 200,226,228,45,199,63,68,101,172,199,210,222,234,65,239,214");
			agrees(defs() + "to_string(sum_local(20));", "fsum(local.heat)", "13982");
		});

		test("a_field_reassigned_or_its_owner_let_go_while_the_block_is_parked", [this]() {
			// a door callee replaces the field a place or a holder names, replaces the table a guarded load reads through a field place, drops the
			// only strong handle to the holder's owner, and grows or shifts the array that holds the owner (the holder's element moves)
			agrees(defs() + R"JAI(
void drop(shared_ptr<Screen>& h) { h = null; }
int dropped(int n) { shared_ptr<Screen> s = make_shared<Screen>(); auto& c = s.page; int acc = 0; for (int i = 0; i < n; ++i) { if (i == 7) { drop(s); } c.px[i & 15] = i; acc = acc + c.px[(i + 15) & 15]; } return acc; }
void grow(array<Screen>& a, int how) { if (how == 0) { for (int j = 0; j < 40; ++j) { a.push(Screen()); } } else { a.insert(0, Screen()); } }
int moved(int n, int how) { array<Screen> ss = [Screen(), Screen()]; auto& c = ss[1].page; int acc = 0; for (int i = 0; i < n; ++i) { if (i == 7) { grow(ss, how); } c.px[i & 15] = i; acc = acc + c.px[(i + 15) & 15]; } return acc * 100 + ss.size(); }
function run() -> string {
	Screen s; Screen t; Screen u;
	string out = to_string(s.swapped_place(16)) + " " + s.page.px.join(",") + " / " + to_string(t.swapped_alias(16)) + " " + t.page.px.join(",") + " / " + to_string(u.sum_swapped_this(16)) + " " + u.heat.join(",");
	try { out += " / " + to_string(dropped(16)); } catch (e) { out += " / raised: " + e; }
	try { out += " / " + to_string(moved(16, 0)); } catch (e) { out += " / raised: " + e; }
	try { out += " / " + to_string(moved(16, 1)); } catch (e) { out += " / raised: " + e; }
	return out;
}
run();
)JAI", "a field replaced, an owner let go, an owner's element moved",
				"100 100,0,0,0,0,0,0,7,8,9,10,11,12,13,14,15 / 100 100,0,0,0,0,0,0,7,8,9,10,11,12,13,14,15 / 103 13,14,15,2,2,2,2,2,2,2,7,8,9,10,11,12 / raised: Reference to a destroyed object / 10542 / 10503");
		});

		test("an_owner_a_block_row_lets_go", [this]() {
			// the holder's owner is held only by an array inside an untyped map, and the block's own store into the map replaces that entry
			agrees(defs() + R"JAI(
int released(int n) { map<int, var> m = {}; shared_ptr<Screen> s = make_shared<Screen>(); m[3] = [s]; auto& c = s.page; s = null; int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + c.px[i & 15]; m[i & 3] = i; c.px[(i + 1) & 15] = i; acc = acc + c.px[(i + 15) & 15]; } return acc; }
int released_direct(int n) { map<int, var> m = {}; shared_ptr<Screen> s = make_shared<Screen>(); m[3] = [s]; auto& a = s.page.px; s = null; int acc = 0; for (int i = 0; i < n; ++i) { acc = acc + a[i & 15]; m[i & 3] = i; a[(i + 1) & 15] = i; acc = acc + a[(i + 15) & 15]; } return acc; }
function run() -> string {
	string out = "";
	try { out += to_string(released(16)); } catch (e) { out += "raised: " + e; }
	try { out += " / " + to_string(released_direct(16)); } catch (e) { out += " / raised: " + e; }
	return out;
}
run();
)JAI", "an owner released by the block's map store", "raised: Reference to a destroyed object / raised: Reference to a destroyed object");
		});

		test("a_narrowed_field_and_a_reload_under_the_block", [this]() {
			// a var field a `Canvas&` place names takes an int through a door (the reference's declared type is held to it), and a host call
			// inside the loop reloads both classes with their fields moved (the place's field and the member container's field)
			agrees(R"JAI(
class Canvas { public: array<int> px = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]; int w = 4; }
class Loose {
public:
	var page = Canvas();
	void spoil() { page = 5; }
	int draw(Canvas& c, int n) { int acc = 0; for (int i = 0; i < n; ++i) { if (i == 7) { spoil(); } c.px[i & 15] = i; acc = acc + c.px[(i + 15) & 15]; } return acc; }
	int go(int n) { return draw(page, n); }
}
function run() -> string { Loose l; try { return to_string(l.go(16)); } catch (e) { return "raised: " + e; } }
run();
)JAI", "a var field narrowed under a place", "raised: Reference to a 'Canvas' now names an 'int'");
			const host_setup reloads = [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("reload", [raw]() {
					raw->execute("class Pad { public: int w = 4; int spare = 9; array<int> px = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]; }");
					raw->execute("class Host { public: int other = 1; int extra = 5; Pad pad; int go(int n) { return paint(pad, n); } }");
				});
			};
			agrees(R"JAI(
class Pad { public: array<int> px = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]; int w = 4; }
int paint(Pad& c, int n) { int acc = 0; for (int i = 0; i < n; ++i) { if (i == 7) { reload(); } c.px[i & 15] = c.px[i & 15] + i; acc = acc + c.px[(i + 15) & 15] + c.w; } return acc; }
class Host { public: Pad pad; int other = 1; int go(int n) { return paint(pad, n); } }
Host H;
function run() -> string { int r = H.go(16); return to_string(r) + " " + H.pad.px.join(",") + " " + to_string(H.other); }
run();
)JAI", "a reload of the owner's and the base's classes under a place", "169 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 1", reloads);
		});

		test("a_coroutine_and_a_worker_over_field_references", [this]() {
			// a coroutine's loop over a holder, its field replaced between resumes; a worker's loop over a holder of its own instance's field
			agrees(defs() + R"JAI(
Screen CS;
coroutine int painter() { auto& c = CS.page; int i = 0; while (true) { for (int k = 0; k < 4; ++k) { c.px[(i + k) & 15] = c.px[(i + k) & 15] + k; } yield c.px[i & 15]; i = i + 1; } }
int lane(int k) { Screen own; auto& c = own.page; int acc = 0; for (int i = 0; i < 16; ++i) { c.px[i & 15] = c.px[i & 15] + i * k; acc = acc + c.px[(i + 15) & 15]; } return acc; }
function run() -> string {
	auto g = painter(); int acc = 0;
	for (int k = 0; k < 9; ++k) { acc = acc + g.next(); if (k == 3) { CS.page = Canvas(); } if (k == 5) { CS.swap_page(); } }
	array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
	var out = parallel_transform(xs, lane); int total = 0; for (auto v : out) { total += v; }
	int serial = 0; for (int x : xs) { serial += lane(x); }
	return to_string(acc) + " " + CS.page.px.join(",") + " " + to_string(total) + " " + to_string(total == serial);
}
run();
)JAI", "a coroutine and a worker", "15 100,0,0,0,0,0,0,1,3,6,5,3,0,0,0,0 3780 true");
		});
	}
};

}
using field_reference_base_tests = jai::foundry::tests::field_reference_base_tests;
FOUNDRY_REGISTER(field_reference_base_tests)
