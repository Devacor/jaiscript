#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// Small functions over arrays whose words stand in their caller's (INLINED_ARRAY, INLINED_ELEM), and what sends one back to its whole call: each
// program on the interpreter, the VM and the register form with its loops as blocks once hot, at once and never
class register_inline_element_tests : public suite {
public:
	register_inline_element_tests() : suite("Register Inline Elements") {}

	void forge_tests() override {
		test("a_swap_over_a_parameter_of_every_element_kind", [this]() {
			for (const auto& [type, values] : std::vector<std::pair<std::string, std::string>>{ { "int", "[1, 2, 3, 4]" }, { "float", "[1.5, 2.5, 3.5, 4.5]" }, { "bool", "[true, false, false, true]" },
			                                                                                   { "var", "[1, 2.5, true, 'c']" } }) {
				inlines("void swap_at(array<" + type + ">& a, int i, int j) { " + type + " t = a[i]; a[i] = a[j]; a[j] = t; }\n"
				        "string run(array<" + type + "> a) { string r = \"\"; for (int n = 0; n < 40; ++n) { swap_at(a, n % 4, (n * 3 + 1) % 4); r += `${a}`; } return r; }\nrun(" + values + ")", "run");
			}
			for (const auto& [type, values] : std::vector<std::pair<std::string, std::string>>{ { "string", "[\"a\", \"b\", \"c\", \"d\"]" }, { "char", "['a', 'b', 'c', 'd']" } }) {
				agree("void swap_at(array<" + type + ">& a, int i, int j) { " + type + " t = a[i]; a[i] = a[j]; a[j] = t; }\n"
				      "string run(array<" + type + "> a) { string r = \"\"; for (int n = 0; n < 40; ++n) { swap_at(a, n % 4, (n * 3 + 1) % 4); r += `${a}`; } return r; }\nrun(" + values + ")", "run");
			}
		});

		test("a_swap_with_no_declared_type", [this]() {
			inlines(R"(
				void swap_at(var& a, var i, var j) { var t = a[i]; a[i] = a[j]; a[j] = t; }
				string run(var& a) { string r = ""; for (int n = 0; n < 40; ++n) { swap_at(a, n % 4, (n * 3 + 1) % 4); r += `${a}`; } return r; }
				var p = [1, 2.5, true, 'c']; run(p))", "run");
			agree(R"(
				[[warn_mode]];
				void swap_at(var& a, var i, var j) { var t = a[i]; a[i] = a[j]; a[j] = t; }
				string run(var& a) { string r = ""; for (int n = 0; n < 9; ++n) { try { swap_at(a, n % 5, (n * 3 + 1) % 4); } catch (e) { r += `${e} `; } r += `${a} `; } return r; }
				class N { int id = 0; ~N() { print("gone"); } }
				var p = [1, "text", null, [4]]; array<int> q = [1, 2, 3, 4]; var m = {0: 1, 1: 2, 2: 3, 3: 4}; run(p) + run(q) + run(m))", "run", true);
		});

		test("an_element_copied_between_two_parameters", [this]() {
			for (const auto& [type, from, to] : std::vector<std::tuple<std::string, std::string, std::string>>{
			         { "int", "[1, 2, 3]", "[7, 8, 9]" }, { "float", "[1.5, 2.5, 3.5]", "[0.0, 0.0, 0.0]" }, { "bool", "[true, false, true]", "[false, false, false]" },
			         { "string", "[\"a\", \"long enough to be on the heap, surely\", \"c\"]", "[\"x\", \"y\", \"z\"]" }, { "char", "['a', 'b', 'c']", "['x', 'y', 'z']" }, { "var", "[1, \"two\", 3.5]", "[\"x\", 'y', null]" } }) {
				inlines("void copy(array<" + type + ">& to, const array<" + type + ">& from, int i, int j) { to[i] = from[j]; }\n"
				        "string run(array<" + type + "> a, array<" + type + "> b) { string r = \"\"; for (int n = 0; n < 12; ++n) { copy(b, a, n % 3, (n + 1) % 3); r += `${b}`; } copy(a, a, 0, 2); return r + `${a}`; }\nrun(" + from + ", " + to + ")", "run");
			}
			inlines(R"(
				class P { float x = 0.0; int id = 0; P(int i) { x = i * 1.5; id = i; } }
				void copy(array<P>& to, const array<P>& from, int i, int j) { to[i] = from[j]; }
				string run(array<P>& a, array<P>& b) {
					string r = ""; P& seen = b[1];
					for (int n = 0; n < 9; ++n) { copy(b, a, n % 3, (n + 1) % 3); a[(n + 1) % 3].id += 10; r += `${b[n % 3].id}/${b[n % 3].x} ${seen.id} `; }
					return r;
				}
				array<P> p; array<P> q; for (int i = 0; i < 3; ++i) { p.push(P(i)); q.push(P(20 + i)); }
				run(p, q))", "run");
		});

		// a handle its array alone holds ends an object: the call's to do, in the order a call does it
		test("a_handle_replaced_dies_where_the_call_would_let_it", [this]() {
			agree(R"(
				string log = "";
				class N { int id = 0; N(int i) { id = i; } ~N() { log += `~${id} `; } }
				int copy(array<shared_ptr<N>>& a, int i, int j) { a[i] = a[j]; log += `after${i} `; return i; }
				string run() {
					array<shared_ptr<N>> a; for (int i = 0; i < 6; ++i) { a.push(make_shared<N>(i)); }
					shared_ptr<N> kept = a[3];
					for (int n = 0; n < 5; ++n) { log += `${copy(a, n, n + 1)}:${a[n].use_count()} `; }
					kept = null; log += "end ";
					return log;
				}
				run() + log)", "run");
			agree(R"(
				array<var> all = [];
				class N { int id = 0; N(int i) { id = i; } ~N() { if (id == 2) { throw `gone ${id}`; } all.push(id); } }
				void copy(array<shared_ptr<N>>& a, int i, int j) { a[i] = a[j]; all.push("next"); }
				string run() {
					array<shared_ptr<N>> a; for (int i = 0; i < 6; ++i) { a.push(make_shared<N>(i)); }
					for (int n = 0; n < 5; ++n) { try { copy(a, n, 5); } catch (e) { all.push(`${e}`); } }
					return `${all}`;
				}
				run())", "run");
		});

		test("reads_through_a_program_variable", [this]() {
			inlines(grid() + R"(
				bool in_world(int w, int x, int y) { return x >= 0 && y >= 0 && x < W_W[w] && y < W_H[w]; }
				int occ_index(int w, int x, int y) { return W_OFF[w] + y * W_W[w] + x; }
				string run() {
					int n = 0; int s = 0;
					for (int y = -1; y < 6; ++y) { for (int x = -1; x < 7; ++x) { if (in_world(1, x, y)) { ++n; s += occ_index(1, x, y); } } }
					return `${n} ${s}`;
				}
				run())", "run");
			inlines(grid() + R"(
				int at(int x, int y) { return TILES[y * 6 + x]; }
				bool open(int t) { return OPEN[t]; }
				float cost(int t) { return COST[t]; }
				string run() { int n = 0; float c = 0.0; for (int i = 0; i < 30; ++i) { int t = at(i % 6, i / 6); if (open(t)) { ++n; } c += cost(t); } return `${n} ${c}`; }
				run())", "run");
		});

		test("a_function_with_a_branch_that_has_no_leaf_form_stays_a_call", [this]() {
			for (const char* store : { "", "HITS[0] = HITS[0] + 1;" }) {
				const std::string listing = agree(grid() + R"(
				int asked = 0;
				int slow_tile(int x, int y) { asked += 1; return -1 - x; }
				int tile_now(int x, int y) {
					)" + store + R"(
					if (x < 0 || x >= 6) { return slow_tile(x, y); }
					int t = TILES[y * 6 + x];
					if (t == 2) { return DEFS[t].after; }
					return t;
				}
				int walk_at(int x, int y) { return WALK[tile_now(x, y) & 3]; }
				string run() {
					string r = "";
					for (int y = 0; y < 5; ++y) { for (int x = -1; x < 8; ++x) { r += `${tile_now(x, y)},${walk_at(x, y)} `; } }
					return `${r} ${asked} ${HITS}`;
				}
				run())", "run");
				check_true(listing.find("INLINED_") == std::string::npos, "no part of it is inlined: " + listing);
			}
		});

		// the construction misses each time the budget's turn comes, more often than once in these passes
		test("an_operator_that_returns_an_object_runs_once", [this]() {
			agree(R"(
				array<float> K = [0.5, 0.25];
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } V operator*(float k) { return V(x * k + K[0], y * k + K[1]); } V plus(const V& o) { return V(x + o.x, y + o.y); } }
				string run() { V at = V(1.0, 2.0); for (int i = 0; i < 5000; ++i) { at = (at * 0.5).plus(at * 0.25); } return `${at.x} ${at.y}`; }
				run())", "run");
		});

		test("an_error_in_a_leaf_is_the_calls_own", [this]() {
			for (const char* body : { "a[i] = a[j]; return i;", "int t = a[i]; a[i] = 5; a[j] = t; return t;", "a[0] = 9; return a[j];", "a[0] += 1; a[j] += 2; return 0;", "a[0] = big + i; a[1] = big; return a[1] + j;",
			                          "++a[1]; return a[a[j]];", "a[1] = i; return 7 / (j - 3);", "a[0] += big; return j;", "a[i] = 1; if (j == 3) { return a[i - 9]; } return j;" }) {
				for (const bool caught : { false, true }) {
					agree(std::string("int big = 9223372036854775800;\nint leaf(array<int>& a, int i, int j) {\n\t") + body + "\n}\nstring run(array<int>& a) {\n\tstring r = \"\";\n\tfor (int n = 0; n < 6; ++n) {\n\t\t" +
					      (caught ? "try { r += `${leaf(a, n % 3, n)} `; } catch (e) { r += `${e} `; }" : "r += `${leaf(a, n % 3, n)} `;") + "\n\t\tr += `${a} `;\n\t}\n\treturn r;\n}\narray<int> p = [1, 2, 3];\nrun(p)", "run");
				}
			}
			for (const char* body : { "to[0] = v[j]; to[1] = v[j + 1];", "var three = 3; to[1] = three; to[0] = v[2];", "v[0] = to[1]; to[0] = v[3];", "v[1] = to[0]; v[2] = to[1]; to[9] = v[1];" }) {   // what an array does not take as it stands
				for (const char* type : { "int", "float", "string", "bool" }) {
					agree(std::string("void leaf(array<") + type + ">& to, array<var>& v, int j) { " + body + " }\nstring run(array<" + type + ">& a, array<var>& v) { string r = \"\"; for (int n = 0; n < 5; ++n) { try { leaf(a, v, n); } catch (e) { r += `${e} `; } r += `${a} ${v} `; } return r; }\n" +
					      "array<" + type + "> p; array<var> q = [1, 2.5, \"x\", true, 'c', null]; try { p.push(q[" + (std::string(type) == "string" ? "2" : std::string(type) == "bool" ? "3" : "0") + "]); p.push(p[0]); } catch (e) { print(`${e}`); }\nrun(p, q)", "run", true);
				}
			}
		});

		test("arguments_that_name_what_the_leaf_writes", [this]() {
			agree(R"(
				void swap_at(array<int>& a, int i, int j) { int t = a[i]; a[i] = a[j]; a[j] = t; }
				int both(array<int>& a, array<int>& b, int i) { a[i] = b[i] + 1; b[i] = a[i] * 2; return a[i]; }
				int late(array<int>& a, int v, int k) { a[0] = v + 1; a[k] = v; return v; }
				string run(array<int>& a) {
					string r = "";
					for (int n = 0; n < 8; ++n) {
						swap_at(a, a[0] % 4, a[1] % 4); r += `${a} `; r += `${both(a, a, n % 4)} `; a[n % 4] = n;
						try { r += `${late(a, a[0], n)} `; } catch (e) { r += `${e} `; } r += `${a} `;
						int& first = a[0]; try { r += `${late(a, first, n)} `; } catch (e) { r += `${e} `; }
						var held = a[1]; try { r += `${late(a, held, n - 5)} `; } catch (e) { r += `${e} `; } r += `${a} `;
					}
					return r;
				}
				array<int> p = [3, 1, 2, 0]; run(p))", "run");
			agree(R"(
				float take(array<float>& a, float v, int k) { a[0] = v; a[k] = v * 2.0; return v; }
				int whole(array<int>& a, int v) { a[0] = v; return v; }
				string run(array<var>& given, array<float>& a, array<int>& b) {
					string r = "";
					for (int n = 0; n < given.size(); ++n) { var v = given[n]; try { r += `${take(a, v, n)} `; } catch (e) { r += `${e} `; } try { r += `${whole(b, v)} `; } catch (e) { r += `${e} `; } r += `${a} ${b} `; }
					return r;
				}
				array<var> g = [1, 2.5, 'a', true, 7, 1]; array<float> f = [0.0, 0.0, 0.0, 0.0]; array<int> i = [0]; run(g, f, i))", "run");
		});

		test("an_element_given_by_value", [this]() {
			const std::string whole = inlines(R"(
				class Total { int total = 0; float sum = 0.0; void add(int x) { total += x; } void weigh(float x, int k) { sum += x * k; } }
				int pick(int a, int b) { return a * 3 - b; }
				float half(float x) { return x * 0.5; }
				int next(int x) { x += 1; return x; }
				array<int> G = [4, 5, 6];
				string run(array<int>& xs, array<float>& ys) {
					array<int> own = [7, 8, 9]; Total a; string r = "";
					for (int i = 0; i < 3; ++i) {
						a.add(xs[i]); a.add(own[2 - i]); a.add(G[i]); a.weigh(ys[i], xs[i]); a.weigh(xs[i], own[i]); a.weigh(2.0, G[i]);
						r += `${pick(xs[i], own[i])} ${half(ys[i])} ${half(xs[i])} ${next(xs[i])} ${a.total} ${a.sum} `;
					}
					return r + `${xs} ${own} ${G}`;
				}
				array<int> p = [1, 2, 3]; array<float> q = [1.5, 2.5, 3.5]; run(p, q))", "run");
			check_true(whole.find("GUARD_KIND") == std::string::npos, "each element is read for its value: " + whole);
			inlines(R"(
				class Bag {
					array<int> v = [3, 1, 2]; array<float> w = [0.5, 1.5, 2.5]; int sum = 0; float mass = 0.0;
					void add(int x, float y) { sum += x; mass += y; }
					string run() { string r = ""; for (int i = 0; i < 3; ++i) { add(v[i], w[i]); add(v[i], v[(i + 1) % 3]); add(v[2 - i], w[i]); r += `${sum} ${mass} `; } return r; }
				}
				Bag b = Bag(); b.run() + b.run())", "run");
			for (const char* call : { "twice(xs[n])", "t.add(xs[n])", "t.both(xs[n], n)", "t.both(n, xs[n + 1])", "t.both(xs[n + 1], xs[n])" }) {   // past the end: the caller's error
				for (const bool caught : { false, true }) {
					agree(std::string(R"(
						class T { int total = 0; int add(int x) { total += x; return total; } int both(int x, int k) { total += x * k; return total; } }
						int twice(int x) { return x * 2; }
						string run(array<int>& xs) {
							T t; string r = "";
							for (int n = 0; n < 5; ++n) {
								)") + (caught ? "try { r += `${" : "r += `${") + call + (caught ? "} `; } catch (e) { r += `${e} `; }" : "} `;") + "\n} return r; }\narray<int> p = [1, 2, 3]; run(p)", "run");
				}
			}
			agree(R"(
				array<bool> on = [true, false, true]; array<char> text = ['a', 'b', 'c']; array<array<int>> rows = [[1, 2], [3, 4]]; array<var> any = [1, 2.5, 'c', true];
				int flag(bool b) { return b ? 1 : 0; }
				int code(char c) { return c == 'b' ? 2 : 3; }
				int twice(int x) { return x * 2; }
				string kept(var x) { return `${x}`; }
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) { r += `${flag(on[i])} ${code(text[i])} ${twice(rows[i % 2][1])} ${kept(any[i])} `; try { r += `${twice(any[i + 1])} `; } catch (e) { r += `${e} `; } }
					return r;
				}
				run())", "run");
		});

		// the whole call takes the element's place where its callee asks for one, and what a script's operator[] gives is asked for once
		test("a_whole_call_reads_its_element_again", [this]() {
			agree(R"(
				array<int> G = [1, 2, 3];
				class Box { int total = 0; int add(int x) { total += x; return total; } }
				class Way { static int step(int x) { return x + 1; } }
				string run() {
					Box b = Box(); string r = "";
					for (int i = 0; i < 16; ++i) {
						if (i == 5) { reload("class Way { static int step(int& x) { x += 1; return -x; } }"); }
						if (i == 9) { try { reload("class Box { int total = 0; int add(int& x) { total += x; x = x * 2; return total; } }"); } catch (e) { r += `${e} `; } }
						r += `${Way::step(G[i % 3])} ${b.add(G[i % 3])} ${G} `;
					}
					return r;
				}
				run())", "run");
			agree(R"(
				class Grid { int asked = 0; int operator[](int i) { asked += 1; return i * 2; } }
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } }
				class T { int total = 0; void add(int x) { total += x; } }
				array<float> F = [0.5, 1.5];
				V made(int x) { return V(x * 1.0, 1.0); }
				V built(float x) { return V(x, 1.0); }
				string run(Grid& g) { T t; float s = 0.0; for (int i = 0; i < 5000; ++i) { t.add(g[i]); V v = made(g[i]); V w = built(F[i % 2]); s += v.x + w.x; } return `${t.total} ${g.asked} ${s}`; }
				Grid g = Grid(); run(g))", "run");
		});

		test("an_array_of_another_type_is_the_calls_to_refuse_or_take", [this]() {
			agree(R"(
				[[warn_mode]];
				int put(array<int>& a, int i) { a[i] = 9; return a[0]; }
				int read(const array<int>& a, int i) { return a[i]; }
				string over(var x) { string r = ""; for (int n = 0; n < 3; ++n) { try { r += `${put(x, n)} `; } catch (e) { r += `${e} `; } try { r += `${read(x, n)} `; } catch (e) { r += `${e} `; } } return r + `${x}`; }
				string run() { array<int> a = [1, 2, 3]; array<float> f = [1.5, 2.5, 3.5]; array<var> v = [1, 2, 3]; return over(a) + over(f) + over(v) + over([4, 5, 6]) + over(5) + over("abc"); }
				run())", "over");
		});

		test("a_field_an_element_or_what_a_getter_refers_to_is_the_array_a_leaf_reads_and_writes", [this]() {
			for (const auto& [body, answer] : std::vector<std::pair<std::string, std::string>>{
			         { "s += look(b.items, i);", "57 [5, 6, 7, 8]" }, { "set(b.items, i, i);", "0 [8, 5, 6, 7]" }, { "w.put(b.items, i, i); s += w.at(b.items, i);", "36 [8, 5, 6, 7]" },
			         { "set(b.rows[i & 1], i, i); s += look(b.rows[i & 1], i);", "36 [5, 6, 7, 8]" }, { "set(b.ref(), i, i);", "0 [8, 5, 6, 7]" }, { "s += look(b.ref(), i);", "57 [5, 6, 7, 8]" } }) {
				const std::string source = R"(
					class B { array<int> items = [5, 6, 7, 8]; array<array<int>> rows = [[1, 2, 3, 4], [5, 6, 7, 8]]; array<int>& ref() { return items; } }
					class W { int at(const array<int>& g, int i) { return g[i & 3]; } void put(array<int>& g, int i, int v) { g[i & 3] = v; } }
					int look(const array<int>& g, int i) { return g[i & 3]; }
					void set(array<int>& g, int i, int v) { g[i & 3] = v; }
					string run(B& b, W& w) { int s = 0; for (int i = 0; i < 9; ++i) { )" + body + R"( } return `${s} ${b.items}`; }
					B box; W whole; run(box, whole))";
				inlines(source, "run");
				auto e = make_engine();
				check_eq(answer, e->execute(source).as_string(), body);
			}
		});

		test("a_leaf_inside_a_leaf", [this]() {
			inlines(R"(
				int at(const array<int>& g, int i) { return g[i]; }
				int cell(const array<int>& g, int x, int y) { return at(g, y * 3 + x) + 1; }
				string run(array<int>& g) { int s = 0; for (int i = 0; i < 9; ++i) { s = s * 3 + cell(g, i % 3, i / 3); } return `${s}`; }
				array<int> p = [1, 2, 3, 4, 5, 6, 7, 8, 9]; run(p))", "run");
			for (const bool caught : { false, true }) {   // the inner one fails after the outer one's store
				agree(std::string(R"(
					int at(array<int>& g, int i) { g[0] += 1; return g[i]; }
					int cell(array<int>& g, int i) {
						g[1] += 10;
						int t = at(g, i);
						g[2] += t;
						return t;
					}
					string run(array<int>& g) { string r = ""; for (int i = 0; i < 6; ++i) { )") +
				      (caught ? "try { r += `${cell(g, i)} `; } catch (e) { r += `${e} `; }" : "r += `${cell(g, i)} `;") + " r += `${g} `; } return r; }\narray<int> p = [1, 2, 3]; run(p)", "run");
			}
			agree(R"(
				array<int> G = [5, 6, 7];
				int at(int i) { return G[i]; }
				int late(int i) { G[0] += 1; if (i > 1) { G.push(i); } return at(i) + at(G[0] % 3); }
				string run() { string r = ""; for (int i = 0; i < 9; ++i) { try { r += `${late(i)} `; } catch (e) { r += `${e} `; } } return `${r} ${G}`; }
				run())", "run");
		});

		test("a_method_over_its_own_arrays", [this]() {
			inlines(R"(
				class Heap {
					array<int> data; array<float> weight; array<bool> on; int n = 0;
					Heap() { for (int i = 0; i < 8; ++i) { data.push(i * 3 % 8); weight.push(i * 0.5); on.push(i % 2 == 0); } }
					void swap(int i, int j) { int t = data[i]; data[i] = data[j]; data[j] = t; n += 1; }
					bool less(int i, int j) { return data[i] < data[j]; }
					bool has(int i) { return i >= 0 && i < data.size() && on[i]; }
					void bump(int i, float by) { weight[i] = weight[i] + by; n = i; }
					float heavy(int i) { return weight[i]; }
				}
				string run(Heap& h) {
					string r = "";
					for (int i = 0; i < 16; ++i) { if (h.less(i % 8, (i + 3) % 8)) { h.swap(i % 8, (i + 3) % 8); } if (h.has(i)) { h.bump(i, 1.5); } r += `${h.heavy(i % 8)} `; }
					return `${r} ${h.data} ${h.weight} ${h.n}`;
				}
				Heap h = Heap(); run(h))", "run");
			agree(R"(
				class Box { array<int> v = [1, 2, 3]; int n = 0; int put(int i, int x) { n += 1; v[0] += 1; v[i] = x; n += 1; return v[i]; } int twice(int i) { return put(i, i) + put(i + 1, i); } }
				class Wide : Box { int more = 5; }
				string over(Box& b) { string r = ""; for (int i = 0; i < 5; ++i) { try { r += `${b.put(i, i * 2)} `; } catch (e) { r += `${e} `; } try { r += `${b.twice(i)} `; } catch (e) { r += `${e} `; } r += `${b.v} ${b.n} `; } return r; }
				Box b = Box(); Wide w = Wide(); over(b) + over(w) + over(b))", "over");
		});

		test("a_leaf_that_misses_every_time", [this]() {
			agree(R"(
				class N { int id = 0; N(int i) { id = i; } }
				var kind_of(array<var>& a, int i) { a[0] = i; return a[i % 4]; }
				string run(array<var>& a) { int n = 0; for (int i = 0; i < 700; ++i) { var v = kind_of(a, i); if (i % 4 == 3) { n += v.id; } else if (i % 4 == 0) { n += v; } } return `${n}`; }
				array<var> p = [0, "text", null, N(3)]; run(p))", "run");
			agree(R"(
				int put(array<int>& a, int i) { a[0] += 1; if (i >= a.size()) { return -1; } a[i] = i; return a[0]; }
				string run(array<int>& a) { int n = 0; int bad = 0; for (int i = 0; i < 900; ++i) { try { n += put(a, i % 5 - (i % 90 == 0 ? 9 : 0)); } catch (e) { ++bad; } } return `${n} ${bad} ${a}`; }
				array<int> p = [0, 0, 0]; run(p))", "run");
		});

		test("a_reload_while_a_leaf_stands_in_a_loop", [this]() {
			agree(R"(
				array<int> G = [1, 2, 3];
				int at(int i) { return G[i]; }
				int step(int i) { if (i == 5) { reload("int at(int i) { return G[i] * 100; }"); } if (i == 9) { reload("int at(int i) { G[0] += 1; return -G[i]; }"); } return i; }
				string run() { string r = ""; for (int i = 0; i < 14; ++i) { step(i); r += `${at(i % 3)} `; } return r; }
				run())", "run");
			agree(R"(
				class Box { array<int> v = [1, 2, 3]; int at(int i) { return v[i]; } }
				string run() { Box b = Box(); string r = ""; for (int i = 0; i < 12; ++i) { if (i == 6) { reload("class Box { int first = 9; array<int> v = [1, 2, 3]; int at(int i) { return v[i] + first; } }"); } r += `${b.at(i % 3)} `; } return r; }
				run())", "run");
		});

		// a guard that fails sends the whole call to its twin, so a store of what may be an object stands behind no effect: c counts each call once
		test("a_store_behind_an_effect_runs_the_effect_once", [this]() {
			const std::string around = R"(
				class P { int v = 1; P(int a) { v = a; } }
				var pass(var v, int k) { return v; }
				string run(array<var>& a, array<var>& f, array<int>& c) { for (int k = 0; k < 12; ++k) { put(a, f, c, k % 4, k % 3 == 0); } return `${c[0]} ${a[0] == null} ${a[1] == null};`; }
				array<var> a = [1, 2.5, true, null]; array<int> c = [0]; array<var> plain = [7, 2.5, true, null]; array<var> objects = [P(1), make_shared<P>(2), [1, 2], "text"];
				string s = run(a, plain, c) + run(a, objects, c); plain[2] = P(3); s + run(a, plain, c) + run(a, objects, c) + run(a, a, c))";
			const std::string put = "void put(array<var>& a, array<var>& f, array<int>& c, int i, bool b) { ";
			for (const char* body : { "a[i] = 1; c[0] = c[0] + 1; if (b) { a[i] = 1; } else { a[i] = 2.5; }", "a[i] = 1; c[0] = c[0] + 1; if (b) { a[i] = 'c'; } else { a[i] = 2.5; }", "var q = f[i]; a[i] = 1; c[0] = c[0] + 1; a[i] = f[i];" }) {
				inlines(put + body + " }\n" + around, "run");
			}
			for (const char* body : { "a[i] = 1; c[0] = c[0] + 1; a[i] = null;", "a[i] = 1; c[0] = c[0] + 1; a[i] = b ? 1 : null;", "a[i] = 1; c[0] = c[0] + 1; a[i] = f[i];", "var t = f[i]; a[i] = 1; c[0] = c[0] + 1; a[i] = t;",
			                          "a[i] = b ? f[i] : 1; c[0] = c[0] + 1; a[i] = b ? f[i] : 2;", "a[i] = 1; a[i] = pass(f[i], c[0] = c[0] + 1);", "var t = 0; a[i] = 1; if (b) { t = f[i]; } c[0] = c[0] + 1; a[i] = t;" }) {
				agree(put + body + " }\n" + around, "run");
			}
		});

		// a session's loop makes the call itself where a leaf stands in it, whether the session was there before the run or came while the loop ran
		test("a_debugger_enters_the_call_a_leaf_stands_for", [this]() {
			for (const int armed_in_pass : { -1, 5 }) {
				const std::string expected = "breakpoint at:2 < run:14; step run:15; step of:7 < run:15; step run:13; step run:14; step at:2 < run:14; 198000";
				check_eq(expected, debugged(false, false, armed_in_pass));
				for (const bool reference : { false, true }) { check_eq(expected, debugged(true, reference, armed_in_pass)); }
			}
		});

		// loops never as blocks: a block's grafts, the VM's, count no level for the functions in them
		test("the_depth_limit_stands_where_the_calls_would_meet_it", [this]() {
			for (const int cap : { 60, 61, 62, 63 }) {
				agree(R"(
					array<int> G = [1, 2, 3]; int deep = 0;
					int at(int i) { return G[i % 3]; }
					int put(int i) { G[0] += 1; if (i % 7 == 0) { return cold(i); } return at(i); }
					int cold(int i) { G[1] += 1; return at(i); }
					int down(int n) { deep = n; int s = 0; for (int i = 0; i < 2; ++i) { s += put(n + i); } return s + down(n + 1); }
					string run() { string r = ""; for (int i = 0; i < 3; ++i) { try { down(i); } catch (e) { r += `${e} ${deep} ${G} `; } } return r; }
					run())", "down", false, cap);
				agree(R"(
					array<int> G = [1, 2, 3]; int deep = 0;
					int l4(int i) { return G[i % 3]; }
					int l3(int i) { G[1] += 1; return l4(i); }
					int l2(int i) { if (i % 3 == 0) { return late(i); } return l3(i); }
					int l1(int i) { G[0] += 1; if (i % 7 == 0) { return late(i + 1); } return l2(i); }
					int late(int i) { G[2] = (G[2] + i) % 1000; return l3(i); }
					int down(int n) { deep = n; int s = 0; for (int i = 0; i < 2; ++i) { s = (s + l1(n + i)) % 1000; } return s + down(n + 1); }
					string run() { string r = ""; for (int i = 0; i < 12; ++i) { try { down(i); } catch (e) { r += `${e} ${deep} ${G} `; } } return r; }
					run())", "down", false, cap);
			}
		});
	}

private:
	static std::string grid() {
		return R"(
				class Def { int after = 0; string name; Def(int a) { after = a; name = `d${a}`; } }
				array<int> W_W = [3, 6]; array<int> W_H = [2, 5]; array<int> W_OFF = [0, 40]; array<int> TILES; array<bool> OPEN = [true, false, true, false]; array<float> COST = [0.5, 1.5, 2.5, 3.5];
				array<Def> DEFS; array<int> WALK = [4, 3, 2, 1]; array<int> HITS = [0];
				for (int i = 0; i < 30; ++i) { TILES.push(i * 7 % 4); }
				for (int i = 0; i < 4; ++i) { DEFS.push(Def(i + 1)); }
		)";
	}

	// one answer (a value, or an error and its trace) on every backend and every way a register body's loops run; function's register listing
	std::string agree(const std::string& a_source, const std::string& a_function, bool a_may_be_general = false, int a_depth = 0) {
		using loops = jai::detail::engine_access::loops;
		auto answer = [&a_source](engine& a_engine) -> std::string {
			try {
				return a_engine.execute(a_source).to_string();
			} catch (const parse_error&) {   // a program no engine takes agrees with itself
				throw;
			} catch (const std::exception& error) {
				return std::string(error.what()) + "\n" + a_engine.format_stack_trace();
			}
		};
		auto fresh = [a_depth](backend_type a_backend, bool a_registers = false) {
			auto result = make_default_engine();
			result->set_backend(a_backend);
			jai::detail::engine_access::register_vm(*result, a_registers);   // before the library: the VM reads it as it is made
			jai::stdlib::register_all(*result);
			if (a_depth != 0) { result->max_call_depth(a_backend, a_depth); }
			engine* const self = result.get();
			result->add_function("reload", [self](const std::string& a_text) { self->execute(a_text); });
			return result;
		};
		const std::string expected = answer(*fresh(backend_type::interpreter));
		if (a_depth == 0) { check_eq(expected, answer(*fresh(backend_type::vm)), "the vm: " + a_source); }
		std::string result;
		for (const loops way : { loops::when_hot, loops::at_once, loops::never }) {
			if (a_depth != 0 && way != loops::never) { continue; }
			auto e = fresh(backend_type::vm, true);
			jai::detail::engine_access::register_loops(*e, way);
			e->disassembly_sink([&](const std::string& a_listing, const std::string&) { if (a_listing.find("== reg " + a_function + " (") == 0) { result = a_listing.substr(0, a_listing.find("\n== ")); } });
			check_eq(expected, answer(*e), "register form, loops " + std::to_string(static_cast<int>(way)) + ": " + a_source);
		}
		check_true(a_may_be_general || !result.empty(), a_function + " runs in register form");
		return result;
	}

	// six stops of a run in a session enabled ahead of it or in a pass of its loop, and the run's answer
	std::string debugged(bool a_registers, bool a_reference, int a_armed_in_pass) {
		auto e = make_default_engine();
		e->set_backend(backend_type::vm);
		e->vm_reference_mode(a_reference);
		jai::detail::engine_access::register_vm(*e, a_registers);
		jai::stdlib::register_all(*e);
		jai::detail::engine_access::register_loops(*e, jai::detail::engine_access::loops::never);
		std::string listing;
		e->disassembly_sink([&](const std::string& a_listing, const std::string&) { if (a_listing.find("== reg run (") == 0) { listing = a_listing; } });
		auto& session = e->debugger();
		session.set_breakpoints("<script>", { 2 });
		int arm_in = -2;
		e->add_function("pass", [&](int64_t a_pass) { if (a_pass == arm_in) { session.set_enabled(true); } });
		e->execute(
			"int at(array<int>& a, int i) {\n\treturn a[i];\n}\n"
			"class Own {\n\tarray<int> held = [10, 20, 30];\n\tint of(int i) {\n\t\treturn held[i];\n\t}\n}\n"
			"int run(array<int>& a, Own& o, int n) {\n\tint t = 0;\n\tfor (int k = 0; k < n; ++k) {\n\t\tpass(k);\n\t\tt += at(a, k % 3);\n\t\tt += o.of(k % 3);\n\t}\n\treturn t;\n}\n"
			"array<int> A = [1, 2, 3]; Own O; run(A, O, 100);");
		const std::string hot = listing.substr(0, listing.find("kind exits"));
		if (a_registers && !a_reference) { check_true(!hot.empty() && hot.find("at(") == std::string::npos && hot.find("of(") == std::string::npos, "the calls are leaves: " + listing); }
		std::mutex m;
		std::condition_variable cv;
		std::string seen;
		int stops = 0;
		session.set_on_stopped([&](const jai::debug::stop_info& a_stop) {
			const std::lock_guard<std::mutex> held(m);
			seen += a_stop.reason;
			++stops;
			cv.notify_all();
		});
		arm_in = a_armed_in_pass;
		if (a_armed_in_pass < 0) { session.set_enabled(true); }
		std::string answer;
		std::thread run([&] { answer = e->execute("`${run(A, O, 9000)}`;").as_string(); });
		bool stopped = true;
		for (int stop = 1; stop <= 6 && stopped; ++stop) {
			std::unique_lock<std::mutex> held(m);
			stopped = cv.wait_for(held, std::chrono::seconds(60), [&] { return stops >= stop; });
			std::string frames;
			for (const auto& frame : session.list_frames()) { if (frame.name != "<script>") { frames += (frames.empty() ? " " : " < ") + frame.name + ":" + std::to_string(frame.line); } }
			seen += frames + "; ";
			held.unlock();
			if (stop == 6 || !stopped) { session.set_breakpoints("<script>", {}); session.resume(); } else { session.step_into(); }
		}
		run.join();
		session.set_enabled(false);
		check_true(stopped, "each stop comes: " + seen);
		return seen + answer;
	}

	// and no word of the function ahead of its exits, which it returns, calls a script function or a method
	std::string inlines(const std::string& a_source, const std::string& a_function) {
		const std::string listing = agree(a_source, a_function);
		const std::string hot = listing.substr(0, listing.find("kind exits"));
		check_true(hot.find("CALL_DIRECT") == std::string::npos && hot.find("CALL_METHOD") == std::string::npos && (listing.find("LEAF_COUNT") != std::string::npos || hot.find("INLINED_") != std::string::npos), "every call is inlined: " + listing);
		return hot;
	}
};
}
using register_inline_element_tests = jai::foundry::tests::register_inline_element_tests;
FOUNDRY_REGISTER(register_inline_element_tests)
