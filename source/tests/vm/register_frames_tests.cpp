#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <fstream>
#include <map>
#include <string>
#include <vector>

// What a frame's own functions pay in registers: a call costs the same at any number of arguments, and an element given to a parameter is read
// by its type wherever it stands among them
namespace jai::foundry::tests {
class register_frames_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_frames_tests() : suite("Register Frames") {}

	void forge_tests() override {
		test("a_call_of_many_arguments_keeps_its_callee", [this]() {
			const auto e = make(static_cast<int>(loops::never), nullptr);
			for (const int count : { 6, 7, 12, 16 }) {
				std::string parameters, arguments, sum;
				for (int k = 0; k < count; ++k) {
					const std::string name = "p" + std::to_string(k);
					parameters += (k ? ", int " : "int ") + name;
					arguments += (k ? ", i + " : "i + ") + std::to_string(k);
					sum += (k ? " + " : "") + name;
				}
				const std::string n = std::to_string(count), work = "(" + parameters + ") { int t = 0; for (int j = 0; j < 2; ++j) { t += " + sum + "; } return t; }";
				e->execute("int f" + n + work + " class M" + n + " { int w = 0; int m" + work + " static int s" + work + " int all(int n) { int r = 0; for (int i = 0; i < n; ++i) { r += m(" + arguments + "); } return r; } }\n" +
				           "int run" + n + "(int n) { int r = 0; M" + n + " o; for (int i = 0; i < n; ++i) { r += f" + n + "(" + arguments + ") + o.m(" + arguments + ") + M" + n + "::s(" + arguments + "); } return r + o.all(n); }");
				const auto general = [&](const std::string& passes) {
					const auto before = jai::detail::engine_access::cells_counters(*e).general_named_calls;
					e->execute("run" + n + "(" + passes + ");");
					return jai::detail::engine_access::cells_counters(*e).general_named_calls - before;
				};
				general("40");
				const auto few = general("2");
				check_true(general("200") < few + 10, n + " arguments");   // of 800 calls the few that poll the budget go the general way
			}
		});

		// every way a parameter takes its argument, past the sixth as among the first
		test("a_late_parameter_takes_its_argument_as_an_early_one", [this]() {
			agree_everywhere(R"(
				enum Hue { RED, GREEN, BLUE }
				class P { int v = 0; P(int x) { v = x; } } class Q : P { Q(int x) : P(x) {} }
				array<int> ai = [1, 2, 3]; array<float> af = [1.5, 2.5, 3.5]; array<P> ac = [P(1), P(2), P(3)]; array<shared_ptr<P>> ap = [make_shared<P>(4), make_shared<P>(5), make_shared<P>(6)];
				string early(int& r, float w, var v, string s, Hue h, P c, const P& k, shared_ptr<P> p, array<int> a, int d = 40) {
					for (int j = 0; j < 2; ++j) { r += 1; w += 0.5; c.v += 1; a[0] += 1; } v = v + v; s += "!"; p.v += 1; return `${r} ${w} ${v} ${s} ${h} ${c.v} ${k.v} ${p.v} ${a[0]} ${d};`; }
				string late(int q0, int q1, int q2, int q3, int q4, int q5, int& r, float w, var v, string s, Hue h, P c, const P& k, shared_ptr<P> p, array<int> a, int d = 40) {
					for (int j = 0; j < 2; ++j) { r += 1; w += 0.5; c.v += 1; a[0] += 1; } v = v + v; s += "!"; p.v += 1; return `${r} ${w} ${v} ${s} ${h} ${c.v} ${k.v} ${p.v} ${a[0]} ${d};`; }
				string past(int q0, int q1, int q2, int q3, int q4, int q5, int q6, int q7, int& r, float w, var v, string s, Hue h, P c, const P& k, shared_ptr<P> p, array<int> a, int d = 40) {
					for (int j = 0; j < 2; ++j) { r += 1; w += 0.5; c.v += 1; a[0] += 1; } v = v + v; s += "!"; p.v += 1; return `${r} ${w} ${v} ${s} ${h} ${c.v} ${k.v} ${p.v} ${a[0]} ${d};`; }
				class M { int own = 7; array<int> kept = [8, 9]; string t = "";
					M(int q0, int q1, int q2, int q3, int q4, int q5, int& r, string s = "none") { r += 3; t = `${q5}${r}${s}`; }
					int bump(int q0, int q1, int q2, int q3, int q4, int q5, int& r, int by) { for (int j = 0; j < 2; ++j) { r += by; } return r; }
					string go(int i) { bump(0, 1, 2, 3, 4, 5, own, i); bump(0, 1, 2, 3, 4, 5, kept[i % 2], i); return `${own} ${kept[0]} ${kept[1]} ${t}`; } }
				int down(int n, int a, int b, int c, int d, int e, int f, int g) { if (n == 0) { return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7; } return down(n - 1, b, c, d, e, f, g, a); }
				string run(int n) {
					string o = "";
					for (int i = 0; i < n; ++i) {
						int x = i; int k = i % 3; P c = P(i); Q q = Q(i * 2); shared_ptr<P> p = make_shared<P>(i); var v = i % 2 == 0 ? 3 : "t";
						o += early(x, i, v, "s", Hue::GREEN, c, q, p, ai) + late(0, 1, 2, 3, 4, 5, x, i, v, "s", Hue::GREEN, c, q, p, ai) + past(0, 1, 2, 3, 4, 5, 6, 7, x, i, v, "s", Hue::GREEN, c, q, p, ai, i);
						o += late(0, 1, 2, 3, 4, 5, ai[k], af[k], ai[k], `${i}`, Hue::BLUE, ac[k], ac[k], ap[k], ai, ai[k]);
						M m = M(0, 1, 2, 3, 4, i, x); M w = M(0, 1, 2, 3, 4, i, ai[k], "w"); o += `${x} ${c.v} ${p.v} ${m.go(i)} ${w.go(i)} ${down(i, 1, 2, 3, 4, 5, 6, 7)}\n`;
					}
					return o;
				}
				run(12);
			)");
			for (const char* call : { R"(late(0, 1, 2, 3, 4, 5, 6, "w"))", R"(late(0, 1, 2, 3, 4, 5, 6, 7, 8))", "late(0)" }) {   // refused with the same text
				agree_everywhere("var g = [](int q0, int q1, int q2, int q3, int q4, int q5, int q6, int w) { return w; }; int late(int q0, int q1, int q2, int q3, int q4, int q5, int q6, int w) { for (int j = 0; j < 2; ++j) { w += 1; } return w; }"
				                 " string go() { string r = \"\"; for (int i = 0; i < 3; ++i) { try { var f = late; r += `${f" + std::string(call).substr(4) + "}`; } catch (e) { r += `<${e}>`; } } return r; } go();");
			}
		});

		test("a_reload_changes_how_a_late_parameter_is_taken", [this]() {
			texts_ = {
				"int late(int a, int b, int c, int d, int e, int f, int g, int h) { for (int j = 0; j < 2; ++j) { h += g; } return h; }",
				"int late(int a, int b, int c, int d, int e, int f, int g, int& h) { for (int j = 0; j < 2; ++j) { h += g; } return h; }",
				"int late(int a, int b, int c, int d, int e, int f, int g, float h) { for (int j = 0; j < 2; ++j) { h += g; } return int(h * 2.5); }",
				"int late(int a, int b, int c, int d, int e, int f, int& g, int h) { for (int j = 0; j < 2; ++j) { g += h; } return g; }",
			};
			agree_everywhere(R"(
				import "frames.jai";
				array<int> xs = [1, 2, 3, 4];
				string run() { string r = ""; int x = 5; int y = 6; for (int i = 0; i < 24; ++i) { if (i % 6 == 5) { bring((i / 6 + 1) % 4); } r += `${late(0, 1, 2, 3, 4, 5, x, y)} ${late(0, 1, 2, 3, 4, 5, xs[i % 4], xs[1])} ${x} ${y} ${xs};`; } return r; }
				run();
			)");
		});

		// whatever takes the argument, wherever it stands and whatever stands beside it
		test("an_element_given_to_a_parameter_is_read_by_its_type", [this]() {
			for (const char* call : { "lone(F[i])", "add3(F[i], F[i], F[i] + 0.5)", "add3(F[i], K[i], fresh(i))", "far(F[i], 1.0, F[i], i)", "o.reach(F[i], i, F[i])", "M::st(F[i], x)", "ns::mix(x, F[i], x)", "add3(own[i], F[i], x)", "add3(1.0, lone(F[i]), F[i])" }) {
				const std::string source = std::string(R"(
					array<float> F = [0.5, 1.5, 2.5, 3.5]; const array<int> K = [4, 5, 6, 7];
					float lone(float a) { return a * 2.0; } float add3(float a, float b, float c) { return a + b * c; }
					float fresh(int i) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += i; } return t; }
					float far(float a, float b, float c, int d) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += a * b + c * d; } return t; }
					class M { int w = 1; float reach(float a, int b, float c) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += a * b + c * w; } return t; } static float st(float a, float b) { return a - b; } }
					namespace ns { float mix(float a, float b, float c) { return a + b - c; } }
					float go(int n) { array<float> own = [1.0, 2.0, 3.0, 4.0]; M o; float s = 0.0; for (int k = 0; k < n; ++k) { int i = k % 4; float x = i * 0.5; s += )") + call + R"(; } return s; }
					string run() { return `${go(40)}`; }
					run();
				)";
				const std::string listing = agree_everywhere(source)["go"];
				const bool follows = listing.find("CAPTURE_ARG") != std::string::npos;   // an element ahead of an argument that runs code is a place, read by its type behind it
				check_true(!listing.empty() && listing.find("ARR_GET_V") == std::string::npos && (follows || listing.find("GUARD_KIND") == std::string::npos), std::string(call) + ": " + listing);
			}
		});

		test("an_element_argument_is_the_one_of_its_turn", [this]() {
			agree_everywhere(R"(
				array<int> xs = [1, 2, 3, 4]; array<float> fs = [0.5, 1.5]; map<string, int> ms = {"a": 1, "b": 2}; array<var> vs = [1, "two", 2.5, null];
				int two(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a * 10 + b; } return t; } int small(int a, int b) { return a * 10 + b; }
				float wide(float a, int b) { return a + b; } string any(var a, int b) { return `${a}/${b}`; } string same(auto a, int b) { return `${a}|${b}`; }
				int ref(int& a, int b) { for (int j = 0; j < 2; ++j) { a += b; } return a; } int peek(const int& a, int b) { return a * 100 + b; }
				int poke(int i) { xs[i] += 50; return i; } int grow(int i) { xs.push(i); return i; } int cut(int i) { while (xs.size() > 1) { auto _ = xs.pop(); } return i; } void fill() { xs = [1, 2, 3, 4]; }
				class M { int w = 3; array<int> own = [7, 8, 9]; int m(int a, int b) { return a * w + b; } int r(int& a, int b) { a += b; return a; } int late(int i) { own[i] = 70; return i; }
					string all(int i) { own = [7, 8, 9]; return `${m(own[i], late(i))} ${m(own[i], i)} ${r(own[i], late(i))} ${this.m(own[i], late(i))} ${own}`; } }
				string part(function f) { fill(); try { return `${f()} ${xs};`; } catch (e) { return `<${e}> ${xs};`; } }
				string run() {
					string o = ""; M m;
					for (int k = 0; k < 12; ++k) {
						int i = k % 3; fill();
						o += `${two(xs[i], poke(i))} ${small(xs[i], poke(i))} ${wide(xs[i], poke(i))} ${any(xs[i], poke(i))} ${same(xs[i], poke(i))} ${ref(xs[i], poke(i))} ${peek(xs[i], poke(i))} ${m.m(xs[i], poke(i))} ${m.r(xs[i], poke(i))} ${xs};`;
						o += `${two(xs[i], grow(i))} ${two(xs[grow(i)], xs[i])} ${small(xs[i], cut(i))};`; fill(); o += `${two(poke(i), xs[i])} ${small(xs[poke(i)], xs[i])} ${wide(fs[i % 2], xs[i])} ${any(vs[i], i)} ${same(vs[i], i)} ${two(ms["a"], ms["b"])};` + m.all(i) + "\n";
					}
					for (int i = -1; i < 6; i += 2) { o += part([=]() -> int { return two(xs[i], poke(1)); }) + part([=]() -> int { return small(poke(1), xs[i]); }) + part([=]() -> int { return ref(xs[i], poke(2)); }); }
					string bad = ""; for (int i = 0; i < 4; ++i) { try { bad += `${two(vs[i], poke(1))} `; } catch (e) { bad += `<${e}> `; } try { bad += `${small(xs[i * 2], poke(1))} `; } catch (e) { bad += `<${e}> `; } }
					return o + bad + `${xs}`;
				}
				run();
			)");
		});

		// two is declared again under a frame that also runs a copied pair, which stays as it was: pair takes no place for a value
		test("a_leaf_that_stays_current_in_a_body_a_reload_outdated_takes_values", [this]() {
			texts_ = {"int two(int a, int b) { return a + b; }", "int two(int a, int b) { return a - b; }", "int two(int& a, int b) { a += b; return a; }"};
			agree_everywhere(R"(
				import "frames.jai";
				class P { int a = 3; int b = 4; float f = 1.5; int sum(int x, int y) { return a * x + y; } }
				int pair(int a, int b) { return a * 100 + b; } float half(float a, float b) { return a * 0.5 + b; } int late(int k, int v) { bring(k); return v; }
				int under(int a, int k) { int t = a * 10; bring(k); return t + a * 2; }
				string elements(array<int> xs, array<float> fs, int k) { P p; int n = two(xs[0], xs[1]); bring(k); return `${n} ${pair(xs[0], xs[1])} ${half(fs[0], fs[1])} ${pair(p.a, xs[1])} ${pair(p.a, p.b)} ${p.sum(xs[1], p.b)} ${two(xs[0], xs[1])} ${xs}`; }
				string inside(array<int> xs, int k) { int n = two(xs[0], xs[1]); int q = under(xs[1], k) + pair(xs[0], xs[1]); return `${n} ${q} ${pair(xs[1], late((k + 1) % 3, xs[0]))} ${pair(late(k, xs[1]), xs[0])} ${two(xs[0], xs[1])} ${xs}`; }
				coroutine string steps(array<int> xs) { P p; while (true) { yield `${two(xs[0], xs[1])} ${pair(xs[0], xs[1])} ${pair(p.a, xs[0])} ${xs}`; } }
				string run() { string o = ""; auto s = steps([10, 4]); for (int k = 0; k < 9; ++k) { o += elements([10, 4], [2.5, 4.0], (k + 1) % 3) + "\n" + inside([10, 4], (k + 2) % 3) + "\n" + s.next() + "\n"; } return o; }
				run();
			)");
		});

		test("a_path_read_for_a_value_names_its_place_once_a_reload_takes_it_by_reference", [this]() {
			texts_ = {"int two(int a, int b) { return a * 10 + b; }", "int two(int& a, int b) { a += b; return a; }"};
			agree_everywhere(R"(
				import "frames.jai";
				class Q { int a = 1; int b = 2; } class O { Q q; int n = 5; }
				string run() {
					string o = ""; array<O> os = [O(), O()]; array<shared_ptr<O>> hs = [make_shared<O>(), make_shared<O>()]; map<int, O> m = {0: O(), 1: O()};
					for (int k = 0; k < 24; ++k) {
						if (k == 12) { bring(1); }
						o += `${two(os[k & 1].q.a, k)} ${two(os[k & 1].n, 1)} ${two(hs[k & 1].q.b, 2)} ${two(m[k & 1].q.a, 3)}\n`; os[k & 1].q.b += k; hs[k & 1].n = k;
					}
					return `${o}${os[0].q.a} ${os[1].n} ${hs[1].q.b} ${m[0].q.a} ${os[1].q.b} ${hs[0].n}`;
				}
				run();
			)");
		});

		// a field, an element and a number of a frame that runs while what takes them is declared again: the new one's T& writes the place, a value leaves it
		test("a_reload_that_takes_a_constructors_or_a_functions_number_by_reference_writes_its_place", [this]() {
			texts_ = {
				"class R { int w = 1; int m(int a, int b) { return a * w + b; } } class K { int v = 0; K(int a, int b) { v = a * 10 + b; } } int two(int a, int b) { return a * 10 + b; } int far(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a * 10 + b; } return t; }",
				"class R { int w = 1; int m(int& a, int b) { a += b; return a; } } class K { int v = 0; K(int& a, int b) { a += b; v = a; } } int two(int& a, int b) { a += b; return a; } int far(int& a, int b) { for (int j = 0; j < 2; ++j) { a += b; } return a; }",
				"class R { int w = 1; int m(int a, int& b) { b += a; return b; } } class K { int v = 0; K(int a, int& b) { b += a; v = b; } } int two(int a, int& b) { b += a; return b; } int far(int a, int& b) { for (int j = 0; j < 2; ++j) { b += a; } return b; }",
			};
			const auto program = [this](const std::string& declared, const std::string& next, const std::string& use) {
				agree_everywhere(R"(
					import "frames.jai";
					class C { int p = 1; int q = 2; int t = 3; int& at(int k) { return p; } }
					int late(C& c) { c.p += 7; c.q += 7; return 1; }
					int swap(int k, int to) { if (k % 4 == 2) { bring(to); } return 1; }
					string run(int n) {
						string o = ""; R r; C c; array<int> xs = [4, 5, 6];
						for (int k = 0; k < n; ++k) { if (k % 4 == 3) { bring()" + next + "); } " + declared + " o += `" + use + R"( | ${c.p} ${c.q} ${c.t} ${xs}\n`; c.p = k; c.q = k + 1; c.t = k + 2; }
						return o;
					}
					run(14);
				)");
			};
			program("K d(xs[k % 3], c.q); K e(c.q, xs[k % 3]);", "(k / 4 + 1) % 3",
			        "${d.v} ${e.v} ${two(c.p, c.q)} ${K(c.p, c.q).v} ${make_shared<K>(c.q, c.t).v} ${r.m(c.t, c.p)} ${far(c.p, c.t)} ${two(xs[k % 3], c.q)} ${K(xs[k % 3], c.t).v} ${make_shared<K>(xs[k % 3], xs[0]).v} ${r.m(xs[k % 3], c.p)}");
			program("", "(k / 4 + 1) % 2", "${two(c.p, c.at(late(c)))} ${K(c.q, c.at(late(c))).v} ${r.m(c.t, c.at(late(c)))} ${far(c.p, c.at(late(c)))}");   // an argument behind it runs code
			program("", "0", "${two(c.p, c.at(swap(k, 1)))} ${K(c.q, c.at(swap(k, 0))).v} ${r.m(c.t, c.at(swap(k, 1)))} ${far(c.p, c.at(swap(k, 0)))} ${K(c.at(swap(k, 1)), c.p).v} ${two(c.at(swap(k, 0)), c.q)}");   // and declares them again
		});

		// a frame that runs while its callee is declared again reads the element's place for the new one's T&, whether a leaf stood for the call or not
		test("a_reload_that_takes_the_element_by_reference_writes_it", [this]() {
			const std::string method = "class R { int w = 1; int m(int a, int b) { return a * w + b; } int o(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a * w + b; } return t; } } ";
			const std::string placed = "class R { int w = 1; int m(int& a, int b) { a += b; return a; } int o(int& a, int b) { for (int j = 0; j < 2; ++j) { a += b; } return a; } } ";
			texts_ = {
				method + "int small(int a, int b) { return a * 10 + b; } int two(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a * 10 + b; } return t; }",
				placed + "int small(int& a, int b) { a += b; return a; } int two(int a, int& b) { for (int j = 0; j < 2; ++j) { b += a; } return b; }",
				method + "int small(int a, int& b) { b += a; return b; } int two(int& a, int b) { for (int j = 0; j < 2; ++j) { a += b; } return a; }",
			};
			const std::string calls = R"(`${small(xs[i], ys[i])} ${two(xs[i], ys[i])} ${small(xs[1], x)} ${two(x, ys[2])} ${r.m(xs[i], ys[i])} ${r.o(ys[i], x)} ${small(xs[i], ys[quiet(i)])} ${two(own[i], xs[quiet(i)])}`)";
			agree_everywhere(R"(
				import "frames.jai";
				array<int> xs = [1, 2, 3]; array<int> ys = [4, 5, 6];
				int quiet(int i) { return (i + 1) % 3; } int late(int i, int k) { bring(k); return i; }
				class H { array<int> own = [7, 8, 9]; string go(int n) { string o = ""; R r; for (int k = 0; k < n; ++k) { int i = k % 3; int x = k; if (k % 7 == 6) { bring((k / 7 + 1) % 3); } o += )" + calls + R"( + ` ${x} ${xs} ${ys} ${own};`; } return o; } }
				string turns(int n) { string o = ""; R r; for (int k = 0; k < n; ++k) { int i = k % 3; int w = (k / 5 + 1) % 3;
					o += k % 5 == 4 ? `${small(xs[i], ys[late(i, w)])} ${two(xs[i], ys[late(i, 0)])} ${small(xs[late(i, w)], ys[i])} ${r.m(xs[i], late(i, 0))} ${r.o(xs[late(i, w)], xs[i])} ${two(xs[late(i, 0)], ys[i])}` : `${small(xs[i], ys[i])} ${two(xs[i], ys[i])} ${r.m(xs[i], i)}`;
					o += ` ${xs} ${ys};`; } return o; }
				string run() { H h; string o = h.go(40); bring(0); xs = [1, 2, 3]; ys = [4, 5, 6]; return o + "\n" + turns(40); }
				run();
			)");
		});

		// a member of an element, of an entry and of a field of either, given to a by-value parameter: read for its value, and by its place again in a frame
		// whose callee is declared again with a T& there or gets an overload beside it
		test("a_member_of_an_element_given_to_a_value_parameter_is_read_and_a_reload_that_takes_it_by_reference_writes_it", [this]() {
			texts_ = {
				"class R { float w = 1.0; float m(float a, float b) { return a * w + b; } } class K { float v = 0.0; K(float a, float b) { v = a * 10.0 + b; } } float two(float a, float b) { return a * 10.0 + b; } string text(string s, int n) { return `${s}${n}`; }",
				"class R { float w = 1.0; float m(float& a, float b) { a += b; return a; } } class K { float v = 0.0; K(float& a, float b) { a += b; v = a; } } float two(float& a, float b) { a += b; return a; } string text(string& s, int& n) { s += \"!\"; n += 1; return `${s}${n}`; }",
				"class R { float w = 1.0; float m(float a, float& b) { b += a; return b; } } class K { float v = 0.0; K(float a, float& b) { b += a; v = b; } } float two(float a, float& b) { b += a; return b; } float two(string a, float b) { return b; } string text(string s, int& n) { n += 2; return `${s}${n}`; }",
			};
			const auto program = [this](const std::string& before) {
				agree_everywhere(R"(
					import "frames.jai";
					class P { float f = 0.5; math::vec3 at = math::vec3(1.0, 2.0, 3.0); } class B { float f = 0.25; float g = 4.0; int n = 1; string s = "s"; P p; float _get_got() { return f + 1.0; } void _set_got(float v) { f = v; } }
					class H { array<B> os = [B(), B(), B()]; string go(int k) { R r; return `${two(os[k % 3].f, os[(k + 1) % 3].g)} ${two(this.os[k % 3].p.f, os[k % 3].g)} ${r.m(os[k % 3].g, os[(k + 2) % 3].f)} ${text(os[k % 3].s, os[k % 3].n)}`; } }
					string shown(const array<B>& os) { string o = ""; for (const B& b : os) { o += `${b.f},${b.g},${b.n},${b.s},${b.p.f},${b.p.at};`; } return o; }
					float all(array<B>& os) { for (B& b : os) { b.f += 100.0; } return 1.0; } float late(int to) { bring(to); return 2.0; } float keep(float a) { return a * 2.0; }
					string run(int n) {
						string o = ""; R r; H h; array<B> os = [B(), B(), B()]; map<string, B> ms = {"a": B(), "b": B()}; array<shared_ptr<B>> hs = [make_shared<B>(), make_shared<B>(), make_shared<B>()]; array<math::vec3> vs = [math::vec3(1.0, 2.0, 3.0), math::vec3(4.0, 5.0, 6.0)];
						for (int k = 0; k < n; ++k) {
							int z = 0; )" + before + R"(
							o += `${two(os[k % 3].f, os[(k + 1) % 3].g)} ${two(os[z + 1].p.f, os[2].g)} ${two(hs[k % 3].f, hs[z + 1].p.f)} ${two(ms["a"].f, ms["b"].p.f)} ${two(vs[k % 2].x, os[k % 3].p.at.y)} ${two(h.os[k % 3].f, h.os[z].p.at.z)}`;
							o += ` ${r.m(os[k % 3].g, os[z + 1].f)} ${r.m(ms["b"].g, h.os[k % 3].g)} ${K(os[k % 3].f, os[z + 2].g).v} ${K(vs[z + 1].z, ms["a"].p.at.x).v} ${text(os[k % 3].s, os[z + 1].n)} ${text(ms["a"].s, h.os[k % 3].n)} ${keep(os[k % 3].got)} ${h.go(k)}\n`;
							o += `${shown(os)} ${shown(h.os)} ${ms["a"].f} ${ms["a"].s} ${ms["b"].g} ${ms["b"].p.f} ${hs[0].f} ${hs[1].p.f} ${vs}\n`;
						}
						return o;
					}
					run(16);
				)");
			};
			program("if (k % 4 == 3) { bring((k / 4 + 1) % 3); }");
			program("o += `${two(os[z + 0].f, all(os))} ${r.m(os[k % 3].p.f, all(os))} ${two(os[k % 3].g, k % 4 == 3 ? late((k / 4 + 1) % 2) : 1.0)} ${K(os[k % 3].f, k % 4 == 1 ? late((k / 4) % 2) : 1.0).v} ${r.m(os[k % 3].f, k % 4 == 2 ? late((k / 4) % 2) : 1.0)}`;");
			const std::string source = R"(
				class B { float f = 0.25; int n = 1; } class R { float w = 1.0; float m(float a, int b) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += a * w + b; } return t; } }
				float two(float a, int b) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += a + b; } return t; }
				float go(array<B>& os, R& r, int n) { float t = 0.0; map<string, B> ms = {"k": B()}; for (int i = 0; i < n; ++i) { t += two(os[i % 4].f, ms["k"].n) + r.m(os[i % 4].f, os[i % 3].n) + math::sin(os[i % 4].f); } return t; }
				string run() { array<B> os = [B(), B(), B(), B()]; R r; return `${go(os, r, 40)}`; }
				run();
			)";
			const std::string listing = agree_everywhere(source)["go"];
			check_true(!listing.empty() && listing.find("stack GET_MEMBER") == std::string::npos, listing);   // no reference is made of one
		});

		// a name with overloads: the one the arguments' types take is the call's as it compiles, until a declaration adds one they take before it, takes an
		// argument by T& or leaves one alone, in a frame that runs on; a block's own function of the name, and a call between two declarations, are apart
		test("an_overloaded_function_whose_arguments_have_known_types_is_the_one_they_take_until_a_declaration_changes_it", [this]() {
			const std::string classes = "class B { int n = 1; } class D : B { } ";
			texts_ = {
				classes + "string f(int a) { return `int ${a}`; } string f(string s) { return `text ${s}`; } string g(const B& b) { return `B ${b.n}`; } string g(int k) { return `int ${k}`; } string h(shared_ptr<B> p) { return p ? `handle ${p.n}` : `none`; } string h(int k) { return `int ${k}`; } string e(int a, int b = 5) { return `${a}/${b}`; } string e(string s) { return s; } namespace N { string f(float x) { return `N ${x}`; } string f(string s) { return s; } string own(int k) { return f(k * 0.5) + f(`own`) + ::f(k); } }",
				classes + "string f(int a) { return `int ${a}`; } string f(string s) { return `text ${s}`; } string f(bool b) { return `bool ${b}`; } string g(const B& b) { return `B ${b.n}`; } string g(const D& d) { return `D ${d.n}`; } string g(int k) { return `int ${k}`; } string h(shared_ptr<B> p) { return p ? `handle ${p.n}` : `none`; } string h(shared_ptr<D> p) { return `derived ${p.n}`; } string h(int k) { return `int ${k}`; } string e(int a) { return `one ${a}`; } string e(int a, int b = 5) { return `${a}/${b}`; } string e(string s) { return s; } namespace N { string f(float x) { return `N ${x}`; } string f(int k) { return `N int ${k}`; } string f(string s) { return s; } string own(int k) { return f(k * 0.5) + f(k) + ::f(k); } }",
				classes + "string f(int& a) { a += 10; return `int& ${a}`; } string f(string& s) { s += `!`; return s; } string f(bool b) { return `bool ${b}`; } string g(B& b) { b.n += 1; return `B& ${b.n}`; } string g(int k) { return `int ${k}`; } string h(shared_ptr<B>& p) { p = make_shared<B>(); return `made ${p.n}`; } string h(int k) { return `int ${k}`; } string e(int& a, int b = 5) { a += b; return `${a}/${b}`; } string e(string s) { return s; } namespace N { string f(float& x) { x += 1.0; return `N& ${x}`; } string f(string s) { return s; } string own(int k) { float x = k; return f(x) + `${x}`; } }",
				classes + "string f(var a) { return `var ${a}`; } string g(B b) { b.n += 1; return `copy ${b.n}`; } string g(float w) { return `float ${w}`; } string h(var p) { return p ? `var` : `null`; } string e(var a) { return `var ${a}`; } namespace N { string f(var x) { return `N var ${x}`; } string own(int k) { return f(k); } }",
			};
			agree_everywhere(R"(
				import "frames.jai";
				string run(int n) {
					string o = ""; B b; D d; shared_ptr<B> p = make_shared<D>(); array<B> bs = [B(), B()]; float x = 0.5; string s = "s"; int z = 1;
					for (int k = 0; k < n; ++k) {
						if (k % 4 == 3) { bring((k / 4 + 1) % 4); }
						shared_ptr<B> none; B& c = d;
						o += `${f(z)} ${f(bs[k % 2].n)} ${f(s)} ${g(b)} ${g(d)} ${g(c)} ${g(bs[k % 2])} ${g(k)} ${h(p)} ${h(none)} ${h(k)} ${e(z)} ${e(s)} ${N::f(x)} ${N::own(k)}`;
						o += ` ${z} ${x} ${s} ${b.n} ${d.n} ${bs[0].n} ${bs[1].n} ${p.n}\n`;
					}
					return o;
				}
				run(36);
			)");
			agree_everywhere(R"(
				string f(int a) { return `int ${a}`; } string f(string s) { return s; }
				string inside(int k) { return f(k) + f("s"); }
				string o = "";
				{ string f(int& a) { a += 100; return `block ${a}`; } int q = 1; for (int i = 0; i < 6; ++i) { o += f(q) + " "; } o += `${q} ${inside(q)}`; }
				string z(string a) { return a; }
				string zs() { int q = 3; string r = ""; for (int i = 0; i < 6; ++i) { try { r += z(q); } catch (e) { r += `<${e}>`; } } return `${r} ${q} `; }
				o += zs(); string z(int& a) { a += 1; return `z${a} `; } o += zs(); string z(bool b) { return "b"; } o += zs();
				o;
			)");
			listings bodies = agree_everywhere(R"(
				class P { float x = 1.0; float y = 2.0; float over(const P& p, float d) { return x * d + p.y; } float over(const P& p, int d) { return x - p.y * d; } float own(const P& p, int i) { return over(p, 0.5) + this.over(p, i); } } class Q : P { } namespace N { float over(const P& p, float d) { return p.x - d; } float over(const P& p, string s) { return p.x; } }
				float over(const P& p, float d) { return p.x * d + p.y; } float over(const P& p, int d) { return p.x * d - p.y; } float over(float a, float b) { return a + b; }
				float go(int n) { P p; Q q; array<float> fs = [1.0, 2.0]; float s = 0.0; for (int i = 0; i < n; ++i) { s += over(p, 0.5) + over(q, i) + over(s, 0.5) + over(fs[i % 2], fs[0]) + N::over(p, 1.5) + p.over(q, 0.5) + q.over(p, i) + p.own(p, i); } return s; }
				string run() { P p; return `${go(40)} ${p.own(p, 2)}`; }
				run();
			)");
			const auto passes = [](const std::string& body) { return body.substr(0, body.find("kind exits")); };
			const std::string listing = passes(bodies["go"]) + passes(bodies["own"]);
			check_true(!bodies["go"].empty() && !bodies["own"].empty() && listing.find("= over(") == std::string::npos, listing);   // each is copied, as a name of one declaration is
		});

		test("a_call_settled_for_a_base_class_takes_the_overload_a_later_text_names_its_objects_class_by", [this]() {
			// the texts make a Q, then an R with overloads that name R, then an R none names beside ones that name Q, then a Q beside a var's
			const auto text = [](const std::string& classes, const std::string& made, const std::string& more, const std::string& held) {
				const std::string overloads = " string over(const P& p, float d) { return `P ${p.n} ${d}`; } string over(const P& p, string s) { return `P ${s}`; } " + more;
				return "class P { int n = 1; } class Q : P { int m = 2; } " + classes + overloads + "string held(shared_ptr<P> p) { return `P ${p.n}`; } string held(int k) { return `${k}`; } " + held +
				       " class C { int c = 3; " + overloads + "string own(const Q& q) { return over(q, 0.5) + this.over(q, 2.5); } } shared_ptr<Q> made() { return make_shared<" + made + ">(); }";
			};
			texts_ = {
				text("", "Q", "", ""),
				text("class R : Q { int k = 5; } ", "R", "string over(const R& r, float d) { return `R ${r.k} ${d}`; } ", "string held(shared_ptr<R> r) { return `R ${r.k}`; }"),
				text("class R : Q { } ", "R", "string over(const Q& q, float d) { return `Q ${q.m} ${d}`; } ", "string held(shared_ptr<Q> q) { return `Q ${q.m}`; }"),
				text("", "Q", "string over(var v, int d) { return `var ${d}`; } ", ""),
			};
			agree_everywhere(R"(
				import "frames.jai";
				string through(const Q& q, shared_ptr<Q> h, C& c, int k) {
					string o = ""; for (int i = 0; i < 3; ++i) { o = `${over(q, 0.5)} ${over(q, k)} ${over(q, "s")} ${held(h)} ${held(k)} ${c.over(q, 0.5)} ${c.over(q, k)} ${c.own(q)}`; } return o;
				}
				string run(int n) {
					string o = ""; C c; shared_ptr<Q> h = made();
					for (int k = 0; k < n; ++k) {
						if (k % 4 == 3) { bring((k / 4 + 1) % 4); h = made(); }
						Q q; o += `${through(h, h, c, k)} ${through(q, h, c, k)} ${over(q, 1.5)} ${c.over(h, 1.5)}\n`;
					}
					return o;
				}
				run(36);
			)");
		});

		test("an_operator_a_class_has_several_of_is_the_one_its_right_operand_picks_until_a_declaration_changes_it", [this]() {
			const std::string heir = " class W : V { }", left = "class V { float x = 1.0; float y = 2.0; V() { } V(float a, float b) { x = a; y = b; } V operator-() { return V(-x, -y); } ";
			texts_ = {
				left + "V operator*(float k) { return V(x * k, y * k); } V operator*(const V& o) { return V(x * o.x, y * o.y); } V operator-(const V& o) { return V(x - o.x, y - o.y); } V operator-(float k) { return V(x - k, y - k); } "
				       "V& operator+=(const V& o) { x += o.x; y += o.y; return this; } V& operator+=(float k) { x += k; y += k; return this; } bool operator<(const V& o) { return x < o.x; } bool operator<(float k) { return x < k; } "
				       "float operator[](int i) { return i == 0 ? x : y; } string operator[](string s) { return s; } }" + heir,
				left + "V operator*(float k) { return V(x + k, y + k); } V operator*(int k) { return V(x * k + 0.25, y); } V operator*(const V& o) { return V(o.x, o.y); } V operator-(const V& o) { return V(o.x, y); } "
				       "V operator+(const V& o) { return V(x + o.x, y); } V operator+(float k) { return V(x + k, y); } int operator<=>(const V& o) { return x < o.x ? -1 : 1; } int operator<=>(float k) { return x < k ? -1 : 1; } "
				       "float operator[](int i) { return i == 0 ? y : x; } int operator[](const string& s) { return s.size(); } }" + heir,
				left + "V operator*(var k) { return V(x, y * 0.25); } V operator-(const V& o) { return V(o.x, y); } V operator-(const W& o) { return V(8.0, y); } "
				       "V operator+(const W& o) { return V(x + 4.0, y); } V operator+(const V& o) { return V(x + o.x, y); } V operator+(float k) { return V(x + k, y); } bool operator<(const V& o) { return x < o.x; } bool operator<(float k) { return x < k; } "
				       "float operator[](float i) { return i; } int operator[](const string& s) { return 7; } }" + heir,
			};
			agree_everywhere(R"(
				import "frames.jai";
				string go(const V& a, W w, shared_ptr<V> h, int k) {
					string o = ""; V s = V(); array<V> vs = [V(1.5, 2.0), V(0.5, 3.0)];
					for (int i = 0; i < 3; ++i) {
						V m = a * 0.5 - vs[i % 2] * a; V n = -a - w; V r = vs[i % 2] * k - (a * w - a) * 2.0; s += m; s += 0.5; vs[i % 2] += w; h += a; V t = h * vs[i % 2];
						o = `${m.x} ${m.y} ${n.x} ${n.y} ${r.x} ${r.y} ${t.x} ${s.x} ${(a * 1.5).x} ${a < w} ${a < 0.5} ${vs[i % 2] < k * 1.0} ${a[1]} ${a["pq"]}`;
					}
					return o;
				}
				string run(int n) {
					string o = "";
					for (int k = 0; k < n; ++k) {
						if (k % 4 == 3) { bring((k / 4 + 1) % 3); }
						V a = V(k * 0.5, 1.0); W w; o += `${go(a, w, make_shared<V>(1.0, 2.0), k)}\n`;
					}
					return o;
				}
				run(36);
			)");
		});

		test("an_operator_of_several_is_a_copied_body", [this]() {
			listings bodies = agree_everywhere(R"(
				class V { float x = 1.0; float y = 2.0; V& operator+=(const V& o) { x += o.x; y += o.y; return this; } V& operator+=(float k) { x += k; y += k; return this; }
					bool operator<(const V& o) { return x < o.x; } bool operator<(float k) { return x < k; } float operator*(const V& o) { return x * o.x + y * o.y; } float operator*(float k) { return x * k; } }
				float go(int n) { float s = 0.0; V a; V b; for (int i = 0; i < n; ++i) { a += b; a += 0.5; if (a < b) { s += 1.0; } if (b < 0.5) { s += 2.0; } s += a * b + a * 0.5; } return s; }
				string run() { return `${go(40)}`; }
				run();
			)");
			const std::string& go = bodies["go"];
			const std::string passes = go.substr(0, go.find("kind exits"));
			check_true(!passes.empty() && passes.find("CLASS_OPERATOR") == std::string::npos && passes.find("CALL_") == std::string::npos && passes.find(" stack BINARY") == std::string::npos, passes);
		});

		test("a_call_whose_arguments_run_no_code_has_no_probe", [this]() {
			for (const char* call : { "small(i + 1, F[i % 4] * 2.0)", "large(i + 1, F[i % 4])", "ns::small2(i * 2, x + 1.0)", "M::st(i + 1, x)", "K(i + 1).v", "o.all(i)", "large(i > 2 ? i : 2, math::sqrt(x))" }) {
				listings bodies = agree_everywhere(std::string(R"(
					array<float> F = [0.5, 1.5, 2.5, 3.5]; class K { float v = 0.0; K(int a) { v = a * 0.5; } }
					float small(int a, float b) { return a * b; } float large(int a, float b) { float t = 0.0; for (int j = 0; j < 2; ++j) { t += a * b; } return t; } namespace ns { float small2(int a, float b) { return a - b; } }
					class M { int w = 3; static float st(int a, float b) { return a + b; } float own(int a) { return a * 1.5; } float all(int a) { return own(a * w + 1); } }
					float go(int n) { M o; float s = 0.0; for (int i = 0; i < n; ++i) { float x = i * 0.5; s += )") + call + R"(; } return s; }
					string run() { M o; return `${go(40)} ${o.all(2)}`; }
					run();
				)");
				const std::string listing = bodies["go"] + bodies["all"];
				check_true(!bodies["go"].empty() && !bodies["all"].empty() && listing.find("\tPROBE_CALLEE") == std::string::npos && listing.find("GUARD_PROBE") == std::string::npos, std::string(call) + ": " + listing);   // an exit's is EXTENDED stack
			}
		});

		// a return releases the registers that may own a value, wherever they stand: the first, with numbers between them, under a slot's second name
		test("what_a_frame_owns_goes_at_its_return_last_first_wherever_it_returns", [this]() {
			agree_everywhere(R"(
				string gone = ""; class Tell { string name; Tell(string n) { name = n; } ~Tell() { gone += name + ";"; } }
				Tell made(string n) { return Tell(n); }
				int in_switch(var k) { Tell first("first"); int a = 1; float b = 2.0; int c = 3;
					switch (k) { case 1: { Tell inner("inner"); return a + c; } case "two": { shared_ptr<Tell> held = make_shared<Tell>("held"); a += 5; return a; } default: break; }
					Tell last("last"); return int(b); }
				class First { int own = 1;   // a function's result lands on its first argument, a method's below it
					int object(Tell t, int n) { int k = n; for (int j = 0; j < 2; ++j) { k += own; } return k; } int any(var t, int n) { int k = n; for (int j = 0; j < 2; ++j) { k += own; } return k; }
					int handle(shared_ptr<Tell> t, int n) { int k = n; for (int j = 0; j < 2; ++j) { k += own; } return k; } }
				string subject(string a, bool more) { switch (a + "!") { case "u!": { return more ? a + "1" : a; } default: return a + "d"; } }
				int in_range(array<shared_ptr<Tell>> many) { int n = 0; for (const auto& t : many) { string s = t->name; n += s.size(); if (n > 3) { return n; } } return -1; }
				int deep(int n) { string s = `x${n}`; if (n == 0) { return s.size(); } int got = deep(n - 1); return got + s.size(); }
				void early(int n) { Tell t(`t${n}`); if (n > 1) { return; } int z = n; Tell u("u"); }
				int raising(int n) { Tell t("raised"); int k = 1; if (n > 0) { throw "no"; } return k; }
				int in_var(int n) { var x = 5; if (n > 1) { x = made("var"); } int k = 2; if (n > 2) { x = "text"; } return k; }
				int second_name(int n) { { string s = `s${n}`; n += s.size(); } { int k = n; n += k; } { Tell t("block"); n += 1; if (n > 6) { return n; } } return n; }
				int by_reference(string& s, const string& t, int n) { s += t; string own = s; return own.size() + n; }
				class Rows { array<string> xs = ["one", "three"]; string& at(int i) { string pad = `p${i}`; return xs[i]; } }
				string go() { string o = "";
					for (int i = 0; i < 4; ++i) {
						o += `${in_switch(1)} ${in_switch("two")} ${in_switch(i)} ${subject("u", true)} ${subject("u", false)} ${subject("q", true)} `;
						array<shared_ptr<Tell>> many = [make_shared<Tell>("ab"), make_shared<Tell>("cde"), make_shared<Tell>("f")];
						o += `${in_range(many)} ${deep(12)} `; early(1); early(2);
						try { raising(0); raising(1); } catch (string e) { o += e; }
						First f; o += `${f.object(made("given"), i)} ${gone} ${f.any(made("a var's"), i)} ${gone} `;
						for (int k = 0; k < 3; ++k) { o += `${f.handle(make_shared<Tell>("handle"), k)} ${gone} `; }
						o += `${in_var(1)} ${in_var(2)} ${in_var(3)} ${second_name(1)} ${second_name(4)} `;
						string s = "s"; string t = "tt"; o += `${by_reference(s, t, i)} ${s} `;
						Rows r; r.at(1) = "changed"; r.at(0) += "!"; o += `${r.xs} ${gone}\n`; gone = "";
					}
					return o; }
				go();
			)");
		});

		// a callee that is none raises ahead of what its arguments would, and neither leaves anything behind
		test("a_missing_callee_raises_ahead_of_its_arguments", [this]() {
			agree_everywhere(R"(
				[[warn_mode]];
				array<int> xs = [1, 2]; int five = 5; int two(int a, int b) { return a * b; } int sum(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a + b; } return t; }
				class K { int v = 3; array<int> own = [1]; int here(int a, int b) { return a + b; }
					string go(int i, int w) { try {
						if (w == 0) { return `${nope(own[i + 7], v / (i - i))}`; } if (w == 1) { return `${here(own[i + 7], 1)}`; } if (w == 2) { return `${here(1, v / (i - i))}`; } if (w == 3) { return `${five(v / (i - i))}`; }
						return `${here(own[i], v / 2)}`; } catch (e) { return `${e} ${e.line}`; } } }
				string part(int i, int w) { var g = 5; var h = two; try {
						if (w == 0) { return `${nope(xs[i + 5])}`; } if (w == 1) { return `${five(xs[i + 5])}`; } if (w == 2) { return `${five(1 / (i - i))}`; } if (w == 3) { return `${nope(i, i + 1)}`; } if (w == 4) { return `${g(xs[i + 5])}`; }
						if (w == 5) { return `${two(two(xs[i + 5], 1), nope(xs[9]))}`; } if (w == 6) { return `${two(1, two(2, nope(xs[9])))}`; } if (w == 7) { return `${two(xs[i + 5], nope(1))}`; } if (w == 8) { return `${sum(xs[i], 7 / (i - i))}`; } if (w == 9) { return `${h(xs[i], 7 / (i - i))}`; }
						if (w == 10) { return `${sum(sum(xs[i], i + 1), xs[i + 1 + 1])}`; } if (w == 11) { return `${two(
							xs[i],
							xs[i + 9])}`; }
						return `${two(xs[i], i + 1)} ${sum(xs[i], i + 1)} ${h(xs[i], i + 1)}`; } catch (e) { return `${e} ${e.line}`; } }
				string run() { string o = ""; K k; for (int t = 0; t < 4; ++t) { for (int w = 0; w < 13; ++w) { o += part(0, w) + ";"; } for (int w = 0; w < 5; ++w) { o += k.go(0, w) + ";"; } } return o; }
				run();
			)");
		});

		// one unit, as only a run of its own unit gives a variable another type: the frame leaves the registers between the callee's name and its call
		test("an_argument_that_leaves_the_registers_finds_its_callee_still", [this]() {
			for (const char* later : { "int f(float a, int b) { return int(a * 10) + b; }", "int f(var a, int b) { for (int j = 0; j < 2; ++j) { b += int(a * 4); } return b; }", "int f(int a, float b) { return 7; } int f(float a, int b) { return 8; }", "int missing = 0;" }) {
				const std::string source = R"(
					[[warn_mode]];
					int k = 1; array<int> xs = [3, 4, 5];
					int f(int a, int b) { return a * 100 + b; } int big(int a, int b) { int t = 0; for (int j = 0; j < 2; ++j) { t += a * 10 + b; } return t; }
					void reload() { rerun("[[warn_mode]]; float k = 2.5; array<int> xs = [3, 4, 5]; int big(int a, int b) { return a - b; } )" + std::string(later) + R"("); }
					string go() { string o = ""; for (int i = 0; i < 8; ++i) { if (i == 5) { reload(); } try { o += `${f(k + 1, xs[i % 3])} ${big(f(k * 2, i), 1)} ${big(xs[i % 3], big(i, k + 1))};`; } catch (e) { o += `<${e}>`; } } return o; }
				)";
				std::string expected;
				for (int way = -2; way < 4; ++way) {
					const auto e = make(way, nullptr);
					e->jaibite_cache(false);
					e->add_function("rerun", [host = e.get()](const std::string& a_text) { host->execute_file_source("frames_kinds.jai", a_text); });
					e->execute_file_source("frames_kinds.jai", source);
					const std::string given = e->execute("go() + go();").as_string();
					if (way == -2) { expected = given; }
					check_eq(expected, given, "way " + std::to_string(way) + ": " + later);
				}
			}
		});

		test("a_chosen_value_is_written_where_it_goes", [this]() {
			const std::string listing = agree_everywhere(R"(
				float go(float h, float d, float best) { h = h < 0.0 ? 0.0 : (h > 1.0 ? 1.0 : h); best = d < best ? d : best; int n = h > 0.5 ? 1 : 0; return best > h ? best : (n > 0 ? h - d : d); }
				string run() { string o = ""; for (int i = 0; i < 9; ++i) { o += `${go(i * 0.3 - 0.5, 2.0 - i * 0.25, 1.0)};`; } return o; }
				run();
			)")["go"];
			check_true(!listing.empty() && listing.find("MOV_S t") == std::string::npos, listing);
			agree_everywhere(R"(
				[[warn_mode]];
				array<int> xs = [4, 5, 6]; array<float> fs = [0.5, 1.5, 2.5]; int calls = 0;
				int note(int v) { calls += 1; return v * 2; }
				float clamp(float h) { h = h < 0.0 ? 0.0 : (h > 1.0 ? 1.0 : h); return h; }
				int top(int a, int b) { return a > b ? a : b; }
				float mixed(int a, float b, bool c) { return c ? a : b; }
				string word(int n) { return n == 0 ? "none" : (n == 1 ? "one" : "many"); }
				var either(int n) { return n % 2 == 0 ? xs[0] : n; }
				int both(int a, int b, int x) { x = a > b ? (a > 5 ? 1 : x + 1) : (b > 3 ? x : x - 1); return x; }
				int old(int n) { int x = n; int y = x + (x = n > 2 ? x * 2 : 7) + x; x = n > 1 ? x : y; return x * 100 + y; }
				int later(int n) { int x = 1; int y = 2; x = n > 1 ? y : x; y = n > 2 ? x + y : note(y); return x * 10 + y; }
				float widen(int i, bool c) { float f = c ? i : 2; f = c ? f : i; float g = c ? fs[i % 3] : i; return f + g * 10.0; }
				bool sign(int a, int b, bool c) { bool q = c ? a < b : b < a; q = q ? a != 3 : c; bool r = a > 1 && b > 1; r = r || (c ? q : !q); return r == q; }
				string caught(int i, int z) { int x = 9; float f = 0.25; string o = ""; try { x = i > 1 ? xs[i] : i; f = i > 0 ? fs[i + 1] : 1.0; x = i > 0 ? x : 7 / z; } catch (e) { o = `${e} ${e.line}`; } return `${x} ${f} ${o}`; }
				string into(var v, int k) { try { int n = k > 0 ? v : 3; n = k > 1 ? n : v; float f = k > 1 ? v : 0.5; return `${n} ${f}`; } catch (e) { return `${e}`; } }
				int turns(int n) { int s = 0; for (int i = 0; i < n; ++i) { int d = i % 3 == 0 ? 1 : i; if (d == 4) { continue; } s = s > 20 ? s - d : s + d; int w = 0; while (w < 3) { w = w == 1 ? 3 : w + 1; } s += w; if (s == 1000) { break; } } return s; }
				int infer(int n) { auto a = n > 1 ? 5 : 6; var v = n > 1 ? 1 : 2; v = n > 2 ? v + 1 : v; const int c = n > 0 ? a : 8; return a * 100 + v * 10 + c; }
				class C { int w = 4; float h = 0.5; int m(int a) { w = a > 2 ? a : w; int l = a > 1 ? w : a; h = l > 2 ? h : l; return a > 3 ? l : w; } static int st(int a) { return a > 2 ? a : -a; } }
				string run() {
					string o = ""; C k;
					for (int i = 0; i < 6; ++i) {
						o += `${clamp(i * 0.4 - 0.5)} ${top(i, 3)} ${mixed(i, 0.5, i > 2)} ${word(i)} ${either(i)} ${both(i, 3, 40)} ${both(i + 3, 4, 50)} ${old(i)} ${later(i)} ${widen(i, i > 2)} ${sign(i, 3, i > 1)} ${caught(i, 0)} ${into(i, i)} ${turns(i * 3)} ${infer(i)} ${k.m(i)} ${k.h} ${C::st(i)} ${calls};`;
						o += into("a", i) + into(2.75, i) + into(true, i) + into([1], i) + "\n";
					}
					return o;
				}
				run() + run();
			)");
		});

		test("a_number_beside_a_count_stays_in_its_local", [this]() {
			const std::string listing = agree_everywhere(R"(
				class Bag { int n = 0; int asked = 0; int size() { asked += 1; if (n > 3) { throw "full"; } return n; } bool empty() { return n == 0; } }
				class Holder { array<int> xs = [1, 2, 3]; int total() { int t = 0; for (int i = 0; i < xs.size(); ++i) { t += xs[i] * i; } return t; } }
				int over(array<int> xs) { int t = 0; for (int i = 0; i < xs.size(); ++i) { t += xs[i]; } return t; }
				int grown(array<int>& xs) { int t = 0; for (int i = 0; i < xs.size(); ++i) { if (xs.size() < 6) { xs.push(i); } t += i; } return t; }
				int letters(string s) { int t = 0; for (int i = 0; i < s.size(); ++i) { t += i + s.size(); } return t; }
				int pairs(map<string, int> m) { int t = 0; for (int i = 0; i < m.size(); ++i) { t += i - m.size(); } return t; }
				int any(var v) { int t = 0; for (int i = 0; i < v.size(); ++i) { t += i + 10; } return t; }
				int held(var v, int x) { return x * 100 + (x + v.size()) - (v.empty() ? x : -x); }
				float mixed(array<int> xs, float f, bool b) { return f + xs.size() + (b == xs.empty() ? 1.0 : 2.0); }
				class Told { var f; int size() { f(); return 1; } }
				int told(bool as_var) { int x = 5; Told t; t.f = [&x]() { x = 50; }; if (as_var) { var v = t; return x + v.size() * 1000 + x; } return x + t.size() * 1000 + x; }
				string run() {
					Bag b; b.n = 3; Holder h; array<int> g = [1, 2]; string o = `${over([4, 5, 6])} ${over([])} ${grown(g)} ${g.size()} ${letters("abcd")} ${letters("")} ${pairs({"a": 1, "b": 2})} ${h.total()}`;
					o += ` ${any([1, 2, 3])} ${any("wxyz")} ${any(b)} ${b.asked} ${any({"k": 1})} ${held(b, 7)} ${held([1], 2)} ${held("", 3)} ${mixed([1, 2], 0.5, false)} ${mixed([], 0.5, true)}`;
					b.n = 4;
					try { any(b); } catch (e) { o += ` ${e}`; }
					try { held(b, 9); } catch (e) { o += ` ${e}`; }
					try { any(5); } catch (e) { o += ` ${e}`; }
					try { held(null, 5); } catch (e) { o += ` ${e}`; }
					return o + ` ${told(true)} ${told(false)}`;
				}
				run() + run();
			)")["over"];
			check_true(!listing.empty() && listing.find("MOV_S t") == std::string::npos, listing);
		});

		// its body finds a name as a lambda written there does, so the function around it keeps no environment and its own fields stay bound
		test("a_parallel_loop_leaves_the_function_around_it_as_it_is", [this]() {
			std::ofstream(jai::foundry::test_temp_directory() / "given.jai") << "int given = 30;\nint twice_given(int v) { return v * 2; }\n";
			const std::string source = R"(
				int k = 1000; int only = 7; int plain(int v) { return v + 1; } int k_of() { return 4; }
				class Base { protected: int far = 3; public: array<int> ys = [1, 2, 3, 4, 5]; int own_far() { parallel_for (auto& y : ys) { y = y + far; } return ys[0]; } }
				class H : Base {
					int k = 2; array<int> own = [1, 2, 3, 4, 5, 6]; private: float f = 0.5; public: static int shared = 6; map<string, int> m = {"a": 1};
					string named(array<int> xs, int n) { int k = 5; for (int i = 0; i < n; ++i) { parallel_for (auto& x : xs) { x = (x + k) % 97; } this.k += 1; k += this.k; } return `${xs} ${k} ${this.k}`; }
					string fields(int n) { int s = 0; for (int i = 0; i < n; ++i) { parallel_for (auto& x : own) { x = (x * k + only) % 101; } for (int j = 0; j < 6; ++j) { s += own[j] * k; } k = s % 5 + 1; f += k * 0.5; } return `${s} ${own} ${k} ${f}`; }
					string counted(int n) { array<float> r = [0.0, 0.0, 0.0, 0.0]; for (int i = 0; i < n; ++i) { parallel_for (int j = 0; j < 4; ++j) { own[j] = own[j] + k; r[j] = r[j] + f * far + shared; } k += own[1] % 3; } return `${own} ${r} ${k}`; }
					string nested(int n) { int helper(int v) { return v * 2; } int s = 0; for (int i = 0; i < n; ++i) { parallel_for (auto& x : own) { x = plain(x) + k; } s += helper(own[i % 6]) + k; k += 1; } return `${s} ${own}`; }
					string calls_nested() { int helper(int v) { return v * 2; } parallel_for (auto& x : own) { x = helper(x); } return `${own}`; }
					string included(string file, int n) { include (file); int s = 0; for (int i = 0; i < n; ++i) { parallel_for (auto& x : own) { x = x + given + k; } s += own[i % 6] + given; k += 1; } return `${s} ${own}`; }
					string writes() { parallel_for (auto& x : own) { k = x; } return "written"; }
					string names_method() { parallel_for (auto& x : own) { x = plus(x); } return "called"; }
					string whole() { parallel_for (auto& x : own) { x = this.k; } return "this"; }
					int plus(int v) { return v + k; }
					string never(bool go) { int s = 0; if (go) { parallel_for (auto& x : own) { x += k; } } for (int i = 0; i < 12; ++i) { s += own[i % 6] * k; own[i % 6] += s % 7; m["a"] += s; } return `${s} ${own} ${m["a"]}`; }
					string made(int n) { var g = [=](int v) { return v + k; }; int s = 0; for (int i = 0; i < n; ++i) { parallel_for (auto& x : own) { x += k; } s += g(own[0]); k += 1; } return `${s}`; }
					static string st(array<int> xs) { int s = 0; parallel_for (auto& x : xs) { x = x * shared + k_of(); } for (int i = 0; i < 3; ++i) { s += shared * xs[i]; } return `${xs} ${s}`; }
				}
				class D : H { int pad = 9; string both(int n) { string o = fields(n); parallel_for (auto& x : own) { x += pad + k; } return o + `${own}`; } }
				namespace ns { int k = 11; string f(array<int> xs) { parallel_for (auto& x : xs) { x = x + k; } return `${xs}`; } class N { int q = 1; string g(array<int> xs) { parallel_for (auto& x : xs) { x = x + k + q; } return `${xs}`; } } }
				string free_one(array<int> xs, int n) { int s = 0; for (int i = 0; i < n; ++i) { parallel_for (auto& x : xs) { x = (x + k) % 89; } s += xs[0]; } return `${s} ${xs}`; }
				string held(function<string()> f) { try { return f(); } catch (e) { return `${e}`; } }
				string run() {
					string o = "";
					for (int t = 0; t < 2; ++t) {
						D d; H h;
						array<function<string()>> all = [
							[&]() { return h.named([1, 2, 3, 4], 5); }, [&]() { return h.fields(5); }, [&]() { return h.counted(4); }, [&]() { return h.nested(4); }, [&]() { return h.calls_nested(); },
							[&]() { return h.included("given.jai", 4); }, [&]() { return h.writes(); }, [&]() { return h.names_method(); }, [&]() { return h.whole(); }, [&]() { return h.never(false); },
							[&]() { return h.never(true); }, [&]() { return h.made(3); }, [&]() { return H::st([1, 2, 3]); }, [&]() { return `${h.own_far()} ${d.own_far()}`; }, [&]() { return d.both(3); },
							[&]() { return d.counted(3); }, [&]() { return d.named([5, 6, 7], 3); }, [&]() { return ns::f([1, 2, 3]); }, [&]() { ns::N n; return n.g([1, 2, 3]); }, [&]() { return free_one([1, 2, 3], 4); }];
						for (auto& f : all) { o += held(f) + "\n"; }
					}
					return o;
				}
				run();
			)";
			for (const size_t workers : { size_t(1), size_t(4) }) {
				workers_ = workers;
				agree_everywhere(source);
			}
			workers_ = 1;
			const auto e = make(static_cast<int>(loops::never), nullptr);
			workers_ = 0;
			std::map<std::string, bool> keeps;   // a function's name -> its frame has an environment
			e->disassembly_sink([&keeps](const std::string&, const std::string& a_manifest) {
				if (a_manifest.empty()) { return; }
				const size_t name = a_manifest.find(" name=") + 6;
				keeps[a_manifest.substr(name, a_manifest.find(' ', name) - name)] = a_manifest.find(" frame_env=1") < a_manifest.find('\n');
			});
			e->execute(source);
			for (const char* bound : { "own_far", "named", "fields", "counted", "never", "made", "both", "f", "g", "free_one" }) { check_true(keeps.count(bound) && !keeps[bound], bound); }
			for (const char* unbound : { "nested", "calls_nested", "included" }) { check_true(keeps[unbound], unbound); }
		});

		// a class another file declares gives its fields' kinds to the bodies that read them, as one of the same file does, and a reload that retypes them is met at the read
		test("the_fields_of_another_files_class_are_typed", [this]() {
			texts_ = {
				"class P { int hp = 3; float px = 1.5; array<int> ammo = [1, 2, 3]; } class H { int k = 2; P at; shared_ptr<P> held = null; array<P> many = [P(), P()]; H() { held = make_shared<P>(); } } H G;",
				"class P { float hp = 3; float px = 1.5; array<float> ammo = [1, 2, 3]; } class H { float k = 2; P at; shared_ptr<P> held = null; array<P> many = [P(), P()]; H() { held = make_shared<P>(); } } H G;",
				"class P { string pad = \"p\"; array<var> ammo = [1, 2.5, 3]; float px = 0.5; var hp = 3; } class Low { int low = 1; } class H : Low { array<P> many = [P(), P()]; shared_ptr<P> held = null; P at; var k = 2; H() { held = make_shared<P>(); } } H G;",
				"class P { int real = 4; float px = 1.5; array<int> ammo = [1, 2, 3]; int _get_hp() { return real; } void _set_hp(int x) { real = x; } } class H { P at; shared_ptr<P> held = null; array<P> many = [P(), P()]; H() { held = make_shared<P>(); } float half = 1.25; float _get_k() { return half * 2; } void _set_k(float x) { half = x * 0.5; } } H G;",
			};
			const std::string far = R"([[warn_mode]];
				import "frames.jai";
				class Far { H v; shared_ptr<H> s = null; Far() { s = make_shared<H>(); }
					float one(int n) { float t = 0.0; for (int i = 0; i < n; ++i) { t += v.k * i + s.k; } return t; }
					float two(int n) { float t = 0.0; for (int i = 0; i < n; ++i) { t += v.at.hp * i + s.held.hp + G.at.hp + v.many[i & 1].hp; } return t; }
					float elements(int n) { auto& a = s.at.ammo; float t = 0.0; for (int i = 0; i < n; ++i) { t += a[i % 3] * i + v.at.ammo[i % 3]; } return t; }
					float locals(int n) { auto k = s.k; auto p = s.held; float t = 0.0; for (int i = 0; i < n; ++i) { t += k * i + p.hp; } return t; }
					string go(int n) { string o = ""; float t = 0.0; auto k = s.k; for (int i = 0; i < n; ++i) { t += v.k * i + s.held.hp * 0.5 + G.at.hp + v.many[i & 1].hp * k + s.at.ammo[i % 3] * 2; v.k = v.k + 1; s.held.hp += i; o += `${v.k} ${s.held.hp} ${t} `; if (i % 4 == 3) { bring((i / 4 + 1) % 4); } } return o; } }
			)";
			listings bodies = agree_everywhere(far + "string run() { Far f; return `${f.one(9)} ${f.two(9)} ${f.elements(9)} ${f.locals(9)}`; } run();");
			for (const char* name : { "one", "two", "elements", "locals" }) { check_true(!bodies[name].empty() && bodies[name].find("_VV ") == std::string::npos, std::string(name) + bodies[name]); }
			agree_everywhere(far + "string run() { string o = \"\"; { Far f; o += f.go(20); } { Far f; o += `${f.one(9)} ${f.two(9)} ${f.elements(9)} ${f.locals(9)} ` + f.go(18); } return o; } run();");
		});

		test("a_reload_moves_the_fields_between_two_parallel_loops", [this]() {
			const std::string go = "string go(int n) { string o = \"\"; for (int i = 0; i < n; ++i) { parallel_for (auto& x : own) { x = (x * k + step) % 101; } if (i % 3 == 1) { bring((i / 3 + 1) % 4); } parallel_for (int j = 0; j < 4; ++j) { own[j] = own[j] + k; } for (int j = 0; j < 4; ++j) { k = (k + own[j]) % 7 + 2; } o += `${own} ${k} ${step};`; } return o; }";
			texts_ = {
				"class H { int k = 2; int step = 3; array<int> own = [1, 2, 3, 4]; " + go + " }",
				"class H { string pad = \"p\"; array<int> own = [1, 2, 3, 4]; float wide = 0.5; int step = 3; int k = 2; " + go + " }",
				"class Under { int low = 1; } class H : Under { int step = 3; int k = 2; array<int> own = [1, 2, 3, 4]; " + go + " }",
				"int step = 50; class H { static int step = 5; array<int> own = [1, 2, 3, 4]; int k = 2; " + go + " }",
			};
			for (const size_t workers : { size_t(1), size_t(4) }) {
				workers_ = workers;
				agree_everywhere(R"(
					import "frames.jai";
					string run() { H h; string o = h.go(3) + h.go(14); H g; return o + g.go(14); }
					run();
				)");
			}
			workers_ = 0;
		});

		test("a_static_local_leaves_the_others_numbers", [this]() {
			const listings bodies = agree_everywhere(R"([[warn_mode]];
				int SCALE = 3; int bump() { static int n = 10; n += 1; return n; }
				class A {
					array<int> xs = [4, 9, 2, 7]; int bias = 1;
					int go(int n) { int s = 0; static int calls = 0; calls += 1; for (int i = 0; i < n; ++i) { s = (s + xs[i % 4] * bias + SCALE) & 65535; } return s * 10 + calls; }
					string kinds(int n) { float t = 0.5; static float f = 1; static string w = "w"; static array<int> kept = [1, 2]; static var v = 1; static auto a = bump(); int s = 0;
						for (int i = 0; i < n; ++i) { f = f * 0.5 + i; t += f; kept[i % 2] += i; s += kept[i % 2] - a; v = i % 3 == 0 ? i : `${i}`; } w += "x"; kept.push(s); return `${t} ${f} ${w} ${kept} ${v} ${a} ${s}`; }
					int scopes(int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i % 2 == 0) { static int even = 100; even += i; s += even; } else { int odd = i * 2; s += odd; } { static int each = bump(); s += each; each += 1; } { int plain = i; s += plain; } } return s; }
					int again(int n) { static int deep = 0; int own = n * 2; if (n > 0) { deep += 1; own += again(n - 1); } for (int i = 0; i < 3; ++i) { own += deep + i; } return own; }
					int caught(int n) { int s = 0; static int raised = 0; for (int i = 0; i < n; ++i) { try { s += xs[i]; } catch (e) { raised += 1; s -= raised; } } return s; }
					int lent(int n) { static int out = 0; int mine = 1; auto add = [&](int v) { out += v; mine += v; }; int s = 0; for (int i = 0; i < n; ++i) { add(i); s += out + mine; } return s; }
					int first(int n) { int s = 0; for (int i = 0; i < n; ++i) { static int once = i + 5; s += once; int k = i; s += k * once; } return s; }
					static int shared(int n) { static int mark = 1; int s = 0; for (int i = 0; i < n; ++i) { s += mark * i; mark = s % 7; } return s; }
				}
				class B : A { int go(int n) override { static int calls = 50; calls += 2; int s = 0; for (int i = 0; i < n; ++i) { s += calls + i; } return s + super::go(n); } }
				string run() { string o = ""; A a; B b; for (int t = 0; t < 6; ++t) { o += `${a.go(30)} ${b.go(20)} ${a.kinds(9)} ${a.scopes(7)} ${a.again(4)} ${a.caught(6)} ${a.lent(5)} ${a.first(6)} ${A::shared(9)} ${bump()}\n`; } return o; }
				run();
			)");
			for (const char* name : { "scopes", "again", "caught", "first", "shared" }) { check_true(bodies.count(name) && bodies.at(name).find("CMP_JMP_") != std::string::npos && bodies.at(name).find("CMP_JMP_VV") == std::string::npos, name + (bodies.count(name) ? bodies.at(name) : std::string())); }
		});

		// the container of a[i] or a[i] = v whose index runs no code stays where it lives: no register holds it, and what its read raises comes ahead of what the index raises
		// (an index through a T& parameter may run a host's getter: its container is held ahead)
		test("a_container_is_read_at_its_subscript", [this]() {
			const listings bodies = agree_everywhere(R"([[warn_mode]];
				class K { int v = 0; K(int x) { v = x; } int operator*(int o) { G = [70, 71, 72, 73, 74, 75]; return v * o; } int operator[](int i) { return v + i; } bool operator<(const K& o) { return v < o.v; } }
				array<int> G = [10, 11, 12, 13, 14, 15]; array<int> ys = [3, 1, 2, 0]; array<float> fs = [0.5, 1.5, 2.5, 3.5]; var vs = [1, 2.5, "a", null, K(2), true]; string word = "letters";
				map<string, int> ages = {"a": 1, "bb": 2}; map<int, string> names = {1: "one", 2: "two"}; array<array<int>> rows = [[1, 2, 3, 4], [5, 6, 7, 8]]; array<K> ks = [K(1), K(2), K(3)];
				namespace ns { array<int> kept = [20, 21, 22, 23]; extern array<int> gone; } extern array<int> later; enum Way { UP, DOWN }
				class S { static array<int> st = [30, 31, 32, 33]; array<int> own = [40, 41, 42, 43]; array<int> pick = [2, 0, 3, 1]; int k = 2; map<int, int> m = {0: 5, 2: 6}; array<float> wide = [0.25, 0.75, 1.25, 1.75]; string text = "abcd"; var any = [1, 2, 3, 4];
					int reads(array<int>& xs, array<int> at, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += xs[at[i % 4] % k + 1] * own[pick[i % 4]] + G[at[i % 4]] + ns::kept[pick[at[i % 4]]] - S::st[pick[i % 4] * k % 4] + st[at[3 - i % 4]]; } return s; }
					float floats(int n) { float t = 0.0; for (int i = 0; i < n; ++i) { t += wide[pick[pick[i % 4]]] * fs[pick[ys[i % 4]]]; wide[pick[i % 4]] = t * 0.5; fs[pick[ys[i % 4]]] += wide[ys[i % 4]]; } return t; }
					string others(int n) { string o = ""; for (int i = 0; i < n; ++i) { o += `${word[pick[i % 4]]}${text[pick[pick[i % 4]]]}${names[pick[i % 4] % 2 + 1]}${m[pick[pick[i % 4]] / 2 * 2]}${any[pick[i % 4]]}${ks[pick[i % 4] % 3].v}${rows[i % 2][pick[i % 4]]}${ages[i % 2 == 0 ? "a" : "bb"]}`; m[pick[i % 4] / 2 * 2] = i; any[pick[i % 4]] = o.size(); any[ys[i % 4]] = `${i}`; names[pick[i % 4] % 2 + 1] = `n${i}`; ks[pick[i % 4] % 3] = K(i); } return o; }
					int writes(array<int>& to, int n) { for (int i = 0; i < n; ++i) { to[pick[i % 4]] = own[ys[i % 4]] + i; own[pick[i % 4] / 2] = to[ys[i % 4]]; to[ys[i % 4]] += pick[i % 4]; own[pick[i % 4]]++; G[pick[i % 4] + 1] = i; ns::kept[pick[i % 4]] = G[ys[i % 4]]; st[ys[i % 4]] -= i; int q = (to[pick[i % 4]] = i * 3); to[0] += q; } return to[0] + to[1] * 2 + to[2] * 3 + to[3] * 4 + own[0] + own[3] + G[2] + ns::kept[1] + st[2]; }
				}
				string held(function<string()> f) { try { return f(); } catch (e) { return `${e} @${e.line}`; } }
				string dead(int way, int at, int z) {
					array<array<int>> gone = [[1, 2, 3], [4, 5, 6]]; auto& r = gone[0]; auto& q = gone[1]; int big = 1 << 62; var none = null; string o = "";
					if (way % 2 == 1) { gone.clear(); }
					switch (way / 2) {
					case 0: return `${r[ys[at]]}`;
					case 1: return `${r[big * at]}`;
					case 2: return `${r[7 % z]}`;
					case 3: return `${r[q[ys[at]]]}`;
					case 4: return `${ys[r[ys[at]]]}`;
					case 5: r[ys[at]] = 1; return `${r}`;
					case 6: r[z] = ys[at]; return `${r}`;
					case 7: r[ys[at]] += 1; return `${r}`;
					case 8: return `${none[ys[at]]}`;
					case 9: return `${r[z > 0 ? ys[at] : at]}`;
					case 10: return `${r[1 << (at * 40)]}`;
					case 11: return `${r[vs[at]]}`;
					case 12: return `${r[fs[at]]}`;
					case 13: return `${r[ys.size() - at]}`;
					case 14: return `${r[-ys[at]]}`;
					case 15: return `${math::max(r[ys[at]], q[0])}`;
					case 16: r[ys[at]] = q[ys[z]]; return `${r}`;
					case 17: r[at] = r[big * z] + r[ys[at]]; return `${r}`;
					case 18: return `${r[z < 1 && ys[at] > 0 ? 1 : 0]}`;
					case 19: return `${r[Way::DOWN] + r[at]}`;
					case 20: return `${later[ys[at]]}`;
					case 21: return `${ns::gone[ys[at] * 2]}`;
					case 22: later[ys[at]] = 4; return "set";
					case 23: return `${word[r[ys[at] % 3]]}${ages["bb"]}${names[r[ys[at]]]}`;
					}
					return "none";
				}
				string moved(int i) {
					array<int> xs = [0, 1, 2, 3]; auto& r = xs; K k = K(2); string o = `${G[k * 1]} ${G[vs[4] * 2]}`; G = [10, 11, 12, 13, 14, 15];
					o += ` ${xs[xs.pop()]}`; return o;
				}
				string popped() { array<int> xs = [0, 1, 2, 3]; auto& r = xs; string o = `${r[r[r.pop() - 1]]} ${r}`; r[r.pop() - 1] = 9; o += ` ${r} ${r[r.size() - 1]} ${G[xs[r.size() - 1] % 6]}`; return o; }
				string run() {
					string o = ""; S s; array<int> xs = [6, 7, 8, 9];
					for (int t = 0; t < 3; ++t) { o += `${s.reads(xs, ys, 9)} ${s.floats(7)} ${s.others(5)} ${s.writes(xs, 6)} ${xs} ${s.own}\n`; ks = [K(1), K(2), K(3)]; }
					for (int t = 0; t < 2; ++t) { for (int way = 0; way < 48; ++way) { for (int at = 0; at < 6; at += 2) { for (int z = 0; z < 2; ++z) { o += held([&]() { return dead(way, at, z); }) + ";"; } } o += "\n"; } }
					return o + held([&]() { return moved(1); }) + held([&]() { return popped(); });
				}
				run();
			)");
			for (const char* copied : { "DEREF_V ", "THIS_GET_V ", "GET_NAME " }) { check_true(bodies.count("reads") && body(bodies.at("reads")).find(copied) == std::string::npos, copied + (bodies.count("reads") ? bodies.at("reads") : std::string())); }
		});

		// a size in a method's arguments, of what a T& names, costs a text its direct call nowhere
		test("a_direct_call_beside_the_size_of_what_a_reference_names", [this]() {
			const listings bodies = agree_everywhere(R"(
				class N { string name = "abcd"; string head(string& s) { return name.substr(0, s.size() - 1); } }
				string cut(string& s) { return s.substr(0, s.size() - 1); }
				string run() { string s = "wxyz"; string o = ""; N n = N(); for (int i = 0; i < 3; ++i) { o += cut(s) + n.head(s); } return o; }
				run();
			)");
			for (const char* text : { "cut", "head" }) {
				check_true(bodies.count(text) && bodies.at(text).find(".substr(") != std::string::npos && bodies.at(text).find("CALL_METHOD") == std::string::npos, text + (bodies.count(text) ? bodies.at(text) : std::string()));
			}
		});

		// a method that removes runs no script, yet what a receiver or a container names may be the element it takes away
		test("a_removal_beside_a_reference_may_take_what_it_names", [this]() {
			agree_everywhere(R"([[warn_mode]];
				string held(function<string()> f) { try { return f(); } catch (e) { return `${e}`; } }
				string way(int w) {
					array<array<var>> rows = [[1, 2, 3], [4, 5, 6]]; auto& r = rows[1]; array<array<int>> gone = [[1, 2, 3], [1, 5, 6]]; auto& q = gone[1]; array<int> n = [5, 1]; auto& last = n[1]; array<int> xs = [7, 8, 9];
					array<string> ss = ["ab", "cd"]; auto& s = ss[1]; array<map<int, int>> ms = [{0: 1}, {1: 2}]; auto& m = ms[1]; map<int, array<var>> by = {0: [1], 1: [2, 3]}; auto& h = by[1];
					switch (w) {
					case 0: r.push(rows.pop()); return `${rows} ${rows.size()}`;
					case 1: rows[1].push(rows.pop()); return `${rows}`;
					case 2: return `${q[gone.pop()[0]]}`;
					case 3: q[gone.pop()[0]] = 9; return `${gone}`;
					case 4: q[gone.pop()[0]] += 9; return `${gone}`;
					case 5: return `${xs[n.pop()]}`;
					case 6: return `${last + n.pop()}`;
					case 7: return `${last - n.pop() * 2}`;
					case 8: return `${m[ms.pop()[1] - 1]}`;
					case 9: return `${s[ss.pop().size() - 2]}`;
					case 10: return `${gone[1][gone.pop()[0]]}`;
					case 11: return `${xs[xs.pop() - 8]}`;
					case 12: return `${xs[gone.pop()[0]]} ${xs}`;
					case 13: return `${r.contains(rows.pop())}`;
					case 14: return `${r.index_of(rows.pop())}`;
					case 15: xs[n.pop()] = n.size(); return `${xs}`;
					case 16: r.push(rows.remove(1)); return `${rows}`;
					case 17: return `${r.index_of(rows.erase(1))}`;
					case 18: return `${q[gone.remove_if([](var x) { return true; }) - 1]}`;
					case 19: q[gone.remove_if([](var x) { return true; }) - 1] = 9; return `${gone}`;
					case 20: h.push(by.erase(1)); return `${by}`;
					case 21: return `${h.index_of(by.remove(1))}`;
					}
					return "";
				}
				string run() { string o = ""; for (int t = 0; t < 3; ++t) { for (int w = 0; w < 22; ++w) { o += `${w}: ` + held([&]() { return way(w); }) + "\n"; } } return o; }
				run();
			)");
		});

		// a built-in call's receiver stays where it lives wherever its arguments run no code: no register holds it, and what its read raises comes ahead of what they raise
		test("a_name_over_an_element_names_the_next", [this]() {
			// T& x = a[i] bound at every pass, over a field's array too, whose name stays at the pass's end: the array grows, shrinks, is replaced, copied,
			// walked in parallel or let go by its owner, and the elements die where the interpreter's do
			const listings bodies = agree_everywhere(R"(
				string LOG = "";
				class K { int v = 0; array<int> xs = []; K(int a) { v = a; xs = [a, a + 1]; } ~K() { LOG += `~${v} `; } int sum() { int s = 0; for (int x : xs) { s += x; } return s + v; } }
				class D : K { int w = 9; D(int a) : K(a) {} }
				class G {
					array<array<int>> rows = [[1, 2], [3, 4], [5, 6], [7, 8]]; array<K> ks = [K(1), K(2), K(3), K(4)]; array<shared_ptr<K>> hs = [make_shared<K>(5), make_shared<K>(6), make_shared<K>(7), make_shared<K>(8)];
					array<int> is = [1, 2, 3, 4]; array<string> ss = ["a", "b", "c", "d"]; var any = [1, 2.5, "t", [7, 8]]; map<int, array<int>> m = {0: [1], 1: [2], 2: [3], 3: [4]};
					int walk(int n) { int s = 0; for (int y = 0; y < n; ++y) { auto& row = this.rows[y % 4]; row[0] += 1; s += row[0] * row[1]; } for (int y = 0; y < n; ++y) { auto& row = rows[y % 4]; row[1] += row[0] % 3; s += row[1]; } return s; }
					int objects(int n) { int s = 0; for (int y = 0; y < n; ++y) { auto& k = ks[y % 4]; k.v += y; s += k.sum(); auto& h = this.hs[y % 4]; h.v += 1; s += h.v; } return s; }
					string words(int n) { string o = ""; for (int y = 0; y < n; ++y) { auto& i = is[y % 4]; i += y; auto& t = ss[y % 4]; t += `${i}`; auto& a = any[y % 4]; o += `${t}${a} `; } return o; }
				}
				string grows(G& g) { int s = 0; for (int i = 0; i < 6; ++i) { auto& row = g.rows[i]; s += row[0]; g.rows.push([i, i * 2]); if (i == 3) { g.rows.erase(0); } s += g.rows.size(); } return `${s} ${g.rows}`; }
				string replaced(G& g) { LOG = ""; for (int i = 0; i < 4; ++i) { auto& k = g.ks[i % 2]; k.v += 10; if (i == 1) { g.ks = [K(20), K(21)]; LOG += "new "; } if (i == 2) { g.ks.pop(); LOG += "popped "; g.ks.push(K(30)); } } LOG += "end "; g.ks.clear(); LOG += "clear "; return LOG; }
				string shapes(G& g, G& o) { int s = 0; for (int i = 0; i < 8; ++i) { auto& row = (i % 3 == 0 ? g : o).rows[i % 4]; row[0] += 1; s += row[0]; auto& same = i % 2 == 0 ? g.rows[0] : g.rows[1]; same[1] += 1; s += same[1]; } return `${s} ${g.rows} ${o.rows}`; }
				string captured(G& g) { array<function<int()>> fs = []; for (int i = 0; i < 4; ++i) { auto& row = g.rows[i]; fs.push([&]() { row[0] += 1; return row[0]; }); auto& alias = row; alias[1] = 0; } string s = ""; for (auto& f : fs) { s += `${f()} ${f()} `; } return s + `${g.rows}`; }
				string siblings(G& g) { int s = 0; for (int i = 0; i < 4; ++i) { { auto& row = g.rows[i]; s += row[0]; } { const array<int>& row = g.rows[3 - i]; s += row[1]; } { auto& k = g.ks[i]; s += k.v; } { int row = i; s += row; } { string row = "x"; s += row.size(); } } return to_string(s); }
				string outside(G& g) { string s = ""; for (int i = 2; i < 6; ++i) { try { auto& row = g.rows[i]; s += `${row} `; } catch (e) { s += `<${e.message}> `; } } for (int i = 1; i > -3; --i) { try { auto& row = g.rows[i]; s += `${row} `; } catch (e) { s += `<${e.message}> `; } } return s; }
				string typed(array<D>& ds, array<shared_ptr<K>>& hs) { int s = 0; for (int i = 0; i < 4; ++i) { K& k = ds[i % 2]; s += k.v; D& d = ds[i % 2]; s += d.w; const K& c = ds[0]; s += c.v; } for (int i = 0; i < 4; ++i) { auto& h = hs[i % 2]; if (i == 2) { h = make_shared<K>(40); } s += h.v * h.use_count(); } return to_string(s); }
				int leaf(G& g, int i) { auto& row = g.rows[i]; row[0] += 1; return row[0] + row[1]; }
				int leaves(G& g) { int s = 0; for (int i = 0; i < 12; ++i) { s += leaf(g, i % 4); auto& k = g.ks[i % 4]; s += k.v; } return s; }
				int deep(G& g, int n) { auto& row = g.rows[n % 4]; row[0] += 1; if (n == 0) { return row[0]; } int below = deep(g, n - 1); return below + row[0]; }
				string handed(G& g) { LOG = ""; auto h = make_shared<G>(); for (int i = 0; i < 3; ++i) { auto& k = h.ks[i]; k.v += 1; if (i == 1) { h = make_shared<G>(); LOG += "| "; } } h = null; LOG += "end"; return LOG; }
				string moved(G& g) { for (int i = 0; i < 4; ++i) { auto& row = g.rows[i]; row[0] = i; } array<array<int>> kept = g.rows; kept[0][0] = 99; g.rows[1].push(5); auto taken = g.rows; g.rows = []; taken[2][0] = 77; return `${kept} ${taken}`; }
				string across(G& g) { for (int i = 0; i < 4; ++i) { auto& r = g.rows[i]; r[0] += 1; } parallel_for (auto& r : g.rows) { r[0] *= 2; } for (int i = 0; i < 4; ++i) { auto& r = g.rows[i]; r[0] += 1; } return `${g.rows}`; }
				coroutine int steps(shared_ptr<G> g) { for (int i = 0; i < 4; ++i) { auto& row = g.rows[i]; row[0] += 1; yield row[0]; row[0] += 1; yield row[0]; } }
				string stepped() { auto g = make_shared<G>(); string s = ""; for (int x : steps(g)) { s += `${x} `; if (x == 5) { g.rows.push([1]); } } return s; }
				string all() {
					string o = "";
					{ G g; o += `${g.walk(10)} ${g.objects(9)} ${g.words(8)}\n`; }
					{ G g; o += grows(g) + "\n"; } { G g; o += replaced(g) + "\n"; } { G g; G h; o += shapes(g, h) + "\n"; } { G g; o += captured(g) + "\n"; } { G g; o += siblings(g) + "\n"; } { G g; o += outside(g) + "\n"; }
					{ G g; array<D> ds = [D(1), D(2)]; o += typed(ds, g.hs) + "\n"; } { G g; o += `${leaves(g)} ${deep(g, 9)}\n`; } { G g; o += handed(g) + "\n"; } { G g; o += moved(g) + "\n"; } { G g; o += across(g) + "\n"; }
					return o + stepped();
				}
				all();
			)");
			for (const char* walk : { "walk", "objects", "words" }) { check_true(bodies.count(walk) && bodies.at(walk).find(" names s") != std::string::npos, walk + (bodies.count(walk) ? bodies.at(walk) : std::string())); }
		});
		test("a_name_over_a_field_stands_from_pass_to_pass", [this]() {
			// T& x = o.f bound at every pass keeps its view where nothing else holds it: over another object, a destroyed one, a field retyped or replaced, a view a
			// closure took, a handle's object, a getter's class; objects die where the interpreter's do
			agree_everywhere(R"(string LOG = "";
				class C { int id = 0; array<int> held = [1, 2, 3]; int n = 5; string name = "x"; map<string, int> m = {"a": 1}; var any = 1; array<shared_ptr<C>> kids = []; C(int a) { id = a; } ~C() { LOG += `~${id} `; } }
				class D : C { int extra = 7; D(int a) : C(a) {} }
				string swap_before(int n) { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < n; ++i) { if (i > 0) { q = make_shared<C>(10 + i); LOG += "new "; } auto& h = q.held; h[0] += i; LOG += `${h[0]} `; } LOG += "end "; return LOG; }
				string swap_after(int n) { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < n; ++i) { auto& h = q.held; q = make_shared<C>(10 + i); LOG += "new "; h[0] += i; LOG += `${h[0]} `; } LOG += "end "; return LOG; }
				string scalar(int n) { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < n; ++i) { if (i > 0) { q = make_shared<C>(10 + i); LOG += "new "; } auto& v = q.n; v += i; LOG += `${v} `; } LOG += "end "; return LOG; }
				string text(int n) { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < n; ++i) { if (i > 0) { q = make_shared<C>(10 + i); LOG += "new "; } auto& v = q.name; v += `${i}`; LOG += `${v} `; } LOG += "end "; return LOG; }
				string mapped(int n) { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < n; ++i) { if (i > 0) { q = make_shared<C>(10 + i); LOG += "new "; } auto& v = q.m; v["a"] += i; LOG += `${v} `; } LOG += "end "; return LOG; }
				string null_it() { LOG = ""; auto q = make_shared<C>(1); for (int i = 0; i < 3; ++i) { try { auto& h = q.held; h.push(i); LOG += `${h} `; if (i == 1) { q = null; LOG += "gone "; } } catch (e) { LOG += `<${e.message}> `; } } LOG += "end "; return LOG; }
				string many() { LOG = ""; array<shared_ptr<C>> qs = [make_shared<C>(1), make_shared<D>(2), make_shared<C>(3)]; for (int i = 0; i < 9; ++i) { auto& h = qs[i % 3].held; h[1] += i; LOG += `${h[1]} `; if (i == 4) { qs[1] = make_shared<C>(20); LOG += "swapped "; } if (i == 6) { qs.pop(); LOG += "popped "; qs.push(make_shared<D>(30)); } } LOG += "end "; return LOG; }
				string kept() { LOG = ""; array<function<int()>> fs = []; { array<shared_ptr<C>> qs = [make_shared<C>(1), make_shared<C>(2)]; for (int i = 0; i < 4; ++i) { auto& h = qs[i % 2].held; fs.push([&]() { h[0] += 1; return h[0]; }); auto& again = h; again[2] = i; } } string s = ""; for (auto& f : fs) { s += `${f()} `; } fs = []; LOG += "end "; return s + LOG; }
				string anys(int n) { C c = C(1); C d = C(2); string s = ""; for (int i = 0; i < n + 2; ++i) { auto& v = c.any; if (i == 2) { v = "t"; } if (i == 4) { c.any = [1, 2]; } s += `${v} `; C& either = i % 2 == 0 ? c : d; auto& w = either.any; w = i; s += `${w} `; } return s; }
				C GC = C(80); shared_ptr<C> GH = make_shared<C>(81); array<int> GA = [1, 2]; var GV = [3, 4]; int GN = 5;
				string globals(int n) { string s = ""; for (int i = 0; i < n; ++i) { auto& a = GC.held; a[0] += i; auto& b = GH.held; b[1] += i; auto& g = GA; g[0] += 1; auto& v = GV; auto& k = GN; k += 1; s += `${a[0]} ${b[1]} ${g} ${v} ${GN} `; if (i == 1) { GA = [7, 8]; GV = "text"; GH = make_shared<C>(82); GN = 50; } if (i == 2) { GC = C(83); } } return s; }
				string walked(int n) { LOG = ""; array<shared_ptr<C>> qs = [make_shared<C>(1), make_shared<D>(2), make_shared<C>(3)]; array<C> cs = [C(4), C(5)]; map<int, shared_ptr<C>> ms = {1: qs[0], 2: qs[2]}; string s = ""; for (auto& q : qs) { auto& h = q.held; h[0] += 5; auto& k = q.n; k += 1; s += `${h[0]}${q.n} `; } for (auto& c : cs) { auto& h = c.held; h[1] += 1; s += `${h} `; } for (auto& [k, q] : ms) { auto& h = q.held; h.push(k); s += `${h} `; } for (int i = 0; i < n; ++i) { auto& c = cs[i % 2]; auto& h = c.held; h[2] += i; s += `${h[2]} `; if (i == 1) { cs.push(C(6)); cs.erase(0); } } return s; }
				string assigned(int n) { LOG = ""; C c = C(1); string s = ""; for (int i = 0; i < n; ++i) { auto& h = c.held; h[0] += 10; s += `${h[0]} `; c = C(90 + i); s += `${h[0]} `; c.held[0] = i; s += `${h[0]} `; } return s; }
				string captured(int n) { LOG = ""; array<function<int()>> fs = []; { C c = C(1); auto touch = [&]() { c.n += 1; return c.n; }; for (int i = 0; i < n; ++i) { auto& h = c.held; h[0] += touch(); if (i % 2 == 0) { fs.push([&]() { return h[0]; }); } } LOG += "scope "; } string s = ""; for (auto& f : fs) { try { s += `${f()} `; } catch (e) { s += `<${e.message}> `; } } fs = []; return s + LOG; }
				int through(C& p, int n) { int s = 0; for (int i = 0; i < n; ++i) { auto& h = p.held; h[i % 3] += 1; const int& k = p.n; s += h[0] + k; } return s; }
				string params(int n) { C c = C(1); D d = D(2); auto q = make_shared<C>(3); array<C> cs = [C(4)]; return `${through(c, n)} ${through(d, n)} ${through(q, n)} ${through(cs[0], n)} ${through(c, n)} ${c.held} ${d.held} ${q.held} ${cs[0].held}`; }
				class E { shared_ptr<C> own = make_shared<C>(7); shared_ptr<C> other = null; C part = C(8); int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { C& c = own; c.n += 1; C& p = part; p.n += 2; auto& h = own; if (i == 2) { h = make_shared<C>(9); } s = s * 2 + own.n + part.n + c.n; } return s; } }
				string handles(int n) { E e; string s = `${e.walk(n)} `; for (int i = 0; i < n; ++i) { C& c = e.own; c.n += 1; auto& h = e.own; if (i == 1) { h = make_shared<C>(10); } s += `${c.n} ${e.own.n} `; try { C& o = e.other; s += "?"; } catch (x) { s += `<${x.message}> `; } } return s; }
				class Get { array<int> real = [1, 2]; int asked = 0; array<int> _get_seen() { asked += 1; return real; } }
				string getters(int n) { Get g; string s = ""; for (int i = 0; i < n; ++i) { auto& r = g.real; r[0] += 1; const auto& v = g.seen; s += `${v} ${g.asked} `; } return s; }
				coroutine int turns(shared_ptr<C> q, int n) { for (int i = 0; i < n; ++i) { auto& h = q.held; h[0] += 1; yield h[0]; if (i == 1) { q = make_shared<C>(20); } yield q.held[0]; } }
				string stepped(int n) { LOG = ""; string s = ""; for (int x : turns(make_shared<C>(19), n)) { s += `${x} `; } return s + LOG; }
				string typed() { LOG = ""; shared_ptr<C> q = make_shared<D>(1); array<int> own = [9]; string s = ""; for (int i = 0; i < 4; ++i) { array<int>& h = q.held; h[0] += 1; const array<int>& r = q.held; s += `${r[0]} `; int& n = q.n; n += 1; s += `${q.n} `; { auto& k = q.kids; k.push(null); s += `${k.size()} `; } } return s; }
				class Own { array<int> xs = [1, 2]; shared_ptr<C> c = make_shared<C>(5); int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { auto& a = xs; a[0] += i; s += a[0]; auto& b = c.held; b[1] += i; s += b[1]; if (i == 2) { c = make_shared<C>(6); xs = [7, 8]; } } return s; } }
				int deep(C& c, int n) { auto& h = c.held; h[0] += 1; if (n == 0) { return h[0]; } int below = deep(c, n - 1); return below + h[0]; }
				string shaped() { LOG = ""; string s = ""; for (int i = 0; i < 3; ++i) { auto t = make_shared<C>(40 + i); auto& h = t.held; h[0] = i; s += `${h} `; LOG += "| "; } return s + LOG; }
				string breaks() { LOG = ""; for (int i = 0; i < 4; ++i) { auto t = make_shared<C>(50 + i); auto& h = t.held; if (i == 1) { continue; } if (i == 3) { break; } h[0] = 1; LOG += "| "; } LOG += "end "; return LOG; }
				string raised() { LOG = ""; for (int i = 0; i < 3; ++i) { try { auto t = make_shared<C>(60 + i); auto& h = t.held; h[9 * i] = 1; LOG += "| "; } catch (e) { LOG += "caught "; } } return LOG; }
				string tried(function f) { try { return `${f()}`; } catch (e) { return `<${e.message}> ${LOG}`; } }
				string all() { string o = ""; o += tried([]() { return swap_before(4); }) + "\n"; o += tried([]() { return swap_after(4); }) + "\n"; o += tried([]() { return scalar(4); }) + "\n"; o += tried([]() { return text(4); }) + "\n"; o += tried([]() { return mapped(4); }) + "\n"; o += tried([]() { return null_it(); }) + "\n"; o += tried([]() { return many(); }) + "\n"; o += tried([]() { return kept(); }) + "\n"; o += tried([]() { return anys(4); }) + "\n"; o += tried([]() { return globals(4); }) + "\n"; o += tried([]() { return walked(4); }) + "\n"; o += tried([]() { return assigned(4); }) + "\n"; o += tried([]() { return captured(4); }) + "\n"; o += tried([]() { return params(4); }) + "\n"; o += tried([]() { return handles(4); }) + "\n"; o += tried([]() { return getters(4); }) + "\n"; o += tried([]() { return stepped(4); }) + "\n"; o += tried([]() { return typed(); }) + "\n"; o += tried([]() { return shaped(); }) + "\n"; o += tried([]() { return breaks(); }) + "\n"; o += tried([]() { return raised(); }) + "\n"; o += tried([]() { Own own; return `${own.walk(6)}`; }) + tried([]() { C c = C(70); return `${deep(c, 5)}`; }) + LOG; return o; }
				all();
			)");
		});
		test("a_loop_that_reads_program_variables", [this]() {
			// a global number, a truncation or an untyped array's element does not take its loop out of the chained words; what is no plain word leaves it
			const listings bodies = agree_everywhere(R"([[warn_mode]];
				float GX = 1.5; int GI = 3; bool GB = true; var GV = 2; char GC = 'c'; string GS = "s"; enum Mode { Low, High } Mode GM = Mode::High; const float GK = 0.25;
				namespace ns { int kept = 7; float rate = 0.5; } class S { static int count = 5; static float scale = 2.0; int own = 1; int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += count; s += GI; } return s; } }
				array<var> ONES = [1, 2, 3, 4]; array<var> FLOATS = [1, 2.5, 3, 4]; array<var> NESTED = [1, [2], 3, 4]; array<var> MIX = [1, 2.5, true, 'x', 4]; array<int> INTS = [5, 6, 7]; array<var> NUMS = [3, 1, 2, 9]; int& ALIAS = GI;
				float reads(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += GX * GI; if (GB) { s -= GK; } s += ns::rate + S::scale; } return s; }
				int ints(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += GI + ns::kept + S::count + ALIAS; if (GM == Mode::High) { s += 1; } } return s; }
				int whole(int n) { int s = 0; float x = -3.75; for (int i = 0; i < n; ++i) { s += int(x) + int(math::floor(x)); x += 0.5; } return s; }
				int untyped(array<var>& a, int n) { int s = 0; int k = 0; while (k < n) { int v = a[k % 4]; s = s * 3 + v; k += 1; } return s; }
				string mixed(int n) { string o = ""; for (int i = 0; i < n; ++i) { var v = MIX[i % 5]; var g = GV; o += `${v}${g} `; } return o; }
				int vars(int n) { int s = 0; for (int i = 0; i < n; ++i) { int g = GV; s += g; } return s; }
				string outside(var a, int n) { int s = 0; try { for (int k = 0; k < n; ++k) { int v = a[k]; s += v; } } catch (e) { return `${s} ${e.message}`; } return `${s}`; }
				string big(float x, int n) { int s = 0; try { for (int i = 0; i < n; ++i) { s += int(x) % 7; x *= 1000.0; } } catch (e) { return `${s} ${e.message}`; } return `${s}`; }
				string changes(int n) { string o = ""; for (int r = 0; r < 4; ++r) { o += `${reads(n)} ${ints(n)} `; if (r == 0) { GX = 2.5; GI = 4; ns::kept = 8; } if (r == 1) { GB = false; GM = Mode::Low; S::count = 1; } if (r == 2) { ALIAS = 10; } } return o; }
				string retyped() { string o = ""; for (int r = 0; r < 4; ++r) { try { o += `${vars(5)} `; } catch (e) { o += `<${e.message}> `; } if (r == 0) { GV = 7; } if (r == 1) { GV = "t"; } if (r == 2) { GV = 4; } } return o; }
				string all() { S s = S(); string o = `${changes(9)}| ${whole(12)} ${untyped(NUMS, 9)} ${untyped(ONES, 9)} ${s.walk(6)} `; o += outside(NUMS, 6) + " " + big(12.5, 9) + " " + retyped() + mixed(7); try { o += `${untyped(FLOATS, 9)}`; } catch (e) { o += e.message; } try { o += ` ${untyped(NESTED, 9)}`; } catch (e) { o += e.message; } return o; }
				all() + all();
			)");
			for (const char* walk : { "reads", "whole", "untyped" }) { check_true(bodies.count(walk) != 0, walk); }
		});
		test("element_stores_and_sizes_in_a_loop_agree", [this]() {
			// a[i] = v and a[i] = b[j] over fields and a program's arrays, a size beside them: numbers, an untyped array, a map, texts, handles, a refused type,
			// an index outside, a size that raises, caught around the loop
			agree_everywhere(R"jai([[warn_mode]];
				string LOG = ""; class T { int v = 0; T(int x) { v = x; } ~T() { LOG += `~${v} `; } } class P { int a = 1; float b = 2.0; P() {} P(int x) { a = x; } }
				array<int> GI = [0, 0, 0, 0]; array<var> GU = [1, 2, 3, 4]; class Sized { int asked = 0; int size() { asked += 1; if (asked % 4 == 0) { throw `asked ${asked}`; } return asked; } } map<int, int> GM = {1: 2, 3: 4};
				int fill_program(int n) { for (int i = 0; i < n; ++i) { GI[i & 3] = i; } return GI[0] + GI[3] * 100; }
				int fill_untyped(int n) { for (int i = 0; i < n; ++i) { GU[i & 3] = i; } return GU[1]; }
				class S { array<int> ints = [1, 2, 3, 4]; array<float> reals = [1.0, 2.0]; array<var> loose = [5, 6, 7, 8]; array<bool> flags = [true, false]; array<string> words = ["a", "b"]; array<shared_ptr<T>> held = []; array<P> plain = [P(1), P(2)]; array<P> other = [P(3), P(4)]; map<int, int> table = {1: 2}; var any = "text";
					void own_ints(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = i; } }
					void own_reals(int n) { float v = 0.5; for (int i = 0; i < n; ++i) { reals[i & 1] = v; v = v * 1.5; } }
					void own_copy(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = GI[(i + 1) & 3]; } }
					void own_flags(int n) { for (int i = 0; i < n; ++i) { flags[i & 1] = flags[(i + 1) & 1]; } }
					void own_loose(int n) { for (int i = 0; i < n; ++i) { loose[i & 3] = i; } }
					void loose_copy(int n) { for (int i = 0; i < n; ++i) { loose[i & 3] = ints[i & 3]; } }
					void refuses(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = loose[i & 3]; } }
					void past_end(int n) { for (int i = 0; i < n; ++i) { ints[i] = i; } }
					void from_past_end(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = GI[i]; } }
					void words_copy(int n) { for (int i = 0; i < n; ++i) { words[i & 1] = words[(i + 1) & 1]; } }
					void held_copy(int n) { for (int i = 0; i < n; ++i) { held[i & 1] = held[(i + 1) & 1]; } }
					void plain_copy(int n) { for (int i = 0; i < n; ++i) { plain[i & 1] = other[(i + 1) & 1]; } }
					void into_table(int n) { for (int i = 0; i < n; ++i) { table[i & 3] = i; } }
					void sizes(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = table.size(); } }
					void any_size(int n) { for (int i = 0; i < n; ++i) { ints[i & 3] = any.size(); } }
					void size_of_map(int n) { for (int i = 0; i < n; ++i) { GI[i & 3] = GM.size() + ints.size(); } } }
				string guarded(S& s, int which) { string o = ""; for (int r = 0; r < 3; ++r) { try { if (which == 0) { s.refuses(6); } if (which == 1) { s.past_end(6 + r); } if (which == 2) { s.from_past_end(6); } if (which == 3) { s.any_size(6); s.any = Sized(); } } catch (e) { o += which == 3 ? `<${r} ${e}> ` : `<${r} ${e.message}> `; } if (which == 0 && r == 1) { s.loose[2] = 9; } } return o + `${s.ints}\n`; }
				string all() { S s = S(); GU = [1, "two", 3, 4]; LOG = ""; string o = `${fill_program(9)} ${fill_untyped(9)} ${GU} `; s.own_ints(9); o += `${s.ints} `; s.own_reals(5); o += `${s.reals} `; s.own_copy(9); o += `${s.ints} `; s.own_flags(6); o += `${s.flags}\n`;
					s.loose[2] = "x"; o += guarded(s, 0) + guarded(s, 1) + guarded(s, 2) + guarded(s, 3); s.own_loose(7); o += `${s.loose} `; s.loose_copy(7); o += `${s.loose} `; s.words_copy(3); o += `${s.words} `; s.plain_copy(3); o += `${s.plain[0].a} ${s.plain[1].a} `; s.other[0].a = 77; o += `${s.plain[1].a} `;
					s.held.push(make_shared<T>(1)); s.held.push(make_shared<T>(2)); s.held_copy(1); LOG += "one "; s.held_copy(4); LOG += "all "; s.into_table(7); s.sizes(9); o += `${s.table} ${s.ints} `; s.size_of_map(9); o += `${GI} `; array<int> kept = s.ints; s.own_ints(3); return o + `${kept} ${s.ints} ${LOG}`; }
				all() + all();
			)jai");
		});
		test("stores_into_a_local_array_in_a_loop_agree", [this]() {
			// a[i] = v into a local array and through a T&: numbers, bools, texts, handles, maps, an array that turns untyped, a var the element type refuses
			agree_everywhere(R"jai([[warn_mode]];
				string LOG = ""; class T { int v = 0; T(int x) { v = x; } ~T() { LOG += `~${v} `; } } class P { int a = 1; float b = 2.0; P() {} P(int x) { a = x; } }
				array<int> GI = [0, 0, 0, 0]; array<float> GF = [0.0, 0.0, 0.0, 0.0]; array<var> GU = [1, 2, 3, 4]; var LOOSE = 7;
				int ints(int n) { array<int> a = [1, 2, 3, 4]; int s = 0; for (int i = 0; i < n; ++i) { a[i & 3] = s + i; s = (s + a[(i + 1) & 3]) % 100003; } return s; }
				float floats(array<float>& a, int n) { float s = 0.5; for (int i = 0; i < n; ++i) { a[i % 4] = s * 0.5; GF[i % 4] = a[(i + 1) % 4]; s += a[i % 4] + GF[i % 4]; } return s; }
				int copies(array<int>& a, array<int>& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { a[i & 3] = b[(i + 1) & 3]; b[i & 3] = a[(i + 2) & 3] + 1; s += a[i & 3]; } return s; }
				class F { array<int> own = [1, 2, 3, 4]; array<array<int>> rows = [[1, 2], [3, 4]]; int n = 0; int walk(int m) { int s = 0; for (int i = 0; i < m; ++i) { own[i & 3] = s; GI[i & 3] = own[(i + 1) & 3]; s = (s + GI[i & 3] + i) % 100003; } return s; } int cells(int m) { int s = 0; for (int i = 0; i < m; ++i) { rows[i & 1][i & 1] = s + i; s += rows[1][1]; } return s; } }
				int loose(array<var>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { a[i & 3] = i; int v = a[i & 3]; s += v; } return s; }
				string into_loose(int n) { for (int i = 0; i < n; ++i) { GU[i & 3] = i == 5 ? 1 : i; GF[i & 3] = i; } return `${GU} ${GF}`; }
				string changing(int n) { array<var> a = [1, 2, 3, 4]; string s = ""; for (int r = 0; r < 3; ++r) { for (int i = 0; i < n; ++i) { a[i & 3] = i + r; } if (r == 0) { a[1] = "text"; } if (r == 1) { a[2] = [1]; } s += `${a} `; } return s; }
				string refused(int n) { array<int> a = [1, 2, 3, 4]; array<var> from = [1, 2, "x", 4]; string s = ""; int at = 0; for (int i = 0; i < n; ++i) { try { at = i; a[i & 3] = from[i & 3]; } catch (e) { s += `<${i} ${at} ${e.message}> `; } } return s + `${a}`; }
				string outside(int n) { array<int> a = [1, 2, 3, 4]; int s = 0; string o = ""; for (int i = 0; i < n; ++i) { try { s += 1; a[i] = s; s += 10; } catch (e) { o += `<${i} ${s} ${e.message}> `; } } return o + `${a} ${s}`; }
				string outside_once(int n) { array<int> a = [1, 2, 3, 4]; int s = 0; int i = 0; try { while (i < n) { a[i] = s; s += i; i += 1; } } catch (e) { return `${i} ${s} ${a} ${e.message}`; } return "?"; }
				string from_outside(int n) { array<int> a = [1, 2, 3, 4]; array<int> b = [5, 6]; int i = 0; try { while (i < n) { a[i & 3] = b[i]; i += 1; } } catch (e) { return `${i} ${a} ${e.message}`; } return "?"; }
				string below(int n) { array<float> a = [1.0, 2.0]; int i = 3; try { while (i > -n) { a[i & 1] = i * 0.5; i -= 1; a[i] = 9.0; } } catch (e) { return `${i} ${a} ${e.message}`; } return "?"; }
				string texts(int n) { array<string> a = ["a", "b"]; array<bool> b = [true, false]; array<char> c = ['x', 'y']; int s = 0; for (int i = 0; i < n; ++i) { b[i & 1] = i % 3 == 0; c[i & 1] = 'z'; a[i & 1] = a[(i + 1) & 1]; s += b[0] ? 1 : 2; } return `${a} ${b} ${c} ${s}`; }
				string objects(int n) { LOG = ""; { array<T> a = [T(1), T(2)]; array<shared_ptr<T>> q = [make_shared<T>(3), make_shared<T>(4)]; for (int i = 0; i < n; ++i) { q[i & 1] = q[(i + 1) & 1]; LOG += `${i} `; a[i & 1] = a[(i + 1) & 1]; } LOG += "end "; } return LOG; }
				string values(int n) { array<P> a = [P(1), P(2), P(3)]; array<P> b = [P(7), P(8), P(9)]; int s = 0; for (int i = 0; i < n; ++i) { a[i % 3] = b[(i + 1) % 3]; b[i % 3].a = s; s += a[i % 3].a; } return `${s} ${a[0].a} ${a[1].a} ${b[2].a}`; }
				string maps(int n) { map<int, int> m = {1: 1}; map<string, int> t = {"a": 1}; int s = 0; for (int i = 0; i < n; ++i) { m[i & 3] = s; s += m.size() + t.size(); } return `${s} ${m}`; }
				int sizes(array<int>& a, array<var>& u, string w, int n) { int s = 0; for (int i = 0; i < a.size() + n; ++i) { a[i % a.size()] = u.size(); s += w.size() + a[0]; } return s; }
				string sized_map(var m, int n) { int s = 0; array<int> a = [0, 0]; for (int i = 0; i < n; ++i) { a[i & 1] = m.size(); s += a[0] + a[1]; } return `${s}`; }
				class Sz { int asked = 0; int size() { asked += 1; if (asked == 4) { throw `asked ${asked}`; } return asked; } }
				string own_size(int n) { Sz z; array<int> a = [0, 0]; string o = ""; for (int i = 0; i < n; ++i) { try { a[i & 1] = z.size(); } catch (e) { o += `<${i} ${e}> `; } } return o + `${a}`; }
				string overflow(int n) { array<int> a = [1, 2]; int k = 9223372036854775800; int i = 0; try { while (i < n) { a[i & 1] = k; k += 3; i += 1; } } catch (e) { return `${i} ${a} ${e.message}`; } return "?"; }
				string shared(int n) { array<int> a = [1, 2]; auto& r = a[1]; auto g = [&]() { return a[0] * 100 + r; }; int s = 0; for (int i = 0; i < n; ++i) { a[i & 1] = i; r = r + 1; s += g(); } array<int> b = a; b[0] = 77; return `${s} ${a} ${b}`; }
				const array<int> FIXED = [1, 2];
				string nested(int n) { array<array<int>> g = [[0, 0, 0], [0, 0, 0]]; for (int y = 0; y < 2; ++y) { auto& row = g[y]; for (int x = 0; x < 3; ++x) { row[x] = y * 10 + x; g[y][x] = row[x] + 1; } if (n > 2) { row = [5, 6, 7]; } } return `${g}`; }
				coroutine int turns(int n) { array<int> a = [0, 0]; for (int i = 0; i < n; ++i) { a[i & 1] = i * 2; yield a[0] + a[1]; } }
				string texts_in(string w, int n) { array<string> a = ["a", "b"]; for (int i = 0; i < n; ++i) { a[i & 1] = w; } return `${a}`; }
				string handles_in(int n) { LOG = ""; { shared_ptr<T> h = make_shared<T>(9); array<shared_ptr<T>> q = [make_shared<T>(7), make_shared<T>(8)]; for (int i = 0; i < n; ++i) { q[i & 1] = h; } LOG += "stored "; } return LOG; }
				string refused_in(var v, int n) { array<int> a = [1, 2]; try { for (int i = 0; i < n; ++i) { a[i & 1] = v; } } catch (e) { return `${a} ${e.message}`; } return `${a}`; }
				string bools_in(bool b, int n) { array<bool> a = [false, false, false]; array<float> f = [0.0, 0.0]; float v = 0.25; for (int i = 0; i < n; ++i) { a[i & 1] = b; f[i & 1] = v; v = v + 0.5; } return `${a} ${f}`; }
				string all() { F f = F(); string o = `${ints(4000)} ${floats(GF, 50)} ${copies(GI, f.own, 40)} ${copies(GI, GI, 9)} ${f.walk(3000)} ${f.cells(20)} ${loose(GU, 30)} ${into_loose(9)} ${changing(9)}\n`; o += `${refused(9)}\n${outside(7)}\n${outside_once(9)}\n${from_outside(9)}\n${below(9)}\n${texts(9)}\n${objects(4)}\n${values(20)}\n${maps(9)}\n`;
					array<int> four = [1, 2, 3, 4]; o += `${sizes(four, GU, "word", 9)} ${sized_map({1: 2, 3: 4}, 9)} ${sized_map("text", 9)} ${own_size(9)}\n${overflow(9)}\n${shared(9)}\n${nested(3)}\n`; o += `${texts_in("w", 3)} ${handles_in(3)} ${refused_in(5, 3)} ${refused_in("no", 3)} ${bools_in(true, 5)}\n`; for (int x : turns(5)) { o += `${x} `; } return o; }
				all() + all();
			)jai");
		});
		test("a_loop_that_reads_own_fields", [this]() {
			// a bare field of a number or a bool stays in the chained words: one written in the loop, by a call and through a T& name, one that comes to hold another kind, a base's
			const listings bodies = agree_everywhere(R"jai([[warn_mode]];
				class Own { int w = 7; int off = 3; float k = 0.5; bool on = true; var loose = 2; array<int> buf = [1, 2, 3, 4];
					int ints(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + off + i * w) & 1023; } return s; }
					float floats(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { if (on) { s = s * k + i * k; } } return s; }
					string moved(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += w; w = w + 1; if (i % 3 == 0) { bump(); } s += off; } return `${s} ${w} ${off}`; }
					void bump() { off = off + 2; on = !on; }
					string turns(int n) { int s = 0; string o = ""; for (int i = 0; i < n; ++i) { if (i == 6) { loose = 1.5; } if (i == 9) { loose = "t"; } if (i == 12) { loose = 4; } o += `${loose} `; s += off; } return `${o}${s}`; }
					string typed(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += loose; if (i == n - 3) { loose = "word"; } } return `${s}`; }
					int through(int n) { int s = 0; int& r = w; for (int i = 0; i < n; ++i) { r = i; s += w * 2; int& q = off; q += w; s += off; } return s; } }
				class Deep : Own { int own = 5; int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += own * w + off; if (s > 5000) { own -= 1; s -= 4000; } } return s; } }
				class Dies { int left = 3; string run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += left; left -= 1; if (left < 0) { throw `${i} ${s}`; } } return `${s}`; } }
				string all() { Own o = Own(); string r = `${o.ints(3000)} ${o.floats(40)} ${o.moved(10)} ${o.turns(15)} `; try { r += o.typed(6); } catch (e) { r += e.message; } r += ` ${o.through(20)} ${o.ints(9)}\n`;
					Deep d = Deep(); r += `${d.walk(500)} `; shared_ptr<Own> h = make_shared<Deep>(); r += `${h->ints(77)} `; Dies z = Dies(); try { r += z.run(2); r += z.run(9); } catch (e) { r += ` ${e}`; } return r; }
				all() + all();
			)jai");
			for (const char* walk : { "ints", "floats" }) { check_true(bodies.count(walk) != 0, walk); }
		});
		test("a_receiver_is_read_at_its_call", [this]() {
			const listings bodies = agree_everywhere(R"([[warn_mode]];
				array<int> G = [1, 2]; array<int> ys = [3, 1, 2, 0]; string word = "letters and more"; map<string, int> ages = {"a": 1, "bb": 2}; extern array<int> later; namespace ns { array<int> kept = [4]; extern array<int> gone; }
				class P { int v = 0; P(int x) { v = x; } }
				class S { array<int> out = []; array<float> wide = []; array<string> texts = []; string text = "alpha beta gamma"; map<int, int> m = {1: 10, 3: 30}; array<P> ps = [P(1), P(2)]; var any = [1, "b"]; int k = 2; static array<int> st = [5];
					int pushes(array<int>& to, string& s, int n) { int t = 0; for (int i = 0; i < n; ++i) { out.push(i * k + 1); wide.push(i * 0.5); to.push(ys[i % 4] - k); texts.push("c"); out.insert(i % 2, i + k); t += text.substr(i % 5, k + 1).size() + s.find("a", i % 3) + m.get(i % 4, k * 7) + (m.has(i + 1) ? 1 : 0); } return t; }
					string locals(int n) { array<int> a = [9]; string s = "one two three"; map<int, string> names = {1: "x"}; string o = ""; for (int i = 0; i < n; ++i) { a.push(i * 3); a.insert(i % 2, i + 1); a.resize(4 + i % 3, i); o += `${s.substr(i % 4, 2 + i % 2)}${s.find("t", i)}${names.get(i % 3, "none")}${a} `; } return o; }
					string own(int n) { for (int i = 0; i < n; ++i) { out.push(out[0]); out.push(out.size()); texts.push(texts[i % texts.size()] + "!"); any.push(any[i % 2]); ps.push(ps[i % 2]); ps[0].v += 1; G.push(G[0] + 1); st.push(st[0] * 2); ns::kept.push(ns::kept.size() + k); } string o = `${out} ${texts} ${any} ${G} ${st} ${ns::kept}`; for (auto& p : ps) { o += `,${p.v}`; } return o; }
					int swap(int i) { out = [i, i + 1]; return i; }
					string replaced(int i) { out = [7]; auto& r = out; out.push(swap(i)); r.push(swap(i + 1) + 1); out.insert(swap(3) - 3, i); return `${out} ${r}`; }
				}
				string held(function<string()> f) { try { return f(); } catch (e) { return `${e} @${e.line}`; } }
				string dead(int way, int at, int z) {
					array<array<int>> gone = [[1, 2, 3], [4, 5, 6]]; auto& r = gone[0]; array<string> gs = ["abc", "def"]; auto& t = gs[1]; int big = 1 << 62; var none = null; string o = "";
					if (way % 2 == 1) { gone.clear(); gs.clear(); }
					switch (way / 2) {
					case 0: r.push(ys[at]); return `${r}`;
					case 1: r.push(big * at); return `${r}`;
					case 2: r.push(7 % z); return `${r}`;
					case 3: r.insert(ys[at], big * at); return `${r}`;
					case 4: r.resize(z + 1, ys[at]); return `${r}`;
					case 5: return t.substr(ys[at], z);
					case 6: return `${t.find("e", ys[at])}`;
					case 7: none.push(ys[at]); return `${none}`;
					case 8: later.push(ys[at]); return "set";
					case 9: ns::gone.push(7 % z); return "set";
					case 10: ages.set(gs[z], 7 % z); return `${ages}`;
					case 11: return `${ages.get(gs[z], ys[at])}`;
					case 12: return word.substr(ys[at], 7 % z);
					case 13: r.push(r[ys[at]]); return `${r}`;
					case 14: r.push(z > 0 ? ys[at] : at); return `${r}`;
					case 15: r.nothing(ys[at]); return `${r}`;
					}
					return "none";
				}
				string threads(int n) {
					array<string> got = []; got.resize(n, ""); string shared = "one two three"; map<int, string> names = {1: "x", 3: "y"};
					parallel_for (int i = 0; i < n; ++i) { array<int> a = [i]; string s = "alpha beta"; a.insert(i % 2, i * 2); a.resize(2 + i % 3, i); a.push(i + 1); got[i] = `${s.substr(i % 5, 2 + i % 2)}${shared.find("t", i % 6)}${names.get(i % 4, "none")}${a}`; }
					return `${got}`;
				}
				string run() {
					string o = ""; S s; array<int> xs = []; string q = "banana";
					for (int i = 0; i < 3; ++i) { o += `${s.pushes(xs, q, 9)} ${s.out} ${s.wide} ${xs} ${s.texts}\n${s.locals(7)}\n${s.own(3)}\n${s.replaced(i)}\n`; s.out = [i]; }
					for (int t = 0; t < 2; ++t) { for (int way = 0; way < 32; ++way) { for (int at = 0; at < 6; at += 2) { for (int z = 0; z < 2; ++z) { o += held([&]() { return dead(way, at, z); }) + ";"; } } o += "\n"; } }
					return o + threads(40);
				}
				run();
			)");
			for (const char* copied : { "DEREF_V ", "THIS_GET_V " }) { check_true(bodies.count("pushes") && body(bodies.at("pushes")).find(copied) == std::string::npos, copied + (bodies.count("pushes") ? bodies.at("pushes") : std::string())); }
			for (const char* call : { "s1.push(", "s1.insert(", "s1.resize(", "s2.substr(", "s2.find(", "s3.get(" }) { check_true(bodies.count("locals") && bodies.at("locals").find(call) != std::string::npos, call + (bodies.count("locals") ? bodies.at("locals") : std::string())); }
		});
	}

private:
	using listings = std::map<std::string, std::string>;   // a function's name -> its register body, as the last translation left it
	static std::string body(const std::string& a_listing) { return a_listing.substr(0, a_listing.find("kind exits:")); }   // what a read of another kind leaves by loads for the stack form
	std::string run(const std::string& a_source, int a_way, listings* a_listings) const {
		const auto e = make(a_way, a_listings);
		try { return e->execute(a_source).to_string(); }
		catch (const std::exception& error) { return std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
	}
	std::shared_ptr<engine> make(int a_way, listings* a_listings) const {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way == 3) { e->vm_reference_mode(true); }
		if (a_way >= 0 && a_way < 3) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->add_include_path(jai::foundry::test_temp_directory().string());
		e->import_recheck_interval(0);
		if (workers_) { e->parallel_thread_count(workers_); }
		if (!texts_.empty()) { write(0); }
		e->add_function("bring", [this, raw = e.get()](int64_t a_text) { write(static_cast<size_t>(a_text)); raw->execute("import \"frames.jai\";"); });
		if (a_listings && workers_ < 2) {   // a worker's compile calls the sink too
			e->disassembly_sink([a_listings](const std::string& a_text, const std::string&) { if (a_text.find("== reg ") == 0) { (*a_listings)[a_text.substr(7, a_text.find(" (") - 7)] = a_text; } });
		}
		return e;
	}
	size_t workers_ = 0;   // a parallel loop's, 0 for the engine's own
	std::vector<std::string> texts_;   // what frames.jai holds: the first as a program loads, the k-th once bring(k) ran
	void write(size_t a_text) const { std::ofstream(jai::foundry::test_temp_directory() / "frames.jai") << texts_[a_text] << std::string(a_text, '\n'); }

	// the same answer on the interpreter, the shipped VM, each way a register body's loops run and the reference VM; the listings with the loops in registers
	listings agree_everywhere(const std::string& a_source) const {
		const std::string expected = run(a_source, -2, nullptr);
		check_true(expected.rfind("raised: ", 0) != 0, "the program runs: " + expected);
		listings result;
		for (int way = -1; way < 4; ++way) { check_eq(expected, run(a_source, way, way == static_cast<int>(loops::never) ? &result : nullptr), "way " + std::to_string(way) + ": " + a_source); }
		return result;
	}
};
}
using register_frames_tests = jai::foundry::tests::register_frames_tests;
FOUNDRY_REGISTER(register_frames_tests)
