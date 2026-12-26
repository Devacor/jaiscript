// A vector's component read (`v.x`, `c.g`, `size.width`) is answered where a field read is: as an operand, a pushed value, through a
// field, a chain, an element and a reference, with a method and an unknown name left to the member ladder and its texts. A member
// read over an element reference reads the instance the array holds. Each case holds the interpreter, the vm and the vm-reference
// backend to one stated result.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class vector_component_read_tests : public suite {
public:
	vector_component_read_tests() : suite("Vector Component Reads") {}

	enum class backend { interpreter, vm, vm_reference };

	static std::string run(backend which, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (which == backend::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	void same_everywhere(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		const std::string reference = run(backend::interpreter, steps);
		check_eq(expected, reference, what + " (interpreter)");
		check_eq(reference, run(backend::vm, steps), what + " (vm)");
		check_eq(reference, run(backend::vm_reference, steps), what + " (vm-reference)");
	}

	void forge_tests() override {
		test("locals_operands_and_pushed_values", [this]() {
			same_everywhere({ R"JAI(
function grid(int w, int h) -> int {
	math::ivec2 cur = math::ivec2(3, 4);
	math::ivec2 step = math::ivec2(1, -1);
	int total = 0;
	for (int i = 0; i < 6; ++i) {
		math::ivec2 next = cur + step;
		if (next.x < 0 || next.y < 0 || next.x >= w || next.y >= h) { step = math::ivec2(0 - step.x, 0 - step.y); continue; }
		int cell = next.y * w + next.x;
		total = total + cell;
		cur = next;
	}
	return total * 100 + cur.x * 10 + cur.y;
}
function floats() -> string {
	math::vec2 a = math::vec2(1.5, 2.5);
	math::vec3 b = math::vec3(1.0, 2.0, 3.0);
	float s = a.x + a.y * b.z - b.x;
	array<float> out = [];
	out.push(b.y);
	out.push(a.x);
	return to_string(s) + ":" + to_string(out[0] + out[1]) + ":" + to_string(a.width + a.height);
}
to_string(grid(6, 5)) + "/" + floats();)JAI" },
				"8834/8.0:3.5:4.0|", "locals");
		});

		test("fields_chains_elements_and_references", [this]() {
			same_everywhere({ R"JAI(
class Body {
	math::vec2 pos = math::vec2(2.0, 3.0);
	math::ivec2 tile = math::ivec2(7, 9);
	float reach() { return pos.x * 10.0 + pos.y; }
	int key() { return tile.y * 100 + tile.x; }
}
class Holder { shared_ptr<Body> body = null; }
function through(shared_ptr<Holder> h, array<math::ivec2>& cells) -> string {
	float a = h.body.pos.x + h.body.pos.y;
	int b = h.body.tile.x - h.body.tile.y;
	int sum = 0;
	for (int i = 0; i < cells.size(); ++i) { sum = sum + cells[i].x * 10 + cells[i].y; }
	for (auto& c : cells) { sum = sum + c.x; }
	auto& first = cells[0];
	return to_string(a) + ":" + to_string(b) + ":" + to_string(sum) + ":" + to_string(first.y);
}
shared_ptr<Holder> h = new Holder();
h.body = new Body();
array<math::ivec2> cells = [math::ivec2(1, 2), math::ivec2(3, 4)];
to_string(h.body.reach()) + ":" + to_string(h.body.key()) + "/" + through(h, cells);)JAI" },
				"23.0:907/5.0:-2:50:2|", "fields and elements");
		});

		test("a_method_and_an_unknown_name_stay_the_ladders", [this]() {
			same_everywhere({ R"JAI(
function len() -> float { math::vec2 v = math::vec2(3.0, 4.0); return v.length(); }
function color() -> float { math::color c = math::color(0.25, 0.5, 0.75, 1.0); return c.r + c.g + c.b + c.a; }
to_string(len()) + ":" + to_string(color());)JAI",
				"function bad() -> float { math::vec2 v = math::vec2(3.0, 4.0); var w = v; return w.z; }\nbad();",
				"function worse() -> int { math::color c = math::color(1, 2, 3, 4); var d = c; return d.x; }\nworse();" },
				"5.0:2.5|throw:math::vec2 has no member 'z'|throw:math::color has no member 'x'|", "ladder");
		});

		test("vector_buffer_components_read_and_store_in_place", [this]() {
			// a vector buffer element's components read and stored where the buffer keeps them: a local buffer unpacked into a local and stored
			// back, a global through an alias, compounds of every arithmetic operator, an ivec buffer through a reference parameter, a color
			// buffer's channels
			same_everywhere({ R"JAI(
array<math::vec2> P = [];
array<math::vec2> V = [];
array<math::ivec2> G = [];
array<math::color> C = [];
for (int i = 0; i < 6; ++i) { P.push(math::vec2(i, 0.5 * i)); V.push(math::vec2(0.25, -0.5)); G.push(math::ivec2(i, -i)); C.push(math::color(0.1 * i, 0.2, 0.3, 1.0)); }
function local_buffer(int n) -> string { array<math::vec2> pos = P; array<math::vec2> vel = V; for (int i = 0; i < n; ++i) { math::vec2 p = pos[i]; math::vec2 v = vel[i]; p = p + v * 0.5; pos[i] = p; } return pos.join(" "); }
function aliased(int n) -> string { auto& pos = P; auto& vel = V; for (int i = 0; i < n; ++i) { pos[i] = pos[i] + vel[i] * 0.5; } return P.join(" "); }
function compounds(int n) -> string { auto& pos = P; for (int i = 0; i < n; ++i) { pos[i].x += 1.5; pos[i].y -= 0.25; pos[i].x *= 2.0; pos[i].y /= 4.0; } return P.join(" "); }
function ints(array<math::ivec2>& g, int n) -> string { int s = 0; for (int i = 0; i < n; ++i) { g[i].x += 3; g[i].y = g[i].x * 2 - g[i].y; s += g[i].x + g[i].y; } return to_string(s) + " " + g.join(" "); }
function colors(int n) -> string { float s = 0.0; for (int i = 0; i < n; ++i) { C[i].g = C[i].r + 0.125; C[i].a *= 0.5; s += C[i].r + C[i].g + C[i].b + C[i].a; } return to_string(s) + " " + C.join(" "); }
local_buffer(6) + "|" + aliased(6) + "|" + compounds(6) + "|" + ints(G, 6) + "|" + colors(6);)JAI" },
				"(0.125, -0.25) (1.125, 0.25) (2.125, 0.75) (3.125, 1.25) (4.125, 1.75) (5.125, 2.25)|(0.125, -0.25) (1.125, 0.25) (2.125, 0.75) (3.125, 1.25) (4.125, 1.75) (5.125, 2.25)|"
				"(3.25, -0.125) (5.25, 0.0) (7.25, 0.125) (9.25, 0.25) (11.25, 0.375) (13.25, 0.5)|114 (3, 6) (4, 9) (5, 12) (6, 15) (7, 18) (8, 21)|"
				"8.550000064074993 (0.0, 0.125, 0.3, 0.5) (0.1, 0.225, 0.3, 0.5) (0.2, 0.325, 0.3, 0.5) (0.3, 0.425, 0.3, 0.5) (0.4, 0.525, 0.3, 0.5) (0.5, 0.625, 0.3, 0.5)|", "shapes");
			// an index past the end raising mid-statement, an int32 overflow and a float into an ivec component (each store before it kept, the raising
			// one not), a callee growing the buffer and one replacing it between a component read and a store, an element reference live across them
			same_everywhere({ R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::ivec2> G = [math::ivec2(1, 2), math::ivec2(2000000000, 4)];
void grow() { P.push(math::vec2(7, 8)); }
void clear_it() { P = []; }
function past_end(int n) -> string { string m = ""; try { for (int i = 0; i < n; ++i) { P[i].x += 10.0; P[i].y = P[i + 1].y; } } catch (e) { m = e; } return m + " " + P.join(" "); }
function overflow() -> string { string m = ""; try { for (int i = 0; i < 2; ++i) { G[i].x *= 2; } } catch (e) { m = e; } return m + " " + G.join(" "); }
function float_into_ivec() -> string { string m = ""; try { for (int i = 0; i < 2; ++i) { G[i].y = 1e100; } } catch (e) { m = e; } return m + " " + G.join(" "); }
function callee_grows(int n) -> string { float s = 0.0; for (int i = 0; i < n; ++i) { s += P[i].x; if (i == 1) { grow(); } P[i].y = s; } return to_string(s) + " " + P.join(" "); }
function callee_clears(int n) -> string { string m = ""; try { for (int i = 0; i < n; ++i) { P[i].x = 1.0; if (i == 0) { clear_it(); } P[i].y = 2.0; } } catch (e) { m = e; } return m + " " + to_string(P.size()); }
function alias_live(int n) -> string { var& r = P[0]; for (int i = 0; i < n; ++i) { P[0].x += 1.0; r.y += 10.0; } return to_string(r) + " " + to_string(P[0]); }
past_end(3);)JAI", "overflow();", "float_into_ivec();", "callee_grows(4);", "alias_live(3);", "callee_clears(3);" },
				"Array index 3 out of bounds for array of size 3 (11.0, 4.0) (13.0, 6.0) (15.0, 6.0)|Integer overflow: the value does not fit an int32 component (2, 2) (2000000000, 4)|"
				"Cannot store a float in a math::ivec2 component: cast<int>(x) truncates toward zero (2, 2) (2000000000, 4)|46.0 (11.0, 11.0) (13.0, 24.0) (15.0, 39.0) (7.0, 46.0)|(14.0, 41.0) (14.0, 41.0)|"
				"Array index 0 out of bounds for array of size 0 0|", "raises and mutations");
			// the stack form takes them without an element value: a loop its try keeps open runs them through the element rows
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			e->execute(R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6), math::vec2(7, 8)];
array<math::vec2> V = [math::vec2(0.5, 0.25), math::vec2(0.5, 0.25), math::vec2(0.5, 0.25), math::vec2(0.5, 0.25)];
int calls = 0;
void tick() { calls = calls + 1; }
function closed(int n) -> float { auto& pos = P; auto& vel = V; float s = 0.0; for (int i = 0; i < n; ++i) { pos[i].x += vel[i].x * 0.5; pos[i].y = pos[i].y + vel[i].y; s += pos[i].x; } return s; }
function open(int n) -> float { auto& pos = P; float s = 0.0; for (int i = 0; i < n; ++i) { try { tick(); } catch (e) { } pos[i].x += 1.0; s += pos[i].y; } return s; }
closed(4) + open(4);)JAI");
			e->execute("open(4);");
		});

		test("components_through_element_references_and_pushes_of_elements", [this]() {
			// a by-reference loop's variable and an element reference read and store their element's words: a reference parameter, a color
			// buffer, an ivec overflow and a float into an ivec (each store before it kept), a push into the referenced buffer between two
			// touches, an element gone under a reference and under a loop's variable; pushes of another buffer's element, a value and the
			// buffer's own element past its room
			same_everywhere({ R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::ivec2> G = [math::ivec2(1, 2), math::ivec2(2000000000, 4)];
array<math::vec2> Q = [math::vec2(0.5, 1.5), math::vec2(2.5, 3.5), math::vec2(4.5, 5.5)];
array<math::color> C = [math::color(0.1, 0.2, 0.3, 1.0), math::color(0.4, 0.5, 0.6, 0.5)];
void clear_it() { P = []; }
void shrink() { P.resize(1); }
function by_ref(array<math::vec2>& c) -> string { float s = 0.0; for (auto& p : c) { s += p.x * 2.0 - p.y; p.x += 0.5; p.y = p.x * 3.0; } return to_string(s) + " " + c.join(" "); }
function colors() -> string { float s = 0.0; for (auto& c : C) { c.g = c.r + 0.125; c.a *= 0.5; s += c.r + c.g + c.b + c.a; } return to_string(s) + " " + C.join(" "); }
function ints() -> string { string m = ""; try { for (auto& g : G) { g.y += g.x; g.x *= 2; } } catch (e) { m = e; } return m + " " + G.join(" "); }
function float_into_ivec() -> string { string m = ""; try { for (auto& g : G) { g.x = 2.5; } } catch (e) { m = e; } return m + " " + G.join(" "); }
function element_ref() -> string { auto& r = P[1]; r.x += 10.0; r.y = r.x + P[0].y; P.push(math::vec2(9, 9)); r.x -= 1.0; return to_string(r) + " " + P.join(" "); }
function gone() -> string { string m = ""; try { auto& r = P[2]; shrink(); r.x = 1.0; } catch (e) { m = e; } return m + " " + P.join(" "); }
function gone_read() -> string { string m = ""; P = [math::vec2(1, 2), math::vec2(3, 4)]; try { float s = 0.0; for (auto& p : P) { s += p.x; clear_it(); s += p.y; } m = to_string(s); } catch (e) { m = e; } return m + " " + to_string(P.size()); }
function pushes() -> string { array<math::vec2> out = []; for (int i = 0; i < Q.size(); ++i) { out.push(Q[i]); } math::vec2 v = math::vec2(0.1, 0.2); out.push(v); Q.push(Q[0]); Q.push(Q[Q.size() - 1]); for (int i = 0; i < 9; ++i) { out.push(out[0]); } array<math::ivec2> gi = []; for (int i = 0; i < 2; ++i) { gi.push(G[i]); } return out.join(" ") + "|" + Q.join(" ") + "|" + gi.join(" "); }
by_ref(P) + "|" + colors() + "|" + ints() + "|" + float_into_ivec() + "|" + element_ref() + "|" + gone() + "|" + gone_read() + "|" + pushes();)JAI" },
				"6.0 (1.5, 4.5) (3.5, 10.5) (5.5, 16.5)|2.900000013411045 (0.1, 0.225, 0.3, 0.5) (0.4, 0.525, 0.6, 0.25)|Integer overflow: the value does not fit an in"
				"t32 component (2, 3) (2000000000, 2000000004)|Cannot store a float in a math::ivec2 component: cast<int>(x) truncates toward zero (2, 3) (2000000000, 2000000004)|(12.5, 18.0) (1.5, 4.5) (12.5, 18.0) (5.5, 16.5) (9.0, 9.0)|Reference to a remov"
				"ed array element (1.5, 4.5)|10.0 0|(0.5, 1.5) (2.5, 3.5) (4.5, 5.5) (0.1, 0.2) (0.5, 1.5) (0.5, 1.5) (0.5, 1.5) (0.5, 1.5) (0.5, 1.5) (0.5, 1.5) (0.5,"
				" 1.5) (0.5, 1.5) (0.5, 1.5)|(0.5, 1.5) (2.5, 3.5) (4.5, 5.5) (0.5, 1.5) (0.5, 1.5)|(2, 3) (2000000000, 2000000004)|", "references and pushes");
			// the vm takes them without an element value: a loop its try keeps open reads and stores through the loop's variable in place, and
			// a push of an element appends the element's words
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			e->execute(R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6), math::vec2(7, 8)];
int calls = 0;
void tick() { calls = calls + 1; }
function open() -> float { float s = 0.0; for (auto& p : P) { try { tick(); } catch (e) { } p.x += 1.0; s += p.y; } return s; }
function copies() -> int { array<math::vec2> out = []; for (int i = 0; i < P.size(); ++i) { try { tick(); } catch (e) { } out.push(P[i]); } return out.size(); }
open() + copies();)JAI");
			e->execute("open();");
			e->execute("copies();");
		});

		test("statements_over_several_elements_and_loop_references_lower", [this]() {
			// a float statement reading several elements (each raises at its first component, before anything is stored) and a by-reference
			// loop variable over vectors used whole: an index past the end mid-loop and an element removed under the loop's variable
			same_everywhere({ R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::vec2> V = [math::vec2(0.5, 0.25), math::vec2(0.5, 0.25)];
function step(int n) -> string { string m = ""; array<math::vec2> pos = P; array<math::vec2> vel = V; try { for (int i = 0; i < n; ++i) { pos[i] = pos[i] + vel[i] * 0.5; } } catch (e) { m = e; } return m + " " + pos.join(" "); }
function into(array<math::vec2>& out, int n) -> string { string m = ""; array<math::vec2> v = V; array<math::vec2> p = P; try { for (int i = 0; i < n; ++i) { out[i] += v[i] - p[i] * 0.25; } } catch (e) { m = e; } return m + " " + out.join(" "); }
function refs() -> string { array<math::vec2> pts = P; math::vec2 base = math::vec2(10, 20); float s = 0.0; for (auto& p : pts) { math::vec2 q = base + p * 0.5; s += q.x + q.y; } return to_string(s); }
function gone_ref() -> string { string m = ""; array<math::vec2> pts = P; math::vec2 base = math::vec2(1, 1); float s = 0.0; try { for (auto& p : pts) { if (s > 0.0) { pts.clear(); } math::vec2 q = base + p; s += q.x; } } catch (e) { m = e; } return m + " " + to_string(s); }
array<math::vec2> O = [math::vec2(0, 0), math::vec2(1, 1), math::vec2(2, 2), math::vec2(3, 3)];
step(3) + "|" + into(O, 4) + "|" + refs() + "|" + gone_ref();)JAI" },
				"Array index 2 out of bounds for array of size 2 (1.25, 2.125) (3.25, 4.125) (5.0, 6.0)|Array index 2 out of bounds for array of size 2 (0.25, -0.25) ("
				"0.75, 0.25) (2.0, 2.0) (3.0, 3.0)|100.5|Reference to a removed array element 2.0|", "several elements and references");
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			std::string listings;
			e->disassembly_sink([&](const std::string& listing, const std::string&) { listings += listing; });
			e->execute(R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::vec2> V = [math::vec2(0.5, 0.25), math::vec2(0.5, 0.25)];
function step(int n) -> string { string m = ""; array<math::vec2> pos = P; array<math::vec2> vel = V; try { for (int i = 0; i < n; ++i) { pos[i] = pos[i] + vel[i] * 0.5; } } catch (e) { m = e; } return m + " " + pos.join(" "); }
function into(array<math::vec2>& out, int n) -> string { string m = ""; array<math::vec2> v = V; array<math::vec2> p = P; try { for (int i = 0; i < n; ++i) { out[i] += v[i] - p[i] * 0.25; } } catch (e) { m = e; } return m + " " + out.join(" "); }
function refs() -> string { array<math::vec2> pts = P; math::vec2 base = math::vec2(10, 20); float s = 0.0; for (auto& p : pts) { math::vec2 q = base + p * 0.5; s += q.x + q.y; } return to_string(s); }
function gone_ref() -> string { string m = ""; array<math::vec2> pts = P; math::vec2 base = math::vec2(1, 1); float s = 0.0; try { for (auto& p : pts) { if (s > 0.0) { pts.clear(); } math::vec2 q = base + p; s += q.x; } } catch (e) { m = e; } return m + " " + to_string(s); }
array<math::vec2> O = [math::vec2(0, 0), math::vec2(1, 1), math::vec2(2, 2), math::vec2(3, 3)];
step(3) + "|" + into(O, 4) + "|" + refs() + "|" + gone_ref();)JAI");
		});

		test("by_value_range_variables_over_vectors_lower", [this]() {
			// a by-value loop variable over vectors is a copy the body may change: stores into it, an element changed after the copy, ints, a const
			// color, a container a callee grows, a variable passed whole (kept boxed), a continue
			same_everywhere({ R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::ivec2> G = [math::ivec2(1, 2), math::ivec2(3, -4)];
array<math::color> C = [math::color(0.1, 0.2, 0.3, 1.0), math::color(0.4, 0.5, 0.6, 0.5)];
int grows = 0;
void grow() { if (grows < 2) { grows = grows + 1; P.push(math::vec2(7, 8)); } }
array<math::vec2> kept = [];
void keep(math::vec2 v) { kept.push(v); }
function scaled() -> string { array<math::vec2> pts = P; float s = 0.0; for (math::vec2 p : pts) { p = p * 2.0; p.y += 1.0; s += p.x + p.y; } return to_string(s) + " " + pts.join(" "); }
function copies() -> string { array<math::vec2> pts = P; float s = 0.0; for (auto q : pts) { pts[0].x = 100.0; s += q.x; } return to_string(s) + " " + pts.join(" "); }
function ints() -> string { array<math::ivec2> gs = G; int s = 0; for (math::ivec2 g : gs) { s += g.x * g.y; g.x = 0; } return to_string(s) + " " + gs.join(" "); }
function colors() -> string { array<math::color> cs = C; float s = 0.0; for (const math::color c : cs) { s += c.r + c.a; } return to_string(s); }
function grown(array<math::vec2>& pts) -> string { float s = 0.0; for (math::vec2 p : pts) { grow(); s += p.x; } return to_string(s) + " " + to_string(pts.size()); }
function escaping() -> string { array<math::vec2> pts = P; for (math::vec2 p : pts) { keep(p); } return kept.join(" "); }
function skipped() -> string { array<math::vec2> pts = P; float s = 0.0; for (math::vec2 p : pts) { if (p.x > 4.0) { continue; } s += p.y; } return to_string(s); }
scaled() + "|" + copies() + "|" + ints() + "|" + colors() + "|" + grown(P) + "|" + escaping() + "|" + skipped();)JAI" },
				"45.0 (1.0, 2.0) (3.0, 4.0) (5.0, 6.0)|9.0 (100.0, 2.0) (3.0, 4.0) (5.0, 6.0)|-10 (1, 2) (3, -4)|2.0000000074505806|23.0 5|(1.0, 2.0) (3.0, 4.0) (5.0, "
				"6.0) (7.0, 8.0) (7.0, 8.0)|6.0|", "by-value loop variables");
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			std::string listings;
			e->disassembly_sink([&](const std::string& listing, const std::string&) { listings += listing; });
			e->execute(R"JAI(
array<math::vec2> P = [math::vec2(1, 2), math::vec2(3, 4), math::vec2(5, 6)];
array<math::ivec2> G = [math::ivec2(1, 2), math::ivec2(3, -4)];
array<math::color> C = [math::color(0.1, 0.2, 0.3, 1.0), math::color(0.4, 0.5, 0.6, 0.5)];
int grows = 0;
void grow() { if (grows < 2) { grows = grows + 1; P.push(math::vec2(7, 8)); } }
array<math::vec2> kept = [];
void keep(math::vec2 v) { kept.push(v); }
function scaled() -> string { array<math::vec2> pts = P; float s = 0.0; for (math::vec2 p : pts) { p = p * 2.0; p.y += 1.0; s += p.x + p.y; } return to_string(s) + " " + pts.join(" "); }
function copies() -> string { array<math::vec2> pts = P; float s = 0.0; for (auto q : pts) { pts[0].x = 100.0; s += q.x; } return to_string(s) + " " + pts.join(" "); }
function ints() -> string { array<math::ivec2> gs = G; int s = 0; for (math::ivec2 g : gs) { s += g.x * g.y; g.x = 0; } return to_string(s) + " " + gs.join(" "); }
function colors() -> string { array<math::color> cs = C; float s = 0.0; for (const math::color c : cs) { s += c.r + c.a; } return to_string(s); }
function grown(array<math::vec2>& pts) -> string { float s = 0.0; for (math::vec2 p : pts) { grow(); s += p.x; } return to_string(s) + " " + to_string(pts.size()); }
function escaping() -> string { array<math::vec2> pts = P; for (math::vec2 p : pts) { keep(p); } return kept.join(" "); }
function skipped() -> string { array<math::vec2> pts = P; float s = 0.0; for (math::vec2 p : pts) { if (p.x > 4.0) { continue; } s += p.y; } return to_string(s); }
scaled() + "|" + copies() + "|" + ints() + "|" + colors() + "|" + grown(P) + "|" + escaping() + "|" + skipped();)JAI");
			auto chunk_of = [&](const char* name) {
				const size_t at = listings.find(std::string("== ") + name + " (");
				if (at == std::string::npos) { return std::string(); }
				const size_t end = listings.find("\n== ", at + 1);
				return listings.substr(at, end == std::string::npos ? std::string::npos : end - at);
			};
			const std::string escaping = chunk_of("escaping");
			check_true(escaping.find("'p'") != std::string::npos && escaping.find("byref") == std::string::npos, "a variable passed whole keeps its by-value binding\n" + escaping);
		});

		test("a_member_read_over_an_element_reference_reads_the_held_instance", [this]() {
			same_everywhere({ R"JAI(
string LOG = "";
class Item {
	float x = 0.0; int kind = 0; bool taken = false;
	Item(float x_, int k) { x = x_; kind = k; }
	~Item() { LOG = LOG + "~" + to_string(kind); }
	string name() { return "n" + to_string(kind); }
}
class R {
	array<shared_ptr<Item>> items = [];
	float acc = 0.0;
	string names = "";
	void collect(array<int>& out, float a, float b, string s, int k) { acc = acc + a + b; names = names + s; out.push(k); }
	string draw() {
		array<int> out = [];
		int before = items[0].use_count();
		for (auto& e : items) {
			if (e.taken) { continue; }
			collect(out, e.x, e.x, e.name(), e.kind);
		}
		return to_string(acc) + ":" + names + ":" + to_string(out.size()) + to_string(out[1]) + ":" + to_string(items[0].use_count() - before);
	}
}
shared_ptr<R> r = new R();
r.items.push(new Item(1.5, 1));
r.items.push(new Item(2.5, 2));
r.items.push(new Item(4.0, 3));
r.items[1].taken = true;
string out = r.draw() + "/" + r.draw();
r.items = [];
out + " " + LOG;)JAI" },
				"11.0:n1n3:23:0/22.0:n1n3n1n3:23:0 ~3~2~1|", "element reference");
		});
	}
};

}

using vector_component_read_tests = jai::foundry::tests::vector_component_read_tests;
FOUNDRY_REGISTER(vector_component_read_tests)
