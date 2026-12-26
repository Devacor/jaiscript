// An element store takes the container and the index shapes an element read takes: a member container at a computed index
// (`c.px[(top + y) * w + x] = v`) and an index that is itself an element read (`out[idx[i]] = v`) are one fused store, so a loop's
// block holds the statement as a site where it parked or stayed open. Each case holds the VM (proofs on and off, the reference mode,
// injected misses) to the interpreter's text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_store_shape_tests : public suite {
public:
	element_store_shape_tests() : suite("Element Store Shapes") {}

	enum class form { interpreter, vm, vm_unproven, vm_reference };
	struct outcome { std::string text; };

	static outcome run_on(form a_form, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		if (a_form == form::vm_unproven) { e->type_proofs(false); }
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		outcome result;
		try { result.text = e->execute(a_script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		return result;
	}

	void agrees(const std::string& a_script, const std::string& a_what) {
		const outcome interp = run_on(form::interpreter, a_script);
		check(interp.text.rfind("throw:", 0) != 0, a_what + ": the script runs (" + interp.text + ")");
		check_eq(interp.text, run_on(form::vm, a_script).text, a_what + ": the vm");
		check_eq(interp.text, run_on(form::vm_unproven, a_script).text, a_what + ": the vm without proofs");
		check_eq(interp.text, run_on(form::vm_reference, a_script).text, a_what + ": the vm's reference mode");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(interp.text, run_on(form::vm, a_script, every).text, a_what + ": a miss every " + std::to_string(every)); }
		}
	}

	void forge_tests() override {
		test("a_store_through_a_member_at_a_computed_index_runs_in_the_block", [this]() {
			agrees(R"JAI(
class Canvas { public: array<int> px = []; array<float> depth = []; int w = 8; Canvas(int n) { for (int i = 0; i < n; ++i) { px.push(0); depth.push(0.5); } } int total() { int t = 0; for (int v : px) { t = t * 31 + v; t = t & 0xFFFFFF; } return t; } }
class Wide : Canvas { public: array<int> px2 = [7, 7]; Wide(int n) : Canvas(n) { } }
array<int> COLORS = [3, 5, 7, 11, 13, 17, 19, 23];
int by_reference(Canvas& c, int top, int n) { int w = c.w; for (int y = 0; y < n; ++y) { for (int x = 0; x < w; ++x) { int h = (x + y) & 7; c.px[(top + y) * w + x] = COLORS[h]; } } return c.total(); }
int by_local(int top, int n) { Canvas c = Canvas(64); int w = 8; for (int y = 0; y < n; ++y) { for (int x = 0; x < w; ++x) { c.px[(top + y) * w + x] = x * y + 1; } } return c.total(); }
Canvas G = Canvas(64);
int by_program(int n) { int w = 8; for (int y = 0; y < n; ++y) { for (int x = 0; x < w; ++x) { G.px[y * w + x] = y - x; } } return G.total(); }
float floats(Canvas& c, int n) { float acc = 0.0; for (int i = 0; i < n; ++i) { c.depth[i * 2 + 1] = i * 0.25; acc = acc + c.depth[i * 2 + 1] + c.depth[i * 2]; } return acc; }
int value_forms(Canvas& c, int n) { int k = 3; for (int i = 0; i < n; ++i) { c.px[i + 1] = 9; c.px[i + 2] = k; c.px[i * 2 + 16] = k * i - 1; c.px[i * 2 + 17] = -k; c.px[i + 40 - 1] = c.px[i + 1] + COLORS[i & 7]; } return c.total(); }
int subclass(int n) { Wide wd = Wide(32); int w = 4; for (int i = 0; i < n; ++i) { wd.px[i * w + 1] = i; wd.px2[i - i + 1] = i; } return wd.total() + wd.px2[1]; }
function run() -> string { Canvas c = Canvas(64); string text = to_string(by_reference(c, 1, 6)) + " " + to_string(by_local(2, 5)) + " " + to_string(by_program(8)) + " " + to_string(floats(c, 20)) + " " + to_string(value_forms(c, 10)) + " " + to_string(subclass(7)); return text; }
run();
)JAI", "a member container of each kind");
			agrees(R"JAI(
class Canvas { public: array<int> px = []; array<float> depth = []; int w = 8; Canvas(int n) { for (int i = 0; i < n; ++i) { px.push(0); depth.push(0.5); } } int total() { int t = 0; for (int v : px) { t = t * 31 + v; t = t & 0xFFFFFF; } return t; } }
int as_value(Canvas& c, int n) { int acc = 0; for (int i = 0; i < n; ++i) { int got = (c.px[i * 3 + 1] = i + 100); acc = acc + got; } return acc + c.total(); }
array<int> COLORS = [3, 5, 7, 11, 13, 17, 19, 23];
int member_in_index(Canvas& c, int top, int n) { for (int y = 0; y < n; ++y) { for (int x = 0; x < c.w; ++x) { c.px[(top + y) * c.w + x] = COLORS[(x + y) & 7]; } } return c.total(); }
function run() -> string { Canvas c = Canvas(64); return to_string(as_value(c, 12)) + " " + to_string(member_in_index(c, 1, 6)); }
run();
)JAI", "the stored value read where the store stands, a member in the index (an arithmetic tree: the general store)");
		});

		test("the_member_store_keeps_its_order_and_its_texts", [this]() {
			// the value ahead of the container, the container ahead of the index; the field replaced, emptied or grown by the value's own call
			// or between two passes; an index out of range on either side, a base that is null, a member that is a string or a map, a value
			// the element's type refuses
			agrees(R"JAI(
class Canvas { public: array<int> px = []; int w = 4; string name = "abcdefgh"; map<int, int> m = {}; Canvas(int n) { for (int i = 0; i < n; ++i) { px.push(0); } } string show() { return px.join(","); } }
array<string> LOG = [];
int note(string s, int v) { LOG.push(s); return v; }
int swap_px(Canvas& c, int v) { c.px = [9, 9, 9, 9, 9, 9, 9, 9]; return v; }
int shrink(Canvas& c, int v) { c.px.clear(); return v; }
int grow(Canvas& c, int v) { for (int j = 0; j < 40; ++j) { c.px.push(j); } return v; }
string order(int n) { Canvas c = Canvas(16); for (int i = 0; i < n; ++i) { c.px[note("i", i) * 2 + note("k", 1)] = note("v", i + 5); } return c.show() + " " + LOG.join(""); }
string replaced(int n) { Canvas c = Canvas(16); for (int i = 0; i < n; ++i) { c.px[i * 2 + 1] = swap_px(c, i + 1); } return c.show(); }
string cleared(int n) { Canvas c = Canvas(16); string text = ""; try { for (int i = 0; i < n; ++i) { c.px[i * 2 + 1] = (i == 3 ? shrink(c, i) : i); } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
string grown(int n) { Canvas c = Canvas(4); string text = ""; try { for (int i = 0; i < n; ++i) { if (i == 1) { grow(c, 0); } c.px[i * 2 + 1] = i + 1; } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
string out_of_range(int n) { Canvas c = Canvas(8); string text = ""; try { for (int i = 0; i < n; ++i) { c.px[i * 2 + 1] = i; } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
string negative(int n) { Canvas c = Canvas(8); string text = ""; try { for (int i = 0; i < n; ++i) { c.px[3 - i * 2] = i; } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
string null_base(int n) { shared_ptr<Canvas> c = make_shared<Canvas>(8); string text = ""; try { for (int i = 0; i < n; ++i) { if (i == 2) { c = null; } c.px[i * 2 + 1] = i; } } catch (e) { text = "raised: " + to_string(e); } return text; }
string text_member(int n) { Canvas c = Canvas(8); string text = ""; try { for (int i = 0; i < n; ++i) { c.name[i * 2 + 1] = 'x'; } } catch (e) { text = "raised: " + to_string(e); } return c.name + " " + text; }
string map_member(int n) { Canvas c = Canvas(8); for (int i = 0; i < n; ++i) { c.m[i * 2 + 1] = i; } int t = 0; for (int i = 0; i < n; ++i) { t = t + c.m[i * 2 + 1]; } return to_string(t) + " " + to_string(c.m.size()); }
string float_into_int(int n) { Canvas c = Canvas(8); string text = ""; try { for (int i = 0; i < n; ++i) { var f = i * 1.5; c.px[i + 1] = f; } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
string text_into_int(int n) { Canvas c = Canvas(8); string text = ""; var v = 1; try { for (int i = 0; i < n; ++i) { if (i == 2) { v = "two"; } c.px[i + 1] = v; } } catch (e) { text = "raised: " + to_string(e); } return c.show() + " " + text; }
function run() -> string { return order(3) + " / " + replaced(3) + " / " + cleared(6) + " / " + grown(6) + " / " + out_of_range(8) + " / " + negative(4) + " / " + null_base(4) + " / " + text_member(3) + " / " + map_member(5) + " / " + float_into_int(3) + " / " + text_into_int(4); }
run();
)JAI", "order, mutations and raises through a member container");
		});

		test("a_store_at_an_element_read_index_runs_in_the_block", [this]() {
			agrees(R"JAI(
array<int> ORDER = [3, 1, 2, 0, 7, 5, 6, 4];
array<int> OUT = [0, 0, 0, 0, 0, 0, 0, 0];
array<string> LOG = [];
int note(string s, int v) { LOG.push(s); return v; }
string locals(int n) { array<int> idx = [3, 1, 2, 0, 7, 5, 6, 4]; array<int> out = [0, 0, 0, 0, 0, 0, 0, 0]; for (int i = 0; i < n; ++i) { out[idx[i & 7]] = i + 1; } return out.join(","); }
string by_reference(array<int>& idx, array<int>& out, int n) { for (int i = 0; i < n; ++i) { out[idx[i & 7]] = i * 2; } return out.join(","); }
string program(int n) { for (int i = 0; i < n; ++i) { OUT[ORDER[i & 7]] = i * 3; } return OUT.join(","); }
string value_forms(int n) { array<int> idx = [3, 1, 2, 0, 7, 5, 6, 4]; array<int> out = [0, 0, 0, 0, 0, 0, 0, 0]; int k = 5; for (int i = 0; i < n; ++i) { out[idx[i & 7]] = 9; out[idx[(i + 1) & 7]] = k; out[idx[(i + 2) & 7]] = k * i + 1; out[idx[(i + 3) & 7]] = idx[i & 7]; out[idx[(i + 4) & 7]] = -k; out[idx[i & 7]] = note("v", i); } return out.join(",") + " " + to_string(LOG.size()); }
string floats(int n) { array<int> idx = [2, 0, 1, 3]; array<float> out = [0.0, 0.0, 0.0, 0.0]; for (int i = 0; i < n; ++i) { out[idx[i & 3]] = i * 0.5; out[idx[(i + 1) & 3]] = i; } return out.join(","); }
string compound(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [1, 1, 1, 1]; for (int i = 0; i < n; ++i) { out[idx[i & 3]] += i; out[idx[i & 3]] *= 2; } return out.join(","); }
string as_value(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; int acc = 0; for (int i = 0; i < n; ++i) { int got = (out[idx[i & 3]] = i + 10); acc = acc + got; } return out.join(",") + " " + to_string(acc); }
string same_table(int n) { array<int> a = [1, 2, 3, 0, 5, 6, 7, 4]; for (int i = 0; i < n; ++i) { a[a[i & 7]] = a[(i + 1) & 7]; } return a.join(","); }
string strings(int n) { array<int> idx = [2, 0, 1, 3]; array<string> out = ["", "", "", ""]; array<string> src = ["p", "q", "r", "s"]; for (int i = 0; i < n; ++i) { out[idx[i & 3]] = src[i & 3]; } return out.join(","); }
string text_target(int n) { array<int> idx = [2, 0, 1, 3]; string s = "abcd"; for (int i = 0; i < n; ++i) { s[idx[i & 3]] = 'x'; } return s; }
string map_target(int n) { array<int> keys = [20, 10, 30, 10]; map<int, int> m = {}; for (int i = 0; i < n; ++i) { m[keys[i & 3]] = i; } return to_string(m[10]) + " " + to_string(m[20]) + " " + to_string(m[30]) + " " + to_string(m.size()); }
string var_target(var out, var idx, int n) { for (int i = 0; i < n; ++i) { out[idx[i & 3]] = i; } return to_string(out); }
string nested_index(int n) { array<int> a = [1, 0, 3, 2]; array<int> b = [2, 3, 0, 1]; array<int> out = [0, 0, 0, 0]; for (int i = 0; i < n; ++i) { out[a[b[i & 3]]] = i + 1; } return out.join(","); }
function run() -> string { array<int> idx = [3, 1, 2, 0, 7, 5, 6, 4]; array<int> out = [0, 0, 0, 0, 0, 0, 0, 0]; return locals(11) + " / " + by_reference(idx, out, 9) + " / " + program(10) + " / " + value_forms(9) + " / " + floats(7) + " / " + compound(9) + " / " + as_value(6) + " / " + same_table(13) + " / " + strings(7) + " / " + text_target(3) + " / " + map_target(7) + " / " + var_target([0, 0, 0, 0], [1, 3, 0, 2], 7) + " / " + nested_index(6); }
run();
)JAI", "an index read from a table of each kind");
		});

		test("the_indirect_store_keeps_its_order_and_its_texts", [this]() {
			// the value ahead of the index's read; the index table or the target replaced, emptied or grown by the value's own call or by a
			// door between two passes; the inner or the outer index out of range, an index that is no int, a null target, a value the
			// element's type refuses; a coroutine suspended between two stores
			agrees(R"JAI(
array<string> LOG = [];
int note(string s, int v) { LOG.push(s); return v; }
int swap_idx(array<int>& idx, int v) { idx = [0, 0, 0, 0]; return v; }
int swap_out(array<int>& out, int v) { out = [5, 5, 5, 5, 5, 5]; return v; }
int clear_out(array<int>& out, int v) { out.clear(); return v; }
int grow_out(array<int>& out, int v) { for (int j = 0; j < 40; ++j) { out.push(j); } return v; }
string order(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; for (int i = 0; i < n; ++i) { out[idx[note("i", i)]] = note("v", i + 5); } return out.join(",") + " " + LOG.join(""); }
string value_swaps_index(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; for (int i = 0; i < n; ++i) { out[idx[i & 3]] = swap_idx(idx, i + 1); } return out.join(",") + " " + idx.join(","); }
string value_swaps_target(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; for (int i = 0; i < n; ++i) { out[idx[i & 3]] = swap_out(out, i + 1); } return out.join(","); }
string value_clears_target(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; string text = ""; try { for (int i = 0; i < n; ++i) { out[idx[i & 3]] = (i == 2 ? clear_out(out, i) : i + 1); } } catch (e) { text = "raised: " + to_string(e); } return out.join(",") + " " + text; }
string door_grows_target(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; for (int i = 0; i < n; ++i) { if (i == 2) { grow_out(out, 0); } out[idx[i & 3]] = i + 1; } return out.join(","); }
string inner_out_of_range(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; string text = ""; try { for (int i = 0; i < n; ++i) { out[idx[i]] = note("w", i); } } catch (e) { text = "raised: " + to_string(e); } return out.join(",") + " " + text + " " + to_string(LOG.size()); }
string outer_out_of_range(int n) { array<int> idx = [3, 1, 9, 0]; array<int> out = [0, 0, 0, 0]; string text = ""; try { for (int i = 0; i < n; ++i) { out[idx[i]] = i + 1; } } catch (e) { text = "raised: " + to_string(e); } return out.join(",") + " " + text; }
string index_no_int(int n) { array<var> idx = [3, 1, "two", 0]; array<int> out = [0, 0, 0, 0]; string text = ""; try { for (int i = 0; i < n; ++i) { out[idx[i]] = i + 1; } } catch (e) { text = "raised: " + to_string(e); } return out.join(",") + " " + text; }
string null_target(int n) { array<int> idx = [3, 1, 2, 0]; var out = [0, 0, 0, 0]; string text = ""; try { for (int i = 0; i < n; ++i) { if (i == 2) { out = null; } out[idx[i]] = i + 1; } } catch (e) { text = "raised: " + to_string(e); } return to_string(out) + " " + text; }
string value_text(int n) { array<int> idx = [3, 1, 2, 0]; array<int> out = [0, 0, 0, 0]; var v = 1; string text = ""; try { for (int i = 0; i < n; ++i) { if (i == 2) { v = "two"; } out[idx[i]] = v; } } catch (e) { text = "raised: " + to_string(e); } return out.join(",") + " " + text; }
array<int> CI = [3, 1, 2, 0];
array<int> CO = [0, 0, 0, 0];
coroutine int steps() { int i = 0; while (true) { CO[CI[i & 3]] = i + 1; yield CO[CI[i & 3]]; i = i + 1; } }
string across_a_yield(int n) { auto g = steps(); int acc = 0; for (int k = 0; k < n; ++k) { acc = acc + g.next(); if (k == 2) { CI = [0, 0, 0, 0]; } } return CO.join(",") + " " + to_string(acc); }
function run() -> string { return order(3) + " / " + value_swaps_index(3) + " / " + value_swaps_target(3) + " / " + value_clears_target(4) + " / " + door_grows_target(4) + " / " + inner_out_of_range(6) + " / " + outer_out_of_range(4) + " / " + index_no_int(4) + " / " + null_target(4) + " / " + value_text(4) + " / " + across_a_yield(6); }
run();
)JAI", "order, mutations and raises at an element-read index");
		});
	}
};

}
using element_store_shape_tests = jai::foundry::tests::element_store_shape_tests;
FOUNDRY_REGISTER(element_store_shape_tests)
