#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

struct register_paths_host { int raw = 1; int reads = 0; };

// g[y][x], v[i].x, m[k].pos.y += 1: a path of members and subscripts walked to its last step (FIELD_PATH, FIELD_PATH_SET), against the interpreter, the VM and its
// reference mode, and the register form with its loops as blocks once hot, at once and never
class register_paths_tests : public suite {
public:
	register_paths_tests() : suite("Register Paths") {}

	void forge_tests() override {
		test("elements_of_elements_answer_as_the_other_backends_do", [this]() {
			agree(R"(
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				int ints(array<array<int>>& g, int n) { int s = 0; for (int r = 0; r < n; ++r) { for (int y = 0; y < 3; ++y) { for (int x = 0; x < 3; ++x) { s += g[y][x]; g[y][x] = x + y; g[y][x] += 3; g[y][x] -= 1; g[y][x]++; g[y][x] *= 2; s += g[y][2] + g[1][x]; } } } return s; }
				array<array<int>> G = [[1, 2, 3], [4, 5, 6], [7, 8, 9]];
				note(`${ints(G, 4)} ${G}`);
				float floats(array<array<float>>& g) { float s = 0.0; for (int y = 0; y < 2; ++y) { for (int x = 0; x < 2; ++x) { g[y][x] = x; g[y][x] += 0.5; g[y][x] /= 4.0; g[y][x] *= y + 2; s += g[y][x]; } } return s; }
				array<array<float>> F = [[1.0, 2.0], [3.0, 4.0]]; note(`${floats(F)} ${F}`);
				string bools(array<array<bool>>& g, array<array<char>>& c, array<array<string>>& t) {
					string s = "";
					for (int y = 0; y < 2; ++y) { for (int x = 0; x < 2; ++x) {
						if (g[y][x]) { s += "t"; } else { s += "f"; }
						g[y][x] = !g[y][x]; s += c[y][x]; c[y][x] = 'z'; s += t[y][x]; t[y][x] = `${x}${y}`; t[y][x] += "!"; s += t[y][x] + c[y][x]; if (c[y][x] == 'z') { s += "="; }
					} }
					return s;
				}
				array<array<bool>> B = [[true, false], [false, true]]; array<array<char>> C = [['a', 'b'], ['c', 'd']]; array<array<string>> T = [["p", "q"], ["r", "s"]];
				note(bools(B, C, T)); note(`${B} ${C} ${T}`);
				var mixed(array<var>& g) { var s = 0; for (int y = 0; y < 3; ++y) { for (int x = 0; x < 2; ++x) { s += g[y][x]; if (x == 0) { g[y][x] = 2.5; } else { g[y][x] = 7; } g[y][x] += 1; s += g[y][x]; } } return s; }
				array<var> M = [[1, 2.5], [3, 4], [5.5, 6]]; note(`${mixed(M)} ${M}`);
				void edges(array<array<int>>& g, array<var>& m) {
					for (int k = 0; k < 3; ++k) {
						int big = 9; int neg = -1; int one = 1;
						note(tried([&]() { note(g[big][one]); }) + tried([&]() { note(g[one][big]); }) + tried([&]() { note(g[neg][one]); }) + tried([&]() { note(g[one][neg]); }));
						note(tried([&]() { g[big][one] = 1; }) + tried([&]() { g[one][big] = 1; }) + tried([&]() { g[one][neg] += 1; }) + tried([&]() { g[big][big]++; }));
						note(tried([&]() { note(m[one][one]); }) + tried([&]() { note(m[2][one]); }) + tried([&]() { m[2][one] = 4; }) + tried([&]() { m[3][one] = 4; }));
					}
				}
				array<var> N = [[1, 2], [3, 4], 5, "txt"]; edges(G, N); note(N);
				string swept(array<array<int>>& g) { string s = ""; for (int i = 0; i < 4; ++i) { try { int one = 1; s += `${g[i][one]} `; g[i][one] = 40 + i; } catch (e) { s += `${i}:${e.message} `; } } return s; }
				note(swept(G)); note(G);
				int three(array<array<array<int>>>& q) { int s = 0; for (int a = 0; a < 2; ++a) { for (int b = 0; b < 2; ++b) { for (int c = 0; c < 2; ++c) { q[a][b][c] += a * 4 + b * 2 + c; s = s * 3 + q[a][b][c]; } } } return s; }
				array<array<array<int>>> Q = [[[0, 1], [2, 3]], [[4, 5], [6, 7]]]; note(`${three(Q)} ${Q}`);
				void over(array<array<int>>& g) { int z = 0; g[z][z] = 9223372036854775807; for (int i = 0; i < 2; ++i) { try { g[z][z] += 1; } catch (e) { note(e.message); } try { g[z][z] %= 0; } catch (e) { note(e.message); } } note(g[z][z]); }
				over(G);
				int transpose(array<array<int>>& g) { for (int y = 0; y < 3; ++y) { for (int x = y; x < 3; ++x) { int t = g[y][x]; g[y][x] = g[x][y]; g[x][y] = t; } } g[0] = g[1]; int one = 1; g[one][one] = -5; return g[0][one]; }
				G[0][0] = 0; note(`${transpose(G)} ${G}`);
			)");
		});

		test("a_number_into_a_field_a_path_ends_at_is_the_same_store_by_every_route", [this]() {
			agree(R"JAI(
				enum Tone { LOW, HIGH }
				class In { float f = 0.5; int n = 1; bool on = false; Tone tone = Tone::LOW; char c = 'a'; }
				class Mid { In in; shared_ptr<In> h; var any = 0.0; float g = 1.5; ~Mid() { note(`~${g}`); } }
				class More : Mid { int extra = 7; float own = 2.0; }
				class Prop { float raw = 1.0; float _get_v() { note("get"); return raw * 10.0; } void _set_v(float x) { note("set"); raw = x; } }
				class Holds { float pad = 0.0; Prop p; Mid mid; void own(float x, int k) { pad = k; p.raw = x; p.v = x; p.v += 1.0; mid.g = k; mid.in.f = k; mid.in.n += k; this.mid.any = k; } }
				string tried(function f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				string told(const Mid& m) { return `${m.g} ${m.in.f} ${m.in.n} ${m.in.on} ${m.in.tone} ${m.in.c} ${m.any}`; }
				float pass(Mid& m, float x, int k) {
					m.g = x; m.g += 1.0; m.g -= k; m.in.f = x * 2.0; m.in.f *= 2; m.in.n = k; m.in.n += 3; ++m.in.n; m.in.n *= 2; m.in.n /= 3; m.in.n--;
					m.in.on = k > 1; m.in.tone = k > 1 ? Tone::HIGH : Tone::LOW; m.in.c = k > 1 ? 'x' : 'y'; m.any = x; m.any = k; m.any += 1; m.any = k > 1; m.any = x;
					float s = m.g + m.in.f + m.in.n; m.g = k; m.in.f = 7; m.any = k;
					return s + m.g + m.in.f;
				}
				{ Mid a; More b; shared_ptr<Mid> h = make_shared<More>(); for (int k = 0; k < 4; ++k) { note(`${pass(a, k + 0.25, k)} ${told(a)}`); note(`${pass(b, k + 0.5, k)} ${told(b)} ${b.own}`); note(`${pass(h, k + 0.75, k)} ${told(h)}`); } }
				float deep(Mid& m, float x) { m.h.f = x; m.h.f += 1.0; m.h.n = 3; return m.h.f + m.h.n; }
				{ Mid m; for (int k = 0; k < 6; ++k) { m.h = k % 3 == 2 ? null : make_shared<In>(); note(tried([&]() { note(deep(m, k)); }) + tried([&]() { m.h.n += 1; }) + tried([&]() { note(m.h.f); })); } }
				{ Holds q; for (int k = 0; k < 3; ++k) { q.own(k + 0.5, k); q.p.v = k; note(`${q.pad} ${q.p.raw} ${q.p.v} ${told(q.mid)}`); } }
				{ Mid m; float& r = m.g; int& n = m.in.n; for (int k = 0; k < 3; ++k) { m.g = k + 0.5; r += 1.0; m.g += r; m.in.n = k; n += 2; ++m.in.n; note(`${m.g} ${r} ${m.in.n} ${n}`); } auto f = [&m](float x) { m.g = x; m.in.f = x; return m.g + m.in.f; }; for (int k = 0; k < 3; ++k) { note(f(k)); } }
				shared_ptr<Mid> H = make_shared<Mid>(); float drop() { H = null; return 4.0; }
				void lets(int k) { if (!H) { H = make_shared<Mid>(); } H.g = k; H.g = k == 1 ? drop() : 2.0; note(H.g); }
				for (int k = 0; k < 3; ++k) { note(tried([&]() { lets(k); })); }
				float gone(array<Mid>& xs) { xs.clear(); return 9.0; }
				void last(array<Mid>& xs, int k) { Mid& m = xs[0]; m.g = k; m.g = k == 1 ? gone(xs) : 3.0; m.in.n = k; note(m.g); }
				for (int k = 0; k < 3; ++k) { array<Mid> xs = [Mid()]; note(tried([&]() { last(xs, k); })); }
				float bump(Mid& m) { m.g = 10.0; m.in.n = 20; return 1.0; }
				{ Mid m; for (int k = 0; k < 3; ++k) { m.g = k; m.g += bump(m); m.in.n += cast<int>(bump(m)); m.g = m.g + bump(m) * m.g; note(told(m)); } }
				{ Mid m; for (int k = 0; k < 3; ++k) { m.in.n = 9223372036854775807; note(tried([&]() { m.in.n += 1; }) + tried([&]() { ++m.in.n; }) + tried([&]() { m.in.n /= 0; }) + ` ${m.in.n}`); m.g = 9007199254740993; note(`${m.g}`); m.in.f = -0.0; m.in.f *= 0.0; note(1.0 / m.in.f); } }
				Mid made(int k) { Mid m; m.g = k; return m; }
				{ float s = 0.0; for (int k = 0; k < 3; ++k) { s += made(k).in.f + made(k + 10).g; note(s); } }
			)JAI");
		});

		test("an_element_s_field_and_a_vector_s_component_end_a_path_as_any_field_does", [this]() {
			agree(R"JAI(
				enum Tone { LOW, HIGH }
				class In { float f = 0.5; int n = 1; bool on = false; Tone tone = Tone::LOW; char c = 'a'; }
				class Mid { In in; shared_ptr<In> h; var any = 0.0; float g = 1.5; ~Mid() { note(`~${g}`); } }
				class More : Mid { int extra = 7; float own = 2.0; }
				class Prop { float raw = 1.0; float _get_v() { note("get"); return raw * 10.0; } void _set_v(float x) { note("set"); raw = x; } }
				class Holds { float pad = 0.0; Prop p; Mid mid; void own(float x, int k) { pad = k; p.raw = x; p.v = x; p.v += 1.0; mid.g = k; mid.in.f = k; mid.in.n += k; this.mid.any = k; } }
				string tried(function f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				string told(const Mid& m) { return `${m.g} ${m.in.f} ${m.in.n} ${m.in.on} ${m.in.tone} ${m.in.c} ${m.any}`; }
				class Both { In in; In other; math::vec3 v; }
				array<float> OUT = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
				{ Both shared; shared.in.f = 0.125; shared.v.y = 0.5; array<int> turns = [0, 1, 2, 3, 4, 5, 6, 7];
					parallel_for (int i : turns) { Both own; array<Both> mine = [Both(), Both()]; for (int k = 0; k < 40; ++k) { own.in.f = i; own.in.n += k; own.other.f += shared.in.f; own.v.x += shared.v.y; mine[k & 1].in.f += own.other.f; mine[k & 1].v.z = k; } OUT[i] = own.in.f + own.in.n + own.other.f + own.v.x + mine[0].in.f + mine[1].v.z; }
					note(`${OUT}`); }
				class Dot { float x = 1.0; int n = 1; } class Box { Dot dot; math::vec3 v; math::vec2 w; math::ivec3 q; math::color tint; array<Dot> dots = [Dot(), Dot()]; }
				float parts(Box& b, float x, int k) {
					b.v.x = x; b.v.y += x; b.v.z -= k; b.v.x *= 3; b.v.y = k; b.w.y = 0.1; b.w.y += 0.2; b.q.x = k; b.q.y += 2; b.q.z -= k; b.tint.r = 0.5; b.tint.a *= 0.25;
					b.dots[k & 1].x = x; b.dots[k & 1].x += 1.0; b.dots[k & 1].n += k; b.dots[1].n++; b.dots[k & 1].x = 3; b.dots[k & 1].x = x;
					return b.v.x + b.v.y * 2.0 + b.v.z * 3.0 + b.w.y + b.q.x + b.q.y * b.q.z + b.tint.r + b.tint.a + b.dots[k & 1].x + b.dots[1].n + b.w.x;
				}
				{ Box b; array<Box> bs = [Box(), Box()]; for (int k = 0; k < 4; ++k) { note(parts(b, k + 0.3, k)); note(parts(bs[k & 1], k + 0.6, k)); note(`${b.v} ${b.w} ${b.q} ${b.tint} ${b.dots[0].x} ${b.dots[1].n} ${bs[0].v} ${bs[1].dots[1].x}`); } }
				void outside(array<Mid>& xs, array<Dot>& ds, int i) { xs[i].g = 4.0; xs[i].in.f = 3.0; xs[i].h.f = 2.0; ds[i].x = 5.0; ds[i].n += 1; }
				{ array<Mid> xs = [Mid(), Mid()]; array<Dot> ds = [Dot(), Dot()]; for (int k = 0; k < 12; ++k) { int at = k < 8 ? k & 1 : k == 8 ? 2 : k == 9 ? -1 : k & 1; xs[0].h = make_shared<In>(); xs[1].h = k == 11 ? null : make_shared<In>(); if (k == 10) { ds.pop(); }
					note(tried([&]() { outside(xs, ds, at); }) + tried([&]() { note(ds[at].x + ds[at].n); }) + tried([&]() { note(xs[at].h.f + xs[at].in.f); })); } }
				int cuts(var v) { v.g = 1; v.in.f = 2; v.any = v.g + v.in.f; return v.in.n; }
				{ var a = Mid(); var c = Both(); for (int k = 0; k < 4; ++k) { note(tried([&]() { note(cuts(a)); }) + tried([&]() { note(cuts(c)); }) + tried([&]() { note(cuts(k)); })); } }
				float at(Mid& m) { return m.h.f; }
				{ Mid m; m.h = make_shared<In>(); for (int k = 0; k < 40; ++k) { if (k == 39) { m.h = null; } if (k > 37) { note(k); } at(m); } }
			)JAI");
		});

		test("a_class_a_reload_changes_between_two_passes_moves_the_field_a_path_ends_at", [this]() {
			agree(R"JAI(
				class In { float f = 0.5; int n = 1; } class Mid { In in; float g = 1.5; float other = 2.0; } class Top { Mid mid; float t = 3.0; array<In> ins = [In(), In()]; }
				Top KEPT;
				string pass(Top& a, float x, int k) { a.t = x; a.t += 1.0; a.mid.g = k; a.mid.g += x; a.mid.in.f = x; a.mid.in.n += k; a.ins[k & 1].f = x; a.ins[k & 1].n += 1; return `${a.t} ${a.mid.g} ${a.mid.in.f} ${a.mid.in.n} ${a.ins[k & 1].f} ${a.ins[1].n}`; }
				void change(int k) {
					if (k == 20) { reload("class Mid { int before = 7; float other = 2.0; In in; float g = 1.5; }"); }
					if (k == 24) { reload("class Top { array<In> ins = [In(), In()]; string name = \"t\"; Mid mid; float t = 3.0; }"); }
					if (k == 28) { reload("class In { int n = 1; string text = \"i\"; float f = 0.5; }"); }
					if (k == 32) { reload("class Mid { var g = 1.5; In in; }"); }
					if (k == 36) { reload("class In { int f = 5; float n = 1.0; }"); }
					if (k == 38) { reload("class In { int n = 1; float f = 0.5; }"); }
					if (k == 40) { reload("class Mid { float raw = 0.0; float _get_g() { return raw * 2.0; } void _set_g(float x) { raw = x; } In in; }"); }
				}
				string kept(int n) { string s = ""; for (int k = 0; k < n; ++k) { change(k); Top fresh; try { string r = pass(KEPT, k + 0.5, k) + " " + pass(fresh, k + 0.25, k); if (k > 18) { s += `${k}: ${r}\n`; } } catch (e) { s += `${k}: ${e.message}\n`; } } return s; }
				note(kept(44)); note(pass(KEPT, 0.5, 1));
			)JAI", [](jai::engine& e) { e.add_function("reload", [raw = &e](const std::string& a_text) { raw->execute(a_text); }); });
		});

		test("a_component_of_an_element_a_field_or_a_reference_is_its_own_number", [this]() {
			agree(R"(
				using math::vec2; using math::vec3; using math::vec4; using math::ivec2; using math::ivec3; using math::color;
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class Body { vec3 pos = vec3(1.0, 2.0, 3.0); ivec2 cell = ivec2(4, 5); color tint = color(0.5, 0.25, 0.125, 1.0); var any = vec2(8.0, 9.0); array<vec3> trail = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)];
					float own(int i) { pos.x += 1.5; this.pos.y = trail[i].z; trail[i].x *= 2.0; this.trail[i].y -= 0.25; cell.x += 3; any.y = 1; return pos.x + pos.y + trail[i].x + this.trail[i].y + cell.x + any.y; } }
				float each(array<vec3>& v) { float s = 0.0; for (int i = 0; i < v.size(); ++i) { s += v[i].x * 2.0; v[i].y = v[i].x + 1.0; v[i].z += 0.1; v[i].x -= 1; s += v[i].y + v[i].z; } return s; }
				array<vec3> V = [vec3(1.0, 2.0, 3.0), vec3(4.0, 5.0, 6.0)]; for (int k = 0; k < 3; ++k) { note(`${each(V)} ${V}`); }
				float refs(array<vec3>& v) { float s = 0.0; for (auto& p : v) { s += p.x; p.y = p.x + 1.0; p.z *= 0.5; s += p.y + p.z; } vec3& last = v[1]; last.x = 7; s += last.x + v[1].x; return s; }
				for (int k = 0; k < 3; ++k) { note(`${refs(V)} ${V}`); }
				int whole(array<ivec3>& v) { int s = 0; for (int i = 0; i < v.size(); ++i) { v[i].x += i; v[i].y = v[i].x * 2; v[i].z--; s += v[i].x + v[i].y * v[i].z; } return s; }
				array<ivec3> I = [ivec3(1, 2, 3), ivec3(4, 5, 6)]; note(`${whole(I)} ${I}`);
				void narrow(array<ivec3>& v, array<vec3>& f) { int i = 0; int j = 5; int big = 5000000000; for (int k = 0; k < 2; ++k) {
					try { v[i].x = big; } catch (e) { note(e.message); } try { v[i].x += big; } catch (e) { note(e.message); } v[i].x = 2147483647; try { v[i].x += 1; } catch (e) { note(e.message); } try { v[i].y /= 0; } catch (e) { note(e.message); }
					f[i].x = 0.1; f[i].y = 16777217; f[i].z = big; note(`${f[i].x == 0.1} ${f[i].x} ${f[i].y} ${f[i].z}`);
					try { note(f[j].x); } catch (e) { note(e.message); } try { f[j].x = 1.0; } catch (e) { note(e.message); } try { f[j].x += 1.0; } catch (e) { note(e.message); }
				} }
				narrow(I, V); note(I);
				string colors(array<color>& c, array<vec4>& w, array<vec2>& t) { string s = ""; for (int i = 0; i < 2; ++i) { c[i].r = 1; c[i].a *= 0.5; w[i].w += c[i].g; t[i].x = 3.5; t[i].y += t[i].x; s += `${c[i].r} ${c[i].g} ${c[i].b} ${c[i].a} ${w[i].w} ${t[i].x} ${t[i].y} `; } return s; }
				array<color> CC = [color(0.1, 0.2, 0.3, 0.4), color(0.5, 0.6, 0.7, 0.8)]; array<vec4> W4 = [vec4(1.0, 2.0, 3.0, 4.0), vec4(5.0, 6.0, 7.0, 8.0)]; array<vec2> T2 = [vec2(1.0, 2.0), vec2(3.0, 4.0)]; note(colors(CC, W4, T2));
				Body b; for (int k = 0; k < 3; ++k) { note(`${b.own(k % 2)} ${b.pos} ${b.cell} ${b.any} ${b.trail}`); }
				float bodies(array<Body>& bs, array<shared_ptr<Body>>& hs, map<string, vec3>& m) { float s = 0.0; for (int i = 0; i < 2; ++i) {
					bs[i].pos.x += 1.0; bs[i].trail[i].y = bs[i].pos.x; hs[i].pos.z = bs[i].trail[i].y * 2.0; hs[i].tint.g += 0.25; hs[i].any.x = i; m["a"].x += 1.0; string key = "a"; m[key].y = m[key].x; int c = bs[i].cell.y; s += bs[i].pos.x + hs[i].pos.z + hs[i].tint.g + m[key].y + c + hs[i].any.x; } return s; }
				array<Body> BS = [Body(), Body()]; array<shared_ptr<Body>> HS = [make_shared<Body>(), make_shared<Body>()]; map<string, vec3> MV = {"a": vec3(0.0, 0.0, 0.0)};
				for (int k = 0; k < 3; ++k) { note(`${bodies(BS, HS, MV)} ${BS[1].trail} ${HS[1].pos} ${MV}`); }
				vec3 shared = V[0]; V[0].x = 99.0; shared.y = -1.0; note(`${shared} ${V[0]}`); vec3 copy = b.pos; b.pos.x = 55.0; note(`${copy.x} ${b.pos.x}`);
				array<var> A = [vec3(1.0, 2.0, 3.0), ivec2(1, 2), color(0.0, 0.0, 0.0, 0.0), 5]; void anys(array<var>& a) { for (int i = 0; i < 4; ++i) { try { a[i].x += 1; } catch (e) { note(e.message); } try { note(a[i].y); } catch (e) { note(e.message); } try { a[i].z = 2.5; } catch (e) { note(e.message); } try { a[i].r = 1.0; } catch (e) { note(e.message); } } }
				for (int k = 0; k < 2; ++k) { anys(A); } note(A);
				void gone(array<vec3>& v) { vec3& p = v[1]; note(p.x); v.erase(1); for (int k = 0; k < 2; ++k) { try { note(p.x); } catch (e) { note(e.message); } try { p.x = 1.0; } catch (e) { note(e.message); } } }
				array<vec3> R = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; gone(R); note(R);
			)");
		});

		test("a_component_is_stored_in_the_vector_it_belongs_to", [this]() {
			agree(R"JAI(
				using math::vec2; using math::vec3; using math::vec4; using math::ivec2; using math::ivec3; using math::color;
				string tried(function f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class Spot { vec3 p = vec3(1.0, 2.0, 3.0); ivec2 cell = ivec2(4, 5); color tint = color(0.5, 0.25, 0.125, 1.0); array<vec3> trail = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; float f = 0.5; }
				class Room { Spot spot; map<int, Spot> spots = {1: Spot(), 2: Spot()}; map<string, Spot> named = {"a": Spot(), "b": Spot()}; map<int, shared_ptr<Spot>> held = {1: make_shared<Spot>()};
					void own(int k, float v) { spots[k].p.x = v; this.spots[k].p.y += v; named["a"].p.z -= v; held[1].p.x *= 1.5; spots[k].trail[k - 1].x += v; spots[k].f = v; spots[k].f += v; named["b"].cell.x += k; spots[k].tint.r = v; } }
				string told(const Spot& s) { return `${s.p} ${s.cell} ${s.tint} ${s.trail} ${s.f}`; }
				void entries(map<int, Spot>& m, map<string, Spot>& n, int k, const string& key, float v) {
					m[k].p.x = v; m[k].p.y += v; m[k].p.z -= v; m[k].p.x *= 2.0; m[k].p.x += 1; m[k].p.y = 3; m[k].cell.x = 7; m[k].cell.y += 2; m[k].tint.a *= v; m[k].f = v; m[k].f += 1; m[k].f = 4; m[k].trail[1].y += v;
					n[key].p.x = v; n[key].p.y += v; n["b"].cell.x -= 1; n["b"].p.z = v; n[key].f *= v; }
				{ map<int, Spot> m = {1: Spot(), 2: Spot()}; map<string, Spot> n = {"a": Spot(), "b": Spot()}; vec3 before = m[1].p; Spot copy = m[2]; color tint = m[1].tint;
					for (int k = 0; k < 6; ++k) { entries(m, n, 1 + (k & 1), k % 3 == 0 ? "b" : "a", k + 0.3); note(told(m[1]) + told(m[2]) + told(n["a"]) + told(n["b"])); }
					note(`${before} ${copy.p} ${tint} ${copy.cell}`); }
				{ Room r; for (int k = 0; k < 6; ++k) { r.own(1 + (k & 1), k + 0.7); note(told(r.spots[1]) + told(r.spots[2]) + told(r.named["a"]) + told(r.named["b"]) + told(r.held[1])); } }
				void missing(map<int, Spot>& m, array<vec3>& xs, int k, float v) { m[k].p.x = v; xs[k].x = v; }
				void missing_more(map<int, Spot>& m, array<vec3>& xs, int k, float v) { m[k].p.x += v; xs[k].x += v; }
				{ map<int, Spot> m = {1: Spot()}; array<vec3> xs = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; for (int k = 0; k < 8; ++k) { int at = k < 4 ? 1 : k == 4 ? 2 : k == 5 ? 7 : k == 6 ? -1 : 9223372036854775807; note(tried([&]() { missing(m, xs, at, k); }) + tried([&]() { missing_more(m, xs, at, k); }) + `${m.size()} ${xs}`); } }
				float kinds(array<vec2>& a, array<vec4>& b, array<color>& c, array<ivec2>& d, array<ivec3>& e, int i, float v, int n) {
					a[i].x = v; a[i].y += v; a[i].x *= n; a[i].y = n; b[i].w = v; b[i].z -= v; b[i].x += n; b[i].y /= n; c[i].r = v; c[i].a += v; c[i].b *= v; d[i].x = n; d[i].y += n; d[i].x *= 3; e[i].z = n; e[i].y -= n; e[i].x += 1; return a[i].x + b[i].w + c[i].a + d[i].y + e[i].z; }
				{ array<vec2> a = [vec2(1.0, 1.0), vec2(2.0, 2.0)]; array<vec4> b = [vec4(1.0, 1.0, 1.0, 1.0), vec4(2.0, 2.0, 2.0, 2.0)]; array<color> c = [color(0.1, 0.2, 0.3, 0.4), color(0.5, 0.6, 0.7, 0.8)]; array<ivec2> d = [ivec2(1, 2), ivec2(3, 4)]; array<ivec3> e = [ivec3(1, 2, 3), ivec3(4, 5, 6)];
					for (int k = 0; k < 6; ++k) { note(`${kinds(a, b, c, d, e, k & 1, k + 0.1, k + 2)} ${a} ${b} ${c} ${d} ${e}`); } }
				void ranges(array<ivec2>& d, Spot& s, map<int, Spot>& m, int i, int big) { note(tried([&]() { d[i].x = big; }) + tried([&]() { d[i].x += big; }) + tried([&]() { d[i].y *= big; }) + tried([&]() { s.cell.x = big; }) + tried([&]() { s.cell.x -= big; }) + tried([&]() { m[i].cell.y += big; }) + tried([&]() { d[i].x /= 0; }) + tried([&]() { d[i].y %= 0; })); }
				void ranges_plain(array<ivec2>& d, int i, int big) { d[i].x += big; }
				{ array<ivec2> d = [ivec2(1, 2), ivec2(2147483647, -2147483648)]; Spot s; map<int, Spot> m = {0: Spot(), 1: Spot()}; for (int k = 0; k < 4; ++k) { ranges(d, s, m, k & 1, k == 0 ? 1 : k == 1 ? 3 : 5000000000); note(`${d} ${s.cell} ${m[1].cell}`); note(tried([&]() { ranges_plain(d, k & 1, 2147483000); }) + `${d}`); } }
				void widths(array<vec3>& xs, vec3& v, Spot& s, float x) { xs[0].x = x; v.x = x; s.p.x = x; xs[0].y += x; v.y += x; s.p.y += x; xs[0].z *= x; v.z *= x; s.p.z *= x; }
				{ array<vec3> xs = [vec3(1.0, 1.0, 1.0)]; vec3 v = vec3(1.0, 1.0, 1.0); Spot s; for (float x : [0.1, 1e300, -1e300, 1e-60, 16777217.0, 3.4028236e38]) { widths(xs, v, s, x); note(`${xs} ${v} ${s.p}`); } }
				void vars(array<vec3>& xs, vec3& v, Spot& s, var x) { xs[0].x = x; v.y = x; s.p.z = x; xs[0].x += x; v.y -= x; s.p.z *= x; }
				{ array<vec3> xs = [vec3(1.0, 1.0, 1.0)]; vec3 v = vec3(1.0, 1.0, 1.0); Spot s; for (var x : [0.5, 2, true, 'c', "t", 3.5]) { note(tried([&]() { vars(xs, v, s, x); }) + `${xs} ${v} ${s.p}`); } }
				float grows(array<vec3>& xs, float v) { xs.push(vec3(v, v, v)); return v; }
				float shrinks(array<vec3>& xs, float v) { xs.pop(); return v; }
				void moved(array<vec3>& xs, int i) { xs[i].x = grows(xs, 5.0); xs[i].y += grows(xs, 6.0); xs[i].z *= shrinks(xs, 2.0); }
				{ array<vec3> xs = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; for (int k = 0; k < 4; ++k) { moved(xs, 1); note(`${xs}`); } note(tried([&]() { xs[4].x += shrinks(xs, 1.0) + shrinks(xs, 1.0); }) + `${xs}`); }
				{ array<vec3> xs = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; array<vec3> kept = xs; vec3& e = xs[1]; Spot s; vec3 own = s.p; Spot twin = s; for (int k = 0; k < 3; ++k) { xs[1].x += 1.0; e.y -= 0.5; s.p.x += 1.0; own.y += 2.0; twin.p.z = k; note(`${xs} ${kept} ${e} ${s.p} ${own} ${twin.p}`); } }
				array<vec3> OUT = [vec3(0.0, 0.0, 0.0), vec3(1.0, 0.0, 0.0), vec3(2.0, 0.0, 0.0), vec3(3.0, 0.0, 0.0), vec3(4.0, 0.0, 0.0), vec3(5.0, 0.0, 0.0)]; array<Spot> SPOTS = [Spot(), Spot(), Spot(), Spot(), Spot(), Spot()]; map<int, Spot> SHARED = {0: Spot(), 1: Spot()};
				parallel_for (Spot& s, vec3& o : SPOTS, OUT) { map<int, Spot> mine = {0: Spot(), 1: Spot()}; array<vec3> xs = [vec3(1.0, 1.0, 1.0), vec3(2.0, 2.0, 2.0)]; vec3 v = SHARED[1].p; vec3 w = o; Spot twin = s; float at = o.x;
					for (int k = 0; k < 40; ++k) { mine[k & 1].p.x += at; mine[k & 1].cell.x += k; mine[1].f += 0.5; xs[k & 1].y += k; v.x += 1.0; o.x += xs[k & 1].y; o.y = mine[k & 1].p.x; s.cell.x += k; s.p.z -= k; s.trail[1].x = k; s.trail[k & 1].z *= 0.5; w.z = k; twin.p.x -= 1.0; twin.trail[0].x += SHARED[k & 1].p.y; }
					o.z = v.x + mine[1].f + mine[0].cell.x + w.z + twin.p.x + twin.trail[0].x; }
				note(`${OUT} ${SHARED[0].p} ${SHARED[1].p}`); for (auto& s : SPOTS) { note(told(s)); }
			)JAI");
		});

		test("a_store_goes_through_the_element_a_computed_index_names", [this]() {
			agree(R"JAI(
				using math::vec3; using math::ivec2; using math::color;
				int LOG = 0;
				class H { vec3 p = vec3(1.0, 2.0, 3.0); }
				class B { float f = 1.0; vec3 p = vec3(1.0, 2.0, 3.0); H h; color c = color(0.1, 0.2, 0.3, 1.0); ivec2 v = ivec2(1, 2); array<float> a = [1.0, 2.0]; string s = "abc"; map<string, int> mm = {"k": 1}; ~B() { ++LOG; } }
				class S : B { vec3 extra = vec3(7.0, 7.0, 7.0); }
				class G { private: vec3 raw = vec3(1.0, 1.0, 1.0); public: vec3 _get_p() { ++LOG; return raw; } void _set_p(vec3 v) { LOG += 100; raw = v; } }
				class C { const vec3 p = vec3(1.0, 2.0, 3.0); }
				class R { private: vec3 p = vec3(1.0, 2.0, 3.0); public: vec3 see() { return p; } void put(array<R>& rs, int i, float d) { rs[i & 1].p.x = d; } }
				void show(string t, var x) { note(t + " " + format("{}", x)); }
				string attempt(function f) { try { f(); return "ran"; } catch (e) { return `[${e.message}]`; } }
				void run(array<B>& bs, array<shared_ptr<B>>& hs, map<int, B>& m, int n) {
					for (int i = 0; i < n; ++i) {
						float d = i * 0.5 + 0.25;
						bs[i & 1].p.x = d; bs[i & 1].p.y += d; bs[i & 1].p.z *= 1.5; bs[i & 1].p.x -= 0.25; bs[i & 1].p.y /= 2.0;
						bs[i & 1].h.p.x = d; bs[i & 1].h.p.y += 1; bs[i & 1].c.r = d; bs[i & 1].c.a += 0.5; bs[i & 1].v.x = i; bs[i & 1].v.y += 3;
						hs[i & 1].p.x = d; hs[i & 1].h.p.z += d; hs[(i + 1) & 1].v.x -= 2; m[i & 1].p.x = d; m[i & 1].h.p.y *= d; m[(i + 1) & 1].p.z += i;
						bs[i & 1].a[1] = d; bs[i & 1].a[i & 1] += d; hs[i & 1].a[0] = d; bs[i & 1].mm["k"] += i; bs[i & 1].s[1] = 'x';
					}
				}
				array<B> bs = [B(), B()]; array<shared_ptr<B>> hs = [make_shared<B>(), make_shared<S>()]; map<int, B> m = {0: B(), 1: B()};
				run(bs, hs, m, 24);
				for (int i = 0; i < 2; ++i) { show("bs", bs[i].p); show("h", bs[i].h.p); show("c", bs[i].c); show("v", bs[i].v); show("hs", hs[i].p); show("hh", hs[i].h.p); show("m", m[i].p); show("mh", m[i].h.p); note(`${bs[i].a} ${hs[i].a} ${bs[i].mm} ${bs[i].s} ${hs[i].v}`); }
				B kept = bs[1]; vec3 own = bs[1].p; for (int i = 0; i < 6; ++i) { bs[(i + 1) & 1].p.x = 90.0 + i; } show("kept", kept.p); show("own", own); show("bs1", bs[1].p);
				array<G> gs = [G(), G()]; for (int i = 0; i < 8; ++i) { show("g", attempt([&gs, i]() { gs[i & 1].p.x = i; })); } show("gs", gs[1].p); show("log", LOG);
				array<var> cs = [C(), B()]; for (int i = 0; i < 8; ++i) { show("c", attempt([&cs, i]() { cs[i & 1].p.x = i; })); } show("cs", cs[1].p);
				array<R> rs = [R(), R()]; for (int i = 0; i < 6; ++i) { rs[0].put(rs, i, i); } show("rs", rs[1].see());
				array<var> rv = [R(), B()]; for (int i = 0; i < 6; ++i) { show("r", attempt([&rv, i]() { rv[i & 1].p.x = i; })); }
				array<shared_ptr<B>> ns = [make_shared<B>(), nullptr]; for (int i = 0; i < 6; ++i) { show("n", attempt([&ns, i]() { ns[i & 1].p.x = i; })); }
				for (int i = 0; i < 6; ++i) { show("end", attempt([&bs, i]() { bs[(i & 1) * 5].p.x = i; })); show("neg", attempt([&bs, i]() { bs[(i & 1) - 1].p.x += i; })); }
				for (int i = 0; i < 6; ++i) { show("nar", attempt([&bs, i]() { bs[i & 1].v.x = (i & 1) * 3000000000; })); }
				array<var> mix = [B(), S(), H(), 5, B()]; for (int i = 0; i < 15; ++i) { show("mix", attempt([&mix, i]() { mix[i % 5].p.x += 1.0; })); } show("mix", mix[2].p);
				mix.pop(); for (int i = 0; i < 6; ++i) { show("past", attempt([&mix, i]() { mix[(i & 1) * 4].p.x = 2.0; })); }
				array<B> gr = [B()]; float grow() { gr.push(B()); return gr.size() * 1.0; } for (int i = 0; i < 6; ++i) { gr[i & 3].p.x = grow(); } for (B& b : gr) { show("gr", b.p.x); }
				float byv(vec3 v) { return v.x; } float use(array<B>& b, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += byv(b[i & 1].p); b[i & 1].p.x += 1.0; } return s; }
				show("use", use(bs, 12)); show("use", use(bs, 12));
			)JAI");
		});

		test("a_store_ends_at_an_element_of_an_array_of_numbers", [this]() {
			agree(R"JAI(
				class Row { array<float> a = [1.0, 2.0, 3.0]; array<int> n = [1, 2, 3]; array<var> v = [1, 2.5, "t"]; array<string> s = ["p", "q", "r"]; array<bool> b = [true, false, true]; }
				string attempt(function<void()> run) { try { run(); return "ok"; } catch (e) { return `${e}`; } }
				void see(string name, Row& r) { note(`${name} ${r.a} ${r.n} ${r.v} ${r.s} ${r.b}`); }
				array<Row> rows = [Row(), Row()]; array<shared_ptr<Row>> hs = [make_shared<Row>(), make_shared<Row>()]; array<var> any = [make_shared<Row>(), Row()]; map<int, Row> m = {0: Row(), 1: Row()};
				void put(int i, int j, float f, int n) {
					rows[i].a[j] = f; hs[i].a[j] = f; any[i].a[j] = f; m[i].a[j] = f; rows[i].a[1] += f; hs[i].a[1] -= f; any[i].a[1] *= f; m[i].a[1] += n;
					rows[i].n[j] = n; hs[i].n[j] = n; any[i].n[j] = n; m[i].n[j] = n; rows[i].n[1] += n; hs[i].n[1] -= n; any[i].n[1] *= n; m[i].n[1] += n;
					rows[i].a[j] = n; hs[i].a[j] = n; rows[i].v[j] = n; hs[i].v[j] = f; rows[i].s[j] = `${n}`; hs[i].s[j] += "x"; rows[i].b[j] = n > 3; hs[i].b[j] = n > 3;
				}
				for (int k = 0; k < 9; ++k) { put(k & 1, k % 3, k * 0.5, k); }
				for (int i = 0; i < 2; ++i) { see("rows", rows[i]); see("hs", hs[i]); see("any", any[i]); see("m", m[i]); }
				for (int k = 0; k < 8; ++k) {
					note(attempt([k]() { rows[k & 1].a[(k & 1) * 3] = 7.0; }) + attempt([k]() { hs[k & 1].a[(k & 1) * 3] += 7.0; }) + attempt([k]() { hs[k & 1].n[(k & 1) - 1] = 7; }) + attempt([k]() { any[k & 1].n[(k & 1) * -1] += 7; }));
					note(attempt([k]() { hs[k & 1].n[0] = (k & 1) * 9000000000000000000; }) + attempt([k]() { hs[k & 1].n[0] += 9000000000000000000; }));
				}
				array<float> kept = rows[0].a; array<float>& named = rows[1].a; for (int k = 0; k < 6; ++k) { rows[k & 1].a[0] = k * 10.0; } note(`${kept} ${named} ${rows[0].a}`);
				array<int> each = hs[0].n; for (int k = 0; k < 6; ++k) { hs[k & 1].n[2] *= 2; } note(`${each} ${hs[0].n} ${hs[1].n}`);
			)JAI");
		});

		test("fields_of_classes_handles_properties_and_operators_along_a_path", [this]() {
			agree(R"(
				array<string> log = []; string flush() { string s = ""; for (auto& x : log) { s += x + " "; } log.clear(); return s; }
				class Cell { int cost = 1; float w = 0.5; string name = "c"; bool on = false; Cell() {} Cell(int c) { cost = c; } ~Cell() { log.push(`~${cost}`); } }
				class Deep : Cell { int extra = 9; Deep(int c) : Cell(c) {} }
				class Grid { array<array<Cell>> rows = []; array<shared_ptr<Cell>> hs = []; map<string, Cell> named = {}; map<int, array<int>> table = {1: [1, 2, 3], 2: [4, 5, 6]}; int w = 3; private: int hid = 5; public: Cell one = Cell(50);
					int sum() { int s = 0; for (int y = 0; y < rows.size(); ++y) { for (int x = 0; x < w; ++x) { rows[y][x].cost += y; this.rows[y][x].w *= 2.0; s += rows[y][x].cost + (rows[y][x].on ? 100 : 0); rows[y][x].on = x == 1; rows[y][x].name = `${y}${x}`; } } return s + this.one.cost + hid; }
					int tables(int k) { table[k][1] += 10; table[k][0] = k; int s = 0; for (int i = 0; i < 3; ++i) { s += table[k][i]; } return s; } }
				class Prop { int raw = 1; int _get_v() { log.push("get"); return raw * 10; } void _set_v(int n) { log.push("set"); raw = n; } }
				class Holds { Prop p = Prop(); array<Prop> ps = [Prop(), Prop()]; }
				class Idx { array<int> d = [1, 2, 3]; int operator[](int i) { log.push(`at${i}`); return d[i] * 100; } }
				class Wrap { Idx i = Idx(); array<Idx> many = [Idx(), Idx()]; }
				Grid g; for (int y = 0; y < 2; ++y) { array<Cell> r = []; for (int x = 0; x < 3; ++x) { r.push(Cell(x)); } g.rows.push(r); } flush();
				for (int k = 0; k < 3; ++k) { note(`${g.sum()} ${g.rows[1][2].cost} ${g.rows[1][2].name} ${g.rows[0][1].w} ${g.tables(1)} ${g.tables(2)}`); } note("a " + flush());
				g.hs = [make_shared<Cell>(1), make_shared<Deep>(2), null, make_shared<Cell>(4)];
				string handles(Grid& q) { string s = ""; for (int r = 0; r < 2; ++r) { for (int i = 0; i < 4; ++i) { try { s += `${q.hs[i].cost} `; q.hs[i].cost += 5; q.hs[i].name += "+"; s += q.hs[i].name; } catch (e) { s += `[${e.message}]`; } } } return s; }
				note(handles(g)); note("b " + flush());
				void replace(Grid& q) { int y = 1; int x = 2; q.rows[y][x] = Cell(77); note("c " + flush()); q.rows[y][x] = Deep(78); note("d " + flush()); q.hs[y] = make_shared<Cell>(79); note("e " + flush()); q.hs[x] = q.hs[y]; q.hs[y] = null; note(`f ${q.hs[x].cost} ${q.rows[y][x].cost} ` + flush()); Cell c = q.rows[y][x]; c.cost = 1; note(`${q.rows[y][x].cost} ` + flush()); }
				for (int k = 0; k < 2; ++k) { replace(g); } note("g " + flush());
				class Other { float pad = 0.0; int cost = 1000; } int kinds(array<var>& a) { int s = 0; for (int r = 0; r < 3; ++r) { for (int i = 0; i < 3; ++i) { s += a[i].cost; a[i].cost += 1; } } return s; }
				array<var> K = [Cell(1), Other(), make_shared<Deep>(3)]; note(kinds(K)); note("h " + flush());
				Holds h; void props(Holds& q) { for (int i = 0; i < 2; ++i) { q.ps[i].v = i + 5; q.p.v += 1; note(`${q.ps[i].v} ${q.p.v} ${q.ps[i].raw}`); q.ps[i].v++; } } props(h); note("i " + flush());
				Wrap w; void subs(Wrap& q) { int two = 2; int seven = 7; for (int i = 0; i < 2; ++i) { note(`${q.i[i]} ${q.many[i][two]} ${q.many[1].d[i]}`); try { note(q.many[i][seven]); } catch (e) { note(e.message); } } } subs(w); note("j " + flush());
				g.named["k"] = Cell(3); string names(Grid& q) { string s = ""; string k = "k"; string miss = "nope"; for (int i = 0; i < 3; ++i) { q.named[k].cost += 2; q.named[k].name = "n"; s += `${q.named[k].cost}${q.named[k].name} `; try { s += q.named[miss].name; } catch (e) { s += e.message; } } return s; }
				note(names(g)); note(g.named.size()); note("k " + flush());
				namespace N { array<array<int>> t = [[1, 2], [3, 4]]; int f(int a) { t[a][1] += 1; return t[a][1] + N::t[a][0]; } } class S { static array<Cell> all = [Cell(1), Cell(2)]; static int f(int a) { S::all[a].cost += 1; return S::all[a].cost; } }
				for (int k = 0; k < 3; ++k) { note(`${N::f(1)} ${S::f(1)}`); } note("l " + flush());
			)");
		});

		test("a_map_or_a_text_along_a_path", [this]() {
			agree(R"(
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class P { int hp = 5; array<int> bag = [1, 2]; map<string, int> n = {"x": 1}; }
				string run(map<string, map<string, int>>& m, map<int, array<float>>& f, map<string, P>& ps, map<string, string>& t) {
					string s = ""; string x = "x"; string y = "y"; string no = "no"; int one = 1; int zero = 0; int nine = 9;
					for (int i = 0; i < 3; ++i) {
						m[x][y] += 2; m[x][no] = i; s += `${m[x][y]} ${m[x][no]} `; try { s += `${m[no][x]}`; } catch (e) { s += `[${e.message}]`; } try { s += `${m[y][no]}`; } catch (e) { s += `[${e.message}]`; }
						f[one][zero] += 0.5; f[one][one] = i; s += `${f[one][zero]} ${f[one][one]} `; try { s += `${f[nine][zero]}`; } catch (e) { s += `[${e.message}]`; } try { s += `${f[one][nine]}`; } catch (e) { s += `[${e.message}]`; } try { f[one][nine] = 1.0; } catch (e) { s += `[${e.message}]`; }
						ps[x].hp -= 1; ps[x].bag[one] += 4; ps[x].n[x] *= 3; ps[x].n[no] = i; s += `${ps[x].hp} ${ps[x].bag[one]} ${ps[x].n[x]} ${ps[x].n.size()} `;
						t[x] += "z"; s += `${t[x][zero]}${t[x][one]} `; try { s += `${t[x][nine]}`; } catch (e) { s += `[${e.message}]`; }
					}
					return s;
				}
				map<string, map<string, int>> M = {"x": {"y": 1}, "y": {}}; map<int, array<float>> F = {1: [1.0, 2.0]}; map<string, P> PS = {"x": P()}; map<string, string> T = {"x": "ab"};
				for (int k = 0; k < 2; ++k) { note(run(M, F, PS, T)); } note(`${M} ${F} ${T}`);
				enum Kind { a, b } map<Kind, array<int>> EM = {Kind::b: [1]}; string enums(map<Kind, array<int>>& e) { string s = ""; Kind kb = Kind::b; Kind ka = Kind::a; int z = 0; for (int i = 0; i < 2; ++i) { e[kb][z] += 1; s += `${e[kb][z]} `; try { s += `${e[ka][z]}`; } catch (x) { s += `[${x.message}]`; } } return s; } note(enums(EM)); note(EM);
				array<string> words = ["abc", "de"]; string letters(array<string>& w) { string s = ""; int z = 0; int two = 2; for (int i = 0; i < 2; ++i) { s += w[i][z]; if (w[i][z] == 'a') { s += "A"; } try { s += w[i][two]; } catch (e) { s += `[${e.message}]`; } w[i][z] = 'Q'; try { w[i][two] = '!'; } catch (e) { s += `[${e.message}]`; } } return s; } note(letters(words)); note(words);
				array<array<int8>> bb = [[1, 2], [3, 4]]; array<array<uint8>> ub = [[1, 2], [3, 4]]; void small(array<array<int8>>& b, array<array<uint8>>& u) { int o = 1; for (int k = 0; k < 2; ++k) { b[o][o] = 100; u[o][o] = 200; u[o][o] += 5; try { int w = 200; b[o][o] = w; } catch (e) { note(e.message); } try { b[o][o] += 100; } catch (e) { note(e.message); } try { int w = -1; u[o][o] = w; } catch (e) { note(e.message); } note(`${b[o][o]} ${u[o][o]}`); } } small(bb, ub);
			)");
		});

		test("a_later_index_runs_after_the_steps_before_it", [this]() {
			agree(R"(
				array<string> log = []; string flush() { string s = ""; for (auto& x : log) { s += x + " "; } log.clear(); return s; }
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				array<array<int>> G = [[1, 2, 3], [4, 5, 6]]; int drop(int k) { log.push("drop"); G.erase(0); return k; } int shrink() { G[0].clear(); return 0; } int say(int k) { log.push(`say${k}`); return k; } int boom() { log.push("boom"); throw "boom"; return 0; }
				int zero = 0; int one = 1; int nine = 9;
				note(tried([]() { note(G[zero][drop(1)]); }) + `${G} ` + flush()); G = [[1, 2, 3], [4, 5, 6]]; note(tried([]() { G[zero][drop(1)] = 8; }) + `${G} ` + flush()); G = [[1, 2, 3], [4, 5, 6]]; note(tried([]() { G[zero][drop(1)] += 8; }) + `${G} ` + flush());
				G = [[1, 2, 3], [4, 5, 6]]; note(tried([]() { G[one][shrink()] = 7; }) + tried([]() { note(G[zero][shrink()]); }) + `${G}`);
				G = [[1, 2, 3], [4, 5, 6]]; for (int k = 0; k < 2; ++k) { note(tried([]() { G[nine][one] = say(3); }) + flush() + tried([]() { G[one][nine] += say(4); }) + flush() + tried([]() { note(say(1) + G[nine][one] + say(2)); }) + flush() + tried([]() { note(G[one][nine] + say(5)); }) + flush()); }
				int post(array<array<int>>& g) { int s = 0; int y = 0; for (int k = 0; k < 2; ++k) { s = s * 10 + g[y][y++]; s = s * 10 + g[y--][y]; int before = g[y][k]++; s = s * 10 + before + g[y][k]; s = s * 10 + (g[y][k] = 3) + (g[y][k] += 2); } return s; } note(post(G)); note(G);
				int sum(array<array<int>>& g) { int s = 0; for (int y = 0; y < 2; ++y) { for (int x = 0; x < 2; ++x) { s += g[y][x + 1] * g[1 - y][x] - g[y][(x * 2) % 3]; g[y][x + 1] += g[y][x]; g[1 - y][x] = s; } } return s; } for (int k = 0; k < 2; ++k) { note(`${sum(G)} ${G}`); }
				int big = 9223372036854775807; note(tried([]() { note(G[nine][big + 1]); }) + tried([]() { note(G[one][big + 1]); }) + tried([]() { G[nine][big + 1] = 1; }));
				class Src { array<array<int>> g = [[1, 2], [3, 4]]; } coroutine int walk(shared_ptr<Src> s) { for (int y = 0; y < 2; ++y) { for (int x = 0; x < 2; ++x) { yield s.g[y][x]; s.g[y][x] += 10; } } }
				auto src = make_shared<Src>(); auto co = walk(src); string cs = ""; for (int v : co) { cs += `${v} `; } note(cs + `${src.g}`);
			)");
		});

		test("a_path_from_every_kind_of_root", [this]() {
			agree(R"(
				using math::vec3;
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class Cell { int cost = 1; vec3 at = vec3(1.0, 2.0, 3.0); array<int> bag = [1, 2, 3]; }
				namespace N { array<Cell> all = [Cell(), Cell()]; array<array<int>> t = [[1, 2], [3, 4]]; int run(int a) { t[a][1] += 1; all[a].cost += 2; all[a].at.x += 0.5; return t[a][1] + N::all[a].cost + N::all[a].bag[a]; } }
				class S { static array<Cell> all = [Cell(), Cell()]; static array<array<int>> t = [[1, 2], [3, 4]]; array<Cell> own = [Cell(), Cell()]; array<array<int>> o = [[5, 6], [7, 8]];
					static int shared(int a) { S::all[a].cost += 3; S::t[a][0] += 1; S::all[a].at.y = a; return S::all[a].cost + S::t[a][0] + S::all[a].bag[a] + S::t[a][a]; }
					int mine(int a) { own[a].cost += 1; this.own[a].bag[a] += 1; o[a][a] -= 1; own[a].at.z *= 2.0; return own[a].cost + this.own[a].bag[a] + o[a][a] + S::all[a].cost; } }
				array<Cell> G = [Cell(), Cell()]; array<array<int>> T = [[1, 2], [3, 4]]; int program(int a) { G[a].cost += 1; T[a][1] *= 2; G[a].at.x -= 1.0; return G[a].cost + T[a][1] + G[a].bag[a]; }
				int parameter(array<Cell>& g, array<array<int>>& t, const array<Cell>& c, int a) { g[a].cost += 1; t[a][0] += 1; return g[a].cost + t[a][0] + c[a].bag[a] + c[a].cost; }
				int by_value(array<Cell> g, array<array<int>> t, int a) { g[a].cost += 1; t[a][0] += 100; return g[a].cost + t[a][0]; }
				array<Cell> cells() { return G; } array<array<int>>& rows() { return T; } Cell one() { return Cell(); }
				int results(int a) { rows()[a][1] += 1; return cells()[a].cost + cells()[a].bag[a] + rows()[a][1] + one().bag[a]; }
				int captured(int a) { array<Cell> l = [Cell(), Cell()]; array<array<int>> k = [[1, 2], [3, 4]]; auto f = [&](int i) { l[i].cost += 1; k[i][0] += 1; return l[i].cost + k[i][0] + l[i].bag[i]; }; auto h = [l, k](int i) { return l[i].cost + k[i][1]; }; int s = 0; for (int r = 0; r < 3; ++r) { s = s * 10 + f(a); } return s * 100 + h(a) + l[a].cost + k[a][0]; }
				int handles(shared_ptr<S> p, var v, map<string, S>& m, int a) { string k = "k"; p.own[a].cost += 1; v.own[a].bag[a] += 1; m[k].own[a].cost += 1; m[k].o[a][a] += 1; return p.own[a].cost + v.own[a].bag[a] + m[k].own[a].cost + m[k].o[a][a]; }
				S s; auto p = make_shared<S>(); map<string, S> M = {"k": S()};
				for (int r = 0; r < 4; ++r) { for (int a = 0; a < 2; ++a) { note(`${N::run(a)} ${S::shared(a)} ${s.mine(a)} ${program(a)} ${parameter(G, T, G, a)} ${by_value(G, T, a)} ${results(a)} ${captured(a)} ${handles(p, p, M, a)}`); } }
				int out_of(int a) { string r = ""; r += tried([&]() { note(S::all[a].cost); }); r += tried([&]() { S::t[a][a] = 1; }); r += tried([&]() { note(N::all[a].cost); }); r += tried([&]() { note(G[a].bag[a]); }); r += tried([&]() { note(cells()[a].cost); }); note(r); return a; }
				int direct(int a, int k) { string r = ""; int z = 0; try { note(S::t[a][k]); } catch (e) { r += e.message; } try { note(S::t[z][a]); } catch (e) { r += e.message; } try { note(N::t[a][k]); } catch (e) { r += e.message; } try { T[a][k] += 1; } catch (e) { r += e.message; } note(r); return a; }
				for (int r = 0; r < 2; ++r) { out_of(5); direct(6, 0); }
				note(`${S::all[1].at} ${N::all[1].at} ${G[1].at} ${s.own[1].at} ${T} ${S::t} ${N::t}`);
			)");
		});

		test("a_getter_along_a_path_runs_once_and_in_its_place", [this]() {
			agree(R"(
				array<string> log = []; string flush() { string s = ""; for (auto& x : log) { s += x + " "; } log.clear(); return s; }
				class P { int raw = 1; array<int> d = [1, 2, 3]; array<P> kids = []; int _get_v() { log.push("v"); return raw * 10; } array<int> _get_list() { log.push("list"); return d; } P _get_me() { log.push("me"); return this; } int operator[](int i) { log.push(`at${i}`); return d[i] * 100; } }
				class Box { P p = P(); array<P> ps = [P(), P()]; array<array<P>> grid = [[P(), P()], [P(), P()]]; map<string, P> named = {"k": P()}; }
				string run(Box& b, array<P>& ps, int n) {
					string s = ""; string k = "k"; int one = 1;
					for (int i = 0; i < n; ++i) { int j = i % 2; ps[j].raw = i; b.grid[j][one].raw = i + 1;
						s += `${ps[j].v} ${b.ps[j].v} ${b.grid[j][one].v} ${b.p.v} ${b.named[k].v} ${ps[j].list[one]} ${b.ps[j].me.raw} ${b.ps[j].me.d[j]} ${b.grid[j][one].me.me.v} ${ps[j][one]} ${b.grid[one][j][one]}|` + flush() + "\n"; }
					return s;
				}
				Box b; array<P> R = [P(), P()]; note(run(b, R, 5));
				int empty(array<P>& ps, int i) { return ps[i].v; } array<P> Q = [P()]; for (int i = 0; i < 4; ++i) { try { note(empty(Q, i % 2)); } catch (e) { note(e.message); } } note(flush());
				class C { int v = 7; } var mixed(array<var>& a, int i) { return a[i].v; } array<var> A = [C(), P(), C(), make_shared<P>()]; for (int r = 0; r < 3; ++r) { for (int i = 0; i < 4; ++i) { note(`${mixed(A, i)} ` + flush()); } }
				array<var> H = [null, P(), 5]; for (int r = 0; r < 2; ++r) { for (int i = 0; i < 3; ++i) { try { note(mixed(H, i)); } catch (e) { note(e.message); } } } note(flush());
				var leaf(array<P>& ps, int i) { return ps[i].v; } var deep(Box& b, int i) { return b.ps[i].me.raw; } for (int i = 0; i < 40; ++i) { leaf(R, i % 2); deep(b, i % 2); } flush();
				string outer(array<P>& ps, Box& b, int n) { string s = ""; for (int i = 0; i < n; ++i) { var x = leaf(ps, i % 2); var y = deep(b, i % 2); s += `${x} ${y} `; } return s; } for (int r = 0; r < 3; ++r) { note(outer(R, b, 4) + flush()); }
			)");
		});

		// the subscript and the member behind it are two instructions in an argument: where the member's reader is an accessor, a host's property or no field at all, the next element's is its own
		test("a_member_behind_a_subscript_is_read_from_its_own_element", [this]() {
			agree(R"(
				using math::vec2; class P { int x = 0; int y = 0; string log = ""; P(int a) { x = a; y = a + 1; } }
				class G : P { G(int a) : P(a) {} int _get_x() { log += "g"; y += 1; return 1000 + y; } } class S : P { S(int a) : P(a) {} void _set_x(int v) { log += "s"; y = v * 2; } }
				class B : P { B(int a) : P(a) {} int _get_x() { log += "g"; return y; } void _set_x(int v) { log += "s"; y = v; } }
				class N { int y = 2; } class M { int x() { return 5; } } class H { private: int x = 9; } class T { string x = "t"; } class I { int x = 1; int operator[](int j) { return 100 + j; } }
				int g(int v) { return v + 1; } int g2(int a, int b) { return a * 10 + b; } string show(var v) { return `${v}`; }
				string arr(array<P>& a) { int s = 0; for (int i = 0; i < 3; ++i) { s += g(a[i].x) * g2(a[i].x, a[i].y); s += -a[i].x; a[i].x = g(a[i].x); a[i].x += 3; a[i].x++; } return `${s} ${a[1].y} ${a[1].log}`; }
				string map_of(map<int, P>& a) { int s = 0; for (int i = 0; i < 3; ++i) { s += g(a[i].x) * g2(a[i].x, a[i].y); s += -a[i].x; a[i].x = g(a[i].x); a[i].x += 3; a[i].x++; } return `${s} ${a[1].y} ${a[1].log}`; }
				string vars(array<var>& a) { int s = 0; for (int i = 0; i < 3; ++i) { s += g(a[i].x) * g2(a[i].x, a[i].y); s += -a[i].x; a[i].x = g(a[i].x); a[i].x += 3; a[i].x++; } return `${s} ${a[1].y} ${a[1].log}`; }
				string handles(array<shared_ptr<P>>& a) { int s = 0; for (int i = 0; i < 3; ++i) { s += g(a[i].x) * g2(a[i].x, a[i].y); s += -a[i].x; a[i].x = g(a[i].x); a[i].x += 3; a[i].x++; } return `${s} ${a[1].y} ${a[1].log}`; }
				void each(P p, shared_ptr<P> q) {
					array<P> a = [P(1), P(2), P(3)]; a[1] = p; map<int, P> m = {0: P(1), 1: P(2), 2: P(3)}; m[1] = p; array<var> v = [P(1), 0, P(3)]; v[1] = p; array<shared_ptr<P>> h = [make_shared<P>(1), q, make_shared<P>(3)];
					for (int k = 0; k < 5; ++k) { note(`${arr(a)} | ${map_of(m)} | ${vars(v)} | ${handles(h)}`); }
				}
				each(P(7), make_shared<P>(7)); each(G(7), make_shared<G>(7)); each(S(7), make_shared<S>(7)); each(B(7), make_shared<B>(7));
				class R { array<P> xs = []; map<string, P> ms = {}; int asked = 0; R(P p) { xs = [P(1), P(2), P(3)]; xs[1] = p; ms = {"a": P(1), "b": P(2)}; ms["b"] = p; } } class RG : R { RG(P p) : R(p) {} array<P>& _get_xs() { asked += 1; return xs; } }
				string deep(R& r) { int s = 0; for (int i = 0; i < 3; ++i) { string k = i == 1 ? "b" : "a"; s += g(r.xs[i].x) * g(r.ms[k].x); r.xs[i].x += 1; r.ms[k].x = i; } return `${s} ${r.asked} ${r.xs[1].log}`; }
				for (int k = 0; k < 5; ++k) { R plain = R(G(4)); RG got = RG(B(4)); for (int j = 0; j < 4; ++j) { note(`${deep(plain)} | ${deep(got)}`); } }
				string any(array<var>& a) { string s = ""; for (int i = 0; i < a.size(); ++i) { try { s += show(a[i].x) + " "; } catch (e) { s += `<${e.message}> `; } } return s; }
				string at(array<var>& a) { string s = ""; for (int i = 0; i < a.size(); ++i) { try { s += show(a[i][1]) + " "; } catch (e) { s += `<${e.message}> `; } } return s; }
				array<var> mixed = [P(1), Host(), Host(), P(2), N(), N(), M(), M(), P(3), H(), H(), T(), T(), 5, 5, null, "text", vec2(1.5, 2.5), {"x": 4}, [1, 2], G(3), G(4), P(4), I(), I(), P(5)];
				for (int k = 0; k < 5; ++k) { note(any(mixed)); note(at(mixed)); note(any([P(1), Host(), P(2), Host()])); note(any([P(1), G(1), P(2), G(1)])); note(at([[1, 2], I(), [3, 4], I()])); } note(mixed[1].reads);
			)", [](jai::engine& a_engine) {
				dynamic_binder<register_paths_host>(a_engine, "Host").constructor<>().property("x", [](register_paths_host& h) { ++h.reads; return h.raw * 50; }, [](register_paths_host& h, int v) { h.raw = v; })
					.property("reads", &register_paths_host::reads).build();
			});
		});

		test("a_computed_index_ahead_of_what_is_no_number", [this]() {
			agree(R"(
				string tried(var f) { try { f(); return "ok"; } catch (e) { return `[${e.message}]`; } }
				class Point { float high = 1.0; int n = 0; string name = "p"; Point(int k) { n = k; high = k * 0.5; name = `p${k}`; } }
				class Row { array<Point> points = []; map<string, array<int>> named = {}; shared_ptr<Point> top; int asked = 0; Row(int k) { for (int i = 0; i < 4; ++i) { points.push(Point(k * 10 + i)); } named = {"a": [k, k + 1], "b": [k + 2]}; top = make_shared<Point>(k); } }
				class Got : Row { Got(int k) : Row(k) {} array<Point>& _get_points() { ++asked; return points; } }
				class Land { array<Row> rows = []; array<array<array<int>>> cube = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]]; Land() { for (int k = 0; k < 4; ++k) { rows.push(Row(k)); } }
					Point& at(int i, int j) { return rows[j & 3].points[i & 3]; } int deep(int i) { return cube[i & 1][(i >> 1) & 1][(i >> 2) & 1]; } }
				string walked(Land& land, int from) {
					string s = "";
					for (int i = from; i < from + 6; ++i) {
						const Point& p = land.rows[(i + 1) & 3].points[i & 3]; s += `${p.n} ${land.rows[i & 3].points[(i + 2) & 3].name} ${land.rows[i & 3].top.n} ${land.rows[i & 3].named["a"][i & 1]} ${land.at(i, i + 1).n} ${land.deep(i)} `;
						land.rows[i & 3].points[(i + 1) & 3].high += 1.0; for (Point& each : land.rows[i & 3].points) { s += `${each.high},`; } s += `${land.rows[i & 3].points.size()} | `;
					}
					return s;
				}
				Land LAND; for (int k = 0; k < 3; ++k) { note(walked(LAND, k)); }
				array<string> log = []; string flush() { string s = ""; for (auto& x : log) { s += x + " "; } log.clear(); return s; }
				int say(int k) { log.push(`say${k}`); return k; }
				int grow(array<Row>& rows, int k) { for (int i = 0; i < 9; ++i) { rows.push(Row(50 + i)); } log.push("grow"); return k; }
				int drop(array<Row>& rows, int k) { rows.erase(0); log.push("drop"); return k; }
				string ordered(int from) {
					string s = "";
					for (int i = from; i < from + 3; ++i) {
						array<Row> rows = [Row(1), Row(2), Row(3)];
						s += `${rows[say(i) - 1].points[say(i + 1) & 3].n} ${flush()}`;
						s += `${rows[i - 1].points[grow(rows, i)].n} ${rows.size()} ${flush()}`;
						s += tried([&]() { note(rows[i - 1].points[drop(rows, i)].n); }) + `${rows.size()} ${flush()}`;
						s += tried([&]() { const Point& p = rows[i + 60].points[say(1)]; note(p.n); }) + flush() + tried([&]() { const Point& p = rows[i - 9].points[say(2)]; note(p.n); }) + flush();
						s += tried([&]() { const Point& p = rows[i - 1].points[say(i + 40)]; note(p.n); }) + flush() + tried([&]() { note(rows[i + 60].top.n); }) + tried([&]() { note(rows[i - 1].named["c"][i - 1]); });
						rows[i - 1].top = null; s += tried([&]() { note(rows[i - 1].top.n); });
					}
					return s;
				}
				for (int k = 0; k < 2; ++k) { note(ordered(1)); }
				string got(array<Row>& rows) { string s = ""; for (int i = 0; i < 4; ++i) { s += `${rows[(i + 1) % 2].points[i & 3].n} `; const Point& p = rows[(i + 1) % 2].points[i & 3]; s += `${p.name} `; } return s; }
				array<Row> ROWS = [Row(1), Row(2)]; note(got(ROWS)); array<Row> GOT = [Got(1), Got(2)]; note(got(GOT)); note(`${GOT[0].asked} ${GOT[1].asked}`); note(got(ROWS));
				string vars(array<var>& rows) { string s = ""; for (int i = 0; i < 4; ++i) { s += tried([&]() { note(rows[i & 3].points[(i + 1) & 3].n); }) + tried([&]() { note(rows[i & 3].points); }); } return s; }
				array<var> mixed = [Row(1), Got(2), 5, null]; array<var> keyed = [Row(1), Row(2), Row(3), {"points": [Point(1), Point(2)]}]; note(vars(mixed)); note(vars(keyed));
				void last(array<Row>& rows) { int i = 7; const Point& p = rows[i + 60].points[i & 3]; note(p.n); }
				last(ROWS);
			)");
		});

		test("a_path_reads_in_a_parallel_worker_and_through_a_const_container", [this]() {
			agree(R"(
				class Body { array<int> cells = [1, 2, 3]; int n = 4; }
				array<array<int>> T = [[1, 2], [3, 4]]; array<Body> B = [Body(), Body()]; array<int> out = [0, 0, 0, 0, 0, 0, 0, 0];
				array<int> turns = [0, 1, 2, 3, 4, 5, 6, 7]; parallel_for (int i : turns) { int y = i % 2; int one = 1; out[i] = T[y][one] * i + B[y].cells[one] + B[y].n; }
				note(out);
				int held(const array<array<int>>& t, const array<Body>& b) { int s = 0; for (int y = 0; y < 2; ++y) { for (int x = 0; x < 2; ++x) { s = s * 7 + t[y][x] + b[y].cells[x] + b[x].n; } } return s; }
				note(held(T, B));
				class Field { array<Body> rows = [Body(), Body(), Body(), Body()]; Body& at(int j) { return rows[j & 3]; } } Field field; for (int j = 0; j < 4; ++j) { field.rows[j].cells = [j, j + 1, j + 2]; }
				void far(const Field& f, array<int>& to) { parallel_for (int i : turns) { int s = 0; for (int k = 0; k < 5; ++k) { const int& c = f.rows[(i + k) & 3].cells[k % 3]; s = s * 10 + c + f.at(i + k).cells[(i + k) % 3]; } to[i] = s; } }
				for (int k = 0; k < 2; ++k) { far(field, out); note(out); }
			)");
		});

		// each chain one word, with no value made of the steps between
		test("a_chain_is_one_word_whatever_it_is_made_of", [this]() {
			const std::string source = R"(
				using math::vec3;
				class Cell { int cost = 1; vec3 at = vec3(1.0, 2.0, 3.0); array<int> bag = [1, 2]; } class World { array<Cell> cells = [Cell(), Cell()]; array<array<int>> t = [[1, 2], [3, 4]]; int far(int i, int j) { return cells[(i + 1) & 1].bag[(j + 1) & 1]; } float deep(int i) { return cells[(i + 1) & 1].at.y; } int own(int i, int j) { cells[i].cost += 1; cells[i].at.x = 2.0; t[i][j] += 1; return cells[i].cost + cells[i].bag[j] + t[i][j]; } }
				int reads(array<array<int>>& g, array<Cell>& c, array<vec3>& v, map<string, Cell>& m, string k, int i, int j) { int s = 0; for (int r = 0; r < 3; ++r) { s += g[i][j]; s += c[i].bag[j]; s += m[k].bag[j]; s += m[k].cost; if (v[i].x > 1.0) { s += 1; } if (c[i].at.y > 1.0) { s += 1; } s += g[1][j]; } return s; }
				void stores(array<array<int>>& g, array<Cell>& c, array<vec3>& v, map<string, Cell>& m, string k, int i, int j, int n) { for (int r = 0; r < 3; ++r) { g[i][j] = n; g[i][j] += n; v[i].x = 1.5; v[i].y *= 2.0; c[i].at.z -= 0.5; c[i].bag[j] = n; m[k].bag[j] += n; m[k].cost = n; } }
				array<array<int>> G = [[1, 2], [3, 4]]; array<Cell> C = [Cell(), Cell()]; array<vec3> V = [vec3(1.0, 2.0, 3.0), vec3(4.0, 5.0, 6.0)]; map<string, Cell> M = {"k": Cell()}; World w;
				note(reads(G, C, V, M, "k", 1, 0)); stores(G, C, V, M, "k", 1, 0, 5); note(w.own(1, 1)); note(w.far(1, 0)); note(w.deep(1)); note(reads(G, C, V, M, "k", 1, 0));
			)";
			agree(source);
			const std::string reads = listing(source, "reads"), stores = listing(source, "stores"), own = listing(source, "own"), far = listing(source, "far"), deep = listing(source, "deep");
			check_true(far.find("].bag") != std::string::npos && far.find("FIELD_GET_IC") == std::string::npos, "a computed index is a step too: " + far);
			check_true(deep.find("].at") != std::string::npos && deep.find("ARR_GET") == std::string::npos, "with two members behind it: " + deep);
			for (const char* text : { "= s0[s5][s6]", "= s1[s5].bag[s6]", "= s3[s4].bag[s6]", "= s3[s4].cost", "VEC_WORDS s9.. = s2[s5]", "VEC_WORDS s10.. = s1[s5].at", "= s0[1][s6]" }) {
				check_true(reads.find(text) != std::string::npos, std::string(text) + " in " + reads);
			}
			check_true(reads.find("ARR_GET_V") == std::string::npos && reads.find("FIELD_GET_IC") == std::string::npos, "no value between two steps: " + reads);
			for (const char* text : { "s0[s5][s6] = s7", "s0[s5][s6] += s7", "s2[s5].x = ", "s2[s5].y *= ", "s1[s5].at.z -= ", "s1[s5].bag[s6] = s7", "s3[s4].bag[s6] += s7", "s3[s4].cost = s7" }) {
				check_true(stores.find(std::string("FIELD_PATH_SET ") + text) != std::string::npos, std::string(text) + " in " + stores);
			}
			for (const char* text : { "= this.field0[s0].cost", "= this.field0[s0].bag[s1]", "= this.field1[s0][s1]", "FIELD_PATH_SET this.field0[s0].cost += ", "FIELD_PATH_SET this.field1[s0][s1] += " }) {
				check_true(own.find(text) != std::string::npos, std::string(text) + " in " + own);
			}
		});

		test("a_path_from_a_name_finds_the_name_once", [this]() {
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			jai::detail::engine_access::register_vm(*eng, true);
			jai::stdlib::register_all(*eng);
			eng->execute(R"(
				class In { int v = 3; } class Def { In inner; } Def D = Def(); array<array<int>> G = [[1, 2], [3, 4]];
				int at(int k, int j) { return D.inner.v + G[k][j]; }
				int plain(int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i & 1; s += D.inner.v + G[k][k]; } return s; }
				int copied(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += at(i & 1, i & 1); } return s; }
				class S { static Def one = Def(); static array<array<int>> g = [[1, 2], [3, 4]]; int q = 0;
				          static int bare(int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i & 1; s += one.inner.v + g[k][k]; } return s; }
				          int method(int n) { int s = q; for (int i = 0; i < n; ++i) { int k = i & 1; s += D.inner.v + G[k][k]; } return s; } }
				int spelled(int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i & 1; s += S::one.inner.v + S::g[k][k]; } return s; }
				function make() { Def d = Def(); array<array<int>> g = [[1, 2], [3, 4]]; return [d, g](int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i & 1; s += d.inner.v + g[k][k]; } return s; }; }
				S o; var captured = make();
			)");
			const auto over = [&](const std::string& call, int passes) {   // the lookups of names a call makes
				const auto before = jai::detail::engine_access::cells_counters(*eng).name_rows_filled;
				check_eq(static_cast<int64_t>(passes / 2 * 11), eng->execute(call + "(" + std::to_string(passes) + ");").as_int(), call);
				return jai::detail::engine_access::cells_counters(*eng).name_rows_filled - before;
			};
			for (const std::string call : { "plain", "copied", "S::bare", "o.method", "spelled", "captured" }) {
				const auto first = over(call, 400);
				check_true(call == "captured" || first >= 2, call + " keeps what it found: " + std::to_string(first));   // a capture's place is known at compile time
				for (const auto again : { first, over(call, 400), over(call, 400) }) { check_true(again < 20, call + " looks once a site in each form of its loop, not once a pass: " + std::to_string(again)); }
			}
		});
	}

private:
	std::string listing(const std::string& a_source, const std::string& a_function) {
		std::string result;
		auto e = make_default_engine();
		e->set_backend(backend_type::vm);
		jai::detail::engine_access::register_vm(*e, true);
		jai::stdlib::register_all(*e);
		e->add_function("note", [](const script_value&) {});
		e->disassembly_sink([&](const std::string& a_listing, const std::string&) {
			const size_t at = a_listing.find("== reg " + a_function + " (");
			if (at != std::string::npos) { result = a_listing.substr(at, a_listing.find("\n== ", at) - at); }
		});
		e->execute(a_source);
		return result;
	}

	// one answer (what note() was given, and an error and its trace) on every backend and every way a register body's loops run
	void agree(const std::string& a_source, void (*a_bind)(jai::engine&) = nullptr) {
		using loops = jai::detail::engine_access::loops;
		auto answer = [&a_source, a_bind](backend_type a_backend, bool a_registers, bool a_reference, loops a_loops) {
			std::string result;
			auto e = make_default_engine();
			e->set_backend(a_backend);
			if (a_reference) { e->vm_reference_mode(true); }
			jai::detail::engine_access::register_vm(*e, a_registers);   // before the library: the VM reads it as it is made
			if (a_registers) { jai::detail::engine_access::register_loops(*e, a_loops); }
			jai::stdlib::register_all(*e);
			e->add_function("note", [&result](const script_value& a_value) { result += a_value.to_string() + "\n"; });
			if (a_bind) { a_bind(*e); }
			try {
				e->execute(a_source);
			} catch (const parse_error&) {   // a program no engine takes agrees with itself
				throw;
			} catch (const static_check_error&) {
				throw;
			} catch (const std::exception& error) {
				result += std::string(error.what()) + "\n" + e->format_stack_trace();
			}
			return result;
		};
		const std::string expected = answer(backend_type::interpreter, false, false, loops::when_hot);
		check_true(!expected.empty(), "the program notes its answers");
		check_eq(expected, answer(backend_type::vm, false, false, loops::when_hot), "the vm");
		check_eq(expected, answer(backend_type::vm, false, true, loops::when_hot), "the vm's reference mode");
		for (const loops way : { loops::when_hot, loops::at_once, loops::never }) {
			for (const bool reference : { false, true }) {
				check_eq(expected, answer(backend_type::vm, true, reference, way), "register form, loops " + std::to_string(static_cast<int>(way)) + (reference ? " over the reference mode" : ""));
			}
		}
	}
};
}
using register_paths_tests = jai::foundry::tests::register_paths_tests;
FOUNDRY_REGISTER(register_paths_tests)
