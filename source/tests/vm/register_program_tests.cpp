#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <functional>
#include <string>
#include <vector>

// What had no register form: each source gives the interpreter's answer, error and stack trace on the shipped VM and in every way a register
// body's loops run, and the bodies it names have a register form
namespace jai::foundry::tests {
class register_program_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_program_tests() : suite("Register Programs") {}

	void forge_tests() override {
		test("a_returned_reference_to_an_element", [this]() {
			agree(R"(
				class Row { array<int> cells = [1, 2, 3]; int at = 1; int& cell(int i) { return cells[i]; } int& here() { return this.cells[at + 0]; } }
				class Bag { map<string, int> held; int gets = 0; int& operator[](string k) { ++gets; if (!held.contains(k)) { held[k] = 10; } return held[k]; } }
				map<string, int> counts = { "a": 1, "b": 2 }; map<int, array<int>> rows; array<Row> grid = [Row(), Row()]; Bag bag; math::vec2 spot = math::vec2(1.0, 2.0); int calls = 0;
				int step(int i) { ++calls; return i; }
				int& count_of(string k) { if (!counts.contains(k)) { counts[k] = 0; } return counts[k]; }
				int& row_cell(int r, int c) { if (!rows.contains(r)) { rows[r] = [0, 0, 0]; } return rows[r][c]; }
				int& grid_cell(int r, int c) { return grid[r].cells[c]; }
				int& computed(int r, int c) { return grid[step(r)].cells[step(c)]; }
				int& in_bag(string k) { return bag[k]; }
				float& part(int i) { if (i == 0) { return spot.x; } return spot.y; }
				int& bump(int& x = counts["a"]) { x += 1; return x; }
				int& picked(map<string, int>& m, string k) { try { return m[k]; } catch (e) { calls += 100; } return counts["b"]; }
				string work(int n) {
					for (int i = 0; i < n; ++i) {
						string k = i % 3 == 0 ? "a" : `k${i % 4}`;
						int& c = count_of(k); c += i; count_of("b") += 1;
						row_cell(i % 2, i % 3) += i; grid_cell(i % 2, i % 3) *= 2; computed(i % 2, 0) += 1; in_bag(k) += 3; part(i % 2) += 0.5; bump(); bump(c);
						picked(counts, k) += 1; picked(counts, i % 7 == 0 ? "none" : "b") += 1; grid[0].cell(i % 3) += 1; grid[1].here() -= 1;
					}
					return `${counts} ${rows} ${grid[0].cells} ${grid[1].cells} ${bag.held} ${bag.gets} ${spot} ${calls}`;
				}
				work(40);
			)", { "cell", "here", "count_of", "row_cell", "grid_cell", "computed", "in_bag", "part", "bump", "picked", "work" });
		});

		test("a_returned_reference_to_an_element_that_is_not_there", [this]() {
			for (const std::string call : { "look(i < 3 ? \"a\" : \"zz\")", "nth(i)", "deep(i)", "nth(3 - i * 2)" }) {
				agree(R"(
					map<string, int> counts = { "a": 1 }; array<int> xs = [1, 2, 3]; map<int, array<int>> rows = { 0: [1], 1: [2], 2: [3] };
					int& look(string k) { return counts[k]; }
					int& nth(int i) { return xs[i]; }
					int& deep(int i) { return rows[i][0]; }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += )" + call + R"(; } return s; }
					run(9);
				)", { call.substr(0, call.find('(')), "run" });
			}
		});

		// A program's unit: each loop below runs past the poll that takes the unit to registers, and what follows stands behind it or in it
		test("a_unit_answers_from_registers", [this]() {
			agree(R"(
				class P { float x = 0.5; int n = 0; float scaled(float k) { return x * k; } void add(int d) { n += d; } }
				int twice(int v) { return v * 2; } float mix(float a, int b) { return a + b; } string tag(int i) { return `t${i % 3}`; }
				int total = 0; float sum = 0.0; string text = ""; var any = 1; array<int> xs = []; map<string, int> seen; P p; enum Kind { a, b, c } Kind kind = Kind::a;
				for (int i = 0; i < 3000; ++i) {
					int half = i / 2; total += twice(half) % 7; sum = mix(sum, i % 3); p.add(i % 5); sum += p.scaled(2.0);
					if (i % 500 == 0) { text += tag(i); xs.push(i); seen[tag(i)] = i; any = i % 1000 == 0 ? "s" : i; kind = i % 2 == 0 ? Kind::b : Kind::c; continue; }
					switch (i % 4) { case 0: total += 1; break; case 1: total -= 1; fallthrough; default: total += 2; }
					if (i == 2990) { break; }
				}
				int n = 0; while (true) { if (++n > 2500) { break; } }
				for (int x : xs) { for (auto k : seen.keys()) { n += x % 3 + k.size(); } }
				{ int inner = 0; for (int i = 0; i < 1500; ++i) { inner += i % 2; } n += inner; }
				`${total} ${sum} ${text} ${any} ${xs} ${seen} ${p.n} ${kind} ${n}`;
			)");
		});

		test("a_unit_s_result_is_its_last_expression_s", [this]() {
			const std::string loop = "int s = 0; for (int i = 0; i < 3000; ++i) { s += i % 3; } ";
			for (const std::string tail : { "s;", "s + 0.5;", "`${s}`;", "s = 4;", "[s, 1];", "return s * 2;", "{ array<int> a = [s, 2]; auto& r = a[0]; return r; }", "if (s > 0) { return \"early\"; } s;", "", "int last = 3;", "void f() {} f();",
			                                "class C { int v = 7; } C(); ", "s; for (int i = 0; i < 3000; ++i) { s += 1; }", "s; for (int i = 0; i < 2; ++i) { if (i == 1) { return i; } }", "s; null;" }) {
				agree(loop + tail);
			}
		});

		test("a_unit_s_errors_name_their_lines", [this]() {
			const std::string head = "array<int> xs = [1, 2, 3];\nmap<string, int> m = {\"a\": 1};\nint leaf(int i) {\n\treturn xs[i];\n}\nint outer(int i) { return leaf(i) + 1; }\nint divide(int a, int b) { return a / b; }\n"
			                         "class Q { array<int> held = [1]; int at(int i) { return held[i]; } int boom() { throw \"boom\"; return 0; } }\nQ q;\nint s = 0;\nint big = 9223372036851652057;\n";
			for (const std::string body : { "s += xs[i / 900];", "s += leaf(i / 900);", "s += outer(i / 900);", "s += divide(1, 2999 - i);", "s += q.at(i / 2999);", "if (i == 2500) { s += q.boom(); }", "if (i == 2500) { throw `at ${i}`; }", "big += i;",
			                                "if (i > 2500) { s += m[\"b\"]; }", "if (i > 2500) { var v = \"x\"; int n = v; }", "var v = i == 2600 ? null : q; s += v.held.size();" }) {
				agree(head + "for (int i = 0; i < 3000; ++i) {\n\t" + body + "\n}\ns;");
				agree(head + "try {\n\tfor (int i = 0; i < 3000; ++i) {\n\t\t" + body + "\n\t}\n} catch (e) {\n\ts = e.size();\n\tfor (int i = 0; i < 3000; ++i) { s += i % 2; }\n}\ns;");
				agree(head + "for (int i = 0; i < 3000; ++i) {\n\ttry {\n\t\t" + body + "\n\t} catch (e) {\n\t\ts += 1; if (i > 2997) { throw; }\n\t}\n}\ns;");
			}
		});

		test("a_unit_s_locals_die_in_their_order", [this]() {
			const std::string head = R"(
				string log = ""; class T { string n; T(string a) { n = a; } ~T() { log += "~" + n; } } T made(string a) { return T(a); } shared_ptr<T> kept;
				int s = 0; for (int i = 0; i < 3000; ++i) { s += i % 2; }
			)";
			for (const std::string body : { "T b(\"b\"); log += \".\";", "T b(\"b\"); if (i == 1) { continue; } T c = made(\"c\"); log += \".\";", "T b(\"b\"); { T c(\"c\"); if (i == 1) { break; } } log += \".\";",
			                                "T b(\"b\"); auto c = make_shared<T>(\"s\"); if (i == 1) { kept = c; } log += \".\";", "array<T> ts = [T(\"x\"), T(\"y\")]; for (T& t : ts) { T u(\"u\"); if (i == 1) { throw \"t\"; } }",
			                                "T b(\"b\"); try { T c(\"c\"); throw \"t\"; } catch (e) { T d(\"d\"); log += e; }", "T b(\"b\"); if (i == 1) { return \"out\" + log; }", "switch (i) { case 0: { T b(\"b\"); break; } default: { T c(\"c\"); log += \"!\"; } }" }) {
				agree(std::vector<std::string>{ head + "T whole(\"w\"); for (int i = 0; i < 3; ++i) { T a(\"a\" + to_string(i)); " + body + " } log += \"|\"; log;", "log;", "kept = null; log;" });
				agree(std::vector<std::string>{ head + "try { T a(\"a\"); for (int i = 0; i < 3; ++i) { " + body + " } } catch (e) { log += \"(\" + e + \")\"; } { T z(\"z\"); } log;", "log;" });
			}
		});

		// What a loop's own pass runs may change the program under it: the leaves the unit holds, a type, a class, the names around it
		test("a_unit_runs_on_through_what_its_loop_declares", [this]() {
			const std::string head = "int leaf(int x) { return x + 1; } class W { int v = 1; int get() { return v; } } W w; const W cw; int g = 5; string out = \"\"; int s = 0;\n";
			for (const std::string run : { "int leaf(int x) { return x * 3; }", "float leaf(float x) { return x * 0.5; }", "string g = \"now\";", "float g = 2.5;", "int g = 9;", "class W { int pad = 7; int v = 2; int get() { return v + pad; } }",
			                               "class W { int v = 2; int get() { return v; } W& operator=(const W& o) { v = o.v + 1; return this; } }", "class X { int q = 1; void operator+=(int k) { q += k; } } X x; x += 2;",
			                               "for (int i = 0; i < 3000; ++i) { g += i % 2; }", "namespace ns { int leaf(int x) { return 0; } }", "const int s = 3;", "int leaf = 3;", "int leaf(int x) { return x[0]; }", "throw \"inner\";" }) {
				agree(std::vector<std::string>{ head + "for (int i = 0; i < 4000; ++i) {\n\ts += leaf(i % 5) + w.get() + cw.get();\n\tif (i == 2000) { try { host_run(" + quoted(run) + "); } catch (e) { out += e; } }\n\tif (i % 1000 == 1) { out += `${g} `; }\n}\n`${s} ${out}`;", "`${g} ${w.get()}`;" });
			}
		});

		test("a_unit_runs_again", [this]() {
			const std::string unit = "int leaf(int x) { return x + g; } RUNS += 1; for (int i = 0; i < 1500; ++i) { int k = i % 3; RUNS += leaf(k) % 2; } `${RUNS} ${g}`;";
			agree(std::vector<std::string>{ "int RUNS = 0; int g = 1;", unit, unit, "g = 4;", unit, "string g = \"s\";", unit, "float g = 0.5;", unit, "int g = 2;", unit, unit });
			agree(std::vector<std::string>{ "int n = 0; int tick() { return ++n; }", "tick();", "tick();", "tick();", "int tick() { n += 10; return n; }", "tick();", "tick();" });
			agree(std::vector<std::string>{ "class W { int v = 1; } W a; const W b; int n = 0;", "for (int i = 0; i < 1500; ++i) { n += b.v; } n;", "class W { int v = 2; int operator+=(int k) { v += k; return v; } }", "for (int i = 0; i < 1500; ++i) { n += b.v; } n;" });
		});

		test("a_saved_unit_of_one_call_runs_two_thousand_times", [this]() { run_saved("int n = 0; int tick() { return ++n; }", "tick();"); });

		test("a_saved_unit_of_a_short_loop_runs_two_thousand_times", [this]() {
			run_saved("int n = 0; int add(int a, int b) { return a + b; }", "int s = 0; for (int i = 0; i < 40; ++i) { s = add(s, i % 3); if (i % 8 == 7) { n += 1; } } n = add(n, s) % 100000; n;");
		});

		// a host's variable stands ahead of the program's in the unit it is given to, and in nothing that unit calls
		test("a_unit_with_a_host_s_variables_calls_the_program_s_functions", [this]() {
			const std::string unit = "for (int i = 0; i < 2000; ++i) { total += read(i % 2) + x; } total;";
			const auto mixed = [unit](engine& e) {
				std::string result;
				for (int round = 0; round < 3; ++round) {
					for (const int64_t x : { int64_t{ 0 }, int64_t{ 100 }, int64_t{ 0 } }) { result += (x ? e.execute(unit, { { "x", script_value(script_int{ x }, &e) } }) : e.execute(unit)).to_string() + " "; }
				}
				return result;
			};
			agree(std::vector<std::string>{ "int x = 1; int total = 0; int read(int k) { return x + k; }" }, { "<script>" }, mixed);
		});

		test("a_unit_s_blocks_keep_their_names", [this]() {
			for (const std::string block : { "array<int> xs = [i, i + 1]; auto [a, b] = xs; s += a * b % 5;", "int k = i % 4; auto add = [&k](int d) { k += d; return k; }; s += add(2) + k;", "int k = i; int& r = k; r += 1; s += k % 7;",
			                                 "int k = i % 3; auto f = [](int d) { return d + 1; }; s += f(k);", "int s0 = s; { int s0 = i; s = s0 % 5; } s += s0 % 11;", "auto locals = debug::locals(); s += locals.size();", "string t = `${debug::locals()}`; s = (s + t.size()) % 1000;",
			                                 "var v = i % 2 == 0 ? 1 : \"a\"; string w = `${v}`; s += w.size();", "char c = i % 3 == 1 ? 'b' : 'a'; if (c == 'b') { s += c; c = 'd'; } s += c;" }) {
				agree("int s = 0; string pre = \"\"; for (int i = 0; i < 1500; ++i) { s += i % 2; }\nfor (int i = 0; i < 1500; ++i) { " + block + " }\nfor (int i = 0; i < 1500; ++i) { s += i % 2; } s;");
			}
		});

		// What a block declares that a lambda, a reference, a parallel body or a pattern names: slots of the unit's window, as in a function's body
		test("a_unit_s_blocks_share_their_names", [this]() {
			for (const std::string block : { "int a = i; int& r = a; auto& rr = r; r += 1; rr += 2; s += a; string w = \"q\"; string& u = w; u += \"p\"; if (i == 5) { out += w; } auto& gr = g; gr = i % 9; const int& c = a; s += c; auto f = [&r]() { r += 1; return r; }; s += f() + a; { int& a = r; a -= 1; } s += r;",
			                                 "int a = i % 3; int& r = a; var bad = \"zz\"; try { r = bad; } catch (e) { if (i < 2) { out += e + \";\"; } } const int& c = a; s += c; float f = 0.5; float& q = f; q = 3; s += f == 3.0 ? 1 : 0;",
			                                 "T t(\"t\"); T& u = t; auto& w = u; w.v = i % 5; s += t.v; const T& tmp = made(\"m\"); s += tmp.v; array<int> ys = [i, 2]; auto& zs = ys; zs.push(3); int& z = zs[0]; z += 1; s += ys[0] % 7 + ys.size(); int& pick = i % 2 == 0 ? t.v : xs[0]; pick += 1; s += t.v; if (i > 2) { log = \"\"; }",
			                                 "int k = i % 4; string text = \"x\"; auto f = [&](int d) { if (d == 3) { throw `bad ${k}`; } text += \"y\"; return xs[d]; }; try { s += f(k); } catch (e) { auto h = [&e]() { e += \"!\"; return e.size(); }; s += h() + e.size(); if (i < 8) { out += e; } } s += text.size();",
			                                 "int k = i % 7; auto f = [m = k * 3, k](int d) { m += d; return m + k; }; s += f(1) + f(2) + k; auto h = [k = k + 1]() { return k; }; s += h();",
			                                 "for (int j = 0; j < 2; ++j) { if (i == 7) { fs.push([&j]() { j += 10; return j; }); fs.push([=]() { return j; }); } } for (auto& x : xs) { if (i == 8) { fs.push([&x]() { x += 100; return x; }); } } for (int x : xs) { if (i == 9) { fs.push([&]() { x += 1; return x; }); } } int j = 0; while (j < 2) { int z = j; if (i == 9) { fs.push([&z, j]() { z += 1; return z * 10 + j; }); } ++j; }",
			                                 "int k = i % 7; auto f = [&]() { auto in = [&]() { k += 5; return k; }; return in() + k; }; auto h = [=]() { auto in = [k]() { return k * 2; }; return in() + i % 3; }; s += f() + h() + k;",
			                                 "T t(`t${i % 3}`); auto f = [&t]() { t.v += 1; return t.v; }; auto c = [t]() { return t.v; }; s += f() + c() + t.v; if (i % 700 == 1) { fs.push([&t]() { return t.v * 100; }); } if (i > 3) { log = \"\"; }",
			                                 "int k = i % 7; string w = \"w\"; float q = i * 0.5; auto a = [&k]() { k += 2; return k; }; auto b = [&]() { k += 1; q += 1.0; w += \"z\"; return w.size(); }; s += a() + b() + k + w.size(); if (q > 750.0) { s += 1; } if (i % 700 == 0) { fs.push([&i, &k]() { k += 1; return i * 10 + k; }); fs.push(a); }",
			                                 "function<int(int)> fib; fib = [&fib](int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }; if (i % 100 == 0) { T t(\"c\"); function<int()> h; h = [&h, &t]() { return t.v; }; s += h() + fib(6); } if (i > 200) { log = \"\"; }",
			                                 "int k = i % 7; string w = `w${k}`; auto f = [k, w]() { return k + w.size(); }; k += 1; s += f() + k; if (i % 700 == 0) { fs.push([i, k]() { return i * 10 + k; }); fs.push(() => k + i); }",
			                                 "auto [a, b] = [i, i + 1]; a += 1; var [c, d] = [`v${i % 3}`, 2]; c = 7; s += a * b % 5 + c + d; auto f = [&a, b]() { a += b; return a; }; s += f() % 11 + a % 3; const auto [p, q] = [1.5, \"s\"]; s += q.size();",
			                                 "array<array<int>> rows = [[1, i], [2, 3]]; for (auto [a, b] : rows) { a += 1; s += a * b % 9; } map<string, int> m = {\"a\": 1, \"b\": i}; for (auto& [key, v] : m) { v += 1; s += key.size(); } for (auto [key, v] : m) { v += 5; s += v % 3; if (i == 3) { fs.push([key, &v]() { v += 1; return v + key.size(); }); } } s += m[\"b\"] % 4;",
			                                 "T t(\"o\"); auto f = [&t]() { return t.v; }; { T u(\"u\"); auto h = [&u, &t]() { return u.v + t.v; }; if (i % 3 == 0) { s += h(); continue; } if (i == 1400) { fs.push(h); break; } } s += f(); if (i > 3 && i < 1395) { log = \"\"; }",
			                                 "extern int later; int a = i; s += a % 2; { int a = 3; extern int unused; s += a; }",
			                                 "int a = i; string w = \"w\"; auto f = [&a]() { return a; }; int& r = a; auto [p, q] = [1, 2]; if (i == 1499) { out += `${debug::locals()}`; } s += f() + r;",
			                                 "int f = i % 3; { int f(int x) { return x * 2 + g; } s += f(2); int twice(int x) { return f(x) + f(x); } s += twice(1); } s += f; enum Color { red, green = 4 } s += Color::green; { enum f { one = 1 } s += f::one; } s += f;",
			                                 "if (i % 100 == 0) { int k = i % 7; array<int> ys = [1, 2, 3, 4]; float w = 0.5; parallel_for (auto& y : ys) { int z = y + k; y = z * 2 + k; if (w > 1.0) { y = 0; } } for (int y : ys) { s += y; } parallel_for (int j = 0; j < 4; ++j) { int k = j; ys[j] = k; } s += ys[3] + k; }" }) {
				agree(std::vector<std::string>{ "string log = \"\"; class T { string n; int v = 1; T(string a) { n = a; } ~T() { log += \"~\" + n; } } T made(string a) { return T(a); } array<function<int()>> fs; array<int> xs = [1, 2, 3]; int g = 5; int s = 0; string out = \"\";\n"
				                                "for (int i = 0; i < 1500; ++i) {\n\t" + block + "\n}\nfor (auto& f : fs) { s += f(); out += `${s} `; }\n`${s} ${out} ${g} ${xs} ${log}`;", "fs.clear(); log;" });
			}
		});

		// The values an uncaught throw or a return leaves in a unit's window die as its blocks end them, those a lambda holds later
		test("a_unit_s_captured_locals_die_in_their_order", [this]() {
			const std::string head = "string log = \"\"; class T { string n; T(string a) { n = a; } ~T() { log += \"~\" + n; } } array<function<string()>> kept;\n";
			for (const std::string body : { "T a(\"a\"); T b(\"b\"); auto f = [&a]() { return a.n; }; if (i == 2) { throw f(); }", "T a(\"a\"); T b(\"b\"); kept.push([&b]() { return b.n; }); T c(\"c\"); if (i == 1) { return a.n; }",
			                                "T a(\"a\"); auto f = [a]() { return a.n; }; T b(\"b\"); if (i == 1) { throw f; }", "T a(\"a\"); function<string()> self; self = [&self, &a]() { return a.n; }; T b(\"b\"); if (i == 1) { throw self(); }",
			                                "T a(\"a\"); T b(\"b\"); T& r = i > 0 ? a : b; auto& q = r; T c(\"c\"); q.n += \"!\"; if (i == 1) { throw a.n; }",
			                                "auto [a, b] = [T(\"a\"), T(\"b\")]; T& r = a; auto f = [&r]() { return r.n; }; if (i == 1) { throw f(); }", "try { T a(\"a\"); kept.push([&]() { return a.n; }); throw T(\"e\"); } catch (e) { T b(\"b\"); kept.push([&]() { return e.n + b.n; }); if (i == 1) { throw \"out\"; } }" }) {
				agree(std::vector<std::string>{ head + "int s = 0; for (int i = 0; i < 1500; ++i) { s += i % 2; } T whole(\"w\"); for (int i = 0; i < 3; ++i) { " + body + " } log;", "for (auto& f : kept) { log += \"|\" + f(); } log;", "kept.clear(); log;" });
			}
		});

		test("a_unit_s_folded_names_stay_words", [this]() {
			agree(R"(
				enum Kind { word, number = 4, sign } class Box { static const int WIDTH = 3; } int s = 0;
				for (int i = 0; i < 3000; ++i) { Kind k = i % 3 == 0 ? Kind::number : Kind::sign; if (k == Kind::number) { s += Box::WIDTH; } if (k == Kind.sign) { s += Kind::sign; } } s;
			)");
		});

		test("a_translated_body_s_enum_reads_still_ask_to_fold", [this]() {
			auto e = make_default_engine();
			jai::detail::engine_access::register_vm(*e, true);
			check_eq(int64_t(3000), e->execute("int g(int n) { enum E { a, b = 5 } int s = 0; for (int i = 0; i < n; ++i) { E x = E::b; if (x != E::a) { ++s; } } return s; } g(3000);").as_int());
			check_eq(2ull, jai::detail::engine_access::cells_counters(*e).static_fold_refusals, "a function's own enum never folds: each of its reads asks once");
		});

		test("a_unit_s_range_loops_name_their_elements", [this]() {
			agree(R"(
				class C { int v = 7; array<int> held = [1, 2]; }
				array<int> xs = [1, 2, 3, 4]; array<C> cs = [C(), C(), C()]; array<string> ss = ["a", "b"]; var any = [1, "s", 2.5]; array<array<int>> rows = [[1], [2, 3]]; int total = 0; string text = "";
				for (int round = 0; round < 1500; ++round) {
					for (auto& x : xs) { x += 1; } for (auto& c : cs) { c.v += 1; c.held[0] += c.v % 3; } for (auto& r : rows) { r[0] += 1; } for (auto& s : ss) { total += s.size(); } for (int x : xs) { total += x % 2; }
				}
				for (auto& x : xs) { if (x > 1502) { text += `${x} `; xs.push(5); break; } }
				for (auto& s : ss) { for (int i = 0; i < 1200; ++i) { if (i % 400 == 0) { s += "z"; } } }
				for (auto& a : any) { for (int i = 0; i < 1200; ++i) { total += i % 2; } text += `${a} `; }
				try { for (auto& c : cs) { for (int i = 0; i < 1100; ++i) { if (i == 1099 && c.v > 5) { throw `at ${c.v}`; } } } } catch (e) { text += e; }
				text += ` ${xs} ${cs[1].v} ${cs[2].held} ${ss} ${rows} ${total}`; text;
			)");
			agree("array<int> xs = [1, 2, 3]; for (int i = 0; i < 3000; ++i) { xs[i % 3] += 1; } auto& r = xs[1]; r;");
			agree("class C { int v = 7; } array<C> cs = [C(), C()]; for (int i = 0; i < 3000; ++i) { cs[1].v += 1; } for (auto& c : cs) { if (c.v > 9) { return c.v; } }");
		});

		test("a_unit_drives_coroutines_callbacks_and_parallel_loops", [this]() {
			agree(R"(
				coroutine int count(int from, int n) { for (int i = 0; i < n; ++i) { yield from + i; } }
				int s = 0; array<int> xs = []; for (int i = 0; i < 1500; ++i) { xs.push(i % 13); }
				for (int round = 0; round < 700; ++round) { auto c = count(round, 3); int got = 0; while (c.advance(got)) { s += got % 5; } for (int v : count(round, 2)) { s += v % 3; } }
				xs.sort([](int a, int b) { return a < b; }); array<int> big = array::filter(xs, v => v > 6); for (int v : big) { s += v; }
				array<int> squares; for (int i = 0; i < 400; ++i) { squares.push(i); } parallel_for (auto& v : squares) { int k = 0; for (int j = 0; j < 9; ++j) { k += v * j % 17; } v = k; } for (int v : squares) { s += v; }
				`${s} ${big.size()}`;
			)");
		});

		// A lane reads and writes its receiver's fields where they live, as the engine's own thread does, whichever of a body's classes stands there
		test("a_lane_s_receiver_holds_its_fields", [this]() {
			agree(R"(
				int bias = 3; const int STEP = 2; array<int> table = [5, 6, 7, 8]; string mark = "m";
				int twice(int v) { return v * 2; }
				class Base {
					int k = 3; float x = 0.5; bool on = true; string name = "n"; array<int> held = [1, 2, 3];
					int sum(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += (i + k) % 7 * STEP + held[i % 3] + table[i % 4] + bias; } return s; }
					void work(int n) {
						for (int i = 0; i < n; ++i) {
							k += i % 3; x = x * 0.5 + k; if (i % 4 == 0) { on = !on; ++k; } held[i % 3] += k % 5;
							if (i % 10 == 0) { name = name + mark; held.push(twice(k) % 11); }
							this.k = this.k - 1; step(i);
						}
					}
					void step(int i) { k -= i % 2; x += held.size(); }
					int size() { return name.size() + held.size(); }
				}
				class A : Base { int a = 1; int sum(int n) override { return k + a + n; } }
				class B : Base { float b = 1.5; }
				class C : Base { string c = "c"; int size() override { return 100 + name.size(); } }
				class D : B { int d = 4; void step(int i) override { d += i; k += d % 3; } }
				class E : Base { int e = 5; }
				class F : Base { int f = 6; }
				class V { float x = 1.0; float y = 2.0; V(float a_x, float a_y) { x = a_x; y = a_y; } V operator+(const V& o) { return V(x + o.x, y + o.y); } float dot(const V& o) { return x * o.x + y * o.y; } ~V() { if (x > 1000000.0) { x = 0.0; } } }
				array<Base> all = [Base(), A(), B(), C(), D(), E(), F(), Base()];
				array<int> out = [0, 0, 0, 0, 0, 0, 0, 0]; array<float> fs = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
				string text = "";
				for (int round = 0; round < 3; ++round) {
					parallel_for (auto& o, auto& r : all, out) { o.work(50); r = o.sum(40) + o.size(); }
					parallel_for (int i = 0; i < 8; ++i) { V v = V(i, 1.0); for (int j = 0; j < 30; ++j) { v = v + V(0.5, j); } fs[i] = v.dot(V(2.0, 1.0)); }
					parallel_for (int i = 0; i < 8; ++i) { Base own; own.work(i * 5); A other; out[i] += own.sum(10) + other.sum(5); }
					string line = ""; for (auto& o : all) { o.work(3); line += `${o.k} ${o.x} ${o.on} ${o.name} ${o.held}; `; }
					text += `${line} ${out} ${fs}\n`;
				}
				text;
			)", { "sum", "work", "step", "size", "dot" });
		});

		test("a_lane_s_bodies_follow_a_reload_of_their_classes", [this]() {
			const std::string program = "int bias = 3; class B { int k = 3; float x = 0.5; } class D : B { int d = 1; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += (i + k) % 7 + bias; } return s + d; } void grow() { k += 2; x += k; } }\n"
			                            "array<D> ds = [D(), D(), D(), D()]; array<float> o = [0.0, 0.0, 0.0, 0.0]; void go() { parallel_for (auto& d, auto& r : ds, o) { d.grow(); r = d.run(20); } }";
			const std::string show = "go(); go(); `${o} ${ds[1].k} ${ds[2].x} ${ds[3].run(5)}`;";
			for (const std::string change : { "class B { string first = \"f\"; int k = 4; float x = 0.5; }", "class B { float k = 3.5; float x = 0.5; }", "class B { int k = 3; int x = 1; }",
			                                  "class B { int k = 3; float x = 0.5; int bias = 100; }", "bias = 50;", "class B { int k = 3; float x = 0.5; int _get_k() { return 9; } }" }) {
				agree(std::vector<std::string>{ program, show, change, show, show }, { "run", "grow" });
			}
		});

		// What a lane's body took ahead of its time while a field was an array is taken in its place once the field's operator[] runs code
		test("a_lane_s_bodies_follow_a_field_that_turns_into_a_class", [this]() {
			for (const std::string body : { "return two(ys[0], ys[1]);", "array<int> r = [ys[0], ys[1]]; return r[0] * 100 + r[1];", "return pair(zs[0], zs[1][0]);", "int s = 0; for (int i = 0; i < 9; ++i) { s += pair(zs[0], zs[1][0]); } return s;" }) {
				agree(std::vector<std::string>{ "class B { array<int> ys = [1, 2]; array<array<int>> zs = [[1], [2]]; } class D : B { int two(int a, int b) { return a * 100 + b; } int pair(array<int> a, int b) { return a[0] * 100 + b; } int at() { " + body + " } }\n"
				                                "array<D> ds = [D(), D(), D(), D()]; array<int> o = [0, 0, 0, 0]; void go() { parallel_for (auto& d, auto& r : ds, o) { r = d.at(); } }",
				                                "go(); `${o}`;", "class Y { array<int> c = [1, 2]; int& operator[](int i) { c[0] += 10; return c[0]; } } class Z { array<array<int>> c = [[1], [2]]; array<int>& operator[](int i) { c[0][0] += 10; return c[i]; } } class B { Y ys = Y(); Z zs = Z(); }",
				                                "go(); `${o}`;", "go(); `${o}`;" }, { "at" });
			}
		});

		// one the registers cannot hold runs in the VM's own form
		test("a_unit_too_large_for_the_registers", [this]() {
			std::string many = "int s = 0;\n", table = "array<int> xs = [0";
			for (int i = 0; i < 300; ++i) { many += "for (int i = 0; i < 8; ++i) { int k" + std::to_string(i) + " = i; s += k" + std::to_string(i) + "; }\n"; table += ", " + std::to_string(i); }
			agree(std::vector<std::string>{ many + "for (int i = 0; i < 3000; ++i) { s += i % 3; } s;", table + "]; int t = 0; for (int i = 0; i < 3000; ++i) { t += xs[i % 300]; } t;" }, {});
		});
	}

private:
	using host_part = std::function<std::string(engine&)>;

	static std::string quoted(const std::string& a_text) {
		std::string result = "\"";
		for (const char c : a_text) { result += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c); }
		return result + "\"";
	}

	static std::string run(const std::vector<std::string>& a_sources, int a_way, std::string* a_listings, const host_part& a_host) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->add_function("host_run", [raw = e.get()](const std::string& a_text) { raw->execute(a_text); });
		if (a_listings) { e->disassembly_sink([a_listings](const std::string& a_text, const std::string&) { if (a_text.rfind("== reg ", 0) == 0) { *a_listings += a_text; } }); }
		std::string result;
		for (const std::string& source : a_sources) {
			try { result += e->execute(source).to_string(); }
			catch (const std::exception& error) { result += std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
			result += "\n";
		}
		return a_host ? result + a_host(*e) : result;
	}

	void agree(const std::vector<std::string>& a_sources, std::initializer_list<std::string> a_bodies = { "<script>" }, const host_part& a_host = {}) {
		const std::string expected = run(a_sources, -2, nullptr, a_host);
		for (int way = -1; way <= static_cast<int>(loops::nowhere); ++way) {
			std::string listings;
			check_eq(expected, run(a_sources, way, way >= 0 ? &listings : nullptr, a_host), "way " + std::to_string(way) + ": " + a_sources.back() + "\n" + a_sources.front());
			if (way < 0) { continue; }
			for (const std::string& body : a_bodies) {
				check_true(listings.find("== reg " + body + " ") != std::string::npos && listings.find("== reg " + body + " refused") == std::string::npos, body + " has a register form");
			}
		}
	}
	void run_saved(const std::string& a_program, const std::string& a_unit) {
		agree(std::vector<std::string>{ a_program }, {}, [&a_unit](engine& e) {
			std::string result;
			for (int i = 0; i < 2000; ++i) { const auto now = e.execute(a_unit); if (i % 100 == 99) { result += now.to_string() + " "; } }
			return result;
		});
	}
	void agree(const std::string& a_source, std::initializer_list<std::string> a_bodies = { "<script>" }) { agree(std::vector<std::string>{ a_source }, a_bodies); }
};
}
using register_program_tests = jai::foundry::tests::register_program_tests;
FOUNDRY_REGISTER(register_program_tests)
